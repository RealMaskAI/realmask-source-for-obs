/*
 * Windows named-pipe client for the RealMask core. All I/O is overlapped so
 * stop() wakes both idle reconnects and pending reads within the plugin
 * shutdown path. Snapshot publication is protected by a shared mutex.
 */

#include "bridge.hpp"

#ifdef _WIN32
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <utility>
#include <vector>

namespace rm::bridge {

namespace {

constexpr DWORD kPipeBufferSize = 4096;
constexpr DWORD kReconnectDelayMs = 500;

enum class IoResult {
    Complete,
    Closed,
    Stopped,
    Failed,
};

std::wstring widen_ascii(const std::string &value) {
    std::wstring output;
    output.reserve(value.size());
    for (const unsigned char character : value) {
        output.push_back(static_cast<wchar_t>(character));
    }
    return output;
}

IoResult wait_for_overlapped(HANDLE pipe, OVERLAPPED &overlapped,
                             HANDLE io_event, HANDLE stop_event,
                             DWORD &transferred) {
    HANDLE events[2] = {io_event, stop_event};
    const DWORD wait_result =
        WaitForMultipleObjects(2, events, FALSE, INFINITE);
    if (wait_result == WAIT_OBJECT_0 + 1) {
        CancelIoEx(pipe, &overlapped);
        GetOverlappedResult(pipe, &overlapped, &transferred, TRUE);
        return IoResult::Stopped;
    }
    if (wait_result != WAIT_OBJECT_0) {
        return IoResult::Failed;
    }
    if (!GetOverlappedResult(pipe, &overlapped, &transferred, FALSE)) {
        const DWORD error = GetLastError();
        return (error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED)
                   ? IoResult::Closed
                   : IoResult::Failed;
    }
    return transferred == 0 ? IoResult::Closed : IoResult::Complete;
}

IoResult read_exact(HANDLE pipe, uint8_t *buffer, size_t length,
                    HANDLE io_event, HANDLE stop_event) {
    size_t offset = 0;
    while (offset < length) {
        if (WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0) {
            return IoResult::Stopped;
        }
        ResetEvent(io_event);
        OVERLAPPED overlapped{};
        overlapped.hEvent = io_event;
        DWORD transferred = 0;
        const DWORD remaining =
            static_cast<DWORD>(std::min<size_t>(length - offset, 0x7fffffff));
        const BOOL started =
            ReadFile(pipe, buffer + offset, remaining, &transferred,
                     &overlapped);
        if (!started) {
            const DWORD error = GetLastError();
            if (error != ERROR_IO_PENDING) {
                return (error == ERROR_BROKEN_PIPE ||
                        error == ERROR_PIPE_NOT_CONNECTED)
                           ? IoResult::Closed
                           : IoResult::Failed;
            }
            const IoResult wait =
                wait_for_overlapped(pipe, overlapped, io_event, stop_event,
                                    transferred);
            if (wait != IoResult::Complete) {
                return wait;
            }
        }
        if (transferred == 0) {
            return IoResult::Closed;
        }
        offset += transferred;
    }
    return IoResult::Complete;
}

IoResult write_exact(HANDLE pipe, const uint8_t *buffer, size_t length,
                     HANDLE io_event, HANDLE stop_event) {
    size_t offset = 0;
    while (offset < length) {
        if (WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0) {
            return IoResult::Stopped;
        }
        ResetEvent(io_event);
        OVERLAPPED overlapped{};
        overlapped.hEvent = io_event;
        DWORD transferred = 0;
        const DWORD remaining =
            static_cast<DWORD>(std::min<size_t>(length - offset, 0x7fffffff));
        const BOOL started =
            WriteFile(pipe, buffer + offset, remaining, &transferred,
                      &overlapped);
        if (!started) {
            const DWORD error = GetLastError();
            if (error != ERROR_IO_PENDING) {
                return IoResult::Failed;
            }
            const IoResult wait =
                wait_for_overlapped(pipe, overlapped, io_event, stop_event,
                                    transferred);
            if (wait != IoResult::Complete) {
                return wait;
            }
        }
        if (transferred == 0) {
            return IoResult::Closed;
        }
        offset += transferred;
    }
    return IoResult::Complete;
}

} // namespace

struct CoreBridge::Impl {
    ipc::AdapterLuid adapter_luid;
    uint32_t process_id;
    std::wstring pipe_name;
    HANDLE stop_event = nullptr;
    std::atomic<bool> started{false};
    std::thread worker;
    mutable std::shared_mutex snapshot_mutex;
    BridgeSnapshot snapshot;

