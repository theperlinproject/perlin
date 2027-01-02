#include "client/systems/player/DrivenVehicle.hpp"

#include "client/systems/player/component/shared/Terrain.hpp"
#include "client/systems/player/VehiclePose.hpp"
#include "client/systems/player/system/bedrock/vehicle/VehicleTick.hpp"

#include <ranges>

namespace perlin::movement::vehicle {
    namespace {
        template <class Tick> void record(entt::registry& vehicles) {
            for (const auto [vehicle, history] : vehicles.view<TickHistory<Tick>>().each()) {
                history.record({.given = {vehicles, vehicle}, .after = {vehicles, vehicle}});
            }
        }

        template <class Tick> void stampLast(entt::registry& vehicles, uint64_t tick) {
            for (const auto [vehicle, history] : vehicles.view<TickHistory<Tick>>().each()) {
                if (!history.ticks.empty())
                    history.ticks.back().tick = tick;
            }
        }

        template <class Tick>
        bool replay(entt::registry& vehicles, const session::VehicleCorrection& server) {
            bool moved = false;
            for (const auto [vehicle, history] : vehicles.view<TickHistory<Tick>>().each()) {
                Tick* predicted = history.rewind(server.tick);
                if (!predicted) {
                    continue;
                }
                const decltype(predicted->after) present(vehicles, vehicle);
                predicted->after.restore(vehicles, vehicle);
                if (poseOf(vehicles, vehicle).agreesWith(server)) {
                    present.restore(vehicles, vehicle);
                    continue;
                }
                place(vehicles, vehicle, server);
                predicted->after = {vehicles, vehicle};
                for (Tick& later : history.ticks | std::views::drop(1)) {
                    later.given.restore(vehicles, vehicle);
                    tickVehicles(vehicles);
                    later.after = {vehicles, vehicle};
                }
                moved = true;
            }
            return moved;
        }
    }

    void drive(entt::registry& vehicles, const physics::World& world) {
        vehicles.ctx().insert_or_assign(Terrain{&world});
        tickVehicles(vehicles);
        record<BoatTick>(vehicles);
        record<HorseTick>(vehicles);
    }

    void stamp(entt::registry& vehicles, uint64_t tick) {
        stampLast<BoatTick>(vehicles, tick);
        stampLast<HorseTick>(vehicles, tick);
    }

    bool correct(entt::registry& vehicles, const session::VehicleCorrection& server,
                 const physics::World& world) {
        vehicles.ctx().insert_or_assign(Terrain{&world});
        const bool boat = replay<BoatTick>(vehicles, server);
        const bool horse = replay<HorseTick>(vehicles, server);
        return boat || horse;
    }

    void teleport(entt::registry& vehicles, const glm::vec3& position, float pitch, float yaw,
                  bool onGround) {
        for (const auto vehicle : vehicles.view<VehicleId>()) {
            if (auto* boat = vehicles.try_get<TickHistory<BoatTick>>(vehicle))
                boat->ticks.clear();
            if (auto* horse = vehicles.try_get<TickHistory<HorseTick>>(vehicle))
                horse->ticks.clear();
            const glm::vec3 velocity(poseOf(vehicles, vehicle).velocity);
            place(vehicles, vehicle,
                  {.pos = {position.x, position.y, position.z},
                   .delta = {velocity.x, velocity.y, velocity.z},
                   .rotation = {pitch, yaw},
                   .onGround = onGround});
        }
    }
}
