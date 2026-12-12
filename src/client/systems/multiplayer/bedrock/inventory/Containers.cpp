#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "world/movement/PerlinStatusEffect.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include <algorithm>
#include <iterator>
#include <array>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"

namespace perlin {
    using namespace proto;
    using namespace bedrock::actions;
    using inventory::SameRaw;
    using inventory::SameStack;
    GameSession::FurnaceProgress GameSession::BedrockFurnace() const {
        FurnaceProgress out;
        int window = -1, kind = -1;
        {
            std::lock_guard lock(statusMutex);
            window = inventoryState.chestWindow;
            kind = inventory.furnaceKind;
        }
        if (kind < 0 || window < 0)
            return out;
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        const auto it = serverUi.windowData.find(window);
        if (it == serverUi.windowData.end())
            return out;
        const auto get = [&](int k) {
            const auto v = it->second.find(k);
            return v == it->second.end() ? 0 : v->second;
        };
        const float total = kind == 0 ? 200.0f : 100.0f;
        out.cook = std::clamp(static_cast<float>(get(0)) / total, 0.0f, 1.0f);
        const int max = get(2);
        out.burn =
            max > 0 ? std::clamp(static_cast<float>(get(1)) / static_cast<float>(max), 0.0f, 1.0f) : 0.0f;
        return out;
    }

    bool GameSession::TakeChestOpened() {
        std::lock_guard lock(statusMutex);
        const bool v = inventoryState.chestJustOpened;
        inventoryState.chestJustOpened = false;
        return v;
    }

    bool GameSession::TakeWorkbenchOpened() {
        std::lock_guard lock(statusMutex);
        const bool v = inventoryState.workbenchJustOpened;
        inventoryState.workbenchJustOpened = false;
        return v;
    }

    std::vector<GameSession::EffectState> GameSession::GetEffects() const {
        std::lock_guard lock(statusMutex);
        std::vector<EffectState> out;
        const uint64_t now = LastAuthTick();
        for (const ActiveEffect& e : playerState.activeEffects) {
            EffectState s;
            s.id = e.id;
            s.amplifier = e.amplifier;
            s.ambient = e.ambient;
            s.particles = e.particles;
            s.ticks = physics::bds::StatusEffectTicksAt(e.duration, e.appliedTick, now);
            if (s.ticks == 0)
                continue;
            out.push_back(s);
        }
        return out;
    }
}
