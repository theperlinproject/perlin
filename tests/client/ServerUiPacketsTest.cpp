#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <limits>

namespace perlin::test {
    class ServerUiPackets : public testing::Test {
    protected:
        void SetUp() override {
            session.BeginReplayMode("server-ui", 7, kBedrockProtocol);
            session.Inventory().SelectHotbarSlot(3);
            session.Observers().SetSentTap([this](uint32_t, const std::vector<uint8_t>&) {
                ++replies;
            });
        }
        void TearDown() override {
            EXPECT_EQ(replies, 0) << "these clientbound UI packets generate no protocol reply";
        }

        template <class P> void Inject(const P& packet) {
            session.InjectIncoming(P::kId, net::Encode(packet));
        }

        bedrock::GameSession session;
        size_t replies = 0;
    };

    TEST_F(ServerUiPackets, ScoreboardRows) {
        proto::SetDisplayObjectivePacket display;
        display.displaySlot = "sidebar";
        display.objectiveName = "hud";
        Inject(display);
        using Type = proto::SetScorePacketEntriesEntryEntryType;
        proto::SetScorePacket scores;
        auto& row = scores.entries.emplace_back();
        row.entryType = Type::FakePlayer;
        row.objectiveName2 = "hud";
        row.scoreboardId = 1;
        row.customName = "0:00";
        Inject(scores);
        row.scoreboardId = 2;
        row.customName = "81ms";
        Inject(scores);
        EXPECT_EQ(session.ScoreboardSnapshot()->rows.size(), 2) << "distinct HUD rows can share a score";
        row.entryType = Type::Remove;
        row.objectiveName = "other";
        Inject(scores);
        EXPECT_EQ(session.ScoreboardSnapshot()->rows.size(), 2)
            << "scoped removal preserves other objectives";
        row.objectiveName.reset();
        Inject(scores);
        row.entryType = Type::FakePlayer;
        row.scoreboardId = 3;
        row.customName = "83ms";
        Inject(scores);
        const auto hud = *session.ScoreboardSnapshot();
        EXPECT_EQ(hud.rows.size(), 2) << "unscoped removal drops the previous ping before replacement";
        EXPECT_TRUE(std::ranges::none_of(hud.rows, [](const auto& r) {
            return r.name == "81ms";
        })) << "unscoped removal drops the previous ping before replacement";
    }

    TEST_F(ServerUiPackets, PickItem) {
        proto::GuiDataPickItemPacket pick;
        pick.itemName = "first item";
        pick.itemEffects = "first effect";
        pick.hotbarSlot = 8;
        Inject(pick);
        pick.itemName = "replacement item";
        pick.itemEffects = "replacement effect";
        pick.hotbarSlot = 1;
        Inject(pick);
        GuiDataState::Notice notice;
        EXPECT_TRUE(session.ServerUi().guiData.TakeNotice(notice))
            << "pick-item updates the latest localized popup and its effect text";
        EXPECT_EQ(notice.name, pick.itemName);
        EXPECT_EQ(notice.effects, pick.itemEffects);
        EXPECT_FALSE(session.ServerUi().guiData.TakeNotice(notice))
            << "pick-item popup is not queued or replayed";
        EXPECT_EQ(session.ServerUi().PickItemFlash().slot, 1) << "pick-item records the requested flash slot";
        EXPECT_EQ(session.Carried().inventory.selected, 3) << "pick-item leaves hotbar selection alone";
        auto bytes = net::Encode(pick);
        bytes.pop_back();
        session.InjectIncoming(pick.kId, bytes);
        EXPECT_FALSE(session.ServerUi().guiData.TakeNotice(notice))
            << "truncated pick-item cannot partially update the UI";
    }

