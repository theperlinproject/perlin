#include "world/movement/java/1.8.9/Physics.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include "client/systems/model/EntityTracker.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "util/Angles.hpp"
#include "util/SimClock.hpp"

#include <optional>

#include "client/systems/model/EntityMotion.hpp"
namespace perlin::entity {
    namespace {
        double NowMs() {
            return std::chrono::duration<double, std::milli>(SimClock::Now().time_since_epoch()).count();
        }
        constexpr double kPickupMs = 160.0;
        constexpr double kDeathMs = 1100.0;
    }

    void EntityTracker::Clear() {
        std::lock_guard lock(mutex);
        entities.clear();
        byUnique.clear();
        deaths.clear();
        corpses.clear();
        localServerAnimations.clear();
        pickups.clear();
    }

    void EntityTracker::PlayServerAnimation(std::span<const uint64_t> targets, uint64_t localRuntimeId,
                                            const std::shared_ptr<const ServerAnimation>& animation) {
        constexpr size_t maxStates = 32;
        const auto play = [&](ServerAnimations& states) {
            std::erase_if(states, [&](const auto& state) {
                return state->controller == animation->controller && state->animation == animation->animation;
            });
            if (states.size() == maxStates)
                states.erase(states.begin());
            states.push_back(animation);
        };

        std::lock_guard lock(mutex);
        for (const uint64_t id : targets) {
            if (id != 0 && id == localRuntimeId)
                play(localServerAnimations);
            else if (const auto actor = entities.find(id); actor != entities.end())
                play(actor->second.serverAnimations);
        }
    }

    ServerAnimations EntityTracker::LocalServerAnimations() const {
        std::lock_guard lock(mutex);
        return localServerAnimations;
    }

    void EntityTracker::ClearServerAnimations() {
        std::lock_guard lock(mutex);
        localServerAnimations.clear();
        for (auto& [id, actor] : entities)
            actor.serverAnimations.clear();
    }

    void EntityTracker::AttachSkinLocked(Entity& e) {
        if (!e.isPlayer)
            return;
        const auto it = skins.find(e.uuid);
        if (it != skins.end())
            e.skin = it->second;
    }

    void EntityTracker::UnindexLocked(const Entity& e) const {
        const auto it = byUnique.find(e.uniqueId);
        if (it != byUnique.end() && it->second == e.runtimeId)
            byUnique.erase(it);
    }

    void EntityTracker::EraseActorLocked(uint64_t rid) {
        if (const auto it = entities.find(rid); it != entities.end()) {
            UnindexLocked(it->second);
            entities.erase(it);
        }
        deaths.erase(rid);
        corpses.erase(rid);
        pickups.erase(rid);
    }

    Entity& EntityTracker::PrepareSpawnLocked(uint64_t rid, int64_t uid, const std::string& type,
                                              const std::string& uuid) {
        if (const auto previous = byUnique.find(uid); previous != byUnique.end() && previous->second != rid)
            EraseActorLocked(previous->second);
        // A retained corpse has already been unindexed by Remove(). A new spawn
        // supersedes it, even when the server assigns a different runtime ID.
        for (auto it = corpses.begin(); it != corpses.end();) {
            const auto actor = entities.find(*it);
            if (actor != entities.end() && actor->second.uniqueId == uid) {
                const uint64_t old = *it++;
                EraseActorLocked(old);
            } else
                ++it;
        }
        if (const auto existing = entities.find(rid);
            existing != entities.end() && existing->second.uniqueId == uid && existing->second.type == type &&
            existing->second.uuid == uuid && !existing->second.dying && !existing->second.localOnly)
            return existing->second;
        EraseActorLocked(rid);
        Entity& e = entities[rid];
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.spawnSerial = NextSpawnSerial();
        return e;
    }

