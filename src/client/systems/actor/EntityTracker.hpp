#pragma once
#include "client/systems/actor/SnapshotProperties.hpp"

#include "client/systems/actor/BedrockRiderRotation.hpp"
#include "client/systems/actor/component/bedrock/Emoting.hpp"
#include "client/systems/actor/component/shared/AttackAnimation.hpp"
#include "client/systems/actor/component/bedrock/MobMotion.hpp"
#include "client/systems/actor/component/shared/CollisionBox.hpp"
#include "client/systems/actor/component/shared/FlightHistory.hpp"
#include "client/systems/actor/component/shared/Fuse.hpp"
#include "client/systems/actor/component/shared/BoatStroke.hpp"
#include "client/systems/actor/component/shared/FishSwim.hpp"
#include "client/systems/actor/component/shared/Grazing.hpp"
#include "client/systems/actor/component/shared/HorseTail.hpp"
#include "client/systems/actor/component/shared/Immersion.hpp"
#include "client/systems/actor/component/shared/LieDown.hpp"
#include "client/systems/actor/component/shared/PandaPose.hpp"
#include "client/systems/actor/component/shared/RailRide.hpp"
#include "client/systems/actor/component/shared/RaisedArms.hpp"
#include "client/systems/actor/component/shared/SquidSwim.hpp"
#include "client/systems/actor/component/shared/StandUp.hpp"
#include "client/systems/actor/component/shared/VehicleHit.hpp"
#include "client/systems/actor/component/shared/WingFlap.hpp"
#include "client/systems/actor/component/shared/WolfPose.hpp"
#include "client/systems/actor/component/java/Motion.hpp"
#include "client/systems/actor/component/shared/LocalOnly.hpp"
#include "client/systems/actor/component/shared/MoveSerial.hpp"
#include "client/systems/actor/component/shared/OfferFlower.hpp"
#include "client/systems/actor/component/shared/PreviousTransform.hpp"
#include "client/systems/actor/component/shared/ProjectileView.hpp"
#include "client/systems/actor/component/shared/Properties.hpp"
#include "client/systems/actor/component/java/Rowing.hpp"
#include "client/systems/actor/component/shared/ShulkerShell.hpp"
#include "client/systems/actor/component/shared/SquishView.hpp"
#include "client/systems/actor/component/shared/Transform.hpp"
#include "client/systems/actor/component/shared/Velocity.hpp"
#include "client/systems/actor/component/shared/WardenSenses.hpp"
#include "client/systems/actor/component/shared/WitherState.hpp"
#include <algorithm>
#include <optional>
#include <atomic>
#include <chrono>
#include <functional>
#include <glm/glm.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <stdexcept>
#include <unordered_map>
#include "world/item/ArmorTrim.hpp"
#include "world/item/CrossbowState.hpp"
#include "client/systems/actor/SpearRecoil.hpp"
#include "client/systems/actor/Emote.hpp"
#include "client/systems/actor/LocalActor.hpp"
#include "client/systems/actor/ProjectileMotion.hpp"
#include "network/java/JavaVersions.hpp"
#include "world/item/ItemDefinition.hpp"
#include "client/systems/actor/EntityVisibility.hpp"
#include <unordered_set>
#include <vector>

namespace perlin::particle {
    struct FireworkBlast;
}

namespace perlin {
    class ThreadPool;
}

namespace perlin::physics {
    struct Box;
}

#include "client/systems/actor/Molang.hpp"

namespace perlin::entity {
    struct ServerAnimation {
        std::string animation, controller, nextState;
        std::shared_ptr<molang::Expr> stop;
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

    struct PersonaFace {
        std::string geometry;
        std::vector<uint8_t> rgba;
        int width = 0, height = 0, frames = 1;
        bool blinking = false;
    };

