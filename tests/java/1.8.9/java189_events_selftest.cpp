#include "network/java/JavaWorldEvents.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "client/systems/blocks/BlockEntities.hpp"
#include <gtest/gtest.h>
#include <cmath>
#include <limits>
using namespace perlin::java;

namespace {
    Writer Particle(uint32_t id, uint32_t count) {
        Writer p;
        p.U32(id);
        p.U8(1);
        p.F32(-32.25f);
        p.F32(64);
        p.F32(32.75f);
        p.F32(.25f);
        p.F32(.5f);
        p.F32(.75f);
        p.F32(.1f);
        p.U32(count);
        return p;
    }
}
TEST(JavaEvents, EntityStatus) {
    for (unsigned status = 0; status < 256; ++status) {
        Writer packet;
        packet.U32(0xfe123456);
        packet.U8(static_cast<uint8_t>(status));
        EntityStatus event;
        Reader input{packet.bytes};
        EXPECT_TRUE(ReadEntityStatus(input, event)) << "entity status fixed-width fields";
        EXPECT_EQ(event.entity, 0xfe123456);
        EXPECT_EQ(event.status, status);
        const auto sound = PlayerStatusSound(event.status);
        EXPECT_EQ(sound, (status == 2   ? "game.player.hurt"
                          : status == 3 ? "game.player.die"
                                        : ""))
            << "only confirmed player hurt/death has audio";
        packet.bytes.push_back(0);
        Reader extra{packet.bytes};
        EXPECT_FALSE(ReadEntityStatus(extra, event)) << "entity status rejects extra bytes";
        packet.bytes.resize(4);
        Reader shortPacket{packet.bytes};
        EXPECT_FALSE(ReadEntityStatus(shortPacket, event)) << "entity status rejects truncation";
    }
}

TEST(JavaEvents, DamagePitch) {
    EXPECT_NEAR(LivingDamagePitch(0, 1), .8f, 1e-6f) << "vanilla damage pitch range";
    EXPECT_NEAR(LivingDamagePitch(1, 0), 1.2f, 1e-6f);
    EXPECT_EQ(LivingDamagePitch(.5f, .5f), 1.f);
}

TEST(JavaEvents, BreakAnimation) {
    Writer w;
    w.Var(245);
    w.Position(-1024, 255, 4096);
    w.U8(7);
    Reader r{w.bytes};
    BlockBreakAnimation a;
    EXPECT_TRUE(ReadBreakAnimation(r, a)) << "break animation fields";
    EXPECT_EQ(a.entity, 245);
    EXPECT_EQ(a.x, -1024);
    EXPECT_EQ(a.y, 255);
    EXPECT_EQ(a.z, 4096);
    EXPECT_EQ(a.stage, 7);
    EXPECT_FALSE(a.Clear());
    w.bytes.back() = 255;
    Reader clear{w.bytes};
    EXPECT_TRUE(ReadBreakAnimation(clear, a));
    EXPECT_TRUE(a.Clear());
    w.bytes.pop_back();
    Reader truncated{w.bytes};
    EXPECT_FALSE(ReadBreakAnimation(truncated, a));
}

TEST(JavaEvents, NamedSounds) {
    Writer s;
    s.String("random.bow");
    s.U32(static_cast<uint32_t>(-85));
    s.U32(512);
    s.U32(20);
    s.F32(.75f);
    s.U8(63);
    Reader sound{s.bytes};
    NamedSound n;
    EXPECT_TRUE(ReadNamedSound(sound, n)) << "sound coordinates volume and pitch";
    EXPECT_EQ(n.name, "random.bow");
    EXPECT_EQ(n.x, -10.625);
    EXPECT_EQ(n.y, 64);
    EXPECT_EQ(n.z, 2.5);
    EXPECT_EQ(n.volume, .75f);
    EXPECT_EQ(n.pitch, 1.f);
    s.bytes.pop_back();
    Reader bad{s.bytes};
    EXPECT_FALSE(ReadNamedSound(bad, n)) << "truncated sound";
    Writer invalid;
    invalid.String("random.bow");
    invalid.U32(0);
    invalid.U32(0);
    invalid.U32(0);
    invalid.F32(std::numeric_limits<float>::infinity());
    invalid.U8(63);
    Reader wrong{invalid.bytes};
    EXPECT_TRUE(ReadNamedSound(wrong, n)) << "S29 accepts any float volume";
    EXPECT_TRUE(std::isinf(n.volume));
}

TEST(JavaEvents, BlockActions) {
    for (auto block : {54u, 130u, 146u, 219u, 234u, 25u}) {
        Writer b;
        b.Position(-30, 64, -17);
        b.U8(1);
        b.U8(4);
        b.Var(block);
        Reader br{b.bytes};
        BlockAction action;
        EXPECT_TRUE(ReadBlockAction(br, action)) << "block action fields";
        EXPECT_EQ(action.x, -30);
        EXPECT_EQ(action.z, -17);
        EXPECT_EQ(action.y, 64);
        EXPECT_EQ(action.action, 1);
        EXPECT_EQ(action.value, 4);
        EXPECT_EQ(action.block, block);
        EXPECT_EQ(action.ChestLid(), (block != 25)) << "chest action block filtering";
        b.bytes.pop_back();
        Reader shortBlock{b.bytes};
        EXPECT_FALSE(ReadBlockAction(shortBlock, action)) << "truncated block action";
    }
}

