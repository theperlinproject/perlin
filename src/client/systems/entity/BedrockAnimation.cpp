#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/hand/SpearAnimation.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/player/OffhandRules.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "util/Angles.hpp"
#include "world/movement/PerlinSineTable.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace perlin::entity::bedrock {
    namespace {
        constexpr float pi = std::numbers::pi_v<float>;

        void Swim(attachable::Pose& pose, const QueryContext& c, bool leftSpear, bool rightSpear) {
            const bool crawl = c.e->crawling;
            const float amount = c.swimAmount;
            const float pitch = crawl ? 0.0f : c.pitch;
            auto& root = pose["root"];
            root.rotation.x = amount * (90.0f + pitch);
            root.position = amount * glm::vec3(0, 5 + 17 * std::sin(glm::radians(pitch)),
                                               17 * std::cos(glm::radians(pitch)));
            if (crawl || c.e->Has(flag::Swimming) || c.e->javaEdition)
                pose["head"].rotation.x = std::lerp(c.pitch, -45.0f, amount);

            // Crawling follows distance, so stopping mid-stride holds the arms in place.
            const float phase = std::fmod(crawl ? c.limbSwing / 15.0f : c.swimTime, 1.3f);
            const float reach = std::clamp((phase - 0.7f) / 0.4f, 0.0f, 1.0f);
            const float recover = std::max(0.0f, (phase - 1.1f) / 0.2f);
            const float sweep = 107.2f * std::min(phase / 0.7f, 1.0f - reach);
            const float kick = 17.2f * std::cos(glm::radians(crawl ? 30 * c.limbSwing : 390 * c.life));
            for (const bool left : {false, true}) {
                const float side = left ? -1.0f : 1.0f;
                auto& leg = pose[left ? "leftleg" : "rightleg"].rotation;
                if (c.e->javaEdition)
                    leg.x = std::lerp(leg.x, side * kick, amount);
                else
                    leg = {side * kick * amount, side * 0.1f, side * 0.1f};
                if (left ? leftSpear : rightSpear)
                    continue;
                auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
                // The authored Y and Z half-turns compose to one half-turn on X.
                const glm::vec3 stroke(-180 + 90 * (reach - recover), 0, -side * sweep);
                arm = c.e->javaEdition ? glm::mix(arm, stroke, amount) : stroke;
            }
        }

        void UseItem(attachable::Pose& pose, const QueryContext& c, bool left, bool eating, float yaw) {
            const auto& e = *c.e;
            const std::string& item = c.useOffhand ? e.offHand : e.mainHand;
            auto& arm = pose[left ? "leftarm" : "rightarm"];
            auto& other = pose[left ? "rightarm" : "leftarm"];
            const float side = left ? -1.0f : 1.0f;
            const float crouch = e.Has(flag::Sneaking) ? 15.0f : 0.0f;
            const bool nativeLayers = !e.javaEdition && !c.classic;
            if (item == "minecraft:bow") {
                if (c.usedTicks <= 0 || c.usedTicks >= c.maxUseTicks)
                    return;
                arm.rotation.x = other.rotation.x = c.pitch - 90 - crouch;
                arm.rotation.y += yaw - side * 5;
                other.rotation.y += yaw + side * 27.5f;
                pose[left ? "leftitem" : "rightitem"].rotation.y -= side * 10;
            } else if (item == "minecraft:crossbow") {
                const auto& state = c.useOffhand ? e.offHandCrossbow : e.mainHandCrossbow;
                if (state.projectile != CrossbowState::Projectile::None)
                    return;
                const float draw = std::clamp(
                    c.usedTicks / static_cast<float>(CrossbowChargeTicks(state.quickCharge)), 0.0f, 1.0f);
                arm.rotation = {-60, -45 * side, -2.5f * side};
                other.position.z = 0.5f;
                other.rotation = {-65 - 5 * draw, side * 30 * draw, side * (20 + 10 * draw)};
            } else if (item == "minecraft:trident") {
                const float charge = std::clamp(c.usedTicks / 10.0f, 0.0f, 1.0f);
                const float idle = 2.865f * (1 + std::cos(glm::radians(c.life * 103.2f)));
                arm.rotation = {0.5f * arm.rotation.x - 143.5f - 22.5f * charge, 0,
                                arm.rotation.z - side * idle};
            } else if (item.ends_with("_spear")) {
                const auto angles = hand::spear::ThirdPersonArmUse(
                    item, c.usedTicks, !left, glm::radians(c.pitch), glm::radians(yaw),
                    e.Has(flag::Gliding) || c.swimAmount > 0.0f);
                arm.rotation = glm::degrees(glm::vec3(angles.x, angles.y, angles.z));
            } else if (item == "minecraft:spyglass") {
                const glm::vec3 aim(std::clamp(c.pitch - 105 - crouch, -170.0f, 180.0f),
                                    side * std::clamp(side * yaw - 15, -60.0f, 90.0f), side * 5);
                arm.rotation = nativeLayers ? arm.rotation + aim : aim;
            } else if (item == "minecraft:goat_horn" || item == "minecraft:brush") {
                const bool horn = item == "minecraft:goat_horn";
                const glm::vec3 aim(std::clamp(c.pitch, -43.0f, 14.0f) - (horn ? 75 : 50),
                                    side * (std::clamp(side * yaw, -37.0f, 43.0f) - (horn ? 30 : 0)),
                                    side * 5);
                arm.rotation = nativeLayers ? arm.rotation + aim : aim;
                if (horn && !e.javaEdition) {
                    auto& grip = pose[left ? "leftitem" : "rightitem"];
                    grip.rotation = {15, 0, side * 100};
                    grip.position = {side * 4, 0, 1};
                }
            } else if (eating) {
                const float lift = std::clamp(c.usedTicks / 4.0f, 0.0f, 1.0f);
                const float bite = 11.25f * std::abs(std::sin(c.usedTicks * pi / 4));
                arm.rotation += lift * glm::vec3(bite - 60, side * (bite - 22.5f), side * (bite - 5.625f));
            }
        }
    }

    float RiderRootYOffset(std::string_view mountType) {
        return mountType == "minecraft:minecart" || mountType == "minecraft:boat" ||
                       mountType == "minecraft:chest_boat" || mountType == "minecraft:strider"
                   ? -3.0f
                   : 0.0f;
    }

    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations) {
        return (bedrockAnimations || standardRig) &&
               !(firstPerson ? anim::ClassicFirstPerson(bedrockAnimations)
                             : anim::ClassicThirdPerson(bedrockAnimations));
    }

    void SwimBlend::Tick(const Entity& entity) {
        previous = current;
        const bool horizontal = entity.Has(flag::Swimming) || entity.crawling;
        current = std::clamp(current + (horizontal ? 0.1f : -0.1f), 0.0f, 1.0f);
    }

    float SwimBlend::Sample(float partialTick) const {
        return std::lerp(previous, current, partialTick);
    }

    molang::Scope PlayerRenderScope(const QueryContext& c, float attackTime, bool paperDoll) {
        // Interned once; setting variables by symbol avoids string hashing per frame.
        static const molang::Symbol kFirstPerson = molang::Intern("is_first_person"),
                                    kPaperDoll = molang::Intern("is_paperdoll"),
                                    kAttackTime = molang::Intern("attack_time"),
                                    kXRotation = molang::Intern("player_x_rotation"),
                                    kSwim = molang::Intern("swim_amount"),
                                    kHelmet = molang::Intern("helmet_layer_visible"),
                                    kChest = molang::Intern("chest_layer_visible"),
                                    kLegs = molang::Intern("leg_layer_visible"),
                                    kBoots = molang::Intern("boot_layer_visible"),
                                    kMainMap = molang::Intern("mainhand_map_or_photo"),
                                    kOffMap = molang::Intern("offhand_map_or_photo"),
                                    kTwoHandedMap = molang::Intern("two_handed_map"),
                                    kItemUse = molang::Intern("item_use_normalized");
        molang::Scope scope;
        const Entity& player = *c.e;
        const auto empty = [](std::string_view item) {
            return item.empty() || item == "minecraft:air";
        };
        const auto mapOrPhoto = [](std::string_view item) {
            return item == "minecraft:filled_map" || item == "minecraft:photo_item";
        };
        const bool mainMap = mapOrPhoto(player.mainHand);
        auto& vars = scope.variables;
        vars.reserve(13);
        vars.SetNumber(kFirstPerson, c.firstPerson);
        vars.SetNumber(kPaperDoll, paperDoll);
        vars.SetNumber(kAttackTime, attackTime);
        vars.SetNumber(kXRotation, c.pitch);
        vars.SetNumber(kSwim, c.swimAmount);
        vars.SetNumber(kHelmet, empty(player.armor[0]));
        vars.SetNumber(kChest, 1);
        vars.SetNumber(kLegs, 1);
        vars.SetNumber(kBoots, 1);
        vars.SetNumber(kMainMap, mainMap);
        vars.SetNumber(kOffMap, mapOrPhoto(player.offHand));
        vars.SetNumber(kTwoHandedMap, mainMap && empty(player.offHand));
        const float remaining = c.using_ && !c.useOffhand && c.maxUseTicks > 0
                                    ? 1 - std::clamp(c.usedTicks / c.maxUseTicks, 0.0f, 1.0f)
                                    : 0.0f;
        vars.SetNumber(kItemUse, remaining);
        return scope;
    }

    float CapeFlapAmount(glm::vec3 lag, float bodyYaw) {
        const float vertical = std::clamp((lag.y * 40.0f + 6.0f) / 126.0f, 0.0f, 1.0f);
        const float distance = glm::length(glm::vec2(lag.x, lag.z));
        if (distance < 0.0001f)
            return vertical;

        using physics::bds::CurrentSineEntry;
        using physics::bds::SineIndex;
        const float phase = (-glm::radians(bodyYaw) - pi) * 10430.378f;
        const glm::vec2 behind(CurrentSineEntry(SineIndex(phase)),
                               CurrentSineEntry(SineIndex(phase + 16384.0f)));
        const float alignment = std::clamp(glm::dot(glm::vec2(lag.x, lag.z) / distance, behind), 0.0f, 1.0f);
        const float horizontal = std::min((std::abs(lag.x) + std::abs(lag.z)) * alignment * 50.0f, 90.0f);
        return std::min(vertical + horizontal / 126.0f, 1.0f);
    }

    void HoldCrossbow(attachable::Pose& pose, const QueryContext& c, bool leftHanded) {
        const auto& e = *c.e;
        const bool mainLoaded = e.mainHand == "minecraft:crossbow" &&
                                e.mainHandCrossbow.projectile != CrossbowState::Projectile::None;
        const bool offLoaded = e.offHand == "minecraft:crossbow" &&
                               e.offHandCrossbow.projectile != CrossbowState::Projectile::None;
        const bool offhand = c.using_ ? c.useOffhand : !mainLoaded;
        if (!(offhand ? offLoaded : mainLoaded))
            return;

        const bool left = leftHanded != offhand;
        const float side = left ? -1.0f : 1.0f;
        const float yaw = side * math::WrapDegrees(c.headYaw - c.bodyYaw);
        const bool sneaking = e.Has(flag::Sneaking);
        auto& lead = pose[left ? "leftarm" : "rightarm"].rotation;
        auto& support = pose[left ? "rightarm" : "leftarm"].rotation;
        if (!e.Has(flag::Swimming)) {
            lead.x = support.x = c.pitch - 93 - (sneaking ? 27 : 0);
            lead.y = side * std::clamp(yaw, -60.0f, 45.0f);
            support.y = side * (42 + std::clamp(yaw, -45.0f, 5.0f));
        }
        if (sneaking)
            support.z -= 15 * side;
    }

    attachable::Pose PlayerPose(const QueryContext& c, float attack, bool leftHanded, bool eating,
                                bool offhandSwing, std::array<SpearAttachmentMotion, 2>* spearMotion) {
        const auto& e = *c.e;
        const auto* mainSpear = spearMotion ? perlin::bedrock::FindSpear(e.mainHand) : nullptr;
        const auto* offSpear = spearMotion ? perlin::bedrock::FindSpear(e.offHand) : nullptr;
        const bool activeLeft = leftHanded != c.useOffhand;
        const bool nativeSpyglass = c.using_ && !c.classic && !e.javaEdition &&
                                    (c.useOffhand ? e.offHand : e.mainHand) == "minecraft:spyglass";
        const bool attackLeft = leftHanded != offhandSwing;
        attachable::Pose pose;
        const float yaw = math::WrapDegrees(c.headYaw - c.bodyYaw);
        const bool riding = e.Has(flag::Riding);
        const bool crouch = e.Has(flag::Sneaking) && !riding && !e.sleeping;
        const float moveSpeed =
            std::min(c.limbAmount, 1.0f) * (!e.javaEdition && e.Has(flag::Baby) ? 1.5f : 1.0f);
        const float stride = std::cos(glm::radians(38.17f * c.limbSwing)) * moveSpeed * 57.3f;
        const auto& activeItem = c.useOffhand ? e.offHand : e.mainHand;
        const bool suppressIdle =
            !e.javaEdition && c.using_ &&
            (activeItem == "minecraft:goat_horn" ||
             (!c.classic && (activeItem == "minecraft:spyglass" || activeItem == "minecraft:brush")));
        const float idle = suppressIdle ? 0.0f : 2.865f * (1 + std::cos(glm::radians(c.life * 103.2f)));
        pose["head"].rotation = {e.Has(flag::Gliding) ? -45.0f : c.pitch, yaw, 0};
        for (const bool left : {false, true}) {
            const float side = left ? -1.0f : 1.0f;
            const bool main = left == leftHanded;
            const auto& item = main ? e.mainHand : e.offHand;
            auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
            auto& leg = pose[left ? "leftleg" : "rightleg"].rotation;
            leg = riding ? glm::vec3(-81, side * 18, 0) : side * glm::vec3(stride * 1.4f, 0.1f, 0.1f);
            arm = {-side * stride - (riding ? 36 : 0), 0, side * idle};
            if (!item.empty() && item != "minecraft:air")
                arm.x = arm.x * 0.5f - 18;
            // Spyglass aim precedes the swim and attack layers.
            if (nativeSpyglass && left == activeLeft)
                UseItem(pose, c, left, false, yaw);
            if (crouch) {
                arm.x -= 5.7f;
                leg.x -= 28;
            }
            const bool shieldRaised =
                e.javaEdition ? item == "minecraft:shield" && (c.blocking || (!c.offhandParity && crouch)) &&
                                    (!c.offhandParity || !e.isSelf || main != c.useOffhand)
                              : c.blocking && ShieldBlocksInHand(e.mainHand, e.offHand, main,
                                                                 c.offhandParity && !c.useOffhand);
            if (shieldRaised) {
                arm += glm::vec3(-20, side * (main ? -30 : -20), -side * (main ? 25 : 20));
                if (!e.javaEdition) {
                    auto& grip = pose[left ? "leftitem" : "rightitem"];
                    const bool loaded = !main && e.mainHand == "minecraft:crossbow" &&
                                        e.mainHandCrossbow.projectile != CrossbowState::Projectile::None;
                    grip.position = {-side * (loaded ? 2.5f : 1.0f), loaded ? -2.0f : -3.0f, 0};
                    grip.rotation = {loaded ? 30.0f : 0.0f,
                                     -side * (main     ? 60
                                              : loaded ? 10
                                                       : 70),
                                     -side * (main     ? 45
                                              : loaded ? 50
                                                       : 65)};
                }
            }
        }
        if (riding && !e.javaEdition && e.riderRootYOffset != 0)
            pose["root"].position.y = e.riderRootYOffset;
        if (crouch) {
            pose["root"].position = {0, 1.25f, 9};
            pose["root"].rotation.x = 28;
            pose["body"].position.y = -2;
            pose["head"].position.y = -1;
            pose["head"].rotation.x -= 28;
        }
        if (c.swimAmount > 0 || (!e.javaEdition && e.crawling))
            Swim(pose, c, leftHanded ? mainSpear != nullptr : offSpear != nullptr,
                 leftHanded ? offSpear != nullptr : mainSpear != nullptr);
        if (e.sleeping)
            pose["head"].rotation = {30, 0, 0};
        if (attack > 0 && attack < 1 && !(offhandSwing ? offSpear : mainSpear)) {
            const float side = attackLeft ? -1.0f : 1.0f;
            const float remaining = 1 - attack;
            const float square = remaining * remaining;
            const float windup = std::sin(pi * square * square);
            const float strike = std::sin(pi * attack) + 1.2f * windup;
            const float twist = e.javaEdition ? 5.0f : 10.0f;
            pose["body"].rotation.y = side * twist * std::sin(2 * pi * std::sqrt(attack));
            auto& lead = pose[attackLeft ? "leftarm" : "rightarm"].rotation;
            lead.x -= 30 * strike;
            lead.y += side * (90 * windup - 30);
            pose[attackLeft ? "rightarm" : "leftarm"].rotation.x -= 10 * strike;
        }
        // The default look animation is entity-relative. The special poses face with the body.
        if (!e.javaEdition && !c.classic && !e.sleeping && !e.Has(flag::Gliding) && !e.Has(flag::Swimming)) {
            auto& head = pose["head"];
            head.rotation = {c.pitch, yaw, 0};
            head.entityRelativeRotation = true;
        }
        for (const bool left : {false, true}) {
            const bool main = left == leftHanded;
            const auto* spear = main ? mainSpear : offSpear;
            if (!spear)
                continue;
            const float side = left ? -1.0f : 1.0f;
            const bool usingSpear = c.using_ && main != c.useOffhand;
            const float jab = left == attackLeft ? attack : 0.0f;
            const auto motion = SampleSpear(*spear, jab, usingSpear ? c.usedTicks : -1.0f);
            // The broad swim predicate also matches crawling, which has its own aim.
            const bool swimmingOrGliding = (e.flags & (flag::Swimming | flag::Gliding)) != 0;
            const float aim = swimmingOrGliding ? -115 : c.pitch - (e.crawling ? 115 : 30);
            const float twist =
                !usingSpear && jab > 0 && jab < 1 ? side * 10 * std::sin(2 * pi * std::sqrt(jab)) : 0.0f;
            pose["body"].rotation.y += twist;
            auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
            arm.x = aim - (crouch ? 27 : 0) + motion.armRotation.x;
            if (!usingSpear && jab > 0 && jab < 1) {
                pose["body"].rotation.y += 10.0f * std::sin(2.0f * pi * std::sqrt(jab));
                arm.x += glm::degrees(hand::spear::ThirdPersonAttackArm(jab)) - motion.armRotation.x;
            }
            arm.y = side * (std::clamp(side * yaw, -60.0f, 45.0f) + motion.armRotation.y) - twist;
            arm.z += side * motion.armRotation.z;
            auto& grip = pose[left ? "leftitem" : "rightitem"];
            grip.position = {0, -1.5f, -1.5f};
            grip.rotation.x = motion.thirdPitch;
            (*spearMotion)[left] = {grip, kSpearMotionScale * motion.thirdReach, side * motion.thirdRoll};
        }
        if (c.using_ && !nativeSpyglass)
            UseItem(pose, c, activeLeft, eating, yaw);
        return pose;
    }

    float PlayerBodyYaw(float body, float facing, glm::vec2 movement, bool swinging) {
        float target = body;
        if (swinging)
            target = facing;
        else if (glm::length(movement) > 0.05f)
            target = glm::degrees(std::atan2(movement.y, movement.x)) - 90.0f;
        body += 0.3f * math::WrapDegrees(target - body);
        const float gap = std::clamp(math::WrapDegrees(facing - body), -75.0f, 75.0f);
        const float excess = std::max(std::abs(gap) - 50.0f, 0.0f);
        return math::WrapDegrees(facing - gap + std::copysign(excess * 0.75f, gap));
    }

    void WalkCycle::Reset(uint32_t lastJump) {
        *this = {};
        jumpSerial = lastJump;
    }

    void WalkCycle::Tick(const Entity& e, float horizontal, float bodyTurn, bool hurt) {
        if (e.Has(flag::Riding) || e.vehicleUid != 0) {
            previousSpeed = speed = 0;
            jumpSerial = e.jumpSerial;
            jumpWait = 0;
            jumping = false;
            return;
        }
        if (e.jumpSerial != jumpSerial) {
            jumpSerial = e.jumpSerial;
            // A server can send the jump event before the position leaves the ground.
            jumpWait = 5;
        }
        if (e.onGround) {
            jumping = false;
            jumpWait = std::max(0, jumpWait - 1);
        } else if (jumpWait > 0) {
            jumping = true;
            jumpWait = 0;
        }
        const float input =
            horizontal > 0 ? std::min(0.4f, horizontal * 1.6f) : std::min(0.2f, std::abs(bodyTurn) * 0.02f);
        const float modifier = (hurt || e.Has(flag::Onfire) ? 1.5f : 1.0f) * (jumping ? 0.35f : 1.0f);
        previousSpeed = speed;
        speed = speed * 0.6f + modifier * input;
        distance += speed;
    }

    WalkSample WalkCycle::Sample(float partialTick) const {
        return {distance - speed * (1.0f - partialTick), std::lerp(previousSpeed, speed, partialTick)};
    }

    bool RemoteUseOffhand(const Entity& player, bool parity) {
        const auto& item = player.offHand;
        return parity && offhand::MainIdle(player.mainHand) &&
               (item == "minecraft:bow" || item == "minecraft:crossbow" || item == "minecraft:trident" ||
                item == "minecraft:spyglass" || item == "minecraft:brush" || item == "minecraft:goat_horn" ||
                ui::IsFood(item) || perlin::bedrock::FindSpear(item));
    }

}
