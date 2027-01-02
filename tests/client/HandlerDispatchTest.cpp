#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/actor/EntityMotion.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/multiplayer/HudItemConvert.hpp"
#include "client/systems/multiplayer/InventorySlots.hpp"
#include "client/systems/multiplayer/bedrock/Emote.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "network/Stream.hpp"
#include "network/java/JavaChunks.hpp"
#include "network/java/JavaWindows.hpp"
#include "SelfTestGlobals.hpp"
#include "InventoryAnswers.hpp"
#include "ItemFixtures.hpp"
#include "MovementProtocolFixtures.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "util/Json.hpp"
#include "util/SimClock.hpp"

#include <gtest/gtest.h>
#include <map>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <utility>

#include "HandlerChecks.hpp"
namespace perlin::test::handler {}
namespace {
    using namespace perlin::test::handler;
    TEST(HandlerDispatch, MountedPlayerPackets) {
        using namespace perlin;
        using namespace proto;
        bedrock::GameSession session;
        session.BeginReplayMode("mount", 7, kBedrockProtocol);

        AddEntityPacket mount;
        mount.runtimeId = 8;
        mount.uniqueId = 28;
        mount.entityType = "minecraft:boat";
        mount.position = {10, 64, 20};
        mount.yaw = 90;
        auto& link = mount.links.emplace_back();
        link.riddenEntityId = 28;
        link.riderEntityId = 29;
        link.type = 2;
        Inject(session, mount);

        AddPlayerPacket rider;
        rider.runtimeId = 9;
        rider.uniqueId = 29;
        rider.username = "Passenger";
        rider.position = {12, 64, 20};
        rider.headYaw = 40;
        Inject(session, rider);
        entity::Entity actor, boat;
        EXPECT_TRUE(session.Entities().Find(9, actor))
            << "a spawn-time link attaches a player once the rider arrives";
        EXPECT_EQ(actor.vehicleUid, 28);
        EXPECT_FALSE(actor.riderSeatOffset);
        EXPECT_TRUE(session.Entities().Find(8, boat)) << "the mount exists for the passenger pose";
        boat.prevPos = {11, 65, 21};
        boat.prevYaw = 0;
        std::vector<entity::Entity> actors{boat, actor};
        entity::EntityRenderer renderer{test::G().uiAssets, test::G().mcFont, test::G().blockRegistry,
                                        test::G().serverPacks, test::G().materials};
        renderer.ResolveSeats(actors, true);
        EXPECT_EQ(actors[1].pos, actor.pos)
            << "without seat metadata, the native pose preserves the player's server position";
        EXPECT_EQ(actors[1].riderRootYOffset, -3);
        EXPECT_TRUE(actors[1].Has(entity::flag::Riding));
        EXPECT_EQ(actors[1].yaw, actor.headYaw);

        entity::Entity carrier = actor;
        carrier.vehicleUid = 0;
        carrier.pos = {-29.5, 42.87, 8.5};
        carrier.prevPos = {-7.5, 47.37, -1.5};
        entity::Entity tnt;
        tnt.type = "minecraft:tnt";
        tnt.vehicleUid = carrier.uniqueId;
        for (bool native : {false, true}) {
            actors = {carrier, tnt};
            renderer.ResolveSeats(actors, native);
            EXPECT_LT(glm::distance(actors[1].pos, glm::dvec3(-29.5, 44, 8.5)), 0.0001)
                << "player-carried TNT follows the projectile centre above full blocks and slabs";
            EXPECT_LT(glm::distance(actors[1].prevPos, glm::dvec3(-7.5, 48.5, -1.5)), 0.0001);
        }

        SetEntityDataPacket data;
        data.runtimeEntityId = 9;
        auto& seat = data.metadata.emplace_back();
        seat.key = MetadataDictionaryEntryKey::RiderSeatPosition;
        seat.type = MetadataDictionaryEntryType::Vec3F;
        const Vec3F offset{0.25f, 1.5f, 0.75f};
        seat.value.emplace<4>().emplace<Vec3F>(offset);
        Inject(session, data);
        EXPECT_TRUE(session.Entities().Find(9, actor)) << "the server's seat is tracked on the remote rider";
        EXPECT_EQ(actor.riderSeatOffset, (std::array{0.25f, 1.5f, 0.75f}));
        actors = {boat, actor};
        renderer.ResolveSeats(actors, true);
        EXPECT_LT(glm::distance(actors[1].pos, glm::dvec3(9.25, 63.87999, 20.25)), 1e-5)
            << "native rider feet follow both sampled positions and angles of the vehicle";
        EXPECT_LT(glm::distance(actors[1].prevPos, glm::dvec3(11.25, 64.87999, 21.75)), 1e-5);
        actors = {boat, actor};
        renderer.ResolveSeats(actors, false);
        EXPECT_EQ(actors[1].riderRootYOffset, 0) << "the classic pose takes its height from the pack";
        EXPECT_LT(glm::distance(actors[1].pos, glm::dvec3(9.25, 63.87999, 20.25)), 1e-5)
            << "the server's seat does not depend on the chosen animations";
        EXPECT_LT(glm::distance(actors[1].prevPos, glm::dvec3(11.25, 64.87999, 21.75)), 1e-5);
        data.runtimeEntityId = 7;
        Inject(session, data);
        EXPECT_EQ(session.Movement().ownSeatOffset, (std::array{0.25f, 1.5f, 0.75f}))
            << "the local player decodes the same seat metadata";

        SetEntityDataPacket rotation;
        rotation.runtimeEntityId = 9;
        auto& lock = rotation.metadata.emplace_back();
        lock.key = MetadataDictionaryEntryKey::RiderRotationLocked;
        lock.type = MetadataDictionaryEntryType::Byte;
        lock.value.emplace<4>().emplace<1>(1);
        Inject(session, rotation);
        rotation.runtimeEntityId = 7;
        Inject(session, rotation);
        rotation.metadata.clear();
        for (const auto& [key, angle] :
             {std::pair{MetadataDictionaryEntryKey::RiderSeatRotationOffset, -90.0f},
              std::pair{MetadataDictionaryEntryKey::RiderMaxRotation, 50.0f}}) {
            auto& field = rotation.metadata.emplace_back();
            field.key = key;
            field.type = MetadataDictionaryEntryType::Float;
            field.value.emplace<4>().emplace<float>(angle);
        }
        Inject(session, rotation);
        EXPECT_EQ(session.Movement().ownRiderRotation.ViewYaw(90, 90, 0), 50)
            << "local camera clamp uses the seat offset and limit across partial metadata updates";
        rotation.runtimeEntityId = 9;
        Inject(session, rotation);
        EXPECT_TRUE(session.Entities().Find(9, actor)) << "the remote rider receives the rotation update";
        actors = {boat, actor};
        renderer.ResolveSeats(actors, true);
        EXPECT_EQ(actors[1].yaw, 0)
            << "a locked remote rider follows the offset seat heading and keeps the transmitted head pose";
        EXPECT_EQ(actors[1].prevYaw, -90);
        EXPECT_EQ(actors[1].headYaw, actor.headYaw);
        actors = {boat, actor};
        renderer.ResolveSeats(actors, false);
        EXPECT_EQ(actors[1].yaw, 0) << "the classic rider looks along the boat, not across it";

        entity::EntityTracker stable;
        stable.AddEntity(3, 3, "minecraft:horse", {4, 64, 4}, 0, 30, 30, 0, 1, 0, 0, 0);
        entity::Entity horse, jockey;
        EXPECT_TRUE(stable.Find(3, horse));
        horse.bodyYaw = 30;
        horse.prevBodyYaw = 10;
        horse.yaw = horse.prevYaw = 90;
        jockey.type = "minecraft:player";
        jockey.isPlayer = true;
        jockey.vehicleUid = 3;
        jockey.headYaw = jockey.prevHeadYaw = 40;
        jockey.riderSeatOffset = std::array{0.0f, 2.0f, 1.0f};
        actors = {horse, jockey};
        renderer.ResolveSeats(actors, true);
        EXPECT_FLOAT_EQ(actors[1].yaw, 30) << "a rider sits the way the horse walks and only turns the head";
        EXPECT_FLOAT_EQ(actors[1].prevYaw, 10);
        EXPECT_LT(glm::distance(actors[1].pos,
                                entity::motion::BedrockPlayerSeat(horse.pos, 30, *jockey.riderSeatOffset)),
                  1e-6)
            << "the seat turns with the drawn horse";
        actors = {horse, jockey};
        renderer.ResolveSeats(actors, false);
        EXPECT_LT(glm::distance(actors[1].pos, entity::motion::BedrockPlayerSeat(horse.pos, horse.yaw,
                                                                                 *jockey.riderSeatOffset)),
                  1e-6)
            << "the seat turns with the horse as the classic look draws it";

        SetEntityLinkPacket dismount;
        dismount.link = link;
        dismount.link.type = 0;
        Inject(session, dismount);
        EXPECT_TRUE(session.Entities().Find(9, actor))
            << "the dismount packet detaches the player even if seat metadata remains";
        EXPECT_EQ(actor.vehicleUid, 0);
    }

    TEST(HandlerDispatch, RidersStandUpWhenTheMountIsRemoved) {
        using namespace perlin;
        using namespace proto;
        bedrock::GameSession session;
        session.BeginReplayMode("removed mount", 7, kBedrockProtocol);
        session.Movement().uniqueId = 27;

        AddPlayerPacket passenger;
        passenger.runtimeId = 9;
        passenger.uniqueId = 29;
        passenger.username = "Passenger";
        Inject(session, passenger);

        AddEntityPacket mount;
        mount.runtimeId = 8;
        mount.uniqueId = 28;
        mount.entityType = "minecraft:horse";
        for (const auto& [rider, type] : {std::pair{27, 1}, std::pair{29, 2}}) {
            auto& link = mount.links.emplace_back();
            link.riddenEntityId = 28;
            link.riderEntityId = rider;
            link.type = static_cast<uint8_t>(type);
        }
        Inject(session, mount);
        entity::Entity actor;
        ASSERT_TRUE(session.Entities().Find(9, actor));
        ASSERT_EQ(actor.vehicleUid, 28);
        ASSERT_EQ(session.Movement().RidingUid(), 28);

        RemoveEntityPacket remove;
        remove.entityIdSelf = 30;
        Inject(session, remove);
        EXPECT_EQ(session.Movement().RidingUid(), 28) << "another actor leaves the ride alone";

        remove.entityIdSelf = 28;
        Inject(session, remove);
        EXPECT_EQ(session.Movement().RidingUid(), 0);
        EXPECT_FALSE(session.Movement().RidingAsDriver());
        ASSERT_TRUE(session.Entities().Find(9, actor));
        EXPECT_EQ(actor.vehicleUid, 0);
    }

    // The seats and positions a Bedrock Dedicated Server 1.26.60 sent for these riders.
    TEST(HandlerDispatch, ServerSeats) {
        using namespace perlin;
        entity::EntityRenderer renderer{test::G().uiAssets, test::G().mcFont, test::G().blockRegistry,
                                        test::G().serverPacks, test::G().materials};
        entity::EntityTracker tracker;
        const glm::dvec3 mountAt{0.5, 151, 8.5};
        const auto seated = [&](const char* mount, float yaw, const char* type, std::array<float, 3> seat,
                                bool classic) {
            const bool player = std::string_view(type) == "minecraft:player";
            const bool carrier = std::string_view(mount) == "minecraft:player";
            tracker.Clear();
            if (carrier)
                tracker.AddPlayer(1, 1, "carrier", "Carrier", mountAt, 0, yaw, yaw, 0, "");
            else
                tracker.AddEntity(1, 1, mount, mountAt, 0, yaw, yaw, 0, 1, 0, 0, 0);
            if (player)
                tracker.AddPlayer(2, 2, "rider", "Rider", {3, 151, 3}, 0, 0, 0, 0, "");
            else
                tracker.AddEntity(2, 2, type, {3, 151, 3}, 0, 0, 0, 0, 1, 0, 0, 0);
            tracker.SetBedrockVehicle(2, 1);
            tracker.SetRiderSeatOffset(2, seat);
            std::vector<entity::Entity> actors(2);
            EXPECT_TRUE(tracker.Find(1, actors[0]));
            EXPECT_TRUE(tracker.Find(2, actors[1]));
            renderer.ResolveSeats(actors, !classic);
            return actors[1].pos;
        };
        struct Case {
            const char* mount;
            float yaw;
            const char* rider;
            std::array<float, 3> seat;
            glm::dvec3 feet;
        };
        const Case cases[] = {
            {"hivemounts:starship", 0, "minecraft:player", {0, 2.35001f, 0.2f}, {0, 0.73, 0.2}},
            {"hivemounts:starship", 90, "minecraft:player", {0, 2.35001f, 0.2f}, {-0.2, 0.73, 0}},
            {"parity:off", 90, "minecraft:player", {0.75f, 2.72001f, 0.5f}, {-0.5, 1.1, 0.75}},
            {"parity:big", 90, "minecraft:player", {0, 2.22001f, 1}, {-1, 0.6, 0}},
            {"minecraft:minecart", 0, "minecraft:player", {0, 1.02001f, 0}, {0, -0.6, 0}},
            {"minecraft:pig", 0, "minecraft:player", {0, 1.85001f, 0}, {0, 0.23, 0}},
            {"minecraft:boat", 0, "minecraft:zombie", {0, -0.7f, 0}, {0, -0.7, 0}},
            {"minecraft:boat", 0, "minecraft:cow", {0, -0.2f, 0}, {0, -0.2, 0}},
            {"parity:mid", 0, "minecraft:zombie", {0, 0, 0}, {0, 0, 0}},
            {"parity:big", 0, "minecraft:zombie", {0, 0.5f, 1}, {0, 0.5, 1}},
            {"minecraft:player", 180, "minecraft:parrot", {0.4f, -0.2f, -0.1f}, {-0.4, 1.42, 0.1}},
        };
        for (const Case& c : cases)
            for (const bool classic : {false, true})
                EXPECT_LT(glm::distance(seated(c.mount, c.yaw, c.rider, c.seat, classic) - mountAt, c.feet),
                          1e-4)
                    << c.rider << " on " << c.mount << " at yaw " << c.yaw << " classic " << classic;

        for (const bool classic : {false, true}) {
            EXPECT_EQ(seated("hivemounts:starship", 0, "minecraft:player", {}, classic),
                      glm::dvec3(3, 151, 3))
                << "an empty seat leaves a player where the server put it";
            const glm::dvec3 tnt = seated("minecraft:player", 0, "minecraft:tnt", {}, classic);
            EXPECT_NEAR(tnt.y - mountAt.y, entity::kPlayerEye - 0.49, 1e-6)
                << "TNT with an empty seat still follows the centre of its carrier";
            const glm::dvec3 arrow = seated("minecraft:player", 0, "minecraft:arrow", {}, classic);
            EXPECT_NEAR(arrow.y - mountAt.y, entity::kPlayerEye, 1e-6)
                << "an arrow flies at the eyes of the hidden player that carries it";
        }
    }

    TEST(HandlerDispatch, JavaRiderKeepsJavaSeat) {
        using namespace perlin;
        entity::EntityRenderer renderer{test::G().uiAssets, test::G().mcFont, test::G().blockRegistry,
                                        test::G().serverPacks, test::G().materials};
        entity::EntityTracker tracker;
        tracker.AddEntity(1, 1, "minecraft:horse", {4, 64, 4}, 0, 30, 30, 0, 1, 0, 0, 0);
        tracker.AddPlayer(2, 2, "rider", "Rider", {3, 64, 3}, 0, 0, 0, 0, "", true);
        tracker.SetVehicle(2, 1);
        std::vector<entity::Entity> actors(2);
        EXPECT_TRUE(tracker.Find(1, actors[0]));
        EXPECT_TRUE(tracker.Find(2, actors[1]));
        actors[1].javaEdition = true;
        const auto horse = actors[0];
        renderer.ResolveSeats(actors, false);
        EXPECT_EQ(actors[1].pos, renderer.SeatPosition(horse));
    }

    TEST(HandlerDispatch, CommandAliases) {
        using namespace perlin;
        bedrock::GameSession session;
        session.BeginReplayMode("command aliases", 7, kBedrockProtocol);
        proto::AvailableCommandsPacket packet;
        packet.enumValues = {"joinfriend", "jf", "JF", "queue", "q"};
        packet.enums = {{"joinfriendAliases", {0, 1, 2, 3, 99}}, {"queueAliases", {3, 4}}};
        packet.commandData.resize(3);
        packet.commandData[0].name = "joinfriend";
        packet.commandData[0].alias = 0;
        packet.commandData[1].name = "queue";
        packet.commandData[1].alias = 1;
        packet.commandData[2].name = "help";
        packet.commandData[2].alias = -1;
        Inject(session, packet);
        const auto commands = session.ServerUi().Commands();
        ASSERT_EQ(commands.size(), 3u);
        // Neither duplicates, names of commands nor values outside the list.
        EXPECT_EQ(commands[0].aliases, std::vector<std::string>{"jf"});
        EXPECT_EQ(commands[1].aliases, std::vector<std::string>{"q"});
        EXPECT_TRUE(commands[2].aliases.empty());
    }

