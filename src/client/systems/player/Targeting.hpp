#pragma once
#include "client/systems/model/RayBox.hpp"
#include "world/movement/PerlinSineTable.hpp"

#include <cmath>
#include <glm/glm.hpp>

namespace perlin {

    inline double PickRange(bool creative, int inputMode) {
        if (inputMode == 1)
            return 5.7f;
        if (inputMode == 3)
            return 5.6f;
        return creative ? 12.0f : 6.7f;
    }

    inline double EntityPickRange(bool creative) {
        return creative ? 7.0f : 3.0f;
    }
}

namespace perlin::targeting {

    inline glm::vec3 ViewVector(float cameraYaw, float cameraPitch) {
        using physics::bds::CurrentSineEntry;
        using physics::bds::SineIndex;
        using physics::bds::detail::Round;
        float yaw = std::fmod(cameraYaw - 90.0f, 360.0f);
        if (yaw >= 180.0f)
            yaw -= 360.0f;
        if (yaw < -180.0f)
            yaw += 360.0f;
        const float pitch = -cameraPitch;
        const float yawCoordinate = Round(Round(Round(yaw * -0.017453292f) + -3.1415927f) * 10430.378f);
        const float pitchCoordinate = Round(Round(pitch * -0.017453292f) * 10430.378f);
        const float cosPitch = -CurrentSineEntry(SineIndex(Round(pitchCoordinate + 16384.0f)));
        return {Round(cosPitch * CurrentSineEntry(SineIndex(yawCoordinate))),
                CurrentSineEntry(SineIndex(pitchCoordinate)),
                Round(CurrentSineEntry(SineIndex(Round(yawCoordinate + 16384.0f))) * cosPitch)};
    }

    constexpr float PickRadius = 0.1f;

    inline bool EntityBeforeLimit(double distance, double limit) {
        return static_cast<float>(static_cast<float>(distance) + PickRadius) < static_cast<float>(limit);
    }
}
