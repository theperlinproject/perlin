#include "network/java/JavaWire.hpp"
#include <array>
#include <cstdlib>
#include <iostream>
using namespace perlin::java;
static unsigned checks = 0;
static void Check(bool ok, const char* why, uint32_t id) {
    ++checks;
    if (!ok) {
        std::cerr << why << " packet 0x" << std::hex << id << '\n';
        std::exit(1);
    }
}
int main() {
    {
        Writer h;
        h.Var(47);
        h.String("localhost");
        h.U16(25565);
        h.Var(2);
        Check(ValidateHandshake(0, h.bytes), "handshake", 0);
        h.bytes.push_back(0);
        Check(!ValidateHandshake(0, h.bytes), "handshake trailing bytes", 0);
    }
    {
        Writer s;
        Check(ValidateStatus(0, s.bytes, false), "status request", 0);
        s.String("{}");
        Check(ValidateStatus(0, s.bytes, true), "status reply", 0);
        Check(!ValidateStatus(0, s.bytes, false), "status request extra bytes", 0);
        Writer ping;
        ping.U64(123456);
        Check(ValidateStatus(1, ping.bytes, false) && ValidateStatus(1, ping.bytes, true),
              "status ping and pong", 1);
    }
    {
        Writer l;
        l.String("Player");
        Check(ValidateServerboundLogin(0, l.bytes), "login start", 0);
        l.bytes.push_back(0);
        Check(!ValidateServerboundLogin(0, l.bytes), "login start trailing bytes", 0);
        Writer e;
        e.Array(std::array<uint8_t, 3>{1, 2, 3});
        e.Array(std::array<uint8_t, 3>{4, 5, 6});
        Check(ValidateServerboundLogin(1, e.bytes), "encryption response", 1);
        e.bytes.pop_back();
        Check(!ValidateServerboundLogin(1, e.bytes), "encryption response truncated", 1);
    }
    // One valid payload for each of the 26 registered serverbound play packets.
    for (uint32_t id = 0; id <= 0x19; id++) {
        Writer w;
        switch (id) {
        case 0x00:
            w.Var(12345);
            break;
        case 0x01:
            w.String("test");
            break;
        case 0x02:
            w.Var(123);
            w.Var(2);
            for (int i = 0; i < 3; i++)
                w.F32(.5f);
            break;
        case 0x03:
            w.U8(1);
            break;
        case 0x04:
            for (int i = 0; i < 3; i++)
                w.F64(64.5);
            w.U8(1);
            break;
        case 0x05:
            w.F32(90);
            w.F32(-10);
            w.U8(1);
            break;
        case 0x06:
            for (int i = 0; i < 3; i++)
                w.F64(64.5);
            w.F32(90);
            w.F32(-10);
            w.U8(1);
            break;
        case 0x07:
            w.Var(2);
            w.Position(-12, 64, 30);
            w.U8(1);
            break;
        case 0x08:
            w.Position(-12, 64, 30);
            w.U8(1);
            w.U16(0xffff);
            w.U8(8);
            w.U8(8);
            w.U8(8);
            break;
        case 0x09:
            w.U16(5);
            break;
        case 0x0a:
            break;
        case 0x0b:
            w.Var(123);
            w.Var(3);
            w.Var(0);
            break;
        case 0x0c:
            w.F32(.25f);
            w.F32(1);
            w.U8(1);
            break;
        case 0x0d:
            w.U8(1);
            break;
        case 0x0e:
            w.U8(1);
            w.U16(14);
            w.U8(0);
            w.U16(4);
            w.U8(0);
            w.U16(0xffff);
            break;
        case 0x0f:
            w.U8(1);
            w.U16(4);
            w.U8(1);
            break;
        case 0x10:
            w.U16(36);
            w.U16(0xffff);
            break;
        case 0x11:
            w.U8(1);
            w.U8(2);
            break;
        case 0x12:
            w.Position(12, 64, 30);
            for (int i = 0; i < 4; i++)
                w.String("{\"text\":\"Test\"}");
            break;
        case 0x13:
            w.U8(6);
            w.F32(.05f);
            w.F32(.1f);
            break;
        case 0x14:
            w.String("/help");
            w.U8(1);
            w.Position(12, 64, 30);
            break;
        case 0x15:
            w.String("en_US");
            w.U8(8);
            w.U8(0);
            w.U8(1);
            w.U8(127);
            break;
        case 0x16:
            w.Var(0);
            break;
        case 0x17:
            w.String("MC|Brand");
            break;
        case 0x18:
            w.U64(1);
            w.U64(2);
            break;
        case 0x19:
            w.String("hash");
            w.Var(1);
            break;
        }
        Check(RegisteredPlay(id, false), "not registered", id);
        Check(ValidateServerboundPlay(id, w.bytes), "valid payload rejected", id);
        auto extra = w.bytes;
        extra.push_back(0);
        if (id != 0x17)
            Check(!ValidateServerboundPlay(id, extra), "trailing payload accepted", id);
        if (!w.bytes.empty()) {
            w.bytes.pop_back();
            Check(!ValidateServerboundPlay(id, w.bytes), "truncated payload accepted", id);
        }
    }
    Check(!RegisteredPlay(0x1a, false) && !RegisteredPlay(0x4a, true), "unknown registration", 0x4a);
    // Exercise every auxiliary clientbound layout and conditional branch.
    auto aux = [](uint32_t id, const Writer& w) {
        Reader in{w.bytes};
        Check(ReadAuxiliaryPlay(id, in), "auxiliary valid payload rejected", id);
        Check(in.Remaining() == 0, "auxiliary unread bytes", id);
        if (id != 0x3f) {
            auto extra = w.bytes;
            extra.push_back(0);
            Reader tail{extra};
            Check(!ReadAuxiliaryPlay(id, tail), "auxiliary trailing data accepted", id);
        }
        if (!w.bytes.empty() && id != 0x3f) {
            auto shortBytes = w.bytes;
            shortBytes.pop_back();
            Reader shortIn{shortBytes};
            Check(!ReadAuxiliaryPlay(id, shortIn), "auxiliary truncated packet accepted", id);
        }
    };
    {
        Writer w;
        w.Var(12);
        w.Position(1, 64, 3);
        aux(0x0a, w);
    }
    {
        Writer w;
        w.Var(12);
        aux(0x14, w);
        aux(0x43, w);
        aux(0x46, w);
    }
    {
        Writer w;
        w.Var(12);
        w.U8(1);
        w.U32(32);
        w.U32(64 * 32);
        w.U32(96);
        aux(0x2c, w);
    }
    for (bool pixels : {false, true}) {
        Writer w;
        w.Var(4);
        w.U8(1);
        w.Var(1);
        w.U8(4);
        w.U8(100);
        w.U8(50);
        w.U8(pixels ? 2 : 0);
        if (pixels) {
            w.U8(2);
            w.U8(0);
            w.U8(0);
            w.Array(std::array<uint8_t, 4>{1, 2, 3, 4});
        }
        aux(0x34, w);
    }
    for (bool tag : {false, true}) {
        Writer w;
        w.Position(1, 64, 3);
        w.U8(1);
        w.U8(tag ? 10 : 0);
        if (tag) {
            w.U16(0);
            w.U8(0);
        }
        aux(0x35, w);
        Writer e;
        e.Var(123);
        e.U8(tag ? 10 : 0);
        if (tag) {
            e.U16(0);
            e.U8(0);
        }
        aux(0x49, e);
    }
    {
        Writer w;
        w.Var(2);
        w.String("stat.test");
        w.Var(5);
        w.String("stat.other");
        w.Var(0);
        aux(0x37, w);
    }
    {
        Writer w;
        w.Var(2);
        w.String("/help");
        w.String("/hi");
        aux(0x3a, w);
    }
    {
        Writer w;
        w.String("MC|Brand");
        w.String("vanilla");
        aux(0x3f, w);
    }
    {
        Writer w;
        w.U8(2);
        aux(0x41, w);
    }
    for (unsigned action = 0; action < 3; action++) {
        Writer w;
        w.Var(action);
        if (action) {
            w.Var(12);
            w.U32(13);
        }
        if (action == 2)
            w.String("Death message");
        aux(0x42, w);
    }
    for (unsigned action = 0; action < 6; action++) {
        Writer w;
        w.Var(action);
        switch (action) {
        case 0:
            w.F64(100);
            break;
        case 1:
            w.F64(100);
            w.F64(80);
            w.U8(5);
            break;
        case 2:
            w.F64(1);
            w.F64(2);
            break;
        case 3:
            for (int i = 0; i < 4; i++)
                w.F64(100);
            w.U8(5);
            w.Var(29999984);
            w.Var(10);
            w.Var(5);
            break;
        default:
            w.Var(10);
            break;
        }
        aux(0x44, w);
    }
    {
        Writer w;
        w.Var(1);
        w.U8(1);
        w.Var(0);
        w.U8(2);
        w.U8(2);
        w.U8(127);
        w.U8(127);
        w.Array(std::array<uint8_t, 4>{1, 2, 3, 4});
        Reader r{w.bytes};
        Check(!ReadAuxiliaryPlay(0x34, r), "out of bounds map", 0x34);
    }
    std::cout << checks << " Java 1.8.9 wire checks passed\n";
}