    TEST(HandlerDispatch, BlockExplosions) {
        using namespace perlin;
        bedrock::GameSession session;
        session.BeginReplayMode("block explosion", 7, kBedrockProtocol);
        const auto tag = [](uint8_t type, const std::string& name, auto value) {
            net::Nbt nbt;
            net::WriteStream out(nbt.bytes);
            out.u8(type);
            uint32_t length = static_cast<uint32_t>(name.size());
            out.varint(length);
            nbt.bytes.insert(nbt.bytes.end(), name.begin(), name.end());
            if constexpr (std::is_same_v<decltype(value), float>)
                out.le(value);
            else
                out.zigzag(value);
            return nbt;
        };
        proto::LevelEventGenericPacket packet;
        packet.eventId = 2026;
        packet.nbt = {tag(5, "originX", 10.5f), tag(5, "originY", 64.0f),  tag(5, "originZ", -3.5f),
                      tag(5, "pos0x", 9.0f),    tag(5, "pos0y", 63.0f),    tag(5, "pos0z", -4.0f),
                      tag(5, "pos1x", 11.0f),   tag(5, "pos1y", 62.0f),    tag(5, "pos1z", -2.0f),
                      tag(5, "radius", 4.0f),   tag(3, "size", int32_t{2})};
        Inject(session, packet);
        const auto events = session.Events().TakeParticles();
        ASSERT_EQ(events.size(), 1u);
        ASSERT_TRUE(events[0].explosion);
        EXPECT_EQ(events[0].explosion->radius, 4.0f);
        EXPECT_EQ(events[0].explosion->origin, glm::dvec3(10.5, 64.0, -3.5));
        EXPECT_EQ(events[0].explosion->blocks,
                  (std::vector<glm::dvec3>{{9.0, 63.0, -4.0}, {11.0, 62.0, -2.0}}));
        packet.nbt = {tag(5, "pos4000000000x", 1.0f), tag(5, "x", 1.0f), tag(3, "size", int32_t{-5})};
        Inject(session, packet);
        packet.eventId = 2025;
        Inject(session, packet);
        EXPECT_TRUE(session.Events().TakeParticles().empty()) << "malformed or other events add nothing";
    }

    TEST(HandlerDispatch, JavaTotemPlaysParticlesSoundAndAnimation) {
        using namespace perlin;
        for (const auto [version, id] :
             {std::pair{java::Version::Release189, 0x1au}, std::pair{java::Version::Release1122, 0x1bu},
              std::pair{java::Version::Release1201, 0x1cu}}) {
            SCOPED_TRACE(id);
            java::GameSession session{version};
            session.BeginReplay("java", "00000000-0000-0000-0000-000000000001", 7);
            const auto pop = [&](uint32_t entity) {
                java::Writer packet;
                packet.U32(entity);
                packet.U8(35);
                session.InjectIncoming(id, packet.bytes);
            };
            pop(7);
            auto particles = session.Events().TakeParticles();
            ASSERT_EQ(particles.size(), 1);
            EXPECT_EQ(particles[0].totemTarget, 7);
            EXPECT_EQ(session.Events().TakeSounds().size(), 1);
            EXPECT_EQ(session.World().TakeScreenAnimation().effect, session::ScreenAnimation::kTotem);
            pop(99);
            EXPECT_TRUE(session.Events().TakeParticles().empty()) << "an entity nobody knows";
            EXPECT_LT(session.World().TakeScreenAnimation().effect, 0);
        }
    }

    TEST(HandlerDispatch, BedrockTotemPlaysParticlesAndAnimation) {
        using namespace perlin;
        bedrock::GameSession session;
        session.BeginReplayMode("totem", 7, kBedrockProtocol);
        proto::AddPlayerPacket other;
        other.runtimeId = 9;
        other.uniqueId = 29;
        other.username = "Other";
        Inject(session, other);
        proto::EntityEventPacket pop;
        pop.eventId = proto::EntityEventPacketEventId::ConsumeTotem;
        pop.runtimeEntityId = 9;
        Inject(session, pop);
        auto particles = session.Events().TakeParticles();
        ASSERT_EQ(particles.size(), 1);
        EXPECT_EQ(particles[0].totemTarget, 9);
        EXPECT_TRUE(session.Events().TakeSounds().empty());
        proto::LevelEventPacket sound;
        sound.event = proto::LevelEventPacketEvent::SoundTotem;
        Inject(session, sound);
        const auto sounds = session.Events().TakeSounds();
        ASSERT_EQ(sounds.size(), 1) << "the server sends both packets, and the sound is heard once";
        EXPECT_EQ(sounds[0].name, "random.totem");
        EXPECT_LT(session.World().TakeScreenAnimation().effect, 0) << "only the player's own totem is shown";
        pop.runtimeEntityId = 7;
        Inject(session, pop);
        particles = session.Events().TakeParticles();
        ASSERT_EQ(particles.size(), 1);
        EXPECT_EQ(particles[0].totemTarget, 7);
        EXPECT_EQ(session.World().TakeScreenAnimation().effect, session::ScreenAnimation::kTotem);
    }

    TEST(HandlerDispatch, HeldMapPackets) {
        using namespace perlin;
        constexpr int64_t mapId = -0x5012345678LL;
        bedrock::GameSession session;
        session.BeginReplayMode("held-map", 7, kBedrockProtocol);
        int requests = 0;
        session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
            if (id != proto::MapInfoRequestPacket::kId)
                return;
            ++requests;
            proto::MapInfoRequestPacket packet;
            net::ReadStream stream(bytes.data(), bytes.size());
            EXPECT_TRUE(proto::Read(stream, packet))
                << "a held-map request sends the full map ID without client terrain pixels";
            EXPECT_EQ(stream.remaining(), 0);
            EXPECT_EQ(packet.mapId, mapId);
            EXPECT_TRUE(packet.clientPixels.empty());
        });
        proto::ItemRegistryPacket registry;
        proto::ItemstatesEntry definition;
        definition.name = "minecraft:filled_map";
        definition.runtimeId = 24;
        registry.itemstates.push_back(definition);
        Inject(session, registry);

        proto::InventorySlotPacket slot;
        slot.windowId = proto::WindowIDVarint::Inventory;
        slot.item.networkId = 24;
        slot.item.count = 1;
        proto::ItemExtraDataWithoutBlockingTick extra;
        extra.hasNbt = proto::ItemExtraDataWithoutBlockingTickHasNbt::True;
        extra.nbt.emplace();
        extra.nbt->version = 1;
        extra.nbt->nbt.bytes = {10, 0, 0, 4, 8, 0, 'm', 'a', 'p', '_', 'u', 'u', 'i', 'd'};
        net::WriteStream nbt(extra.nbt->nbt.bytes);
        nbt.le(mapId);
        uint8_t end = 0;
        nbt.u8(end);
        slot.item.extra = std::move(extra);
        Inject(session, slot);
        const auto item = ToHudItem(session.Carried().inventory.hotbar[0]);
        EXPECT_EQ(item.mapId, mapId) << "the held item keeps the 64-bit Bedrock map UUID";

        session.RequestMapIfMissing(mapId);
        session.RequestMapIfMissing(mapId);
        EXPECT_EQ(requests, 1) << "rendering an uncached map throttles repeated map requests";
        proto::ClientboundMapItemDataPacket data;
        data.mapId = mapId;
        data.scale = 1;
        data.width = data.height = 1;
        data.xOffset = 127;
        data.yOffset = 2;
        data.pixels = std::vector<int32_t>{std::bit_cast<int32_t>(uint32_t{0xFF443322})};
        data.trackedObjects.emplace();
        data.decorations = std::vector<proto::MapDecoration>{
            {proto::MapDecorationType::MarkerWhite, 12, 0xF0, 0x40, "", -1}};
        Inject(session, data);
        const auto received = session.ServerUi().Map(mapId);
        ASSERT_TRUE(received)
            << "a partial Bedrock map packet updates the right texel and preserves its RGB channels";
        ASSERT_EQ(received->pixels.size(), 128 * 128);
        EXPECT_EQ(received->pixels[383], 0xFF223344u);
        EXPECT_EQ(received->pixels[384], 0);
        ASSERT_TRUE(received) << "locator map decorations retain signed positions and their rotation";
        ASSERT_EQ(received->markers.size(), 1);
        EXPECT_EQ(received->markers[0].x, -16);
        EXPECT_EQ(received->markers[0].rotation, 12);
        session.RequestMapIfMissing(mapId);
        EXPECT_EQ(requests, 1) << "cached map pixels satisfy the held map request";
        session.Observers().SetSentTap({});
    }

    TEST(HandlerDispatch, MobStatePackets) {
        using namespace perlin;
        using namespace proto;
        using Key = MetadataDictionaryEntryKey;
        bedrock::GameSession session;
        session.BeginReplayMode("mobs", 7, kBedrockProtocol);
        AddEntityPacket spawn;
        spawn.runtimeId = 8;
        spawn.uniqueId = 28;
        spawn.entityType = "minecraft:warden";
        Inject(session, spawn);

        SetEntityDataPacket data;
        data.runtimeEntityId = 8;
        const auto add = [&](Key key, MetadataDictionaryEntryType type) -> auto& {
            auto& field = data.metadata.emplace_back();
            field.key = key;
            field.type = type;
            return field.value.emplace<4>();
        };
        add(Key::ChargeAmount, MetadataDictionaryEntryType::Byte).emplace<1>(64);
        add(Key::ShulkerAttachFace, MetadataDictionaryEntryType::Byte).emplace<1>(4);
        add(Key::WitherAerialAttack, MetadataDictionaryEntryType::Short).emplace<2>(0);
        for (const auto& [key, value] :
             {std::pair{Key::LimitedLife, 22}, std::pair{Key::ShulkerPeekId, 30},
              std::pair{Key::WitherInvulnerableTicks, 200}, std::pair{Key::HeartbeatIntervalTicks, 40},
              std::pair{Key::FuseLength, 70}})
            add(key, MetadataDictionaryEntryType::Int).emplace<3>(value);
        Inject(session, data);
        entity::Entity mob;
        ASSERT_TRUE(session.Entities().Find(8, mob));
        EXPECT_EQ(mob.chargeAmount, 64);
        EXPECT_EQ(mob.limitedLife, 22);
        EXPECT_EQ(mob.peekTarget, 30);
        EXPECT_EQ(mob.attachFace, 4);
        EXPECT_EQ(mob.invulnerableTicks, 200);
        EXPECT_FALSE(mob.aerialAttack);
        EXPECT_EQ(mob.heartbeatInterval, 40);
        EXPECT_EQ(mob.fuseTicks, 70);

        EntityEventPacket event;
        event.runtimeEntityId = 8;
        for (const auto id : {EntityEventPacketEventId::VibrationDetected, EntityEventPacketEventId::ArmSwing,
                              EntityEventPacketEventId::IronGolemOfferFlower}) {
            event.eventId = id;
            Inject(session, event);
        }
        ASSERT_TRUE(session.Entities().Find(8, mob));
        EXPECT_EQ(mob.vibrationTicks, 0);
        EXPECT_EQ(mob.attackTicks, 10);
        EXPECT_EQ(mob.offerFlowerTicks, 400);
    }

    TEST(HandlerDispatch, LightningExpiresWithoutAServerRemoval) {
        using namespace perlin;
        bedrock::GameSession session;
        session.BeginReplayMode("lightning", 7, kBedrockProtocol);

        proto::AddEntityPacket strike;
        strike.entityType = "minecraft:lightning_bolt";
        strike.position = {0, 64, 0};
        for (int id = 100; id < 164; ++id) {
            strike.runtimeId = id;
            strike.uniqueId = -id;
            Inject(session, strike);
        }
        auto& tracker = session.Entities();
        std::vector<entity::Entity> visible;
        tracker.Snapshot(visible);
        ASSERT_EQ(visible.size(), 64u);
        for (int tick = 0; tick < 14; ++tick)
            tracker.TickInterpolation();

        // A resync of an existing strike must not start a new lifetime.
        Inject(session, strike);
        strike.runtimeId = 164;
        strike.uniqueId = -164;
        Inject(session, strike);
        tracker.Snapshot(visible);
        ASSERT_EQ(visible.size(), 65u);

        tracker.TickInterpolation();
        tracker.Snapshot(visible);
        ASSERT_EQ(visible.size(), 1u);
        EXPECT_EQ(visible.front().runtimeId, strike.runtimeId);
        entity::Entity retired;
        EXPECT_FALSE(tracker.FindUnique(-163, retired));
        for (int tick = 0; tick < 14; ++tick)
            tracker.TickInterpolation();
        tracker.Snapshot(visible);
        EXPECT_TRUE(visible.empty());
    }

    TEST(HandlerDispatch, LightningRemovalLeavesAReplacementActorAlone) {
        using namespace perlin;
        bedrock::GameSession session;
        session.BeginReplayMode("lightning", 7, kBedrockProtocol);
        proto::AddEntityPacket spawn;
        spawn.entityType = "minecraft:lightning_bolt";
        spawn.runtimeId = 8;
        spawn.uniqueId = 28;
        Inject(session, spawn);

        proto::RemoveEntityPacket remove;
        remove.entityIdSelf = spawn.uniqueId;
        Inject(session, remove);
        auto& tracker = session.Entities();
        entity::Entity current;
        EXPECT_FALSE(tracker.Find(spawn.runtimeId, current));

        spawn.entityType = "minecraft:armor_stand";
        spawn.uniqueId = 29;
        Inject(session, spawn);
        for (int tick = 0; tick < 15; ++tick)
            tracker.TickInterpolation();
        ASSERT_TRUE(tracker.Find(spawn.runtimeId, current));
        EXPECT_EQ(current.type, "minecraft:armor_stand");
    }

    TEST(HandlerDispatch, ProjectilePackets) {
        using namespace perlin;
        bedrock::GameSession session;
        session.BeginReplayMode("projectile", 7, kBedrockProtocol);
        constexpr int64_t ownerId = (1LL << 54) + 1;
        proto::MetadataDictionaryEntry owner;
        owner.key = proto::MetadataDictionaryEntryKey::OwnerEid;
        owner.type = proto::MetadataDictionaryEntryType::Long;
        owner.value.emplace<4>().emplace<8>(ownerId);
        proto::AddEntityPacket spawn;
        spawn.entityType = "minecraft:arrow";
        spawn.runtimeId = 8;
        spawn.uniqueId = 27;
        spawn.position = {2, 65.5f, 4};
        spawn.velocity = {3, 0, 0};
        spawn.metadata.push_back(owner);
        Inject(session, spawn);
        entity::Entity arrow;
        EXPECT_TRUE(session.Entities().Find(8, arrow))
            << "arrow spawn preserves the full owner ID, origin and velocity";
        EXPECT_EQ(arrow.ownerUid, ownerId);
        EXPECT_EQ(arrow.pos, glm::dvec3(2, 65.5, 4));
        EXPECT_EQ(arrow.vel, glm::dvec3(3, 0, 0));
        proto::EntityEventPacket shake;
        shake.runtimeEntityId = 8;
        shake.eventId = proto::EntityEventPacketEventId::ArrowShake;
        Inject(session, shake);
        EXPECT_TRUE(session.Entities().Find(8, arrow)) << "impact stops a spawned arrow";
        EXPECT_EQ(arrow.arrowShakeTicks, 7);
        EXPECT_EQ(arrow.vel, glm::dvec3(0));
        proto::MotionPredictionHintsPacket hint;
        hint.entityRuntimeId = 8;
        hint.velocity = {-1, 0, 0};
        Inject(session, hint);
        EXPECT_TRUE(session.Entities().Find(8, arrow)) << "a moving hint supersedes the impact";
        EXPECT_FALSE(arrow.arrowStopped);
        EXPECT_EQ(arrow.arrowShakeTicks, 0);
        EXPECT_EQ(arrow.vel, glm::dvec3(-1, 0, 0));
    }

    TEST(HandlerDispatch, PlayerSwingPackets) {
        using namespace perlin;
        using namespace proto;
        for (const int protocol : {2193, 2225, kBedrockProtocol}) {
            bedrock::GameSession session;
            session.BeginReplayMode("swing", 7, protocol);
            session.Entities().AddPlayer(8, 28, "swing-player", "Player", {0, 64, 0}, 0, 0, 0, 0,
                                         "minecraft:diamond_sword");
            session.Entities().SetOffHand(8, "minecraft:diamond_spear");
            AnimatePacket swing;
            swing.runtimeEntityId = 8;
            swing.actionId = AnimatePacketActionId::SwingArm;
            entity::Entity actor;
            const net::context::ScopedSettings context({protocol, -1});
            if (protocol >= 2225) {
                swing.hand = 1;
                Inject(session, swing);
                EXPECT_TRUE(session.Entities().Find(8, actor));
                EXPECT_EQ(actor.swingSerial, 0u) << "the offhand swings only with its experiment";
            }
            session.Carried().offhandParity = true;
            for (const uint8_t hand : {0, 1, 2}) {
                swing.hand = hand;
                Inject(session, swing);
                const auto expected =
                    protocol >= 2225 && hand <= 1 ? std::optional<bool>{hand == 1} : std::nullopt;
                EXPECT_TRUE(session.Entities().Find(8, actor))
                    << "remote swings preserve the wire hand only when the protocol carries a valid value";
                EXPECT_EQ(actor.swingSerial, hand + 1u);
                EXPECT_EQ(actor.swingOffhand, expected);
            }
        }
    }

    TEST(HandlerDispatch, PlayerSwingEffects) {
        using namespace perlin;
        using namespace proto;
        bedrock::GameSession session;
        session.BeginReplayMode("swing-effects", 7, kBedrockProtocol);
        session.Entities().AddPlayer(8, 28, "swing-player", "Player", {0, 64, 0}, 0, 0, 0, 0, "");
        SimClock::EnterVirtual();
        MobEffectPacket effect;
        effect.runtimeEntityId = 8;
        effect.eventId = MobEffectPacketEventId::Add;
        effect.effectId = 3;
        effect.amplifier = 1;
        effect.duration = 20;
        Inject(session, effect);
        SimClock::Advance(25);
        effect.eventId = MobEffectPacketEventId::Update;
        effect.amplifier = 0;
        effect.duration = 100;
        Inject(session, effect);
        effect.eventId = MobEffectPacketEventId::Add;
        effect.effectId = 26;
        effect.amplifier = 3;
        effect.duration = -1;
        Inject(session, effect);
        effect.effectId = 4;
        effect.amplifier = 2;
        Inject(session, effect);
        entity::Entity actor;
        const auto now = SimClock::Now();
        EXPECT_TRUE(session.Entities().Find(8, actor))
            << "remote haste, conduit power and mining fatigue retain their separate amplifiers";
        EXPECT_EQ(actor.swingHaste.AmplifierAt(now), 1);
        EXPECT_EQ(actor.swingConduit.AmplifierAt(now), 3);
        EXPECT_EQ(actor.swingFatigue.AmplifierAt(now), 2);
        SimClock::Advance(975);
        EXPECT_EQ(actor.swingHaste.AmplifierAt(SimClock::Now()), -1)
            << "a weaker update does not extend an existing effect, and infinite effects do not expire";
        EXPECT_EQ(actor.swingConduit.AmplifierAt(SimClock::Now()), 3);
        effect.eventId = MobEffectPacketEventId::Remove;
        effect.effectId = 26;
        Inject(session, effect);
        EXPECT_TRUE(session.Entities().Find(8, actor))
            << "removing one remote swing effect leaves the other effects active";
        EXPECT_EQ(actor.swingConduit.AmplifierAt(SimClock::Now()), -1);
        EXPECT_EQ(actor.swingFatigue.AmplifierAt(SimClock::Now()), 2);
        SimClock::ExitVirtual();
    }

    TEST(HandlerDispatch, SpearImpactPackets) {
        using namespace perlin;
        using namespace proto;
        constexpr int slot = 0;
        constexpr auto spear = "minecraft:wooden_spear";
        bedrock::GameSession session;
        session.BeginReplayMode("spear", 7, kBedrockProtocol);
        session.Entities().AddPlayer(8, 28, "spear-player", "Spear", {0, 64, 0}, 0, 0, 0, 0, spear);
        session.Entities().AddPlayer(9, 29, "other-player", "Other", {0, 64, 0}, 0, 0, 0, 0, spear);
        EntityEventPacket hit;
        hit.runtimeEntityId = 8;
        hit.eventId = EntityEventPacketEventId::KineticDamageDealt;
        Inject(session, hit);

        entity::Entity actor;
        EXPECT_TRUE(session.Entities().Find(8, actor))
            << "kinetic damage starts recoil on the packet's spear wielder";
        EXPECT_GE(actor.spearRecoil.Age(SimClock::Now()), 0);
        EXPECT_TRUE(session.Entities().Find(9, actor)) << "kinetic damage leaves another spear wielder alone";
        EXPECT_LT(actor.spearRecoil.Age(SimClock::Now()), 0);
        session.Entities().SetHeld(8, "minecraft:stick");
        EXPECT_TRUE(session.Entities().Find(8, actor)) << "switching weapons clears a remote recoil";
        EXPECT_LT(actor.spearRecoil.Age(SimClock::Now()), 0);
        session.Entities().SetOffHand(8, spear);
        Inject(session, hit);
        EXPECT_TRUE(session.Entities().Find(8, actor))
            << "kinetic damage recoils the remote offhand when it holds the spear";
        EXPECT_GE(actor.offhandSpearRecoil.Age(SimClock::Now()), 0);
        EXPECT_LT(actor.spearRecoil.Age(SimClock::Now()), 0);
        session.Entities().SetOffHand(8, "minecraft:stick");
        EXPECT_TRUE(session.Entities().Find(8, actor)) << "switching the remote offhand clears its recoil";
        EXPECT_LT(actor.offhandSpearRecoil.Age(SimClock::Now()), 0);

        ItemRegistryPacket registry;
        ItemstatesEntry item;
        item.name = spear;
        item.runtimeId = 5;
        registry.itemstates.push_back(item);
        Inject(session, registry);
        InventorySlotPacket held;
        held.windowId = static_cast<WindowIDVarint>(WindowID::Inventory);
        held.container = FullContainerName{};
        held.container->containerId = ContainerSlotType::HotbarAndInventory;
        held.slot = slot;
        held.item.networkId = item.runtimeId;
        held.item.count = 1;
        held.item.hasStackId = true;
        held.item.stackId = 29;
        held.item.extra = ItemExtraDataWithoutBlockingTick{};
        Inject(session, held);
        hit.runtimeEntityId = 7;
        Inject(session, hit);
        EXPECT_GE(session.Entities().LocalSpearRecoil(spear, slot).Age(SimClock::Now()), 0)
            << "local kinetic damage applies only to the spear slot selected on impact";
        EXPECT_LT(session.Entities().LocalSpearRecoil(spear, slot + 1).Age(SimClock::Now()), 0);
        held.windowId = WindowIDVarint::Offhand;
        held.container->containerId = ContainerSlotType::Offhand;
        Inject(session, held);
        session.Carried().useOffhand = true;
        Inject(session, hit);
        EXPECT_GE(session.Entities().LocalSpearRecoil(spear, inventory::kOffhand).Age(SimClock::Now()), 0)
            << "offhand kinetic damage is scoped to the offhand slot even with matching spears";
        EXPECT_LT(session.Entities().LocalSpearRecoil(spear, slot).Age(SimClock::Now()), 0);
    }

    struct InventoryRig {
        perlin::bedrock::GameSession session;
        std::vector<perlin::proto::ItemStackRequest> requests;
        bool shields = false;

        explicit InventoryRig(int protocol = perlin::kBedrockProtocol) {
            using namespace perlin;
            session.BeginReplayMode("inventory", 7, protocol);
            session.Observers().SetSentTap([this](uint32_t id, const std::vector<uint8_t>& bytes) {
                if (id != proto::ItemStackRequestPacket::kId)
                    return;
                proto::ItemStackRequestPacket packet;
                net::ReadStream stream(bytes.data(), bytes.size());
                EXPECT_TRUE(proto::Read(stream, packet)) << "inventory request encodes fully";
                EXPECT_EQ(stream.remaining(), 0);
                for (const auto& request : packet.requests)
                    requests.push_back(request);
            });
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry item;
            item.name = "minecraft:arrow";
            item.runtimeId = 5;
            registry.itemstates.push_back(item);
            item.name = "minecraft:saddle";
            item.runtimeId = 6;
            registry.itemstates.push_back(item);
            Inject(session, registry);
        }

        ~InventoryRig() {
            session.Observers().SetSentTap({});
        }

        void Open(perlin::proto::WindowType type) {
            perlin::proto::ContainerOpenPacket packet;
            packet.windowId = static_cast<perlin::proto::WindowID>(1);
            packet.windowType = type;
            Inject(session, packet);
        }

        void Store(int window, perlin::proto::ContainerSlotType type, int slot, int count, int stackId) {
            using namespace perlin::proto;
            InventorySlotPacket packet;
            packet.windowId = static_cast<WindowIDVarint>(window);
            packet.container = FullContainerName{};
            packet.container->containerId = type;
            packet.slot = slot;
            packet.item.networkId = type == ContainerSlotType::HorseEquip && slot == 0 ? 6 : 5;
            packet.item.count = static_cast<uint16_t>(count);
            packet.item.hasStackId = true;
            packet.item.stackId = stackId;
            if (shields)
                packet.item.extra = ItemExtraDataWithBlockingTick{};
            else
                packet.item.extra = ItemExtraDataWithoutBlockingTick{};
            Inject(session, packet);
        }

        // An idle client accepts authoritative corrections starting at its initial request ID.
        void Respond(perlin::proto::ContainerSlotType type, int slot, int count, int stackId,
                     int32_t requestId = -3) {
            using namespace perlin::proto;
            ItemStackResponsePacket packet;
            ItemStackResponsesEntry response;
            response.status = ItemStackResponsesEntryStatus::Ok;
            response.requestId = requestId;
            response.containers.emplace();
            ItemStackResponsesEntryContainersEntry container;
            container.slotType.containerId = type;
            ItemStackResponsesEntryContainersEntrySlotsEntry entry;
            entry.slot = static_cast<uint8_t>(slot);
            entry.hotbarSlot = static_cast<uint8_t>(slot);
            entry.count = static_cast<uint8_t>(count);
            if (count > 0)
                entry.itemStackId = stackId;
            container.slots.push_back(entry);
            response.containers->push_back(container);
            packet.responses.push_back(response);
            Inject(session, packet);
        }
    };
}

