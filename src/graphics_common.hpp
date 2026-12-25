/*
 * Portable OBS graphics helpers and the platform frame-transport interface.
 * Platform implementations own shared-handle or CPU shared-memory resources.
 */

#pragma once

#include "bridge.hpp"

#include <graphics/graphics.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace rm::graphics {

inline constexpr uint32_t kStandbyTextureWidth = 256;
inline constexpr uint32_t kStandbyTextureHeight = 144;

inline void put_pixel(std::vector<uint8_t> &pixels, uint32_t width,
                      uint32_t height, uint32_t x, uint32_t y,
                      std::array<uint8_t, 4> color) {
    if (x >= width || y >= height) {
        return;
    }
    const size_t index = (static_cast<size_t>(y) * width + x) * 4;
    std::copy(color.begin(), color.end(),
              pixels.begin() + static_cast<ptrdiff_t>(index));
}

inline void fill_rect(std::vector<uint8_t> &pixels, uint32_t width,
                      uint32_t height, uint32_t x, uint32_t y,
                      uint32_t rect_width, uint32_t rect_height,
                      std::array<uint8_t, 4> color) {
    const uint32_t x_end = std::min(width, x + rect_width);
    const uint32_t y_end = std::min(height, y + rect_height);
    for (uint32_t py = std::min(y, height); py < y_end; ++py) {
        for (uint32_t px = std::min(x, width); px < x_end; ++px) {
            put_pixel(pixels, width, height, px, py, color);
        }
    }
}

inline gs_texture_t *create_standby_texture() {
    std::vector<uint8_t> pixels(
        static_cast<size_t>(kStandbyTextureWidth) * kStandbyTextureHeight * 4,
        0);
    for (uint32_t y = 0; y < kStandbyTextureHeight; ++y) {
        for (uint32_t x = 0; x < kStandbyTextureWidth; ++x) {
            const uint8_t accent = static_cast<uint8_t>(
                (x * 18 / kStandbyTextureWidth +
                 y * 14 / kStandbyTextureHeight) /
                2);
            put_pixel(pixels, kStandbyTextureWidth, kStandbyTextureHeight, x,
                      y,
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

bool read_obs_adapter_luid(ipc::AdapterLuid &luid) noexcept;
uint32_t current_process_id() noexcept;

class PlatformGraphics {
  public:
    PlatformGraphics();
    ~PlatformGraphics();

    PlatformGraphics(const PlatformGraphics &) = delete;
    PlatformGraphics &operator=(const PlatformGraphics &) = delete;

    bool open_surface(const bridge::BridgeSnapshot &snapshot) noexcept;
    void close_surface() noexcept;
    gs_texture_t *acquire_texture(uint8_t slot_index,
                                  uint32_t timeout_ms) noexcept;
    void release_texture(uint8_t slot_index) noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace rm::graphics