    Impl(ipc::AdapterLuid luid_value, uint32_t pid, std::string name)
        : adapter_luid(luid_value),
          process_id(pid),
          pipe_name(widen_ascii(name)) {
        stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~Impl() {
        request_stop();
        join_worker();
        if (stop_event != nullptr) {
            CloseHandle(stop_event);
        }
    }

    void request_stop() noexcept {
        if (stop_event != nullptr) {
            SetEvent(stop_event);
        }
    }

    void join_worker() noexcept {
        if (worker.joinable()) {
            worker.join();
        }
        started.store(false, std::memory_order_release);
    }

    BridgeSnapshot read_snapshot() const noexcept {
        std::shared_lock lock(snapshot_mutex);
        return snapshot;
    }

    void set_disconnected() noexcept {
        std::unique_lock lock(snapshot_mutex);
        snapshot.connected = false;
        snapshot.has_surface = false;
        snapshot.generation = 0;
        snapshot.slot0_handle = 0;
        snapshot.slot1_handle = 0;
        snapshot.shm_name.clear();
        snapshot.last_heartbeat = {};
    }

    bool stop_requested() const noexcept {
        return stop_event == nullptr ||
               WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0;
    }

    bool handle_message(const ipc::Message &message) noexcept {
        if (const auto *ack = std::get_if<ipc::HelloAck>(&message)) {
            if (ack->status != 0 ||
                (ack->transport == ipc::TransportMode::SharedTexture &&
                 ack->adapter_luid != adapter_luid) ||
                !ipc::detail::valid_transport(ack->transport)) {
                set_disconnected();
                return false;
            }
            return true;
        }
        if (const auto *surface = std::get_if<ipc::SurfaceReady>(&message)) {
            if (!ipc::detail::valid_transport(surface->transport)) {
                set_disconnected();
                return false;
            }
            std::unique_lock lock(snapshot_mutex);
            snapshot.adapter_luid = adapter_luid;
            snapshot.has_surface = true;
            snapshot.generation = surface->generation;
            snapshot.slot0_handle = surface->slot0_handle;
            snapshot.slot1_handle = surface->slot1_handle;
            snapshot.shm_name.clear();
            snapshot.transport = surface->transport;
            snapshot.width = surface->width;
            snapshot.height = surface->height;
            snapshot.format = surface->format;
            snapshot.stride = 0;
            snapshot.slot_count = ipc::kSharedSlotCount;
            snapshot.connected = false;
            snapshot.last_heartbeat = {};
            return true;
        }
        if (const auto *shm = std::get_if<ipc::CpuShmReady>(&message)) {
            std::unique_lock lock(snapshot_mutex);
            snapshot.adapter_luid = adapter_luid;
            snapshot.has_surface = true;
            snapshot.generation = shm->generation;
            snapshot.slot0_handle = 0;
            snapshot.slot1_handle = 0;
            snapshot.shm_name = shm->shm_name;
            snapshot.transport = ipc::TransportMode::CpuShm;
            snapshot.width = shm->width;
            snapshot.height = shm->height;
            snapshot.format = shm->format;
            snapshot.stride = shm->stride;
            snapshot.slot_count = shm->slot_count;
            snapshot.connected = false;
            snapshot.last_heartbeat = {};
            return true;
        }
        if (const auto *heartbeat = std::get_if<ipc::Heartbeat>(&message)) {
            std::unique_lock lock(snapshot_mutex);
            if (!snapshot.has_surface ||
                heartbeat->slot_index >= snapshot.slot_count ||
                heartbeat->transport != snapshot.transport ||
                !ipc::detail::valid_transport(heartbeat->transport)) {
                snapshot.connected = false;
                return false;
            }
            snapshot.connected = heartbeat->core_healthy;
            snapshot.frame_sequence = heartbeat->frame_seq;
            snapshot.slot_index = heartbeat->slot_index;
            snapshot.frame_state = heartbeat->frame_state;
            snapshot.last_heartbeat = std::chrono::steady_clock::now();
            return true;
        }
        if (const auto *release = std::get_if<ipc::ReleaseSurface>(&message)) {
            std::unique_lock lock(snapshot_mutex);
            if (snapshot.generation == release->generation) {
                snapshot.connected = false;
                snapshot.has_surface = false;
                snapshot.generation = 0;
                snapshot.slot0_handle = 0;
                snapshot.slot1_handle = 0;
                snapshot.shm_name.clear();
            }
            return true;
        }
        if (std::holds_alternative<ipc::ErrorMessage>(message)) {
            set_disconnected();
            return false;
        }
        return std::holds_alternative<ipc::HelloHost>(message);
    }

    void serve_connection(HANDLE pipe, HANDLE io_event) noexcept {
        const uint64_t nonce =
            (static_cast<uint64_t>(GetTickCount64()) << 32) ^
            static_cast<uint64_t>(GetCurrentProcessId()) ^
            static_cast<uint64_t>(reinterpret_cast<uintptr_t>(pipe)) ^ 1ull;
        const ipc::Message hello = ipc::HelloHost{
            33,
            0,
            3,
            adapter_luid,
            process_id,
            nonce,
        };
        const auto encoded = ipc::encode_message(hello);
        if (!encoded.has_value() ||
            write_exact(pipe, encoded->data(), encoded->size(), io_event,
                        stop_event) != IoResult::Complete) {
            return;
        }

        std::array<uint8_t, ipc::kHeaderLength> header{};
        while (!stop_requested()) {
            if (read_exact(pipe, header.data(), header.size(), io_event,
                           stop_event) != IoResult::Complete) {
                return;
            }
            const size_t payload_length =
                ipc::detail::get_u32(header.data() + 8);
            if (payload_length > ipc::kMaxPayloadLength) {
                return;
            }
            std::vector<uint8_t> frame(ipc::kHeaderLength + payload_length);
            std::copy(header.begin(), header.end(), frame.begin());
            if (payload_length > 0 &&
                read_exact(pipe, frame.data() + ipc::kHeaderLength,
                           payload_length, io_event,
                           stop_event) != IoResult::Complete) {
                return;
            }
            const auto decoded =
                ipc::decode_frame(frame.data(), frame.size());
            if (!decoded.has_value() || !handle_message(*decoded)) {
                return;
            }
        }
    }

    void worker_loop() noexcept {
        try {
            HANDLE io_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (io_event == nullptr) {
                return;
            }
            while (!stop_requested()) {
                HANDLE pipe = CreateFileW(
                    pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                    nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
                if (pipe == INVALID_HANDLE_VALUE) {
                    WaitForSingleObject(stop_event, kReconnectDelayMs);
                    continue;
                }
                serve_connection(pipe, io_event);
                set_disconnected();
                CloseHandle(pipe);
                if (!stop_requested()) {
                    WaitForSingleObject(stop_event, kReconnectDelayMs);
                }
            }
            CloseHandle(io_event);
        } catch (...) {
            set_disconnected();
        }
    }
};

CoreBridge::CoreBridge(ipc::AdapterLuid adapter_luid, uint32_t process_id,
                       std::string pipe_name)
    : impl_(std::make_unique<Impl>(adapter_luid, process_id,
                                   std::move(pipe_name))) {}

CoreBridge::~CoreBridge() {
    stop();
}

bool CoreBridge::start() noexcept {
    try {
        if (impl_->stop_event == nullptr ||
            impl_->started.exchange(true, std::memory_order_acq_rel)) {
            return impl_->stop_event != nullptr;
        }
        impl_->worker = std::thread([this]() { impl_->worker_loop(); });
        return true;
    } catch (...) {
        impl_->started.store(false, std::memory_order_release);
        return false;
    }
}

void CoreBridge::stop() noexcept {
    if (impl_ != nullptr) {
        impl_->request_stop();
        impl_->join_worker();
        impl_->set_disconnected();
    }
}

BridgeSnapshot CoreBridge::snapshot() const noexcept {
    return impl_ == nullptr ? BridgeSnapshot{} : impl_->read_snapshot();
}

} // namespace rm::bridge

#else

namespace rm::bridge {

struct CoreBridge::Impl {
    BridgeSnapshot snapshot;
};

CoreBridge::CoreBridge(ipc::AdapterLuid adapter_luid, uint32_t process_id,
                       std::string pipe_name)
    : impl_(std::make_unique<Impl>()) {
    (void)adapter_luid;
    (void)process_id;
    (void)pipe_name;
}

CoreBridge::~CoreBridge() = default;

bool CoreBridge::start() noexcept {
    // The portable graphics path is ready for CpuShm frames. A non-Windows
    // control-channel implementation will replace this inert bridge stub.
    return true;
}

void CoreBridge::stop() noexcept {}

BridgeSnapshot CoreBridge::snapshot() const noexcept {
    return impl_ == nullptr ? BridgeSnapshot{} : impl_->snapshot;
}

} // namespace rm::bridge

#endif
