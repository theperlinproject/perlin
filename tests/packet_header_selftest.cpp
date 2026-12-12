#include "network/bedrock/PacketHeader.hpp"

#include <cstdio>
#include <random>
#include <vector>
#include <algorithm>

using namespace perlin;
using wire::PacketReadResult;
static int checks = 0, failures = 0;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        ++checks;                                                                                            \
        if (!(x)) {                                                                                          \
            ++failures;                                                                                      \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x);                                        \
        }                                                                                                    \
    } while (false)

static void Append(std::vector<uint8_t>& out, uint32_t raw, std::span<const uint8_t> body) {
    wire::WriteVarUint32(out, static_cast<uint32_t>(wire::VarUint32Size(raw) + body.size()));
    wire::WriteVarUint32(out, raw);
    out.insert(out.end(), body.begin(), body.end());
}

int main() {
    // Exhaustive combinations including multi-byte VarInt headers.
    for (uint32_t raw = 0; raw <= 0x3fff; ++raw) {
        const auto header = wire::PacketHeader::Decode(raw);
        CHECK(header.id == raw % 1024);
        CHECK(header.senderSubClientId == (raw / 4096) % 4);
        CHECK(header.targetSubClientId == (raw / 1024) % 4);
        CHECK(header.ForPrimaryClient() == ((raw / 1024) % 4 == 0));
        CHECK(header.Encode() == raw);
        CHECK(header.reserved == 0);
        std::vector<uint8_t> bytes;
        const uint8_t payload[] = {0x80, 0, 0xff};
        Append(bytes, raw, payload);
        wire::Reader reader(bytes.data(), bytes.size());
        wire::FramedPacket p;
        CHECK(wire::ReadFramedPacket(reader, p) == PacketReadResult::Packet);
        CHECK(p.header.id == header.id && p.header.senderSubClientId == header.senderSubClientId &&
              p.header.targetSubClientId == header.targetSubClientId);
        CHECK(p.body.size() == 3 && std::equal(p.body.begin(), p.body.end(), payload));
        CHECK(wire::ReadFramedPacket(reader, p) == PacketReadResult::End);
    }
    std::mt19937 rng(71283);
    for (int trial = 0; trial < 1000; ++trial) {
        std::vector<uint8_t> bytes;
        struct Expected {
            uint32_t id;
            std::vector<uint8_t> body;
        };
        std::vector<Expected> expected;
        size_t skipped = 0;
        for (int i = 0; i < 64; ++i) {
            const uint32_t id = rng() % 1024, sender = rng() % 4, target = rng() % 4;
            std::vector<uint8_t> body(rng() % 280);
            for (auto& b : body)
                b = static_cast<uint8_t>(rng());
            Append(bytes, id | (target << 10) | (sender << 12), body);
            if (!target)
                expected.push_back({id, body});
            else
                ++skipped;
        }
        wire::Reader reader(bytes.data(), bytes.size());
        wire::FramedPacket p;
        size_t accepted = 0, ignored = 0;
        for (;;) {
            auto result = wire::ReadFramedPacket(reader, p);
            if (result == PacketReadResult::End)
                break;
            CHECK(result == PacketReadResult::Packet);
            if (result != PacketReadResult::Packet)
                break;
            if (!p.header.ForPrimaryClient()) {
                ++ignored;
                continue;
            }
            CHECK(accepted < expected.size());
            if (accepted < expected.size()) {
                CHECK(p.header.id == expected[accepted].id);
                CHECK(std::equal(p.body.begin(), p.body.end(), expected[accepted].body.begin(),
                                 expected[accepted].body.end()));
            }
            ++accepted;
        }
        CHECK(accepted == expected.size() && ignored == skipped);
    }
    // Malformed framing remains an error even for a packet that would otherwise
    // be ignored; do not accidentally consume the next packet as part of its header.
    const auto testBad = [](std::vector<uint8_t> bytes, PacketReadResult want) {
        wire::Reader reader(bytes.data(), bytes.size());
        wire::FramedPacket p;
        CHECK(wire::ReadFramedPacket(reader, p) == want);
    };
    testBad({0}, PacketReadResult::TruncatedHeader);
    testBad({1, 0x80, 1, 2}, PacketReadResult::TruncatedHeader);
    testBad({3, 1, 2}, PacketReadResult::TruncatedBatch);
    testBad({0x80}, PacketReadResult::TruncatedBatch);
    testBad({5, 0xff, 0xff, 0xff, 0xff, 0xff}, PacketReadResult::TruncatedHeader);
    testBad({0xff, 0xff, 0xff, 0xff, 0xff}, PacketReadResult::TruncatedBatch);
    // The slot-1 SubClientLogin goes to the server's slot 0. A PlayStatus
    // reply goes in the opposite direction and must skip the primary player.
    const uint8_t frames[] = {2, 0xde, 0x20, 2, 0x82, 0x08, 1, 0x02};
    wire::Reader reader(frames, sizeof(frames));
    wire::FramedPacket p;
    CHECK(wire::ReadFramedPacket(reader, p) == PacketReadResult::Packet);
    CHECK(p.header.id == 94 && p.header.senderSubClientId == 1 && p.header.targetSubClientId == 0);
    CHECK(p.header.ForPrimaryClient());
    CHECK(wire::ReadFramedPacket(reader, p) == PacketReadResult::Packet);
    CHECK(p.header.id == 2 && p.header.senderSubClientId == 0 && p.header.targetSubClientId == 1);
    CHECK(!p.header.ForPrimaryClient());
    CHECK(wire::ReadFramedPacket(reader, p) == PacketReadResult::Packet);
    CHECK(p.header.id == 2 && p.header.ForPrimaryClient());
    CHECK(wire::ReadFramedPacket(reader, p) == PacketReadResult::End);
    // Reserved bits are retained for future interpretation, not confused with routing.
    CHECK(wire::PacketHeader::Decode(0x80004000u).reserved == 0x80004000u);
    CHECK(wire::PacketHeader::Decode(0x80004000u).ForPrimaryClient());
    CHECK(wire::PacketHeader::Decode(0x80004000u).Encode() == 0x80004000u);
    std::printf("packet_header_selftest: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
