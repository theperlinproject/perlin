#pragma once
#include "client/features/mods/CullBlocks.hpp"
#include "client/features/mods/CullSight.hpp"

#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>

namespace perlin::worldview {
    // Remembers which actors stand behind solid blocks, so that they cost neither a pose nor a draw.
    template <class Blocks> class ActorSight {
    public:
        Blocks blocks;

        // Once per frame, after the blocks are ready for questions. `now` counts in seconds.
        void Begin(const glm::dvec3& from, double now) {
            eye = from;
            time = now;
            sight.emplace(eye, blocks);
            constexpr uint64_t kSweep = 512;
            if (++frame % kSweep == 0)
                std::erase_if(actors, [&](const auto& entry) {
                    return frame - entry.second.frame > kSweep;
                });
        }

        bool Hidden(uint64_t id, const glm::dvec3& lo, const glm::dvec3& hi) {
            if (!sight)
                return false;
            auto& actor = actors[id];
            actor.frame = frame;
            if (time < actor.next && time >= actor.asked)
                return actor.hidden;
            const mods::cull::Box box{lo, hi};
            actor.asked = time;
            actor.hidden = !sight->Visible(box);
            // Somebody who steps out of cover has to show at once. Who is seen can wait to be hidden, and
            // not all of them are asked in the same frame.
            constexpr double kNear = 32.0, kNearAgain = 0.004, kFarAgain = 0.016;
            constexpr double kSeenAgain = 0.1, kSpread = 0.01;
            actor.next = time + (!actor.hidden ? kSeenAgain + kSpread * static_cast<double>(id % 8)
                                 : box.Distance(eye) < kNear ? kNearAgain
                                                             : kFarAgain);
            return actor.hidden;
        }

        void Clear() {
            sight.reset();
            actors.clear();
        }

    private:
        struct Actor {
            double asked = 0.0, next = 0.0;
            uint64_t frame = 0;
            bool hidden = false;
        };
        glm::dvec3 eye{0.0};
        double time = 0.0;
        uint64_t frame = 0;
        std::optional<mods::cull::Sight<Blocks>> sight;
        std::unordered_map<uint64_t, Actor> actors;
    };
}
