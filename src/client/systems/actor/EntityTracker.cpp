#include "world/movement/java/1.8.9/Physics.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include "client/systems/actor/ActorRegistry.hpp"
#include "client/systems/actor/component/bedrock/LightningLifetime.hpp"
#include "client/systems/actor/MobTypes.hpp"
#include "client/systems/actor/system/bedrock/BodySystem.hpp"
#include "client/systems/actor/component/java/ServerVehicle.hpp"
#include "client/systems/actor/component/shared/Projectile.hpp"
#include "client/systems/actor/ProjectileMotion.hpp"
#include "client/systems/actor/SpearTiming.hpp"
#include "client/systems/mods/ActorWatch.hpp"
#include "util/Angles.hpp"
#include "util/ThreadPool.hpp"
#include "util/SimClock.hpp"
#include "util/Strings.hpp"
#include "world/item/Potions.hpp"
#include "world/movement/StatusEffect.hpp"

#include <optional>

#include "client/systems/actor/EntityMotion.hpp"
namespace perlin::entity {
    namespace {
        double NowMs() {
            return std::chrono::duration<double, std::milli>(SimClock::Now().time_since_epoch()).count();
        }
        constexpr double kPickupMs = 160.0;
        constexpr double kDeathMs = 1100.0;
    }

    EntityTracker::EntityTracker() : actors(std::make_unique<ActorRegistry>()) {}
    EntityTracker::~EntityTracker() = default;

    void EntityTracker::Clear() {
        actors->clear();
        localServerAnimations.clear();
        localProperties = {};
        localSpearRecoil = {};
        localSpear = nullptr;
        localSpearSlot = -1;
        localEmote = {};
    }

    namespace {
        // Emotes run on this controller too, so an emote and a clip on it replace each other.
        constexpr std::string_view kEmoteController = "__runtime_controller";

        void Play(ServerAnimations& states, const std::shared_ptr<const ServerAnimation>& animation) {
            constexpr size_t maxStates = 32;
            std::erase_if(states, [&](const auto& state) {
                return state->controller == animation->controller && state->animation == animation->animation;
            });
            if (states.size() == maxStates)
                states.erase(states.begin());
            states.push_back(animation);
        }

        bool StartEmote(emotes::Playback& emote, emotes::Id id, ServerAnimations& states) {
            if (!emote.Start(id, SimClock::Now()))
                return false;
            if (std::ranges::contains(states, kEmoteController, &ServerAnimation::controller))
                Play(states, std::make_shared<const ServerAnimation>(
                                 ServerAnimation{.controller = std::string(kEmoteController)}));
            return true;
        }
    }

    void EntityTracker::PlayServerAnimation(std::span<const uint64_t> targets, uint64_t localRuntimeId,
                                            const std::shared_ptr<const ServerAnimation>& animation) {
        const bool endsEmote = animation->controller == kEmoteController;
        for (const uint64_t id : targets) {
            if (id != 0 && id == localRuntimeId) {
                Play(localServerAnimations, animation);
                if (endsEmote)
                    localEmote.Stop(SimClock::Now());
            } else if (const auto actor = actors->find(id); actor != entt::null) {
                Play(actors->world.get<Actor>(actor).serverAnimations, animation);
                if (auto* emoting = actors->world.try_get<Emoting>(actor); emoting && endsEmote)
                    emoting->emote.Stop(SimClock::Now());
            }
        }
    }

    uint32_t EntityTracker::StopServerClip(uint64_t id, uint64_t local, const std::string& animation,
                                           const std::string& controller) {
        auto remove = [&](ServerAnimations& clips) {
            return static_cast<uint32_t>(std::erase_if(clips, [&](const auto& clip) {
                return clip && clip->animation == animation && clip->controller == controller;
            }));
        };
        if (id == local)
            return remove(localServerAnimations);
        if (const auto actor = actors->find(id); actor != entt::null)
            return remove(actors->world.get<Actor>(actor).serverAnimations);
        return 0;
    }

    ServerAnimations EntityTracker::LocalServerAnimations() const {
        return localServerAnimations;
    }

    void EntityTracker::CopyLocalPresentation(Entity& self) const {
        self.serverAnimations = localServerAnimations;
        static_cast<Properties&>(self) = localProperties;
        self.emote = localEmote;
    }

    bool EntityTracker::StartLocalEmote(emotes::Id id) {
        return StartEmote(localEmote, id, localServerAnimations);
    }

    void EntityTracker::MoveLocalEmote(glm::dvec3 step) {
        localEmote.Move(step, SimClock::Now());
    }

    bool EntityTracker::StartRemoteEmote(uint64_t rid, emotes::Id id) {
        const auto actor = actors->find(rid);
        if (!rid || rid == selfRuntime || actor == entt::null ||
            actors->world.any_of<JavaMotion, Self, LocalOnly, Death>(actor))
            return false;
        auto& player = actors->world.get<Actor>(actor);
        return player.isPlayer &&
               StartEmote(actors->world.get_or_emplace<Emoting>(actor).emote, id, player.serverAnimations);
    }

