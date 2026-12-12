#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/systems/attachable/KeyframeSearch.hpp"
#include "client/systems/renderer/gpu/DynamicLightBound.hpp"
#include "client/systems/renderer/gpu/StagingCopyRuns.hpp"
#include "client/systems/renderer/gpu/TerrainGather.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <random>
#include <vector>

using namespace perlin::gpu;

// Scalar reference for the terrain shaders' dynamicLevel implementation.
static float DynamicLevel(const float (&lights)[8][4], int count, const float (&p)[3]) {
    float best = 0;
    for (int i = 0; i < count; ++i) {
        const float x = p[0] - lights[i][0], y = p[1] - lights[i][1], z = p[2] - lights[i][2];
        const float reach = lights[i][3] - best;
        const float d2 = x * x + y * y + z * z;
        if (reach > 0 && d2 < reach * reach)
            best = std::max(best, lights[i][3] - std::sqrt(d2));
    }
    return std::clamp(best, 0.0f, 15.0f);
}

static void LightingTest(std::mt19937& rng) {
    unsigned before = 0, after = 0;
    uint64_t loopsBefore = 0, loopsAfter = 0;
    for (int j = 0; j < 200000; ++j) {
        float lights[8][4]{};
        const int count = rng() % 9;
        const bool enabled = j % 10 != 0;
        const float maxLevel = j % 3 == 0 ? 5.0f : (j % 3 == 1 ? 11.0f : 15.0f);
        for (int i = 0; i < count; ++i) {
            for (int d = 0; d < 3; ++d)
                lights[i][d] = float(int(rng() % 257) - 128) / 8;
            lights[i][3] = float(rng() % 257) / 256 * maxLevel;
        }
        if (count && j % 23 == 0)
            lights[0][3] = 32.0f;
        if (count && j % 97 == 0)
            lights[0][3] = std::numeric_limits<float>::quiet_NaN();
        if (count && j % 193 == 0)
            lights[0][3] = std::numeric_limits<float>::infinity();
        if (count && j % 197 == 0)
            lights[0][3] = -4.0f;
        const float light = float(rng() % 16) * 16;
        float p[3]{};
        for (float& v : p)
            v = float(int(rng() % 257) - 128) / 8;
        if (count && j % 7 == 0)
            std::copy_n(lights[0], 3, p);
        const bool oldGate = enabled && light < 240;
        const bool newGate = enabled && light < DynamicLightUpperBytes(lights, count);
        const float oldLevel = oldGate ? DynamicLevel(lights, count, p) : 0;
        const float newLevel = newGate ? DynamicLevel(lights, count, p) : 0;
        assert(std::max(light, oldLevel * 16) == std::max(light, newLevel * 16));
        assert(std::max(light, std::floor(oldLevel) * 16) == std::max(light, std::floor(newLevel) * 16));
        before += oldGate;
        after += newGate;
        loopsBefore += oldGate ? count : 0;
        loopsAfter += newGate ? count : 0;
    }
    std::cout << "200,000 light cases (400,000 output comparisons); evaluations " << before << " -> " << after
              << ", source iterations " << loopsBefore << " -> " << loopsAfter << '\n';
}

static void AnimationTest(std::mt19937& rng) {
    struct Key {
        float time;
    };
    for (int j = 0; j < 100000; ++j) {
        std::vector<Key> keys(2 + rng() % 256);
        for (size_t i = 1; i < keys.size(); ++i)
            keys[i].time = keys[i - 1].time + float(rng() % 4);
        if (keys.back().time == keys.front().time)
            keys.back().time += 1;
        float time = float(rng() % static_cast<unsigned>(keys.back().time * 4)) / 4;
        if (j % 101 == 0)
            time = std::numeric_limits<float>::quiet_NaN();
        const bool finite = j % 97 != 0;
        if (!finite)
            keys[keys.size() / 2].time = std::numeric_limits<float>::quiet_NaN();
        size_t expected = 0;
        while (expected + 1 < keys.size() && keys[expected + 1].time <= time)
            ++expected;
        assert(perlin::attachable::KeyframeInterval(std::span<const Key>(keys), time, finite) == expected);
    }
    std::cout << "100,000 keyframe intervals match the original linear search\n";
}

static void StagingTest(std::mt19937& rng) {
    std::array<uint8_t, 8192> source{}, reference{}, actual{};
    for (auto& b : source)
        b = uint8_t(rng());
    size_t copies = 0, runs = 0;
    for (int j = 0; j < 10000; ++j) {
        reference.fill(0xcd);
        actual.fill(0xcd);
        StagingCopyRange pending{};
        uint64_t dst = 0, src = 0;
        const auto emit = [&](const StagingCopyRange& r) {
            assert(r.source + r.bytes <= source.size() && r.target + r.bytes <= actual.size());
            std::memcpy(actual.data() + r.target, source.data() + r.source, r.bytes);
            ++runs;
        };
        for (int i = 0; i < 64; ++i) {
            const uint64_t bytes = rng() % 32;
            if (rng() % 5 == 0)
                src = rng() % 4096;
            if (rng() % 5 == 0)
                dst += rng() % 16;
            std::memcpy(reference.data() + dst, source.data() + src, bytes);
            copies += bytes != 0;
            AppendStagingCopy(pending, {src, dst, bytes}, emit);
            dst += bytes;
            src += bytes;
        }
        if (pending.bytes)
            emit(pending);
        assert(reference == actual);
    }
    assert(runs < copies);
    std::cout << "10,000 staging batches: " << copies << " -> " << runs << " memcpy calls\n";
}

static void GatherTest(std::mt19937& rng) {
    constexpr uint32_t limit = 256;
    std::vector<uint8_t> src(limit * 48);
    for (auto& b : src)
        b = uint8_t(rng());
    for (int j = 0; j < 10000; ++j) {
        const size_t stride = j % 2 == 0 ? 48 : 28;
        const size_t srcStride = 48;
        std::vector<uint32_t> indices;
        for (uint32_t i = 0; i < limit; i += 4) {
            const uint32_t a = rng() % 7 == 0 ? rng() % (limit + 8) : i;
            if (rng() % 5 == 0)
                indices.insert(indices.end(), {a + 1, a + 2, a + 3, a + 1, a + 3, a});
            else
                indices.insert(indices.end(), {a, a + 1, a + 2, a, a + 2, a + 3});
        }
        std::vector<uint8_t> expected(limit * stride), actual(expected.size());
        size_t at = 0;
        for (size_t i = 0; i + 5 < indices.size(); i += 6)
            for (size_t n : {0u, 1u, 2u, 5u}) {
                const size_t v = std::min(indices[i + n], limit - 1);
                std::memcpy(expected.data() + at, src.data() + v * srcStride, stride);
                at += stride;
            }
        GatherTerrainBytes(actual.data(), src.data(), limit, indices, srcStride, stride);
        assert(expected == actual);
    }
    std::cout << "10,000 terrain vertex gathers match the per-vertex byte oracle\n";
}

int main() {
    std::mt19937 rng(74591);
    LightingTest(rng);
    AnimationTest(rng);
    StagingTest(rng);
    GatherTest(rng);
}
