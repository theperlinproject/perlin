#include "client/systems/multiplayer/java/1.8.9/Session.hpp"
#include "client/systems/multiplayer/java/1.12.2/Session.hpp"
#include "client/systems/multiplayer/java/1.20.1/Session.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"

#include <gtest/gtest.h>

using namespace perlin::java;
namespace {
    namespace sessions = perlin::java::session;

    Reader In(const Writer& writer) {
        return Reader{writer.bytes};
    }

    void TestSharedActions(const sessions::Session& legacy, const sessions::Session& middle,
                           const sessions::Session& latest) {
        Writer settings;
        settings.String("en");
        settings.U8(8);
        settings.U8(0);
        settings.U8(1);
        settings.U8(0x7f);
        const Bytes shared{2, 'e', 'n', 8, 0, 1, 0x7f};
        EXPECT_EQ(legacy.EncodeShared(0x15, settings)->body.bytes, shared) << "1.8.9 client settings";
        Bytes expected = shared;
        expected.push_back(1);
        EXPECT_EQ(middle.EncodeShared(0x15, settings)->body.bytes, expected)
            << "1.12.2 settings name the main hand";
        expected.insert(expected.end(), {0, 1});
        const auto modern = latest.EncodeShared(0x15, settings);
        EXPECT_EQ(modern->id, 0x08) << "1.20.1 settings add text filtering and the server listing";
        EXPECT_EQ(modern->body.bytes, expected);

        Writer pack;
        pack.String("ab");
        pack.Var(3);
        EXPECT_EQ(legacy.EncodeShared(0x19, pack)->body.bytes, (Bytes{2, 'a', 'b', 3}))
            << "1.8.9 pack reply has a hash";
        EXPECT_EQ(middle.EncodeShared(0x19, pack)->body.bytes, Bytes{3}) << "1.12.2 pack reply has no hash";
        const auto reply = latest.EncodeShared(0x19, pack);
        EXPECT_EQ(reply->id, 0x24) << "1.20.1 pack reply has no hash";
        EXPECT_EQ(reply->body.bytes, Bytes{3});

        const std::array<int, 3> origin{};
        const auto oldText = legacy.EncodeCompletion(9, "/a", origin);
        const auto middleText = middle.EncodeCompletion(9, "/a", std::nullopt);
        const auto newText = latest.EncodeCompletion(9, "/a", origin);
        EXPECT_EQ(oldText.id, 0x14) << "1.8.9 completion sends the block";
        EXPECT_EQ(oldText.body.bytes, (Bytes{2, '/', 'a', 1, 0, 0, 0, 0, 0, 0, 0, 0}));
        EXPECT_EQ(middleText.id, 0x01) << "1.12.2 completion adds the command flag";
        EXPECT_EQ(middleText.body.bytes, (Bytes{2, '/', 'a', 0, 0}));
        EXPECT_EQ(newText.id, 0x09) << "1.20.1 completion sends the request number";
        EXPECT_EQ(newText.body.bytes, (Bytes{9, 2, '/', 'a'}));

        EXPECT_FALSE(legacy.EncodeSign({0, 64, 0, false, "a"})) << "only 1.20.1 writes the back of a sign";
        EXPECT_FALSE(middle.EncodeSign({0, 64, 0, false, "a"}));
        BookState book;
        EXPECT_FALSE(legacy.EncodeBook(book, 0, false, "Steve")) << "an unchanged book is not sent";
        EXPECT_FALSE(middle.EncodeBook(book, 0, false, "Steve"));
        EXPECT_FALSE(latest.EncodeBook(book, 0, false, "Steve"));
    }
}

