/*
 * Minimal OBS 33 interface declarations used only by the plugin syntax-check
 * target when the official libobs development package is not installed.
 */

#pragma once

#include <cstdint>

struct gs_effect_t;
struct obs_data_t;
struct obs_module_t;
struct obs_source_t;

enum obs_source_type : std::uint32_t {
    OBS_SOURCE_TYPE_INPUT = 1,
};

inline constexpr std::uint32_t OBS_SOURCE_VIDEO = 1u << 1;
inline constexpr std::uint32_t OBS_SOURCE_CUSTOM_DRAW = 1u << 5;

struct obs_source_info {
    const char *id;
    std::uint32_t type;
    std::uint32_t output_flags;
    const char *(*get_name)(void *data);
    void *(*create)(obs_data_t *settings, obs_source_t *source);
    void (*destroy)(void *data);
    std::uint32_t (*get_width)(void *data);
    std::uint32_t (*get_height)(void *data);
    void (*video_render)(void *data, gs_effect_t *effect);
};

#if defined(_WIN32)
#define MODULE_EXPORT extern "C" __declspec(dllexport)
#else
#define MODULE_EXPORT extern "C"
#endif

#define OBS_DECLARE_MODULE()

void obs_register_source(const obs_source_info *info);
void obs_enter_graphics();
void obs_leave_graphics();
void obs_source_draw(gs_texture_t *image, int x, int y, std::uint32_t cx,
                     std::uint32_t cy, bool flip);