    TEST_F(ServerUiPackets, InventoryOptions) {
        proto::GuiDataPickItemPacket pick;
        auto bytes = net::Encode(pick);

        proto::SetPlayerInventoryOptionsPacket options;
        options.leftTab = static_cast<decltype(options.leftTab)>(5);
        options.rightTab = static_cast<decltype(options.rightTab)>(3);
        options.filtering = true;
        options.layout = static_cast<decltype(options.layout)>(2);
        options.craftingLayout = static_cast<decltype(options.craftingLayout)>(1);
        Inject(options);
        auto inventory = session.ServerUi().InventoryOptions();
        EXPECT_EQ(inventory.serial, 1) << "inventory options replace all five fields";
        EXPECT_EQ(inventory.leftTab, 5);
        EXPECT_EQ(inventory.rightTab, 3);
        EXPECT_TRUE(inventory.filtering);
        EXPECT_EQ(inventory.layout, 2);
        EXPECT_EQ(inventory.craftingLayout, 1);
        options.leftTab = static_cast<decltype(options.leftTab)>(-7);
        options.filtering = false;
        Inject(options);
        inventory = session.ServerUi().InventoryOptions();
        EXPECT_EQ(inventory.serial, 2)
            << "option storage preserves enum values just as the reference copy does";
        EXPECT_EQ(inventory.leftTab, -7);
        EXPECT_FALSE(inventory.filtering);
        bytes = net::Encode(options);
        bytes.pop_back();
        session.InjectIncoming(options.kId, bytes);
        EXPECT_EQ(session.ServerUi().InventoryOptions().serial, uint64_t{2})
            << "truncated option packet leaves the previous snapshot intact";
    }

    TEST_F(ServerUiPackets, FurnaceOptions) {
        proto::SetPlayerFurnaceOptionsPacket furnace;
        for (int type = 1; type <= 3; ++type) {
            furnace.furnaceType = static_cast<decltype(furnace.furnaceType)>(type);
            furnace.furnaceOptions = {type + 10, type == 2, type + 20};
            Inject(furnace);
        }
        for (int type = 1; type <= 3; ++type) {
            const auto stored = session.ServerUi().FurnaceOptions(type);
            EXPECT_EQ(stored.serial, 1) << "each furnace kind has independent preferences";
            EXPECT_EQ(stored.leftTab, type + 10);
            EXPECT_EQ(stored.filtering, (type == 2));
            EXPECT_EQ(stored.layout, type + 20);
        }
        for (const int type : {0, 4, 255}) {
            furnace.furnaceType = static_cast<decltype(furnace.furnaceType)>(type);
            Inject(furnace);
        }
        EXPECT_EQ(session.ServerUi().FurnaceOptions(1).serial, uint64_t{1})
            << "out-of-range furnace kinds cannot overwrite a valid kind";
        EXPECT_EQ(session.ServerUi().FurnaceOptions(0).serial, uint64_t{0}) << "invalid lookup is empty";
    }

    TEST_F(ServerUiPackets, PlayerLocations) {
        proto::PlayerLocationPacket location;
        location.entityUniqueId = 99;
        location.type = proto::PlayerLocationPacketType::Coordinates;
        location.position = proto::Vec3F{1.0e20f, -1.0e20f, 1.0e20f};
        Inject(location);
        auto locations = session.ServerUi().TrackedPlayerLocations();
        EXPECT_TRUE(locations.contains(99))
            << "location accepts any finite coordinates even for an unloaded actor";
        EXPECT_TRUE(locations.at(99));
        EXPECT_EQ(locations.at(99)->x, 1.0e20f);
        location.position = proto::Vec3F{2, 3, 4};
        Inject(location);
        EXPECT_EQ(session.ServerUi().TrackedPlayerLocations().at(99)->y, 3)
            << "location update replaces the previous position";
        location.type = proto::PlayerLocationPacketType::TypeHide;
        location.position.reset();
        location.entityUniqueId = 100;
        Inject(location);
        locations = session.ServerUi().TrackedPlayerLocations();
        EXPECT_TRUE(locations.contains(100)) << "hide creates a hidden entry even for an unknown unique ID";
        EXPECT_FALSE(locations.at(100));
        location.entityUniqueId = 99;
        Inject(location);
        EXPECT_FALSE(session.ServerUi().TrackedPlayerLocations().at(99))
            << "hide replaces an existing coordinate";
        entity::Entity actor;
        EXPECT_FALSE(session.Entities().FindUnique(99, actor))
            << "locations do not spawn or transform an actor";
    }

