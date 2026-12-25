#include "graphics_common.hpp"

#include <windows.h>

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <array>

namespace rm::graphics {

namespace {
inline constexpr uint64_t kPluginReadKey = 1;
inline constexpr uint64_t kCoreWriteKey = 0;
} // namespace

struct PlatformGraphics::Impl {
    std::array<gs_texture_t *, ipc::kSharedSlotCount> textures{nullptr,
                                                               nullptr};

    void close() noexcept {
        for (auto *&texture : textures) {
            if (texture != nullptr) {
                gs_texture_destroy(texture);
                texture = nullptr;
            }
        }
    }
};

bool read_obs_adapter_luid(ipc::AdapterLuid &luid) noexcept {
    if (gs_get_device_type() != GS_DEVICE_DIRECT3D_11) {
        return false;
    }
    auto *device = static_cast<ID3D11Device *>(gs_get_device_obj());
    if (device == nullptr) {
        return false;
    }
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi_device)))) {
        return false;
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgi_device->GetAdapter(&adapter))) {
        return false;
    }
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(adapter->GetDesc(&desc))) {
        return false;
    }
    luid.low_part = desc.AdapterLuid.LowPart;
    luid.high_part = desc.AdapterLuid.HighPart;
    return true;
}

uint32_t current_process_id() noexcept {
    return static_cast<uint32_t>(GetCurrentProcessId());
}

PlatformGraphics::PlatformGraphics() : impl_(std::make_unique<Impl>()) {}

PlatformGraphics::~PlatformGraphics() {
    close_surface();
}

bool PlatformGraphics::open_surface(
    const bridge::BridgeSnapshot &snapshot) noexcept {
    close_surface();
    if (snapshot.transport != ipc::TransportMode::SharedTexture) {
        return false;
    }
    const std::array<uint64_t, ipc::kSharedSlotCount> handles{
        snapshot.slot0_handle, snapshot.slot1_handle};
    for (size_t index = 0; index < handles.size(); ++index) {
        if (handles[index] == 0) {
            continue;
        }
        impl_->textures[index] =
            gs_texture_open_nt_shared(static_cast<uint32_t>(handles[index]));
        CloseHandle(reinterpret_cast<HANDLE>(
            static_cast<uintptr_t>(handles[index])));
    }
    if (impl_->textures[0] == nullptr || impl_->textures[1] == nullptr) {
        close_surface();
        return false;
    }
    return true;
}

void PlatformGraphics::close_surface() noexcept {
    if (impl_ != nullptr) {
        impl_->close();
    }
}

gs_texture_t *PlatformGraphics::acquire_texture(uint8_t slot_index,
                                                uint32_t timeout_ms) noexcept {
    if (impl_ == nullptr || slot_index >= impl_->textures.size()) {
        return nullptr;
    }
    gs_texture_t *texture = impl_->textures[slot_index];
    if (texture == nullptr ||
        gs_texture_acquire_sync(texture, kPluginReadKey, timeout_ms) != 0) {
        return nullptr;
    }
    return texture;
}

void PlatformGraphics::release_texture(uint8_t slot_index) noexcept {
    if (impl_ != nullptr && slot_index < impl_->textures.size() &&
        impl_->textures[slot_index] != nullptr) {
        gs_texture_release_sync(impl_->textures[slot_index], kCoreWriteKey);
    }
}

} // namespace rm::graphics