    void EntityTracker::AddPlayer(uint64_t rid, int64_t uid, const std::string& uuid, const std::string& name,
                                  glm::dvec3 feetPos, float pitch, float yaw, float headYaw, uint64_t flags,
                                  const std::string& mainHand, bool javaEdition) {
        std::lock_guard lock(mutex);
        Entity& e = PrepareSpawnLocked(rid, uid, "minecraft:player", uuid);
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.type = "minecraft:player";
        e.isPlayer = true;
        e.javaEdition = javaEdition;
        e.uuid = uuid;
        e.name = name;
        e.pos = feetPos;
        e.pitch = motion::SignedPitch(pitch);
        e.yaw = yaw;
        e.headYaw = headYaw;
        e.prevPos = e.pos;
        e.prevPitch = e.pitch;
        e.prevYaw = e.yaw;
        e.prevHeadYaw = e.headYaw;
        e.lerp.steps = 0;
        e.hasQueued = false;
        e.haveNet = false;
        if (!e.flagsKnown || flags != 0)
            e.flags = flags;
        e.mainHand = mainHand;
        e.mainHandAux = 0;
        e.isSelf = rid == selfRuntime && rid != 0;
        ReviveLocked(e);
        ++e.moveSerial;
        byUnique[uid] = rid;
        AttachSkinLocked(e);
    }

    void EntityTracker::AddEntity(uint64_t rid, int64_t uid, const std::string& type, glm::dvec3 feetPos,
                                  float pitch, float yaw, float headYaw, uint64_t flags, float scale,
                                  int variant, int markVariant, int color, bool javaEdition) {
        std::lock_guard lock(mutex);
        Entity& e = PrepareSpawnLocked(rid, uid, type);
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.type = type;
        e.javaEdition = javaEdition;
        if (!javaEdition && motion::Profile(type)) {
            // AddActor can resynchronise an existing runtime ID.
            e.projHaveServer = e.projBlocked = e.projGrounded = e.arrowStopped = e.flightKnown = false;
            e.projMotionFresh = false;
            e.projWaterTicks = 0;
            e.arrowShakeTicks = e.projTicksSince = e.projMotionAge = 0;
            e.projCorrection = e.vel = glm::dvec3(0);
            e.onGround = false;
        }
        if (type == "minecraft:tnt" && e.fuseTicks < 0)
            e.fuseTicks = 80;
        if (type == "minecraft:tnt" || type == "minecraft:falling_block") {
            e.fallHaveServer = true;
            e.fallLastServer = feetPos;
            e.fallTicksSince = 0;
            e.fallCorrection = glm::dvec3(0.0);
            e.fallServerGrounded = e.fallMotionFresh = false;
            e.onGround = false;
        }
        e.isPlayer = type == "minecraft:player";
        e.pos = feetPos;
        e.pitch = motion::SignedPitch(pitch);
        e.yaw = yaw;
        e.headYaw = headYaw;
        e.prevPos = e.pos;
        e.prevPitch = e.pitch;
        e.prevYaw = e.yaw;
        e.prevHeadYaw = e.headYaw;
        e.lerp.steps = 0;
        e.hasQueued = false;
        e.haveNet = true;
        e.netPos = e.pos;
        e.netPitch = e.pitch;
        e.netYaw = e.yaw;
        e.netHeadYaw = e.headYaw;
        if (!e.flagsKnown || flags != 0)
            e.flags = flags;
        e.scale = scale;
        e.variant = variant;
        e.markVariant = markVariant;
        e.color = color;
        if (!e.javaEdition)
            motion::RepairTntContact(e, itemCollider, terrain);
        ++e.moveSerial;
        ReviveLocked(e);
        byUnique[uid] = rid;
    }

    void EntityTracker::AddItem(uint64_t rid, int64_t uid, glm::dvec3 pos, const std::string& name, int count,
                                int aux, uint32_t blockRuntimeId, bool enchanted) {
        std::lock_guard lock(mutex);
        Entity& e = PrepareSpawnLocked(rid, uid, "minecraft:item");
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.type = "minecraft:item";
        e.isItem = true;
        e.pos = e.prevPos = pos;
        e.itemName = name;
        e.itemCount = count;
        e.itemAux = aux;
        e.itemBlock = blockRuntimeId;
        e.itemEnchanted = enchanted;
        e.scale = 1.0f;
        ++e.moveSerial;
        byUnique[uid] = rid;
        pickups.erase(rid);
    }

