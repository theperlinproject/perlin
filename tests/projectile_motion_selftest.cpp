#include "client/systems/model/ProjectileMotion.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace perlin::entity::motion;
struct Vec {
    double x, y, z;
    Vec& operator*=(double n) {
        x *= n;
        y *= n;
        z *= n;
        return *this;
    }
    Vec operator*(double n) const {
        return {x * n, y * n, z * n};
    }
    Vec operator+(Vec b) const {
        return {x + b.x, y + b.y, z + b.z};
    }
};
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
                    vel = AdvanceVelocity(vel, profile, wet);
                }
                Vec recovered = EndVelocity(delta, ticks, profile, wet);
                assert(approxEqual(vel.x, recovered.x) && approxEqual(vel.y, recovered.y) &&
                       approxEqual(vel.z, recovered.z));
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
                v = AdvanceVelocity(v, profile, wet);
            }
            const auto reconstructed = EndVelocity(delta, 8, profile, wet);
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
    // No collision-free interval within the repair bound: do not jump upward.
    Vec blocked{0.5, -2.0, 0.5};
    assert(!ResolveSupportOverlap(blocked, [](Vec) {
        return true;
    }) && blocked.y == -2.0);
    for (float scale : {1.0f, 1.1f, 1.3f})
        assert(approxEqual(BlockCentreAboveFeet(scale) - scale * .5, 0));
    assert(kMaxPredictionTicks >= 8);
    std::puts("projectile_motion_selftest ok");
}
