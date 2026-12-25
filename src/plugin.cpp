/*
 * GPL-2.0-or-later OBS thin source plugin. It registers one video input that
 * draws a platform frame transport from the separate RealMask core process,
 * or a locally generated standby texture when the core is absent or stale.
 * It contains no model loading, identity data, authorization, or inference.
 */

#include "bridge.hpp"
#include "graphics_common.hpp"

#include <graphics/graphics.h>
#include <obs-module.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>

OBS_DECLARE_MODULE()

namespace {

constexpr uint32_t kOutputWidth = 1280;
constexpr uint32_t kOutputHeight = 720;
constexpr uint32_t kSyncTimeoutMs = 3;

class GraphicsGuard {
  public:
    GraphicsGuard() noexcept { obs_enter_graphics(); }
    ~GraphicsGuard() { obs_leave_graphics(); }

    GraphicsGuard(const GraphicsGuard &) = delete;
    GraphicsGuard &operator=(const GraphicsGuard &) = delete;
};

struct SourceContext {
    rm::bridge::CoreBridge bridge;
    uint32_t width = kOutputWidth;
    uint32_t height = kOutputHeight;
    gs_texture_t *standby = nullptr;
    rm::graphics::PlatformGraphics platform;
    gs_texture_t *cached_persona = nullptr;
    uint64_t opened_generation = 0;

    SourceContext(rm::ipc::AdapterLuid luid, uint32_t process_id)
        : bridge(luid, process_id) {}

    void destroy_textures() noexcept {
        platform.close_surface();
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
        platform.close_surface();
        opened_generation = 0;
        if (!platform.open_surface(snapshot)) {
            return false;
        }
        release_cached_persona();
        width = snapshot.width;
        height = snapshot.height;
        opened_generation = snapshot.generation;
        return true;
    }

    void draw_standby() noexcept {
        if (standby == nullptr) {
            try {
                standby = rm::graphics::create_standby_texture();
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
            if (opened_generation != 0) {
                platform.close_surface();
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

        // Drain all slots every render tick. Consume whichever slot has a
        // readable frame so a lagging heartbeat cannot strand a producer slot;
        // copy the displayed frame for a short, heartbeat-backed hold.
        const size_t slot_count = std::max<size_t>(snapshot.slot_count, 1);
        const size_t slots_to_read =
            snapshot.transport == rm::ipc::TransportMode::CpuShm ? 1
                                                                 : slot_count;
        for (size_t offset = 0; offset < slots_to_read; ++offset) {
            const size_t index = (current_slot + offset) % slot_count;
            const uint32_t timeout =
                index == current_slot ? kSyncTimeoutMs : 0;
            gs_texture_t *texture = platform.acquire_texture(
                static_cast<uint8_t>(index), timeout);
            if (texture == nullptr) {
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
            platform.release_texture(static_cast<uint8_t>(index));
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
            if (!rm::graphics::read_obs_adapter_luid(luid)) {
                return nullptr;
            }
        }
        auto context = std::make_unique<SourceContext>(
            luid, rm::graphics::current_process_id());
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
