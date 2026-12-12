#include "client/systems/model/ProjectileMotion.hpp"
#include "world/movement/PlayerPhysics.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace perlin::entity::motion;
using Vec = glm::dvec3;
static bool approxEqual(double a, double b, double eps = 1e-9) {
    return std::abs(a - b) < eps;
}
int main() {
    const auto arrow = *Profile("minecraft:arrow"), pearl = *Profile("minecraft:ender_pearl"),
               trident = *Profile("minecraft:thrown_trident"), spit = *Profile("minecraft:llama_spit");
    assert(approxEqual(arrow.gravity, .05) && approxEqual(pearl.gravity, .025) &&
           approxEqual(pearl.airDrag, 1));
    assert(approxEqual(trident.gravity, .10) && approxEqual(trident.liquidDrag, .99) &&
           approxEqual(spit.gravity, .06));
    assert(approxEqual(Profile("minecraft:xp_bottle")->gravity, .05));
    assert(approxEqual(Profile("minecraft:wind_charge_projectile")->gravity, 0));
    assert(!Profile("minecraft:tnt") && !Profile("minecraft:player"));
    for (const auto profile : {arrow, pearl, trident, spit})
        for (const bool wet : {false, true}) {
            for (int ticks = 1; ticks <= 10; ++ticks) {
                Vec vel{1.5, .8, -.4}, delta{};
                for (int i = 0; i < ticks; ++i) {
                    delta = delta + vel;
                    vel = AdvanceVelocity(vel, profile, wet, false);
                }
                Vec recovered = EndVelocity(delta, ticks, profile, wet ? ~0u : 0u);
                assert(glm::length(vel - recovered) < 1e-6);
            }
        }
    const auto javaPearl = *Profile("minecraft:ender_pearl", true);
    const auto javaBottle = *Profile("minecraft:xp_bottle", true);
    const auto javaPotion = *Profile("minecraft:splash_potion", true);
    assert(approxEqual(javaPearl.gravity, .03f) && approxEqual(javaPearl.airDrag, .99f) &&
           approxEqual(javaPearl.liquidDrag, .8f));
    assert(approxEqual(javaBottle.gravity, .07f) && approxEqual(javaPotion.gravity, .05f));
    for (const auto profile : {javaPearl, javaBottle, javaPotion, *Profile("minecraft:arrow", true)})
        for (bool wet : {false, true}) {
            Vec v{.7, .2, -.3}, delta{};
            for (int i = 0; i < 8; ++i) {
                delta = delta + v;
                v = AdvanceVelocity(v, profile, wet, true);
            }
            const auto reconstructed = EndVelocity(delta, 8, profile, wet ? ~0u : 0u);
            assert(approxEqual(v.x, reconstructed.x) && approxEqual(v.y, reconstructed.y) &&
                   approxEqual(v.z, reconstructed.z));
        }
    // A fast projectile can't jump past a one-eighth-block-wide obstacle.
    auto wall = [](Vec p) {
        return p.x >= 1.0 && p.x <= 1.125;
    };
    assert(approxEqual(SweepFraction(Vec{0, 0, 0}, Vec{3.15, 0, 0}, wall) * 3.15, 1.0, 0.0001));
    // TNT lands on a floor or slab without tunnelling into or through it.
    for (double floor : {0.0, 0.5, 1.0}) {
        auto ground = [=](Vec p) {
            return p.y < floor;
        };
        double f = SweepFraction(Vec{0, 4, 0}, Vec{0, -9, 0}, ground);
        assert(4 - 9 * f >= floor && approxEqual(4 - 9 * f, floor, 0.0001));
    }
    for (double floor : {0.0, 0.5, 1.0, 1.5}) {
        for (double overlap : {0.01, 0.51, 0.97}) {
            Vec p{0.5, floor - overlap, 0.5};
            assert(ResolveSupportOverlap(p, [=](Vec at) {
                return at.y < floor;
            }));
            assert(p.y >= floor && approxEqual(p.y, floor, 0.00001));
        }
    }
    Vec tight{0.5, 0.97, 0.5};
    assert(ResolveSupportOverlap(tight, [](Vec p) {
        return p.y < 1 || p.y + 0.98 > 2;
    }));
    assert(tight.y >= 1 && approxEqual(tight.y, 1, 1e-5));
    // No collision-free interval within the repair bound: do not jump upward.
    Vec blocked{0.5, -2.0, 0.5};
    assert(!ResolveSupportOverlap(blocked, [](Vec) {
        return true;
    }) && blocked.y == -2.0);
    for (float scale : {1.0f, 1.1f, 1.3f})
        assert(approxEqual(BlockCentreAboveFeet(scale) - scale * .5, 0));
    // A mixed interval cannot be inverted with the last drag applied to every step.
    const Vec delta{1.0 + 0.99 + 0.594, -0.05 - 0.08, 0.0};
    const auto mixed = EndVelocity(delta, 3, arrow, 0b010);
    assert(approxEqual(mixed.x, 0.58806) && approxEqual(mixed.y, -0.1292));
    const auto dragon = *Profile("minecraft:dragon_fireball");
    assert(AdvanceVelocity({1, 0, 0}, dragon, true, false).x == 0.6f);
    assert(AdvanceVelocity({1, 0, 0}, *Profile("minecraft:fireball"), true, false).x == 1);
    assert(AdvanceVelocity({1, 0, 0}, *Profile("minecraft:small_fireball"), true, false).x == 1);
    // Air, a wet edge at negative coordinates and a lava cell.
    Terrain terrain{{}, [](int x, int y, int z) {
                        perlin::physics::BlockShape shape;
                        if (y == 0 && z == 0)
                            shape.fluid = x == -1 ? 1 : x == 1 ? 2 : 0;
                        if (x == -2 && y == 0 && z == 0)
                            shape.boxes.push_back({0, 0, 0, 1, 1, 1});
                        if (x == 2 && y == 0 && z == 0)
                            shape.boxes.push_back({0, 0, 0, 0.125, 1.5, 1});
                        return shape;
                    }};
    assert(terrain.InWater({0.1, 0.5, 0.5}, 0.125, 0.25));
    assert(!terrain.InWater({0.125, 0.5, 0.5}, 0.125, 0.25));
    assert(!terrain.InWater({1.5, 0.5, 0.5}, 0.125, 0.25));
    assert(!terrain.InWater({-0.5, 0.9, 0.5}, 0.125, 0.25));
    assert(terrain.Trace({0, 1.25, 0.5}, {4, 0, 0}) == 0.5);
    assert(!terrain.Trace({2, 1.25, 0.5}, {-1, 0, 0}));
    assert(!terrain.Trace({0, 1.5, 0.5}, {4, 0, 0}));
    assert(terrain.Trace({0, 0.5, 0.5}, {-1, 0, 0}) == 1.0);
    assert(!terrain.Trace({-1, 0.5, 0.5}, {1, 0, 0}));
    assert(!terrain.Trace({-1.5, 0.5, 0.5}, {}));
    assert(kMaxPredictionTicks >= 8);
    std::puts("projectile_motion_selftest ok");
}