    void EntityTracker::AttachSkin(Actor& e) {
        if (!e.isPlayer)
            return;
        const auto it = skins.find(e.uuid);
        if (it != skins.end())
            e.skin = it->second;
    }

    entt::entity EntityTracker::ActorRegistry::spawn(uint64_t rid, int64_t uid, const std::string& type,
                                                     const std::string& uuid) {
        solidChanged();
        if (const auto previous = findUnique(uid); previous != entt::null && previous != find(rid))
            destroy(previous);
        // A retained corpse has already been unindexed by Remove(). A new spawn
        // supersedes it, even when the server assigns a different runtime ID.
        for (const auto corpse : world.view<Corpse>()) {
            if (world.get<Actor>(corpse).uniqueId == uid) {
                destroy(corpse);
            }
        }
        if (const auto actor = find(rid); actor != entt::null) {
            const auto& e = world.get<Actor>(actor);
            if (e.uniqueId == uid && e.type == type && e.uuid == uuid &&
                !world.any_of<Death, LocalOnly>(actor))
                return actor;
            destroy(actor);
        }
        const auto actor = create(rid);
        auto& e = world.get<Actor>(actor);
        assignType(actor, type);
        e.uniqueId = uid;
        e.spawnSerial = NextSpawnSerial();
        if (const auto pending = pendingRides.find(uid); pending != pendingRides.end()) {
            e.vehicleUid = pending->second;
            pendingRides.erase(pending);
        }
        return actor;
    }

    void EntityTracker::AddPlayer(uint64_t rid, int64_t uid, const std::string& uuid, const std::string& name,
                                  glm::dvec3 feetPos, float pitch, float yaw, float headYaw, uint64_t flags,
                                  const std::string& mainHand, bool javaEdition) {
        auto& world = actors->world;
        const auto actor = actors->spawn(rid, uid, "minecraft:player", uuid);
        Actor& e = world.get<Actor>(actor);
        e.isPlayer = true;
        actors->set<JavaMotion>(actor, javaEdition);
        e.uuid = uuid;
        e.name = name;
        actors->place(actor, {feetPos, motion::SignedPitch(pitch), yaw, headYaw});
        world.remove<Interpolation, ServerPose>(actor);
        if (!e.flagsKnown || flags != 0)
            e.flags = flags;
        e.mainHand = mainHand;
        e.mainHandAux = 0;
        e.mainHandCrossbow = {};
        e.mainHandHeadTexture.clear();
        actors->set<Self>(actor, rid == selfRuntime && rid != 0);
        actors->revive(actor);
        ++world.get<MoveSerial>(actor).moveSerial;
        actors->byUnique[uid] = rid;
        AttachSkin(e);
    }

    void EntityTracker::AddEntity(uint64_t rid, int64_t uid, const std::string& type, glm::dvec3 feetPos,
                                  float pitch, float yaw, float headYaw, uint64_t flags, float scale,
                                  int variant, int markVariant, int color, bool javaEdition, bool betaWorld) {
        auto& world = actors->world;
        const auto actor = actors->spawn(rid, uid, type);
        Actor& e = world.get<Actor>(actor);
        actors->set<JavaMotion>(actor, javaEdition);
        if (!javaEdition && type == "minecraft:lightning_bolt") {
            const uint64_t tick = world.ctx().get<WorldClock>().ticks;
            (void)world.get_or_emplace<LightningLifetime>(actor, tick + LightningLifetime::maxTicks);
        }
        if (javaEdition && actors->release189) {
            const auto known = std::ranges::find(serverVehicles, type, &ServerVehicleType::type);
            if (known != std::end(serverVehicles))
                world.emplace_or_replace<ServerVehicle>(actor, known->vehicle);
        }
        if (const auto profile = motion::Profile(type, javaEdition, betaWorld)) {
            // AddActor can resynchronise an existing runtime ID.
            if (!javaEdition) {
                world.remove<Projectile, ProjectileView, OnGround>(actor);
                world.get<Velocity>(actor) = {};
            }
            const bool arrow = motion::IsArrow(type);
            world.get_or_emplace<Projectile>(
                actor, Projectile{.profile = *profile,
                                  .arrow = arrow,
                                  .sticks = arrow || type == "minecraft:thrown_trident"});
            world.get_or_emplace<ProjectileView>(actor);
        }
        const bool tnt = type == "minecraft:tnt";
        if (tnt)
            world.get_or_emplace<Fuse>(actor, 80);
        if (tnt || type == "minecraft:falling_block") {
            world.emplace_or_replace<Falling>(actor, Falling{.tnt = tnt,
                                                             .gravityFirst = tnt && !javaEdition,
                                                             .heardFromServer = true,
                                                             .lastServer = feetPos});
            world.remove<OnGround>(actor);
        }
        e.isPlayer = type == "minecraft:player";
        const ActorPose pose{feetPos, motion::SignedPitch(pitch), yaw, headYaw};
        actors->place(actor, pose);
        world.remove<Interpolation>(actor);
        world.emplace_or_replace<ServerPose>(actor, pose);
        if (!e.flagsKnown || flags != 0)
            e.flags = flags;
        e.scale = scale;
        e.variant = variant;
        e.markVariant = markVariant;
        e.color = color;
        if (!javaEdition) {
            actors->settleTnt(actor);
            if (TurnsItsBody(type)) {
                world.emplace_or_replace<MobMotion>(actor, MobMotion{.bodyYaw = yaw, .prevBodyYaw = yaw});
                world.emplace_or_replace<BodyControl>(actor, HurriesWhile(type));
            }
        }
        ++world.get<MoveSerial>(actor).moveSerial;
        actors->revive(actor);
        actors->byUnique[uid] = rid;
    }