    bool EntityTracker::UpsertLocalActor(uint64_t rid, const LocalActor& actor) {
        std::lock_guard lock(mutex);
        if (!IsLocalActorId(rid) || !ValidLocalActor(actor))
            return false;
        const auto uid = static_cast<int64_t>(rid);
        auto it = entities.find(rid);
        if ((it != entities.end() && !it->second.localOnly) ||
            (byUnique.contains(uid) && byUnique.at(uid) != rid))
            return false;
        const bool fresh = it == entities.end() || it->second.type != actor.type;
        Entity& e = entities[rid];
        if (fresh) {
            e = Entity{};
            e.spawnSerial = NextSpawnSerial();
        }
        e.runtimeId = rid;
        e.uniqueId = uid;
        e.type = actor.type;
        e.localOnly = true;
        e.prevPos = fresh ? glm::dvec3(actor.x, actor.y, actor.z) : e.pos;
        e.prevPitch = fresh ? actor.pitch : e.pitch;
        e.prevYaw = fresh ? actor.yaw : e.yaw;
        e.prevHeadYaw = fresh ? actor.headYaw : e.headYaw;
        e.pos = {actor.x, actor.y, actor.z};
        e.yaw = actor.yaw;
        e.pitch = actor.pitch;
        e.headYaw = actor.headYaw;
        e.variant = actor.variant;
        e.markVariant = actor.markVariant;
        e.color = actor.color;
        e.scale = actor.scale;
        e.nameTag = actor.nameTag;
        e.onGround = actor.onGround;
        e.molangVariables = actor.variables;
        e.moveSerial++;
        e.lerp.steps = 0;
        e.hasQueued = false;
        e.haveNet = false;
        // Local actors are visual only: they cannot be raycast, attacked or ridden on the server.
        e.boxSent = true;
        e.boxWidth = e.boxHeight = 0;
        byUnique[uid] = rid;
        return true;
    }

    bool EntityTracker::RemoveLocalActor(uint64_t rid) {
        std::lock_guard lock(mutex);
        auto it = entities.find(rid);
        if (it == entities.end() || !it->second.localOnly)
            return false;
        EraseActorLocked(rid);
        return true;
    }

