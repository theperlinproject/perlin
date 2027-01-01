#include "world/container/ContainerKind.hpp"
#include "world/container/kind/Beacon.hpp"
#include "world/inventory/request/Actions.hpp"

namespace perlin::server::stackrequest {
    bool PayBeacon(StackWork& work, const Action& action) {
        constexpr int kPayment = 27;
        ItemStack& payment = work.inventory.craft[kPayment];
        if (work.inventory.containerKind != container::Beacon || work.result.beacon ||
            !BeaconBehaviour::Takes(payment) ||
            !BeaconBehaviour::Offers(work.inventory.beaconLayers, action.primaryEffect,
                                     action.secondaryEffect))
            return false;
        payment = {};
        work.Touch(Slot::BeaconPayment, kPayment);
        work.result.beacon.emplace(action.primaryEffect, action.secondaryEffect);
        return true;
    }
}
