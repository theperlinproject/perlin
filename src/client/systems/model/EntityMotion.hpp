#pragma once
#include "client/systems/model/EntityTracker.hpp"

namespace perlin::entity::motion {
    float SignedPitch(float degrees);
    bool RepairTntContact(Entity& e, const EntityTracker::ItemCollider& hit, const Terrain& terrain);
}