TEST(JavaVersionSession, ProtocolRules) {
    Writer body;
    for (int axis = 0; axis < 3; ++axis)
        body.U32(48);
    Reader fixed = In(body);
    EXPECT_EQ(protocol189.position(fixed), (std::array<double, 3>{1.5, 1.5, 1.5}))
        << "1.8.9 positions are 1/32";
    body = {};
    for (int axis = 0; axis < 3; ++axis)
        body.F64(1.5);
    Reader exact = In(body);
    EXPECT_EQ(protocol1201.position(exact), (std::array<double, 3>{1.5, 1.5, 1.5}))
        << "1.20.1 positions are doubles";

    const auto equipment = [](const LegacyPackets& packets, const Writer& slot) {
        Reader in{slot.bytes};
        return packets.equipmentSlot(in);
    };
    Writer first, minusOne;
    first.U16(1);
    minusOne.U16(0xffff);
    EXPECT_EQ(equipment(*protocol189.legacy, first), 2) << "slot 1 of 1.8.9 is the feet";
    EXPECT_LT(equipment(*protocol189.legacy, minusOne), 0) << "a negative slot is not the main hand";
    Writer second;
    second.Var(1);
    EXPECT_EQ(equipment(*protocol1122.legacy, second), 1) << "slot 1 of 1.12.2 is the off hand";
    EXPECT_FALSE(protocol1201.legacy) << "1.20.1 has its own spawn packets";

    EXPECT_TRUE(protocol189.legacy->mobType(31).empty()) << "1.12.2 adds actors to the numbers of 1.8.9";
    EXPECT_EQ(protocol1122.legacy->mobType(31), "minecraft:donkey");
    EXPECT_EQ(protocol1122.legacy->mobType(50), "minecraft:creeper");
    EXPECT_EQ(protocol189.titles[2], TitleAction::Times) << "1.12.2 inserts the action bar";
    EXPECT_EQ(protocol1122.titles[2], TitleAction::ActionBar);
    EXPECT_EQ(protocol1122.titles[3], TitleAction::Times);
    EXPECT_EQ(protocol189.blastCell(-0.5), 0) << "explosion origin cell";
    EXPECT_EQ(protocol1201.blastCell(-0.5), -1);
    EXPECT_EQ(protocol189.window("minecraft:brewing_stand", 4)->slots, 4) << "window layouts";
    EXPECT_EQ(protocol1122.window("minecraft:brewing_stand", 5)->slots, 5);
    EXPECT_EQ(protocol1201.window("minecraft:stonecutter", 2)->kind, WindowKind::Stonecutter);

    Inventory old, middle, latest;
    protocol189.prepareInventory(old);
    protocol1122.prepareInventory(middle);
    protocol1201.prepareInventory(latest);
    EXPECT_FALSE(old.hasOffhand) << "off hand and shield id";
    EXPECT_TRUE(middle.hasOffhand);
    EXPECT_TRUE(latest.hasOffhand);
    EXPECT_NE(latest.shieldId, middle.shieldId);

    Writer contents;
    contents.U8(0);
    contents.Var(7);
    contents.Var(2);
    for (int slot = 0; slot < 3; ++slot)
        contents.U8(0);
    WindowContents update;
    Reader player = In(contents);
    ASSERT_TRUE(protocol1201.readContents(player, update));
    EXPECT_EQ(update.window, 0);
    EXPECT_EQ(update.revision, 7);
    EXPECT_EQ(update.slots.size(), 2u);
    EXPECT_TRUE(update.cursor);
    EXPECT_EQ(player.Remaining(), 0u);

    Writer truncated = contents;
    truncated.bytes.pop_back();
    Reader missingCursor = In(truncated);
    WindowContents incomplete;
    EXPECT_FALSE(protocol1201.readContents(missingCursor, incomplete))
        << "a short 1.20.1 inventory still requires the carried item";

    contents.bytes[0] = 3;
    update = {};
    Reader chest = In(contents);
    EXPECT_TRUE(protocol1201.readContents(chest, update))
        << "1.20.1 contents carry a revision and the cursor";
    EXPECT_EQ(update.revision, 7);
    EXPECT_EQ(update.slots.size(), 2);
    EXPECT_TRUE(update.cursor);
    contents = {};
    contents.U8(0);
    contents.U16(1);
    contents.U16(0xffff);
    update = {};
    Reader partial = In(contents);
    EXPECT_TRUE(protocol189.readContents(partial, update))
        << "1.8.9 contents may be shorter than the player container";
    EXPECT_EQ(update.slots.size(), 1);
    EXPECT_FALSE(update.cursor);
}