namespace {
    // A server that gives a stack a new ID on every change and refuses any request naming an old one.
    struct StrictStacks {
        struct Stack {
            int count = 0;
            int32_t id = 0;
            int32_t request = 0;
        };
        std::map<std::pair<perlin::proto::ContainerSlotType, int>, Stack> slots;
        int32_t nextId = 1000;

        bool Named(const Stack& stack, int32_t quoted) const {
            return quoted < 0 ? stack.request == quoted : stack.id == quoted;
        }

        bool Apply(const perlin::proto::ItemStackRequest& request) {
            const auto before = slots;
            for (const auto& action : request.actions) {
                Stack& source = slots[{action.source.slotType.containerId, action.source.slot}];
                Stack& target = slots[{action.destination.slotType.containerId, action.destination.slot}];
                if (!Named(source, action.source.stackId) || !Named(target, action.destination.stackId) ||
                    source.count < action.count || target.count + action.count > 64) {
                    slots = before;
                    return false;
                }
                source.count -= action.count;
                target.count += action.count;
                for (Stack* changed : {&source, &target})
                    *changed = changed->count ? Stack{changed->count, nextId++, request.requestId} : Stack{};
            }
            return true;
        }
    };

    TEST(HandlerDispatch, SplitDragSendsOneGroupOfRequests) {
        using namespace perlin;
        using C = proto::ContainerSlotType;
        constexpr auto dragId = proto::ServerboundCursorItemDragPacket::kId;
        constexpr auto requestId = proto::ItemStackRequestPacket::kId;
        const std::vector<int> slots{18, 19, 20, 9, 10, 0, 8};
        const auto uiWindow = static_cast<int>(proto::WindowIDVarint::Ui);
        const auto hold = [&](InventoryRig& rig, StrictStacks& server) {
            rig.Store(uiWindow, C::Cursor, 0, 64, 20);
            server.slots[{C::Cursor, 0}] = {64, 20, 0};
        };
        const auto countAt = [](InventoryRig& rig, int slot) {
            const auto view = rig.session.Carried().inventory;
            return slot < inventory::kHotbarCount ? view.hotbar[slot].count
                                                  : view.main[slot - inventory::kHotbarCount].count;
        };

        for (int protocol : {2193, kBedrockProtocol}) {
            InventoryRig rig(protocol);
            StrictStacks server;
            hold(rig, server);
            std::vector<uint32_t> order;
            std::vector<uint8_t> markers;
            rig.session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                if (id != dragId && id != requestId)
                    return;
                order.push_back(id);
                if (id == dragId) {
                    markers.insert(markers.end(), body.begin(), body.end());
                    return;
                }
                proto::ItemStackRequestPacket packet;
                net::ReadStream stream(body.data(), body.size());
                EXPECT_TRUE(proto::Read(stream, packet)) << "split drag: the requests decode";
                rig.requests = packet.requests;
            });
            rig.session.Inventory().Spread(slots, 0);
            if (protocol == kBedrockProtocol) {
                EXPECT_EQ(order, (std::vector<uint32_t>{dragId, requestId, dragId}))
                    << "split drag: one packet of requests goes out between the start and stop markers";
                EXPECT_EQ(markers, (std::vector<uint8_t>{0, 1}));
            } else
                EXPECT_EQ(order, std::vector<uint32_t>{requestId})
                    << "split drag: versions without the marker only get the requests";
            EXPECT_EQ(rig.requests.size(), slots.size()) << "split drag: every slot has a request of its own";
            EXPECT_TRUE(std::ranges::all_of(rig.requests, [](const auto& r) {
                return r.actions.size() == 1;
            })) << "split drag: every slot has a request of its own";
            EXPECT_TRUE(std::ranges::all_of(rig.requests, [&](const auto& r) {
                return server.Apply(r);
            })) << "split drag: a server that renames changed stacks accepts every request";
            EXPECT_EQ((server.slots[{C::Cursor, 0}].count), 1)
                << "split drag: both sides end with the same stacks";
            EXPECT_TRUE(std::ranges::all_of(slots, [&](int slot) {
                return countAt(rig, slot) == 9;
            })) << "split drag: both sides end with the same stacks";
            EXPECT_EQ(rig.session.Carried().inventory.cursor.count, 1);
        }
    }

    TEST(HandlerDispatch, RefusedSplitDragRestoresTheStacks) {
        using namespace perlin;
        using C = proto::ContainerSlotType;
        const std::vector<int> slots{18, 19, 20, 9, 10, 0, 8};
        const auto uiWindow = static_cast<int>(proto::WindowIDVarint::Ui);
        const auto hold = [&](InventoryRig& rig, StrictStacks& server) {
            rig.Store(uiWindow, C::Cursor, 0, 64, 20);
            server.slots[{C::Cursor, 0}] = {64, 20, 0};
        };
        const auto countAt = [](InventoryRig& rig, int slot) {
            const auto view = rig.session.Carried().inventory;
            return slot < inventory::kHotbarCount ? view.hotbar[slot].count
                                                  : view.main[slot - inventory::kHotbarCount].count;
        };

        for (size_t refused : {size_t{0}, size_t{3}}) {
            InventoryRig rig;
            StrictStacks server;
            hold(rig, server);
            rig.session.Inventory().Spread(slots, 0);
            const auto requests = rig.requests;
            ASSERT_EQ(requests.size(), slots.size()) << "refused split drag: the requests are sent";
            proto::ItemStackResponsePacket reply;
            for (size_t i = 0; i < requests.size(); ++i) {
                if (i >= refused) {
                    reply.responses.push_back({.status = proto::ItemStackResponsesEntryStatus::Error,
                                               .requestId = requests[i].requestId});
                    continue;
                }
                auto accepted = test::Accepted(rig.session.Carried().inventory, requests[i]);
                // The server tells what the cursor holds after this request, not after the last one.
                for (auto& container : *accepted.containers)
                    if (container.slotType.containerId == C::Cursor)
                        container.slots.front().count = static_cast<uint8_t>(64 - 9 * (i + 1));
                reply.responses.push_back(std::move(accepted));
            }
            Inject(rig.session, reply);
            int placed = 0;
            for (int slot : slots)
                placed += countAt(rig, slot);
            EXPECT_EQ(placed, static_cast<int>(refused) * 9)
                << "refused split drag: the stacks return to the last accepted request";
            EXPECT_EQ(rig.session.Carried().inventory.cursor.count, 64 - placed);
            EXPECT_FALSE(rig.session.Inventory().Busy());
        }
    }

    // Menus of servers accept a click and list no slot: nothing has moved.
    TEST(HandlerDispatch, AcceptedClickWithoutSlotsMovesNothing) {
        using namespace perlin;
        using C = proto::ContainerSlotType;
        const auto acceptNothing = [](InventoryRig& rig, int32_t request) {
            proto::ItemStackResponsePacket reply;
            reply.responses.push_back(
                {.status = proto::ItemStackResponsesEntryStatus::Ok,
                 .requestId = request,
                 .containers = std::vector<proto::ItemStackResponsesEntryContainersEntry>{}});
            Inject(rig.session, reply);
        };
        for (const bool closed : {false, true}) {
            InventoryRig rig;
            rig.Open(proto::WindowType::Container);
            rig.Store(1, C::Container, 4, 1, 42);
            rig.session.Inventory().ClickSlot(inventory::kChest0 + 4, false);
            ASSERT_EQ(rig.requests.size(), 1);
            EXPECT_EQ(rig.session.Carried().inventory.cursor.count, 1);
            const int32_t click = rig.requests[0].requestId;
            if (closed)
                rig.session.Inventory().Close();
            acceptNothing(rig, click);
            if (closed) {
                for (const auto& request : std::vector(rig.requests))
                    if (request.requestId != click)
                        acceptNothing(rig, request.requestId);
            } else
                EXPECT_EQ(rig.session.Carried().inventory.chest[4].count, 1)
                    << "the button is back in its slot";
            const auto view = rig.session.Carried().inventory;
            EXPECT_TRUE(view.cursor.Empty()) << "no item stays on the cursor, closed: " << closed;
            EXPECT_TRUE(std::ranges::all_of(view.hotbar, &session::ItemStackInfo::Empty));
            EXPECT_TRUE(std::ranges::all_of(view.main, &session::ItemStackInfo::Empty));
            EXPECT_FALSE(rig.session.Inventory().Busy());
        }
    }

    // CubeCraft sends the held stack with the name of an anvil slot. Without its new ID it cannot be put down.
    TEST(HandlerDispatch, HeldStackFollowsTheServerWhateverItsContainerIsCalled) {
        using namespace perlin;
        using C = proto::ContainerSlotType;
        const auto uiWindow = static_cast<int>(proto::WindowIDVarint::Ui);
        InventoryRig rig;
        rig.Open(proto::WindowType::Container);
        rig.Store(1, C::Container, 4, 3, 42);
        rig.session.Inventory().ClickSlot(inventory::kChest0 + 4, false);
        ASSERT_EQ(rig.requests.size(), 1);
        proto::ItemStackResponsePacket reply;
        reply.responses.push_back(test::Accepted(rig.session.Carried().inventory, rig.requests[0]));
        Inject(rig.session, reply);
        rig.Store(uiWindow, C::AnvilInput, 0, 3, 77);
        EXPECT_EQ(rig.session.Carried().inventory.cursor.count, 3);
        rig.requests.clear();
        rig.session.Inventory().ClickSlot(inventory::kChest0 + 5, false);
        ASSERT_EQ(rig.requests.size(), 1);
        ASSERT_EQ(rig.requests[0].actions.size(), 1);
        EXPECT_EQ(rig.requests[0].actions[0].source.stackId, 77);
    }

    TEST(HandlerDispatch, QuickMoveNamesTheSplitStacks) {
        using namespace perlin;
        using C = proto::ContainerSlotType;

        InventoryRig rig;
        StrictStacks server;
        rig.Open(proto::WindowType::Container);
        rig.Store(1, C::Container, 0, 40, 30);
        rig.Store(0, C::HotbarAndInventory, 0, 50, 31);
        rig.requests.clear();
        server.slots = {{{C::Container, 0}, {40, 30, 0}}, {{C::HotbarAndInventory, 0}, {50, 31, 0}}};
        rig.session.Inventory().ShiftClick(inventory::kChest0);
        ASSERT_EQ(rig.requests.size(), 1)
            << "quick move: a stack that fills two slots names itself by the request after the first";
        EXPECT_EQ(rig.requests[0].actions.size(), 2);
        EXPECT_TRUE(server.Apply(rig.requests[0]));
    }

    // Shops of servers tell a click on the menu from one on the own inventory by these names.
    TEST(HandlerDispatch, RequestsNameTheHotbarAndTheRestOfTheInventory) {
        using namespace perlin;
        using C = proto::ContainerSlotType;
        InventoryRig key;
        key.Open(proto::WindowType::Container);
        key.Store(0, C::HotbarAndInventory, 3, 20, 30);
        key.requests.clear();
        key.session.Inventory().HotbarKey(3, 4);
        ASSERT_EQ(key.requests.size(), 1);
        const auto& moved = key.requests[0].actions.at(0);
        EXPECT_EQ(moved.source.slotType.containerId, C::Hotbar);
        EXPECT_EQ(moved.source.slot, 3);
        EXPECT_EQ(moved.destination.slotType.containerId, C::Hotbar);
        EXPECT_EQ(moved.destination.slot, 4);

        InventoryRig click;
        click.Store(0, C::HotbarAndInventory, 9, 20, 30);
        click.requests.clear();
        click.session.Inventory().ClickSlot(9, false);
        ASSERT_EQ(click.requests.size(), 1);
        const auto& taken = click.requests[0].actions.at(0);
        EXPECT_EQ(taken.source.slotType.containerId, C::Inventory);
        EXPECT_EQ(taken.source.slot, 9);
        EXPECT_EQ(taken.destination.slotType.containerId, C::Cursor);
    }

    TEST(HandlerDispatch, QuickMoveHoldsTotemsAndShieldsInTheOffhand) {
        using namespace perlin;
        using C = proto::ContainerSlotType;
        const auto shiftClick = [](const std::string& name, int offhandCount, int count = 1) {
            InventoryRig rig;
            rig.shields = name == "minecraft:shield";
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry item;
            item.name = name;
            item.runtimeId = 5;
            registry.itemstates.push_back(item);
            Inject(rig.session, registry);
            if (offhandCount)
                rig.Store(119, C::Offhand, 0, offhandCount, 31);
            rig.Store(0, C::HotbarAndInventory, 0, count, 32);
            rig.session.Inventory().ShiftClick(0);
            const auto& slots = rig.session.Carried().inventory;
            EXPECT_TRUE(slots.hotbar[0].Empty());
            return std::pair{slots.offhand.count, slots.main[0].count};
        };
        EXPECT_EQ(shiftClick("minecraft:totem_of_undying", 0), std::pair(1, 0));
        EXPECT_EQ(shiftClick("minecraft:totem_of_undying", 1), std::pair(1, 1)) << "a full offhand";
        EXPECT_EQ(shiftClick("minecraft:shield", 0), std::pair(1, 0));
        EXPECT_EQ(shiftClick("minecraft:arrow", 0), std::pair(0, 1)) << "allowed there, but not moved";
        EXPECT_EQ(shiftClick("minecraft:filled_map", 0), std::pair(1, 0));
        EXPECT_EQ(shiftClick("minecraft:nautilus_shell", 0), std::pair(1, 0));
        EXPECT_EQ(shiftClick("minecraft:firework_rocket", 40, 30), std::pair(64, 6)) << "the rest moves on";
    }

    TEST(HandlerDispatch, HotbarKeyStacksMatchingPartialStacksBeforeSwapping) {
        using namespace perlin;
        using C = proto::ContainerSlotType;

        // Partial stack merge: 20 in hotbar slot 3 + 15 in main slot 0 (address 9) -> 35 and empty.
        {
            InventoryRig rig;
            StrictStacks server;
            rig.Store(0, C::HotbarAndInventory, 3, 20, 30);
            rig.Store(0, C::HotbarAndInventory, 9, 15, 31);
            rig.requests.clear();
            server.slots = {{{C::Hotbar, 3}, {20, 30, 0}}, {{C::Inventory, 9}, {15, 31, 0}}};
            rig.session.Inventory().HotbarKey(9, 3);
            ASSERT_EQ(rig.requests.size(), 1);
            ASSERT_EQ(rig.requests[0].actions.size(), 1);
            EXPECT_EQ(rig.requests[0].actions[0].typeId, proto::ItemStackRequestActionsEntryTypeId::Place);
            EXPECT_TRUE(server.Apply(rig.requests[0]));
            const auto& slots = rig.session.Carried().inventory;
            EXPECT_EQ(slots.hotbar[3].count, 35);
            EXPECT_TRUE(slots.main[0].Empty());
        }

        // Overflow merge: 50 in hotbar slot 3 + 30 in main slot 0 -> 64 and 16 left over.
        {
            InventoryRig rig;
            StrictStacks server;
            rig.Store(0, C::HotbarAndInventory, 3, 50, 40);
            rig.Store(0, C::HotbarAndInventory, 9, 30, 41);
            rig.requests.clear();
            server.slots = {{{C::Hotbar, 3}, {50, 40, 0}}, {{C::Inventory, 9}, {30, 41, 0}}};
            rig.session.Inventory().HotbarKey(9, 3);
            ASSERT_EQ(rig.requests.size(), 1);
            ASSERT_EQ(rig.requests[0].actions.size(), 1);
            EXPECT_EQ(rig.requests[0].actions[0].typeId, proto::ItemStackRequestActionsEntryTypeId::Place);
            EXPECT_TRUE(server.Apply(rig.requests[0]));
            const auto& slots = rig.session.Carried().inventory;
            EXPECT_EQ(slots.hotbar[3].count, 64);
            EXPECT_EQ(slots.main[0].count, 16);
        }

        // Full target hotbar slot still swaps.
        {
            InventoryRig rig;
            StrictStacks server;
            rig.Store(0, C::HotbarAndInventory, 3, 64, 50);
            rig.Store(0, C::HotbarAndInventory, 9, 10, 51);
            rig.requests.clear();
            server.slots = {{{C::Hotbar, 3}, {64, 50, 0}}, {{C::Inventory, 9}, {10, 51, 0}}};
            rig.session.Inventory().HotbarKey(9, 3);
            ASSERT_EQ(rig.requests.size(), 1);
            ASSERT_EQ(rig.requests[0].actions.size(), 1);
            EXPECT_EQ(rig.requests[0].actions[0].typeId, proto::ItemStackRequestActionsEntryTypeId::Swap);
            EXPECT_TRUE(server.Apply(rig.requests[0]));
            const auto& slots = rig.session.Carried().inventory;
            EXPECT_EQ(slots.hotbar[3].count, 10);
            EXPECT_EQ(slots.main[0].count, 64);
        }

        // Different items still swap.
        {
            InventoryRig rig;
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry item;
            item.name = "minecraft:ender_pearl";
            item.runtimeId = 7;
            registry.itemstates.push_back(item);
            Inject(rig.session, registry);
            rig.Store(0, C::HotbarAndInventory, 3, 10, 60);
            proto::InventorySlotPacket pearl;
            pearl.windowId = static_cast<proto::WindowIDVarint>(0);
            pearl.container = proto::FullContainerName{};
            pearl.container->containerId = C::HotbarAndInventory;
            pearl.slot = 9;
            pearl.item.networkId = 7;
            pearl.item.count = 10;
            pearl.item.hasStackId = true;
            pearl.item.stackId = 61;
            pearl.item.extra = proto::ItemExtraDataWithoutBlockingTick{};
            Inject(rig.session, pearl);
            rig.requests.clear();
            rig.session.Inventory().HotbarKey(9, 3);
            ASSERT_EQ(rig.requests.size(), 1);
            EXPECT_EQ(rig.requests[0].actions[0].typeId, proto::ItemStackRequestActionsEntryTypeId::Swap);
            const auto& slots = rig.session.Carried().inventory;
            EXPECT_EQ(slots.hotbar[3].name, "minecraft:ender_pearl");
            EXPECT_EQ(slots.main[0].name, "minecraft:arrow");
        }

        // 16-stackable item respects its stack limit (10 + 10 -> 16 and 4).
        {
            InventoryRig rig;
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry item;
            item.name = "minecraft:ender_pearl";
            item.runtimeId = 7;
            registry.itemstates.push_back(item);
            Inject(rig.session, registry);
            for (const auto [slot, stackId] : {std::pair{3, 70}, std::pair{9, 71}}) {
                proto::InventorySlotPacket pearl;
                pearl.windowId = static_cast<proto::WindowIDVarint>(0);
                pearl.container = proto::FullContainerName{};
                pearl.container->containerId = C::HotbarAndInventory;
                pearl.slot = slot;
                pearl.item.networkId = 7;
                pearl.item.count = 10;
                pearl.item.hasStackId = true;
                pearl.item.stackId = stackId;
                pearl.item.extra = proto::ItemExtraDataWithoutBlockingTick{};
                Inject(rig.session, pearl);
            }
            rig.requests.clear();
            rig.session.Inventory().HotbarKey(9, 3);
            ASSERT_EQ(rig.requests.size(), 1);
            EXPECT_EQ(rig.requests[0].actions[0].typeId, proto::ItemStackRequestActionsEntryTypeId::Place);
            const auto& slots = rig.session.Carried().inventory;
            EXPECT_EQ(slots.hotbar[3].count, 16);
            EXPECT_EQ(slots.main[0].count, 4);
        }
    }
}