    TEST_F(ServerUiPackets, ResetClearsTheServerUi) {
        proto::GuiDataPickItemPacket shown;
        shown.itemName = "previous server";
        shown.hotbarSlot = 1;
        Inject(shown);
        proto::SetPlayerInventoryOptionsPacket previousInventory;
        previousInventory.filtering = true;
        Inject(previousInventory);
        proto::SetPlayerFurnaceOptionsPacket previousFurnace;
        previousFurnace.furnaceType = static_cast<decltype(previousFurnace.furnaceType)>(2);
        Inject(previousFurnace);
        EXPECT_EQ(session.ServerUi().InventoryOptions().serial, 1);
        EXPECT_EQ(session.ServerUi().FurnaceOptions(2).serial, 1);
        session.ServerUi().Reset();
        GuiDataState::Notice notice;
        EXPECT_FALSE(session.ServerUi().guiData.TakeNotice(notice))
            << "reconnection reset removes previous server UI state";
        EXPECT_EQ(session.ServerUi().PickItemFlash().slot, -1);
        EXPECT_EQ(session.ServerUi().InventoryOptions().serial, 0);
        EXPECT_EQ(session.ServerUi().FurnaceOptions(2).serial, 0);
    }

    TEST_F(ServerUiPackets, PreferencesNeedAPlayer) {
        proto::SetPlayerInventoryOptionsPacket options;

        proto::SetPlayerFurnaceOptionsPacket furnace;

        bedrock::GameSession beforePlayer;
        beforePlayer.InjectIncoming(options.kId, net::Encode(options));
        furnace.furnaceType = proto::SetPlayerFurnaceOptionsPacketFurnaceType::Furnace;
        beforePlayer.InjectIncoming(furnace.kId, net::Encode(furnace));
        EXPECT_EQ(beforePlayer.ServerUi().InventoryOptions().serial, uint64_t{0})
            << "inventory preferences are ignored before a local player exists";
        EXPECT_EQ(beforePlayer.ServerUi().FurnaceOptions(1).serial, uint64_t{0})
            << "valid furnace preferences are ignored before a local player exists";
    }

