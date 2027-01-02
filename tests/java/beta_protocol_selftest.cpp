#include "network/java/BetaProtocol.hpp"
#include "network/java/JavaTarget.hpp"
#include <gtest/gtest.h>

using namespace perlin::java;

static beta::Packet DecodeOne(const Writer& wire, int dimension = 0) {
    const std::span<const uint8_t> bytes(wire.bytes);
    for (size_t i = 0; i < bytes.size(); ++i) {
        Reader partial{bytes.first(i)};
        const auto packet = beta::Read(partial, dimension);
        EXPECT_TRUE(!partial.ok && packet.error.empty());
    }
    Reader r{bytes};
    auto packet = beta::Read(r, dimension);
    EXPECT_TRUE(r.ok && !r.Remaining() && packet.error.empty());
    return packet;
}

TEST(BetaProtocol, PartialPacketsAndChunks) {
    ASSERT_TRUE(Target("test", TargetProtocol::Beta173) == "beta://test");
    ASSERT_TRUE(ProtocolForTarget("beta://test") == TargetProtocol::Beta173);
    ASSERT_TRUE(beta::Handshake("A") == Bytes({2, 0, 1, 0, 65}));
    ASSERT_TRUE(beta::Login("A") == Bytes({1, 0, 0, 0, 14, 0, 1, 0, 65, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
    ASSERT_TRUE(DecodeOne(Writer{beta::Handshake("-")}).handshake);
    Writer login;
    login.U8(1);
    login.U32(153);
    beta::Text(login, "");
    login.U64(42);
    login.U8(255);
    auto joined = DecodeOne(login);
    ASSERT_TRUE(joined.join && joined.player == 153 && joined.dimension == -1 && joined.seed == 42);
    for (int kind : {10, 11, 12, 70, 71}) {
        Writer object;
        object.U8(23);
        object.U32(44);
        object.U8(kind);
        object.U64(0);
        object.U32(0);
        object.U32(0);
        const auto decoded = DecodeOne(object);
        Reader actor{decoded.out.bytes};
        ASSERT_TRUE(actor.Var() == 44 && actor.U8() == (kind < 70 ? 10 : 70));
        actor.Raw(14);
        ASSERT_TRUE(actor.U32() == uint32_t(kind < 70 ? kind - 10 : kind - 70 + 12));
        ASSERT_TRUE(actor.Remaining() == (kind == 10 ? 0 : 6));
    }
    Writer sheep{{40, 0, 0, 0, 77, 16, 19, 127}};
    ASSERT_TRUE(DecodeOne(sheep).out.bytes == Bytes({77, 16, 19, 127}));
    Writer painting;
    painting.U8(25);
    painting.U32(919);
    beta::Text(painting, "Kebab");
    painting.U32(-18);
    painting.U32(64);
    painting.U32(27);
    painting.U32(3);
    const auto art = DecodeOne(painting);
    Reader picture{art.out.bytes};
    ASSERT_TRUE(art.id == 0x10 && picture.Var() == 919 && picture.String() == "Kebab");
    int x, y, z;
    picture.Position(x, y, z);
    ASSERT_TRUE(x == -18 && y == 64 && z == 27 && picture.U8() == 3 && !picture.Remaining());
    Writer bed;
    bed.U8(17);
    bed.U32(300);
    bed.U8(0);
    bed.U32(-17);
    bed.U8(75);
    bed.U32(32);
    ASSERT_TRUE(DecodeOne(bed).id == 0x0a);
    Writer wake;
    wake.U8(18);
    wake.U32(300);
    wake.U8(3);
    ASSERT_TRUE(DecodeOne(wake).out.bytes.back() == 2);
    Writer event;
    event.U8(61);
    event.U32(1000);
    event.U32(-17);
    event.U8(75);
    event.U32(32);
    event.U32(0);
    ASSERT_TRUE(DecodeOne(event).id == 0x28);
    event.bytes.front() = 71;
    ASSERT_TRUE(DecodeOne(event).id == 0x2c);
    Writer note;
    note.U8(54);
    note.U32(-2);
    note.U16(66);
    note.U32(19);
    note.U8(4);
    note.U8(12);
    auto action = DecodeOne(note);
    Reader block{action.out.bytes};
    block.Position(x, y, z);
    ASSERT_TRUE(action.id == 0x24 && x == -2 && y == 66 && z == 19);
    ASSERT_TRUE(block.U8() == 4 && block.U8() == 12 && block.Var() == 0 && !block.Remaining());
    Writer strip{{131, 1, 102, 0, 7, 5, 0, 15, 126, 33, 45}};
    auto map = DecodeOne(strip);
    ASSERT_TRUE(map.id == 0x34 && map.out.bytes == Bytes({7, 3, 0, 1, 2, 15, 126, 2, 33, 45}));
    strip.bytes[8] = 127;
    ASSERT_TRUE(DecodeOne(strip).id == -1);
    Writer markers{{131, 1, 102, 0, 7, 4, 1, 24, 22, 11}};
    ASSERT_TRUE(DecodeOne(markers).out.bytes == Bytes({7, 3, 1, 24, 22, 11, 0}));
    Writer chat;
    chat.U8(3);
    beta::Text(chat, "雪 🌲");
    auto message = DecodeOne(chat);
    Reader text{message.out.bytes};
    ASSERT_TRUE(text.String() == "\"雪 🌲\"");
    Writer movement;
    movement.F64(-12);
    movement.F64(64);
    movement.F64(72);
    movement.U8(1);
    auto move = beta::Encode(4, movement.bytes, 153);
    Reader pose{move};
    ASSERT_TRUE(pose.U8() == 11 && pose.F64() == -12 && pose.F64() == 64);
    ASSERT_TRUE(pose.F64() == 65.62 && pose.F64() == 72 && pose.U8() == 1 && !pose.Remaining());

    constexpr int count = 32768, src = (3 * 16 + 2) * 128 + 65, dst = (65 * 16 + 2) * 16 + 3;
    Bytes raw(count * 5 / 2);
    raw[src] = 35;
    raw[count + src / 2] = 0xb0;
    raw[count * 3 / 2 + src / 2] = 0xc0;
    raw[count * 2 + src / 2] = 0xf0;
    unsigned long size = compressBound(raw.size());
    Bytes compressed(size);
    const int status = compress(compressed.data(), &size, raw.data(), raw.size());
    ASSERT_TRUE(status == Z_OK);
    compressed.resize(size);
    Writer chunk;
    chunk.U8(51);
    chunk.U32(-16);
    chunk.U16(0);
    chunk.U32(32);
    chunk.U8(15);
    chunk.U8(127);
    chunk.U8(15);
    chunk.U32(size);
    chunk.Raw(compressed);
    for (int dimension : {0, -1}) {
        auto packet = DecodeOne(chunk, dimension);
        Reader column{packet.out.bytes};
        ASSERT_TRUE(packet.id == 33 && int32_t(column.U32()) == -1 && column.U32() == 2);
        ASSERT_TRUE(column.U8() == 1 && column.U16() == 255);
        auto data = column.Array();
        ASSERT_TRUE(data.size() == (dimension ? 81920 : 98304) + 256);
        ASSERT_TRUE(data[2 * dst] == 0x3b && data[2 * dst + 1] == 2);
        ASSERT_TRUE(data[2 * count + dst / 2] == 0xc0);
        if (!dimension)
            ASSERT_TRUE(data[5 * count / 2 + dst / 2] == 0xf0);
    }
    const perlin::server::beta::BetaClimate climate(82);
    Reader seeded{chunk.bytes};
    const auto translated = beta::Read(seeded, 0, &climate);
    Reader body{translated.out.bytes};
    body.Raw(11);
    const auto biomes = body.Array().last(256);
    for (int i = 0; i < 256; ++i)
        ASSERT_TRUE(biomes[i] == climate.ClimateAtPoint(-16 + i % 16, 32 + i / 16).biome);
    chunk.bytes[11] = 16;
    Reader invalid{chunk.bytes};
    ASSERT_TRUE(!beta::Read(invalid, 0).error.empty());
}
