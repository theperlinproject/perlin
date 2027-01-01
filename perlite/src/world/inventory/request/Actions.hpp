#pragma once
#include "world/inventory/request/StackWork.hpp"

// The actions of an item request. Each returns false when it is not allowed.
namespace perlin::server::stackrequest {
    // Transfers.cpp
    bool Transfer(StackWork& work, const Action& action);
    bool Swap(StackWork& work, const Action& action);
    bool Drop(StackWork& work, const Action& action);
    bool Destroy(StackWork& work, const Action& action);
    bool Consume(StackWork& work, const Action& action);
    bool NoteMining(StackWork& work, const Action& action);

    // station/, one file each
    bool TakeCreative(StackWork& work, const Action& action);
    bool Craft(StackWork& work, const Action& action);
    bool Smith(StackWork& work, const CraftRecipe& recipe);
    bool Enchant(StackWork& work, const Action& action);
    bool Grind(StackWork& work, const Action& action);
    bool Weave(StackWork& work, const Action& action);
    bool PayBeacon(StackWork& work, const Action& action);
    bool UseAnvil(StackWork& work, const Action& action);

    // Whether what was consumed is what the recipe or the station takes. (Ingredients.cpp)
    bool PaidFor(const StackWork& work);
}
