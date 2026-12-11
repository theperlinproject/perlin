#include "client/systems/multiplayer/MovementSpeedEffect.hpp"
#include "util/Strings.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace perlin {
    bool MovementSpeedEffect::Sync(std::vector<proto::PlayerAttributesEntryModifiersEntry>& modifiers,
                                   const physics::bds::EffectSpeedModifier& effect, int32_t nextLevel) {
        // A server snapshot replaces the modifiers. Only a new effect transition may add one back.
        if (level == nextLevel)
            return false;
        level = nextLevel;
        const auto found = std::ranges::find_if(modifiers, [&](const auto& m) {
            return std::ranges::equal(m.id, effect.id, {}, str::AsciiLower, str::AsciiLower);
        });
        if (level <= 0) {
            const bool remove = owned && found != modifiers.end();
            owned = false;
            if (remove)
                modifiers.erase(found);
            return remove;
        }
        const float amount = effect.amountPerLevel * static_cast<float>(level);
        if (found == modifiers.end()) {
            proto::PlayerAttributesEntryModifiersEntry added{};
            added.id = std::string(effect.id);
            added.name = std::string(effect.name);
            added.amount = amount;
            added.operation = 2;
            added.operand = 2;
            added.serializable = false;
            modifiers.push_back(std::move(added));
            owned = true;
            return true;
        }
        if (!owned || found->amount == amount)
            return false;
        found->amount = amount;
        return true;
    }
}