    struct SkinData {
        uint64_t serial = NextSkinSerial();
        std::string skinId;
        int skinWidth = 0, skinHeight = 0;
        std::vector<uint8_t> skinRgba;
        int capeWidth = 0, capeHeight = 0;
        std::vector<uint8_t> capeRgba;
        // The wings keep their own look instead of that of the cape.
        bool plainElytra = false;
        bool slim = false;
        bool persona = false;
        bool legacyUpgraded = false;
        bool enableAttachables = true;
        bool hideArmor = false;
        std::string geometryJson;
        std::string geometryName;
        std::map<std::string, std::string, std::less<>> animations;
        std::shared_ptr<const PersonaFace> face;
        std::shared_ptr<const std::vector<uint8_t>> capeFrames;
        bool providerCape = false;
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
            CanClimb = 1ull << 19,
            CanSwim = 1ull << 20,
            CanFly = 1ull << 21,
            CanWalk = 1ull << 22,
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

            ShowBase = 1ull << 38,
            Rearing = 1ull << 39,
            Shaking = 1ull << 40,
            Idling = 1ull << 41,
            Casting = 1ull << 42,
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
            TransitionSitting = 1ull << 62,
            Eating = 1ull << 63,
            Sleeping = 0,
            Charging = 1ull << 43,
        };
        constexpr uint64_t FacingTargetToRangeAttack = 1ull << 24;

        struct Extended {
            uint64_t bit;
        };
        inline constexpr Extended LayingDown{1ull << 0};
        inline constexpr Extended Sneezing{1ull << 1};
        inline constexpr Extended Rolling{1ull << 3};
        inline constexpr Extended Scared{1ull << 4};
        inline constexpr Extended Blocking{1ull << 8};
        inline constexpr Extended TradeInterest{1ull << 14};
        inline constexpr Extended IllagerCaptain{1ull << 18};
        inline constexpr Extended Stunned{1ull << 19};
        inline constexpr Extended Roaring{1ull << 20};
        inline constexpr Extended DelayedAttacking{1ull << 21};
        inline constexpr Extended AvoidingMobs{1ull << 22};
        inline constexpr Extended AvoidingBlock{1ull << 23};
        inline constexpr Extended Stalking{1ull << 27};
        inline constexpr Extended Emoting{1ull << 28};
        inline constexpr Extended Celebrating{1ull << 29};
        inline constexpr Extended Admiring{1ull << 30};
        inline constexpr Extended CelebratingSpecial{1ull << 31};
        inline constexpr Extended OutOfControl{1ull << 32};
        inline constexpr Extended RamAttack{1ull << 33};
        inline constexpr Extended PlayingDead{1ull << 34};
        inline constexpr Extended Croaking{1ull << 37};
        inline constexpr Extended EatingMob{1ull << 38};
        inline constexpr Extended JumpGoalJump{1ull << 39};
        inline constexpr Extended Emerging{1ull << 40};
        inline constexpr Extended Sniffing{1ull << 41};
        inline constexpr Extended Digging{1ull << 42};
        inline constexpr Extended SonicBoom{1ull << 43};
        inline constexpr Extended DashCooldown{1ull << 44};
        inline constexpr Extended Searching{1ull << 49};
        inline constexpr Extended Timer1{1ull << 51};
        inline constexpr Extended Timer2{1ull << 52};
        inline constexpr Extended Timer3{1ull << 53};
        inline constexpr Extended BodyRotationBlocked{1ull << 54};
        inline constexpr Extended BodyRotationAxisAligned{1ull << 56};
        inline constexpr Extended BodyRotationFollowsHead{1ull << 60};
    }

    struct JavaPassengerSeat {
        bool first = false;
        bool multiple = false;
    };

    struct SwingEffect {
        int amplifier = -1;
        std::chrono::steady_clock::time_point expires{};

        int AmplifierAt(std::chrono::steady_clock::time_point now) const {
            return now < expires ? amplifier : -1;
        }
    };