TEST(JavaVersionSession, PlayerInventoryOfAnyLength1201) {
    // A server of an older version has no slot for the second hand.
    for (const uint32_t slots : {45, 46}) {
        Writer packet;
        packet.U8(0);
        packet.Var(3);
        packet.Var(slots);
        for (uint32_t i = 0; i <= slots; ++i)
            packet.U8(0);
        auto in = In(packet);
        WindowContents contents;
        EXPECT_TRUE(protocol1201.readContents(in, contents));
        EXPECT_EQ(contents.slots.size(), slots);
        EXPECT_EQ(in.Remaining(), 0);
    }
}

TEST(JavaVersionSession, CreatesA1201Session) {
    auto latest = sessions::Create(Version::Release1201);
    ASSERT_TRUE(latest) << "1.20.1 session";
    EXPECT_EQ(latest->Protocol(), Version::Release1201);
    EXPECT_TRUE(RegisteredPlay(Version::Release1201, 110, true)) << "1.20.1 clientbound registration count";
    EXPECT_FALSE(RegisteredPlay(Version::Release1201, 111, true));
    EXPECT_TRUE(RegisteredPlay(Version::Release1201, 50, false)) << "1.20.1 serverbound registration count";
    EXPECT_FALSE(RegisteredPlay(Version::Release1201, 51, false));
}

TEST(JavaVersionSession, Encodes1201MenusBooksAndSigns) {
    auto latest = sessions::Create(Version::Release1201);

    Writer button;
    button.U8(7);
    button.U8(2);
    const auto menu = latest->EncodeShared(0x11, button);
    ASSERT_TRUE(menu) << "1.20.1 menu button";
    EXPECT_EQ(menu->id, 0x0a);
    EXPECT_EQ(menu->body.bytes, (Bytes{7, 2}));

    const auto edit = sessions::v1201::EncodeBookEdit(2, {"A", ""}, std::nullopt);
    EXPECT_EQ(edit.id, 0x0e) << "1.20.1 edit without title";
    EXPECT_EQ(edit.body.bytes, (Bytes{2, 2, 1, 'A', 0, 0}));

    const auto publish = sessions::v1201::EncodeBookEdit(8, {"B"}, "T");
    EXPECT_EQ(publish.id, 0x0e) << "1.20.1 signing includes title";
    EXPECT_EQ(publish.body.bytes, (Bytes{8, 1, 1, 'B', 1, 1, 'T'}));

    const auto sign = latest->EncodeSign({0, 0, 0, false, "A\nB"});
    ASSERT_TRUE(sign) << "1.20.1 back of sign pads missing lines";
    EXPECT_EQ(sign->id, 0x2e);
    EXPECT_EQ(sign->body.bytes, (Bytes{0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 'A', 1, 'B', 0, 0}));
    const std::string longLine(385, 'x');
    EXPECT_FALSE(latest->EncodeSign({0, 0, 0, true, longLine}))
        << "1.20.1 rejects an oversized sign line before sending";

    Writer glide;
    glide.Var(150);
    glide.Var(8);
    glide.Var(0);
    const auto startGliding = latest->EncodeShared(0x0b, glide);
    ASSERT_TRUE(startGliding) << "1.20.1 fall flying uses the shared player command";
    EXPECT_EQ(startGliding->id, 0x1e);
    EXPECT_EQ(startGliding->body.bytes, (Bytes{0x96, 1, 8, 0}));
}