TEST(JavaEvents, WorldEffects) {
    Writer ev;
    ev.U32(2001);
    ev.Position(-17, 20, -16);
    ev.U32(35u | (14u << 12));
    ev.U8(0);
    Reader er{ev.bytes};
    WorldEffect effect;
    EXPECT_TRUE(ReadWorldEffect(er, effect)) << "block break effect state packing";
    EXPECT_EQ(effect.id, 2001);
    EXPECT_EQ(effect.x, -17);
    EXPECT_EQ(effect.z, -16);
    EXPECT_EQ(effect.y, 20);
    EXPECT_EQ(effect.BreakState(), (35 * 16 + 14));
    EXPECT_FALSE(effect.global);
    ev.bytes.back() = 1;
    Reader glob{ev.bytes};
    EXPECT_TRUE(ReadWorldEffect(glob, effect)) << "global effect flag";
    EXPECT_TRUE(effect.global);
}

TEST(JavaEvents, ParticleBursts) {
    for (uint32_t id = 0; id <= 41; ++id) {
        auto p = Particle(id, 0);
        if (id == 36) {
            p.Var(264);
            p.Var(2);
        } else if (id == 37 || id == 38)
            p.Var(35 | (14 << 12));
        Reader pr{p.bytes};
        ParticleBurst burst;
        EXPECT_TRUE(ReadParticleBurst(pr, burst)) << "particle packet layout";
        EXPECT_EQ(burst.id, id);
        EXPECT_TRUE(burst.longDistance);
        EXPECT_EQ(burst.position[0], -32.25f);
        EXPECT_EQ(burst.offset[2], .75f);
        EXPECT_EQ(burst.speed, .1f);
        EXPECT_EQ(burst.SpawnCount(), 1);
        if (id == 36) {
            EXPECT_EQ(burst.extra[0], 264) << "item particle arguments";
            EXPECT_EQ(burst.extra[1], 2);
        }
        if (id == 37 || id == 38) {
            EXPECT_TRUE(burst.IsBlock()) << "block particle argument";
            EXPECT_EQ(burst.BlockState(), 35 * 16 + 14);
        }
        p.bytes.pop_back();
        Reader truncatedParticle{p.bytes};
        EXPECT_FALSE(ReadParticleBurst(truncatedParticle, burst)) << "particle truncation";
    }
    auto huge = Particle(11, 100000);
    Reader hr{huge.bytes};
    ParticleBurst burst;
    EXPECT_TRUE(ReadParticleBurst(hr, burst)) << "bounded particle counts";
    EXPECT_EQ(burst.SpawnCount(), 1024);
    auto neg = Particle(11, 0xffffffffu);
    Reader nr{neg.bytes};
    EXPECT_TRUE(ReadParticleBurst(nr, burst)) << "negative count spawns nothing";
    EXPECT_EQ(burst.SpawnCount(), 0);
    auto nan = Particle(11, 1);
    nan.bytes[5] = 0x7f;
    nan.bytes[6] = 0xc0;
    nan.bytes[7] = 0;
    nan.bytes[8] = 0;
    Reader nanr{nan.bytes};
    EXPECT_TRUE(ReadParticleBurst(nanr, burst)) << "nonfinite particle position is decoded but not finite";
    EXPECT_FALSE(burst.Finite());
    auto unknown = Particle(42, 1);
    Reader ur{unknown.bytes};
    EXPECT_TRUE(ReadParticleBurst(ur, burst)) << "unknown particle id becomes barrier";
    EXPECT_EQ(burst.id, 35);
    EXPECT_FALSE(burst.ExtraCount());
}

TEST(JavaEvents, BlockActionsAcceptAnyHeight) {
    Writer hi;
    hi.Position(1, 300, 2);
    hi.U8(0);
    hi.U8(0);
    hi.Var(4096 + 54);
    Reader hr2{hi.bytes};
    BlockAction act;
    EXPECT_TRUE(ReadBlockAction(hr2, act)) << "block action id mask and no height limit";
    EXPECT_EQ(act.block, 54);
    EXPECT_EQ(act.y, 300);
}

TEST(JavaEvents, SignEditsEscapeLikeTheClient) {
    auto edit2 = SignEditPacket(0, 64, 0,
                                "a\"<b>\xc2\xa7"
                                "c");
    Reader er2{edit2->bytes};
    er2.U64();
    EXPECT_EQ(er2.String(), "\"a\\\"\\u003cb\\u003ec\"") << "vanilla Gson sign line encoding";
}

TEST(JavaEvents, PortalAxis) {
    EXPECT_EQ(LegacyProperties(90 * 16 + 1), (Properties{{"portal_axis", "x"}}));
    EXPECT_EQ(LegacyProperties(90 * 16 + 2), (Properties{{"portal_axis", "z"}}));
}

