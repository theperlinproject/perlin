#include "server/blocks/Fire.hpp"

#include "server/level/ActorWorlds.hpp"
#include "server/level/GameRules.hpp"
#include "server/level/Weather.hpp"
#include "world/actor/ActorManager.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"

#include <algorithm>

namespace perlin::server {
    Fire::Fire(LevelBlocks& blocks, const BlockRuleTable& table, const GameRules& rules,
               const Weather& weather, ActorWorlds& actors)
        : blocks(blocks), table(table), rules(rules), weather(weather), actors(actors) {}

    bool Fire::Chance(int oneIn) {
        return oneIn <= 1 || rng() % static_cast<uint32_t>(oneIn) == 0;
    }

    const BlockRules& Fire::RulesAt(const BlockPos& at) const {
        return table[blocks.Read(at).value_or(BlockRegistry::kAir)];
    }

    int Fire::Fuel(const BlockPos& at) const {
        int fuel = 0;
        for (int face = 0; face < 6; face++)
            fuel = std::max<int>(fuel, RulesAt(at.Beside(face)).fireSpread);
        return fuel;
    }

    bool Fire::Light(const BlockPos& at) {
        if (blocks.Read(at) != BlockRegistry::kAir)
            return false;
        const uint16_t fire = FireFor(at);
        if (fire == BlockRegistry::kAir)
            return false;
        blocks.Write(at, fire);
        return true;
    }

    bool Fire::IsFire(const BlockPos& at) const {
        const BlockRules& there = RulesAt(at);
        return there.Is(BlockRules::Fire) || there.Is(BlockRules::SoulFire);
    }

    uint16_t Fire::FireFor(const BlockPos& at) const {
        const uint16_t below = blocks.Read(at.Down()).value_or(BlockRegistry::kAir);
        if (table[below].Is(BlockRules::Soul))
            return BlockCatalog::Instance().DefaultBlock("minecraft:soul_fire");
        if (!bedrock::Blocks::Get().Entry(below).topCentre && Fuel(at) == 0)
            return BlockRegistry::kAir;
        return BlockCatalog::Instance().DefaultBlock("minecraft:fire");
    }

    bool Fire::Extinguish(const BlockPos& at) {
        if (!IsFire(at))
            return false;
        blocks.Write(at, BlockRegistry::kAir);
        return true;
    }

    void Fire::Settle(const BlockPos& at) {
        if (!IsFire(at))
            return;
        const bool soul = RulesAt(at).Is(BlockRules::SoulFire);
        const uint16_t fits = FireFor(at);
        if (fits == BlockRegistry::kAir || (soul && !table[fits].Is(BlockRules::SoulFire)))
            blocks.Write(at, BlockRegistry::kAir);
        else if (!soul && table[fits].Is(BlockRules::SoulFire))
            blocks.Write(at, fits);
    }

    void Fire::OnBlockChanged(const BlockChange& change) {
        const auto burning = [&](uint16_t block) {
            return table[block].Is(BlockRules::Fire) || table[block].Is(BlockRules::SoulFire);
        };
        if (burning(change.after) && !burning(change.before))
            blocks.Schedule(BlockTick::Burn, change.at, 30 + static_cast<int>(rng() % 10));
        Settle(change.at);
        for (int face = 0; face < 6; face++)
            Settle(change.at.Beside(face));
    }

    void Fire::Tick() {
        const bool burns = rules.Value("dofiretick") != 0;
        for (const BlockPos& at : blocks.TakeDue(BlockTick::Burn)) {
            const auto block = blocks.Read(at);
            if (!block || !(table[*block].Is(BlockRules::Fire) || table[*block].Is(BlockRules::SoulFire)))
                continue;
            if (burns)
                Burn(at, *block);
            if (blocks.Read(at) != BlockRegistry::kAir)
                blocks.Schedule(BlockTick::Burn, at, 30 + static_cast<int>(rng() % 10));
        }
    }

    void Fire::Burn(const BlockPos& at, uint16_t fire) {
        const BlockRules& below = RulesAt(at.Down());
        const bool forever =
            below.Is(BlockRules::BurnsForever) || (at.dimension == kEnd && below.Is(BlockRules::Bedrock));
        if (table[fire].Is(BlockRules::SoulFire)) {
            if (!forever)
                blocks.Write(at, BlockRegistry::kAir);
            return;
        }
        const int age = bedrock::Blocks::Get().Int(fire, "age").value_or(0);
        if (weather.Raining() && !forever && Chance(3)) {
            blocks.Write(at, BlockRegistry::kAir);
            return;
        }
        if (const int older = std::min(15, age + static_cast<int>(rng() % 3) / 2); older != age)
            blocks.Write(at, bedrock::Blocks::Get().With(fire, "age", static_cast<int32_t>(older)),
                         BlockWrite::Silent);
        if (!forever) {
            const bool standing =
                bedrock::Blocks::Get().Entry(blocks.Read(at.Down()).value_or(BlockRegistry::kAir)).topCentre;
            const bool starved = Fuel(at) == 0 && (!standing || age > 3);
            if (starved || (age == 15 && Chance(4) && below.burnChance == 0)) {
                blocks.Write(at, BlockRegistry::kAir);
                return;
            }
        }
        for (int face = 0; face < 6; face++)
            BurnAway(at.Beside(face), age, face < 2 ? 250 : 300);
        // Fire jumps to air near flammable blocks.
        for (int attempt = 0; attempt < 3; attempt++) {
            const int dx = static_cast<int>(rng() % 3) - 1, dy = static_cast<int>(rng() % 6) - 1,
                      dz = static_cast<int>(rng() % 3) - 1;
            const BlockPos target = at.Offset(dx, dy, dz);
            if (blocks.Read(target) != BlockRegistry::kAir)
                continue;
            const int fuel = Fuel(target);
            if (fuel > 0 && static_cast<int>(rng() % 100) < fuel / (dy > 1 ? 2 : 1))
                Light(target);
        }
    }

    void Fire::BurnAway(const BlockPos& at, int age, int outOf) {
        const auto block = blocks.Read(at);
        if (!block)
            return;
        const BlockRules& burning = table[*block];
        if (burning.burnChance == 0 ||
            static_cast<int>(rng() % static_cast<uint32_t>(outOf)) >= burning.burnChance)
            return;
        blocks.Write(at, BlockRegistry::kAir);
        if (burning.Is(BlockRules::Tnt)) {
            actors.In(at.dimension).Spawn().tnt(at.x + 0.5, at.y, at.z + 0.5, 80);
            return;
        }
        if (static_cast<int>(rng() % static_cast<uint32_t>(age + 10)) < 5)
            Light(at);
    }
}
