#include "world/container/kind/Beacon.hpp"

#include "network/session/Session.hpp"
#include "server/blocks/BlockRules.hpp"
#include "server/level/WorldClock.hpp"
#include "server/level/WorldLight.hpp"
#include "server/player/PlayerList.hpp"
#include "world/level/block/BlockCatalog.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace perlin::server {
    namespace {
        constexpr int kSpeed = 1, kHaste = 3, kStrength = 5, kJumpBoost = 8, kRegeneration = 10,
                      kResistance = 11;
        constexpr int kPeriod = 80;

        bool Carries(uint16_t block) {
            static constexpr std::string_view kBases[] = {
                "minecraft:iron_block", "minecraft:gold_block", "minecraft:diamond_block",
                "minecraft:emerald_block", "minecraft:netherite_block"};
            return std::ranges::any_of(kBases, [&](std::string_view name) {
                return bedrock::Blocks::Get().NameIs(block, name);
            });
        }

        int SavedEffect(const nbt::Value& in, const char* key) {
            const auto effect = static_cast<int>(in.Int(key));
            return BeaconBehaviour::LayerOf(effect) ? effect : 0;
        }
    }

    BeaconBehaviour::BeaconBehaviour(const BlockWorld& blocks, const BlockRuleTable& rules,
                                     const PlayerList& players, const WorldClock& clock)
        : ContainerBehaviour({.window = proto::WindowType::Beacon,
                              .slotType = proto::ContainerSlotType::BeaconPayment,
                              .actorId = "Beacon"}),
          blocks(blocks), rules(rules), players(players), clock(clock) {}

    int BeaconBehaviour::LayerOf(int effect) {
        switch (effect) {
        case kSpeed:
        case kHaste:
            return 1;
        case kResistance:
        case kJumpBoost:
            return 2;
        case kStrength:
            return 3;
        case kRegeneration:
            return 4;
        default:
            return 0;
        }
    }

    bool BeaconBehaviour::Offers(int layers, int primary, int secondary) {
        const int first = LayerOf(primary);
        if (first == 0 || first > layers)
            return false;
        return secondary == 0 ||
               (layers == kMostLayers && (secondary == kRegeneration || secondary == primary));
    }

    bool BeaconBehaviour::Takes(const ItemStack& payment) {
        static constexpr std::string_view kPayments[] = {"minecraft:iron_ingot", "minecraft:gold_ingot",
                                                         "minecraft:diamond", "minecraft:emerald",
                                                         "minecraft:netherite_ingot"};
        const CatalogItem* item =
            payment.Empty() ? nullptr : BlockCatalog::Instance().ItemById(payment.networkId);
        return item && std::ranges::contains(kPayments, std::string_view(item->name));
    }

    int BeaconBehaviour::LayersBelow(const BlockPos& beacon) const {
        for (int layer = 1; layer <= kMostLayers; ++layer)
            for (int dx = -layer; dx <= layer; ++dx)
                for (int dz = -layer; dz <= layer; ++dz) {
                    const auto block = blocks.Read(beacon.Offset(dx, -layer, dz));
                    if (!block || !Carries(*block))
                        return layer - 1;
                }
        return kMostLayers;
    }

    bool BeaconBehaviour::SeesTheSky(const BlockPos& beacon) const {
        for (BlockPos at = beacon.Up();; at = at.Up()) {
            const auto block = blocks.Read(at);
            if (!block)
                return true;
            const BlockRules& rule = rules[*block];
            if (!lighting::transmits(rule) && !rule.Is(BlockRules::Bedrock))
                return false;
        }
    }

    void BeaconBehaviour::Sound(const BlockPos& at, const char* sound) const {
        for (Session* s : players.In(at.dimension))
            s->PlaySound(sound, at.x, at.y, at.z);
    }

    void BeaconBehaviour::GivePowers(const BlockContainer& c) const {
        const auto& [layers, primary, secondary] = c.beacon;
        if (LayerOf(primary) == 0 || LayerOf(primary) > layers)
            return;
        const int ticks = 180 + 40 * layers;
        const double range = 11.0 + 10.0 * layers;
        const bool second = layers == kMostLayers;
        for (Session* s : players.In(c.at.dimension)) {
            if (s->Dead() || s->Visitor() || s->X() <= c.at.x - range || s->X() >= c.at.x + range ||
                s->Y() <= c.at.y - range || s->Z() <= c.at.z - range || s->Z() >= c.at.z + range)
                continue;
            s->AddEffect(primary, second && secondary == primary ? 1 : 0, ticks, true, true);
            if (second && secondary == kRegeneration && primary != kRegeneration)
                s->AddEffect(kRegeneration, 0, ticks, true, true);
        }
    }

    ContainerNews BeaconBehaviour::Tick(BlockContainer& c) {
        if (c.beacon.layers > 0 && clock.tick % kPeriod == 0)
            Sound(c.at, "BeaconAmbient");
        if (--c.cook > 0)
            return ContainerNews::None;
        c.cook = kPeriod;
        const int before = std::exchange(c.beacon.layers, LayersBelow(c.at));
        if ((before > 0) != (c.beacon.layers > 0))
            Sound(c.at, before > 0 ? "BeaconDeactivate" : "BeaconActivate");
        if (c.beacon.layers > 0 && SeesTheSky(c.at))
            GivePowers(c);
        return ContainerNews::None;
    }

    bool BeaconBehaviour::WriteActor(nbt::Writer& w, const BlockContainer& c) const {
        w.PutInt("primary", c.beacon.primary);
        w.PutInt("secondary", c.beacon.secondary);
        return true;
    }

    void BeaconBehaviour::Save(const BlockContainer& c, nbt::Value& out) const {
        out.SetInt("primary", c.beacon.primary);
        out.SetInt("secondary", c.beacon.secondary);
    }

    void BeaconBehaviour::Load(BlockContainer& c, const nbt::Value& in) const {
        c.beacon.primary = SavedEffect(in, "primary");
        c.beacon.secondary = SavedEffect(in, "secondary");
    }
}