TEST(JavaVersionSession, CreatesEveryVersion) {
    auto legacy = sessions::Create(Version::Release189);
    auto modern = sessions::Create(Version::Release1122);
    EXPECT_NE(dynamic_cast<sessions::v189::Session*>(legacy.get()), nullptr) << "1.8.9 factory";
    EXPECT_NE(dynamic_cast<sessions::v1122::Session*>(modern.get()), nullptr) << "1.12.2 factory";
    EXPECT_FALSE(sessions::Create(static_cast<Version>(999))) << "unsupported protocol";
    EXPECT_EQ(legacy->Protocol(), Version::Release189);
    EXPECT_EQ(modern->Protocol(), Version::Release1122);
    EXPECT_EQ(legacy->IncomingHandler(0x08), 0x08) << "teleport routing";
    EXPECT_EQ(modern->IncomingHandler(0x2f), 0x08);
    EXPECT_FALSE(legacy->EncodeShared(999, {})) << "unregistered outgoing packets";
    EXPECT_FALSE(modern->EncodeShared(999, {}));
    EXPECT_FALSE(legacy->Transport()) << "connection not constructed before open";
    EXPECT_FALSE(modern->Transport());
}

TEST(JavaVersionSession, InteractionNamesTheHand) {
    auto latest = sessions::Create(Version::Release1201);

    auto legacy = sessions::Create(Version::Release189);
    auto modern = sessions::Create(Version::Release1122);
    const auto legacyInteract = legacy->EncodeInteract(150, true, std::nullopt);
    const auto modernInteract = modern->EncodeInteract(150, true, std::nullopt);
    EXPECT_EQ(legacyInteract.id, 0x02) << "legacy interaction omits hand";
    EXPECT_EQ(legacyInteract.body.bytes, (Bytes{0x96, 1, 0}));
    EXPECT_EQ(modernInteract.id, 0x0a) << "modern offhand interaction";
    EXPECT_EQ(modernInteract.body.bytes, (Bytes{0x96, 1, 0, 1}));
    const std::array<float, 3> point{0.5f, 0, 1};
    const auto legacyAt = legacy->EncodeInteract(42, false, point);
    const auto modernAt = modern->EncodeInteract(42, false, point);
    Bytes coordinates{42, 2, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0x3f, 0x80, 0, 0};
    EXPECT_EQ(legacyAt.body.bytes, coordinates) << "legacy hit coordinates";
    coordinates.push_back(0);
    EXPECT_EQ(modernAt.body.bytes, coordinates) << "modern hand follows hit coordinates";
    const auto legacySwing = legacy->EncodeSwing(true);
    const auto modernSwing = modern->EncodeSwing(true);
    EXPECT_EQ(legacySwing.id, 0x0a);
    EXPECT_TRUE(legacySwing.body.bytes.empty());
    EXPECT_EQ(modernSwing.id, 0x1d) << "modern swing uses offhand";
    EXPECT_EQ(modernSwing.body.bytes, Bytes{1});
    const auto latestInteract = latest->EncodeInteract(150, true, std::nullopt, true);
    EXPECT_EQ(latestInteract.id, 0x10) << "1.20.1 offhand interaction includes sneaking";
    EXPECT_EQ(latestInteract.body.bytes, (Bytes{0x96, 1, 0, 1, 1}));
    const auto latestAt = latest->EncodeInteract(42, false, point, false);
    coordinates.push_back(0);
    EXPECT_EQ(latestAt.id, 0x10) << "1.20.1 hand and sneaking follow hit coordinates";
    EXPECT_EQ(latestAt.body.bytes, coordinates);
    const auto latestMain = latest->EncodeSwing(false);
    const auto latestOff = latest->EncodeSwing(true);
    EXPECT_EQ(latestMain.id, 0x2f) << "1.20.1 swing distinguishes hands";
    EXPECT_EQ(latestMain.body.bytes, Bytes{0});
    EXPECT_EQ(latestOff.id, 0x2f);
    EXPECT_EQ(latestOff.body.bytes, Bytes{1});
}

