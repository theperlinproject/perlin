#include "network/java/1.12.2/Java1122Wire.hpp"
#include "network/java/1.12.2/Java1122Chunks.hpp"
#include "network/java/JavaWire.hpp"
#include <cstdlib>
#include <iostream>

using namespace perlin::java;
namespace v = perlin::java::v1122;
static unsigned checks = 0;
static void Check(bool condition, const char* text) {
    ++checks;
    if (!condition) {
        std::cerr << "FAIL: " << text << '\n';
        std::exit(1);
    }
}

static Writer ColumnFixture(unsigned bits, bool sky, bool full) {
    Writer data;
    data.U8(bits);
    const bool local = bits <= 8;
    const unsigned count = local ? 1u << bits : 0;
    data.Var(count);
    for (unsigned i = 0; i < count; ++i)
        data.Var(i * 3);
    std::vector<uint64_t> words(bits * 64, 0);
    for (unsigned i = 0; i < 4096; ++i) {
        uint64_t value = (i * 73 + 7) & ((1u << bits) - 1);
        const unsigned start = i * bits, shift = start % 64;
        words[start / 64] |= value << shift;
        if (shift + bits > 64)
            words[start / 64 + 1] |= value >> (64 - shift);
    }
    data.Var(words.size());
    for (auto word : words)
        data.U64(word);
    for (unsigned i = 0; i < 2048; ++i)
        data.U8(0x31);
    if (sky)
        for (unsigned i = 0; i < 2048; ++i)
            data.U8(0xfa);
    if (full)
        for (unsigned i = 0; i < 256; ++i)
            data.U8(i);
    Writer packet;
    packet.U32(-123);
    packet.U32(456);
    packet.U8(full);
    packet.Var(1 << 5);
    packet.Array(data.bytes);
    packet.Var(1);
    packet.U8(10); // empty compound NBT
    packet.U16(0);
    packet.U8(0);
    return packet;
}
int main() {
    Check(kVersion189.stable && !kVersion1122.stable, "1.12.2 remains experimental");
    Check(RegisteredPlay(Version::Release1122, 79, true) && !RegisteredPlay(Version::Release1122, 80, true),
          "80 clientbound registrations");
    Check(RegisteredPlay(Version::Release1122, 32, false) && !RegisteredPlay(Version::Release1122, 33, false),
          "33 serverbound registrations");
    Writer handshake;
    handshake.Var(340);
    handshake.String("localhost");
    handshake.U16(25565);
    handshake.Var(2);
    Check(ValidateHandshake(0, handshake.bytes, Version::Release1122), "protocol 340 handshake");
    Check(!ValidateHandshake(0, handshake.bytes), "1.8.9 must reject protocol 340");
    Writer join;
    join.U32(123);
    join.U8(1);
    join.U32(-1);
    join.U8(2);
    join.U8(20);
    join.String("default");
    join.U8(0);
    Reader j{join.bytes};
    v::JoinGame game;
    Check(v::ReadJoinGame(j, game) && game.dimension == -1 && game.mode == 1 && game.entity == 123,
          "join dimension is signed int32");
    Writer t;
    t.F64(1.0);
    t.F64(42.0);
    t.F64(-2.0);
    t.F32(10);
    t.F32(30);
    t.U8(1 | 4 | 8);
    t.Var(300);
    Reader tr{t.bytes};
    v::Teleport teleport;
    PositionLook previous{{10, 64, 20}, 90, 0};
    Check(v::ReadTeleport(tr, previous, teleport) && teleport.id == 300 &&
              teleport.pose.position == std::array<double, 3>{11, 42, 18} && teleport.pose.yaw == 100,
          "relative position/look and teleport id");
    std::array<double, 3> velocity{1, 2, 3};
    v::ApplyTeleportVelocity(teleport, velocity);
    Check(velocity == std::array<double, 3>{1, 0, 3}, "only absolute axes reset velocity");
    auto replies = v::TeleportReplies(teleport);
    Check(replies[0].id == v::Serverbound::TeleportConfirm && replies[0].body.bytes == Bytes({0xac, 2}),
          "teleport confirmation body");
    Check(replies[1].id == v::Serverbound::PositionLook && replies[1].body.bytes.size() == 33 &&
              replies[1].body.bytes.back() == 0,
          "teleport position reply");
    for (auto& reply : replies)
        Check(v::ValidateServerbound(static_cast<uint32_t>(reply.id), reply.body.bytes),
              "valid teleport reply");
    for (size_t n = 0; n < t.bytes.size(); ++n) {
        Reader shortPacket{std::span(t.bytes).first(n)};
        Check(!v::ReadTeleport(shortPacket, previous, teleport), "truncated teleport rejected");
    }
    v::MovementEncoder encoder;
    encoder.Reset(previous, true);
    for (unsigned i = 0; i < 19; ++i)
        Check(!encoder.Encode(previous, true), "stationary ground unchanged does not transmit");
    Check(encoder.Encode(previous, true)->id == v::Serverbound::Position, "position refresh exactly tick 20");
    Check(encoder.Encode(previous, false)->id == v::Serverbound::Ground, "ground change sends ground-only");
    previous.yaw += 1;
    Check(encoder.Encode(previous, false)->id == v::Serverbound::Look, "rotation-only packet");
    previous.position[0] += .1;
    previous.pitch += 1;
    Check(encoder.Encode(previous, true)->id == v::Serverbound::PositionLook, "move and look packet");
    Writer keep;
    keep.U64(0xabcdef0123456789ull);
    Reader kr{keep.bytes};
    auto k = v::KeepAliveReply(kr);
    Check(k && k->id == v::Serverbound::KeepAlive && k->body.bytes == keep.bytes,
          "64-bit keepalive echoes all bits");
    Writer vel;
    vel.Var(3);
    vel.U16(-8000);
    vel.U16(4000);
    vel.U16(0);
    Reader vr{vel.bytes};
    v::VelocityUpdate update;
    Check(v::ReadVelocity(vr, update) && update.velocity == std::array<double, 3>{-1, .5, 0},
          "signed velocity units");
    auto place = v::BlockPlace(-7, 63, 12, 1, v::Hand::Off, .25f, .5f, .75f);
    Check(v::ValidateServerbound(static_cast<uint32_t>(place.id), place.body.bytes),
          "offhand block placement with float cursors");
    Check(v::ValidateServerbound(0x20, v::HandPacket(v::Serverbound::UseItem, v::Hand::Off).body.bytes),
          "offhand use item");
    Check(!v::ValidateServerbound(0x20, Bytes{2}), "invalid hand rejected");
    const auto paddles = v::BoatPaddles(true, false);
    Check(paddles.body.bytes == Bytes({1, 0}) && v::ValidateServerbound(0x11, paddles.body.bytes),
          "boat paddle packet");
    const auto craft = v::RequestRecipe(3, 300, true);
    Check(craft.body.bytes == Bytes({3, 0xac, 2, 1}) && v::ValidateServerbound(0x12, craft.body.bytes),
          "craft recipe packet");
    const auto shown = v::RecipeShown(300);
    Check(shown.body.bytes == Bytes({0, 0, 0, 1, 44}) && v::ValidateServerbound(0x17, shown.body.bytes),
          "recipe shown uses fixed int");
    Check(v::ValidateServerbound(0x17, v::RecipeSettings(true, false).body.bytes), "recipe settings");
    Check(v::ValidateServerbound(0x19, v::SelectAdvancement(std::string("minecraft:story/root")).body.bytes),
          "select advancement tab");
    Check(v::SelectAdvancement(std::nullopt).body.bytes == Bytes({1}) &&
              v::ValidateServerbound(0x19, Bytes{1}),
          "close advancement tab");
    Check(!v::ValidateServerbound(0x11, Bytes{2, 0}) && !v::ValidateServerbound(0x17, Bytes{1, 1, 2}) &&
              !v::ValidateServerbound(0x19, Bytes{2}),
          "invalid native actions rejected");
    Writer plugin;
    plugin.String("FML|HS");
    plugin.U8(0);
    Reader pr{plugin.bytes};
    std::string channel;
    Bytes payload;
    Check(v::ReadPluginMessage(pr, channel, payload) && v::ForgeChannel(channel),
          "Forge handshake channel detection");
    Check(!v::ValidateServerbound(0x09, plugin.bytes), "no fake Forge handshake");
    for (unsigned bits : {4, 5, 6, 7, 8, 13, 14, 15, 16}) {
        for (bool sky : {false, true}) {
            const unsigned global = std::max(bits, 13u);
            const auto packet = ColumnFixture(bits, sky, true);
            Reader in{packet.bytes};
            const auto decoded = v::ReadColumn(in, sky, global);
            Check(decoded && decoded->x == -123 && decoded->z == 456 && decoded->mask == 32 &&
                      decoded->sections.size() == 1 && decoded->sections[0].y == 5,
                  "chunk header and section order");
            Check(decoded->biomes[255] == 255 && decoded->blockEntities.size() == 1,
                  "biomes and block entities");
            for (unsigned i = 0; i < 4096; ++i) {
                const unsigned value = (i * 73 + 7) & ((1u << bits) - 1);
                Check(decoded->sections[0].states[i] == value * (bits <= 8 ? 3u : 1u),
                      "packed index across long boundaries");
                Check(decoded->sections[0].lighting[i] == (i % 2 ? (sky ? 0xf3 : 3) : (sky ? 0xa1 : 1)),
                      "light nibble order");
            }
            Reader shortPacket{std::span(packet.bytes).first(packet.bytes.size() - 1)};
            Check(!v::ReadColumn(shortPacket, sky, global), "truncated NBT rejected");
            if (bits > 13) {
                Reader vanilla{packet.bytes};
                Check(!v::ReadColumn(vanilla, sky), "unnegotiated Forge registry rejected");
            }
        }
    }
    std::cout << "java1122_wire_selftest: " << checks << " checks passed\n";
}
