#pragma once
#include "client/systems/actor/EntityTracker.hpp"

#include <array>
#include <optional>

namespace perlin::entity::motion {
    float SignedPitch(float degrees);
    // Where the server's seat puts the feet of a rider.
    glm::dvec3 BedrockRiderSeat(glm::dvec3 vehicleFeet, bool playerVehicle, float vehicleYaw,
                                const std::array<float, 3>& offset, bool playerRider);
    glm::dvec3 BedrockPlayerSeat(glm::dvec3 vehiclePos, float vehicleYaw, const std::array<float, 3>& offset);
    // How far above its bottom a Bedrock server puts the position of a vehicle.
    double VehicleHeight(const Entity& vehicle);
    // The Bedrock seat metadata of a player in a vanilla boat, or nothing for another mount.
    std::optional<std::array<float, 3>> DefaultBoatSeat(const Entity& vehicle);
    // Seats and movement count from that position, the models of boats and minecarts from the bottom.
    void PlaceVehicleModel(Entity& vehicle);
}
