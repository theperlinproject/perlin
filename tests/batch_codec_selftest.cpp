#include "network/bedrock/BatchCodec.hpp"
#include "network/bedrock/PacketCipher.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include <cstdio>
#include <cstdlib>
#include <random>

using namespace perlin;
using namespace perlin::batchcodec;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x);                                      \
            std::abort();                                                                                    \
        }                                                                                                    \
    } while (false)
int main() {
    std::mt19937 random(213);
    std::vector<uint8_t> packed, decoded;
    for (size_t n : {size_t(0), size_t(1), size_t(3), size_t(60), size_t(1024), size_t(65536), size_t(262144),
                     size_t(1048576)}) {
        for (int kind = 0; kind < 3; ++kind) {
            std::vector<uint8_t> source(n);
            for (size_t i = 0; i < n; ++i)
                source[i] = kind == 0 ? 42 : kind == 1 ? i % 13 : random();
            CHECK(SnappyCompress(source, packed));
            CHECK(SnappyDecompress(packed.data(), packed.size(), decoded) && decoded == source);
            CHECK(RawDeflate(source, packed));
            CHECK(RawInflate(packed.data(), packed.size(), decoded) && decoded == source);
            if (packed.size() > 1)
                CHECK(!RawInflate(packed.data(), packed.size() / 2, decoded));
        }
    }
    const std::vector<uint8_t> invalidSnappy{5, 2, 0, 0};
    CHECK(!SnappyDecompress(invalidSnappy.data(), invalidSnappy.size(), decoded));
    uint8_t key[32] = {};
    PacketCipher sender, receiver, reference;
    CHECK(sender.InitWithKey(key) && receiver.InitWithKey(key) && reference.InitWithKey(key));
    for (int i = 0; i < 20; ++i) {
        std::vector<uint8_t> message(i * 91, static_cast<uint8_t>(i)), cipher = message;
        CHECK(sender.EncryptInPlace(cipher) && reference.Encrypt(message) == cipher);
        CHECK(receiver.DecryptInPlace(cipher) && cipher == message);
    }
    std::vector<uint8_t> body;
    wire::WriteVarUint32(body, 2);
    wire::WriteVarUint32(body, 7);
    body.push_back(99);
    std::vector<uint8_t> raw{0xff};
    raw.insert(raw.end(), body.begin(), body.end());
    const uint32_t barrier[] = {7};
    auto batch = Prepare({raw, NetworkClock::now()}, nullptr, true, barrier);
    CHECK(batch.error.empty() && batch.offset == 1 && batch.barrier && batch.bytes == raw);
    CHECK(RawDeflate(body, packed));
    packed.insert(packed.begin(), 0);
    batch = Prepare({packed, NetworkClock::now()}, nullptr, true, barrier);
    CHECK(batch.error.empty() && batch.offset == 0 && batch.barrier && batch.bytes == body);
    batch = Prepare({{0xff, 0x80}, NetworkClock::now()}, nullptr, true, barrier);
    CHECK(batch.barrier);
    batch = Prepare({{0x33}, NetworkClock::now()}, nullptr, true, barrier);
    CHECK(!batch.error.empty());
    // Validate the old framing survives in-place encryption/decryption.
    CHECK(sender.EncryptInPlace(raw));
    batch = Prepare({raw, NetworkClock::now()}, &receiver, true, barrier);
    CHECK(batch.error.empty() && batch.barrier && batch.offset == 1);
    std::puts("batch codec selftest passed");
}