    void EntityTracker::AddItem(uint64_t rid, int64_t uid, glm::dvec3 pos, const std::string& name, int count,
                                int aux, uint32_t blockRuntimeId, bool enchanted,
                                const std::string& headTexture, const ArmorTrim& trim) {
        auto& world = actors->world;
        const auto actor = actors->spawn(rid, uid, "minecraft:item");
        Actor& e = world.get<Actor>(actor);
        e.isItem = true;
        world.get<Transform>(actor).pos = world.get<PreviousTransform>(actor).prevPos = pos;
        e.itemName = name;
        e.itemHeadTexture = headTexture;
        e.itemCount = count;
        e.itemAux = aux;
        e.itemBlock = blockRuntimeId;
        e.itemEnchanted = enchanted;
        e.itemTrim = trim;
        e.scale = 1.0f;
        ++world.get<MoveSerial>(actor).moveSerial;
        actors->byUnique[uid] = rid;
        world.remove<Collected>(actor);
    }

    bool EntityTracker::UpsertLocalActor(uint64_t rid, const LocalActor& local) {
        if (!IsLocalActorId(rid) || !ValidLocalActor(local))
            return false;
        auto& world = actors->world;
        const auto uid = static_cast<int64_t>(rid);
        auto actor = actors->find(rid);
        if ((actor != entt::null && !world.all_of<LocalOnly>(actor)) ||
            (actors->byUnique.contains(uid) && actors->byUnique.at(uid) != rid))
            return false;
        const bool fresh = actor == entt::null || world.get<Actor>(actor).type != local.type;
        if (fresh) {
            actor = actors->create(rid);
            actors->assignType(actor, local.type);
            world.get<Actor>(actor).spawnSerial = NextSpawnSerial();
        }
        Actor& e = world.get<Actor>(actor);
        e.uniqueId = uid;
        const ActorPose pose{{local.x, local.y, local.z}, local.pitch, local.yaw, local.headYaw};
        auto& transform = world.get<Transform>(actor);
        world.get<PreviousTransform>(actor).set(fresh ? pose : transform);
        transform = {pose};
        e.variant = local.variant;
        e.markVariant = local.markVariant;
        e.color = local.color;
        e.scale = local.scale;
        e.nameTag = local.nameTag;
        e.alwaysShowNameTag = true;
        actors->set<OnGround>(actor, local.onGround);
        world.get_or_emplace<LocalOnly>(actor).molangVariables.assignSorted(local.variables);
        ++world.get<MoveSerial>(actor).moveSerial;
        world.remove<Interpolation, ServerPose>(actor);
        // Local actors are visual only: they cannot be raycast, attacked or ridden on the server.
        world.emplace_or_replace<CollisionBox>(actor, 0.0f, 0.0f);
        actors->byUnique[uid] = rid;
        return true;
    }

    bool EntityTracker::RemoveLocalActor(uint64_t rid) {
        const auto actor = actors->find(rid);
        if (actor == entt::null || !actors->world.all_of<LocalOnly>(actor))
            return false;
        actors->destroy(actor);
        return true;
    }

