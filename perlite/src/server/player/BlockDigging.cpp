#include "server/player/BlockDigging.hpp"

#include "network/session/Session.hpp"
#include "server/blocks/BlockBreaking.hpp"
#include "server/blocks/Fire.hpp"
#include "server/player/BlockTouch.hpp"
#include "server/player/PlayerList.hpp"
#include "server/player/component/Digging.hpp"
#include "server/player/component/Effects.hpp"
#include "server/player/component/Flying.hpp"
#include "world/actor/BlockShape.hpp"
#include "world/item/Items.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/level/block/Harvest.hpp"
#include "world/loot/Loot.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::server {
    namespace {
        namespace effect = player::effect;
        using Event = proto::LevelEventPacketEvent;

        int CrackSpeed(double speed) {
            return static_cast<int>(std::clamp(65535.0 * speed, 0.0, 65535.0));
        }

        std::string Bare(const std::string& name) {
            const auto colon = name.find(':');
            return colon == std::string::npos ? name : name.substr(colon + 1);
        }

        // How much faster than a bare hand the held item digs this block.
        double ToolSpeed(const std::string& tool, const std::string& block, bool& correct) {
            const std::string b = Bare(block);
            correct = false;
            if (tool.empty())
                return 1.0;
            if (tool == "shears" || tool == "minecraft:shears") {
                if (b == "web" || b.ends_with("leaves")) {
                    correct = true;
                    return 15.0;
                }
                if (b.ends_with("wool")) {
                    correct = true;
                    return 5.0;
                }
                return 1.0;
            }
            if (tool.ends_with("_sword")) {
                if (b == "web") {
                    correct = true;
                    return 15.0;
                }
                if (b == "bamboo")
                    return 50.0;
                return 1.5;
            }
            const auto* harvest = blocks::FindHarvest(block);
            const auto& item = items::find(tool);
            if (!harvest || harvest->tool == items::ToolKind::None || item.tool != harvest->tool)
                return 1.0;
            correct = true;
            return items::toolSpeed(item.material);
        }
    }

    BlockDigging::BlockDigging(const BlockWorld& blocks, const BlockTouches& touches,
                               const PlayerList& players, BlockBreaking& breaking, Fire& fire)
        : blocks(blocks), touches(touches), players(players), breaking(breaking), fire(fire) {}

    double BlockDigging::ProgressPerTick(const Session& who, const std::string& block) const {
        const float hardness = LootTables::Hardness(block);
        if (hardness <= 0)
            return hardness < 0 ? 0.0 : 1.0;
        const ItemStack& held = who.Inventory().Held();
        const std::string tool = held.Empty() ? std::string() : ItemNameOf(held.networkId);
        bool correct = false;
        double speed = ToolSpeed(tool, block, correct);
        const bool beta = who.Rules().betaTools;
        const bool harvest = LootTables::CanHarvest(block, tool);
        if (beta && !harvest)
            return 1.0 / (hardness * 100.0);
        if (const int efficiency = held.Enchant(enchant::Efficiency);
            !beta && correct && speed > 1.0 && efficiency > 0)
            speed += efficiency * efficiency + 1;
        if (!beta) {
            speed *= 1.0 + 0.2 * std::max(who.EffectLevel(effect::Haste), who.EffectLevel(effect::ConduitPower));
            speed *= std::pow(0.3, std::min(who.EffectLevel(effect::MiningFatigue), 4));
        }
        const ItemStack& helmet = who.Inventory().armor[0];
        const auto atEyes = touches.At(blocks, who.DimensionId(), who.X(), who.Y(), who.Z());
        if (atEyes && (*atEyes & touch::Water) != 0 &&
            (beta || helmet.Empty() || helmet.Enchant(enchant::AquaAffinity) <= 0))
            speed /= 5.0;
        if (!who.OnGround() && !who.Is<player::Flying>())
            speed /= 5.0;
        const double seconds = hardness * (harvest ? 1.5 : 5.0) / speed;
        return seconds <= 0.0 ? 1.0 : 1.0 / (seconds * 20.0);
    }

    void BlockDigging::ShowCracks(int event, const BlockPos& at, int data) const {
        for (Session* s : players.In(at.dimension))
            if (s->HasSent(at.Chunk()))
                s->SendLevelEvent(event, at.x + 0.5, at.y + 0.5, at.z + 0.5, data);
    }

    bool BlockDigging::Extinguish(Session& who, const BlockPos& at, int face) {
        if (face < 0 || face >= static_cast<int>(kFaceOffsets.size()))
            return false;
        const BlockPos flame = at.Beside(face);
        const std::string name =
            BlockRegistry::Instance().Name(blocks.Read(flame).value_or(BlockRegistry::kAir));
        if (name != "minecraft:fire" && name != "minecraft:soul_fire")
            return false;
        Stop(who);
        if (!who.CanBuild() || !who.InReach(at.x, at.y, at.z)) {
            who.CorrectBlock(flame.x, flame.y, flame.z);
            return true;
        }
        fire.Extinguish(flame);
        // The one who hit it hears it already.
        for (Session* s : players.In(at.dimension))
            if (s != &who)
                s->PlaySound("ExtinguishFire", flame.x + 0.5, flame.y + 0.5, flame.z + 0.5);
        return true;
    }

    void BlockDigging::Start(Session& who, const BlockPos& at, int face) {
        const uint16_t block = blocks.Read(at).value_or(BlockRegistry::kAir);
        if (const auto* digging = who.Find<player::Digging>();
            digging && digging->at == at && digging->block == block && who.CanBuild())
            return;
        Stop(who);
        if (!who.CanBuild() || !who.InReach(at.x, at.y, at.z) || block == BlockRegistry::kAir ||
            BlockLiquid(block))
            return;
        const double speed = ProgressPerTick(who, BlockRegistry::Instance().Name(block));
        if (speed <= 0.0)
            return;
        who.Put(player::Digging{.at = at, .block = block, .face = std::clamp(face, 0, 5), .speed = speed});
        ShowCracks(static_cast<int>(Event::BlockStartBreak), at, CrackSpeed(speed));
    }

    void BlockDigging::ShowPunch(player::Digging& digging) const {
        const BlockPos& at = digging.at;
        const int32_t hash = BlockRegistry::Instance().Hash(digging.block);
        // A punch particle every tick and a sound every fourth. Each face has its own event.
        ShowCracks(static_cast<int>(Event::ParticlePunchBlockDown) + digging.face, at, hash);
        if (digging.punches++ % 4 != 0)
            return;
        for (Session* s : players.In(at.dimension))
            if (s->HasSent(at.Chunk()))
                s->PlaySound("Hit", at.x + 0.5, at.y + 0.5, at.z + 0.5, hash);
    }

    void BlockDigging::Stop(Session& who) {
        const auto* digging = who.Find<player::Digging>();
        if (!digging)
            return;
        const BlockPos at = digging->at;
        who.Drop<player::Digging>();
        ShowCracks(static_cast<int>(Event::BlockStopBreak), at, 0);
    }

    void BlockDigging::Finish(Session& who, const BlockPos& at) {
        who.NoteActive();
        Stop(who);
        if (!breaking.Break(who, at))
            who.SendInventory();
    }

    // The client decides when the block breaks. This is for the cracks that the others see.
    void BlockDigging::Update(Session& who) {
        if (!who.Is<player::Digging>())
            return;
        auto& digging = who.Get<player::Digging>();
        const BlockPos& at = digging.at;
        const double speed = blocks.Read(at) == digging.block && who.InReach(at.x, at.y, at.z)
                                 ? ProgressPerTick(who, BlockRegistry::Instance().Name(digging.block))
                                 : 0.0;
        if (speed <= 0.0)
            return Stop(who);
        ShowPunch(digging);
        if (std::abs(speed - digging.speed) <= 1e-4)
            return;
        digging.speed = speed;
        ShowCracks(static_cast<int>(Event::BlockBreakSpeed), at, CrackSpeed(speed));
    }
}
