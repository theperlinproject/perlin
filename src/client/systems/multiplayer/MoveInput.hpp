#pragma once

#include "client/systems/input/InputDevice.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace perlin::movement {
    inline constexpr float kPositionLimit = 33554432.0f;

    inline bool ValidPlayerPosition(float x, float y, float z) {
        for (float value : {x, y, z})
            if (!std::isfinite(value) || std::fabs(value) >= kPositionLimit)
                return false;
        return true;
    }

    struct BlockActionData {
        uint32_t action = 0;
        int x = 0, y = 0, z = 0, face = 0;
        uint32_t group = 0;
    };

    struct MoveInput {
        std::vector<uint32_t> flags;
        float moveX = 0, moveZ = 0;
        float yaw = 0, pitch = 0;
        float eyeHeight = 1.62001f;
        float rawX = 0, rawZ = 0;
        float analogX = 0, analogZ = 0;
        InputDevice device = InputDevice::Mouse;
        InputInteraction interaction = InputInteraction::Crosshair;
        float position[3] = {0, 0, 0};
        // Java protocol coordinates are doubles; do not round them through Bedrock floats.
        std::optional<std::array<double, 3>> javaPosition;

        struct JavaCollisionPose {
            float height = 1.8f;
            float fallDistance = 0;
            bool descending = false;
            bool leatherBoots = false;
        };

        JavaCollisionPose javaCollisionPose;
        float delta[3] = {0, 0, 0};
        std::optional<std::array<float, 3>> cameraOrientation;
        bool hasDelta = false;
        bool onGround = false;
        bool hasBlockAction = false;
        BlockActionData blockAction;
        std::optional<std::array<float, 2>> vehicleRotation;
        std::optional<int64_t> predictedVehicle;
        // Java 1.8.9: while riding, EntityPlayerSP sends C05 and C0C instead of the walking
        // packets. Strafe and forward are moveStrafing and moveForward after the 0.98 decay.
        struct JavaVehiclePose {
            uint64_t runtime = 0;
            std::array<double, 3> position{};
            float yaw = 0, pitch = 0;
            std::array<bool, 2> paddles{};
            uint64_t spawnSerial = 0;
            uint32_t correctionSerial = 0;
        };
        std::optional<JavaVehiclePose> javaVehicle;
        bool javaRiding = false;
        float javaStrafe = 0, javaForward = 0;
        bool javaJump = false, javaSneak = false;
    };

    inline bool ValidMoveInput(const MoveInput& input) {
        for (float value : {input.position[0], input.position[1], input.position[2], input.yaw,
                            input.pitch, input.eyeHeight, input.moveX, input.moveZ, input.rawX,
                            input.rawZ, input.analogX, input.analogZ, input.delta[0], input.delta[1],
                            input.delta[2]})
            if (!std::isfinite(value))
                return false;
        if (!ValidPlayerPosition(input.position[0], input.position[1], input.position[2]) ||
            !ValidPlayerPosition(input.position[0], input.position[1] + input.eyeHeight, input.position[2]) ||
            std::fabs(input.yaw) > kPositionLimit)
            return false;
        for (float value : input.delta)
            if (std::fabs(value) > 500.0f)
                return false;
        if (input.predictedVehicle.has_value() != input.vehicleRotation.has_value())
            return false;
        if (input.device != InputDevice::Mouse && input.device != InputDevice::Touch &&
            input.device != InputDevice::Gamepad)
            return false;
        if (input.interaction != InputInteraction::Touch && input.interaction != InputInteraction::Crosshair &&
            input.interaction != InputInteraction::Classic)
            return false;
        if (input.vehicleRotation)
            for (float value : *input.vehicleRotation)
                if (!std::isfinite(value))
                    return false;
        if (input.cameraOrientation)
            for (float value : *input.cameraOrientation)
                if (!std::isfinite(value))
                    return false;
        return true;
    }
}
