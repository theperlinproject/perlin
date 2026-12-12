#pragma once
#include "network/java/JavaInventory.hpp"
#include <cmath>

namespace perlin::java::v1122 {
    // EntityPlayer.getCooledAttackStrength: attack speed is an attribute, not
    // a hardcoded weapon timer. A hit/miss resets it; mining does not.
    struct AttackCooldown {
        double speed = 4.0;
        int ticks = 0;
        Slot lastItem;
        float Strength(float partial = .5f) const {
            if (!(speed > 0) || !std::isfinite(speed))
                return 0;
            return std::clamp((static_cast<float>(ticks) + partial) / static_cast<float>(20.0 / speed), 0.f,
                              1.f);
        }
        void Reset() {
            ticks = 0;
        }
        void Tick(const Slot& held) {
            if (ticks < 1000000)
                ++ticks;
            const bool same = Empty(held) && Empty(lastItem) ||
                              !Empty(held) && !Empty(lastItem) && held.id == lastItem.id &&
                                  (Damageable(held.id) || held.damage == lastItem.damage);
            if (!same)
                Reset();
            lastItem = held;
        }
        bool SprintBonus() const {
            return Strength() > .9f;
        }
    };
}
