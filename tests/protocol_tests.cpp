/*
 * Portable protocol regression tests. These tests do not load libobs or use a
 * GPU; they verify the exact byte contract and parser rejection rules.
 */

#include "protocol.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <string>
#include <vector>

using namespace rm::ipc;

namespace {

std::vector<uint8_t> require_encode(const Message &message) {
    ProtocolError error;
    auto bytes = encode_message(message, &error);
    assert(bytes.has_value());
    return *bytes;
}

void assert_round_trip(const Message &message, size_t expected_payload) {
    const auto bytes = require_encode(message);
    assert(bytes.size() == kHeaderLength + expected_payload);
    ProtocolError error;
    const auto decoded = decode_frame(bytes.data(), bytes.size(), &error);
    assert(decoded.has_value());
    assert(*decoded == message);
}

HelloHost sample_hello() {
    return HelloHost{
        33,
        0,
        3,
        AdapterLuid{0x12345678u, -7},
        4242,
        0x0102030405060708ull,
    };
}

HelloAck sample_ack() {
    return HelloAck{
        0,
        TransportMode::SharedTexture,
        1280,
        720,
        kSurfaceFormatBgra8Unorm,
        AdapterLuid{0x12345678u, -7},
        9,
    };
}

SurfaceReady sample_surface() {
    return SurfaceReady{
        0x100,
        0x200,
        1,
        1280,
        720,
        kSurfaceFormatBgra8Unorm,
        TransportMode::SharedTexture,
    };
}

CpuShmReady sample_cpu_shm() {
    return CpuShmReady{
        "/realmask-4242",
        2,
        1280,
        720,
        kSurfaceFormatBgra8Unorm,
        1280 * 4,
        2,
    };
}

Heartbeat sample_heartbeat() {
    return Heartbeat{
        77,
        1,
        FrameState::Persona,
        true,
        TransportMode::SharedTexture,
        1000000,
        33000,
        12000,
        3000,
        2000,
    };
}

} // namespace

int main() {
    assert_round_trip(Message{sample_hello()}, 24);
    assert_round_trip(Message{sample_ack()}, 32);
    assert_round_trip(Message{sample_surface()}, 32);
    assert_round_trip(Message{sample_cpu_shm()}, 20 + 14);
    assert_round_trip(Message{sample_heartbeat()}, 36);
    auto cpu_heartbeat = sample_heartbeat();
    cpu_heartbeat.transport = TransportMode::CpuShm;
    assert_round_trip(Message{cpu_heartbeat}, 36);
    assert_round_trip(Message{ReleaseSurface{1, 7}}, 16);
    assert_round_trip(Message{ErrorMessage{12, "adapter mismatch"}}, 18);

    const auto hello = require_encode(Message{sample_hello()});
    assert(hello[0] == 'R' && hello[1] == 'M' && hello[2] == 'O' &&
           hello[3] == 'B');
    assert(hello[4] == 1 && hello[5] == 0);
    assert(hello[6] == 1 && hello[7] == 0);
    assert(hello[8] == 24 && hello[9] == 0);

    for (size_t length = 0; length < hello.size(); ++length) {
        assert(!decode_frame(hello.data(), length).has_value());
    }

    auto unsupported = hello;
    unsupported[4] = 2;
    assert(!decode_frame(unsupported.data(), unsupported.size()).has_value());

    auto bad_magic = hello;
    bad_magic[0] = 'X';
    assert(!decode_frame(bad_magic.data(), bad_magic.size()).has_value());

    auto unknown_kind = hello;
    unknown_kind[6] = 99;
    assert(!decode_frame(unknown_kind.data(), unknown_kind.size()).has_value());

    auto oversized = hello;
    oversized[8] = 0x01;
    oversized[9] = 0x10;
    assert(!decode_frame(oversized.data(), oversized.size()).has_value());

    auto trailing = hello;
    trailing.push_back(0);
    assert(!decode_frame(trailing.data(), trailing.size()).has_value());

    auto invalid_transport = require_encode(Message{sample_surface()});
    invalid_transport[kHeaderLength + 30] = 9;
    assert(!decode_frame(invalid_transport.data(), invalid_transport.size())
                .has_value());

    auto invalid_state = require_encode(Message{sample_heartbeat()});
    invalid_state[kHeaderLength + 9] = 250;
    assert(!decode_frame(invalid_state.data(), invalid_state.size())
                .has_value());

    auto invalid_error = require_encode(Message{ErrorMessage{1, "x"}});
    invalid_error.back() = 0xff;
    assert(!decode_frame(invalid_error.data(), invalid_error.size())
                .has_value());

    assert(!encode_message(Message{HelloHost{33, 0, 3, {}, 0, 1}}).has_value());
    assert(!encode_message(Message{SurfaceReady{
                              5,
                              5,
                              1,
                              1280,
                              720,
                              kSurfaceFormatBgra8Unorm,
                              TransportMode::SharedTexture,
                          }})
                .has_value());
    return 0;
}
