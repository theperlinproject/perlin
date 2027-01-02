#include "client/systems/player/system/java/WaterSystem.hpp"

#include "world/movement/java/1.20.1/Physics.hpp"

namespace perlin::movement {
    namespace {
        using namespace physics::java189;

        struct Water {
            bool touched = false;
            Flow current;
        };

        // Compares whole cells with the body, not the height of the surface.
        Water sense(const physics::World& blocks, const physics::Box& body) {
            Water water;
            constexpr double vertical = .4f;
            const physics::Box wet{body.x0 + .001, body.y0 + vertical + .001, body.z0 + .001,
                                   body.x1 - .001, body.y1 - vertical - .001, body.z1 - .001};
            const int top = Floor(wet.y1 + 1);
            const int x0 = Floor(wet.x0), x1 = Floor(wet.x1 + 1);
            const int z0 = Floor(wet.z0), z1 = Floor(wet.z1 + 1);
            // Legacy World.handleMaterialAcceleration checks the inclusive
            // chunk range before sampling the half-open volume.
            for (int cx = x0 >> 4; cx <= (x1 >> 4); ++cx)
                for (int cz = z0 >> 4; cz <= (z1 >> 4); ++cz)
                    if (!blocks.CollisionChunkReady(cx, cz))
                        return water;
            for (int x = x0; x < x1; ++x) {
                for (int y = Floor(wet.y0); y < top; ++y) {
                    for (int z = z0; z < z1; ++z) {
                        const auto cell = blocks.Query(x, y, z);
                        if (cell.fluid != 1) {
                            continue;
                        }
                        const auto depth = cell.fluidDepth;
                        const double surface =
                            static_cast<float>(y + 1) - (depth >= 8 ? 1.f : depth + 1.f) / 9.f;
                        if (top < surface) {
                            continue;
                        }
                        water.touched = true;
                        const Flow flow = WaterFlow(blocks, x, y, z, depth);
                        water.current.x += flow.x;
                        water.current.y += flow.y;
                        water.current.z += flow.z;
                    }
                }
            }
            return water;
        }

        void soak(physics::State& state, const Water& water, bool pushed) {
            state.inWater = water.touched;
            if (!water.touched) {
                return;
            }
            state.fallDistance = 0;
            if (pushed) {
                const Flow flow = Normalize(water.current);
                state.vx += flow.x * .014;
                state.vy += flow.y * .014;
                state.vz += flow.z * .014;
            }
        }
    }

    void rememberJavaFlight(Query<Has<Flying>> flyers, Change<FlewAtTickStart> flew) {
        flew.clear();
        for (const auto [actor] : flyers.each()) {
            flew.put(actor);
        }
    }

    void senseJava189Water(JavaWalkers<ReadWrite<physics::State>, Maybe<FlewAtTickStart, Flying>> walkers,
                           Shared<JavaTerrain> terrain, Change<TravelsInWater> travels) {
        travels.clear();
        for (const auto [actor, state] : walkers.each()) {
            soak(state, sense(terrain->cells, Body(state)), !walkers.has<FlewAtTickStart>(actor));
            travels.set(actor, state.inWater && !walkers.has<Flying>(actor));
        }
    }

    void enterJava189Water(JavaWalkers<ReadWrite<physics::State>, Without<Spectator>, Maybe<Flying>> walkers,
                           Shared<JavaTerrain> terrain) {
        for (const auto [actor, state] : walkers.each()) {
            if (!state.inWater) {
                soak(state, sense(terrain->cells, Body(state)), !walkers.has<Flying>(actor));
            }
        }
    }

    void
    senseJava1201Water(JavaWalkers<ReadWrite<physics::State>, ReadWrite<FluidDepth>, Maybe<Flying>> walkers,
                       Shared<JavaTerrain> terrain, Change<TravelsInWater> travels) {
        travels.clear();
        for (const auto [actor, state, depth] : walkers.each()) {
            depth.water = 0;
            if (!walkers.has<Flying>(actor)) {
                const auto water =
                    physics::java1201::TouchFluid(terrain->cells, Body(state), 1, 0.014, state.vx, state.vz);
                if (water.touched) {
                    state.vx += water.push.x;
                    state.vy += water.push.y;
                    state.vz += water.push.z;
                    state.fallDistance = 0;
                }
                depth.water = water.depth;
            }
            state.inWater = depth.water > 0;
            travels.set(actor, state.inWater);
        }
    }

    void sinkInJava1201Water(
        JavaWalkers<ReadWrite<physics::State>, Read<SneakInput>, Has<TravelsInWater>> swimmers) {
        for (const auto [actor, state, sneak] : swimmers.each()) {
            if (sneak.held) {
                state.vy -= 0.04f;
            }
        }
    }
}