    struct Actor {
        uint64_t runtimeId = 0;
        uint64_t spawnSerial = 0;
        int64_t uniqueId = 0;
        std::string type;
        bool isPlayer = false;
        bool spectator = false;
        std::optional<uint8_t> javaSkinParts;
        std::string name, uuid;
        std::string nameTag, scoreTag;
        bool jumpGait = false;
        uint64_t flags = 0;
        uint64_t flagsExtended = 0;
        bool flagsKnown = false;
        std::optional<bool> alwaysShowNameTag;
        float nameTagDistance = 64.0f;
        bool crawling = false;
        float scale = 1.0f;
        int variant = 0, markVariant = 0, color = 0;
        int chargeAmount = 0;
        int tradeTier = 0, skinId = 0, hornCount = 0, horseFlags = 0, standPose = 0;
        int rocketAttached = 0;
        int64_t rocketTarget = -1; // the unique ID of the actor that a firework pulls
        std::shared_ptr<const std::vector<particle::FireworkBlast>> fireworkBlasts;
        std::optional<int> limitedLife; // ticks
        float health = -1.0f;
        uint32_t hurtSerial = 0;
        uint32_t swingSerial = 0;
        std::optional<bool> swingOffhand;
        SwingEffect swingHaste, swingConduit, swingFatigue, levitation;
        perlin::bedrock::SpearRecoil spearRecoil, offhandSpearRecoil;
        ServerAnimations serverAnimations;
        bool isItem = false;
        bool sleeping = false, sleepExt = false, sleepPlayer = false;
        std::optional<glm::ivec3> bedPosition, beamTarget;
        int bedDirection = -1;
        std::string itemName, itemHeadTexture;
        int itemCount = 0, itemAux = 0;
        uint32_t itemBlock = 0;
        bool itemEnchanted = false;
        ArmorTrim itemTrim;
        double born = -1.0;
        int64_t targetUid = 0;
        std::optional<glm::dvec3> targetEye; // of a mob whose own eye follows its target
        int64_t ownerUid = 0;
        int64_t vehicleUid = 0;
        std::string vehicleType;
        std::optional<std::array<float, 3>> riderSeatOffset;
        BedrockRiderRotation riderRotation;
        float riderRootYOffset = 0;
        std::optional<JavaPassengerSeat> javaSeat;
        std::string mainHand, offHand;
        std::string mainHandHeadTexture, offHandHeadTexture;
        int mainHandAux = 0, offHandAux = 0;
        CrossbowState mainHandCrossbow, offHandCrossbow;
        std::string armor[4];
        bool armorEnchanted[4] = {};
        // Dye colour (0xRRGGBB) of each armour piece, -1 when it has none (leather then takes its
        // default brown).
        int64_t armorColor[4] = {-1, -1, -1, -1};
        ArmorTrim armorTrim[4];
        std::shared_ptr<const SkinData> skin;
        struct Attribute {
            float min = 0, value = 0, max = 0;
        };
        SnapshotProperties<Attribute> attributes;
        void SetFlag(uint64_t f) {
            flags |= f;
        }
        void SetFlag(flag::Extended f) {
            flagsExtended |= f.bit;
        }
        bool Has(uint64_t f) const {
            return (flags & f) != 0 || (crawling && (f & flag::Swimming) != 0);
        }
        bool Has(flag::Extended f) const {
            return (flagsExtended & f.bit) != 0;
        }
        bool Rides() const {
            return vehicleUid != 0 || Has(flag::Riding);
        }
    };

    template <class... Components> struct ActorView : Components... {};
    // Every actor has the core.
    using ActorCore = ActorView<Transform, PreviousTransform, Velocity, MoveSerial, Actor>;
    using ActorExtras =
        ActorView<CollisionBox, JavaMotion, ProjectileView, Fuse, SquishView, Rowing, Properties, LocalOnly,
                  Emoting, AttackAnimation, FlightHistory, OfferFlower, ShulkerShell, WardenSenses,
                  WitherState, RailRide, BoatStroke, FishSwim, Grazing, HorseTail, Immersion, LieDown,
                  PandaPose, RaisedArms, SquidSwim, StandUp, VehicleHit, WingFlap, WolfPose, MobMotion>;

