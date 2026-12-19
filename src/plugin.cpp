/*
 * GPL-2.0-or-later OBS thin source plugin. It registers one video input that
 * draws a same-adapter shared texture from the separate RealMask core process,
 * or a locally generated standby texture when the core is absent or stale.
 * It contains no model loading, identity data, authorization, or inference.
 */

#include "bridge.hpp"

#include <graphics/graphics.h>
#include <obs-module.h>

#include <windows.h>

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

OBS_DECLARE_MODULE()

namespace {

constexpr uint32_t kOutputWidth = 1280;
constexpr uint32_t kOutputHeight = 720;
constexpr uint32_t kStandbyTextureWidth = 256;
constexpr uint32_t kStandbyTextureHeight = 144;
constexpr uint32_t kSyncTimeoutMs = 3;
constexpr uint64_t kPluginReadKey = 1;
constexpr uint64_t kCoreWriteKey = 0;

class GraphicsGuard {
  public:
    GraphicsGuard() noexcept { obs_enter_graphics(); }
    ~GraphicsGuard() { obs_leave_graphics(); }

    GraphicsGuard(const GraphicsGuard &) = delete;
    GraphicsGuard &operator=(const GraphicsGuard &) = delete;
};

bool read_obs_adapter_luid(rm::ipc::AdapterLuid &luid) noexcept {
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

void put_pixel(std::vector<uint8_t> &pixels, uint32_t width, uint32_t height,
               uint32_t x, uint32_t y, std::array<uint8_t, 4> color) {
    if (x >= width || y >= height) {
        return;
    }
    const size_t index = (static_cast<size_t>(y) * width + x) * 4;
    std::copy(color.begin(), color.end(), pixels.begin() +
                                              static_cast<ptrdiff_t>(index));
}

void fill_rect(std::vector<uint8_t> &pixels, uint32_t width, uint32_t height,
               uint32_t x, uint32_t y, uint32_t rect_width,
               uint32_t rect_height, std::array<uint8_t, 4> color) {
    const uint32_t x_end = std::min(width, x + rect_width);
    const uint32_t y_end = std::min(height, y + rect_height);
    for (uint32_t py = std::min(y, height); py < y_end; ++py) {
        for (uint32_t px = std::min(x, width); px < x_end; ++px) {
            put_pixel(pixels, width, height, px, py, color);
        }
    }
}

gs_texture_t *create_standby_texture() {
    std::vector<uint8_t> pixels(
        static_cast<size_t>(kStandbyTextureWidth) * kStandbyTextureHeight * 4, 0);
    for (uint32_t y = 0; y < kStandbyTextureHeight; ++y) {
        for (uint32_t x = 0; x < kStandbyTextureWidth; ++x) {
            const uint8_t accent =
                static_cast<uint8_t>((x * 18 / kStandbyTextureWidth +
                                      y * 14 / kStandbyTextureHeight) /
                                     2);
            put_pixel(pixels, kStandbyTextureWidth, kStandbyTextureHeight, x, y,
                      {static_cast<uint8_t>(16 + accent),
                       static_cast<uint8_t>(20 + accent),
                       static_cast<uint8_t>(28 + accent), 255});
        }
    }
    fill_rect(pixels, kStandbyTextureWidth, kStandbyTextureHeight, 0, 0,
              kStandbyTextureWidth, 4, {38, 72, 205, 255});
    fill_rect(pixels, kStandbyTextureWidth, kStandbyTextureHeight, 12, 10, 1,
              kStandbyTextureHeight - 20, {246, 188, 76, 255});
    fill_rect(pixels, kStandbyTextureWidth, kStandbyTextureHeight, 24, 52,
              kStandbyTextureWidth - 38, 2, {246, 188, 76, 255});
    fill_rect(pixels, kStandbyTextureWidth, kStandbyTextureHeight, 24, 62,
              kStandbyTextureWidth - 70, 1, {154, 204, 244, 255});
    fill_rect(pixels, kStandbyTextureWidth, kStandbyTextureHeight, 24, 88,
              kStandbyTextureWidth - 92, 1, {96, 118, 140, 255});
    const uint8_t *data = pixels.data();
    return gs_texture_create(kStandbyTextureWidth, kStandbyTextureHeight,
                             GS_RGBA, 1, &data, 0);
}

struct SourceContext {
    rm::bridge::CoreBridge bridge;
    uint32_t width = kOutputWidth;
    uint32_t height = kOutputHeight;
    gs_texture_t *standby = nullptr;
    std::array<gs_texture_t *, 2> shared{nullptr, nullptr};
    gs_texture_t *cached_persona = nullptr;
    uint64_t opened_generation = 0;

    SourceContext(rm::ipc::AdapterLuid luid, uint32_t process_id)
        : bridge(luid, process_id) {}

    void release_shared_textures() noexcept {
        for (auto *&texture : shared) {
            if (texture != nullptr) {
                gs_texture_destroy(texture);
                texture = nullptr;
            }
        }
    }

    void destroy_textures() noexcept {
        release_shared_textures();
        release_cached_persona();
        if (standby != nullptr) {
            gs_texture_destroy(standby);
            standby = nullptr;
        }
    }

    void release_cached_persona() noexcept {
        if (cached_persona != nullptr) {
            gs_texture_destroy(cached_persona);
            cached_persona = nullptr;
        }
    }

    gs_texture_t *ensure_cached_persona() noexcept {
        if (cached_persona == nullptr) {
            cached_persona = gs_texture_create(width, height, GS_BGRA_UNORM,
                                               1, nullptr, 0);
        }
        return cached_persona;
    }

    bool open_surface_generation(
        const rm::bridge::BridgeSnapshot &snapshot) noexcept {
        release_shared_textures();
        opened_generation = 0;
        const std::array<uint64_t, 2> handles{snapshot.slot0_handle,
                                              snapshot.slot1_handle};
        for (size_t index = 0; index < handles.size(); ++index) {
            const uint64_t handle_value = handles[index];
            if (handle_value != 0) {
                shared[index] = gs_texture_open_nt_shared(
                    static_cast<uint32_t>(handle_value));
                CloseHandle(reinterpret_cast<HANDLE>(
                    static_cast<uintptr_t>(handle_value)));
            }
        }
        if (shared[0] == nullptr || shared[1] == nullptr) {
            release_shared_textures();
            return false;
        }
        opened_generation = snapshot.generation;
        return true;
    }

    void draw_standby() noexcept {
        if (standby == nullptr) {
            try {
                standby = create_standby_texture();
            } catch (...) {
                return;
            }
        }
        if (standby != nullptr) {
            obs_source_draw(standby, 0, 0, width, height, false);
        }
    }

    void render() noexcept {
        const auto snapshot = bridge.snapshot();
        const auto now = std::chrono::steady_clock::now();
        if (!snapshot.has_surface) {
            if (opened_generation != 0 || shared[0] != nullptr ||
                shared[1] != nullptr) {
                release_shared_textures();
                opened_generation = 0;
            }
            release_cached_persona();
            draw_standby();
            return;
        }
        if (snapshot.generation != opened_generation) {
            if (!open_surface_generation(snapshot)) {
                draw_standby();
                return;
            }
        }

        const size_t current_slot = std::min<size_t>(snapshot.slot_index, 1);
        const bool persona_ready =
            snapshot.heartbeat_fresh(now) &&
            (snapshot.frame_state == rm::ipc::FrameState::Persona ||
             snapshot.frame_state == rm::ipc::FrameState::Hold);
        bool drew_persona = false;

        // Drain both slots every render tick. Consume whichever slot has a
        // readable frame so a lagging heartbeat cannot strand a producer slot;
        // copy the displayed frame for a short, heartbeat-backed hold.
        for (size_t offset = 0; offset < shared.size(); ++offset) {
            const size_t index = (current_slot + offset) % shared.size();
            gs_texture_t *texture = shared[index];
            if (texture == nullptr) {
                continue;
            }
            const uint32_t timeout =
                index == current_slot ? kSyncTimeoutMs : 0;
            if (gs_texture_acquire_sync(texture, kPluginReadKey, timeout) != 0) {
                continue;
            }
            if (persona_ready && !drew_persona) {
                obs_source_draw(texture, 0, 0, width, height, false);
                if (gs_texture_t *cache = ensure_cached_persona();
                    cache != nullptr) {
                    gs_copy_texture(cache, texture);
                }
                drew_persona = true;
            }
            gs_texture_release_sync(texture, kCoreWriteKey);
        }

        if (!drew_persona) {
            if (persona_ready && ensure_cached_persona() != nullptr) {
                obs_source_draw(cached_persona, 0, 0, width, height, false);
            } else {
                draw_standby();
            }
        }
    }
};

void *source_create(obs_data_t *settings, obs_source_t *source) noexcept {
    (void)settings;
    (void)source;
    try {
        rm::ipc::AdapterLuid luid;
        {
            GraphicsGuard graphics;
            if (!read_obs_adapter_luid(luid)) {
                return nullptr;
            }
        }
        auto context = std::make_unique<SourceContext>(
            luid, static_cast<uint32_t>(GetCurrentProcessId()));
        if (!context->bridge.start()) {
            return nullptr;
        }
        return context.release();
    } catch (...) {
        return nullptr;
    }
}

void source_destroy(void *data) noexcept {
    if (data == nullptr) {
        return;
    }
    std::unique_ptr<SourceContext> context(static_cast<SourceContext *>(data));
    context->bridge.stop();
    try {
        GraphicsGuard graphics;
        context->destroy_textures();
    } catch (...) {
    }
}

const char *source_get_name(void *data) noexcept {
    (void)data;
    return "RealMask Persona Output";
}

uint32_t source_get_width(void *data) noexcept {
    const auto *context = static_cast<const SourceContext *>(data);
    return context == nullptr ? kOutputWidth : context->width;
}

uint32_t source_get_height(void *data) noexcept {
    const auto *context = static_cast<const SourceContext *>(data);
    return context == nullptr ? kOutputHeight : context->height;
}

void source_video_render(void *data, gs_effect_t *effect) noexcept {
    (void)effect;
    auto *context = static_cast<SourceContext *>(data);
    if (context == nullptr) {
        return;
    }
    try {
        context->render();
    } catch (...) {
        context->draw_standby();
    }
}

obs_source_info make_source_info() {
    obs_source_info info{};
    info.id = "realmask_persona_output";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO;
    info.get_name = source_get_name;
    info.create = source_create;
    info.destroy = source_destroy;
    info.get_width = source_get_width;
    info.get_height = source_get_height;
    info.video_render = source_video_render;
    return info;
}

obs_source_info g_source_info = make_source_info();

} // namespace

MODULE_EXPORT bool obs_module_load(void) {
    obs_register_source(&g_source_info);
    return true;
}

MODULE_EXPORT void obs_module_unload(void) {}
