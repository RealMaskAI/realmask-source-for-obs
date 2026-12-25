#include "graphics_common.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <limits>

namespace rm::graphics {

struct PlatformGraphics::Impl {
    int fd = -1;
    const uint8_t *mapping = nullptr;
    size_t mapping_size = 0;
    size_t slot_size = 0;
    uint32_t stride = 0;
    uint8_t slot_count = 0;
    gs_texture_t *texture = nullptr;

    void close() noexcept {
        if (texture != nullptr) {
            gs_texture_destroy(texture);
            texture = nullptr;
        }
        if (mapping != nullptr) {
            munmap(const_cast<uint8_t *>(mapping), mapping_size);
            mapping = nullptr;
        }
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
        mapping_size = 0;
        slot_size = 0;
        stride = 0;
        slot_count = 0;
    }
};

bool read_obs_adapter_luid(ipc::AdapterLuid &luid) noexcept {
    luid = {};
    return true;
}

uint32_t current_process_id() noexcept {
    return static_cast<uint32_t>(getpid());
}

PlatformGraphics::PlatformGraphics() : impl_(std::make_unique<Impl>()) {}

PlatformGraphics::~PlatformGraphics() {
    close_surface();
}

bool PlatformGraphics::open_surface(
    const bridge::BridgeSnapshot &snapshot) noexcept {
    close_surface();
    // TODO: Add an IOSurface-backed zero-copy transport when the core exports
    // IOSurface identifiers. CpuShm remains the portable fallback.
    if (snapshot.transport != ipc::TransportMode::CpuShm ||
        snapshot.shm_name.empty() || snapshot.slot_count == 0 ||
        snapshot.stride < static_cast<uint32_t>(snapshot.width) * 4u) {
        return false;
    }
    const size_t slot_size =
        static_cast<size_t>(snapshot.stride) * snapshot.height;
    if (slot_size == 0 ||
        slot_size > std::numeric_limits<size_t>::max() / snapshot.slot_count) {
        return false;
    }
    const size_t mapping_size = slot_size * snapshot.slot_count;
    int fd = shm_open(snapshot.shm_name.c_str(), O_RDONLY, 0);
    if (fd < 0) {
        fd = ::open(snapshot.shm_name.c_str(), O_RDONLY);
    }
    if (fd < 0) {
        return false;
    }
    struct stat metadata {};
    if (fstat(fd, &metadata) != 0 || metadata.st_size < 0 ||
        static_cast<uint64_t>(metadata.st_size) < mapping_size) {
        ::close(fd);
        return false;
    }
    void *mapping =
        mmap(nullptr, mapping_size, PROT_READ, MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        ::close(fd);
        return false;
    }
    gs_texture_t *texture = gs_texture_create(
        snapshot.width, snapshot.height, GS_BGRA_UNORM, 1, nullptr, 0);
    if (texture == nullptr) {
        munmap(mapping, mapping_size);
        ::close(fd);
        return false;
    }
    impl_->fd = fd;
    impl_->mapping = static_cast<const uint8_t *>(mapping);
    impl_->mapping_size = mapping_size;
    impl_->slot_size = slot_size;
    impl_->stride = snapshot.stride;
    impl_->slot_count = snapshot.slot_count;
    impl_->texture = texture;
    return true;
}

void PlatformGraphics::close_surface() noexcept {
    if (impl_ != nullptr) {
        impl_->close();
    }
}

gs_texture_t *PlatformGraphics::acquire_texture(uint8_t slot_index,
                                                uint32_t timeout_ms) noexcept {
    (void)timeout_ms;
    if (impl_ == nullptr || impl_->texture == nullptr ||
        slot_index >= impl_->slot_count) {
        return nullptr;
    }
    gs_texture_set_image(impl_->texture,
                         impl_->mapping + impl_->slot_size * slot_index,
                         impl_->stride, false);
    return impl_->texture;
}

void PlatformGraphics::release_texture(uint8_t slot_index) noexcept {
    (void)slot_index;
}

} // namespace rm::graphics
