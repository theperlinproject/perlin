#pragma once
#include "client/systems/renderer/Fog.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace perlin {
    class FogTransition {
    public:
        FogState Update(FogState target, bool track, uint64_t serial, Dimension dimension,
                        std::string_view biome, bool water, float elapsed) {
            if (!track || !active || serial != world || dimension != previousDimension)
                remaining = 0;
            else if (previousWater != water)
                remaining = 0.14f;
            else if (!water && dimension == Dimension::Nether && biome != previousBiome)
                remaining = 1.0f;

            if (dimension == Dimension::Nether && biome != previousBiome)
                previousBiome = biome;
            if (remaining > 0) {
                // Reversals start at the displayed fog, even halfway through a blend.
                const float step = std::clamp(elapsed, 0.0f, remaining);
                const float t = step / remaining;
                target.color = glm::mix(previous.color, target.color, t);
                for (auto field : {&FogState::environmentalStart, &FogState::environmentalEnd,
                                   &FogState::renderDistanceStart, &FogState::renderDistanceEnd,
                                   &FogState::skyEnd, &FogState::cloudEnd})
                    target.*field = std::lerp(previous.*field, target.*field, t);
                remaining -= step;
            }
            active = track;
            previous = target;
            world = serial;
            previousDimension = dimension;
            previousWater = water;
            return target;
        }

    private:
        FogState previous{};
        uint64_t world = 0;
        Dimension previousDimension = Dimension::Overworld;
        bool active = false, previousWater = false;
        float remaining = 0;
        std::string previousBiome;
    };
}
