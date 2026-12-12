#include "client/systems/renderer/gpu/UniformStore.hpp"
#include "client/systems/renderer/gpu/ViewProjectionCache.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x);                                             \
            std::abort();                                                                                    \
        }                                                                                                    \
    } while (0)

namespace {
    struct Matrix {
        float m[4][4]{};
        static inline uint64_t products = 0;
        Matrix operator*(const Matrix& other) const {
            ++products;
            Matrix result;
            for (unsigned i = 0; i < 4; ++i)
                for (unsigned j = 0; j < 4; ++j)
                    for (unsigned k = 0; k < 4; ++k)
                        result.m[i][j] += m[i][k] * other.m[k][j];
            return result;
        }
    };
}

int main() {
    std::mt19937 rng(20261209u);
    perlin::gpu::UniformStore store;
    constexpr size_t uniforms = 200, programs = 16;
    std::array<int, uniforms> ids{};
    std::array<std::string, uniforms> names;
    std::array<uint64_t, uniforms> revisions{};
    std::array<int32_t, uniforms> values{};
    for (size_t i = 0; i < uniforms; ++i) {
        names[i] = "uniform" + std::to_string(i);
        ids[i] = store.Id(names[i]);
    }
    std::array<conduit::program_info, programs> reflection{};
    std::array<std::vector<size_t>, programs> dependencies{};
    for (size_t i = 0; i < programs; ++i) {
        const size_t count = i ? i * 7 + 2 : 0;
        auto& p = reflection[i];
        p.uniform_bytes = static_cast<uint32_t>(std::max<size_t>(count, 1) * 4);
        for (size_t j = 0; j < count; ++j) {
            const size_t at = rng() % uniforms;
            dependencies[i].push_back(at);
            p.uniforms.push_back({names[at], static_cast<uint32_t>(j * 4), 4});
        }
        CHECK(store.Revision(store.For(p, static_cast<int>(i))) == 0);
    }
    // The original algorithm reduces every reflection entry's latest revision.
    // Compare that exact result for frequent, infrequent and recreated binders.
    for (unsigned step = 0; step < 200000; ++step) {
        const size_t index = rng() % uniforms;
        const int32_t next = step % 5 == 0 ? values[index] : static_cast<int32_t>(rng());
        const uint64_t previous = store.Version();
        if (step % 2)
            store.SetI(ids[index], &next, 1);
        else {
            const float bits = std::bit_cast<float>(next);
            store.Set(ids[index], &bits, 1);
        }
        if (next != values[index]) {
            CHECK(store.Version() == previous + 1);
            values[index] = next;
            revisions[index] = store.Version();
        } else
            CHECK(store.Version() == previous);
        if (step % 5003 == 0)
            store.ForgetBinders();
        const size_t program = step % 3 ? 15 : rng() % programs;
        const auto& p = reflection[program];
        const auto& binder = store.For(p, static_cast<int>(program));
        uint64_t expected = 0;
        for (size_t j : dependencies[program])
            expected = std::max(expected, revisions[j]);
        CHECK(store.Revision(binder) == expected);
        if (step % 127 == 0) {
            std::vector<uint8_t> bytes(p.uniform_bytes);
            store.Write(binder, bytes.data());
            for (size_t i = 0; i < dependencies[program].size(); ++i) {
                int32_t actual = 0;
                std::memcpy(&actual, bytes.data() + i * 4, 4);
                CHECK(actual == values[dependencies[program][i]]);
            }
        }
    }
    // Hand-built binders (without a reflection index) use the full scan.
    perlin::gpu::UniformStore::Binder direct;
    direct.entries.push_back({ids[0], 0, 4});
    CHECK(store.Revision(direct) == revisions[0]);
    const int32_t replacement = values[0] ^ 1;
    store.SetI(ids[0], &replacement, 1);
    CHECK(store.Revision(direct) == store.Version());

    Matrix p{}, v{};
    for (unsigned i = 0; i < 4; ++i)
        p.m[i][i] = v.m[i][i] = 1.0f;
    perlin::gpu::ViewProjectionCache<Matrix> cache;
    uint64_t recomputed = 0;
    for (unsigned step = 0; step < 100000; ++step) {
        if (step % 101 == 0)
            p.m[rng() % 4][rng() % 4] = static_cast<float>(int(rng() % 200) - 100) * 0.125f;
        if (step % 67 == 0)
            v.m[rng() % 4][rng() % 4] = static_cast<float>(int(rng() % 200) - 100) * 0.125f;
        if (step == 55)
            v.m[0][1] = -0.0f;
        const uint64_t before = Matrix::products;
        const Matrix& actual = cache.Get(p, v);
        recomputed += Matrix::products - before;
        const auto expected = p * v;
        CHECK(std::memcmp(&actual, &expected, sizeof(Matrix)) == 0);
    }
    CHECK(recomputed < 3000);
    std::printf("200000 uniform revision comparisons; 100000 view matrix comparisons (%llu products)\n",
                static_cast<unsigned long long>(recomputed));
}
