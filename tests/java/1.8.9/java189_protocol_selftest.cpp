#include "network/java/JavaProtocol.hpp"
#include "network/java/JavaChunks.hpp"
#include "network/java/JavaSlot.hpp"
#include "network/java/JavaTarget.hpp"
#include <cassert>
#include <iostream>
#include <random>
using namespace perlin::java;
static void Check(bool value) {
    if (!value) {
        std::cerr << "java189 check failed\n";
        std::abort();
    }
}
int main() {
    for (uint32_t n : {0u, 1u, 127u, 128u, 255u, 16383u, 16384u, 0x7fffffffu, 0xffffffffu}) {
        Writer w;
        w.Var(n);
        Reader r{w.bytes};
        Check(r.Var() == n && r.ok && r.Remaining() == 0);
    }
    Writer w;
    w.Position(-12345, 255, 23456);
    Reader p{w.bytes};
    int x, y, z;
    p.Position(x, y, z);
    Check(x == -12345 && y == 255 && z == 23456);
    std::mt19937 rng(47);
    for (int i = 0; i < 500; i++) {
        Bytes b(rng() % 4096);
        for (auto& v : b)
            v = static_cast<uint8_t>(rng());
        int threshold = i % 3 == 0 ? -1 : i % 3 == 1 ? 256 : 0;
        Bytes wire = Frame(i % 128, b, threshold), incoming, decoded;
        size_t offset = 0;
        Check(!wire.empty());
        for (size_t j = 0; j < wire.size();) {
            auto n = std::min<size_t>(wire.size() - j, 1 + rng() % 64);
            incoming.insert(incoming.end(), wire.begin() + j, wire.begin() + j + n);
            j += n;
            auto result = Extract(incoming, offset, decoded, threshold);
            Check(result == (j == wire.size() ? Decode::Packet : Decode::NeedMore));
        }
        Reader r{decoded};
        Check(r.Var() == uint32_t(i % 128));
        auto data = r.Raw(r.Remaining());
        Check(std::ranges::equal(data, b));
    }
    Bytes invalid{0x80, 0x80, 0x80};
    size_t offset = 0;
    Bytes out;
    Check(Extract(invalid, offset, out, -1) == Decode::Invalid);
    Bytes truncated{1, 0};
    Reader tr{truncated};
    tr.Raw(3);
    Check(!tr.ok);
    Check(SignedSha1("Notch", {}, {}) == "4ed1f46bbe04bc756bcb17c0c7ce3e4632f06a48");
    Check(SignedSha1("jeb_", {}, {}) == "-7c9d5b0044c130109a5d7b5fb5c317c02b4e28c1");
    Check(SignedSha1("simon", {}, {}) == "88e16a1019277b15d58faf0541e11910eb756f6");
    std::string host;
    uint16_t port = 0;
    Check(ParseTarget("java://localhost", host, port) && host == "localhost" && port == 25565);
    Check(ParseTarget("java://[::1]:25566", host, port) && host == "::1" && port == 25566);
    Check(!ParseTarget("java://host:0", host, port));
    Check(!ParseTarget("java://host:25565abc", host, port));
    Check(!ParseTarget("java://host/path", host, port));
    Check(Target("example.com", true) == "java://example.com");
    for (bool sky : {false, true}) {
        uint16_t mask = 5;
        Bytes col(ColumnBytes(mask, sky, true));
        col[0] = 0x12;
        col[8192] = 0x32;
        col.back() = 42;
        Reader r{col};
        int sections = 0;
        bool biome = false;
        Check(DecodeColumn(
            r, mask, sky, true,
            [&](int y, const auto& cells) {
                sections++;
                Check(cells[0] == (y == 0 ? 0x12 : y == 2 ? 0x32 : 0));
            },
            [&](auto b) {
                biome = b.size() == 256 && b.back() == 42;
            }));
        Check(sections == 16 && biome && r.Remaining() == 0);
        col.pop_back();
        Reader bad{col};
        Check(!DecodeColumn(bad, mask, sky, true, [](auto, auto) {}, [](auto) {}));
    }
    Check(LegacyBlock(35 * 16 + 14) == "minecraft:red_wool");
    Check(LegacyBlock(197 * 16) == "minecraft:dark_oak_door");
    Check(ItemName(276, 0) == "minecraft:diamond_sword");
    Check(ItemName(322, 1) == "minecraft:enchanted_golden_apple");
    Writer item;
    item.U16(276);
    item.U8(1);
    item.U16(7);
    item.U8(10);
    item.U16(0);
    item.U8(3);
    item.U16(1);
    item.U8('x');
    item.U32(42);
    item.U8(0);
    Reader sr{item.bytes};
    Slot slot;
    Check(ReadSlot(sr, slot) && slot.id == 276 && slot.count == 1 && slot.damage == 7 &&
          slot.encoded == item.bytes && sr.Remaining() == 0);
    item.bytes.pop_back();
    Reader bad{item.bytes};
    Check(!ReadSlot(bad, slot));
    std::cout << "Java 1.8.9 framing, signed SHA-1, chunk layout, slot and target checks passed\n";
}
