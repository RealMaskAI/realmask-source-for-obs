/*
 * RealMask bridge protocol v1. This file owns the language-independent binary
 * wire contract shared with the Rust core and forbids platform handle layout
 * from entering the message format. Everything is encoded little-endian.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace rm::ipc {

inline constexpr std::array<uint8_t, 4> kProtocolMagic{'R', 'M', 'O', 'B'};
inline constexpr uint16_t kProtocolVersion = 1;
inline constexpr size_t kHeaderLength = 16;
inline constexpr size_t kMaxPayloadLength = 4096;
inline constexpr uint16_t kSurfaceFormatBgra8Unorm = 87;
inline constexpr uint8_t kSharedSlotCount = 2;
inline constexpr uint16_t kHeartbeatIntervalMs = 50;
inline constexpr uint16_t kStandbyTimeoutMs = 400;

enum class MessageType : uint16_t {
    HelloHost = 1,
    HelloAck = 2,
    SurfaceReady = 3,
    Heartbeat = 4,
    ReleaseSurface = 5,
    CpuShmReady = 6,
    Error = 0x00ff,
};

enum class TransportMode : uint8_t {
    SharedTexture = 1,
    CpuShm = 2,
};

enum class FrameState : uint8_t {
    Standby = 0,
    Persona = 1,
    Hold = 2,
    Degraded = 3,
    Locked = 4,
};

struct AdapterLuid {
    uint32_t low_part = 0;
    int32_t high_part = 0;

    bool operator==(const AdapterLuid &) const = default;
};

struct HelloHost {
    uint8_t obs_major = 0;
    uint8_t obs_minor = 0;
    uint8_t obs_patch = 0;
    AdapterLuid adapter_luid;
    uint32_t process_id = 0;
    uint64_t client_nonce = 0;

    bool operator==(const HelloHost &) const = default;
};

struct HelloAck {
    uint16_t status = 0;
    TransportMode transport = TransportMode::SharedTexture;
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t format = 0;
    AdapterLuid adapter_luid;
    uint64_t server_nonce = 0;

    bool operator==(const HelloAck &) const = default;
};

struct SurfaceReady {
    uint64_t slot0_handle = 0;
    uint64_t slot1_handle = 0;
    uint64_t generation = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t format = 0;
    TransportMode transport = TransportMode::SharedTexture;

    bool operator==(const SurfaceReady &) const = default;
};

struct CpuShmReady {
    std::string shm_name;
    uint64_t generation = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    uint16_t format = 0;
    uint32_t stride = 0;
    uint8_t slot_count = 0;

    bool operator==(const CpuShmReady &) const = default;
};

struct Heartbeat {
    uint64_t frame_seq = 0;
    uint8_t slot_index = 0;
    FrameState frame_state = FrameState::Standby;
    bool core_healthy = false;
    TransportMode transport = TransportMode::SharedTexture;
    uint64_t qpc_us = 0;
    uint32_t frame_time_us = 0;
    uint32_t inference_us = 0;
    uint32_t interop_us = 0;
    uint32_t render_us = 0;

    bool operator==(const Heartbeat &) const = default;
};

struct ReleaseSurface {
    uint64_t generation = 0;
    uint16_t reason_code = 0;

    bool operator==(const ReleaseSurface &) const = default;
};

struct ErrorMessage {
    uint16_t code = 0;
    std::string detail;

    bool operator==(const ErrorMessage &) const = default;
};

using Message = std::variant<HelloHost, HelloAck, SurfaceReady, CpuShmReady,
                             Heartbeat, ReleaseSurface, ErrorMessage>;

struct ProtocolError {
    const char *field = "protocol";
};

namespace detail {

inline void put_u16(std::vector<uint8_t> &out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xffu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xffu));
}

inline void put_u32(std::vector<uint8_t> &out, uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<uint8_t>((value >> shift) & 0xffu));
    }
}

inline void put_u64(std::vector<uint8_t> &out, uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<uint8_t>((value >> shift) & 0xffu));
    }
}

inline uint16_t get_u16(const uint8_t *data) {
    return static_cast<uint16_t>(data[0]) |
           static_cast<uint16_t>(static_cast<uint16_t>(data[1]) << 8);
}

inline uint32_t get_u32(const uint8_t *data) {
    return static_cast<uint32_t>(data[0]) |
           (static_cast<uint32_t>(data[1]) << 8) |
           (static_cast<uint32_t>(data[2]) << 16) |
           (static_cast<uint32_t>(data[3]) << 24);
}

inline int32_t get_i32(const uint8_t *data) {
    return static_cast<int32_t>(get_u32(data));
}

inline uint64_t get_u64(const uint8_t *data) {
    uint64_t value = 0;
    for (unsigned shift = 0; shift < 64; shift += 8) {
        value |= static_cast<uint64_t>(data[shift / 8]) << shift;
    }
    return value;
}

inline bool valid_transport(TransportMode mode) {
    return mode == TransportMode::SharedTexture ||
           mode == TransportMode::CpuShm;
}

inline bool valid_frame_state(FrameState state) {
    switch (state) {
    case FrameState::Standby:
    case FrameState::Persona:
    case FrameState::Hold:
    case FrameState::Degraded:
    case FrameState::Locked:
        return true;
    }
    return false;
}

inline bool valid_dimensions(uint16_t width, uint16_t height, uint16_t format) {
    return width > 0 && width <= 8192 && height > 0 && height <= 8192 &&
           format == kSurfaceFormatBgra8Unorm;
}

inline bool valid_utf8(std::string_view text) {
    size_t index = 0;
    while (index < text.size()) {
        const auto first = static_cast<uint8_t>(text[index]);
        size_t continuation = 0;
        uint32_t codepoint = 0;
        if (first <= 0x7f) {
            ++index;
            continue;
        }
        if ((first & 0xe0) == 0xc0) {
            continuation = 1;
            codepoint = first & 0x1f;
            if (codepoint < 2) {
                return false;
            }
        } else if ((first & 0xf0) == 0xe0) {
            continuation = 2;
            codepoint = first & 0x0f;
        } else if ((first & 0xf8) == 0xf0) {
            continuation = 3;
            codepoint = first & 0x07;
            if (codepoint > 4) {
                return false;
            }
        } else {
            return false;
        }
        if (index + continuation >= text.size()) {
            return false;
        }
        for (size_t offset = 1; offset <= continuation; ++offset) {
            const auto byte = static_cast<uint8_t>(text[index + offset]);
            if ((byte & 0xc0) != 0x80) {
                return false;
            }
            codepoint = (codepoint << 6) | (byte & 0x3f);
        }
        if ((continuation == 2 && codepoint < 0x800) ||
            (continuation == 3 && codepoint < 0x10000)) {
            return false;
        }
        if (codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
            return false;
        }
        index += continuation + 1;
    }
    return true;
}

} // namespace detail

inline bool validate_message(const Message &message, ProtocolError *error) {
    auto fail = [&](const char *field) {
        if (error != nullptr) {
            error->field = field;
        }
        return false;
    };
    if (const auto *hello = std::get_if<HelloHost>(&message)) {
        if (hello->process_id == 0) {
            return fail("process_id");
        }
        return true;
    }
    if (const auto *ack = std::get_if<HelloAck>(&message)) {
        if (ack->status > 2) {
            return fail("status");
        }
        if (!detail::valid_transport(ack->transport)) {
            return fail("transport");
        }
        if (!detail::valid_dimensions(ack->width, ack->height, ack->format)) {
            return fail("dimensions");
        }
        if (ack->status == 0 && ack->server_nonce == 0) {
            return fail("server_nonce");
        }
        return true;
    }
    if (const auto *surface = std::get_if<SurfaceReady>(&message)) {
        if (surface->transport != TransportMode::SharedTexture) {
            return fail("transport");
        }
        if (surface->slot0_handle == 0 || surface->slot1_handle == 0 ||
            surface->slot0_handle == surface->slot1_handle) {
            return fail("shared_handle");
        }
        if (surface->generation == 0) {
            return fail("generation");
        }
        if (!detail::valid_dimensions(surface->width, surface->height,
                                      surface->format)) {
            return fail("dimensions");
        }
        if (!detail::valid_transport(surface->transport)) {
            return fail("transport");
        }
        return true;
    }
    if (const auto *shm = std::get_if<CpuShmReady>(&message)) {
        if (shm->shm_name.empty() || shm->shm_name.size() > 128 ||
            shm->shm_name.find('\0') != std::string::npos) {
            return fail("shm_name");
        }
        if (!detail::valid_utf8(shm->shm_name)) {
            return fail("shm_name_utf8");
        }
        if (shm->generation == 0) {
            return fail("generation");
        }
        if (!detail::valid_dimensions(shm->width, shm->height, shm->format)) {
            return fail("dimensions");
        }
        if (shm->stride < static_cast<uint32_t>(shm->width) * 4u) {
            return fail("stride");
        }
        if (shm->slot_count == 0 || shm->slot_count > kSharedSlotCount) {
            return fail("slot_count");
        }
        return true;
    }
    if (const auto *heartbeat = std::get_if<Heartbeat>(&message)) {
        if (heartbeat->slot_index >= kSharedSlotCount) {
            return fail("slot_index");
        }
        if (!detail::valid_frame_state(heartbeat->frame_state)) {
            return fail("frame_state");
        }
        if (!detail::valid_transport(heartbeat->transport)) {
            return fail("transport");
        }
        return true;
    }
    if (const auto *release = std::get_if<ReleaseSurface>(&message)) {
        if (release->generation == 0) {
            return fail("generation");
        }
        return true;
    }
    if (const auto *failure = std::get_if<ErrorMessage>(&message)) {
        if (failure->code == 0) {
            return fail("code");
        }
        if (failure->detail.size() + 2 > kMaxPayloadLength) {
            return fail("detail");
        }
        if (!detail::valid_utf8(failure->detail)) {
            return fail("detail_utf8");
        }
        return true;
    }
    return fail("message");
}

inline std::optional<std::vector<uint8_t>>
encode_message(const Message &message, ProtocolError *error = nullptr) {
    if (!validate_message(message, error)) {
        return std::nullopt;
    }
    std::vector<uint8_t> payload;
    MessageType type = MessageType::Error;
    if (const auto *hello = std::get_if<HelloHost>(&message)) {
        type = MessageType::HelloHost;
        payload.reserve(24);
        payload.insert(payload.end(),
                       {hello->obs_major, hello->obs_minor, hello->obs_patch, 0});
        detail::put_u32(payload, hello->adapter_luid.low_part);
        detail::put_u32(payload,
                        static_cast<uint32_t>(hello->adapter_luid.high_part));
        detail::put_u32(payload, hello->process_id);
        detail::put_u64(payload, hello->client_nonce);
    } else if (const auto *ack = std::get_if<HelloAck>(&message)) {
        type = MessageType::HelloAck;
        payload.reserve(32);
        detail::put_u16(payload, ack->status);
        payload.push_back(static_cast<uint8_t>(ack->transport));
        payload.push_back(kSharedSlotCount);
        detail::put_u16(payload, ack->width);
        detail::put_u16(payload, ack->height);
        detail::put_u16(payload, ack->format);
        detail::put_u16(payload, kHeartbeatIntervalMs);
        detail::put_u16(payload, kStandbyTimeoutMs);
        detail::put_u32(payload, ack->adapter_luid.low_part);
        detail::put_u32(payload,
                        static_cast<uint32_t>(ack->adapter_luid.high_part));
        detail::put_u64(payload, ack->server_nonce);
        payload.push_back(0);
        payload.push_back(0);
    } else if (const auto *surface = std::get_if<SurfaceReady>(&message)) {
        type = MessageType::SurfaceReady;
        payload.reserve(32);
        detail::put_u64(payload, surface->slot0_handle);
        detail::put_u64(payload, surface->slot1_handle);
        detail::put_u64(payload, surface->generation);
        detail::put_u16(payload, surface->width);
        detail::put_u16(payload, surface->height);
        detail::put_u16(payload, surface->format);
        payload.push_back(static_cast<uint8_t>(surface->transport));
        payload.push_back(kSharedSlotCount);
    } else if (const auto *shm = std::get_if<CpuShmReady>(&message)) {
        type = MessageType::CpuShmReady;
        payload.reserve(20 + shm->shm_name.size());
        detail::put_u64(payload, shm->generation);
        detail::put_u16(payload, shm->width);
        detail::put_u16(payload, shm->height);
        detail::put_u16(payload, shm->format);
        payload.push_back(shm->slot_count);
        payload.push_back(static_cast<uint8_t>(shm->shm_name.size()));
        detail::put_u32(payload, shm->stride);
        payload.insert(payload.end(), shm->shm_name.begin(),
                       shm->shm_name.end());
    } else if (const auto *heartbeat = std::get_if<Heartbeat>(&message)) {
        type = MessageType::Heartbeat;
        payload.reserve(36);
        detail::put_u64(payload, heartbeat->frame_seq);
        payload.push_back(heartbeat->slot_index);
        payload.push_back(static_cast<uint8_t>(heartbeat->frame_state));
        payload.push_back(heartbeat->core_healthy ? 1 : 0);
        payload.push_back(static_cast<uint8_t>(heartbeat->transport));
        detail::put_u64(payload, heartbeat->qpc_us);
        detail::put_u32(payload, heartbeat->frame_time_us);
        detail::put_u32(payload, heartbeat->inference_us);
        detail::put_u32(payload, heartbeat->interop_us);
        detail::put_u32(payload, heartbeat->render_us);
    } else if (const auto *release = std::get_if<ReleaseSurface>(&message)) {
        type = MessageType::ReleaseSurface;
        payload.reserve(16);
        detail::put_u64(payload, release->generation);
        detail::put_u16(payload, release->reason_code);
        payload.insert(payload.end(), 6, 0);
    } else if (const auto *failure = std::get_if<ErrorMessage>(&message)) {
        type = MessageType::Error;
        payload.reserve(2 + failure->detail.size());
        detail::put_u16(payload, failure->code);
        payload.insert(payload.end(), failure->detail.begin(),
                       failure->detail.end());
    }

    std::vector<uint8_t> frame;
    frame.reserve(kHeaderLength + payload.size());
    frame.insert(frame.end(), kProtocolMagic.begin(), kProtocolMagic.end());
    detail::put_u16(frame, kProtocolVersion);
    detail::put_u16(frame, static_cast<uint16_t>(type));
    detail::put_u32(frame, static_cast<uint32_t>(payload.size()));
    detail::put_u32(frame, 0);
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

inline std::optional<Message>
decode_frame(const uint8_t *data, size_t length, ProtocolError *error = nullptr) {
    auto fail = [&](const char *field) -> std::optional<Message> {
        if (error != nullptr) {
            error->field = field;
        }
        return std::nullopt;
    };
    if (data == nullptr || length < kHeaderLength) {
        return fail("truncated_frame");
    }
    if (!std::equal(kProtocolMagic.begin(), kProtocolMagic.end(), data)) {
        return fail("magic");
    }
    if (detail::get_u16(data + 4) != kProtocolVersion) {
        return fail("version");
    }
    const auto type = static_cast<MessageType>(detail::get_u16(data + 6));
    const size_t payload_length = detail::get_u32(data + 8);
    if (payload_length > kMaxPayloadLength) {
        return fail("payload_length");
    }
    if (length < kHeaderLength + payload_length) {
        return fail("truncated_payload");
    }
    if (length > kHeaderLength + payload_length) {
        return fail("trailing_bytes");
    }
    if (detail::get_u32(data + 12) != 0) {
        return fail("flags");
    }
    const uint8_t *p = data + kHeaderLength;
    Message message;
    switch (type) {
    case MessageType::HelloHost: {
        if (payload_length != 24 || p[3] != 0) {
            return fail("hello_host_length");
        }
        message = HelloHost{
            p[0],
            p[1],
            p[2],
            AdapterLuid{detail::get_u32(p + 4), detail::get_i32(p + 8)},
            detail::get_u32(p + 12),
            detail::get_u64(p + 16),
        };
        break;
    }
    case MessageType::HelloAck: {
        if (payload_length != 32 || p[3] != kSharedSlotCount ||
            detail::get_u16(p + 10) != kHeartbeatIntervalMs ||
            detail::get_u16(p + 12) != kStandbyTimeoutMs || p[30] != 0 ||
            p[31] != 0) {
            return fail("hello_ack_layout");
        }
        const auto transport = static_cast<TransportMode>(p[2]);
        message = HelloAck{
            detail::get_u16(p),
            transport,
            detail::get_u16(p + 4),
            detail::get_u16(p + 6),
            detail::get_u16(p + 8),
            AdapterLuid{detail::get_u32(p + 14), detail::get_i32(p + 18)},
            detail::get_u64(p + 22),
        };
        break;
    }
    case MessageType::SurfaceReady: {
        if (payload_length != 32 || p[31] != kSharedSlotCount) {
            return fail("surface_ready_length");
        }
        message = SurfaceReady{
            detail::get_u64(p),
            detail::get_u64(p + 8),
            detail::get_u64(p + 16),
            detail::get_u16(p + 24),
            detail::get_u16(p + 26),
            detail::get_u16(p + 28),
            static_cast<TransportMode>(p[30]),
        };
        break;
    }
    case MessageType::CpuShmReady: {
        if (payload_length < 20) {
            return fail("cpu_shm_ready_length");
        }
        const size_t name_length = p[15];
        if (name_length == 0 || name_length > 128 ||
            payload_length != 20 + name_length) {
            return fail("cpu_shm_ready_length");
        }
        std::string shm_name(reinterpret_cast<const char *>(p + 20),
                             name_length);
        if (shm_name.find('\0') != std::string::npos ||
            !detail::valid_utf8(shm_name)) {
            return fail("shm_name");
        }
        message = CpuShmReady{
            std::move(shm_name),
            detail::get_u64(p),
            detail::get_u16(p + 8),
            detail::get_u16(p + 10),
            detail::get_u16(p + 12),
            detail::get_u32(p + 16),
            p[14],
        };
        break;
    }
    case MessageType::Heartbeat: {
        if (payload_length != 36 || p[10] > 1) {
            return fail("heartbeat_layout");
        }
        message = Heartbeat{
            detail::get_u64(p),
            p[8],
            static_cast<FrameState>(p[9]),
            p[10] != 0,
            static_cast<TransportMode>(p[11]),
            detail::get_u64(p + 12),
            detail::get_u32(p + 20),
            detail::get_u32(p + 24),
            detail::get_u32(p + 28),
            detail::get_u32(p + 32),
        };
        break;
    }
    case MessageType::ReleaseSurface: {
        if (payload_length != 16 ||
            !std::all_of(p + 10, p + 16, [](uint8_t byte) { return byte == 0; })) {
            return fail("release_surface_layout");
        }
        message = ReleaseSurface{detail::get_u64(p), detail::get_u16(p + 8)};
        break;
    }
    case MessageType::Error: {
        if (payload_length < 2) {
            return fail("error_length");
        }
        std::string detail_text(reinterpret_cast<const char *>(p + 2),
                                payload_length - 2);
        if (!detail::valid_utf8(detail_text)) {
            return fail("detail_utf8");
        }
        message = ErrorMessage{detail::get_u16(p), std::move(detail_text)};
        break;
    }
    default:
        return fail("message_type");
    }
    if (!validate_message(message, error)) {
        return std::nullopt;
    }
    return message;
}

} // namespace rm::ipc