TEST(JavaVersionSession, UsingItems) {
    const std::array<float, 3> point{0.5f, 0, 1};

    const auto legacyAir = sessions::v189::EncodeUse(std::nullopt, {});
    const auto modernAir = sessions::v1122::EncodeUse(std::nullopt, true);
    Bytes air(11, 0xff);
    air.insert(air.end(), 3, 0);
    EXPECT_EQ(legacyAir.id, 8) << "legacy air use includes sentinel and empty slot";
    EXPECT_EQ(legacyAir.body.bytes, air);
    EXPECT_EQ(modernAir.id, 0x20) << "modern air use has only the hand";
    EXPECT_EQ(modernAir.body.bytes, Bytes{1});
    const sessions::BlockHit hit{0, 0, 0, 3, point};
    const sessions::BlockHit belowZero{-1, -64, 1, 3, point};
    const auto latestBlock = sessions::v1201::EncodeUse(belowZero, true, 150);
    const Bytes placement{1, 0xff, 0xff, 0xff, 0xc0, 0,    0,    0x1f, 0xc0, 3, 0x3f, 0, 0,
                          0, 0,    0,    0,    0,    0x3f, 0x80, 0,    0,    0, 0x96, 1};
    EXPECT_EQ(latestBlock.id, 0x31) << "1.20.1 offhand placement below zero with a two-byte sequence";
    EXPECT_EQ(latestBlock.body.bytes, placement);

    const auto legacyBlock = sessions::v189::EncodeUse(hit, Slot{5, 1, 2, {}});
    const auto modernBlock = sessions::v1122::EncodeUse(hit, true);
    EXPECT_EQ(legacyBlock.id, 8) << "legacy placement includes item and fractional bytes";
    EXPECT_EQ(legacyBlock.body.bytes, (Bytes{0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 5, 1, 0, 2, 0, 8, 0, 16}));
    EXPECT_EQ(modernBlock.id, 0x1f) << "modern placement includes hand and floats";
    EXPECT_EQ(modernBlock.body.bytes,
              (Bytes{0, 0, 0, 0, 0, 0, 0, 0, 3, 1, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0x3f, 0x80, 0, 0}));
}

TEST(JavaVersionSession, Corrections1201) {
    auto latest = sessions::Create(Version::Release1201);
    std::vector<sessions::Packet> packets;
    auto emit = [&](const sessions::Packet& p) {
        packets.push_back(p);
        return true;
    };
    auto fail = [](const sessions::Packet&) {
        return false;
    };
    bool emitted = false;
    Writer correctionBody;
    correctionBody.Raw(Bytes(33));
    correctionBody.Var(301);
    Reader correctionInput{correctionBody.bytes};
    sessions::Correction latestCorrection;
    EXPECT_TRUE(latest->ReadCorrection(correctionInput, {}, latestCorrection)) << "1.20.1 correction";
    EXPECT_TRUE(latest->EmitCorrection(latestCorrection, emit));
    ASSERT_EQ(packets.size(), 2) << "1.20.1 confirmation and pose";
    EXPECT_EQ(packets[0].id, 0);
    EXPECT_EQ(packets[0].body.bytes, (Bytes{0xad, 0x02}));
    EXPECT_EQ(packets[1].id, 0x15);
    EXPECT_EQ(packets[1].body.bytes, Bytes(33));
    packets.clear();

    Writer relative;
    relative.Raw(Bytes(24));
    relative.F32(90);
    relative.F32(-10);
    relative.U8(24);
    relative.Var(302);
    Reader relativeInput{relative.bytes};
    PositionLook previous;
    previous.yaw = 350;
    previous.pitch = 15;
    EXPECT_TRUE(latest->ReadCorrection(relativeInput, previous, latestCorrection))
        << "1.20.1 relative correction retains full turns";
    EXPECT_EQ(latestCorrection.pose.yaw, 440);
    EXPECT_EQ(latestCorrection.pose.pitch, 5);

    EXPECT_FALSE(latest->EmitMovement(previous, true, fail, emitted))
        << "1.20.1 failed send preserves the previous pose";
    EXPECT_EQ(latest->ReportedYaw(), 0);
    EXPECT_TRUE(latest->EmitMovement(previous, true, emit, emitted)) << "1.20.1 rotation retry";
    EXPECT_TRUE(emitted);
    EXPECT_EQ(packets.back().id, 0x16);
    packets.clear();
}

