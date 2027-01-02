#pragma once

#include "client/systems/actor/ActorReader.hpp"
#include "client/systems/actor/component/shared/BlockCollision.hpp"
#include "client/systems/actor/component/shared/Boss.hpp"
#include "client/systems/actor/component/shared/Collected.hpp"
#include "client/systems/actor/component/shared/Corpse.hpp"
#include "client/systems/actor/component/shared/Death.hpp"
#include "client/systems/actor/component/shared/Falling.hpp"
#include "client/systems/actor/component/shared/Interpolation.hpp"
#include "client/systems/actor/component/shared/ServerPose.hpp"
#include "client/systems/actor/component/shared/Squish.hpp"
#include "client/systems/actor/system/bedrock/ActorTick.hpp"
#include "client/systems/actor/system/java/ActorTick.hpp"
#include "client/systems/actor/system/shared/FallingMotion.hpp"

namespace perlin::entity {
    struct EntityTracker::ActorRegistry {
        entt::registry world;
        ActorReader<ActorCore, ActorExtras> reader{world};
        std::span<const ecs::System> systems = bedrockActorSystems();
        bool release189 = false;
        std::unordered_map<uint64_t, entt::entity> byRuntime;
        std::shared_ptr<const std::vector<uint64_t>> runtimeIds;
        std::unordered_map<int64_t, uint64_t> byUnique;
        std::unordered_map<int64_t, int64_t> pendingRides;
        struct {
            uint64_t runtimeId = 0;
            glm::dvec3 feet{0.0};
        } viewer;

        ActorRegistry() {
            world.ctx().emplace<BlockCollision>();
        }

        entt::entity find(uint64_t runtimeId) const {
            const auto it = byRuntime.find(runtimeId);
            return it != byRuntime.end() ? it->second : entt::null;
        }

        entt::entity findUnique(int64_t uniqueId) const {
            const auto it = byUnique.find(uniqueId);
            return it != byUnique.end() ? find(it->second) : entt::null;
        }

        template <class Component> void set(entt::entity actor, bool on) {
            ecs::Change<Component>(world).set(actor, on);
        }

        // Every actor in the order of the runtime map.
        const std::vector<entt::entity>& ordered() {
            if (order.size() != byRuntime.size()) {
                order.clear();
                order.reserve(byRuntime.size());
                for (const auto& [id, actor] : byRuntime) {
                    order.push_back(actor);
                }
            }
            return order;
        }

        // A conservative subset for ordinary movement.
        const std::vector<entt::entity>& solid() {
            if (solidDirty) {
                solids.clear();
                for (const auto actor : ordered()) {
                    const auto& e = world.get<Actor>(actor);
                    if (e.Has(flag::Stackable) || e.type == "minecraft:falling_block" ||
                        e.type == "minecraft:cushion" || e.type == "minecraft:boat") {
                        solids.push_back(actor);
                    }
                }
                solidDirty = false;
            }
            return solids;
        }

        void solidChanged() {
            solidDirty = true;
        }

        void assignType(entt::entity actor, const std::string& type) {
            world.get<Actor>(actor).type = type;
            const bool slime =
                type == "minecraft:slime" || type == "minecraft:magma_cube" || type.ends_with(":sulfur_cube");
            set<Squish>(actor, slime);
            set<SquishView>(actor, slime);
            set<Rowing>(actor, type == "minecraft:boat" || type == "minecraft:chest_boat");
            const bool dragon = type == "minecraft:ender_dragon";
            set<Boss>(actor, type == "minecraft:wither" || dragon);
            set<FlightHistory>(actor, dragon);
            attachAnimalPose(actor, type);
        }

        void attachAnimalPose(entt::entity actor, std::string_view type) {
            if (type.starts_with("minecraft:"))
                type.remove_prefix(10);
            const auto is = [type](std::initializer_list<std::string_view> names) {
                return std::ranges::find(names, type) != names.end();
            };
            const bool horse = is({"horse", "donkey", "mule", "skeleton_horse", "zombie_horse"});
            const bool fish = is({"cod", "salmon", "tropicalfish", "pufferfish"});
            set<WingFlap>(actor, is({"chicken", "ender_dragon", "parrot"}));
            set<LieDown>(actor, type == "cat");
            set<FishSwim>(actor, fish);
            set<SquidSwim>(actor, type.ends_with("squid"));
            set<WolfPose>(actor, type == "wolf");
            set<PandaPose>(actor, type == "panda");
            set<StandUp>(actor, horse || type == "polar_bear");
            set<HorseTail>(actor, horse);
            set<Grazing>(actor, type == "sheep");
            set<RaisedArms>(actor, is({"villager", "villager_v2", "wandering_trader"}));
            set<RailRide>(actor, type.ends_with("minecart"));
            set<BoatStroke>(actor, is({"boat", "chest_boat"}));
            set<VehicleHit>(actor, type.ends_with("minecart") || type == "armor_stand" ||
                                       type == "boat" || type == "chest_boat");
            set<Immersion>(actor, fish || type.ends_with("squid") || type.contains(':') ||
                                      is({"axolotl", "camel", "camel_husk", "elder_guardian", "frog",
                                          "guardian", "tadpole", "turtle"}));
        }