TEST(JavaEvents, SignAndBannerRotation) {
    EXPECT_EQ(LegacyProperties(63 * 16 + 13), (Properties{{"ground_sign_direction", "13"}}))
        << "standing sign rotation";
    EXPECT_EQ(LegacyProperties(176 * 16 + 7), (Properties{{"ground_sign_direction", "7"}}))
        << "standing banner rotation";
}

TEST(JavaEvents, SignsRoundTrip) {
    auto edit = SignEditPacket(-33, 65, 2, "Hello \"world\"\nline 2\n\nline 4");
    EXPECT_TRUE(bool(edit)) << "sign edit encoding";
    Reader sr{edit->bytes};
    SignUpdate sign;
    EXPECT_TRUE(ReadSignUpdate(sr, sign)) << "sign update decode";
    EXPECT_EQ(sign.x, -33);
    EXPECT_EQ(sign.y, 65);
    EXPECT_EQ(sign.z, 2);
    EXPECT_EQ(ChatText(sign.lines[0]), "Hello \"world\"") << "sign JSON round trip";
    EXPECT_EQ(ChatText(sign.lines[1]), "line 2");
    EXPECT_TRUE(ChatText(sign.lines[2]).empty());
    EXPECT_EQ(ChatText(sign.lines[3]), "line 4");
    auto shortSign = SignEditPacket(0, 0, 0, "one");
    Reader sh{shortSign->bytes};
    EXPECT_TRUE(ReadSignUpdate(sh, sign)) << "sign pads empty lines";
    EXPECT_TRUE(ChatText(sign.lines[3]).empty());
    EXPECT_FALSE(SignEditPacket(0, 256, 0, "a")) << "invalid sign edit limits";
    EXPECT_FALSE(SignEditPacket(0, 20, 0, std::string(385, 'x')));
    shortSign->bytes.pop_back();
    Reader tr{shortSign->bytes};
    EXPECT_FALSE(ReadSignUpdate(tr, sign)) << "truncated sign";
}

TEST(JavaEvents, LidsAndSignsFollowTheChunk) {
    perlin::BlockEntityStore store;
    auto tag = perlin::json::Value::MakeObject();
    tag.Set("id", perlin::json::Value("Sign"));
    tag.Set("Text", perlin::json::Value("hello\nworld"));
    store.Set(-33, 65, 2, tag);
    perlin::BlockEntity stored;
    EXPECT_TRUE(store.Get(-33, 65, 2, stored)) << "sign store integration";
    EXPECT_EQ(stored.front.text, "hello\nworld");
    store.SetLidOpen(-33, 65, 2, true);
    store.SetLidOpen(-32, 65, 2, true);
    const auto lidAt = [&store](int x, float partialTick = 1) {
        return store.LidProgress(x, 65, 2, partialTick);
    };
    const auto tickLids = [&store] {
        for (const auto& place : store.OpenLids()) {
            store.TickLid(place.cell, 0.1f);
        }
    };
    EXPECT_EQ(lidAt(-33), 0) << "a lid waits for the next tick";
    EXPECT_EQ(store.OpenLids().size(), 2);
    tickLids();
    EXPECT_EQ(lidAt(-33), 0.1f);
    EXPECT_EQ(lidAt(-32), 0.1f);
    EXPECT_EQ(lidAt(-32, 0), 0);
    store.RemoveChunk(-3, 0);
    EXPECT_FALSE(store.Get(-33, 65, 2, stored)) << "negative chunk unload removes only local lid and sign";
    EXPECT_EQ(lidAt(-33), 0);
    EXPECT_GT(lidAt(-32), 0);
    store.SetLidOpen(-32, 65, 2, false);
    tickLids();
    EXPECT_EQ(lidAt(-32, 0), 0.1f) << "a lid closes";
    EXPECT_EQ(lidAt(-32), 0);
    EXPECT_EQ(store.OpenLids().size(), 1);
    tickLids();
    EXPECT_TRUE(store.OpenLids().empty()) << "a closed lid is forgotten";
    store.SetLidOpen(-32, 65, 2, false);
    EXPECT_TRUE(store.OpenLids().empty()) << "closing a closed lid starts nothing";
    store.SetLidOpen(-32, 65, 2, true);
    tickLids();
    store.Remove(-32, 65, 2);
    EXPECT_EQ(lidAt(-32), 0) << "block removal clears lid";
}

TEST(JavaEvents, LegacyBlockOrientationAndPower) {
    for (int meta = 0; meta < 16; ++meta) {
        EXPECT_EQ(LegacyProperties(131 * 16 + meta), (Properties{{"direction", std::to_string(meta & 3)},
                                                                 {"attached_bit", meta & 4 ? "1" : "0"},
                                                                 {"powered_bit", meta & 8 ? "1" : "0"}}));
        if ((meta & 7) != 1 && (meta & 7) < 6)
            EXPECT_EQ(LegacyProperties(154 * 16 + meta),
                      (Properties{{"facing_direction", std::to_string(meta & 7)},
                                  {"toggle_bit", meta & 8 ? "1" : "0"}}));
    }
}
