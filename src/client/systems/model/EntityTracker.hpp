#pragma once
#include <algorithm>
#include <optional>
#include <atomic>
#include <chrono>
#include <functional>
#include <glm/glm.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include "client/systems/model/LocalActor.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "network/java/JavaVersions.hpp"
#include "client/systems/model/EntityVisibility.hpp"
#include <unordered_set>
#include <vector>

namespace perlin::physics {
    struct Box;
}

namespace perlin::molang {
    class Expr;
}

namespace perlin::entity {
    struct ServerAnimation {
        std::string animation, controller, nextState;
        std::shared_ptr<const molang::Expr> stop;
        float blendOutTime = 0.0f;
    };

    using ServerAnimations = std::vector<std::shared_ptr<const ServerAnimation>>;

    inline uint64_t NextSkinSerial() {
        static std::atomic<uint64_t> next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }
    inline uint64_t NextSpawnSerial() {
        static std::atomic<uint64_t> next{1};
        return next.fetch_add(1, std::memory_order_relaxed);
    }

    struct SkinData {
        uint64_t serial = NextSkinSerial();
        std::string skinId;
        int skinWidth = 0, skinHeight = 0;
        std::vector<uint8_t> skinRgba;
        int capeWidth = 0, capeHeight = 0;
        std::vector<uint8_t> capeRgba;
        bool slim = false;
        bool persona = false;
        bool legacyUpgraded = false;
        std::string geometryJson;
        std::string geometryName;
    };

    namespace flag {
        enum : uint64_t {
            Onfire = 1ull << 0,
            Sneaking = 1ull << 1,
            Riding = 1ull << 2,
            Sprinting = 1ull << 3,
            UsingItem = 1ull << 4,
            Invisible = 1ull << 5,
            Tempted = 1ull << 6,
            InLove = 1ull << 7,
            Saddled = 1ull << 8,
            Powered = 1ull << 9,
            Ignited = 1ull << 10,
            Baby = 1ull << 11,
            Converting = 1ull << 12,
            Critical = 1ull << 13,
            CanShowName = 1ull << 14,
            AlwaysShowName = 1ull << 15,
            Immobile = 1ull << 16,
            WallClimbing = 1ull << 18,
            Resting = 1ull << 23,
            Sitting = 1ull << 24,
            Angry = 1ull << 25,
            Interested = 1ull << 26,
            Charged = 1ull << 27,
            Tamed = 1ull << 28,
            Orphaned = 1ull << 29,
            Leashed = 1ull << 30,
            Sheared = 1ull << 31,
            Gliding = 1ull << 32,
            Elder = 1ull << 33,
            Moving = 1ull << 34,
            Breathing = 1ull << 35,
            Chested = 1ull << 36,
            Stackable = 1ull << 37,

            Rearing = 1ull << 39,
            Idling = 1ull << 41,
            Silent = 1ull << 17,
            Linger = 1ull << 47,
            HasCollision = 1ull << 48,
            Gravity = 1ull << 49,
            FireImmune = 1ull << 50,
            Dancing = 1ull << 51,
            Enchanted = 1ull << 52,
            Transforming = 1ull << 55,
            SpinAttack = 1ull << 56,
            Swimming = 1ull << 57,
            Bribed = 1ull << 58,
            Pregnant = 1ull << 59,
            LayingEgg = 1ull << 60,
            Eating = 1ull << 63,
            Sleeping = 0,
            Charging = 1ull << 43,
        };
        constexpr uint64_t FacingTargetToRangeAttack = 1ull << 24;

        struct Extended {
            uint64_t bit;
        };
        inline constexpr Extended LayingDown{1ull << 0};
        inline constexpr Extended Blocking{1ull << 8};
    }

    struct JavaPassengerSeat {
        bool first = false;
        bool multiple = false;
    };

    struct Entity {
        uint64_t runtimeId = 0;
        uint64_t spawnSerial = 0;
        int64_t uniqueId = 0;
        std::string type;
        bool isPlayer = false;
        bool localOnly = false;
        std::map<std::string, float> molangVariables;
        bool isSelf = false;
        bool spectator = false;
        bool javaEdition = false;
        std::optional<uint8_t> javaSkinParts;
        std::string name, uuid;
        std::string nameTag, scoreTag;
        glm::dvec3 pos{0.0};
        glm::dvec3 InterpolatedPosition(double partialTick) const {
            const glm::dvec3 step = pos - prevPos;
            return glm::dot(step, step) > 144.0 ? pos : prevPos + step * std::clamp(partialTick, 0.0, 1.0);
        }
        float yaw = 0, pitch = 0, headYaw = 0;
        bool onGround = true;
        uint64_t flags = 0;
        uint64_t flagsExtended = 0;
        bool flagsKnown = false;
        bool nameTagKnown = false;
        std::optional<bool> alwaysShowNameTag;
        bool HiddenByMetadata() const {
            return entity::HiddenByMetadata(flags, scale);
        }
        bool NameAllowedByMetadata() const {
            return entity::NameAllowedByMetadata(flags, scale, isPlayer, alwaysShowNameTag);
        }
        std::string_view NameTagText() const {
            return entity::NameTagText(isPlayer, nameTagKnown, nameTag, name);
        }
        bool crawling = false;
        float scale = 1.0f;

