#include "client/systems/multiplayer/java/1.8.9/Session.hpp"
#include "client/systems/multiplayer/java/1.12.2/Session.hpp"
#include "client/systems/multiplayer/java/1.20.1/Session.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include <cstdlib>
#include <iostream>
using namespace perlin::java;
namespace sessions = perlin::java::session;
unsigned checks = 0;
void Check(bool value, const char* msg) {
    ++checks;
    if (!value) {
        std::cerr << "FAIL: " << msg << '\n';
        std::exit(1);
    }
}
int main() {
    auto latest = sessions::Create(Version::Release1201);
    Check(latest && latest->Protocol() == Version::Release1201, "1.20.1 session");
    Check(RegisteredPlay(Version::Release1201, 110, true) && !RegisteredPlay(Version::Release1201, 111, true),
          "1.20.1 clientbound registration count");
    Check(RegisteredPlay(Version::Release1201, 50, false) && !RegisteredPlay(Version::Release1201, 51, false),
          "1.20.1 serverbound registration count");

    Writer button;
    button.U8(7);
    button.U8(2);
    const auto menu = latest->EncodeShared(0x11, button);
    Check(menu && menu->id == 0x0a && menu->body.bytes == Bytes{7, 2}, "1.20.1 menu button");

    const auto edit = sessions::v1201::EncodeBookEdit(2, {"A", ""}, std::nullopt);
    Check(edit.id == 0x0e && edit.body.bytes == Bytes{2, 2, 1, 'A', 0, 0}, "1.20.1 edit without title");

    const auto publish = sessions::v1201::EncodeBookEdit(8, {"B"}, "T");
    Check(publish.id == 0x0e && publish.body.bytes == Bytes{8, 1, 1, 'B', 1, 1, 'T'},
          "1.20.1 signing includes title");

    const auto sign = sessions::v1201::EncodeSignEdit(0, 0, 0, false, "A\nB");
    Check(sign && sign->id == 0x2e &&
              sign->body.bytes == Bytes{0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 'A', 1, 'B', 0, 0},
          "1.20.1 back of sign pads missing lines");
    Check(!sessions::v1201::EncodeSignEdit(0, 0, 0, true, std::string(385, 'x')),
          "1.20.1 rejects an oversized sign line before sending");

    Writer glide;
    glide.Var(150);
    glide.Var(8);
    glide.Var(0);
    const auto startGliding = latest->EncodeShared(0x0b, glide);
    Check(startGliding && startGliding->id == 0x1e && startGliding->body.bytes == Bytes{0x96, 1, 8, 0},
          "1.20.1 fall flying uses the shared player command");

    auto legacy = sessions::Create(Version::Release189);
    auto modern = sessions::Create(Version::Release1122);
    Check(dynamic_cast<sessions::v189::Session*>(legacy.get()) != nullptr, "1.8.9 factory");
    Check(dynamic_cast<sessions::v1122::Session*>(modern.get()) != nullptr, "1.12.2 factory");
    Check(!sessions::Create(static_cast<Version>(999)), "unsupported protocol");
    Check(legacy->Protocol() == Version::Release189 && modern->Protocol() == Version::Release1122,
          "versions");
    Check(legacy->IncomingHandler(0x08) == 0x08 && modern->IncomingHandler(0x2f) == 0x08, "teleport routing");
    Check(!legacy->EncodeShared(999, {}) && !modern->EncodeShared(999, {}), "unregistered outgoing packets");
    Check(!legacy->Transport() && !modern->Transport(), "connection not constructed before open");
    const auto legacyInteract = legacy->EncodeInteract(150, true, std::nullopt);
    const auto modernInteract = modern->EncodeInteract(150, true, std::nullopt);
    Check(legacyInteract.id == 0x02 && legacyInteract.body.bytes == Bytes{0x96, 1, 0},
          "legacy interaction omits hand");
    Check(modernInteract.id == 0x0a && modernInteract.body.bytes == Bytes{0x96, 1, 0, 1},
          "modern offhand interaction");
    const std::array<float, 3> point{0.5f, 0, 1};
    const auto legacyAt = legacy->EncodeInteract(42, false, point);
    const auto modernAt = modern->EncodeInteract(42, false, point);
    Bytes coordinates{42, 2, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0x3f, 0x80, 0, 0};
    Check(legacyAt.body.bytes == coordinates, "legacy hit coordinates");
    coordinates.push_back(0);
    Check(modernAt.body.bytes == coordinates, "modern hand follows hit coordinates");
    const auto legacySwing = legacy->EncodeSwing(true);
    const auto modernSwing = modern->EncodeSwing(true);
    Check(legacySwing.id == 0x0a && legacySwing.body.bytes.empty(), "legacy swing has no body");
    Check(modernSwing.id == 0x1d && modernSwing.body.bytes == Bytes{1}, "modern swing uses offhand");
    const auto latestInteract = latest->EncodeInteract(150, true, std::nullopt, true);
    Check(latestInteract.id == 0x10 && latestInteract.body.bytes == Bytes{0x96, 1, 0, 1, 1},
          "1.20.1 offhand interaction includes sneaking");
    const auto latestAt = latest->EncodeInteract(42, false, point, false);
    coordinates.push_back(0);
    Check(latestAt.id == 0x10 && latestAt.body.bytes == coordinates,
          "1.20.1 hand and sneaking follow hit coordinates");
    const auto latestMain = latest->EncodeSwing(false);
    const auto latestOff = latest->EncodeSwing(true);
    Check(latestMain.id == 0x2f && latestMain.body.bytes == Bytes{0} && latestOff.id == 0x2f &&
              latestOff.body.bytes == Bytes{1},
          "1.20.1 swing distinguishes hands");

    const auto legacyAir = sessions::v189::EncodeUse(std::nullopt, {});
    const auto modernAir = sessions::v1122::EncodeUse(std::nullopt, true);
    Bytes air(11, 0xff);
    air.insert(air.end(), 3, 0);
    Check(legacyAir.id == 8 && legacyAir.body.bytes == air,
          "legacy air use includes sentinel and empty slot");
    Check(modernAir.id == 0x20 && modernAir.body.bytes == Bytes{1}, "modern air use has only the hand");
    const sessions::BlockHit hit{0, 0, 0, 3, point};
    const sessions::BlockHit belowZero{-1, -64, 1, 3, point};
    const auto latestBlock = sessions::v1201::EncodeUse(belowZero, true, 150);
    const Bytes placement{1, 0xff, 0xff, 0xff, 0xc0, 0,    0,    0x1f, 0xc0, 3, 0x3f, 0, 0,
                          0, 0,    0,    0,    0,    0x3f, 0x80, 0,    0,    0, 0x96, 1};
    Check(latestBlock.id == 0x31 && latestBlock.body.bytes == placement,
          "1.20.1 offhand placement below zero with a two-byte sequence");

    const auto legacyBlock = sessions::v189::EncodeUse(hit, Slot{5, 1, 2, {}});
    const auto modernBlock = sessions::v1122::EncodeUse(hit, true);
    Check(legacyBlock.id == 8 &&
              legacyBlock.body.bytes == Bytes{0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 5, 1, 0, 2, 0, 8, 0, 16},
          "legacy placement includes item and fractional bytes");
    Check(modernBlock.id == 0x1f && modernBlock.body.bytes == Bytes{0, 0, 0, 0, 0, 0, 0, 0,    3,    1, 0x3f,
                                                                    0, 0, 0, 0, 0, 0, 0, 0x3f, 0x80, 0, 0},
          "modern placement includes hand and floats");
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
    Check(latest->ReadCorrection(correctionInput, {}, latestCorrection) &&
              latest->EmitCorrection(latestCorrection, emit),
          "1.20.1 correction");
    Check(packets.size() == 2 && packets[0].id == 0 && packets[0].body.bytes == Bytes{0xad, 0x02} &&
              packets[1].id == 0x15 && packets[1].body.bytes == Bytes(33),
          "1.20.1 confirmation and pose");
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
    Check(latest->ReadCorrection(relativeInput, previous, latestCorrection) &&
              latestCorrection.pose.yaw == 440 && latestCorrection.pose.pitch == 5,
          "1.20.1 relative correction retains full turns");

    Check(!latest->EmitMovement(previous, true, fail, emitted) && latest->ReportedYaw() == 0,
          "1.20.1 failed send preserves the previous pose");
    Check(latest->EmitMovement(previous, true, emit, emitted) && emitted && packets.back().id == 0x16,
          "1.20.1 rotation retry");
    packets.clear();

    PositionLook pose{};
    for (int i = 0; i < 20; ++i)
        Check(legacy->EmitMovement(pose, false, emit, emitted) && emitted && packets.back().id == 3,
              "legacy tick ground packet");
    Check(legacy->EmitMovement(pose, false, emit, emitted) && packets.back().id == 4,
          "legacy position refresh");
    packets.clear();
    for (int i = 0; i < 19; ++i)
        Check(modern->EmitMovement(pose, false, emit, emitted) && !emitted, "modern stationary suppression");
    Check(packets.empty(), "no stationary packets");
    Check(!modern->EmitMovement(pose, false, fail, emitted) && !emitted, "failed modern refresh");
    Check(modern->EmitMovement(pose, false, emit, emitted) && emitted && packets.back().id == 0x0d,
          "retry refresh without lost history");
    pose.yaw = 45;
    Check(!modern->EmitMovement(pose, false, fail, emitted) && modern->ReportedYaw() == 0, "rollback yaw");
    Check(modern->EmitMovement(pose, false, emit, emitted) && modern->ReportedYaw() == 45 &&
              packets.back().id == 0x0f,
          "modern look");
    Check(legacy->ReportedYaw() == 0, "independent version history");
    modern->ResetMovement();
    Check(modern->ReportedYaw() == 0, "reset movement state");
    Writer w;
    for (double n : {1., 64., -2.})
        w.F64(n);
    w.F32(90);
    w.F32(10);
    w.U8(0);
    Reader r{w.bytes};
    sessions::Correction correction;
    Check(legacy->ReadCorrection(r, {}, correction) && correction.pose.position[1] == 64,
          "legacy correction");
    packets.clear();
    Check(legacy->EmitCorrection(correction, emit) && packets.size() == 1 && packets[0].id == 6,
          "legacy correction reply");
    w.Var(17);
    Reader modernRead{w.bytes};
    Check(modern->ReadCorrection(modernRead, {}, correction) && correction.confirmation == 17,
          "modern correction");
    packets.clear();
    Check(modern->EmitCorrection(correction, emit) && packets.size() == 2 && packets[0].id == 0 &&
              packets[0].body.bytes == Bytes{17} && packets[1].id == 0x0e,
          "modern confirm before move");
    w = {};
    w.U8(0);
    w.Var(0);
    w.U8(0x90);
    w.U8(6);
    w.Var(0);
    w.U8(3);
    w.U8(255);
    Reader meta{w.bytes};
    std::vector<Metadata> result;
    Check(modern->ReadMetadata(meta, "minecraft:player", true, true, result) && result.size() == 2,
          "metadata conversion");
    Check((result[0].integer & 0x80) && !(result[0].integer & 0x10),
          "elytra flag preserved independently of active hand");
    Check(result[1].index == v1122::kActiveHandMetadata && result[1].integer == 3, "offhand active flag");
    auto interaction = v1122::InteractEntity(300, v1122::Hand::Off);
    Check(interaction.id == v1122::Serverbound::UseEntity &&
              interaction.body.bytes == Bytes({0xac, 0x02, 0, 1}),
          "offhand entity interaction");
    interaction = v1122::InteractEntity(7, v1122::Hand::Off, std::array<float, 3>{1, 2, 3});
    Reader at{interaction.body.bytes};
    Check(at.Var() == 7 && at.Var() == 2 && at.F32() == 1 && at.F32() == 2 && at.F32() == 3 &&
              at.Var() == 1 && v1122::Complete(at),
          "interact-at hand follows vector");
    std::cout << "java_version_session_selftest: " << checks << " checks passed\n";
}
