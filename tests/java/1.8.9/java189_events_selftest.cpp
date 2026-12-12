#include "network/java/JavaWorldEvents.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "client/systems/model/BlockEntities.hpp"
#include <cstdlib>
#include <iostream>
#include <cmath>
#include <limits>
#include <thread>
using namespace perlin::java;
static int checks = 0;
static void Check(bool good, const char* msg) {
    ++checks;
    if (!good) {
        std::cerr << msg << '\n';
        std::exit(1);
    }
}
static Writer Particle(uint32_t id, uint32_t count) {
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
int main() {
    for (unsigned status = 0; status < 256; ++status) {
        Writer packet;
        packet.U32(0xfe123456);
        packet.U8(static_cast<uint8_t>(status));
        EntityStatus event;
        Reader input{packet.bytes};
        Check(ReadEntityStatus(input, event) && event.entity == 0xfe123456 && event.status == status,
              "entity status fixed-width fields");
        const auto sound = PlayerStatusSound(event.status);
        Check(sound == (status == 2   ? "game.player.hurt"
                        : status == 3 ? "game.player.die"
                                      : ""),
              "only confirmed player hurt/death has audio");
        packet.bytes.push_back(0);
        Reader extra{packet.bytes};
        Check(!ReadEntityStatus(extra, event), "entity status rejects extra bytes");
        packet.bytes.resize(4);
        Reader shortPacket{packet.bytes};
        Check(!ReadEntityStatus(shortPacket, event), "entity status rejects truncation");
    }
    Check(std::abs(LivingDamagePitch(0, 1) - .8f) < 1e-6f &&
              std::abs(LivingDamagePitch(1, 0) - 1.2f) < 1e-6f && LivingDamagePitch(.5f, .5f) == 1.f,
          "vanilla damage pitch range");
    Writer w;
    w.Var(245);
    w.Position(-1024, 255, 4096);
    w.U8(7);
    Reader r{w.bytes};
    BlockBreakAnimation a;
    Check(ReadBreakAnimation(r, a) && a.entity == 245 && a.x == -1024 && a.y == 255 && a.z == 4096 &&
              a.stage == 7 && !a.Clear(),
          "break animation fields");
    w.bytes.back() = 255;
    Reader clear{w.bytes};
    Check(ReadBreakAnimation(clear, a) && a.Clear(), "clear animation");
    w.bytes.pop_back();
    Reader truncated{w.bytes};
    Check(!ReadBreakAnimation(truncated, a), "truncated animation");
    Writer s;
    s.String("random.bow");
    s.U32(static_cast<uint32_t>(-85));
    s.U32(512);
    s.U32(20);
    s.F32(.75f);
    s.U8(63);
    Reader sound{s.bytes};
    NamedSound n;
    Check(ReadNamedSound(sound, n) && n.name == "random.bow" && n.x == -10.625 && n.y == 64 && n.z == 2.5 &&
              n.volume == .75f && n.pitch == 1.f,
          "sound coordinates volume and pitch");
    s.bytes.pop_back();
    Reader bad{s.bytes};
    Check(!ReadNamedSound(bad, n), "truncated sound");
    Writer invalid;
    invalid.String("random.bow");
    invalid.U32(0);
    invalid.U32(0);
    invalid.U32(0);
    invalid.F32(std::numeric_limits<float>::infinity());
    invalid.U8(63);
    Reader wrong{invalid.bytes};
    Check(ReadNamedSound(wrong, n) && std::isinf(n.volume), "S29 accepts any float volume");
    for (auto block : {54u, 130u, 146u, 25u}) {
        Writer b;
        b.Position(-30, 64, -17);
        b.U8(1);
        b.U8(4);
        b.Var(block);
        Reader br{b.bytes};
        BlockAction action;
        Check(ReadBlockAction(br, action) && action.x == -30 && action.z == -17 && action.y == 64 &&
                  action.action == 1 && action.value == 4 && action.block == block,
              "block action fields");
        Check(action.ChestLid() == (block != 25), "chest action block filtering");
        b.bytes.pop_back();
        Reader shortBlock{b.bytes};
        Check(!ReadBlockAction(shortBlock, action), "truncated block action");
    }
    Writer ev;
    ev.U32(2001);
    ev.Position(-17, 20, -16);
    ev.U32(35u | (14u << 12));
    ev.U8(0);
    Reader er{ev.bytes};
    WorldEffect effect;
    Check(ReadWorldEffect(er, effect) && effect.id == 2001 && effect.x == -17 && effect.z == -16 &&
              effect.y == 20 && effect.BreakState() == (35 * 16 + 14) && !effect.global,
          "block break effect state packing");
    ev.bytes.back() = 1;
    Reader glob{ev.bytes};
    Check(ReadWorldEffect(glob, effect) && effect.global, "global effect flag");
    for (uint32_t id = 0; id <= 41; ++id) {
        auto p = Particle(id, 0);
        if (id == 36) {
            p.Var(264);
            p.Var(2);
        } else if (id == 37 || id == 38)
            p.Var(35 | (14 << 12));
        Reader pr{p.bytes};
        ParticleBurst burst;
        Check(ReadParticleBurst(pr, burst) && burst.id == id && burst.longDistance &&
                  burst.position[0] == -32.25f && burst.offset[2] == .75f && burst.speed == .1f &&
                  burst.SpawnCount() == 1,
              "particle packet layout");
        if (id == 36)
            Check(burst.extra[0] == 264 && burst.extra[1] == 2, "item particle arguments");
        if (id == 37 || id == 38)
            Check(burst.IsBlock() && burst.BlockState() == 35 * 16 + 14, "block particle argument");
        p.bytes.pop_back();
        Reader truncatedParticle{p.bytes};
        Check(!ReadParticleBurst(truncatedParticle, burst), "particle truncation");
    }
    auto huge = Particle(11, 100000);
    Reader hr{huge.bytes};
    ParticleBurst burst;
    Check(ReadParticleBurst(hr, burst) && burst.SpawnCount() == 1024, "bounded particle counts");
    auto neg = Particle(11, 0xffffffffu);
    Reader nr{neg.bytes};
    Check(ReadParticleBurst(nr, burst) && burst.SpawnCount() == 0, "negative count spawns nothing");
    auto nan = Particle(11, 1);
    nan.bytes[5] = 0x7f;
    nan.bytes[6] = 0xc0;
    nan.bytes[7] = 0;
    nan.bytes[8] = 0;
    Reader nanr{nan.bytes};
    Check(ReadParticleBurst(nanr, burst) && !burst.Finite(),
          "nonfinite particle position is decoded but not finite");
    auto unknown = Particle(42, 1);
    Reader ur{unknown.bytes};
    Check(ReadParticleBurst(ur, burst) && burst.id == 35 && !burst.ExtraCount(),
          "unknown particle id becomes barrier");
    {
        Writer hi;
        hi.Position(1, 300, 2);
        hi.U8(0);
        hi.U8(0);
        hi.Var(4096 + 54);
        Reader hr2{hi.bytes};
        BlockAction act;
        Check(ReadBlockAction(hr2, act) && act.block == 54 && act.y == 300,
              "block action id mask and no height limit");
    }
    {
        auto edit2 = SignEditPacket(0, 64, 0,
                                    "a\"<b>\xc2\xa7"
                                    "c");
        Reader er2{edit2->bytes};
        er2.U64();
        Check(er2.String() == "\"a\\\"\\u003cb\\u003ec\"", "vanilla Gson sign line encoding");
    }
    Check(LegacyProperties(63 * 16 + 13) == Properties{{"ground_sign_direction", "13"}},
          "standing sign rotation");
    Check(LegacyProperties(176 * 16 + 7) == Properties{{"ground_sign_direction", "7"}},
          "standing banner rotation");
    auto edit = SignEditPacket(-33, 65, 2, "Hello \"world\"\nline 2\n\nline 4");
    Check(bool(edit), "sign edit encoding");
    Reader sr{edit->bytes};
    SignUpdate sign;
    Check(ReadSignUpdate(sr, sign) && sign.x == -33 && sign.y == 65 && sign.z == 2, "sign update decode");
    Check(ChatText(sign.lines[0]) == "Hello \"world\"" && ChatText(sign.lines[1]) == "line 2" &&
              ChatText(sign.lines[2]).empty() && ChatText(sign.lines[3]) == "line 4",
          "sign JSON round trip");
    auto shortSign = SignEditPacket(0, 0, 0, "one");
    Reader sh{shortSign->bytes};
    Check(ReadSignUpdate(sh, sign) && ChatText(sign.lines[3]).empty(), "sign pads empty lines");
    Check(!SignEditPacket(0, 256, 0, "a") && !SignEditPacket(0, 20, 0, std::string(385, 'x')),
          "invalid sign edit limits");
    shortSign->bytes.pop_back();
    Reader tr{shortSign->bytes};
    Check(!ReadSignUpdate(tr, sign), "truncated sign");
    perlin::BlockEntityStore store;
    auto tag = perlin::json::Value::MakeObject();
    tag.Set("id", perlin::json::Value("Sign"));
    tag.Set("Text", perlin::json::Value("hello\nworld"));
    store.Set(-33, 65, 2, tag);
    perlin::BlockEntity stored;
    Check(store.Get(-33, 65, 2, stored) && stored.front.text == "hello\nworld", "sign store integration");
    store.SetLidOpen(-33, 65, 2, true);
    store.SetLidOpen(-32, 65, 2, true);
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    Check(store.LidOpenness(-33, 65, 2) > 0 && store.LidOpenness(-32, 65, 2) > 0, "lid state opened");
    store.RemoveChunk(-3, 0);
    Check(!store.Get(-33, 65, 2, stored) && store.LidOpenness(-33, 65, 2) == 0 &&
              store.LidOpenness(-32, 65, 2) > 0,
          "negative chunk unload removes only local lid and sign");
    store.Remove(-32, 65, 2);
    Check(store.LidOpenness(-32, 65, 2) == 0, "block removal clears lid");
    std::cout << checks << " Java effects, particle packets, signs and block entity checks passed\n";
}