        // Metadata may update one dimension independently. Negative means absent.
        float boxWidth = -1.0f, boxHeight = -1.0f;

        bool boxSent = false;
        bool NoBox() const {
            return boxSent && (boxWidth == 0.0f || boxHeight == 0.0f);
        }
        int variant = 0, markVariant = 0, color = 0;
        float health = -1.0f;
        uint32_t moveSerial = 0;
        uint32_t javaVehicleCorrectionSerial = 0;
        uint32_t javaMotionSerial = 0;
        double javaKnockbackResistance = 0;
        uint32_t hurtSerial = 0;
        bool dying = false;
        uint32_t swingSerial = 0;
        ServerAnimations serverAnimations;
        bool isItem = false;
        glm::dvec3 vel{0.0};
        bool itemPending = false;
        glm::dvec3 itemTarget{0.0};
        int8_t projectile = -1;
        bool projHaveServer = false, projBlocked = false;
        glm::dvec3 projCorrection{0.0}, projLastServer{0.0};
        int projTicksSince = 0, projMotionAge = 0;
        bool projMotionFresh = false, arrowStopped = false, projGrounded = false;
        uint32_t projWaterTicks = 0;
        bool flightKnown = false;
        glm::vec2 flightAngles{0.0f}, prevFlightAngles{0.0f};
        int arrowShakeTicks = 0, fuseTicks = -1;
        bool sleeping = false, sleepExt = false, sleepPlayer = false;
        bool simulated = false;
        // Falling blocks and primed TNT fly on the client from their motion between the server's
        // corrections (a vanilla server sends their position only every few ticks).
        // Slime and magma cube squash: set on landing and jumping, eased every tick (current/previous
        // squish value in Molang).
        int8_t squishy = -1;
        float squish = 0.0f, prevSquish = 0.0f, targetSquish = 0.0f;
        bool squishWasOnGround = true;
        int8_t ballistic = -1;
        glm::dvec3 fallCorrection{0.0};
        bool fallHaveServer = false, fallServerGrounded = false, fallMotionFresh = false;
        glm::dvec3 fallLastServer{0.0};
        int fallTicksSince = 0;

        struct Lerp {
            glm::dvec3 pos{0.0};
            float pitch = 0, yaw = 0, headYaw = 0;
            int steps = 0;
            bool forceCompletion = false;
        };
        Lerp lerp, queued;
        bool hasQueued = false;
        glm::dvec3 prevPos{0.0};
        float prevYaw = 0, prevHeadYaw = 0, prevPitch = 0;
        bool ticked = false;

        glm::dvec3 netPos{0.0};
        float netPitch = 0, netYaw = 0, netHeadYaw = 0;
        bool haveNet = false;
        bool haveServerPos = false;
        glm::dvec3 lastServerPos{0.0};
        std::chrono::steady_clock::time_point lastServerAt;
        std::string itemName;
        int itemCount = 0, itemAux = 0;
        uint32_t itemBlock = 0;
        bool itemEnchanted = false;
        double born = -1.0;
        int64_t targetUid = 0;
        int64_t ownerUid = 0;
        int64_t vehicleUid = 0;
        std::optional<JavaPassengerSeat> javaSeat;
        std::array<float, 2> javaRowing{};
        std::string mainHand, offHand;
        int mainHandAux = 0, offHandAux = 0;
        std::string armor[4];
        bool armorEnchanted[4] = {};
        // Dye colour (0xRRGGBB) of each armour piece, -1 when it has none (leather then takes its
        // default brown).
        int64_t armorColor[4] = {-1, -1, -1, -1};
        std::shared_ptr<const SkinData> skin;
        std::map<std::string, float> props;
        std::map<std::string, std::string> propText;
        struct Attribute {
            float min = 0, value = 0, max = 0;
        };
        std::map<std::string, Attribute> attributes;
        bool Has(uint64_t f) const {
            return (flags & f) != 0 || (crawling && (f & flag::Swimming) != 0);
        }
        bool Has(flag::Extended f) const {
            return (flagsExtended & f.bit) != 0;
        }
        bool AimingBow() const {
            return mainHand == "minecraft:bow" && ((flagsExtended & flag::FacingTargetToRangeAttack) != 0 ||
                                                   (!javaEdition && Has(flag::UsingItem)));
        }
    };