    TEST_F(ServerUiPackets, InvalidLocations) {
        proto::PlayerLocationPacket location;
        for (float value :
             {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
            bedrock::GameSession invalid;
            invalid.BeginReplayMode("invalid-location", 7, kBedrockProtocol);
            location.type = proto::PlayerLocationPacketType::Coordinates;
            location.position = proto::Vec3F{0, value, 0};
            invalid.InjectIncoming(location.kId, net::Encode(location));
            EXPECT_TRUE(invalid.Connection().report.Disconnect().happened)
                << "invalid location triggers BadPacket without contaminating locator state";
            EXPECT_EQ(invalid.Connection().report.Disconnect().reason, 90);
            EXPECT_TRUE(invalid.ServerUi().TrackedPlayerLocations().empty());
        }
    }

    TEST_F(ServerUiPackets, ContainerLifecycle) {
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            const net::context::ScopedSettings context({protocol, -1});
            bedrock::GameSession containers;
            containers.BeginReplayMode("container-lifecycle", 7, protocol);
            std::vector<proto::PacketViolationWarningPacket> warnings;
            std::vector<proto::ContainerClosePacket> closes;
            std::vector<std::vector<uint8_t>> warningBytes;
            SCOPED_TRACE("all container responses decode completely in the negotiated profile");

            containers.Observers().SetSentTap([&](uint32_t id, const std::vector<uint8_t>& body) {
                net::ReadStream stream(body.data(), body.size());
                if (id == proto::PacketViolationWarningPacket::kId) {
                    proto::PacketViolationWarningPacket warning;
                    EXPECT_TRUE(proto::Read(stream, warning));
                    EXPECT_EQ(stream.remaining(), 0);
                    warnings.push_back(std::move(warning));
                    warningBytes.push_back(body);
                } else if (id == proto::ContainerClosePacket::kId) {
                    proto::ContainerClosePacket close;
                    EXPECT_TRUE(proto::Read(stream, close));
                    EXPECT_EQ(stream.remaining(), 0);
                    closes.push_back(close);
                }
            });
            const auto deliver = [&]<class P>(const P& packet) {
                containers.InjectIncoming(P::kId, net::Encode(packet));
            };
            proto::ContainerOpenPacket open;
            open.windowId = static_cast<proto::WindowID>(4);
            open.runtimeEntityId = -1;
            proto::ContainerClosePacket close;
            close.windowId = static_cast<proto::WindowID>(99);
            close.windowType = proto::WindowType::None;
            close.server = false;
            deliver(close);
            close.server = true;
            deliver(close);
            EXPECT_TRUE(warnings.empty())
                << "container close without an active manager neither warns nor acknowledges";
            EXPECT_TRUE(closes.empty());
            EXPECT_FALSE(containers.Inventory().TakeServerClose());

            for (auto type :
                 {proto::WindowType::Container, proto::WindowType::Workbench, proto::WindowType::Furnace,
                  proto::WindowType::Horse, proto::WindowType::Inventory}) {
                warnings.clear();
                warningBytes.clear();
                closes.clear();
                open.windowType = type;
                deliver(open);
                EXPECT_TRUE(containers.Carried().window.open)
                    << "container open establishes the current manager";
                close.server = false;
                close.windowType = proto::WindowType::None;
                deliver(close);
                EXPECT_TRUE(containers.Carried().window.open)
                    << "unsolicited close response preserves the manager and sends only a warning";
                EXPECT_FALSE(containers.Inventory().TakeServerClose());
                ASSERT_EQ(warnings.size(), 1);
                EXPECT_TRUE(closes.empty());
                if (!warnings.empty()) {
                    const auto& warning = warnings.back();
                    EXPECT_EQ(static_cast<int32_t>(warning.violationType), -1)
                        << "container warning uses the recovered type, severity, cause and exact context";
                    EXPECT_EQ(static_cast<int32_t>(warning.severity), 0);
                    EXPECT_EQ(warning.packetId, 156);
                    EXPECT_EQ(
                        warning.reason,
                        "Server sent a ContainerClosePacket response packet when it should have sent the server initiated packet");
                    const auto& raw = warningBytes.back();
                    ASSERT_GT(raw.size(), 5)
                        << "warning serializes literal signed -1, zero and packet cause 156";
                    EXPECT_EQ(raw[0], 1);
                    EXPECT_EQ(raw[1], 0);
                    EXPECT_EQ(raw[2], 0xb8);
                    EXPECT_EQ(raw[3], 2);
                }
                close.server = true;
                close.windowType = type == proto::WindowType::Container ? proto::WindowType::Workbench
                                                                        : proto::WindowType::Container;
                deliver(close);
                EXPECT_TRUE(containers.Carried().window.open)
                    << "server close waits for a matching screen type and sends no early response";
                EXPECT_FALSE(containers.Inventory().TakeServerClose());
                EXPECT_TRUE(closes.empty());
                close.windowType = type;
                deliver(close);
                EXPECT_TRUE(containers.Carried().window.open)
                    << "matching server close is consumed once by the screen without an early response";
                EXPECT_TRUE(containers.Inventory().TakeServerClose());
                EXPECT_FALSE(containers.Inventory().TakeServerClose());
                EXPECT_TRUE(closes.empty());
                containers.Inventory().Close();
                EXPECT_FALSE(containers.Carried().window.open)
                    << "screen closure removes the manager and sends one close";
                EXPECT_FALSE(containers.Carried().ChestOpen());
                EXPECT_FALSE(containers.Carried().inventory.horseOpen);
                EXPECT_FALSE(containers.Carried().window.workbenchOpen);
                EXPECT_EQ(closes.size(), 1);
                if (!closes.empty()) {
                    EXPECT_EQ(closes[0].windowId, open.windowId)
                        << "close uses the current manager ID, type None and response flag";
                    EXPECT_EQ(closes[0].windowType, proto::WindowType::None);
                    EXPECT_FALSE(closes[0].server);
                }
                close.server = false;
                deliver(close);
                containers.Inventory().Close();
                EXPECT_EQ(warnings.size(), 1)
                    << "later response and repeated UI close do not send a second close or warning";
                EXPECT_EQ(closes.size(), 1);
                EXPECT_FALSE(containers.Carried().window.open);
            }

            warnings.clear();
            closes.clear();
            open.windowType = proto::WindowType::Workbench;
            deliver(open);
            containers.Inventory().Close();
            ASSERT_EQ(closes.size(), 1)
                << "ordinary player-initiated close uses the same manager deletion packet";
            EXPECT_EQ(closes[0].windowId, open.windowId);
            EXPECT_EQ(closes[0].windowType, proto::WindowType::None);
            open.windowId = static_cast<proto::WindowID>(5);
            deliver(open);
            close.server = false;
            deliver(close);
            EXPECT_EQ(warnings.size(), 1)
                << "a late response while a new manager exists warns without comparing window IDs";
            EXPECT_TRUE(containers.Carried().window.open);
            close.server = true;
            close.windowType = open.windowType;
            deliver(close);
            auto truncated = net::Encode(close);
            truncated.pop_back();
            containers.InjectIncoming(close.kId, truncated);
            EXPECT_TRUE(containers.Inventory().TakeServerClose())
                << "a truncated close cannot overwrite a pending valid close";
            deliver(close);
            containers.BeginReplayMode("new-container-session", 7, protocol);
            EXPECT_FALSE(containers.Carried().window.open)
                << "session reset clears container lifecycle and pending UI-open/close signals";
            EXPECT_FALSE(containers.Inventory().TakeServerClose());
            EXPECT_FALSE(containers.Carried().TakeWorkbenchOpened());
            EXPECT_FALSE(containers.Carried().ChestOpen());

            containers.Observers().SetSentTap({});

            bedrock::GameSession absent;
            size_t absentReplies = 0;
            absent.Observers().SetSentTap([&](uint32_t, const std::vector<uint8_t>&) {
                ++absentReplies;
            });
            absent.InjectIncoming(open.kId, net::Encode(open));
            absent.InjectIncoming(close.kId, net::Encode(close));
            EXPECT_FALSE(absent.Carried().window.open)
                << "container packets before a local player exists do not establish state or reply";
            EXPECT_EQ(absentReplies, 0);
            absent.Observers().SetSentTap({});
        }
    }

