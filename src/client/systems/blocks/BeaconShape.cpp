#include "client/systems/blocks/BeaconShape.hpp"

#include "world/level/Level.hpp"
#include "world/level/block/BlockRegistry.hpp"
#include "world/level/lighting/LightRegistry.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace perlin {
    namespace {
        constexpr int kTop = kMinY + kHeight;
        // How far the light goes on after the last glass.
        constexpr int kSky = 2048 - kTop;

        std::string_view NameOf(uint16_t block) {
            std::string_view name = BlockRegistry::Instance().Name(block);
            if (name.starts_with("minecraft:"))
                name.remove_prefix(10);
            return name;
        }

        bool Carries(uint16_t block) {
            static constexpr std::string_view bases[]{"iron_block", "gold_block", "diamond_block",
                                                      "emerald_block", "netherite_block"};
            return std::ranges::contains(bases, NameOf(block));
        }

        std::optional<std::array<float, 3>> GlassColor(uint16_t block) {
            static constexpr std::pair<std::string_view, uint32_t> dyes[]{
                {"white", 0xF0F0F0},      {"orange", 0xF9801D}, {"magenta", 0xC74EBD},
                {"light_blue", 0x3AB3DA}, {"yellow", 0xFED83D}, {"lime", 0x80C71F},
                {"pink", 0xF38BAA},       {"gray", 0x474F52},   {"light_gray", 0x9D9D97},
                {"cyan", 0x169C9C},       {"purple", 0x8932B8}, {"blue", 0x3C44AA},
                {"brown", 0x835432},      {"green", 0x5E7C16},  {"red", 0xB02E26},
                {"black", 0x1D1D21}};
            std::string_view name = NameOf(block);
            for (const std::string_view end : {"_pane", "_stained_glass"}) {
                if (name.ends_with(end))
                    name.remove_suffix(end.size());
                else if (end == "_stained_glass")
                    return std::nullopt;
            }
            if (name.starts_with("hard_"))
                name.remove_prefix(5);
            const auto* dye = std::ranges::find(dyes, name, &std::pair<std::string_view, uint32_t>::first);
            if (dye == std::end(dyes))
                return std::nullopt;
            const auto part = [&](int shift) {
                return static_cast<float>(dye->second >> shift & 0xFF) / 255.0f;
            };
            return std::array{part(16), part(8), part(0)};
        }

        bool IsWhite(uint16_t block) {
            const auto name = NameOf(block);
            return name.starts_with("white_") || name.starts_with("hard_white_");
        }

        int LayersBelow(const Level& level, int x, int y, int z) {
            constexpr int most = 4;
            for (int layer = 1; layer <= most; ++layer)
                for (int dx = -layer; dx <= layer; ++dx)
                    for (int dz = -layer; dz <= layer; ++dz)
                        if (!Carries(level.GetBlock(x + dx, y - layer, z + dz)))
                            return layer - 1;
            return most;
        }
    }

    BeaconShape ShapeOfBeacon(const Level& level, int x, int y, int z) {
        BeaconShape shape{.layers = LayersBelow(level, x, y, z), .beam = {}};
        if (shape.layers == 0)
            return shape;
        BeamSegment segment;
        int from = y;
        bool colored = false;
        for (int at = y + 1; at < kTop; ++at) {
            const uint16_t block = level.GetBlock(x, at, z);
            if (block == 0)
                continue;
            if (const auto glass = GlassColor(block)) {
                // A glass still has the light that comes from below.
                segment.height = at - from;
                shape.beam.push_back(segment);
                from = at;
                if (!colored)
                    segment.color = IsWhite(block) ? std::array{1.0f, 1.0f, 1.0f} : *glass;
                else
                    std::ranges::transform(segment.color, *glass, segment.color.begin(),
                                           [](float before, float own) {
                                               return (before + own) * 0.5f;
                                           });
                colored = true;
            } else if (LightRegistry::Instance().Resolve(block).opacity >= 15 && NameOf(block) != "bedrock") {
                shape.beam.clear();
                return shape;
            }
        }
        segment.height = kSky;
        shape.beam.push_back(segment);
        return shape;
    }

    const BeaconShape& BeaconShapes::At(const Level& level, int x, int y, int z, double seconds) {
        constexpr double period = 4.0, kept = 30.0;
        const uint64_t clears = level.clearCounter.load(std::memory_order_relaxed);
        if (std::exchange(world, clears) != clears)
            known.clear();
        std::erase_if(known, [&](const auto& entry) {
            return std::abs(seconds - entry.second.used) > kept;
        });
        auto [it, fresh] = known.try_emplace({x, y, z});
        Known& beacon = it->second;
        if (fresh || std::abs(seconds - beacon.looked) >= period) {
            beacon.shape = ShapeOfBeacon(level, x, y, z);
            beacon.looked = seconds;
        }
        beacon.used = seconds;
        return beacon.shape;
    }
}