    // The pre-physics pass only consumes collision metadata, never skins, animation,
    // equipment or property maps. Keep that snapshot separate from the render snapshot.
    struct CollisionActor {
        uint64_t runtimeId = 0;
        int64_t uniqueId = 0;
        glm::dvec3 pos{0.0};
        float boxWidth = 0, boxHeight = 0;
        bool mob = false, stackable = false, fallingBlock = false, cushion = false;
        std::string type; // Only needed for dimensions not supplied by the server.
    };
    inline bool CopyCollisionActor(const Entity& e, CollisionActor& out) {
        const bool mob = !e.javaEdition && (e.isPlayer || e.attributes.contains("minecraft:health"));
        const bool stackable =
            e.javaEdition ? e.type == "minecraft:boat" && !e.dying : e.Has(flag::Stackable);
        const bool falling = !e.javaEdition && e.type == "minecraft:falling_block";
        const bool cushion = !e.javaEdition && e.type == "minecraft:cushion";
        if (!mob && !stackable && !falling && !cushion)
            return false;
        out.runtimeId = e.runtimeId;
        out.uniqueId = e.uniqueId;
        out.pos = e.pos;
        out.boxWidth = std::max(e.boxWidth, 0.0f);
        out.boxHeight = std::max(e.boxHeight, 0.0f);
        out.mob = mob;
        out.stackable = stackable;
        out.fallingBlock = falling;
        out.cushion = cushion;
        if (e.boxWidth > 0.0f && e.boxHeight > 0.0f)
            out.type.clear();
        else
            out.type = e.type;
        return true;
    }

    class EntityTracker {
    public:
        void Clear();
        void AddPlayer(uint64_t rid, int64_t uid, const std::string& uuid, const std::string& name,
                       glm::dvec3 feetPos, float pitch, float yaw, float headYaw, uint64_t flags,
                       const std::string& mainHand, bool javaEdition = false);
        void AddEntity(uint64_t rid, int64_t uid, const std::string& type, glm::dvec3 feetPos, float pitch,
                       float yaw, float headYaw, uint64_t flags, float scale, int variant, int markVariant,
                       int color, bool javaEdition = false);
        void AddItem(uint64_t rid, int64_t uid, glm::dvec3 pos, const std::string& name, int count, int aux,
                     uint32_t blockRuntimeId, bool enchanted);
        void Remove(int64_t uid);
        void RemoveRuntime(uint64_t rid);
        bool UpsertLocalActor(uint64_t rid, const LocalActor& actor);
        bool RemoveLocalActor(uint64_t rid);
        void Pickup(uint64_t rid, uint64_t collector);
        void SetViewer(uint64_t rid, glm::dvec3 feet);
        void SetMotion(uint64_t rid, glm::dvec3 velocity, std::optional<bool> onGround = {});
        void SetFuseLength(uint64_t rid, int ticks);
        void ArrowShake(uint64_t rid);
        void SetSleeping(uint64_t rid, bool sleeping, bool playerFlag = false);

        using ItemCollider = std::function<bool(double, double, double, double, double, double)>;
        void SetItemCollider(ItemCollider hit);
        void SetPredictionTerrain(motion::Terrain terrain);

        enum class MoveKind { Place, Lerp, Teleport };
        void Move(uint64_t rid, glm::dvec3 pos, float pitch, float yaw, float headYaw, bool onGround,
                  MoveKind kind = MoveKind::Place, uint64_t ticks = 0, bool forceCompletion = false);
        void MoveDelta(uint64_t rid, const double* x, const double* y, const double* z, const float* pitch,
                       const float* yaw, const float* headYaw, bool onGround, bool teleport = false,
                       uint64_t ticks = 0, bool forceCompletion = false);
        void RotateHead(uint64_t rid, float pitch, float headYaw, bool onGround);
        void MoveJava(uint64_t rid, glm::dvec3 position, bool relative, bool hasPosition,
                      std::optional<float> yaw, std::optional<float> pitch, bool onGround);
        void CorrectJavaVehicle(uint64_t rid, glm::dvec3 pos, float yaw, float pitch);
        void SetJavaKnockbackResistance(uint64_t rid, double value);
        bool PredictJavaImpulse(const Entity& target, glm::dvec3 velocity);
        bool PredictJavaVehicle(const Entity& mount, glm::dvec3 pos, glm::dvec3 velocity, float yaw,
                                float pitch, bool ground,
                                std::optional<std::array<bool, 2>> paddles = std::nullopt);
        void RotateJavaHead(uint64_t rid, float head);
        void SetJavaPlayerInfo(const std::string& uuid, const std::string& name, int mode);
        void SetJavaSkinParts(uint64_t rid, uint8_t parts);

