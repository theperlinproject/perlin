#include "client/systems/renderer/gpu/RecentSkinJobs.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>
#include <vector>

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                             \
            std::abort();                                                                                    \
        }                                                                                                    \
    } while (0)
struct Slice {
    const uint8_t* data = nullptr;
    uint64_t offset = 0;
};
int main() {
    perlin::gpu::RecentBonePalettes<Slice> cache;
    perlin::gpu::SkinPoseBytes poses;
    std::mt19937 rng(74129);
    uint64_t original = 0, uploaded = 0, hits = 0;
    for (int frame = 0; frame < 1000; ++frame) {
        cache.Reset();
        poses.Reset();
        // Deque-owned allocations stay live until the next frame, like the ring.
        std::deque<std::vector<uint8_t>> ring;
        std::array<std::vector<uint8_t>, 12> palettes;
        for (auto& v : palettes) {
            v.resize((1 + rng() % 32) * 64);
            for (auto& byte : v)
                byte = static_cast<uint8_t>(rng());
        }
        for (unsigned i = 0; i < 100; ++i) {
            const unsigned n = i % 5 == 0 ? rng() % palettes.size() : (i / 5) % 6;
            auto bytes = palettes[n]; // same content, different caller address
            if (i % 17 == 0)
                bytes[rng() % bytes.size()] ^= 1;
            original += bytes.size();
            auto match = cache.Find(poses, bytes.data(), bytes.size());
            auto found = match.slice;
            if (found.data) {
                ++hits;
                CHECK(std::memcmp(found.data, bytes.data(), bytes.size()) == 0);
                CHECK(found.offset < ring.size());
                CHECK(ring[found.offset] == bytes);
            } else {
                uploaded += bytes.size();
                ring.push_back(bytes);
                cache.Remember({ring.back().data(), ring.size() - 1},
                               poses.Append(bytes.data(), bytes.size()), bytes.size());
            }
        }
        cache.Reset();
        poses.Reset();
        CHECK(!cache.Find(poses, palettes[0].data(), palettes[0].size()).slice.data);
    }
    std::array<uint8_t, 64> cpu{}, mapped{};
    cpu.fill(11);
    mapped.fill(11);
    const auto offset = poses.Append(cpu.data(), cpu.size());
    cache.Remember({mapped.data(), 0}, offset, cpu.size());
    mapped.fill(99);
    CHECK(cache.Find(poses, cpu.data(), cpu.size()).slice.data == mapped.data());
    CHECK(!cache.Find(poses, mapped.data(), mapped.size()).slice.data);
    CHECK(hits > 0 && uploaded < original);
    std::printf("100000 frame-local palette requests: %llu hits; %llu -> %llu uploaded bytes\n",
                (unsigned long long)hits, (unsigned long long)original, (unsigned long long)uploaded);
}