    // One actor as rendering and gameplay read it.
    struct Entity : ActorCore, ActorExtras {
        bool onGround = true;
        bool ticked = false;
        bool isSelf = false;
        bool localOnly = false;
        bool dying = false;
        bool boxSent = false;
        bool javaEdition = false;
        bool ridden = false, riddenByPlayer = false;
        uint64_t tick = 0;
        bool hasMobMotion = false;

        glm::dvec3 InterpolatedPosition(double partialTick) const {
            const glm::dvec3 step = pos - prevPos;
            return glm::dot(step, step) > 144.0 ? pos : prevPos + step * std::clamp(partialTick, 0.0, 1.0);
        }
        // The heading of the model in the Bedrock look.
        float BodyYaw() const {
            return hasMobMotion ? bodyYaw : yaw;
        }
        float PrevBodyYaw() const {
            return hasMobMotion ? prevBodyYaw : prevYaw;
        }
        bool HiddenByMetadata() const {
            return entity::HiddenByMetadata(flags, scale);
        }
        bool ShowsName(bool pointed) const {
            return entity::ShowsName(flags, scale, alwaysShowNameTag.value_or(isSelf), pointed);
        }
        bool NoBox() const {
            return boxSent && (boxWidth == 0.0f || boxHeight == 0.0f);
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
        double yOffset = 0.0; // wire height above the bottom of the collision box (boats: 0.375)
        std::string type; // Only needed for dimensions not supplied by the server.
    };
    struct CollisionSource {
        uint64_t runtimeId;
        int64_t uniqueId;
        const std::string& type;
        const glm::dvec3& pos;
        const CollisionBox& box;
        bool java, living, stackable, dying;
        float scale = 1.0f;
    };
    inline bool CopyCollisionActor(const CollisionSource& e, CollisionActor& out) {
        const bool mob = e.living && !e.java;
        const bool stackable = e.java ? e.type == "minecraft:boat" && !e.dying : e.stackable;
        const bool falling = !e.java && e.type == "minecraft:falling_block";
        const bool cushion = !e.java && e.type == "minecraft:cushion";
        const bool boat = !e.java && (e.type == "minecraft:boat" || e.type == "minecraft:chest_boat");
        if (!mob && !stackable && !falling && !cushion)
            return false;
        out.runtimeId = e.runtimeId;
        out.uniqueId = e.uniqueId;
        out.pos = e.pos;
        const float scale = !e.java && e.scale > 0 ? e.scale : 1.0f;
        out.boxWidth = e.box.boxWidth > 0 ? std::max(e.box.boxWidth * scale, 0.005f) : 0.0f;
        out.boxHeight = e.box.boxHeight > 0 ? std::max(e.box.boxHeight * scale, 0.005f) : 0.0f;
        out.mob = mob;
        out.stackable = stackable;
        out.fallingBlock = falling;
        out.cushion = cushion;
        out.yOffset = boat ? 0.375 : 0.0;
        if (e.box.boxWidth > 0.0f && e.box.boxHeight > 0.0f)
            out.type.clear();
        else
            out.type = e.type;
        return true;
    }
    inline bool CopyCollisionActor(const Entity& e, CollisionActor& out, bool includeMobs = true) {
        const bool living = includeMobs && (e.isPlayer || e.attributes.contains("minecraft:health"));
        return CopyCollisionActor({e.runtimeId, e.uniqueId, e.type, e.pos, e, e.javaEdition, living,
                                   e.Has(flag::Stackable), e.dying, e.scale},
                                  out);
    }

    enum class BossKind { Wither, EnderDragon };

    struct BossStatus {
        uint64_t runtimeId;
        BossKind kind;
        std::string nameTag;
        float progress;
    };

