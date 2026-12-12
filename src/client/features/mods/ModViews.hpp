#pragma once
#include "client/features/mods/ModHost.hpp"
#include "client/systems/model/HudState.hpp"
#include "client/systems/multiplayer/session/Views.hpp"

namespace perlin::mods {
    abi::Item ToItem(const session::ItemStackInfo& stack);
    abi::Item ToItem(const ui::HudItem& stack);
    abi::Entity EntitySummary(const entity::Entity& entity);
    abi::Entity EntityDetails(const entity::Entity& entity);
}
