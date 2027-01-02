#include "client/systems/entity/AnimationSet.hpp"
#include "client/systems/entity/AnimationRules.hpp"
#include "client/systems/entity/HeldUse.hpp"
#include "util/Angles.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace perlin::entity {
    namespace {
        using java::ArmPose;

        const std::string& handItem(const QueryContext& c, bool offhand) {
            return offhand ? c.e->offHand : c.e->mainHand;
        }

        bool nobody(const Entity&) {
            return false;
        }

        ArmPose usePose(HeldUse use) {
            switch (use) {
            case HeldUse::Shield:
                return ArmPose::Block;
            case HeldUse::Bow:
                return ArmPose::Bow;
            case HeldUse::Crossbow:
                return ArmPose::CrossbowCharge;
            case HeldUse::Trident:
                return ArmPose::Trident;
            case HeldUse::Spear:
                return ArmPose::Spear;
            case HeldUse::Spyglass:
                return ArmPose::Spyglass;
            case HeldUse::Horn:
                return ArmPose::Horn;
            case HeldUse::Brush:
                return ArmPose::Brush;
            case HeldUse::None:
            case HeldUse::Food:
            case HeldUse::Sword:
                break;
            }
            return ArmPose::Item;
        }

        // Bedrock projectiles follow the angles of the flight prediction.
        void aimBedrockProjectile(const Entity& e, float partial, std::optional<glm::vec2>& angles) {
            angles.reset();
            if (e.flightKnown) {
                const float t = std::clamp(partial, 0.0f, 1.0f);
                angles = {
                    e.prevFlightAngles.x + math::WrapDegrees(e.flightAngles.x - e.prevFlightAngles.x) * t,
                    e.prevFlightAngles.y + math::WrapDegrees(e.flightAngles.y - e.prevFlightAngles.y) * t,
                };
            }
        }

        // Java projectiles point along their motion and keep their last heading once they stop.
        void aimJavaProjectile(const Entity& e, float, std::optional<glm::vec2>& angles) {
            constexpr double pi = 3.14159265358979;
            glm::dvec3 flight = e.vel;
            double length = glm::length(flight);
            if (!(length > 0.01 && length < 16.0)) {
                flight = e.pos - e.prevPos;
                length = glm::length(flight);
            }
            if (e.arrowStopped || e.projGrounded || e.projBlocked || !(length > 0.01 && length < 64.0)) {
                return;
            }
            angles = {static_cast<float>(std::atan2(-flight.x, flight.z) * 180.0 / pi),
                      static_cast<float>(-std::asin(std::clamp(flight.y / length, -1.0, 1.0)) * 180.0 / pi)};
        }

        bool remoteBedrockOffhand(const Entity& e) {
            return e.isPlayer && bedrock::RemoteUseOffhand(e);
        }

        bool remoteJavaOffhand(const Entity& e) {
            const auto hand = e.props.find("java_active_hand");
            return hand != e.props.end() && hand->second > 0.5f;
        }

        std::optional<float> ownBedrockUse(const std::string& item, const OwnItemUse& use) {
            // The hands follow a new slot at the next tick.
            if (item != use.item) {
                return ownBedrockUse(item, {.item = item});
            }
            switch (HeldUseOf(item)) {
            case HeldUse::Bow:
            case HeldUse::Crossbow:
            case HeldUse::Trident:
            case HeldUse::Horn:
            case HeldUse::Brush:
                return use.rangedTicks;
            case HeldUse::Spear:
                return perlin::bedrock::FindSpear(item) ? std::optional(use.rangedTicks) : std::nullopt;
            case HeldUse::Spyglass:
                return use.scoping ? 0.0f : -1.0f;
            case HeldUse::Food:
                return use.consumeTicks;
            default:
                return std::nullopt;
            }
        }

        std::optional<float> ownJavaUse(const std::string& item, const OwnItemUse& use) {
            return HeldUseOf(item) == HeldUse::Crossbow ? std::optional(use.rangedTicks) : std::nullopt;
        }

        bool bedrockBlocking(const QueryContext& c) {
            return c.e->Has(flag::Blocking) ||
                   (c.e->isSelf && c.using_ && HeldUseOf(handItem(c, c.useOffhand)) == HeldUse::Shield);
        }

        bool mainHandBedrockBlocking(const QueryContext& c) {
            return c.e->Has(flag::Blocking) ||
                   (c.using_ && (HeldUseOf(handItem(c, c.useOffhand)) == HeldUse::Shield ||
                                 HeldUseOf(c.e->offHand) == HeldUse::Shield));
        }

        bool javaBlocking(const QueryContext& c) {
            return c.using_ && HeldUseOf(handItem(c, c.useOffhand)) == HeldUse::Shield;
        }

        ArmPose bedrockArm(const QueryContext& c, bool offhand) {
            const auto& e = *c.e;
            const std::string& item = handItem(c, offhand);
            if (item.empty()) {
                return ArmPose::Empty;
            }
            const HeldUse use = HeldUseOf(item);
            if (use == HeldUse::Shield && c.blocking && (!e.isSelf || offhand == c.useOffhand)) {
                return ArmPose::Block;
            }
            if (!offhand && e.AimingBow()) {
                return ArmPose::Bow;
            }
            const bool active = c.using_ && offhand == (e.isSelf && c.useOffhand);
            return active && use != HeldUse::Shield ? usePose(use) : ArmPose::Item;
        }

        ArmPose mainHandBedrockArm(const QueryContext& c, bool offhand) {
            const auto& e = *c.e;
            const std::string& item = handItem(c, offhand);
            if (item.empty()) {
                return ArmPose::Empty;
            }
            const HeldUse use = HeldUseOf(item);
            if (use == HeldUse::Shield) {
                return c.blocking || e.Has(flag::Sneaking) ? ArmPose::Block : ArmPose::Item;
            }
            if (!offhand && e.AimingBow()) {
                return ArmPose::Bow;
            }
            return c.using_ && !offhand ? usePose(use) : ArmPose::Item;
        }

        ArmPose java189Arm(const QueryContext& c, bool offhand) {
            const std::string& item = handItem(c, offhand);
            if (offhand || EmptyHand(item)) {
                return ArmPose::Empty;
            }
            const HeldUse use = c.using_ ? HeldUseOf(item) : HeldUse::None;
            return use == HeldUse::Sword ? ArmPose::Block
                   : use == HeldUse::Bow ? ArmPose::Bow
                                         : ArmPose::Item;
        }

        ArmPose java1122Arm(const QueryContext& c, bool offhand) {
            const std::string& item = handItem(c, offhand);
            if (EmptyHand(item)) {
                return ArmPose::Empty;
            }
            const HeldUse use = c.using_ && offhand == c.useOffhand ? HeldUseOf(item) : HeldUse::None;
            return use == HeldUse::Shield || use == HeldUse::Bow ? usePose(use) : ArmPose::Item;
        }

        ArmPose java1201Arm(const QueryContext& c, bool offhand) {
            const std::string& item = handItem(c, offhand);
            if (EmptyHand(item)) {
                return ArmPose::Empty;
            }
            const HeldUse use = HeldUseOf(item);
            if (use == HeldUse::Crossbow && !c.using_ && c.e->Has(flag::Charged)) {
                return ArmPose::CrossbowHold;
            }
            return c.using_ && offhand == c.useOffhand ? usePose(use) : ArmPose::Item;
        }

        attachable::Pose javaPlayerInBedrockLook(const QueryContext& c, float attack, bool leftHanded,
                                                 bool offhandSwing,
                                                 std::array<bedrock::SpearAttachmentMotion, 2>*,
                                                 attachable::Pose pose) {
            return bedrock::JavaPlayerPose(c, attack, leftHanded, offhandSwing, std::move(pose));
        }

        const AnimationRules bedrockRules{
            .offhandParity = true,
            .aimProjectile = aimBedrockProjectile,
            .remoteUsesOffhand = remoteBedrockOffhand,
            .ownUseTicks = ownBedrockUse,
            .blocking = bedrockBlocking,
            .armPose = bedrockArm,
            .javaPose = java::AnimatePlayerClassic,
            .bedrockPose = bedrock::PlayerPose,
        };

        const AnimationRules mainHandBedrockRules{
            .aimProjectile = aimBedrockProjectile,
            .remoteUsesOffhand = nobody,
            .ownUseTicks = ownBedrockUse,
            .blocking = mainHandBedrockBlocking,
            .armPose = mainHandBedrockArm,
            .javaPose = java::AnimatePlayerClassic,
            .bedrockPose = bedrock::PlayerPose,
        };

        const AnimationRules java189Rules{
            .java = true,
            .leftHandedPlayers = false,
            .aimProjectile = aimJavaProjectile,
            .remoteUsesOffhand = nobody,
            .ownUseTicks = ownJavaUse,
            .blocking =
                [](const QueryContext&) {
                    return false;
                },
            .armPose = java189Arm,
            .javaPose = java::AnimatePlayerClassic,
            .bedrockPose = javaPlayerInBedrockLook,
        };

        const AnimationRules java1122Rules{
            .java = true,
            .aimProjectile = aimJavaProjectile,
            .remoteUsesOffhand = remoteJavaOffhand,
            .ownUseTicks = ownJavaUse,
            .blocking = javaBlocking,
            .armPose = java1122Arm,
            .javaPose = java::AnimatePlayerClassic,
            .bedrockPose = javaPlayerInBedrockLook,
        };

        const AnimationRules java1201Rules{
            .java = true,
            .aimProjectile = aimJavaProjectile,
            .remoteUsesOffhand = remoteJavaOffhand,
            .ownUseTicks = ownJavaUse,
            .blocking = javaBlocking,
            .armPose = java1201Arm,
            .javaPose = java::AnimatePlayer,
            .bedrockPose = javaPlayerInBedrockLook,
        };

        // A preview knows neither the session's version nor the hand in use.
        const AnimationRules javaPreviewRules{
            .java = true,
            .aimProjectile = aimJavaProjectile,
            .remoteUsesOffhand = nobody,
            .ownUseTicks = ownJavaUse,
            .blocking = mainHandBedrockBlocking,
            .armPose = mainHandBedrockArm,
            .javaPose = java::AnimatePlayerClassic,
            .bedrockPose = javaPlayerInBedrockLook,
        };

        const AnimationRules& javaRules(PlayerModel model) {
            switch (model) {
            case PlayerModel::Java189:
                return java189Rules;
            case PlayerModel::Java1122:
                return java1122Rules;
            case PlayerModel::Java1201:
                return java1201Rules;
            case PlayerModel::Bedrock:
                break;
            }
            return javaPreviewRules;
        }
    }

    AnimationSet ChooseAnimations(PlayerModel model, bool bedrockAnimations, bool offhandParity) {
        return {ChooseLook(true, bedrockAnimations), ChooseLook(false, bedrockAnimations),
                offhandParity ? &bedrockRules : &mainHandBedrockRules, &javaRules(model)};
    }

    java::PlayerPose JavaLookPose(const AnimationRules& rules, const QueryContext& c, float age, float attack,
                                  bool leftHanded) {
        const auto& e = *c.e;
        const bool left = leftHanded && rules.leftHandedPlayers;
        const bool mainSpear = e.mainHand.ends_with("_spear");
        java::PlayerState state;
        state.headYaw = math::WrapDegrees(c.headYaw - c.bodyYaw);
        state.pitch = c.pitch;
        state.walk = c.limbSwing;
        state.speed = std::min(c.limbAmount, 1.0f);
        state.age = age;
        state.attack = attack;
        state.spearAttack = mainSpear;
        state.spearItem = mainSpear ? e.mainHand : e.offHand;
        state.riding = e.Has(flag::Riding);
        // A seated player keeps the riding pose: no walking swing of the arms or legs.
        if (state.riding) {
            state.walk = 0.0f;
            state.speed = 0.0f;
        }
        state.crouching = e.Has(flag::Sneaking) && !state.riding;
        state.usingItem = c.using_;
        state.useTicks = c.usedTicks;
        state.mainLeft = state.attackLeft = left;
        state.useLeft = left != c.useOffhand;
        (left ? state.left : state.right) = rules.armPose(c, false);
        (left ? state.right : state.left) = rules.armPose(c, true);
        return rules.javaPose(state);
    }
}
