#include "server/blocks/Sponges.hpp"

#include "network/session/Session.hpp"
#include "server/Config.hpp"
#include "server/blocks/BlockDrops.hpp"
#include "server/level/GameRules.hpp"
#include "server/level/Weather.hpp"
#include "server/player/PlayerList.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Waterlog.hpp"

#include <deque>
#include <utility>

namespace perlin::server {
    namespace {
        constexpr int kMostWater = 64;
        constexpr int kReach = 6; // steps from the sponge after which the search goes no further
    }

    Sponges::Sponges(LevelBlocks& blocks, const BlockRuleTable& table, const ServerConfig& config,
                     const GameRules& rules, const Weather& weather, BlockDrops& drops,
                     const PlayerList& players)
        : blocks(blocks), table(table), config(config), rules(rules), weather(weather), drops(drops), players(players) {}

    void Sponges::OnBlockChanged(const BlockChange& change) {
        if (config.Beta() || drying)
            return;
        if (table[change.after].Is(BlockRules::Sponge)) {
            Soak(change.at);
        } else if (table[change.after].growth == BlockRules::Growth::WetSponge) {
            if (change.at.dimension == kNether)
                Dry(change.at);
        } else if (HasWater(change.at)) {
            for (int face = 0; face < 6; face++)
                if (const BlockPos beside = change.at.Beside(face);
                    table[blocks.Read(beside).value_or(BlockRegistry::kAir)].Is(BlockRules::Sponge))
                    Soak(beside);
        }
    }

    bool Sponges::HasWater(const BlockPos& at) const {
        return waterlog::IsWater(blocks.Read(at).value_or(BlockRegistry::kAir)) ||
               waterlog::IsWater(blocks.ReadLiquid(at));
    }

    bool Sponges::Drain(const BlockPos& at) {
        const auto block = blocks.Read(at);
        if (!block || !HasWater(at))
            return false;
        if (waterlog::IsWater(blocks.ReadLiquid(at)))
            blocks.WriteLiquid(at, BlockRegistry::kAir);
        if (waterlog::NeedsWater(*block) && rules.Value("dotiledrops"))
            drops.Drop(at, *block);
        if (waterlog::NeedsWater(*block) || waterlog::IsWater(*block))
            blocks.Write(at, BlockRegistry::kAir);
        return true;
    }

    void Sponges::Soak(const BlockPos& at) {
        std::deque<std::pair<BlockPos, int>> open{{at, 0}};
        int soaked = 0;
        while (!open.empty() && soaked < kMostWater) {
            const auto [from, steps] = open.front();
            open.pop_front();
            for (int face = 0; face < 6; face++) {
                const BlockPos beside = from.Beside(face);
                if (!Drain(beside))
                    continue;
                soaked++;
                if (steps < kReach)
                    open.emplace_back(beside, steps + 1);
            }
        }
        if (soaked == 0)
            return;
        blocks.Write(at, BlockCatalog::Instance().DefaultBlock("minecraft:wet_sponge"));
        const int32_t water = BlockRegistry::Instance().Hash(waterlog::Water());
        for (Session* s : players.In(at.dimension)) {
            s->SendLevelEvent(2001, at.x + 0.5, at.y + 0.5, at.z + 0.5, water);
            s->PlaySound("SpongeAbsorb", at.x + 0.5, at.y + 0.5, at.z + 0.5);
        }
        if (weather.DryAt(at))
            Dry(at);
    }

    void Sponges::DryInHeat(const BlockPos& at) {
        if (!weather.DryAt(at))
            return;
        drying = true;
        blocks.Write(at, BlockCatalog::Instance().DefaultBlock("minecraft:sponge"));
        drying = false;
    }

    void Sponges::Dry(const BlockPos& at) {
        drying = true;
        blocks.Write(at, BlockCatalog::Instance().DefaultBlock("minecraft:sponge"));
        drying = false;
        for (Session* s : players.In(at.dimension))
            s->PlaySound("Fizz", at.x + 0.5, at.y + 0.5, at.z + 0.5);
    }
}