        void TickInterpolation();
        void SetFlags(uint64_t rid, uint64_t flags);
        void SetFlagsExtended(uint64_t rid, uint64_t flags);
        void SetCrawling(uint64_t rid, bool crawling);
        void SetScale(uint64_t rid, float scale);
        void SetBoundingBox(uint64_t rid, float width, float height);
        void SetNameTag(uint64_t rid, const std::string& nameTag);
        void SetAlwaysShowNameTag(uint64_t rid, bool alwaysShow);
        void SetScoreTag(uint64_t rid, const std::string& scoreTag);

        void SetVariant(uint64_t rid, std::optional<int> variant, std::optional<int> markVariant,
                        std::optional<int> color);
        void SetHealth(uint64_t rid, float health);
        void SetAttribute(uint64_t rid, const std::string& name, float min, float value, float max);
        void SetOwner(uint64_t rid, int64_t ownerUid);
        void SetTarget(uint64_t rid, int64_t targetUid);
        void SetHeld(uint64_t rid, const std::string& item, int aux = 0);
        void SetOffHand(uint64_t rid, const std::string& item, int aux = 0);
        void SetArmor(uint64_t rid, int slot, const std::string& item, int64_t color = -1,
                      bool enchanted = false);
        void SetVehicle(int64_t riderUid, int64_t vehicleUid,
                        std::optional<JavaPassengerSeat> seat = std::nullopt);
        void Hurt(uint64_t rid);
        void Die(uint64_t rid);
        void Swing(uint64_t rid);
        void PlayServerAnimation(std::span<const uint64_t> targets, uint64_t localRuntimeId,
                                 const std::shared_ptr<const ServerAnimation>& animation);
        ServerAnimations LocalServerAnimations() const;
        void ClearServerAnimations();
        void SetProperty(uint64_t rid, const std::string& key, float value);
        void SetPropertyText(uint64_t rid, const std::string& key, const std::string& text);
        void SetSkin(const std::string& uuid, std::shared_ptr<const SkinData> skin, bool listed = true);
        void RemoveSkin(const std::string& uuid);
        void SetSelf(uint64_t rid, const std::string& uuid);

        std::vector<Entity> Snapshot() const;
        // Reads every entity under the lock without copying them.
        void Visit(const std::function<void(const Entity&)>& visit) const;
        void Snapshot(std::vector<Entity>& out) const;
        void SnapshotCollision(std::vector<CollisionActor>& out) const;
        void SnapshotJavaCollisionBoxes(int64_t ridingUid, std::vector<physics::Box>& out,
                                        java::Version version) const;
        size_t Count() const;
        bool Find(uint64_t rid, Entity& out) const;
        bool FindUnique(int64_t uid, Entity& out) const;

    private:
        Entity* FindLocked(uint64_t rid);
        void AttachSkinLocked(Entity& e);
        Entity& PrepareSpawnLocked(uint64_t rid, int64_t uid, const std::string& type,
                                   const std::string& uuid = {});
        void UnindexLocked(const Entity& e) const;
        void EraseActorLocked(uint64_t rid);
        struct PickupState {
            uint64_t collector = 0;
            double startMs = 0;
            glm::dvec3 from{0.0};
        };
        void StepPickupsLocked(std::vector<uint64_t>* finished) const;
        void StepItemLocked(Entity& e);
        void StepBallisticLocked(Entity& e);
        void StepProjectileLocked(Entity& e);
        void MarkDyingLocked(Entity& e);
        void ReviveLocked(Entity& e);
        void StepCorpsesLocked() const;
        ItemCollider itemCollider;
        motion::Terrain terrain;
        mutable std::mutex mutex;
        mutable std::unordered_map<uint64_t, Entity> entities;
        mutable std::unordered_map<int64_t, uint64_t> byUnique;
        mutable std::unordered_map<uint64_t, PickupState> pickups;
        mutable std::unordered_map<uint64_t, double> deaths;
        mutable std::unordered_set<uint64_t> corpses;
        uint64_t viewerRuntime = 0;
        glm::dvec3 viewerFeet{0.0};
        std::unordered_map<std::string, std::shared_ptr<const SkinData>> skins;
        std::string selfUuid;
        uint64_t selfRuntime = 0;
        ServerAnimations localServerAnimations;
    };

    inline constexpr double kPlayerEye = 1.62001;
}