    TEST_F(ServerUiPackets, CameraInstructions) {
        const auto previousProtocol = net::context::Protocol();
        bedrock::GameSession camera;
        camera.BeginReplayMode("camera-2193", 7, 2193);
        size_t cameraReplies = 0;
        camera.Observers().SetSentTap([&](uint32_t, const std::vector<uint8_t>&) {
            ++cameraReplies;
        });
        // Fade in immediately, hold for ten seconds, then fade out immediately.
        // No sleep or time-sensitive interpolation sample is needed.
        camera.InjectIncoming(proto::CameraInstructionPacket::kId,
                              {0, 0,    1,    1, 0, 0, 0,    0, 0, 0,    0x20, 0x41, 0, 0, 0, 0, 1, 0,
                               0, 0x80, 0x3e, 0, 0, 0, 0x3f, 0, 0, 0x40, 0x3f, 0,    0, 0, 0, 0, 0});
        camera.Camera().Tick({}, {});
        const auto tint = camera.Camera().Tint();
        EXPECT_EQ(tint.r, 0.25f) << "literal 2193 fade timing and color reach the live camera consumer";
        EXPECT_EQ(tint.g, 0.5f);
        EXPECT_EQ(tint.b, 0.75f);
        EXPECT_EQ(tint.a, 1.0f);

        camera.InjectIncoming(proto::CameraInstructionPacket::kId,
                              {0, 0, 0,   0,   0,   1,   0,   0,   0xb4, 0x42, 0, 0, 0,
                               0, 7, 'I', 'N', '_', 'Q', 'U', 'A', 'D',  0,    0, 0, 0});
        EXPECT_EQ(camera.Camera().Fov(70.0f), 90.0f)
            << "literal 2193 FOV with a registered uppercase name reaches camera state";
        EXPECT_EQ(cameraReplies, size_t{0}) << "camera instructions do not invent a protocol reply";
        camera.Observers().SetSentTap({});
        net::context::SetProtocol(previousProtocol);
    }

    TEST_F(ServerUiPackets, HidingPartsOfTheHudAddsUp) {
        proto::SetHudPacket hud;
        const auto send = [&](proto::SetHudPacketVisibility visibility, std::vector<uint32_t> parts) {
            hud.visibility = visibility;
            hud.elements.clear();
            for (const uint32_t part : parts)
                hud.elements.push_back(static_cast<proto::Element>(part));
            Inject(hud);
        };
        using enum proto::SetHudPacketVisibility;
        send(Hide, {4, 5});
        EXPECT_EQ(session.ServerUi().HiddenHud(), 1u << 4 | 1u << 5);
        send(Hide, {6});
        EXPECT_EQ(session.ServerUi().HiddenHud(), 1u << 4 | 1u << 5 | 1u << 6);
        send(Reset, {5});
        EXPECT_EQ(session.ServerUi().HiddenHud(), 1u << 4 | 1u << 6) << "only the listed parts come back";
        send(Reset, {4, 6});
        EXPECT_EQ(session.ServerUi().HiddenHud(), 0u);
    }
}