        template <class Visit> void visitBosses(Visit&& visit) {
            const auto bosses = world.view<Boss>();
            if (bosses.size() == 1) {
                visit(bosses.front());
            } else if (!bosses.empty()) {
                // HUD ties use the runtime map order.
                for (const auto actor : ordered()) {
                    if (bosses.contains(actor)) {
                        visit(actor);
                    }
                }
            }
        }

        template <class Change> void eachPose(entt::entity actor, Change&& change) {
            if (auto* server = world.try_get<ServerPose>(actor)) {
                change(*server);
            }
            if (auto* motion = world.try_get<Interpolation>(actor)) {
                change(motion->target);
                if (motion->queued) {
                    change(*motion->queued);
                }
            }
        }

        void turnHead(entt::entity actor, float yaw) {
            world.get<Transform>(actor).headYaw = yaw;
            eachPose(actor, [yaw](ActorPose& pose) {
                pose.headYaw = yaw;
            });
        }

        void place(entt::entity actor, const ActorPose& pose) {
            world.get<Transform>(actor) = {pose};
            world.get<PreviousTransform>(actor).set(pose);
        }

        void settleTnt(entt::entity actor) {
            auto* falling = world.try_get<Falling>(actor);
            if (!falling || !falling->tnt) {
                return;
            }
            const auto& blocks = world.ctx().get<BlockCollision>();
            const auto* box = world.try_get<CollisionBox>(actor);
            auto& transform = world.get<Transform>(actor);
            if (blocks.terrain.Ready(transform.pos, transform.pos, fallingHalfWidth(box))) {
                liftOutOfBlocks(transform, world.get<PreviousTransform>(actor), world.get<Velocity>(actor),
                                box, *falling, blocks);
            }
        }

        // An existing actor keeps its place in the runtime map.
        entt::entity create(uint64_t runtimeId) {
            auto& actor = byRuntime.try_emplace(runtimeId, entt::null).first->second;
            if (actor != entt::null) {
                world.destroy(actor);
            }
            actor = world.create();
            world.emplace<Actor>(actor).runtimeId = runtimeId;
            world.emplace<Transform>(actor);
            world.emplace<PreviousTransform>(actor);
            world.emplace<Velocity>(actor);
            world.emplace<MoveSerial>(actor);
            world.emplace<OnGround>(actor);
            changed();
            return actor;
        }

        // A server spawn replaces the actor unless it describes the same one again.
        entt::entity spawn(uint64_t runtimeId, int64_t uniqueId, const std::string& type,
                           const std::string& uuid = {});

        void destroy(entt::entity actor) {
            const auto& e = world.get<Actor>(actor);
            if (const auto it = byUnique.find(e.uniqueId);
                it != byUnique.end() && it->second == e.runtimeId) {
                byUnique.erase(it);
            }
            byRuntime.erase(e.runtimeId);
            world.destroy(actor);
            changed();
        }

        void clear() {
            byRuntime.clear();
            byUnique.clear();
            pendingRides.clear();
            world.clear();
            world.storage<Actor>().shrink_to_fit();
            world.storage<Collected>().shrink_to_fit();
            changed();
            order.shrink_to_fit();
            solids.shrink_to_fit();
        }

        void markDying(entt::entity actor, double now) {
            // Bedrock cushions break in place even when the server sends a mob death event.
            const bool cushion =
                world.get<Actor>(actor).type == "minecraft:cushion" && !world.all_of<JavaMotion>(actor);
            if (!cushion && !world.all_of<Death>(actor)) {
                world.emplace<Death>(actor, now);
            }
        }

        void stepCorpses();
        void stepPickups();

        void revive(entt::entity actor) {
            world.remove<Death, Corpse>(actor);
        }

    private:
        std::vector<entt::entity> order, solids;
        bool solidDirty = true;

        void changed() {
            runtimeIds.reset();
            order.clear();
            solids.clear();
            solidDirty = true;
        }
    };
}
