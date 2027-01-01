#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

namespace perlin::recording {
    // The tap reports packet origin. Injected packets are recorded as incoming
    // packets even when the recorder would normally filter their packet ID.
    enum Source : int { Incoming = 0, Outgoing = 1, Injected = 2 };
    using Tap = std::function<void(int source, uint32_t id, const std::vector<uint8_t>& body)>;

    // Stands between the packets of two servers when the first one sent the player to the second. Like the
    // records of local actors, it is no packet and never leaves the client.
    inline constexpr uint32_t kTransferRecord = 0x504C4102;

    // A replay finds the recorded player in the first fields of the Bedrock input packet.
    inline constexpr uint32_t kPoseRecord = 144;
    inline std::array<uint8_t, 20> EncodePose(float eyeX, float eyeY, float eyeZ, float yaw, float pitch) {
        const float fields[] = {pitch, yaw, eyeX, eyeY, eyeZ};
        std::array<uint8_t, 20> body{};
        static_assert(sizeof(fields) == body.size());
        std::memcpy(body.data(), fields, body.size());
        return body;
    }
}
