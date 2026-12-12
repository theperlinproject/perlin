#pragma once
#include "world/movement/PlayerPhysics.hpp"
#include "world/movement/PerlinScaffolding.hpp"
#include "world/movement/PerlinPowderSnow.hpp"
#include "world/movement/PerlinFallDistance.hpp"
#include "world/movement/PerlinStatusEffect.hpp"

#include <cmath>
#include <bit>
#include <cstdio>
#include <functional>

using namespace perlin::physics;

extern int failures;
#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);                                         \
            failures++;                                                                                      \
        }                                                                                                    \
    } while (0)

struct TestWorld : World {
    std::function<BlockShape(int, int, int)> fn;
    std::function<bool(int, int)> ready;
    bds::TerrainHeightLimits limits;
    BlockShape Query(int x, int y, int z) const override;
    bool CollisionChunkReady(int x, int z) const override;
    bds::TerrainHeightLimits CollisionHeightLimits() const override;
};

bool Near(double a, double b, double eps);
BlockShape Full();
BlockShape Slab(double h);
void CheckFluidAndFlight();
void CheckWorldMovement();