namespace perlin::test {
    TEST(HandlerDispatch, EquipmentSurvivesInventoryChangesUntilTheNextRead) {
        LocalPlayer player;
        {
            InventoryRig rig;
            auto& view = rig.session.Carried().inventory;
            view.selected = 9;
            auto& stack = view.hotbar[8];
            stack.name = "minecraft:crossbow";
            stack.count = 1;
            stack.damage = 52;
            stack.maxDamage = 48;
            stack.crossbow = {2, CrossbowState::Projectile::Arrow};
            stack.lore = {"first line", "second line"};
            stack.contents = {{"minecraft:arrow", 0, 3, "spare arrows"}};
            view.armor[3] = stack;
            view.offhand = stack;
            player.ReadEquipment(rig.session);
            const auto& equipped = player.Equipped();
            EXPECT_EQ(equipped.selected, 8);
            EXPECT_EQ(equipped.held().aux, 48);
            EXPECT_EQ(equipped.armor[3], ToHudItem(stack));
            EXPECT_EQ(equipped.offhand, ToHudItem(stack));

            stack.maxDamage = 0;
            stack.aux = 7;
            stack.lore.clear();
            stack.contents.clear();
            view.armor[3] = {};
            view.offhand.count = 0;
            EXPECT_EQ(equipped.held().lore.size(), 2);
            EXPECT_EQ(equipped.held().contents.size(), 1);
            player.ReadEquipment(rig.session);
            EXPECT_EQ(equipped.held().maxDamage, 0);
            EXPECT_EQ(equipped.held().aux, 7);
            EXPECT_TRUE(equipped.held().lore.empty());
            EXPECT_TRUE(equipped.held().contents.empty());
            EXPECT_EQ(equipped.armor[3], ui::HudItem{});
            EXPECT_EQ(equipped.offhand, ui::HudItem{});
        }
        EXPECT_EQ(player.Equipped().held().name, "minecraft:crossbow");
        java::GameSession next(java::Version::Release189);
        next.Carried().inventory.selected = -1;
        player.ReadEquipment(next);
        EXPECT_EQ(player.Equipped().selected, 0);
        EXPECT_EQ(player.Equipped().hotbar[8], ui::HudItem{});
    }

