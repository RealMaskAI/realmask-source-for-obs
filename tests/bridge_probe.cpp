/*
 * Integration probe for the plugin named-pipe and shared-texture client. It
 * connects to a real core process, opens both NT shared textures on the same
 * D3D11 adapter LUID, and performs the plugin's 1 -> 0 keyed-mutex cycle.
 */

#include "bridge.hpp"

#include <windows.h>

#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <utility>

namespace {

template <typename T> class Com {
  public:
    Com() = default;
    ~Com() { reset(); }
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    Com(Com &&other) noexcept : value_(other.detach()) {}
    Com &operator=(Com &&other) noexcept {
        if (this != &other) {
            reset(other.detach());
        }
        return *this;
    }

    T *get() const { return value_; }
    T *operator->() const { return value_; }
    T **put() {
        reset();
        return &value_;
    }
    T *detach() {
        T *value = value_;
        value_ = nullptr;
        return value;
    }
    void reset(T *value = nullptr) {
        if (value_ != nullptr) {
            value_->Release();
        }
        value_ = value;
    }

  private:
    T *value_ = nullptr;
};

struct SharedConsumer {
    Com<ID3D11Texture2D> textures[2];
    Com<IDXGIKeyedMutex> mutexes[2];
    uint64_t generation = 0;

    void reset() {
        for (size_t index = 0; index < 2; ++index) {
            mutexes[index].reset();
            textures[index].reset();
        }
        generation = 0;
    }
};

bool create_device(rm::ipc::AdapterLuid luid, Com<ID3D11Device1> &device1) {
    Com<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())))) {
        return false;
    }
    Com<IDXGIAdapter1> selected;
    for (UINT index = 0; index < 64; ++index) {
        Com<IDXGIAdapter1> adapter;
        const HRESULT result = factory->EnumAdapters1(index, adapter.put());
        if (result == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (FAILED(result)) {
            return false;
        }
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc))) {
            continue;
        }
        if (desc.AdapterLuid.LowPart == luid.low_part &&
            desc.AdapterLuid.HighPart == luid.high_part) {
            selected = std::move(adapter);
            break;
        }
    }
    if (selected.get() == nullptr) {
        return false;
    }

    Com<ID3D11Device> device;
    Com<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(
            selected.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1, D3D11_SDK_VERSION,
            device.put(), nullptr, context.put()))) {
        return false;
    }
    return SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(device1.put())));
}

bool open_surface(ID3D11Device1 *device, uint64_t handle_value,
                  Com<ID3D11Texture2D> &texture,
                  Com<IDXGIKeyedMutex> &mutex) {
    if (handle_value == 0) {
        return false;
    }
    const HANDLE handle = reinterpret_cast<HANDLE>(
        static_cast<uintptr_t>(handle_value));
    const HRESULT opened = device->OpenSharedResource1(
        handle, __uuidof(ID3D11Texture2D),
        reinterpret_cast<void **>(texture.put()));
    CloseHandle(handle);
    if (FAILED(opened)) {
        return false;
    }
    return SUCCEEDED(texture->QueryInterface(IID_PPV_ARGS(mutex.put())));
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 5) {
        std::cerr << "usage: bridge-probe PIPE LUID_LOW LUID_HIGH DURATION_MS\n";
        return 2;
    }
    const std::uint32_t low =
        static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 0));
    const auto high = static_cast<std::int32_t>(
        std::strtol(argv[3], nullptr, 0));
    const auto duration = std::chrono::milliseconds(
        std::strtoull(argv[4], nullptr, 10));
    const rm::ipc::AdapterLuid luid{low, high};

    Com<ID3D11Device1> device;
    if (!create_device(luid, device)) {
        std::cerr << "failed to create D3D11 device on requested LUID\n";
        return 4;
    }

    rm::bridge::CoreBridge bridge(
        luid,
        static_cast<std::uint32_t>(GetCurrentProcessId()), argv[1]);
    if (!bridge.start()) {
        std::cerr << "failed to start bridge worker\n";
        return 3;
    }

    rm::bridge::BridgeSnapshot initial;
    bool connected = false;
    bool sequence_advanced = false;
    std::uint64_t first_sequence = 0;
    std::uint64_t heartbeat_count = 0;
    std::uint64_t consumer_cycles = 0;
    SharedConsumer consumer;
    const auto deadline = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto snapshot = bridge.snapshot();
        if (snapshot.has_surface && snapshot.generation != consumer.generation) {
            consumer.reset();
            const bool slot0_opened =
                open_surface(device.get(), snapshot.slot0_handle,
                             consumer.textures[0], consumer.mutexes[0]);
            const bool slot1_opened =
                open_surface(device.get(), snapshot.slot1_handle,
                             consumer.textures[1], consumer.mutexes[1]);
            if (slot0_opened && slot1_opened) {
                consumer.generation = snapshot.generation;
            } else {
                consumer.reset();
            }
        }
        if (consumer.generation != 0) {
            for (size_t index = 0; index < 2; ++index) {
                if (consumer.mutexes[index].get() == nullptr) {
                    continue;
                }
                if (consumer.mutexes[index]->AcquireSync(1, 0) == S_OK) {
                    consumer.mutexes[index]->ReleaseSync(0);
                    ++consumer_cycles;
                }
            }
        }
        if (snapshot.connected && snapshot.has_surface) {
            if (!connected) {
                initial = snapshot;
                first_sequence = snapshot.frame_sequence;
                connected = snapshot.slot0_handle != 0 &&
                            snapshot.slot1_handle != 0 &&
                            snapshot.generation != 0 &&
                            snapshot.width == 1280 && snapshot.height == 720;
            }
            if (snapshot.frame_sequence != first_sequence) {
                sequence_advanced = true;
            }
            ++heartbeat_count;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    bridge.stop();

    std::cout << "connected=" << (connected ? "true" : "false")
              << " sequence_advanced=" << (sequence_advanced ? "true" : "false")
              << " heartbeat_samples=" << heartbeat_count
              << " consumer_cycles=" << consumer_cycles
              << " generation=" << initial.generation
              << " slot0=" << initial.slot0_handle
              << " slot1=" << initial.slot1_handle << "\n";
    return connected && sequence_advanced && consumer_cycles >= 10 ? 0 : 1;
}