TEST(JavaVersionSession, MovementHistoryBelongsToTheVersion) {
    auto legacy = sessions::Create(Version::Release189);
    auto modern = sessions::Create(Version::Release1122);
    std::vector<sessions::Packet> packets;
    auto emit = [&](const sessions::Packet& p) {
        packets.push_back(p);
        return true;
    };
    auto fail = [](const sessions::Packet&) {
        return false;
    };
    bool emitted = false;

    PositionLook pose{};
    for (int i = 0; i < 20; ++i) {
        EXPECT_TRUE(legacy->EmitMovement(pose, false, emit, emitted)) << "legacy tick ground packet";
        EXPECT_TRUE(emitted);
        EXPECT_EQ(packets.back().id, 3);
    }
    EXPECT_TRUE(legacy->EmitMovement(pose, false, emit, emitted)) << "legacy position refresh";
    EXPECT_EQ(packets.back().id, 4);
    packets.clear();
    for (int i = 0; i < 19; ++i) {
        EXPECT_TRUE(modern->EmitMovement(pose, false, emit, emitted)) << "modern stationary suppression";
        EXPECT_FALSE(emitted);
    }
    EXPECT_TRUE(packets.empty()) << "no stationary packets";
    EXPECT_FALSE(modern->EmitMovement(pose, false, fail, emitted)) << "failed modern refresh";
    EXPECT_FALSE(emitted);
    EXPECT_TRUE(modern->EmitMovement(pose, false, emit, emitted)) << "retry refresh without lost history";
    EXPECT_TRUE(emitted);
    EXPECT_EQ(packets.back().id, 0x0d);
    pose.yaw = 45;
    EXPECT_FALSE(modern->EmitMovement(pose, false, fail, emitted)) << "rollback yaw";
    EXPECT_EQ(modern->ReportedYaw(), 0);
    EXPECT_TRUE(modern->EmitMovement(pose, false, emit, emitted)) << "modern look";
    EXPECT_EQ(modern->ReportedYaw(), 45);
    EXPECT_EQ(packets.back().id, 0x0f);
    EXPECT_EQ(legacy->ReportedYaw(), 0) << "independent version history";
    modern->ResetMovement();
    EXPECT_EQ(modern->ReportedYaw(), 0) << "reset movement state";
}

TEST(JavaVersionSession, CorrectionsOfOlderVersions) {
    auto legacy = sessions::Create(Version::Release189);
    auto modern = sessions::Create(Version::Release1122);
    std::vector<sessions::Packet> packets;
    auto emit = [&](const sessions::Packet& p) {
        packets.push_back(p);
        return true;
    };
    Writer w;
    for (double n : {1., 64., -2.})
        w.F64(n);
    w.F32(90);
    w.F32(10);
    w.U8(0);
    Reader r{w.bytes};
    sessions::Correction correction;
    EXPECT_TRUE(legacy->ReadCorrection(r, {}, correction));
    EXPECT_EQ(correction.pose.position[1], 64);
    packets.clear();
    EXPECT_TRUE(legacy->EmitCorrection(correction, emit)) << "legacy correction reply";
    ASSERT_EQ(packets.size(), 1);
    EXPECT_EQ(packets[0].id, 6);
    w.Var(17);
    Reader modernRead{w.bytes};
    EXPECT_TRUE(modern->ReadCorrection(modernRead, {}, correction));
    EXPECT_EQ(correction.confirmation, 17);
    packets.clear();
    EXPECT_TRUE(modern->EmitCorrection(correction, emit)) << "modern confirm before move";
    ASSERT_EQ(packets.size(), 2);
    EXPECT_EQ(packets[0].id, 0);
    EXPECT_EQ(packets[0].body.bytes, Bytes{17});
    EXPECT_EQ(packets[1].id, 0x0e);
}

