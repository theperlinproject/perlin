#pragma once
#include "client/systems/replay/ReplayFormat.hpp"
#include "network/bedrock/PlayerEyeHeight.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace perlin::replay {
    inline constexpr double kMaxPoseGapMs = 600.0;
    inline Pose InterpolateReplayPose(const Pose& a, double aMs, const Pose& b, double bMs, double atMs) {
        const double span = bMs - aMs;
        if (!a.known || !b.known || span <= 0.5 || span > kMaxPoseGapMs)
            return a;
        const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
        if (dx * dx + dy * dy + dz * dz > 64.0f)
            return a; // teleport, not a camera pan
        const float t = static_cast<float>(std::clamp((atMs - aMs) / span, 0.0, 1.0));
        const auto angle = [t](float from, float to) {
            return from + std::remainder(to - from, 360.0f) * t;
        };
        return {a.x + dx * t, a.y + dy * t, a.z + dz * t, angle(a.yaw, b.yaw), angle(a.pitch, b.pitch), true};
    }
    // Version 1 metadata stores the session's feet position. AuthInput stores
    // the protocol eye position, which is also the camera-space replay pose.
    inline Pose StartEyePose(Pose feet) {
        if (feet.known)
            feet.y += kPlayerEyeHeight;
        return feet;
    }
    inline bool ReadAuthInputPose(const Record& r, Pose& out) {
        if (r.dir != Dir::ToServer || r.id != 144 || r.body.size() < 20)
            return false;
        float f[5];
        std::memcpy(f, r.body.data(), sizeof(f));
        for (const float v : f)
            if (!std::isfinite(v))
                return false;
        out = {f[2], f[3], f[4], f[1], f[0], true};
        return true;
    }
}