    void EntityTracker::RemoveRuntime(uint64_t rid) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        EraseActorLocked(rid);
    }

    void EntityTracker::Remove(int64_t uid) {
        std::lock_guard lock(mutex);
        const auto it = byUnique.find(uid);
        if (it == byUnique.end())
            return;
        // Servers remove a collected item right after taking it; it stays until its pickup flight ends.
        if (pickups.contains(it->second))
            return;
        const uint64_t rid = it->second;
        byUnique.erase(it);
        // servers can remove an entity before its death animation has played out; keep it until then
        const auto entity = entities.find(rid);
        const auto died = deaths.find(rid);
        if (entity != entities.end() && entity->second.dying && died != deaths.end() &&
            NowMs() < died->second + kDeathMs) {
            corpses.insert(rid);
            return;
        }
        entities.erase(rid);
        deaths.erase(rid);
    }

    void EntityTracker::ReviveLocked(Entity& e) {
        e.dying = false;
        deaths.erase(e.runtimeId);
        corpses.erase(e.runtimeId);
    }

    void EntityTracker::MarkDyingLocked(Entity& e) {
        if (!e.dying)
            deaths[e.runtimeId] = NowMs();
        e.dying = true;
    }

    void EntityTracker::StepCorpsesLocked() const {
        if (corpses.empty())
            return;
        const double now = NowMs();
        for (auto it = corpses.begin(); it != corpses.end();) {
            const auto died = deaths.find(*it);
            if (died == deaths.end() || now >= died->second + kDeathMs) {
                entities.erase(*it);
                if (died != deaths.end())
                    deaths.erase(died);
                it = corpses.erase(it);
            } else
                ++it;
        }
    }

    void EntityTracker::SetVehicle(int64_t riderUid, int64_t vehicleUid,
                                   std::optional<JavaPassengerSeat> seat) {
        std::lock_guard lock(mutex);
        const auto u = byUnique.find(riderUid);
        if (u == byUnique.end())
            return;
        const auto it = entities.find(u->second);
        if (it == entities.end())
            return;

        it->second.vehicleUid = vehicleUid;
        it->second.javaSeat = seat;
    }

    Entity* EntityTracker::FindLocked(uint64_t rid) {
        const auto it = entities.find(rid);
        if (it == entities.end())
            return nullptr;
        return &it->second;
    }

    void EntityTracker::SetFlags(uint64_t rid, uint64_t flags) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid)) {
            entity->flags = flags;
            entity->flagsKnown = true;
        }
    }

    void EntityTracker::SetFlagsExtended(uint64_t rid, uint64_t flags) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->flagsExtended = flags;
    }

    void EntityTracker::SetCrawling(uint64_t rid, bool crawling) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->crawling = crawling;
    }

    void EntityTracker::SetScale(uint64_t rid, float scale) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->scale = scale;
    }

    void EntityTracker::SetBoundingBox(uint64_t rid, float width, float height) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid)) {
            if (width >= 0.0f)
                entity->boxWidth = width;
            if (height >= 0.0f)
                entity->boxHeight = height;
            entity->boxSent = true;
        }
    }

    void EntityTracker::SetNameTag(uint64_t rid, const std::string& nameTag) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid)) {
            entity->nameTag = nameTag;
            entity->nameTagKnown = true;
        }
    }

    void EntityTracker::SetAlwaysShowNameTag(uint64_t rid, bool alwaysShow) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->alwaysShowNameTag = alwaysShow;
    }

    void EntityTracker::SetScoreTag(uint64_t rid, const std::string& scoreTag) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->scoreTag = scoreTag;
    }

    void EntityTracker::SetVariant(uint64_t rid, std::optional<int> variant, std::optional<int> markVariant,
                                   std::optional<int> color) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid)) {
            if (variant)
                entity->variant = *variant;
            if (markVariant)
                entity->markVariant = *markVariant;
            if (color)
                entity->color = *color;
        }
    }

    void EntityTracker::SetHealth(uint64_t rid, float health) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid)) {
            entity->health = health;
            if (health <= 0.0f && !entity->isItem)
                MarkDyingLocked(*entity);
            else if (health > 0.0f && !corpses.contains(rid))
                ReviveLocked(*entity);
        }
    }

    void EntityTracker::SetAttribute(uint64_t rid, const std::string& name, float min, float value,
                                     float max) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid)) {
            if (entity->attributes.size() < 64 || entity->attributes.count(name))
                entity->attributes[name] = Entity::Attribute{min, value, max};
        }
    }

    void EntityTracker::SetTarget(uint64_t rid, int64_t targetUid) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->targetUid = targetUid;
    }

    void EntityTracker::SetOwner(uint64_t rid, int64_t ownerUid) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->ownerUid = ownerUid;
    }

    void EntityTracker::Die(uint64_t rid) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            MarkDyingLocked(*entity);
    }

    void EntityTracker::SetHeld(uint64_t rid, const std::string& item, int aux) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid)) {
            entity->mainHand = item;
            entity->mainHandAux = aux;
        }
    }

    void EntityTracker::SetOffHand(uint64_t rid, const std::string& item, int aux) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid)) {
            entity->offHand = item;
            entity->offHandAux = aux;
        }
    }

    void EntityTracker::SetArmor(uint64_t rid, int slot, const std::string& item, int64_t color,
                                 bool enchanted) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid)) {
            if (slot >= 0 && slot < 4) {
                entity->armor[slot] = item;
                entity->armorColor[slot] = color;
                entity->armorEnchanted[slot] = !item.empty() && enchanted;
            }
        }
    }

    void EntityTracker::Hurt(uint64_t rid) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->hurtSerial++;
    }

    void EntityTracker::Swing(uint64_t rid) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->swingSerial++;
    }

    void EntityTracker::SetProperty(uint64_t rid, const std::string& key, float value) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->props[key] = value;
    }

    void EntityTracker::SetPropertyText(uint64_t rid, const std::string& key, const std::string& text) {
        std::lock_guard lock(mutex);
        if (auto* entity = FindLocked(rid))
            entity->propText[key] = text;
    }

    void EntityTracker::SetSkin(const std::string& uuid, std::shared_ptr<const SkinData> skin, bool listed) {
        std::lock_guard lock(mutex);
        if (listed || skins.contains(uuid))
            skins[uuid] = skin;
        for (auto& [rid, e] : entities)
            if (e.isPlayer && e.uuid == uuid)
                e.skin = skin;
    }

    void EntityTracker::RemoveSkin(const std::string& uuid) {
        std::lock_guard lock(mutex);
        skins.erase(uuid);
    }

    bool EntityTracker::Find(uint64_t rid, Entity& out) const {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return false;
        out = it->second;
        return true;
    }

    bool EntityTracker::FindUnique(int64_t uid, Entity& out) const {
        std::lock_guard lock(mutex);
        const auto u = byUnique.find(uid);
        if (u == byUnique.end())
            return false;
        const auto it = entities.find(u->second);
        if (it == entities.end())
            return false;
        out = it->second;
        return true;
    }

    void EntityTracker::SetSelf(uint64_t rid, const std::string& uuid) {
        std::lock_guard lock(mutex);
        if (selfRuntime != rid) {
            if (const auto old = entities.find(selfRuntime); old != entities.end())
                old->second.isSelf = false;
        }
        selfRuntime = rid;
        selfUuid = uuid;
        const auto it = entities.find(rid);
        if (it != entities.end())
            it->second.isSelf = true;
    }

    void EntityTracker::SetViewer(uint64_t rid, glm::dvec3 feet) {
        std::lock_guard lock(mutex);
        viewerRuntime = rid;
        viewerFeet = feet;
    }

    void EntityTracker::Pickup(uint64_t rid, uint64_t collector) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        if (!it->second.isItem || pickups.contains(rid)) {
            if (!it->second.isItem) {
                EraseActorLocked(rid);
            }
            return;
        }
        pickups[rid] = {collector, NowMs(), it->second.pos};
    }

    void EntityTracker::StepPickupsLocked(std::vector<uint64_t>* finished) const {
        if (pickups.empty())
            return;
        const double now = NowMs();
        for (auto it = pickups.begin(); it != pickups.end();) {
            const auto item = entities.find(it->first);
            if (item == entities.end()) {
                it = pickups.erase(it);
                continue;
            }
            const double t = (now - it->second.startMs) / kPickupMs;
            if (t >= 1.0) {
                UnindexLocked(item->second);
                entities.erase(item);
                it = pickups.erase(it);
                continue;
            }
            glm::dvec3 target = it->second.from;
            const auto collector = entities.find(it->second.collector);
            if (viewerRuntime != 0 && it->second.collector == viewerRuntime)
                target = viewerFeet + glm::dvec3(0.0, 0.5, 0.0);
            else if (collector != entities.end())
                target = collector->second.pos + glm::dvec3(0.0, 0.5, 0.0);
            const double e = t * t;
            item->second.pos = it->second.from + (target - it->second.from) * e;
            item->second.scale = static_cast<float>(1.0 - t);
            ++it;
        }
        (void)finished;
    }

    void EntityTracker::Visit(const std::function<void(const Entity&)>& visit) const {
        std::lock_guard lock(mutex);
        for (const auto& [rid, e] : entities)
            visit(e);
    }

    void EntityTracker::Snapshot(std::vector<Entity>& out) const {
        std::lock_guard lock(mutex);
        StepPickupsLocked(nullptr);
        StepCorpsesLocked();
        out.resize(entities.size());
        size_t i = 0;
        for (const auto& [rid, e] : entities)
            out[i++] = e;
    }

    void EntityTracker::SnapshotCollision(std::vector<CollisionActor>& out) const {
        std::lock_guard lock(mutex);
        StepPickupsLocked(nullptr);
        StepCorpsesLocked();
        size_t i = 0;
        for (const auto& [rid, e] : entities) {
            if (i == out.size())
                out.emplace_back();
            if (CopyCollisionActor(e, out[i]))
                ++i;
        }
        out.resize(i);
    }

    void EntityTracker::SnapshotJavaCollisionBoxes(int64_t ridingUid, std::vector<physics::Box>& out,
                                                   java::Version version) const {
        const bool modern = version != java::Version::Release189;
        std::lock_guard lock(mutex);
        out.clear();
        for (const auto& [rid, e] : entities) {
            if (!e.javaEdition || e.dying || e.localOnly || rid == selfRuntime ||
                (ridingUid != 0 && e.uniqueId == ridingUid))
                continue;
            const bool solid = e.type == "minecraft:boat" || e.type == "minecraft:chest_boat" ||
                               e.type == "minecraft:shulker";
            if (version == java::Version::Release1201 && e.boxSent && solid) {
                const double radius = e.boxWidth * 0.5;
                out.push_back({e.pos.x - radius, e.pos.y, e.pos.z - radius, e.pos.x + radius,
                               e.pos.y + e.boxHeight, e.pos.z + radius});
            } else if (auto box =
                           physics::java189::SolidEntityBox(e.type, e.pos.x, e.pos.y, e.pos.z, modern)) {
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
        std::lock_guard lock(mutex);
        return entities.size();
    }
}
namespace perlin::entity {
    void EntityTracker::SetSleeping(uint64_t rid, bool sleeping, bool playerFlag) {
        std::lock_guard lock(mutex);
        const auto it = entities.find(rid);
        if (it == entities.end())
            return;
        (playerFlag ? it->second.sleepPlayer : it->second.sleepExt) = sleeping;
        it->second.sleeping = it->second.sleepExt || it->second.sleepPlayer;
    }
}
