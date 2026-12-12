#pragma once
#include "network/java/JavaProtocol.hpp"
#include <array>
#include <algorithm>
#include <cmath>
namespace perlin::java {
    inline double WireVelocity(uint16_t value) {
        return (value >= 32768 ? int(value) - 65536 : int(value)) / 8000.0;
    }
    // S20 replaces the attribute's modifier set. The entity's sprint metadata
    // and the attribute instance are independent, just as in the 1.8.9 client.
    struct MovementAttribute {
        double withoutSprint = double(.1f);
        double sprintMultiplier = 1.0;
        float Speed() const {
            return static_cast<float>(std::clamp(withoutSprint * sprintMultiplier, 0.0, 1024.0));
        }
        void SetSprinting(bool sprinting) {
            sprintMultiplier = sprinting ? 1.300000011920929 : 1.0;
        }
    };
    struct PositionLook {
        std::array<double, 3> position{};
        float yaw = 0, pitch = 0;
        uint8_t relative = 0;
    };
    inline bool ValidPositionLook(const PositionLook& p) {
        for (double v : p.position)
            if (!std::isfinite(v) || std::abs(v) >= 33554432.0)
                return false;
        return std::isfinite(p.yaw) && std::isfinite(p.pitch);
    }
    inline bool ReadPositionLook(Reader& in, const PositionLook& previous, PositionLook& result) {
        for (auto& c : result.position)
            c = in.F64();
        result.yaw = in.F32();
        result.pitch = in.F32();
        result.relative = in.U8();
        if (!in.ok || in.Remaining() || (result.relative & ~31))
            return false;
        for (size_t i = 0; i < 3; ++i) {
            if (result.relative & (1u << i))
                result.position[i] += previous.position[i];
        }
        if (result.relative & 8)
            result.yaw += previous.yaw;
        if (result.relative & 16)
            result.pitch += previous.pitch;
        return ValidPositionLook(result);
    }
    // EntityPlayerSP.onUpdateWalkingPlayer (bew.p). The reported position and rotation
    // start at zero for every new player entity and are not updated by S08 teleports:
    // the teleport reply is sent directly, and the next tick compares against the old
    // reported values. The tick counter is incremented before it is reset.
    struct MovementEncoder {
        PositionLook last;
        int positionTicks = 0;
        void Reset(const PositionLook& p) {
            last = p;
            positionTicks = 0;
        }
        uint32_t Encode(const PositionLook& p, bool ground, Writer& out) {
            const double dx = p.position[0] - last.position[0], dy = p.position[1] - last.position[1],
                         dz = p.position[2] - last.position[2];
            const double dyaw = static_cast<double>(p.yaw - last.yaw),
                         dpitch = static_cast<double>(p.pitch - last.pitch);
            const bool moved = dx * dx + dy * dy + dz * dz > 9.0E-4 || positionTicks >= 20;
            const bool looked = dyaw != 0.0 || dpitch != 0.0;
            if (moved) {
                for (auto c : p.position)
                    out.F64(c);
            }
            if (looked) {
                out.F32(p.yaw);
                out.F32(p.pitch);
            }
            out.U8(ground ? 1 : 0);
            ++positionTicks;
            if (moved) {
                last.position = p.position;
                positionTicks = 0;
            }
            if (looked) {
                last.yaw = p.yaw;
                last.pitch = p.pitch;
            }
            return moved ? (looked ? 0x06 : 0x04) : (looked ? 0x05 : 0x03);
        }
    };
    // EntityPlayerSP.onUpdate while riding: C05 look followed by C0C steer input.
    // The reported position, rotation and position tick counter are left unchanged.
    inline void WriteLook(Writer& out, float yaw, float pitch, bool ground) {
        out.F32(yaw);
        out.F32(pitch);
        out.U8(ground ? 1 : 0);
    }
    inline void WriteSteer(Writer& out, float strafe, float forward, bool jump, bool sneak) {
        out.F32(strafe);
        out.F32(forward);
        out.U8(static_cast<uint8_t>((jump ? 1 : 0) | (sneak ? 2 : 0)));
    }
}