TEST(JavaVersionSession, MetadataBecomesActorFields) {
    auto legacy = sessions::Create(Version::Release189);
    auto modern = sessions::Create(Version::Release1122);
    Writer w;
    w.U8(0);
    w.Var(0);
    w.U8(0x90);
    w.U8(6);
    w.Var(0);
    w.U8(3);
    w.U8(255);
    Reader meta{w.bytes};
    std::vector<ActorField> result;
    EXPECT_TRUE(modern->ReadMetadata(meta, {"minecraft:player", true, true}, result))
        << "metadata conversion";
    ASSERT_EQ(result.size(), 2);
    EXPECT_EQ(result[0].integer, Gliding) << "elytra flag preserved independently of active hand";
    EXPECT_FALSE(result[0].sent & UsingItem);
    EXPECT_EQ(result[1].kind, ActorFieldKind::ActiveHand) << "offhand active flag";
    EXPECT_EQ(result[1].integer, 3);

    w = {};
    w.U8(0);
    w.U8(0x18);
    w.U8(12);
    w.U8(0xff);
    w.U8(127);
    Reader pig{w.bytes};
    EXPECT_TRUE(legacy->ReadMetadata(pig, {"minecraft:pig", false, true}, result))
        << "1.8.9 item use is a flag and a baby has a negative age";
    ASSERT_EQ(result.size(), 2);
    EXPECT_EQ(result[0].integer, (Sprinting | UsingItem));
    EXPECT_EQ(result[1].kind, ActorFieldKind::Baby);
    EXPECT_EQ(result[1].integer, 1);
}

TEST(JavaVersionSession, Interactions1122) {
    auto interaction = v1122::InteractEntity(300, v1122::Hand::Off);
    EXPECT_EQ(interaction.id, v1122::Serverbound::UseEntity) << "offhand entity interaction";
    EXPECT_EQ(interaction.body.bytes, Bytes({0xac, 0x02, 0, 1}));
    interaction = v1122::InteractEntity(7, v1122::Hand::Off, std::array<float, 3>{1, 2, 3});
    Reader at{interaction.body.bytes};
    EXPECT_EQ(at.Var(), 7) << "interact-at hand follows vector";
    EXPECT_EQ(at.Var(), 2);
    EXPECT_EQ(at.F32(), 1);
    EXPECT_EQ(at.F32(), 2);
    EXPECT_EQ(at.F32(), 3);
    EXPECT_EQ(at.Var(), 1);
    EXPECT_TRUE(v1122::Complete(at));
}

TEST(JavaVersionSession, LegacyCorrectionDropsFullTurns) {
    auto legacy = sessions::Create(Version::Release189);
    Writer w;
    sessions::Correction correction;

    w = {};
    w.Raw(Bytes(24));
    w.F32(450);
    w.F32(10);
    w.U8(0);
    Reader turned{w.bytes};
    EXPECT_TRUE(legacy->ReadCorrection(turned, {}, correction)) << "1.8.9 correction drops full turns";
    EXPECT_EQ(correction.pose.yaw, 90);
}

TEST(JavaVersionSession, SharedActions) {
    auto latest = sessions::Create(Version::Release1201);

    auto legacy = sessions::Create(Version::Release189);
    auto modern = sessions::Create(Version::Release1122);

    TestSharedActions(*legacy, *modern, *latest);
}
