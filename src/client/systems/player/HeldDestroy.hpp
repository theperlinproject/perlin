#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace perlin::helddestroy {
    struct Target {
        glm::ivec3 cell;
        int face;
    };

    class HeldDestroy {
    public:
        void Reset() {
            pending.clear();
            latest.reset();
            lastBreakTick.reset();
        }

        void Sample(std::optional<Target> target, double distance, bool moving) {
            latest.reset();
            if (!target)
                return;
            latest = Hit{*target, distance, moving};
            const auto existing = std::ranges::find(pending, target->cell, [](const Hit& hit) {
                return hit.target.cell;
            });
            // The latest aim at this block also has the latest travel distance.
            if (existing != pending.end())
                pending.erase(existing);
            pending.push_back(*latest);
        }

        void BrokeOnPress(uint64_t tick, double distance) {
            lastBreakTick = tick;
            breakDistance = distance;
        }

        template <class Break> bool Tick(uint64_t tick, Break&& breakBlock) {
            bool broke = false;
            const auto attempt = [&](const Hit& hit) {
                if (lastBreakTick &&
                    (hit.moving ? hit.distance - breakDistance < 1.0 : tick - *lastBreakTick < 5))
                    return;
                if (!breakBlock(hit.target))
                    return;
                breakDistance = lastBreakTick && hit.moving ? breakDistance + 1.0 : hit.distance;
                lastBreakTick = tick;
                if (latest && latest->target.cell == hit.target.cell)
                    latest.reset();
                broke = true;
            };
            for (const Hit& hit : pending)
                attempt(hit);
            if (pending.empty() && latest) {
                const Hit hit = *latest;
                attempt(hit);
            }
            pending.clear();
            return broke;
        }

    private:
        struct Hit {
            Target target;
            double distance;
            bool moving;
        };

        std::vector<Hit> pending;
        std::optional<Hit> latest;
        std::optional<uint64_t> lastBreakTick;
        double breakDistance = 0.0;
    };
}