    TEST(HandlerDispatch, EquipmentUpdatesTheRightSlot) {
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            using C = proto::ContainerSlotType;
            InventoryRig rig(protocol);
            rig.Store(0, C::HotbarAndInventory, 0, 5, 13);
            rig.Store(119, C::Offhand, 0, 7, 26);
            proto::MobEquipmentPacket equipment;
            equipment.runtimeEntityId = 7;
            equipment.windowId = proto::WindowID::Inventory;
            equipment.slot = 0;
            equipment.selectedSlot = 2;
            equipment.item.networkId = 6;
            equipment.item.count = 1;
            equipment.item.hasStackId = true;
            equipment.item.stackId = 77;
            equipment.item.extra = proto::ItemExtraDataWithoutBlockingTick{};
            Inject(rig.session, equipment);
            EXPECT_EQ(rig.session.Carried().inventory.selected, 2)
                << "equipment: local Inventory update selects the slot without replacing item contents";
            EXPECT_EQ(rig.session.Carried().inventory.hotbar[0].name, "minecraft:arrow");
            EXPECT_EQ(rig.session.Carried().inventory.hotbar[0].count, 5);
            equipment.windowId = static_cast<proto::WindowID>(119);
            equipment.selectedSlot = 4;
            Inject(rig.session, equipment);
            EXPECT_EQ(rig.session.Carried().inventory.selected, 2)
                << "equipment: local offhand equipment packet changes neither selection nor either hand";
            EXPECT_EQ(rig.session.Carried().inventory.hotbar[0].count, 5);
            EXPECT_EQ(rig.session.Carried().inventory.offhand.count, 7);
            equipment.windowId = static_cast<proto::WindowID>(1);
            Inject(rig.session, equipment);
            EXPECT_EQ(rig.session.Carried().inventory.selected, 2)
                << "equipment: other local equipment containers do not select the hotbar";
            equipment.windowId = proto::WindowID::Inventory;
            for (uint8_t slot : {uint8_t{9}, uint8_t{255}}) {
                equipment.selectedSlot = slot;
                Inject(rig.session, equipment);
                EXPECT_EQ(rig.session.Carried().inventory.selected, 2)
                    << "equipment: invalid selected slot is ignored instead of clamped";
            }
            equipment.runtimeEntityId = 8;
            equipment.selectedSlot = 3;
            Inject(rig.session, equipment);
            EXPECT_EQ(rig.session.Carried().inventory.selected, 2)
                << "equipment: another actor cannot change local selection";
            for (int32_t request : {0, 1, 2, -2, -4}) {
                rig.Respond(C::HotbarAndInventory, 0, 1, 99, request);
                EXPECT_EQ(rig.session.Carried().inventory.hotbar[0].count, 5)
                    << "inventory response: invalid and legacy IDs do not change ordinary inventory state";
                EXPECT_TRUE(rig.requests.empty());
            }
            rig.session.Inventory().ClickSlot(0, false);
            ASSERT_EQ(rig.requests.size(), 1)
                << "equipment: the next inventory request retains the authoritative slot's original stack ID";
            ASSERT_EQ(rig.requests[0].actions.size(), 1);
            EXPECT_EQ(rig.requests[0].actions[0].source.stackId, 13);

            bedrock::GameSession noPlayer;
            equipment.runtimeEntityId = 7;
            Inject(noPlayer, equipment);
            EXPECT_EQ(noPlayer.Carried().inventory.selected, 0)
                << "equipment: no local player means no local selection mutation";

            proto::PlayerHotbarPacket hotbar;
            hotbar.selectedSlot = 6;
            hotbar.windowId = static_cast<proto::WindowID>(119);
            hotbar.selectSlot = true;
            Inject(rig.session, hotbar);
            EXPECT_EQ(rig.session.Carried().inventory.selected, 6)
                << "hotbar: selection accepts the packet's nonzero container identifier";
            for (uint32_t slot : {9u, 255u, 0xffffffffu}) {
                hotbar.selectedSlot = slot;
                Inject(rig.session, hotbar);
                EXPECT_EQ(rig.session.Carried().inventory.selected, 6)
                    << "hotbar: invalid unsigned selected slots are ignored instead of clamped";
            }
            hotbar.selectedSlot = 1;
            hotbar.selectSlot = false;
            Inject(rig.session, hotbar);
            EXPECT_EQ(rig.session.Carried().inventory.selected, 6)
                << "hotbar: a packet without shouldSelectSlot cannot change selection";
            hotbar.selectSlot = true;
            Inject(noPlayer, hotbar);
            EXPECT_EQ(noPlayer.Carried().inventory.selected, 0)
                << "hotbar: no local player means no selection mutation";
        }
    }

    TEST(HandlerDispatch, ScoreTags) {
        using namespace perlin;
        bedrock::GameSession session;
        session.Entities().AddEntity(9, 90, "minecraft:armor_stand", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        proto::SetEntityDataPacket packet;
        packet.runtimeEntityId = 9;
        auto& tag = packet.metadata.emplace_back();
        tag.key = proto::MetadataDictionaryEntryKey::ScoreTag;
        tag.type = proto::MetadataDictionaryEntryType::String;
        tag.value.emplace<4>().emplace<5>("13.5 ♥\n117ms 0 CPS");
        Inject(session, packet);
        entity::Entity actor;
        EXPECT_TRUE(session.Entities().Find(9, actor))
            << "score tag: actor metadata preserves the secondary nametag's text and newlines";
        EXPECT_EQ(actor.scoreTag, "13.5 ♥\n117ms 0 CPS");
        tag.value.emplace<4>().emplace<5>("");
        Inject(session, packet);
        EXPECT_TRUE(session.Entities().Find(9, actor))
            << "score tag: an empty update removes the previous secondary nametag";
        EXPECT_TRUE(actor.scoreTag.empty());
    }

    TEST(HandlerDispatch, SleepingMetadata) {
        using namespace perlin;
        using namespace proto;
        bedrock::GameSession session;
        session.BeginReplayMode("sleeping", 7, kBedrockProtocol);
        session.Entities().AddPlayer(9, 90, "sleeping-player", "Sleeper", {}, 0, 0, 0, 0, "");
        SetEntityDataPacket update;
        MetadataDictionaryEntry bed;
        bed.key = MetadataDictionaryEntryKey::PlayerBedPosition;
        bed.type = MetadataDictionaryEntryType::Vec3I;
        bed.value.emplace<4>().emplace<Vec3I>(Vec3I{-3, 64, 12});
        MetadataDictionaryEntry flags;
        flags.key = MetadataDictionaryEntryKey::FlagsExtended;
        flags.type = MetadataDictionaryEntryType::Long;
        flags.value.emplace<2>(static_cast<int64_t>(FlagsMetadataFlags2::Sleeping));
        update.metadata = {bed, flags};
        update.runtimeEntityId = 7;
        Inject(session, update);
        update.runtimeEntityId = 9;
        Inject(session, update);
        entity::Entity actor;
        const glm::ivec3 expected{-3, 64, 12};
        EXPECT_TRUE(session.Player().Sleeping())
            << "sleeping metadata preserves the same bed coordinates for local and remote players";
        EXPECT_EQ(session.Player().BedPosition(), expected);
        EXPECT_TRUE(session.Entities().Find(9, actor));
        EXPECT_TRUE(actor.sleeping);
        EXPECT_EQ(actor.bedPosition, expected);
        flags.value.emplace<2>(0);
        update.metadata = {flags, bed};
        Inject(session, update);
        update.runtimeEntityId = 7;
        Inject(session, update);
        EXPECT_FALSE(session.Player().Sleeping())
            << "waking clears the bed association for local and remote players";
        EXPECT_FALSE(session.Player().BedPosition());
        EXPECT_TRUE(session.Entities().Find(9, actor));
        EXPECT_FALSE(actor.sleeping);
        EXPECT_FALSE(actor.bedPosition);

        flags.value.emplace<2>(static_cast<int64_t>(FlagsMetadataFlags2::Sleeping |
                                                    FlagsMetadataFlags2::PushTowardsClosestSpace));
        MetadataDictionaryEntry playerFlags;
        playerFlags.key = MetadataDictionaryEntryKey::PlayerFlags;
        playerFlags.type = MetadataDictionaryEntryType::Int;
        playerFlags.value.emplace<4>().emplace<3>(2);
        update.metadata = {flags, playerFlags, bed};
        Inject(session, update);
        update.runtimeEntityId = 9;
        Inject(session, update);

        AnimatePacket wake;
        wake.actionId = AnimatePacketActionId::WakeUp;
        wake.runtimeEntityId = 9;
        Inject(session, wake);
        EXPECT_TRUE(session.Entities().Find(9, actor))
            << "remote wake animation clears only the addressed player's sleep state before metadata arrives";
        EXPECT_FALSE(actor.sleeping);
        EXPECT_FALSE(actor.sleepExt);
        EXPECT_FALSE(actor.sleepPlayer);
        EXPECT_FALSE(actor.bedPosition);
        EXPECT_TRUE(session.Player().Sleeping());
        wake.runtimeEntityId = 7;
        Inject(session, wake);
        EXPECT_FALSE(session.Player().Sleeping())
            << "local wake animation clears sleep state and preserves unrelated actor flags";
        EXPECT_FALSE(session.Player().BedPosition());
        EXPECT_TRUE(session.Player().PushTowardsClosestSpace());
        update.runtimeEntityId = 7;
        Inject(session, update);
        EXPECT_TRUE(session.Player().Sleeping()) << "a new sleep state takes effect after a wake animation";
        EXPECT_EQ(session.Player().BedPosition(), expected);
    }

    TEST(HandlerDispatch, Nametags) {
        using namespace perlin;
        using namespace proto;
        bedrock::GameSession session;
        AddPlayerPacket spawn;
        spawn.runtimeId = 91;
        spawn.uniqueId = 910;
        spawn.username = "Visible player";
        MetadataDictionaryEntry tag;
        tag.key = MetadataDictionaryEntryKey::Nametag;
        tag.type = MetadataDictionaryEntryType::String;
        tag.value.emplace<4>().emplace<5>("");
        MetadataDictionaryEntry flags;
        flags.key = MetadataDictionaryEntryKey::Flags;
        flags.type = MetadataDictionaryEntryType::Long;
        flags.value.emplace<1>(0);
        MetadataDictionaryEntry shown;
        shown.key = MetadataDictionaryEntryKey::AlwaysShowNametag;
        shown.type = MetadataDictionaryEntryType::Byte;
        shown.value.emplace<4>().emplace<1>(1);
        spawn.metadata = {flags, tag};
        Inject(session, spawn);
        entity::Entity actor;
        EXPECT_TRUE(session.Entities().Find(91, actor));
        EXPECT_TRUE(actor.nameTag.empty()) << "nametag: the username of a hidden player is never shown";
        EXPECT_FALSE(actor.ShowsName(false));
        EXPECT_TRUE(actor.ShowsName(true));
        SetEntityDataPacket update;
        update.runtimeEntityId = 91;
        update.metadata = {shown};
        Inject(session, update);
        EXPECT_TRUE(session.Entities().Find(91, actor));
        EXPECT_TRUE(actor.ShowsName(false)) << "nametag: the server shows the name from afar";
        tag.value.emplace<4>().emplace<5>("Custom name");
        update.metadata = {tag};
        Inject(session, update);
        EXPECT_TRUE(session.Entities().Find(91, actor)) << "nametag: explicit name can be restored";
        EXPECT_EQ(actor.nameTag, "Custom name");
        flags.value.emplace<1>(static_cast<int64_t>(entity::flag::Invisible));
        update.metadata = {flags};
        Inject(session, update);
        EXPECT_TRUE(session.Entities().Find(91, actor)) << "nametag: invisible player stays hidden";
        EXPECT_TRUE(actor.HiddenByMetadata());
        EXPECT_FALSE(actor.ShowsName(false));
        flags.value.emplace<1>(0);
        update.metadata = {flags};
        Inject(session, update);
        EXPECT_TRUE(session.Entities().Find(91, actor))
            << "nametag: visibility returns without requiring show-name bits";
        EXPECT_TRUE(actor.ShowsName(false));
        EXPECT_EQ(actor.nameTag, "Custom name");

        spawn.gamemode = GameMode::Spectator;
        spawn.runtimeId = 93;
        spawn.uniqueId = 930;
        Inject(session, spawn);
        EXPECT_TRUE(session.Entities().Find(93, actor)) << "spectator: a player can spawn in spectator mode";
        EXPECT_TRUE(actor.spectator);
        MovementProtocolTestAccess::SetUniqueId(session, 1);
        UpdatePlayerGameTypePacket mode;
        mode.playerUniqueId = 930;
        mode.gamemode = GameMode::Survival;
        Inject(session, mode);
        EXPECT_TRUE(session.Entities().Find(93, actor))
            << "spectator: another player's mode change shows them again";
        EXPECT_FALSE(actor.spectator);
        mode.gamemode = GameMode::Spectator;
        Inject(session, mode);
        EXPECT_TRUE(session.Entities().Find(93, actor))
            << "spectator: another player's mode never changes the local one";
        EXPECT_TRUE(actor.spectator);
        EXPECT_FALSE(session.Spectator());
        session.Entities().Remove(930);

        session.Entities().AddEntity(92, 920, "minecraft:armor_stand", {}, 0, 0, 0, 0, 0, 0, 0, 0);
        tag.value.emplace<4>().emplace<5>("Hologram");
        MetadataDictionaryEntry always;
        always.key = MetadataDictionaryEntryKey::AlwaysShowNametag;
        always.type = MetadataDictionaryEntryType::Byte;
        always.value.emplace<4>().emplace<1>(1);
        MetadataDictionaryEntry size;
        size.key = MetadataDictionaryEntryKey::Scale;
        size.type = MetadataDictionaryEntryType::Float;
        size.value.emplace<4>().emplace<4>(0.0f);
        update.runtimeEntityId = 92;
        update.metadata = {tag, always, size};
        Inject(session, update);
        EXPECT_TRUE(session.Entities().Find(92, actor))
            << "nametag: server can display text without displaying an invisible model";
        EXPECT_TRUE(actor.HiddenByMetadata());
        EXPECT_TRUE(actor.ShowsName(false));
        EXPECT_EQ(actor.nameTag, "Hologram");
        EXPECT_EQ(actor.nameTagDistance, 64.0f) << "nametag: every actor shows its tag for 64 blocks";
        MetadataDictionaryEntry distance;
        distance.key = static_cast<MetadataDictionaryEntryKey>(140);
        distance.type = MetadataDictionaryEntryType::Float;
        distance.value.emplace<4>().emplace<4>(24.0f);
        update.metadata = {distance};
        Inject(session, update);
        EXPECT_TRUE(session.Entities().Find(92, actor));
        EXPECT_EQ(actor.nameTagDistance, 24.0f) << "nametag: the server chooses another distance";
        always.value.emplace<4>().emplace<1>(-1);
        update.metadata = {always};
        Inject(session, update);
        EXPECT_TRUE(session.Entities().Find(92, actor))
            << "nametag: 0xff leaves the dedicated always-show state unchanged";
        EXPECT_TRUE(actor.ShowsName(false));
        always.value.emplace<4>().emplace<1>(0);
        update.metadata = {always};
        Inject(session, update);
        EXPECT_TRUE(session.Entities().Find(92, actor))
            << "nametag: removing always-show hides a text-only actor's tag";
        EXPECT_FALSE(actor.ShowsName(false));
        session.Entities().AddEntity(92, 921, "minecraft:armor_stand", {}, 0, 0, 0, entity::flag::Invisible,
                                     0, 0, 0, 0);
        EXPECT_TRUE(session.Entities().Find(92, actor))
            << "nametag: reused runtime ID cannot inherit prior actor's label or display policy";
        EXPECT_FALSE(actor.alwaysShowNameTag.has_value());
        EXPECT_TRUE(actor.nameTag.empty());
    }

    TEST(HandlerDispatch, PacketValueLimits) {
        perlin::proto::MetadataDictionaryEntry e;
        e.value.emplace<1>(7);
        double d = 0;
        EXPECT_TRUE(perlin::handlers::MetaNumber(e, d)) << "MetaNumber reads integer metadata";
        EXPECT_EQ(d, 7.0);
        EXPECT_TRUE(perlin::handlers::SaneWorldPos(1, 2, 3)) << "sane position accepted";
        EXPECT_FALSE(perlin::handlers::SaneWorldPos(1e9f, 0, 0)) << "huge position rejected";
        EXPECT_FALSE(perlin::handlers::SaneWorldPos(0, std::nanf(""), 0)) << "nan rejected";
        perlin::proto::MovePlayerPacket move;
        move.position = {200000, 20000, -200000};
        EXPECT_TRUE(perlin::handlers::SanePlayerMove(move))
            << "MovePlayer accepts positions beyond the former local limits";
        move.position.x = 33554432.0f;
        EXPECT_FALSE(perlin::handlers::SanePlayerMove(move)) << "MovePlayer position limit is exclusive";
        move.position.x = 0;
        move.headYaw = 33554432.0f;
        EXPECT_TRUE(perlin::handlers::SanePlayerMove(move)) << "MovePlayer head yaw limit is inclusive";
        move.headYaw = std::nextafter(move.headYaw, std::numeric_limits<float>::infinity());
        EXPECT_FALSE(perlin::handlers::SanePlayerMove(move))
            << "MovePlayer head yaw over the limit is rejected";
        EXPECT_TRUE(perlin::handlers::EqualsIgnoreCase("AbC", "aBc")) << "case-insensitive equal";
        EXPECT_FALSE(perlin::handlers::EqualsIgnoreCase("abc", "abd")) << "different strings unequal";
        EXPECT_FALSE(perlin::handlers::EqualsIgnoreCase("ab", "abc")) << "different lengths unequal";
        perlin::proto::Uuid u{};
        u.bytes[0] = 0xab;
        u.bytes[15] = 0x01;
        const std::string key = perlin::handlers::UuidKey(u);
        EXPECT_EQ(key.size(), 32) << "uuid key format";
        EXPECT_EQ(key.substr(0, 2), "ab");
        EXPECT_EQ(key.substr(30), "01");
    }

    TEST(HandlerDispatch, WorldRules) {
        bedrock::GameSession session;
        EXPECT_EQ(session.World().Settings().difficulty, 2) << "difficulty default";
        perlin::proto::SetDifficultyPacket diff;
        diff.difficulty = 3;
        Inject(session, diff);
        EXPECT_EQ(session.World().Settings().difficulty, 3) << "level handler: set_difficulty applied";

        perlin::proto::SetPlayerGameTypePacket gt;
        gt.gamemode = static_cast<decltype(gt.gamemode)>(1);
        Inject(session, gt);
        EXPECT_EQ(session.GameType(), 1) << "player-rule handler: set_player_game_type applied";
        perlin::proto::SetDefaultGameTypePacket defaultMode;
        defaultMode.gamemode = static_cast<decltype(defaultMode.gamemode)>(1);
        Inject(session, defaultMode);
        gt.gamemode = static_cast<decltype(gt.gamemode)>(5);
        Inject(session, gt);
        EXPECT_EQ(session.GameType(), 1) << "default mode inherits Creative";
        EXPECT_TRUE(session.Player().MayFly());
        EXPECT_TRUE(session.Player().Instabuild());
        defaultMode.gamemode = static_cast<decltype(defaultMode.gamemode)>(0);
        Inject(session, defaultMode);
        EXPECT_EQ(session.GameType(), 0) << "default mode follows Survival";
        EXPECT_FALSE(session.Player().MayFly());
        EXPECT_FALSE(session.Player().Instabuild());

        perlin::proto::SetTimePacket t;
        t.time = 6000;
        Inject(session, t);
        int64_t day = 0;
        int ticks = 0;
        EXPECT_TRUE(session.World().GetTime(day, ticks)) << "world-state handler: set_time applied";
        EXPECT_EQ(day, 0);
        EXPECT_GE(ticks, 6000);
        EXPECT_LT(ticks, 6100);

        session.InjectIncoming(perlin::proto::SetDifficultyPacket::kId, {});
        EXPECT_EQ(session.World().Settings().difficulty, 3) << "truncated packet leaves state unchanged";
        session.InjectIncoming(0x7fffffff, {1, 2, 3});
        EXPECT_EQ(session.World().Settings().difficulty, 3) << "unknown packet id ignored";

        perlin::proto::SetDifficultyPacket again;
        again.difficulty = 0;
        Inject(session, again);
        EXPECT_EQ(session.World().Settings().difficulty, 0) << "later packet supersedes earlier state";
    }

    TEST(HandlerDispatch, Emotes) {
        using namespace perlin;
        bedrock::GameSession session;
        session.BeginReplayMode("emotes", 7, kBedrockProtocol);
        EXPECT_FALSE(session.CanPlayEmotes()) << "replays cannot initiate emotes";
        MovementProtocolTestAccess::ReplayTransport(session, false);
        EXPECT_TRUE(session.CanPlayEmotes()) << "Bedrock gameplay enables the emote picker";
        MovementProtocolTestAccess::ReplayTransport(session, true);
        session.Entities().AddPlayer(8, 80, "remote", "Player", {}, 0, 0, 0, 0, "");
        entity::Entity actor;
        auto packet = bedrock::EmotePacketFor(8, emotes::kWave);
        packet.emoteId = "unknown";
        Inject(session, packet);
        EXPECT_TRUE(session.Entities().Find(8, actor)) << "unknown emote IDs are ignored";
        EXPECT_EQ(actor.emote.id, emotes::Id::None);
        Inject(session, bedrock::EmotePacketFor(8, emotes::kWave));
        EXPECT_TRUE(session.Entities().Find(8, actor)) << "emote reaches the tracked player by runtime ID";
        EXPECT_EQ(actor.emote.id, emotes::Id::Wave);
        session.Entities().AddPlayer(9, 90, "viewer", "Player", {}, 0, 0, 0, 0, "");
        proto::AnimateEntityPacket bridge{};
        bridge.animation = "animation.perlin.emote.wave";
        bridge.controller = emotes::kController;
        bridge.runtimeEntityIds = {7, 9};
        Inject(session, bridge);
        EXPECT_TRUE(session.Entities().Find(9, actor))
            << "bridge animation resolves a catalog clip for remote players";
        EXPECT_EQ(actor.emote.id, emotes::Id::Wave);
        Inject(session, bedrock::EmotePacketFor(7, emotes::kWave));
        session.Entities().CopyLocalPresentation(actor);
        EXPECT_EQ(actor.emote.id, emotes::Id::None) << "server echo cannot start a local emote";
    }

    TEST(HandlerDispatch, JavaHasNoEmotes) {
        for (const auto version :
             {java::Version::Release189, java::Version::Release1122, java::Version::Release1201}) {
            java::GameSession session{version};
            session.BeginReplay("java", "00000000-0000-0000-0000-000000000001", 7);
            MovementProtocolTestAccess::ReplayTransport(session, false);
            EXPECT_EQ(session.gameEdition(), SessionEdition::Java)
                << "Java gameplay disables the emote picker";
            EXPECT_FALSE(session.CanPlayEmotes());
            session.PlayEmote(emotes::Id::Wave);
            entity::Entity self;
            session.Entities().CopyLocalPresentation(self);
            EXPECT_EQ(self.emote.id, emotes::Id::None) << "Java cannot start local emotes";
        }
    }

    TEST(HandlerDispatch, JavaColumnsJoinTheirBlocksLikeSingleChanges) {
        using namespace perlin;
        constexpr std::array<uint16_t, 11> kinds{0, 1, 53, 64, 71, 85, 101, 107, 139, 51, 175};
        const auto stateAt = [&](int x, int y, int z) -> uint16_t {
            if (x < 8 || x >= 24 || y < 12 || y >= 20)
                return 0;
            const int n = x * 7 + y * 13 + z * 29 + x * z;
            return static_cast<uint16_t>(kinds[n % kinds.size()] * 16 + n / 11 % 16);
        };
        java::GameSession columns{java::Version::Release189}, changes{java::Version::Release189};
        for (auto* session : {&columns, &changes}) {
            session->BeginReplay("java", "00000000-0000-0000-0000-000000000001", 7);
            for (const int column : {0, 1}) {
                java::Writer data;
                for (int cell = 0; cell < 2 * 4096; ++cell) {
                    const uint16_t state =
                        session == &columns ? stateAt(column * 16 + (cell & 15), cell >> 8, (cell >> 4) & 15)
                                            : 0;
                    data.U8(static_cast<uint8_t>(state));
                    data.U8(static_cast<uint8_t>(state >> 8));
                }
                data.bytes.resize(java::ColumnBytes(3, true, true));
                java::Writer packet;
                packet.U32(static_cast<uint32_t>(column));
                packet.U32(0);
                packet.U8(1);
                packet.U16(3);
                packet.Array(data.bytes);
                session->InjectIncoming(0x21, packet.bytes);
            }
        }
        const auto everyCell = [](const auto& visit) {
            for (int y = 0; y < 32; ++y)
                for (int z = 0; z < 16; ++z)
                    for (int x = 0; x < 32; ++x)
                        visit(x, y, z);
        };
        everyCell([&](int x, int y, int z) {
            if (const uint16_t state = stateAt(x, y, z)) {
                java::Writer change;
                change.Position(x, y, z);
                change.Var(state);
                changes.InjectIncoming(0x23, change.bytes);
            }
        });
        int different = 0;
        everyCell([&](int x, int y, int z) {
            EXPECT_EQ(columns.NetLevel().GetJavaBlock(x, y, z), stateAt(x, y, z));
            different += columns.NetLevel().GetBlock(x, y, z) != changes.NetLevel().GetBlock(x, y, z);
        });
        EXPECT_EQ(different, 0);
    }

    TEST(HandlerDispatch, JavaVillagersShowTheirTrades) {
        using namespace perlin;
        java::GameSession session{java::Version::Release189};
        session.BeginReplay("java", "00000000-0000-0000-0000-000000000001", 7);
        java::Writer window;
        window.U8(4);
        window.String("minecraft:villager");
        window.String(R"({"text":"Farmer"})");
        window.U8(3);
        session.InjectIncoming(0x2d, window.bytes);
        java::Writer offers;
        offers.String("MC|TrList");
        offers.U32(4);
        offers.U8(1);
        java::WriteSlot(offers, java::MakeStack(388, 2, 0));
        java::WriteSlot(offers, java::MakeStack(264, 1, 0));
        offers.U8(0);
        offers.U8(0);
        offers.U32(0);
        offers.U32(7);
        session.InjectIncoming(0x3f, offers.bytes);
        const auto trades = session.javaScreens.Snapshot().trades;
        ASSERT_EQ(trades.size(), 1);
        EXPECT_EQ(trades[0].buy.count, 2);
        EXPECT_EQ(trades[0].sell.networkId, 264);
    }

    TEST(HandlerDispatch, AnimateEntity) {
        using namespace perlin;
        bedrock::GameSession session;
        session.BeginReplayMode("animation", 7, kBedrockProtocol);
        session.Entities().AddEntity(9, 90, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        proto::AnimateEntityPacket animation;
        animation.animation = "animation.test.wave";
        animation.stopCondition = "query.any_animation_finished";
        animation.controller = "test";
        animation.nextState = "default";
        animation.blendOutTime = .25f;
        animation.runtimeEntityIds = {90, 7, 9};
        Inject(session, animation);
        entity::Entity actor;
        const auto local = session.Entities().LocalServerAnimations();
        EXPECT_TRUE(session.Entities().Find(9, actor))
            << "AnimateEntity is delivered to local and remote actors by runtime ID";
        ASSERT_EQ(local.size(), 1);
        EXPECT_EQ(actor.serverAnimations, local);
        ASSERT_FALSE(local.empty()) << "AnimateEntity preserves the clip, transition and blend parameters";
        EXPECT_EQ(local.front()->animation, animation.animation);
        EXPECT_TRUE(local.front()->stop);
        EXPECT_EQ(local.front()->controller, animation.controller);
        EXPECT_EQ(local.front()->nextState, animation.nextState);
        EXPECT_EQ(local.front()->blendOutTime, animation.blendOutTime);

        animation.blendOutTime = std::numeric_limits<float>::infinity();
        Inject(session, animation);
        EXPECT_EQ(session.Entities().LocalServerAnimations(), local)
            << "AnimateEntity with a nonfinite blend does not replace playback";
    }

    TEST(HandlerDispatch, EffectsRideOnActors) {
        using namespace perlin;
        bedrock::GameSession session;
        session.BeginReplayMode("effects", 7, kBedrockProtocol);
        proto::SpawnParticleEffectPacket effect;
        effect.particleName = "test:trail";
        effect.position = {0, 1, 0};
        effect.entityId = 90;
        Inject(session, effect);
        effect.entityId = -1;
        Inject(session, effect);
        const auto events = session.Events().TakeParticles();
        ASSERT_EQ(events.size(), 2u);
        EXPECT_EQ(events[0].carrier, 90);
        EXPECT_FALSE(events[1].carrier) << "an effect of nobody stays at its place";
    }

    TEST(HandlerDispatch, LevelEventSounds) {
        using namespace perlin;
        using Event = proto::LevelEventPacketEvent;
        bedrock::GameSession session;
        session.BeginReplayMode("sounds", 7, kBedrockProtocol);
        const auto played = [&](Event event, int32_t data = 0) {
            proto::LevelEventPacket packet;
            packet.event = event;
            packet.data = data;
            Inject(session, packet);
            auto sounds = session.Events().TakeSounds();
            return sounds.size() == 1 ? sounds[0] : session::SoundRequest{};
        };
        EXPECT_EQ(played(Event::SoundPortal).name, "entity.player.teleport") << "not the Nether portal";
        EXPECT_EQ(played(Event::SoundIgnite).name, "random.fuse");
        EXPECT_EQ(played(Event::SoundItemframeAddItem).name, "block.itemframe.add_item");
        EXPECT_EQ(played(Event::CauldronFillPotion).name, "cauldron.fillpotion");
        EXPECT_FLOAT_EQ(played(Event::SoundClick).pitch, 1.0f);
        EXPECT_FLOAT_EQ(played(Event::SoundClickFail, 1200).pitch, 1.2f);
        EXPECT_FLOAT_EQ(played(Event::SoundPop).volume, 0.2f);
    }

    TEST(HandlerDispatch, PickupSound) {
        bedrock::GameSession session;
        session.Entities().AddItem(7, 70, {1, 2, 3}, "minecraft:stone", 1, 0, 0, false);
        perlin::proto::TakeItemEntityPacket take;
        take.itemRuntimeId = 7;
        take.takerRuntimeId = 99;
        Inject(session, take);
        const auto sounds = session.Events().TakeSounds();
        ASSERT_EQ(sounds.size(), 1) << "pickup by another collector pops";
        EXPECT_EQ(sounds[0].name, "pop");
        EXPECT_EQ(sounds[0].kind, perlin::session::SoundRequest::Kind::Named);
        ASSERT_EQ(sounds.size(), 1) << "pickup pop plays at the item";
        EXPECT_EQ(sounds[0].x, 1.0f);
        EXPECT_EQ(sounds[0].y, 2.0f);
        EXPECT_EQ(sounds[0].z, 3.0f);
        perlin::proto::RemoveEntityPacket remove;
        remove.entityIdSelf = 70;
        Inject(session, remove);
        perlin::entity::Entity item;
        EXPECT_TRUE(session.Entities().Find(7, item))
            << "a collected item outlives its removal while it flies";
    }

    TEST(HandlerDispatch, LocalPlayerMoves) {
        bedrock::GameSession session;
        session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
        session.Movement().SetPose(1, 64, 3, 20, -5);
        perlin::proto::MovePlayerPacket head;
        head.runtimeId = 7;
        head.mode = perlin::proto::MovePlayerPacketMode::Rotation;
        head.position = {200000, 20000, -200000};
        head.yaw = 120;
        head.pitch = 10;
        head.headYaw = 90;
        head.onGround = true;
        Inject(session, head);
        auto pose = session.Movement().Pose();
        EXPECT_EQ(pose.x, 1) << "OnlyHeadRot does not replace local position or body yaw";
        EXPECT_EQ(pose.y, 64);
        EXPECT_EQ(pose.z, 3);
        EXPECT_EQ(pose.yaw, 20);
        EXPECT_EQ(pose.pitch, 10) << "OnlyHeadRot applies local head rotation and ground state";
        EXPECT_EQ(pose.headYaw, 90);
        EXPECT_TRUE(pose.onGround);
        perlin::session::ServerMotion motion;
        EXPECT_TRUE(session.Movement().TakeServerMotion(motion))
            << "OnlyHeadRot updates local pitch without changing body yaw, position, or velocity";
        EXPECT_TRUE(motion.hasRotation);
        EXPECT_EQ(motion.yaw, 20);
        EXPECT_EQ(motion.pitch, 10);
        EXPECT_FALSE(motion.poseChanged);
        EXPECT_FALSE(motion.teleport);
        EXPECT_FALSE(motion.hasVelocity);
        EXPECT_FALSE(session.Movement().TakeServerMotion(motion)) << "OnlyHeadRot queues one rotation update";

        head.pitch = std::numeric_limits<float>::quiet_NaN();
        Inject(session, head);
        EXPECT_EQ(session.Movement().Pose().pitch, 10)
            << "invalid local rotation leaves pose and motion queue unchanged";
        EXPECT_FALSE(session.Movement().TakeServerMotion(motion));

        head.pitch = 15;
        head.mode = perlin::proto::MovePlayerPacketMode::Teleport;
        Inject(session, head);
        EXPECT_EQ(session.Movement().Pose().x, 1)
            << "teleport mode without teleport data leaves the player unchanged";
        EXPECT_FALSE(session.Movement().TakeServerMotion(motion));
        head.teleport = perlin::proto::MovePlayerPacketTeleport{};
        head.tick = 42;
        Inject(session, head);
        pose = session.Movement().Pose();
        EXPECT_EQ(pose.x, 200000) << "teleport applies valid distant position and full rotation";
        EXPECT_EQ(pose.z, -200000);
        EXPECT_EQ(pose.yaw, 120);
        EXPECT_EQ(pose.pitch, 15);
        EXPECT_TRUE(session.Movement().TakeServerMotion(motion))
            << "teleport still queues its existing simulation reset";
        EXPECT_TRUE(motion.poseChanged);
        EXPECT_TRUE(motion.teleport);
        EXPECT_TRUE(motion.filterTravel);
        EXPECT_TRUE(motion.hasVelocity);
        EXPECT_EQ(motion.tick, 42);
        head.position.x = movement::kPositionLimit;
        Inject(session, head);
        EXPECT_EQ(session.Movement().Pose().x, 200000)
            << "out-of-range teleport cannot change pose or queue motion";
        EXPECT_FALSE(session.Movement().TakeServerMotion(motion));
        session.Movement().SetPose(-200000, 20000, 200000, 30, 5);
        EXPECT_EQ(session.Movement().Pose().x, -200000)
            << "local pose synchronization accepts valid distant coordinates";
        EXPECT_EQ(session.Movement().Pose().y, 20000);
        session.Movement().SetPose(movement::kPositionLimit, 64, 0, 30, 5);
        EXPECT_EQ(session.Movement().Pose().x, -200000) << "out-of-range local pose is rejected";
    }

    TEST(HandlerDispatch, PlainMovesCarryTheLocalPlayer) {
        bedrock::GameSession session;
        session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
        session.Movement().SetPose(1, 64, 3, 20, -5);
        session.Loading().initializedSent = true;
        perlin::proto::MovePlayerPacket move;
        move.runtimeId = 7;
        move.mode = perlin::proto::MovePlayerPacketMode::Normal;
        move.position = {2, 65.62001f, 4};
        move.yaw = 120;
        move.pitch = 10;
        move.headYaw = 120;
        move.onGround = true;
        Inject(session, move);
        perlin::session::ServerMotion motion;
        ASSERT_TRUE(session.Movement().TakeServerMotion(motion));
        EXPECT_TRUE(motion.plainMove);
        EXPECT_EQ(motion.pos[0], 2) << "a plain move takes the local player along";
        EXPECT_EQ(motion.pos[2], 4);
        EXPECT_TRUE(motion.hasRotation);
        EXPECT_EQ(motion.yaw, 120) << "a plain move turns the view";
        EXPECT_EQ(motion.pitch, 10);
        EXPECT_TRUE(motion.onGround);
        EXPECT_FALSE(motion.teleport) << "a plain move is not acknowledged like a teleport";
        EXPECT_FALSE(motion.hasVelocity);
    }

    TEST(HandlerDispatch, RemoteHeadRotation) {
        bedrock::GameSession session;
        session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
        perlin::proto::MovePlayerPacket head;
        head.runtimeId = 7;
        head.mode = perlin::proto::MovePlayerPacketMode::Rotation;
        Inject(session, head);
        EXPECT_FALSE(session.Movement().Pose().known)
            << "head rotation cannot manufacture an initial spawn position";
        session.Entities().AddPlayer(8, 80, "remote", "Remote", {5, 64, -7}, 0, 25, 25, 0, "");
        head.runtimeId = 8;
        head.position = {999, 500, 999};
        head.pitch = 15;
        head.yaw = 150;
        head.headYaw = 65;
        Inject(session, head);
        for (int tick = 0; tick < 3; ++tick)
            session.Entities().TickInterpolation();
        perlin::entity::Entity remote;
        EXPECT_TRUE(session.Entities().Find(8, remote))
            << "OnlyHeadRot does not move a remote player or replace its body yaw";
        EXPECT_EQ(remote.pos.x, 5);
        EXPECT_EQ(remote.pos.y, 64);
        EXPECT_EQ(remote.pos.z, -7);
        EXPECT_EQ(remote.yaw, 25);
        EXPECT_EQ(remote.pitch, 15) << "OnlyHeadRot updates remote pitch and head yaw";
        EXPECT_EQ(remote.headYaw, 65);
    }

    TEST(HandlerDispatch, OnlyATeleportMovesTheDrivenVehicle) {
        using namespace perlin::proto;
        bedrock::GameSession session;
        session.BeginReplayMode("driver", 7, perlin::kBedrockProtocol);
        AddEntityPacket boat;
        boat.runtimeId = 8;
        boat.uniqueId = 28;
        boat.entityType = "minecraft:boat";
        boat.position = {10, 64, 20};
        Inject(session, boat);
        session.Movement().predictedVehicleRuntime = 8;

        MoveEntityPacket move;
        move.runtimeEntityId = 8;
        move.position = {15, 64, 20};
        move.rotation.yaw = 64;
        Inject(session, move);
        EXPECT_FALSE(session.Movement().vehicleTeleported);
        EXPECT_EQ(session.Entities().ServerPoseOf(8)->pos.x, 10);
        move.flags = 2;
        Inject(session, move);
        EXPECT_TRUE(session.Movement().vehicleTeleported);
        EXPECT_EQ(session.Entities().ServerPoseOf(8)->pos.x, 15);
        EXPECT_EQ(session.Entities().ServerPoseOf(8)->yaw, 90);

        session.Movement().vehicleTeleported = false;
        MoveEntityDeltaPacket turn;
        turn.runtimeEntityId = 8;
        turn.rotY = uint8_t{192};
        Inject(session, turn);
        EXPECT_FALSE(session.Movement().vehicleTeleported);
        turn.forceMove = true;
        Inject(session, turn);
        EXPECT_TRUE(session.Movement().vehicleTeleported);
        EXPECT_EQ(session.Entities().ServerPoseOf(8)->pos.x, 15);
        EXPECT_EQ(session.Entities().ServerPoseOf(8)->yaw, 270);
    }

    TEST(HandlerDispatch, NonFiniteMotionIsRejected) {
        bedrock::GameSession session;
        session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
        session.Movement().SetPose(1, 64, 3, 0, 0);
        perlin::proto::CorrectPlayerMovePredictionPacket correction;
        correction.predictionType = perlin::proto::CorrectPlayerMovePredictionPacketPredictionType::Player;
        correction.position = {4, 65.62001f, 6};
        correction.delta = {0.1f, std::numeric_limits<float>::quiet_NaN(), 0};
        correction.tick = 12;
        Inject(session, correction);
        perlin::session::ServerMotion motion;
        EXPECT_EQ(session.Movement().Pose().x, 1)
            << "non-finite correction velocity cannot poison local prediction state";
        EXPECT_EQ(session.Movement().CorrectionCount(), 0);
        EXPECT_FALSE(session.Movement().TakeServerMotion(motion));
        correction.delta.y = -0.0784f;
        Inject(session, correction);
        EXPECT_EQ(session.Movement().Pose().x, 4)
            << "finite player correction still updates pose and queues velocity replay";
        EXPECT_EQ(session.Movement().CorrectionCount(), 1);
        EXPECT_TRUE(session.Movement().TakeServerMotion(motion));
        EXPECT_TRUE(motion.correction);
        EXPECT_EQ(motion.tick, 12);
        EXPECT_EQ(motion.velocity[1], -0.0784f);

        correction.predictionType = perlin::proto::CorrectPlayerMovePredictionPacketPredictionType::Vehicle;
        correction.rotation = {0, 90};
        correction.angularVelocity = std::numeric_limits<float>::infinity();
        Inject(session, correction);
        perlin::session::VehicleCorrection vehicle;
        EXPECT_FALSE(session.Movement().TakeVehicleCorrection(vehicle))
            << "non-finite vehicle angular velocity is rejected";
        correction.angularVelocity = 0.25f;
        Inject(session, correction);
        EXPECT_TRUE(session.Movement().TakeVehicleCorrection(vehicle))
            << "finite vehicle correction still reaches vehicle prediction";
        EXPECT_EQ(vehicle.tick, 12);
        EXPECT_EQ(vehicle.rotation[1], 90);
        EXPECT_EQ(vehicle.angularVelocity, 0.25f);

        perlin::proto::SetEntityMotionPacket knockback;
        knockback.runtimeEntityId = 7;
        knockback.velocity = {std::numeric_limits<float>::infinity(), 0.4f, 0};
        knockback.tick = 13;
        Inject(session, knockback);
        EXPECT_FALSE(session.Movement().TakeServerMotion(motion))
            << "non-finite local entity motion is rejected";
        knockback.velocity.x = 0.2f;
        Inject(session, knockback);
        EXPECT_TRUE(session.Movement().TakeServerMotion(motion))
            << "finite knockback retains its tick and velocity";
        EXPECT_TRUE(motion.stampedVelocity);
        EXPECT_EQ(motion.tick, 13);
        EXPECT_EQ(motion.velocity[0], 0.2f);
        EXPECT_EQ(motion.velocity[1], 0.4f);
    }

    TEST(HandlerDispatch, ResponsesOutOfRangeKeepTheOffhand) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Store(119, C::Offhand, 0, 3, 91);
        rig.Respond(C::Armor, 4, 0, 0);
        rig.Respond(C::Hotbar, perlin::inventory::kOffhand, 0, 0);
        EXPECT_EQ(rig.session.Carried().inventory.offhand.count, 3)
            << "out-of-range armor and hotbar responses cannot clear the offhand slot";
    }

    TEST(HandlerDispatch, PlayerInventoryUpdatesKeepTheChest) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Open(proto::WindowType::Container);
        rig.Store(1, C::Container, 0, 12, 50);
        rig.Store(1, C::Cursor, 0, 2, 51);
        rig.Store(1, C::Hotbar, 0, 3, 52);
        const auto view = rig.session.Carried().inventory;
        EXPECT_EQ(view.chest[0].count, 12)
            << "explicit cursor and player inventory updates cannot replace chest contents";
        EXPECT_EQ(view.cursor.count, 2);
        EXPECT_EQ(view.hotbar[0].count, 3);
    }

    TEST(HandlerDispatch, StorageTitlesFollowTheWindowEvenWithoutLoadedBlocks) {
        const auto check = [](proto::WindowType type, const char* expected) {
            InventoryRig rig;
            proto::ContainerOpenPacket open;
            open.windowId = static_cast<proto::WindowID>(1);
            open.windowType = type;
            open.coordinates = {3, 70, -5};
            open.runtimeEntityId = -1;
            Inject(rig.session, open);
            EXPECT_EQ(rig.session.Carried().inventory.chestTitle, expected);
        };
        check(proto::WindowType::Hopper, "container.hopper");
        check(proto::WindowType::Dropper, "container.dropper");
        check(proto::WindowType::Dispenser, "container.dispenser");
        check(proto::WindowType::Container, "container.chest");
    }

    TEST(HandlerDispatch, ChestKeepsItsCustomTitle) {
        InventoryRig rig;
        json::Value nbt;
        std::string error;
        EXPECT_TRUE(json::Value::Parse(R"({"id":"Chest","CustomName":"§bMenu"})", nbt, error))
            << "parse named chest";
        rig.session.BlockEntities().Set(3, 70, -5, nbt);
        rig.Store(1, proto::ContainerSlotType::Container, 0, 7, 42);
        proto::ContainerOpenPacket open;
        open.windowId = static_cast<proto::WindowID>(1);
        open.windowType = proto::WindowType::Container;
        open.coordinates = {3, 70, -5};
        open.runtimeEntityId = -1;
        Inject(rig.session, open);
        const auto view = rig.session.Carried().inventory;
        EXPECT_EQ(view.chestSlots, 27) << "a slot arriving before open does not shrink the chest";
        EXPECT_EQ(view.chest[0].count, 7);
        EXPECT_EQ(view.chestCustomName, "§bMenu")
            << "block container keeps its custom title separate from the screen type";
        EXPECT_EQ(view.chestTitle, "container.chest");
        rig.Open(proto::WindowType::Container);
        EXPECT_TRUE(rig.session.Carried().inventory.chestCustomName.empty())
            << "next chest uses its default title";
    }

    TEST(HandlerDispatch, LecternOpensTheBookStoredInTheChunk) {
        InventoryRig rig;
        json::Value nbt;
        std::string error;
        ASSERT_TRUE(json::Value::Parse(
            R"({"id":"Lectern","hasBook":1,"page":1,"totalPages":3,"book":{
                "Name":"minecraft:written_book","Count":1,"tag":{
                    "title":"Field notes","author":"Builder","pages":[
                        {"text":"First"},{"text":"Second"},{"text":"Third","photoName":"photo"}]}}})",
            nbt, error))
            << error;
        rig.session.BlockEntities().Set(3, 70, -5, nbt);

        proto::ContainerOpenPacket open;
        open.windowId = static_cast<proto::WindowID>(1);
        open.windowType = proto::WindowType::Lectern;
        open.coordinates = {3, 70, -5};
        open.runtimeEntityId = -1;
        Inject(rig.session, open);

        book::Document document;
        ASSERT_TRUE(rig.session.ServerUi().TakeBook(document, rig.session.World().Serial()));
        EXPECT_FALSE(document.editable);
        EXPECT_FALSE(rig.session.Carried().window.open);
        EXPECT_EQ(document.title, "Field notes");
        EXPECT_EQ(document.author, "Builder");
        ASSERT_EQ(document.pages.size(), 3);
        EXPECT_EQ(document.pages[2].text, "Third");
        EXPECT_EQ(document.pages[2].photo, "photo");
        EXPECT_EQ(rig.session.InitialBookPage(document.token), 2);

        std::vector<proto::LecternUpdatePacket> updates;
        rig.session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
            if (id != proto::LecternUpdatePacket::kId)
                return;
            net::ReadStream stream(bytes.data(), bytes.size());
            EXPECT_TRUE(proto::Read(stream, updates.emplace_back()));
            EXPECT_EQ(stream.remaining(), 0);
        });
        rig.session.TurnBookPage(document.token, 1);
        rig.session.TurnBookPage(document.token, 0); // Same spread on a one-page screen.
        rig.session.CloseBook(document.token);
        rig.session.CloseBook(document.token);
        EXPECT_FALSE(rig.session.ServerUi().BookOpen(document.token, rig.session.World().Serial()));
        ASSERT_EQ(updates.size(), 2);
        for (const auto& update : updates) {
            EXPECT_EQ(update.page, 0);
            EXPECT_EQ(update.pageCount, 3);
            EXPECT_EQ(update.position.x, 3);
            EXPECT_EQ(update.position.y, 70);
            EXPECT_EQ(update.position.z, -5);
        }
    }

    TEST(HandlerDispatch, LecternWaitsForItsBlockEntityAndClosesWhenEmptied) {
        InventoryRig rig;
        proto::ContainerOpenPacket open;
        open.windowId = static_cast<proto::WindowID>(1);
        open.windowType = proto::WindowType::Lectern;
        open.coordinates = {3, 70, -5};
        open.runtimeEntityId = -1;
        Inject(rig.session, open);

        book::Document document;
        const auto world = rig.session.World().Serial();
        EXPECT_FALSE(rig.session.ServerUi().TakeBook(document, world));
        proto::BlockEntityDataPacket data;
        data.position = {3, 70, -4};
        // Network NBT: a writable book is still read-only when it is on a lectern.
        data.nbt.bytes = {10,  0,   8,   2,   'i', 'd', 7,   'L', 'e', 'c', 't', 'e',
                          'r', 'n', 1,   7,   'h', 'a', 's', 'B', 'o', 'o', 'k', 1,
                          10,  4,   'b', 'o', 'o', 'k', 8,   4,   'N', 'a', 'm', 'e'};
        constexpr std::string_view name = "minecraft:writable_book";
        data.nbt.bytes.push_back(static_cast<uint8_t>(name.size()));
        data.nbt.bytes.insert(data.nbt.bytes.end(), name.begin(), name.end());
        data.nbt.bytes.insert(data.nbt.bytes.end(), {0, 0});
        Inject(rig.session, data);
        rig.session.WaitChunkWorkIdle();
        rig.session.Update();
        EXPECT_FALSE(rig.session.ServerUi().TakeBook(document, world));

        data.position.z = open.coordinates.z;
        Inject(rig.session, data);
        rig.session.WaitChunkWorkIdle();
        rig.session.Update();
        ASSERT_TRUE(rig.session.ServerUi().TakeBook(document, world));
        EXPECT_FALSE(document.editable);
        ASSERT_EQ(document.pages.size(), 1);
        EXPECT_TRUE(document.pages[0].text.empty());

        proto::ContainerClosePacket close{static_cast<proto::WindowID>(2), proto::WindowType::Lectern, true};
        Inject(rig.session, close);
        EXPECT_TRUE(rig.session.ServerUi().BookOpen(document.token, world));
        data.nbt.bytes = {10,  0, 8, 2,   'i', 'd', 7,   'L', 'e', 'c', 't', 'e', 'r',
                          'n', 1, 7, 'h', 'a', 's', 'B', 'o', 'o', 'k', 0,   0};
        Inject(rig.session, data);
        rig.session.WaitChunkWorkIdle();
        rig.session.Update();
        EXPECT_FALSE(rig.session.ServerUi().BookOpen(document.token, world));
        Inject(rig.session, open);
        EXPECT_FALSE(rig.session.ServerUi().TakeBook(document, world));
    }

    TEST(HandlerDispatch, MenuDropUsesTheChestStack) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Open(proto::WindowType::Container);
        rig.Store(1, C::Container, 1, 7, 42);
        rig.Store(0, C::HotbarAndInventory, 1, 4, 43);
        rig.session.Inventory().DropSlot(inventory::kChest0 + 1, true);
        ASSERT_EQ(rig.requests.size(), 1) << "one menu drop produces a single action";
        EXPECT_EQ(rig.requests.front().actions.size(), 1);
        if (!rig.requests.empty() && !rig.requests.front().actions.empty()) {
            const auto& action = rig.requests.front().actions.front();
            EXPECT_EQ(action.typeId, proto::ItemStackRequestActionsEntryTypeId::Drop)
                << "menu drop uses the selected chest stack, not the matching hotbar slot";
            EXPECT_EQ(action.source.slotType.containerId, C::Container);
            EXPECT_EQ(action.source.slot, 1);
            EXPECT_EQ(action.source.stackId, 42);
            EXPECT_EQ(action.count, 7);
        }
    }

    TEST(HandlerDispatch, VirtualContainer) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        proto::VirtualContainerOpenPacket packet;
        packet.windowId = static_cast<decltype(packet.windowId)>(2);
        packet.sessionId = 42;
        packet.title = "Virtual menu";
        packet.content.resize(9);
        Inject(rig.session, packet);
        rig.Store(2, C::VirtualContainer, 0, 7, 88);
        const auto view = rig.session.Carried().inventory;
        EXPECT_TRUE(view.chestOpen) << "a virtual container retains its own size and contents";
        EXPECT_TRUE(view.chestFitRows);
        EXPECT_EQ(view.chestSlots, 9);
        EXPECT_EQ(view.chest[0].count, 7);
        rig.session.Inventory().ClickSlot(perlin::inventory::kChest0, false);
        ASSERT_EQ(rig.requests.size(), 1)
            << "virtual-container pickup uses its own wire container and stack ID";
        ASSERT_EQ(rig.requests[0].actions.size(), 1);
        EXPECT_EQ(rig.requests[0].actions[0].source.slotType.containerId, C::VirtualContainer);
        EXPECT_EQ(rig.requests[0].actions[0].source.stackId, 88);
        EXPECT_EQ(rig.requests[0].actions[0].destination.slotType.containerId, C::Cursor);
    }

    TEST(HandlerDispatch, VirtualMenuButtonDropsOnlyItsOwnStack) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        proto::VirtualContainerOpenPacket packet;
        packet.windowId = static_cast<decltype(packet.windowId)>(2);
        packet.sessionId = 42;
        packet.content.resize(52);
        Inject(rig.session, packet);
        rig.Store(2, C::VirtualContainer, 33, 3, 88);
        rig.Store(0, C::HotbarAndInventory, 33, 9, 89);
        rig.session.Inventory().DropSlot(inventory::kChest0 + 33, true);
        ASSERT_EQ(rig.requests.size(), 1);
        ASSERT_EQ(rig.requests.front().actions.size(), 1);
        const auto& action = rig.requests.front().actions.front();
        EXPECT_EQ(action.typeId, proto::ItemStackRequestActionsEntryTypeId::Drop);
        EXPECT_EQ(action.source.slotType.containerId, C::VirtualContainer);
        EXPECT_EQ(action.source.slot, 33);
        EXPECT_EQ(action.source.stackId, 88);
        EXPECT_EQ(action.count, 3);
    }

    TEST(HandlerDispatch, LargeVirtualMenu) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        proto::VirtualContainerOpenPacket packet;
        packet.windowId = 2;
        packet.sessionId = 43;
        packet.title = "Virtual shop";
        packet.content.resize(550);
        Inject(rig.session, packet);
        rig.Store(2, C::VirtualContainer, 0, 3, 87);
        rig.Store(2, C::VirtualContainer, 55, 7, 88);
        rig.Store(2, C::VirtualContainer, 548, 2, 89);
        const auto view = rig.session.Carried().inventory;
        EXPECT_TRUE(view.virtualContainer)
            << "a virtual menu keeps item data from sparse cells beyond the vanilla chest";
        EXPECT_EQ(view.chestSlots, 550);
        EXPECT_EQ(view.chest[0].count, 3);
        EXPECT_EQ(view.chest[55].count, 7);
        EXPECT_EQ(view.chest[548].count, 2);
        rig.session.Inventory().AutoPlaceOne(perlin::inventory::kChest0 + 548);
        ASSERT_EQ(rig.requests.size(), 1) << "the game sends the low byte of a large slot";
        ASSERT_EQ(rig.requests[0].actions.size(), 1);
        EXPECT_EQ(rig.requests[0].actions[0].source.slot, 548 - 512);
        EXPECT_EQ(rig.requests[0].actions[0].source.stackId, 89) << "the stack ID tells the slots apart";
        proto::ItemStackResponsePacket answer;
        auto& entry = answer.responses.emplace_back();
        entry.status = proto::ItemStackResponsesEntryStatus::Ok;
        entry.requestId = rig.requests[0].requestId;
        const auto list = [&](C type, int slot, int count, int id) {
            auto& container = entry.containers->emplace_back();
            container.slotType.containerId = type;
            auto& at = container.slots.emplace_back();
            at.slot = at.hotbarSlot = static_cast<uint8_t>(slot);
            at.count = static_cast<uint8_t>(count);
            at.itemStackId = id;
        };
        entry.containers.emplace();
        list(C::VirtualContainer, 548 - 512, 1, 89);
        list(C::HotbarAndInventory, 0, 1, 90);
        Inject(rig.session, answer);
        EXPECT_EQ(rig.session.Carried().inventory.chest[548].count, 1) << "the answer means the large slot";
        EXPECT_TRUE(rig.session.Carried().inventory.chest[548 - 512].Empty());
        rig.session.Inventory().AutoPlaceOne(perlin::inventory::kChest0 + 55);
        ASSERT_EQ(rig.requests.size(), 2) << "an authored buy button auto-places one item from its real slot";
        ASSERT_EQ(rig.requests[1].actions.size(), 1);
        EXPECT_EQ(rig.requests[1].actions[0].source.slot, 55);
        EXPECT_EQ(rig.requests[1].actions[0].count, 1);

        rig.session.BeginReplayMode("inventory reset", 7, kBedrockProtocol);
        const auto reset = rig.session.Carried().inventory;
        EXPECT_FALSE(reset.chestOpen)
            << "a session reset closes the virtual menu and clears the allocated chest slots";
        EXPECT_FALSE(reset.virtualContainer);
        EXPECT_EQ(reset.chestSlots, 0);
        EXPECT_EQ(reset.chest.size(), inventory::kChestCount);
        EXPECT_TRUE(std::ranges::all_of(reset.chest, &session::ItemStackInfo::Empty));
    }

    TEST(HandlerDispatch, Furnaces) {
        for (const auto type :
             {proto::WindowType::Furnace, proto::WindowType::BlastFurnace, proto::WindowType::Smoker}) {
            using C = proto::ContainerSlotType;
            InventoryRig rig;
            rig.Store(1, C::Container, 2, 5, 23);
            rig.Store(1, C::Container, 8, 8, 24);
            rig.Open(type);
            const auto initial = rig.session.Carried().inventory;
            EXPECT_EQ(initial.chestSlots, 3) << "early furnace contents respect the three-slot window";
            EXPECT_EQ(initial.chest[2].count, 5);
            for (int slot = 0; slot < 3; ++slot)
                rig.Store(1, C::Container, slot, 4, 10 + slot);
            const C ingredient = type == proto::WindowType::BlastFurnace ? C::BlastFurnaceIngredient
                                 : type == proto::WindowType::Smoker     ? C::SmokerIngredient
                                                                         : C::FurnaceIngredient;
            rig.Respond(ingredient, 0, 1, 100);
            rig.Respond(C::FurnaceFuel, 1, 2, 101);
            rig.Respond(C::FurnaceOutput, 2, 3, 102);
            const auto view = rig.session.Carried().inventory;
            EXPECT_EQ(view.chest[0].count, 1)
                << "furnace ingredient, fuel and output responses update their own slots";
            EXPECT_EQ(view.chest[1].count, 2);
            EXPECT_EQ(view.chest[2].count, 3);
            rig.session.Inventory().ClickSlot(perlin::inventory::kChest0, false);
            ASSERT_EQ(rig.requests.size(), 1) << "the next furnace action uses the server-confirmed stack ID";
            ASSERT_EQ(rig.requests[0].actions.size(), 1);
            EXPECT_EQ(rig.requests[0].actions[0].source.slotType.containerId, ingredient);
            EXPECT_EQ(rig.requests[0].actions[0].source.stackId, 100);
        }
    }

    TEST(HandlerDispatch, HorseEquipment) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Open(proto::WindowType::Horse);
        rig.Store(1, C::HorseEquip, 0, 1, 31);
        rig.Store(1, C::Container, 0, 4, 32);
        rig.Respond(C::HorseEquip, 0, 1, 71);
        rig.Respond(C::Container, 0, 3, 72);
        const auto view = rig.session.Carried().inventory;
        EXPECT_EQ(view.horse[0].count, 1)
            << "horse equipment and horse chest responses reach separate local slots";
        EXPECT_EQ(view.horse[2].count, 3);
        rig.session.Inventory().ClickSlot(perlin::inventory::kHorse0, false);
        ASSERT_EQ(rig.requests.size(), 1) << "the next horse action uses the server-confirmed stack ID";
        ASSERT_EQ(rig.requests[0].actions.size(), 1);
        EXPECT_EQ(rig.requests[0].actions[0].source.stackId, 71);
    }

    TEST(HandlerDispatch, RejectedHorseRequest) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Open(proto::WindowType::Horse);
        rig.Store(1, C::HorseEquip, 0, 1, 51);
        rig.session.Inventory().ClickSlot(perlin::inventory::kHorse0, false);
        ASSERT_EQ(rig.requests.size(), 1) << "taking horse equipment creates an optimistic request";
        EXPECT_TRUE(rig.session.Carried().inventory.horse[0].Empty());
        if (!rig.requests.empty()) {
            proto::ItemStackResponsePacket reject;
            proto::ItemStackResponsesEntry response;
            response.status = proto::ItemStackResponsesEntryStatus::Error;
            response.requestId = rig.requests[0].requestId;
            reject.responses.push_back(response);
            Inject(rig.session, reject);
            EXPECT_EQ(rig.session.Carried().inventory.horse[0].count, 1)
                << "a rejected horse request restores the visible inventory";
            EXPECT_TRUE(rig.session.Carried().inventory.cursor.Empty());
            rig.session.Inventory().ClickSlot(perlin::inventory::kHorse0, false);
            ASSERT_EQ(rig.requests.size(), 2)
                << "a rejected horse request restores the raw item and stack ID for the next request";
            ASSERT_EQ(rig.requests[1].actions.size(), 1);
            EXPECT_EQ(rig.requests[1].actions[0].source.stackId, 51);
        }
    }

    TEST(HandlerDispatch, OffhandSwap) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Store(0, C::HotbarAndInventory, 0, 1, 81);
        rig.session.Carried().offhandParity = true;
        rig.session.Inventory().SwapOffhand();
        EXPECT_TRUE(rig.requests.empty()) << "the server refuses requests while the inventory is closed";
        rig.Open(proto::WindowType::Inventory);
        EXPECT_EQ(rig.session.Carried().inventory.offhand.count, 1)
            << "offhand swap uses an inventory transaction even when preview offhand is enabled";
        ASSERT_EQ(rig.requests.size(), 1);
        ASSERT_EQ(rig.requests[0].actions.size(), 1);
        EXPECT_NE(rig.requests[0].actions[0].typeId, proto::ItemStackRequestActionsEntryTypeId::Swap)
            << "the server refuses a swap with an empty slot";
        EXPECT_EQ(rig.requests[0].actions[0].destination.slotType.containerId, C::Offhand);
    }

    TEST(HandlerDispatch, Daylight) {
        bedrock::GameSession session;
        proto::StartGamePacket start;
        start.dayCycleStopTime = 1727838;
        start.currentTick = 0;
        Inject(session, start);
        double ticks = 0;
        EXPECT_TRUE(session.World().GetTicks(ticks))
            << "StartGame seeds daylight even when the simulation tick is zero";
        EXPECT_GE(ticks, 1727838);
        EXPECT_LT(ticks, 1727938);
        proto::SetTimePacket time;
        time.time = 18000;
        Inject(session, time);
        EXPECT_TRUE(session.World().GetTicks(ticks)) << "SetTime replaces the initial daylight estimate";
        EXPECT_GE(ticks, 18000);
        EXPECT_LT(ticks, 18100);
    }

    TEST(HandlerDispatch, OffhandDrops) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        proto::StartGamePacket start;
        start.runtimeEntityId = 7;
        start.entityId = 71;
        start.serverAuthoritativeInventory = true;
        start.rewindHistorySize = 40;
        start.experiments.push_back({"offhand_parity", true});
        Inject(rig.session, start);
        EXPECT_EQ(rig.session.Movement().rewindHistorySize, 40)
            << "StartGame sets the movement rewind window";
        EXPECT_TRUE(rig.session.Carried().offhandParity)
            << "StartGame negotiates offhand parity without a brand check";
        rig.Store(119, C::Offhand, 0, 7, 91);
        rig.session.Inventory().DropSlot(inventory::kOffhand, false);
        EXPECT_EQ(rig.session.Carried().inventory.offhand.count, 6)
            << "Q drops one item from the offhand using its actual container and stack ID";
        ASSERT_EQ(rig.requests.size(), 1);
        ASSERT_EQ(rig.requests[0].actions.size(), 1);
        EXPECT_EQ(rig.requests[0].actions[0].count, 1);
        EXPECT_EQ(rig.requests[0].actions[0].source.slotType.containerId, C::Offhand);
        if (!rig.requests.empty()) {
            proto::ItemStackResponsePacket reject;
            proto::ItemStackResponsesEntry response;
            response.status = proto::ItemStackResponsesEntryStatus::Error;
            response.requestId = rig.requests[0].requestId;
            reject.responses.push_back(response);
            Inject(rig.session, reject);
            EXPECT_EQ(rig.session.Carried().inventory.offhand.count, 7)
                << "a rejected offhand drop restores the stack";
            rig.session.Inventory().DropSlot(inventory::kOffhand, true);
            ASSERT_EQ(rig.requests.size(), 2) << "Ctrl+Q drops the full offhand stack";
            ASSERT_FALSE(rig.requests.back().actions.empty());
            EXPECT_EQ(rig.requests.back().actions[0].count, 7);
            EXPECT_TRUE(rig.session.Carried().inventory.offhand.Empty());
        }
    }

    TEST(HandlerDispatch, ItemCooldowns) {
        bedrock::GameSession session;
        session.BeginReplayMode("cooldown", 7, kBedrockProtocol);
        std::vector<proto::TransactionUseItem> attempts;
        int cooldownEchoes = 0;
        session.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
            if (id == proto::ClientStartItemCooldownPacket::kId)
                ++cooldownEchoes;
            if (id != proto::InventoryTransactionPacket::kId)
                return;
            proto::InventoryTransactionPacket packet;
            net::ReadStream stream(bytes.data(), bytes.size());
            EXPECT_TRUE(proto::Read(stream, packet)) << "cooldown transaction encodes fully";
            EXPECT_EQ(stream.remaining(), 0);
            if (const auto* use = std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData))
                attempts.push_back(*use);
        });
        proto::ItemRegistryPacket registry;
        proto::ItemstatesEntry horn;
        horn.name = "minecraft:goat_horn";
        horn.runtimeId = 21;
        horn.nbt = CooldownItem("unused", 0, "test:incorrect_override").nbt;
        registry.itemstates.push_back(horn);
        registry.itemstates.push_back(CooldownItem("test:first", 22, "test:shared"));
        registry.itemstates.push_back(CooldownItem("test:second", 23, "test:shared"));
        registry.itemstates.push_back(CooldownItem("test:attack", 24, "test:shared", "attack"));
        registry.itemstates.push_back(CooldownItem("minecraft:apple", 25, "food"));
        Inject(session, registry);

        Inject(session, proto::ClientStartItemCooldownPacket{"goat_horn", 3});
        EXPECT_EQ(session.Cooldowns().Ticks("minecraft:goat_horn"), 3)
            << "a native item getter's cooldown category takes precedence over component metadata";
        EXPECT_TRUE(session.Cooldowns().UseOnCooldown("minecraft:goat_horn"));
        Inject(session, proto::ClientStartItemCooldownPacket{"minecraft:goat_horn", 1});
        EXPECT_EQ(session.Cooldowns().Ticks("minecraft:goat_horn"), 1)
            << "qualified and unqualified categories replace the same cooldown";
        session.Cooldowns().running.Tick();
        EXPECT_FALSE(session.Cooldowns().UseOnCooldown("minecraft:goat_horn"))
            << "cooldown expires after its simulation tick";
        Inject(session, proto::ClientStartItemCooldownPacket{"food", 2});
        EXPECT_TRUE(session.Cooldowns().UseOnCooldown("minecraft:apple"))
            << "component cooldown metadata is read for vanilla item registry entries too";
        Inject(session, proto::ClientStartItemCooldownPacket{"test:shared", 2});
        EXPECT_TRUE(session.Cooldowns().UseOnCooldown("test:first"))
            << "shared categories affect all members while use and attack actions stay distinct";
        EXPECT_TRUE(session.Cooldowns().UseOnCooldown("test:second"));
        EXPECT_FALSE(session.Cooldowns().UseOnCooldown("test:attack"));
        EXPECT_EQ(session.Cooldowns().Ticks("test:attack"), 2);
        session.InjectIncoming(proto::ClientStartItemCooldownPacket::kId, {0x04, 't'});
        EXPECT_EQ(session.Cooldowns().Ticks("test:first"), 2)
            << "a truncated cooldown cannot reset valid state";
        EXPECT_EQ(cooldownEchoes, 0) << "received cooldowns are not echoed back to the server";

        proto::InventorySlotPacket held;
        held.windowId = proto::WindowIDVarint::Inventory;
        held.slot = 0;
        held.item.networkId = 22;
        held.item.count = 2;
        held.item.hasStackId = true;
        held.item.stackId = 9;
        Inject(session, held);
        EXPECT_TRUE(session.HeldItemUseOnCooldown())
            << "the selected main-hand item resolves its cooldown by network ID";
        proto::InventorySlotPacket offhand = held;
        offhand.windowId = proto::WindowIDVarint::Offhand;
        offhand.item.networkId = 21;
        Inject(session, offhand);
        session.Carried().useOffhand = true;
        EXPECT_FALSE(session.HeldItemUseOnCooldown())
            << "the off-hand query does not reuse the main-hand cooldown";
        session.Carried().useOffhand = false;
        const float eye[3] = {0, 2, 0};
        EXPECT_TRUE(session.Actions().SendUseItemInAir(eye, true))
            << "an air-use attempt is sent while the item is on cooldown";
        ASSERT_EQ(attempts.size(), 1)
            << "ordinary air attempts preserve the matched client's cooldown and prediction wire states";
        EXPECT_EQ(attempts.back().actionType, proto::TransactionUseItemActionType::ClickAir);
        EXPECT_EQ(attempts.back().clientCooldownState, proto::TransactionUseItemClientCooldownState::Off);
        EXPECT_EQ(attempts.back().clientPrediction, proto::TransactionUseItemClientPrediction::Failure);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 2)
            << "a blocked air use does not consume inventory";
        held.item.blockRuntimeId = 1;
        Inject(session, held);
        session.NetLevel().EnsureChunk(0, 0);
        const int destination[3] = {0, 0, 0};
        const float click[3] = {0.5f, 0.5f, 0.5f};
        EXPECT_FALSE(session.Actions().SendUseItemOnBlock(0, 0, 0, 1, click, eye, 2, destination))
            << "a cooling-down held block does not produce a successful placement prediction";
        ASSERT_EQ(attempts.size(), 2)
            << "blocked placement still sends the failure transaction without consuming its item";
        EXPECT_EQ(attempts.back().actionType, proto::TransactionUseItemActionType::ClickBlock);
        EXPECT_EQ(attempts.back().clientCooldownState, proto::TransactionUseItemClientCooldownState::Off);
        EXPECT_EQ(attempts.back().clientPrediction, proto::TransactionUseItemClientPrediction::Failure);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 2);
        EXPECT_TRUE(session.Actions().SendUseItemOnBlock(0, 0, 0, 1, click, eye, 1, destination))
            << "a held-item cooldown does not block the block's own interaction";
        ASSERT_EQ(attempts.size(), 3);
        EXPECT_EQ(attempts.back().clientPrediction, proto::TransactionUseItemClientPrediction::Success);
        session.Cooldowns().running.Tick();
        EXPECT_EQ(session.Cooldowns().Ticks("test:first"), 1) << "one tick leaves one cooldown tick";
        session.Cooldowns().running.Tick();
        EXPECT_FALSE(session.Cooldowns().UseOnCooldown("test:first"))
            << "all members of a category become usable when the cooldown expires";
        EXPECT_FALSE(session.Cooldowns().UseOnCooldown("test:second"));
        EXPECT_TRUE(session.Actions().SendUseItemOnBlock(0, 0, 0, 1, click, eye, 2, destination))
            << "placement resumes and consumes one item after the server cooldown expires";
        ASSERT_EQ(attempts.size(), 4);
        EXPECT_EQ(attempts.back().clientPrediction, proto::TransactionUseItemClientPrediction::Success);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].count, 1);
        Inject(session, proto::ClientStartItemCooldownPacket{"test:shared", 5});
        proto::ItemRegistryPacket replacement;
        replacement.itemstates.push_back(CooldownItem("test:first", 22, "test:changed"));
        Inject(session, replacement);
        EXPECT_FALSE(session.Cooldowns().UseOnCooldown("test:first"))
            << "a later registry updates the items it lists and keeps the others' categories";
        EXPECT_TRUE(session.Cooldowns().UseOnCooldown("test:second"));
        Inject(session, registry);
        EXPECT_EQ(session.Cooldowns().Ticks("test:first"), 5)
            << "registry replacement preserves the player's active category durations";
        Inject(session, proto::ItemRegistryPacket{});
        EXPECT_EQ(session.Cooldowns().Ticks("test:first"), 5)
            << "an ignored empty registry does not discard cooldown definitions";
        session.Observers().SetSentTap({});
    }

    TEST(HandlerDispatch, CustomOnlyRegistryKeepsVanillaItems) {
        // Some networks resend only their custom items after the player spawns.
        bedrock::GameSession session;
        session.BeginReplayMode("partial-registry", 7, kBedrockProtocol);
        proto::ItemRegistryPacket full;
        proto::ItemstatesEntry entry;
        entry.name = "minecraft:stone_sword";
        entry.runtimeId = 31;
        full.itemstates.push_back(entry);
        full.itemstates.push_back(CooldownItem("test:knockback_stick", 900, "test:stick"));
        Inject(session, full);
        proto::ItemRegistryPacket customOnly;
        customOnly.itemstates.push_back(CooldownItem("test:knockback_stick", 900, "test:stick"));
        Inject(session, customOnly);
        proto::InventorySlotPacket sword;
        sword.windowId = proto::WindowIDVarint::Inventory;
        sword.slot = 0;
        sword.item.networkId = 31;
        sword.item.count = 1;
        sword.item.hasStackId = true;
        sword.item.stackId = 3;
        Inject(session, sword);
        EXPECT_EQ(session.Carried().inventory.hotbar[0].name, "minecraft:stone_sword")
            << "a registry listing only custom items keeps the vanilla items from the first one";
    }

    TEST(HandlerDispatch, SparseRegistryResolvesVanillaItemsForTheMatchingProtocol) {
        for (const int protocol : {2259, 2225}) {
            SCOPED_TRACE(protocol);
            bedrock::GameSession session;
            session.BeginReplayMode("sparse-registry", 7, protocol);
            proto::StartGamePacket start;
            start.runtimeEntityId = 7;
            start.entityId = 71;
            Inject(session, start);
            proto::ItemRegistryPacket sparse;
            proto::ItemstatesEntry edited;
            edited.name = "minecraft:apple";
            edited.runtimeId = 12001;
            sparse.itemstates.push_back(edited);
            proto::ItemstatesEntry custom;
            custom.name = "test:custom_item";
            custom.runtimeId = 1;
            sparse.itemstates.push_back(custom);
            Inject(session, sparse);

            const auto use = [&](int16_t id) {
                proto::InventorySlotPacket slot;
                slot.windowId = proto::WindowIDVarint::Inventory;
                slot.item.networkId = id;
                slot.item.count = 1;
                Inject(session, slot);
                return session.Carried().inventory.hotbar[0].name;
            };
            const bool hasDefaults = protocol == 2259;
            EXPECT_EQ(use(5), hasDefaults ? "minecraft:oak_planks" : "minecraft:unknown");
            EXPECT_EQ(use(-1047), hasDefaults ? "minecraft:oak_shelf" : "minecraft:unknown");
            EXPECT_EQ(use(12001), "minecraft:apple");
            EXPECT_EQ(use(1), "test:custom_item");
            EXPECT_EQ(use(887), "minecraft:unknown") << "the explicitly remapped apple has no default alias";
            EXPECT_EQ(session.Connection().codec.load().shieldItemId, hasDefaults ? 358 : -1);

            proto::CreativeContentPacket creative;
            auto& entry = creative.items.emplace_back();
            entry.entryId = 7;
            entry.item.networkId = 139;
            entry.item.count = 1;
            Inject(session, creative);
            ASSERT_EQ(session.Carried().creative.items.size(), 1u);
            EXPECT_EQ(session.Carried().creative.items.front().info.name,
                      hasDefaults ? "minecraft:cobblestone_wall" : "minecraft:unknown");

            if (hasDefaults) {
                proto::ItemRegistryPacket remap;
                auto& shield = remap.itemstates.emplace_back();
                shield.name = "minecraft:shield";
                shield.runtimeId = 12002;
                Inject(session, remap);
                EXPECT_EQ(session.Connection().codec.load().shieldItemId, 12002);
                EXPECT_EQ(use(5), "minecraft:oak_planks") << "a later update keeps unaffected vanilla names";
            }
        }
    }
}