    class EntityTracker {
    public:
        EntityTracker();
        ~EntityTracker();
        void Clear();
        void AddPlayer(uint64_t rid, int64_t uid, const std::string& uuid, const std::string& name,
                       glm::dvec3 feetPos, float pitch, float yaw, float headYaw, uint64_t flags,
                       const std::string& mainHand, bool javaEdition = false);
        void AddEntity(uint64_t rid, int64_t uid, const std::string& type, glm::dvec3 feetPos, float pitch,
                       float yaw, float headYaw, uint64_t flags, float scale, int variant, int markVariant,
                       int color, bool javaEdition = false, bool betaWorld = false);
        void AddItem(uint64_t rid, int64_t uid, glm::dvec3 pos, const std::string& name, int count, int aux,
                     uint32_t blockRuntimeId, bool enchanted, const std::string& headTexture = {},
                     const ArmorTrim& trim = {});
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
        void SetBedState(uint64_t rid, std::optional<bool> actorAsleep, std::optional<bool> playerAsleep,
                         std::optional<glm::ivec3> position);
        void WakePlayer(uint64_t rid);
        void SetSpectator(int64_t uid, bool spectator);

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
        // The mount the local player steers, once per tick after TickInterpolation.
        void Drive(uint64_t rid, glm::dvec3 pos, float pitch, float yaw, bool onGround);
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

        void UseJavaSystems(java::Version version);
        void TickInterpolation();
        void SetFlags(uint64_t rid, uint64_t flags);
        void SetFlagsExtended(uint64_t rid, uint64_t flags);
        void SetCrawling(uint64_t rid, bool crawling);
        void SetCrystalBeam(uint64_t rid, const glm::ivec3& target);
        void SetScale(uint64_t rid, float scale);
        // The local player's own attack moves an empty boat before the server answers.
        void PushBoat(uint64_t rid, glm::dvec3 velocity);
        void SetBoundingBox(uint64_t rid, float width, float height);
        void SetNameTag(uint64_t rid, const std::string& nameTag);
        void SetAlwaysShowNameTag(uint64_t rid, bool alwaysShow);
        void SetNameTagDistance(uint64_t rid, float blocks);
        void SetScoreTag(uint64_t rid, const std::string& scoreTag);

