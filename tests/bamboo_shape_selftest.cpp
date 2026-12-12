#include "world/movement/BambooShape.hpp"
#include "world/movement/PlayerPhysics.hpp"

#include <cmath>
#include <cstdio>

using namespace perlin::physics;

int main() {
    unsigned cases = 0;
    const auto close = [](double a, double b) {
        return std::abs(a - b) < 1e-7;
    };
    // The embedded Bedrock selection table records a stalk sampled at the origin.
    const auto origin = bds::GenerateBlockOffset(kBambooOffset, {0, 0, 0});
    if (!close(kBambooMin + origin.x, 0.3166666626930237) ||
        !close(kBambooMin + origin.z, 0.38333332538604736)) {
        std::fprintf(stderr, "Bamboo offset differs from origin selection reference\n");
        return 1;
    }
    for (bool thick : {false, true}) {
        const double width = BambooWidth(thick);
        if (width != (thick ? 3.0 / 16.0 : 2.0 / 16.0))
            return 1;
        BlockShape shape;
        shape.randomOffset = kBambooOffset;
        shape.boxes.push_back({kBambooMin, 0, kBambooMin, kBambooMin + width, 1, kBambooMin + width});
        for (int x = -97; x <= 97; x += 3) {
            for (int z = -129; z <= 129; z += 5) {
                for (int y : {-64, 0, 64, 319}) {
                    const auto collisionOffset = shape.OffsetAt(x, y, z);
                    const auto modelOffset = BambooModelOffset({x, y, z}, thick);
                    const auto worldLocal =
                        shape.boxes.front().Offset(collisionOffset.x, collisionOffset.y, collisionOffset.z);
                    // Java's centered baked stalk is [7,9]/16 or [6.5,9.5]/16.
                    const double javaMin = 0.5 - width * 0.5;
                    const double javaMax = 0.5 + width * 0.5;
                    if (!close(worldLocal.x0, javaMin + modelOffset.x) ||
                        !close(worldLocal.z0, javaMin + modelOffset.z) ||
                        !close(worldLocal.x1, javaMax + modelOffset.x) ||
                        !close(worldLocal.z1, javaMax + modelOffset.z) || worldLocal.y0 != 0 ||
                        worldLocal.y1 != 1 || modelOffset.y != 0 ||
                        !close(collisionOffset.x, shape.OffsetAt(x, y + 1, z).x) ||
                        !close(collisionOffset.z, shape.OffsetAt(x, y + 1, z).z)) {
                        std::fprintf(stderr, "Bamboo shape mismatch at %d %d %d (%s)\n", x, y, z,
                                     thick ? "thick" : "thin");
                        return 1;
                    }
                    ++cases;
                }
            }
        }
    }
    std::printf("Bamboo collision/model alignment: %u cases passed\n", cases);
}
