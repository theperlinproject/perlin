#include "server/blocks/BlockBreaking.hpp"

#include "network/session/Session.hpp"
#include "plugin/PluginEvents.hpp"
#include "server/blocks/BlockDrops.hpp"
#include "server/blocks/Support.hpp"
#include "server/level/GameRules.hpp"
#include "server/level/Portals.hpp"
#include "server/player/Equipment.hpp"
#include "server/player/PlayerList.hpp"
#include "world/container/Containers.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/loot/Loot.hpp"

namespace perlin::server {
    BlockBreaking::BlockBreaking(LevelBlocks& blocks, const BlockRuleTable& table, BlockDrops& drops,
                                 Containers& containers, Support& support, Portals& portals,
                                 const GameRules& rules, const PlayerList& players, PluginEvents& events,
                                 Equipment& equipment)
        : blocks(blocks), table(table), drops(drops), containers(containers), support(support),
          portals(portals), rules(rules), players(players), events(events), equipment(equipment) {}

    bool BlockBreaking::MayBreak(const Session& by, uint16_t block, const std::string& name) const {
        if (by.Dead() || by.Visitor() || by.GameMode() == 2 || by.Spectator() ||
            table[block].fluid != BlockRules::Fluid::None)
            return false;
        return by.Creative() || (!table[block].Is(BlockRules::Bedrock) && LootTables::Hardness(name) >= 0);
    }

    bool BlockBreaking::Break(Session& by, const BlockPos& at) {
        const auto block = blocks.Read(at);
        const std::string name = BlockRegistry::Instance().Name(block.value_or(BlockRegistry::kAir));
        if (block == BlockRegistry::kAir && by.InReach(at.x, at.y, at.z)) {
            by.CorrectBlock(at.x, at.y, at.z);
            return true;
        }
        if (!block || !by.InReach(at.x, at.y, at.z) || !MayBreak(by, *block, name) ||
            events.BlockBreak(by, at, name)) {
            by.CorrectBlock(at.x, at.y, at.z);
            return false;
        }
        if (rules.Value("dotiledrops")) {
            const ItemStack& held = by.Inventory().Held();
            const CatalogItem* tool =
                held.Empty() ? nullptr : BlockCatalog::Instance().ItemById(held.networkId);
            if (by.Creative())
                containers.DropPacked(at, *block, false);
            else
                drops.Drop(at, *block,
                           {.item = tool ? tool->name : std::string(),
                            .by = &by,
                            .fortune = held.Enchant(18),
                            .silkTouch = held.Enchant(16)});
        }
        blocks.Write(at, BlockRegistry::kAir);
        // Confirm the final state of both layers to the predicting player
        // even when the next bulk update is deferred or the column is resending.
        by.CorrectBlock(at.x, at.y, at.z);
        // The one who breaks it hears it already, except in creative.
        const int32_t hash = BlockRegistry::Instance().Hash(*block);
        for (Session* s : players.In(at.dimension)) {
            s->SendLevelEvent(2001, at.x + 0.5, at.y + 0.5, at.z + 0.5, hash);
            if (s != &by || by.Creative())
                s->PlaySound("BreakBlock", at.x + 0.5, at.y + 0.5, at.z + 0.5, hash);
        }
        support.BreakOtherHalf(at, *block);
        portals.OnBroken(at, *block);
        if (!by.Creative())
            equipment.AfterMining(by, LootTables::Hardness(name));
        return true;
    }
}
