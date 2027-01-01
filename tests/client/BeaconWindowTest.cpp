#include "InventoryAnswers.hpp"
#include "SelfTestGlobals.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "network/Stream.hpp"
#include "world/level/Level.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <vector>

namespace {
    using namespace perlin;
    using Act = proto::ItemStackRequestActionsEntryTypeId;
    using Slot = proto::ContainerSlotType;

    enum Item : int16_t { IronIngot = 1, Dirt };
    constexpr int kSpeed = 1, kHaste = 3, kRegeneration = 10;
    constexpr int kX = 8, kY = 70, kZ = 8;

    template <class Packet> void Inject(GameSession& session, const Packet& packet) {
        session.InjectIncoming(Packet::kId, net::Encode(packet));
    }

    // A beacon on some layers of iron, whose window a server opens.
    struct Beacon {
        explicit Beacon(int layers) {
            session.BeginReplayMode("beacon", 7, kBedrockProtocol);
            proto::ItemRegistryPacket registry;
            for (const char* name : {"minecraft:iron_ingot", "minecraft:dirt"}) {
                proto::ItemstatesEntry item;
                item.name = name;
                item.runtimeId = static_cast<int16_t>(registry.itemstates.size() + 1);
                registry.itemstates.push_back(item);
            }
            Inject(session, registry);
            Level& level = session.NetLevel();
            level.EnsureChunk(0, 0);
            const uint16_t iron = test::G().blockRegistry.Intern("minecraft:iron_block", {});
            for (int layer = 1; layer <= layers; ++layer)
                for (int dx = -layer; dx <= layer; ++dx)
                    for (int dz = -layer; dz <= layer; ++dz)
                        level.SetBlock(kX + dx, kY - layer, kZ + dz, iron);
            session.Observers().SetSentTap([this](uint32_t id, const std::vector<uint8_t>& body) {
                if (id != proto::ItemStackRequestPacket::kId)
                    return;
                net::ReadStream stream(body.data(), body.size());
                proto::ItemStackRequestPacket packet;
                ASSERT_TRUE(proto::Read(stream, packet));
                requests.insert(requests.end(), packet.requests.begin(), packet.requests.end());
            });
            proto::ContainerOpenPacket open;
            open.windowId = static_cast<decltype(open.windowId)>(12);
            open.windowType = proto::WindowType::Beacon;
            open.coordinates = {kX, kY, kZ};
            Inject(session, open);
        }
        ~Beacon() {
            session.Observers().SetSentTap({});
        }

        void Give(int slot, int16_t id, int count) {
            proto::InventorySlotPacket packet;
            packet.windowId = proto::WindowIDVarint::Inventory;
            packet.slot = static_cast<uint32_t>(slot);
            packet.item.networkId = id;
            packet.item.count = static_cast<uint16_t>(count);
            packet.item.hasStackId = true;
            packet.item.stackId = 40 + slot;
            packet.item.extra.emplace<proto::ItemExtraDataWithoutBlockingTick>();
            Inject(session, packet);
        }
        void Press(int effect, bool second = false) {
            const auto& chosen = Shown().beacon;
            for (const auto& button : java::BeaconButtons(chosen.layers, chosen.primary, chosen.secondary))
                if (button.effect == effect && (button.tier == 3) == second)
                    session.Inventory().SelectBeaconEffect(button.id);
        }
        // The server did what the client predicted.
        void Accept() {
            proto::ItemStackResponsePacket packet;
            for (const auto& request : requests)
                packet.responses.push_back(test::Accepted(Shown(), request));
            requests.clear();
            Inject(session, packet);
        }
        const session::InventoryView& Shown() {
            return session.Carried().inventory;
        }

        bedrock::GameSession session;
        std::vector<proto::ItemStackRequest> requests;
    };
}

TEST(BeaconWindow, OffersWhatItsLayersAllow) {
    Beacon low(1);
    EXPECT_TRUE(low.Shown().beaconOpen);
    EXPECT_EQ(low.Shown().beacon.layers, 1);
    low.Press(5);
    EXPECT_EQ(low.Shown().beacon.primary, 0) << "strength needs three layers";
    low.Press(kSpeed);
    low.Press(kRegeneration, true);
    EXPECT_EQ(low.Shown().beacon.primary, kSpeed);
    EXPECT_EQ(low.Shown().beacon.secondary, 0);

    Beacon high(4);
    high.Press(kSpeed);
    high.Press(kSpeed, true);
    EXPECT_EQ(high.Shown().beacon.secondary, kSpeed);
    high.Press(kHaste);
    EXPECT_EQ(high.Shown().beacon.primary, kHaste);
    EXPECT_EQ(high.Shown().beacon.secondary, 0) << "the stronger speed went with the speed";
}

TEST(BeaconWindow, TakesOneIngotForTheEffects) {
    Beacon beacon(4);
    beacon.Give(0, IronIngot, 5);
    beacon.Give(1, Dirt, 1);
    beacon.session.Inventory().ShiftClick(1);
    EXPECT_TRUE(beacon.Shown().chest[0].Empty()) << "dirt pays nothing";
    beacon.Accept();
    beacon.session.Inventory().ShiftClick(0);
    ASSERT_EQ(beacon.requests.size(), 1u);
    ASSERT_EQ(beacon.requests[0].actions.size(), 1u);
    const auto& place = beacon.requests[0].actions[0];
    EXPECT_EQ(place.count, 1);
    EXPECT_EQ(place.destination.slotType.containerId, Slot::BeaconPayment);
    EXPECT_EQ(place.destination.slot, 27);
    EXPECT_EQ(beacon.Shown().hotbar[0].count, 4);

    EXPECT_FALSE(beacon.session.Inventory().ConfirmBeacon()) << "no effect is chosen";
    beacon.Press(kSpeed);
    beacon.Press(kRegeneration, true);
    beacon.Accept();
    EXPECT_TRUE(beacon.session.Inventory().ConfirmBeacon());
    ASSERT_EQ(beacon.requests.size(), 1u);
    const auto& actions = beacon.requests[0].actions;
    ASSERT_EQ(actions.size(), 2u);
    EXPECT_EQ(actions[0].typeId, Act::BeaconPayment);
    EXPECT_EQ(actions[0].primaryEffect, kSpeed);
    EXPECT_EQ(actions[0].secondaryEffect, kRegeneration);
    EXPECT_EQ(actions[1].typeId, Act::Destroy);
    EXPECT_EQ(actions[1].source.slotType.containerId, Slot::BeaconPayment);
    EXPECT_TRUE(beacon.Shown().chest[0].Empty());
}
