/*
 * RealMask bridge client lifecycle and thread-safe snapshot interface. The
 * implementation owns one background pipe thread and never calls OBS graphics
 * APIs; rendering code only reads immutable snapshots.
 */

#pragma once

#include "protocol.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

namespace rm::bridge {

inline constexpr auto kStandbyTimeout = std::chrono::milliseconds(400);

struct BridgeSnapshot {
    bool connected = false;
    bool has_surface = false;
    ipc::AdapterLuid adapter_luid;
    uint64_t generation = 0;
    uint64_t slot0_handle = 0;
    uint64_t slot1_handle = 0;
    std::string shm_name;
    ipc::TransportMode transport = ipc::TransportMode::SharedTexture;
    uint16_t width = 1280;
    uint16_t height = 720;
    uint16_t format = ipc::kSurfaceFormatBgra8Unorm;
    uint32_t stride = 0;
    uint8_t slot_count = ipc::kSharedSlotCount;
    uint64_t frame_sequence = 0;
    uint8_t slot_index = 0;
    ipc::FrameState frame_state = ipc::FrameState::Standby;
    std::chrono::steady_clock::time_point last_heartbeat{};

    bool heartbeat_fresh(std::chrono::steady_clock::time_point now) const {
        if (!connected || !has_surface || last_heartbeat ==
                                                 std::chrono::steady_clock::
                                                     time_point{}) {
            return false;
        }
        return now >= last_heartbeat &&
               now - last_heartbeat <= kStandbyTimeout;
    }
};

class CoreBridge {
  public:
    CoreBridge(ipc::AdapterLuid adapter_luid, uint32_t process_id,
               std::string pipe_name = R"(\\.\pipe\realmask_obs_bridge_v1)");
    ~CoreBridge();

    CoreBridge(const CoreBridge &) = delete;
    CoreBridge &operator=(const CoreBridge &) = delete;
    CoreBridge(CoreBridge &&) = delete;
    CoreBridge &operator=(CoreBridge &&) = delete;

    bool start() noexcept;
    void stop() noexcept;
    BridgeSnapshot snapshot() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rm::bridge
