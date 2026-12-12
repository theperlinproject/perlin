#include "client/systems/renderer/gpu/ModBindingCache.hpp"

#include <cstdio>

int main() {
    using perlin::gpu::ModBindingCache;
    ModBindingCache cache;
    int failures = 0;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #c);                                             \
            ++failures;                                                                                      \
        }                                                                                                    \
    } while (0)
    CHECK(cache.Pipeline(1));
    CHECK(cache.Uniform(2, 256));
    CHECK(cache.Textures(3));
    CHECK(cache.Storage(4));
    CHECK(cache.Vertex(0, 5, 0));
    CHECK(cache.Vertex(1, 5, 0));
    CHECK(cache.Index(6, 0, false));
    for (int i = 0; i < 100000; ++i) {
        CHECK(!cache.Pipeline(1));
        CHECK(!cache.Uniform(2, 256));
        CHECK(!cache.Textures(3));
        CHECK(!cache.Storage(4));
        CHECK(!cache.Vertex(0, 5, 0));
        CHECK(!cache.Index(6, 0, false));
    }
    CHECK(cache.Uniform(2, 512));
    CHECK(cache.Uniform(9, 512));
    CHECK(cache.Textures(11));
    CHECK(cache.Storage(12));
    CHECK(cache.Vertex(0, 5, 64));
    CHECK(cache.Vertex(0, 7, 64));
    CHECK(cache.Index(6, 0, true));
    CHECK(cache.Index(6, 4, true));
    CHECK(cache.Pipeline(10));
    CHECK(cache.Uniform(9, 512));
    CHECK(cache.Textures(11));
    CHECK(cache.Storage(12));
    CHECK(cache.Vertex(0, 7, 64));
    CHECK(cache.Index(6, 4, true));
    cache.Reset();
    CHECK(cache.Pipeline(10));
    CHECK(cache.Uniform(9, 512));
    CHECK(cache.Textures(11));
    CHECK(cache.Storage(12));
    CHECK(cache.Vertex(0, 7, 64));
    CHECK(cache.Index(6, 4, true));
    if (failures == 0)
        std::puts(
            "Binding cache: 100,000 repeated draws, changed bindings, pipeline switches and pass reset passed");
    return failures ? 1 : 0;
}
