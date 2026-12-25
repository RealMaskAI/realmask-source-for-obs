/*
 * Minimal graphics declarations used only by the plugin syntax-check target.
 * Signatures match the OBS 33.0.3 public graphics.h calls used by plugin.cpp.
 */

#pragma once

#include <cstdint>

struct gs_texture_t;

inline constexpr int GS_DEVICE_DIRECT3D_11 = 2;
inline constexpr int GS_RGBA = 3;
inline constexpr int GS_BGRA_UNORM = 21;

int gs_get_device_type();
void *gs_get_device_obj();
gs_texture_t *gs_texture_create(std::uint32_t width, std::uint32_t height,
                                int color_format, std::uint32_t levels,
                                const std::uint8_t **data,
                                std::uint32_t flags);
void gs_texture_destroy(gs_texture_t *texture);
void gs_texture_set_image(gs_texture_t *texture, const std::uint8_t *data,
                          std::uint32_t linesize, bool invert);
void gs_copy_texture(gs_texture_t *dst, gs_texture_t *src);
gs_texture_t *gs_texture_open_nt_shared(std::uint32_t handle);
int gs_texture_acquire_sync(gs_texture_t *texture, std::uint64_t key,
                            std::uint32_t timeout_ms);
int gs_texture_release_sync(gs_texture_t *texture, std::uint64_t key);