        void SetVariant(uint64_t rid, std::optional<int> variant, std::optional<int> markVariant,
                        std::optional<int> color);
        void SetPotion(uint64_t rid, int potion);
        void SetFireworkBlasts(uint64_t rid,
                               std::shared_ptr<const std::vector<particle::FireworkBlast>> blasts);
        void SetChargeAmount(uint64_t rid, int amount);
        void SetLimitedLife(uint64_t rid, int ticks);
        void SetShulkerPeek(uint64_t rid, int percent);
        void SetShulkerFace(uint64_t rid, int face);
        void SetWitherInvulnerable(uint64_t rid, int ticks);
        void SetWitherAerialAttack(uint64_t rid, bool aerial);
        void SetHeartbeatInterval(uint64_t rid, int ticks);
        void DetectVibration(uint64_t rid);
        void SetOfferFlower(uint64_t rid, bool offer);
        void SetNumber(uint64_t rid, int Actor::* field, int value);
        void SetVehicleHit(uint64_t rid, std::optional<int> ticks, std::optional<int> direction,
                           std::optional<int> integrity);
        void SetRowTime(uint64_t rid, int side, float seconds);
        void EatGrass(uint64_t rid);
        void ShakeWetness(uint64_t rid, bool shaking);
        void SetHealth(uint64_t rid, float health);
        void SetAttribute(uint64_t rid, const std::string& name, float min, float value, float max);
        void SetOwner(uint64_t rid, int64_t ownerUid);
        void SetRocketTarget(uint64_t rid, int64_t uid);
        void SetTarget(uint64_t rid, int64_t targetUid);
        void SetHeld(uint64_t rid, const std::string& item, int aux = 0, const std::string& headTexture = {},
                     CrossbowState crossbow = {});
        void SetOffHand(uint64_t rid, const std::string& item, int aux = 0,
                        const std::string& headTexture = {}, CrossbowState crossbow = {});
        void SetArmor(uint64_t rid, int slot, const std::string& item, int64_t color = -1,
                      bool enchanted = false, const ArmorTrim& trim = {});
        void SetVehicle(int64_t riderUid, int64_t vehicleUid,
                        std::optional<JavaPassengerSeat> seat = std::nullopt);
        void SetBedrockVehicle(int64_t riderUid, int64_t vehicleUid);
        void SetRiderSeatOffset(uint64_t rid, const std::array<float, 3>& offset);
        void ApplyRiderRotation(uint64_t rid, const BedrockRiderRotation& rotation);
        void Hurt(uint64_t rid);
        void Die(uint64_t rid);
        void Swing(uint64_t rid, std::optional<bool> offhand = std::nullopt);
        void SetSwingEffect(uint64_t rid, int effectId, int amplifier, std::optional<int32_t> duration);
        void SpearHit(uint64_t rid);
        void LocalSpearHit(std::string_view item, int slot);
        perlin::bedrock::SpearRecoil LocalSpearRecoil(std::string_view item, int slot) const;
        void PlayServerAnimation(std::span<const uint64_t> targets, uint64_t localRuntimeId,
                                 const std::shared_ptr<const ServerAnimation>& animation);
        ServerAnimations LocalServerAnimations() const;
        uint32_t StopServerClip(uint64_t id, uint64_t local, const std::string& animation,
                                const std::string& controller);
        void CopyLocalPresentation(Entity& self) const;
        bool StartLocalEmote(emotes::Id id);
        void MoveLocalEmote(glm::dvec3 step);
        bool StartRemoteEmote(uint64_t rid, emotes::Id id);
        void SetProperty(uint64_t rid, const std::string& key, float value);
        void SetPropertyText(uint64_t rid, const std::string& key, const std::string& text);
        void SetSkin(const std::string& uuid, std::shared_ptr<const SkinData> skin, bool listed = true);
        void RemoveSkin(const std::string& uuid);
        void SetSelf(uint64_t rid, const std::string& uuid);

        // Stable until registry membership changes. Preserves Snapshot order.
        std::shared_ptr<const std::vector<uint64_t>> SnapshotRuntimeIds() const;
        std::vector<Entity> Snapshot() const;
        // Reads every entity without copying them.
        void Visit(const std::function<void(const Entity&)>& visit) const;
        [[nodiscard]] std::optional<BossStatus> nearestBoss(glm::dvec3 viewer, double radius) const;
        void Snapshot(std::vector<Entity>& out, ThreadPool* helpers = nullptr) const;
        void SnapshotCollision(std::vector<CollisionActor>& out, bool includeMobs = true) const;
        void SnapshotJavaCollisionBoxes(int64_t ridingUid, std::vector<physics::Box>& out,
                                        java::Version version) const;
        size_t Count() const;
        bool Find(uint64_t rid, Entity& out) const;
        bool FindUnique(int64_t uid, Entity& out) const;
        std::optional<glm::dvec3> ServerPosition(uint64_t rid) const;
        std::optional<ActorPose> ServerPoseOf(uint64_t rid) const;

    private:
        struct ActorRegistry;
        Actor* FindActor(uint64_t rid);
        void AttachSkin(Actor& e);
        std::unique_ptr<ActorRegistry> actors;
        std::unordered_map<std::string, std::shared_ptr<const SkinData>> skins;
        std::string selfUuid;
        uint64_t selfRuntime = 0;
        perlin::bedrock::SpearRecoil localSpearRecoil;
        const items::SpearTiming* localSpear = nullptr;
        int localSpearSlot = -1;
        ServerAnimations localServerAnimations;
        Properties localProperties;
        emotes::Playback localEmote;
    };

    inline constexpr double kPlayerEye = 1.62001;
}