    void EntityTracker::RemoveRuntime(uint64_t rid) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->destroy(actor);
    }

    void EntityTracker::Remove(int64_t uid) {
        std::erase_if(actors->pendingRides, [uid](const auto& ride) {
            return ride.first == uid || ride.second == uid;
        });
        const auto actor = actors->findUnique(uid);
        if (actor == entt::null || actors->world.all_of<Collected>(actor))
            return;
        for (const auto [rider, seated] : actors->world.view<Actor>().each())
            if (uid != 0 && seated.vehicleUid == uid)
                seated.vehicleUid = 0;

        const auto* death = actors->world.try_get<Death>(actor);
        if (death && NowMs() < death->startMs + kDeathMs) {
            actors->byUnique.erase(uid);
            actors->world.emplace_or_replace<Corpse>(actor);
            return;
        }
        actors->destroy(actor);
    }

    void EntityTracker::ActorRegistry::stepCorpses() {
        for (const auto corpse : world.view<Corpse>()) {
            if (NowMs() >= world.get<Death>(corpse).startMs + kDeathMs) {
                destroy(corpse);
            }
        }
    }

    void EntityTracker::SetVehicle(int64_t riderUid, int64_t vehicleUid,
                                   std::optional<JavaPassengerSeat> seat) {
        const auto rider = actors->findUnique(riderUid);
        if (rider == entt::null)
            return;

        auto& e = actors->world.get<Actor>(rider);
        e.vehicleUid = vehicleUid;
        e.javaSeat = seat;
    }

    void EntityTracker::SetBedrockVehicle(int64_t riderUid, int64_t vehicleUid) {
        if (const auto rider = actors->findUnique(riderUid); rider != entt::null) {
            actors->world.get<Actor>(rider).vehicleUid = vehicleUid;
        } else if (vehicleUid == 0) {
            actors->pendingRides.erase(riderUid);
        } else {
            // Spawn packets may carry links before their riders have arrived.
            if (actors->pendingRides.size() >= 4096)
                actors->pendingRides.clear();
            actors->pendingRides[riderUid] = vehicleUid;
        }
    }

    void EntityTracker::SetRiderSeatOffset(uint64_t rid, const std::array<float, 3>& offset) {
        auto* e = FindActor(rid);
        if (!e)
            return;
        // A player that has not sat yet arrives with an empty seat. A mob can have its seat at the origin.
        if (e->isPlayer && offset == std::array<float, 3>{})
            e->riderSeatOffset.reset();
        else
            e->riderSeatOffset = offset;
    }

    void EntityTracker::ApplyRiderRotation(uint64_t rid, const BedrockRiderRotation& rotation) {
        if (auto* e = FindActor(rid); e && e->isPlayer)
            e->riderRotation.Merge(rotation);
    }

    Actor* EntityTracker::FindActor(uint64_t rid) {
        const auto actor = actors->find(rid);
        return actor != entt::null ? &actors->world.get<Actor>(actor) : nullptr;
    }

    void EntityTracker::SetFlags(uint64_t rid, uint64_t flags) {
        if (auto* entity = FindActor(rid)) {
            if ((entity->flags ^ flags) & flag::Stackable)
                actors->solidChanged();
            entity->flags = flags;
            entity->flagsKnown = true;
        }
    }

    void EntityTracker::SetFlagsExtended(uint64_t rid, uint64_t flags) {
        if (auto* entity = FindActor(rid))
            entity->flagsExtended = flags;
    }

    void EntityTracker::SetCrawling(uint64_t rid, bool crawling) {
        if (auto* entity = FindActor(rid))
            entity->crawling = crawling;
    }

    void EntityTracker::SetCrystalBeam(uint64_t rid, const glm::ivec3& target) {
        if (auto* e = FindActor(rid); e && e->type == "minecraft:ender_crystal")
            e->beamTarget = target;
    }

    void EntityTracker::SetScale(uint64_t rid, float scale) {
        if (auto* entity = FindActor(rid))
            entity->scale = scale;
    }

    void EntityTracker::SetBoundingBox(uint64_t rid, float width, float height) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& box = actors->world.get_or_emplace<CollisionBox>(actor);
        if (width >= 0.0f)
            box.boxWidth = width;
        if (height >= 0.0f)
            box.boxHeight = height;
    }

    void EntityTracker::SetNameTag(uint64_t rid, const std::string& nameTag) {
        if (auto* entity = FindActor(rid))
            entity->nameTag = nameTag;
    }

    void EntityTracker::SetAlwaysShowNameTag(uint64_t rid, bool alwaysShow) {
        if (auto* entity = FindActor(rid))
            entity->alwaysShowNameTag = alwaysShow;
    }

    void EntityTracker::SetNameTagDistance(uint64_t rid, float blocks) {
        if (auto* entity = FindActor(rid))
            entity->nameTagDistance = blocks;
    }

    void EntityTracker::SetScoreTag(uint64_t rid, const std::string& scoreTag) {
        if (auto* entity = FindActor(rid))
            entity->scoreTag = scoreTag;
    }

    void EntityTracker::SetVariant(uint64_t rid, std::optional<int> variant, std::optional<int> markVariant,
                                   std::optional<int> color) {
        if (auto* entity = FindActor(rid)) {
            if (variant)
                entity->variant = *variant;
            if (markVariant)
                entity->markVariant = *markVariant;
            if (color)
                entity->color = *color;
        }
    }

    void EntityTracker::SetPotion(uint64_t rid, int potion) {
        auto* entity = FindActor(rid);
        if (entity && items::potionItem(str::StripAnyNamespace(entity->type), 0))
            entity->variant = static_cast<int>(items::potionLook(potion));
    }

    void
    EntityTracker::SetFireworkBlasts(uint64_t rid,
                                     std::shared_ptr<const std::vector<particle::FireworkBlast>> blasts) {
        if (auto* entity = FindActor(rid); entity && entity->type == "minecraft:fireworks_rocket")
            entity->fireworkBlasts = std::move(blasts);
    }

    void EntityTracker::SetChargeAmount(uint64_t rid, int amount) {
        if (auto* entity = FindActor(rid))
            entity->chargeAmount = amount;
    }

    void EntityTracker::SetLimitedLife(uint64_t rid, int ticks) {
        if (auto* entity = FindActor(rid))
            entity->limitedLife = ticks;
    }

    void EntityTracker::SetShulkerPeek(uint64_t rid, int percent) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->world.get_or_emplace<ShulkerShell>(actor).peekTarget = std::clamp(percent, 0, 100);
    }

    void EntityTracker::SetShulkerFace(uint64_t rid, int face) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->world.get_or_emplace<ShulkerShell>(actor).attachFace = face;
    }

    void EntityTracker::SetWitherInvulnerable(uint64_t rid, int ticks) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->world.get_or_emplace<WitherState>(actor).invulnerableTicks = ticks;
    }

    void EntityTracker::SetWitherAerialAttack(uint64_t rid, bool aerial) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->world.get_or_emplace<WitherState>(actor).aerialAttack = aerial;
    }

    void EntityTracker::SetHeartbeatInterval(uint64_t rid, int ticks) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->world.get_or_emplace<WardenSenses>(actor).heartbeatInterval = std::max(ticks, 0);
    }

    void EntityTracker::DetectVibration(uint64_t rid) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->world.get_or_emplace<WardenSenses>(actor).vibrationTicks = 0;
    }

    void EntityTracker::SetOfferFlower(uint64_t rid, bool offer) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->world.get_or_emplace<OfferFlower>(actor).offerFlowerTicks = offer ? 400 : 0;
    }

    void EntityTracker::SetNumber(uint64_t rid, int Actor::* field, int value) {
        if (auto* entity = FindActor(rid))
            entity->*field = value;
    }

    void EntityTracker::SetVehicleHit(uint64_t rid, std::optional<int> ticks, std::optional<int> direction,
                                      std::optional<int> integrity) {
        const auto actor = actors->find(rid);
        auto* hit = actor != entt::null ? actors->world.try_get<VehicleHit>(actor) : nullptr;
        if (!hit)
            return;
        // Both sides count down, so only a new hit or a real difference restarts the local count.
        const auto receive = [](int& count, std::optional<int> sent) {
            if (sent && std::abs(*sent - count) > 2)
                count = *sent;
        };
        receive(hit->hitTicks, ticks);
        receive(hit->integrity, integrity);
        hit->hitDirection = direction.value_or(hit->hitDirection);
    }

    void EntityTracker::SetRowTime(uint64_t rid, int side, float seconds) {
        const auto actor = actors->find(rid);
        if (auto* stroke = actor != entt::null ? actors->world.try_get<BoatStroke>(actor) : nullptr)
            stroke->sentRowTime[static_cast<size_t>(side)] = seconds;
    }

    void EntityTracker::EatGrass(uint64_t rid) {
        const auto actor = actors->find(rid);
        if (auto* grazing = actor != entt::null ? actors->world.try_get<Grazing>(actor) : nullptr)
            grazing->grazeTicks = 40;
    }

    void EntityTracker::ShakeWetness(uint64_t rid, bool shaking) {
        const auto actor = actors->find(rid);
        auto* wolf = actor != entt::null ? actors->world.try_get<WolfPose>(actor) : nullptr;
        if (wolf && !(shaking && wolf->shaking)) {
            wolf->shaking = shaking;
            wolf->shake = wolf->prevShake = 0.0f;
        }
    }

    void EntityTracker::SetHealth(uint64_t rid, float health) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& e = actors->world.get<Actor>(actor);
        e.health = health;
        if (health <= 0.0f && !e.isItem)
            actors->markDying(actor, NowMs());
        else if (health > 0.0f && !actors->world.all_of<Corpse>(actor))
            actors->revive(actor);
    }

    void EntityTracker::SetAttribute(uint64_t rid, const std::string& name, float min, float value,
                                     float max) {
        if (auto* entity = FindActor(rid)) {
            if (entity->attributes.size() < 64 || entity->attributes.contains(name))
                entity->attributes.Set(name, {min, value, max});
        }
    }

    void EntityTracker::SetTarget(uint64_t rid, int64_t targetUid) {
        if (auto* entity = FindActor(rid))
            entity->targetUid = targetUid;
    }

    void EntityTracker::SetOwner(uint64_t rid, int64_t ownerUid) {
        if (auto* entity = FindActor(rid))
            entity->ownerUid = ownerUid;
    }

    void EntityTracker::SetRocketTarget(uint64_t rid, int64_t uid) {
        if (auto* entity = FindActor(rid)) {
            entity->rocketTarget = uid;
            entity->rocketAttached = uid != -1;
        }
    }

    void EntityTracker::Die(uint64_t rid) {
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->markDying(actor, NowMs());
    }

    void EntityTracker::SetHeld(uint64_t rid, const std::string& item, int aux,
                                const std::string& headTexture, CrossbowState crossbow) {
        if (auto* entity = FindActor(rid)) {
            if (entity->mainHand != item)
                entity->spearRecoil = {};
            entity->mainHand = item;
            entity->mainHandAux = aux;
            entity->mainHandCrossbow = crossbow;
            entity->mainHandHeadTexture = headTexture;
        }
    }

    void EntityTracker::SetOffHand(uint64_t rid, const std::string& item, int aux,
                                   const std::string& headTexture, CrossbowState crossbow) {
        if (auto* entity = FindActor(rid)) {
            if (entity->offHand != item)
                entity->offhandSpearRecoil = {};
            entity->offHand = item;
            entity->offHandAux = aux;
            entity->offHandCrossbow = crossbow;
            entity->offHandHeadTexture = headTexture;
        }
    }

    void EntityTracker::SetArmor(uint64_t rid, int slot, const std::string& item, int64_t color,
                                 bool enchanted, const ArmorTrim& trim) {
        if (auto* entity = FindActor(rid)) {
            if (slot >= 0 && slot < 4) {
                entity->armor[slot] = item;
                entity->armorColor[slot] = color;
                entity->armorTrim[slot] = trim;
                entity->armorEnchanted[slot] = !item.empty() && enchanted;
            }
        }
    }

    void EntityTracker::Hurt(uint64_t rid) {
        const auto actor = actors->find(rid);
        if (actor == entt::null || mods::ActorWatch::Get().HidesHurt(rid))
            return;
        actors->world.get<Actor>(actor).hurtSerial++;
        if (actors->world.all_of<MobMotion>(actor))
            actors->world.emplace_or_replace<HurtTime>(actor);
    }

    void EntityTracker::Swing(uint64_t rid, std::optional<bool> offhand) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& entity = actors->world.get<Actor>(actor);
        entity.swingSerial++;
        entity.swingOffhand = offhand;
        if (!entity.isPlayer)
            actors->world.get_or_emplace<AttackAnimation>(actor).attackTicks = 10;
    }

    void EntityTracker::SetSwingEffect(uint64_t rid, int effectId, int amplifier,
                                       std::optional<int32_t> duration) {
        SwingEffect Actor::* effect;
        switch (effectId) {
        case 3:
            effect = &Actor::swingHaste;
            break;
        case 4:
            effect = &Actor::swingFatigue;
            break;
        case 26:
            effect = &Actor::swingConduit;
            break;
        case 24:
            effect = &Actor::levitation;
            break;
        default:
            return;
        }
        auto* entity = FindActor(rid);
        if (!entity || (!entity->isPlayer && effect != &Actor::levitation))
            return;

        auto& current = entity->*effect;
        if (!duration) {
            current = {};
            return;
        }
        if (*duration < -1 || *duration == 0 || amplifier < 0)
            return;

        amplifier = std::min(amplifier, 255);

        using EffectTicks = std::chrono::duration<int32_t, std::ratio<1, 20>>;
        const auto now = SimClock::Now();
        const auto forever = SimClock::clock::time_point::max();
        const physics::bds::StatusEffectValue incoming{amplifier, *duration};
        if (current.AmplifierAt(now) >= 0) {
            const auto remaining = current.expires == forever
                                       ? -1
                                       : std::chrono::ceil<EffectTicks>(current.expires - now).count();
            const physics::bds::StatusEffectValue active{current.amplifier, remaining};
            if (physics::bds::MergeStatusEffect(active, incoming) == active)
                return;
        }
        current = {amplifier, *duration == -1 ? forever : now + EffectTicks(*duration)};
    }

    void EntityTracker::SpearHit(uint64_t rid) {
        if (auto* entity = FindActor(rid)) {
            if (perlin::bedrock::FindSpear(entity->mainHand))
                entity->spearRecoil.Hit(SimClock::Now());
            else if (perlin::bedrock::FindSpear(entity->offHand))
                entity->offhandSpearRecoil.Hit(SimClock::Now());
        }
    }

    void EntityTracker::LocalSpearHit(std::string_view item, int slot) {
        const auto* spear = perlin::bedrock::FindSpear(item);
        if (!spear)
            return;
        if (slot != localSpearSlot || spear != localSpear)
            localSpearRecoil = {};
        localSpearSlot = slot;
        localSpear = spear;
        localSpearRecoil.Hit(SimClock::Now());
    }

    perlin::bedrock::SpearRecoil EntityTracker::LocalSpearRecoil(std::string_view item, int slot) const {
        return slot == localSpearSlot && perlin::bedrock::FindSpear(item) == localSpear
                   ? localSpearRecoil
                   : perlin::bedrock::SpearRecoil{};
    }

    void EntityTracker::SetProperty(uint64_t rid, const std::string& key, float value) {
        if (rid && rid == selfRuntime)
            localProperties.props.Set(key, value);
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->world.get_or_emplace<Properties>(actor).props.Set(key, value);
    }

    void EntityTracker::SetPropertyText(uint64_t rid, const std::string& key, const std::string& text) {
        if (rid && rid == selfRuntime)
            localProperties.propText.Set(key, text);
        if (const auto actor = actors->find(rid); actor != entt::null)
            actors->world.get_or_emplace<Properties>(actor).propText.Set(key, text);
    }

    void EntityTracker::SetSkin(const std::string& uuid, std::shared_ptr<const SkinData> skin, bool listed) {
        if (listed || skins.contains(uuid))
            skins[uuid] = skin;
        for (auto [actor, e] : actors->world.view<Actor>().each())
            if (e.isPlayer && e.uuid == uuid)
                e.skin = skin;
    }

    void EntityTracker::RemoveSkin(const std::string& uuid) {
        skins.erase(uuid);
    }

    bool EntityTracker::Find(uint64_t rid, Entity& out) const {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return false;
        actors->reader.read(actor, out);
        return true;
    }

    bool EntityTracker::FindUnique(int64_t uid, Entity& out) const {
        const auto actor = actors->findUnique(uid);
        if (actor == entt::null)
            return false;
        actors->reader.read(actor, out);
        return true;
    }

    void EntityTracker::SetSelf(uint64_t rid, const std::string& uuid) {
        if (selfRuntime != rid) {
            localProperties = {};
            localEmote = {};
            actors->world.clear<Self>();
            localSpearRecoil = {};
            localSpear = nullptr;
            localSpearSlot = -1;
        }
        selfRuntime = rid;
        selfUuid = uuid;
        if (const auto self = actors->find(rid); self != entt::null)
            actors->set<Self>(self, true);
    }

    void EntityTracker::SetViewer(uint64_t rid, glm::dvec3 feet) {
        actors->viewer = {rid, feet};
    }

    void EntityTracker::Pickup(uint64_t rid, uint64_t collector) {
        const auto actor = actors->find(rid);
        if (actor == entt::null)
            return;
        auto& world = actors->world;
        if (!world.get<Actor>(actor).isItem) {
            actors->destroy(actor);
        } else if (!world.all_of<Collected>(actor)) {
            world.emplace<Collected>(actor, collector, NowMs(), world.get<Transform>(actor).pos);
        }
    }

    void EntityTracker::ActorRegistry::stepPickups() {
        for (const auto [item, pickup] : world.view<Collected>().each()) {
            const double t = (NowMs() - pickup.startMs) / kPickupMs;
            if (t >= 1.0) {
                destroy(item);
                continue;
            }

            glm::dvec3 target = pickup.from;
            constexpr glm::dvec3 offset{0.0, 0.5, 0.0};
            if (viewer.runtimeId != 0 && pickup.collector == viewer.runtimeId) {
                target = viewer.feet + offset;
            } else if (const auto collector = find(pickup.collector); collector != entt::null) {
                target = world.get<Transform>(collector).pos + offset;
            }
            world.get<Transform>(item).pos = pickup.from + (target - pickup.from) * (t * t);
            world.get<Actor>(item).scale = static_cast<float>(1.0 - t);
        }
    }

    void EntityTracker::Visit(const std::function<void(const Entity&)>& visit) const {
        Entity view;
        for (const auto actor : actors->ordered()) {
            actors->reader.read(actor, view);
            visit(view);
        }
    }

    std::optional<BossStatus> EntityTracker::nearestBoss(glm::dvec3 viewer, double radius) const {
        double nearest = radius * radius;
        const Actor* selected = nullptr;
        actors->visitBosses([&](entt::entity actor) {
            const auto offset = actors->world.get<Transform>(actor).pos - viewer;
            const double distance = glm::dot(offset, offset);
            if (distance <= nearest) {
                nearest = distance;
                selected = &actors->world.get<Actor>(actor);
            }
        });
        if (!selected) {
            return std::nullopt;
        }

        const auto kind = selected->type == "minecraft:wither" ? BossKind::Wither : BossKind::EnderDragon;
        float maximum = kind == BossKind::Wither ? 300.f : 200.f;
        if (const auto health = selected->attributes.find("minecraft:health");
            health != selected->attributes.end() && health->second.max > 0) {
            maximum = health->second.max;
        }
        const float health = selected->health >= 0 ? selected->health : maximum;
        return BossStatus{selected->runtimeId, kind, selected->nameTag,
                          std::clamp(health / maximum, 0.f, 1.f)};
    }

    std::shared_ptr<const std::vector<uint64_t>> EntityTracker::SnapshotRuntimeIds() const {
        actors->stepPickups();
        actors->stepCorpses();
        if (!actors->runtimeIds) {
            auto ids = std::make_shared<std::vector<uint64_t>>();
            ids->reserve(actors->byRuntime.size());
            for (const auto& entry : actors->byRuntime)
                ids->push_back(entry.first);
            actors->runtimeIds = std::move(ids);
        }
        return actors->runtimeIds;
    }

    void EntityTracker::Snapshot(std::vector<Entity>& out, ThreadPool* helpers) const {
        actors->stepPickups();
        actors->stepCorpses();
        const auto& order = actors->ordered();
        out.resize(order.size());
        const auto read = [&](size_t i) {
            actors->reader.read(order[i], out[i]);
        };
        if (!helpers || out.size() < 512) {
            for (size_t i = 0; i < out.size(); ++i)
                read(i);
            return;
        }
        // No worker modifies the registry. The caller
        // drains ranges too, even if the pool is occupied with startup work.
        helpers->ParallelFor(out.size(), read, (out.size() + 511) / 512);
    }

    void EntityTracker::SnapshotCollision(std::vector<CollisionActor>& out, bool includeMobs) const {
        actors->stepPickups();
        actors->stepCorpses();
        // Riptide needs every mob.
        const auto& candidates = includeMobs ? actors->ordered() : actors->solid();
        static const CollisionBox noBox;
        const auto core = actors->world.view<const Actor, const Transform>();
        const auto& boxes = actors->world.storage<CollisionBox>();
        const auto& java = actors->world.storage<JavaMotion>();
        const auto& deaths = actors->world.storage<Death>();
        size_t i = 0;
        for (const auto actor : candidates) {
            if (i == out.size())
                out.emplace_back();
            const auto& e = core.get<const Actor>(actor);
            const bool living = includeMobs && (e.isPlayer || e.attributes.contains("minecraft:health"));
            if (CopyCollisionActor({e.runtimeId, e.uniqueId, e.type, core.get<const Transform>(actor).pos,
                                    boxes.contains(actor) ? boxes.get(actor) : noBox, java.contains(actor),
                                    living, e.Has(flag::Stackable), deaths.contains(actor), e.scale},
                                   out[i]))
                ++i;
        }
        out.resize(i);
    }

    void EntityTracker::SnapshotJavaCollisionBoxes(int64_t ridingUid, std::vector<physics::Box>& out,
                                                   java::Version version) const {
        const bool modern = version != java::Version::Release189;
        out.clear();
        for (const auto actor : actors->ordered()) {
            const auto& e = actors->world.get<Actor>(actor);
            if (!actors->world.all_of<JavaMotion>(actor) || actors->world.all_of<Death>(actor) ||
                e.runtimeId == selfRuntime || (ridingUid != 0 && e.uniqueId == ridingUid))
                continue;
            const bool solid = e.type == "minecraft:boat" || e.type == "minecraft:chest_boat" ||
                               e.type == "minecraft:shulker";
            const auto& pos = actors->world.get<Transform>(actor).pos;
            const auto* sent = actors->world.try_get<CollisionBox>(actor);
            if (version == java::Version::Release1201 && sent && solid) {
                const double radius = sent->boxWidth * 0.5;
                out.push_back({pos.x - radius, pos.y, pos.z - radius, pos.x + radius, pos.y + sent->boxHeight,
                               pos.z + radius});
            } else if (auto box = physics::java189::SolidEntityBox(e.type, pos.x, pos.y, pos.z, modern)) {
                out.push_back(*box);
            }
        }
    }

    std::vector<Entity> EntityTracker::Snapshot() const {
        std::vector<Entity> out;
        Snapshot(out);
        return out;
    }

    size_t EntityTracker::Count() const {
        return actors->byRuntime.size();
    }
}
namespace perlin::entity {
    void EntityTracker::SetSleeping(uint64_t rid, bool sleeping, bool playerFlag) {
        SetBedState(rid, playerFlag ? std::nullopt : std::optional(sleeping),
                    playerFlag ? std::optional(sleeping) : std::nullopt, std::nullopt);
    }

    void EntityTracker::SetBedState(uint64_t rid, std::optional<bool> actorAsleep,
                                    std::optional<bool> playerAsleep, std::optional<glm::ivec3> position) {
        Actor* e = FindActor(rid);
        if (!e)
            return;
        e->sleepExt = actorAsleep.value_or(e->sleepExt);
        e->sleepPlayer = playerAsleep.value_or(e->sleepPlayer);
        const bool asleep = e->sleepExt || e->sleepPlayer;
        if (e->sleeping && !asleep)
            e->bedPosition.reset();
        else if (position)
            e->bedPosition = position;
        e->sleeping = asleep;
    }

    void EntityTracker::WakePlayer(uint64_t rid) {
        if (auto* e = FindActor(rid); e && e->isPlayer) {
            e->sleeping = e->sleepExt = e->sleepPlayer = false;
            e->bedPosition.reset();
        }
    }

    void EntityTracker::SetSpectator(int64_t uid, bool spectator) {
        const auto actor = actors->findUnique(uid);
        if (actor == entt::null)
            return;
        if (auto& e = actors->world.get<Actor>(actor); e.isPlayer)
            e.spectator = spectator;
    }
}
