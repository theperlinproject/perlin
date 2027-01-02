#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/entity/HeldUse.hpp"
#include "client/systems/hand/SpearAnimation.hpp"
#include "client/systems/entity/AnimationSet.hpp"
#include "client/systems/player/OffhandRules.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/camera/CameraEffects.hpp"
#include "util/Angles.hpp"
#include "world/movement/SineTable.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace perlin::entity::bedrock {
    namespace {
        constexpr float pi = std::numbers::pi_v<float>;

        float IdleSway(const QueryContext& c) {
            return 2.865f * (1 + std::cos(glm::radians(c.life * 103.2f)));
        }

        struct Stroke {
            float reach = 0, recover = 0, sweep = 0, kick = 0;

            // The authored Y and Z half-turns compose to one half-turn on X.
            glm::vec3 Turn(float side) const {
                return {-180 + 90 * (reach - recover), 0, -side * sweep};
            }

            // Later poses add to the arm, so it keeps its half-turns on Y and Z.
            glm::vec3 Arm(float side) const {
                return Turn(side) + glm::vec3(180, 180, -side * 180);
            }
        };

        Stroke LieInWater(attachable::Pose& pose, const QueryContext& c) {
            const bool crawl = c.e->crawling;
            const float pitch = crawl ? 0.0f : c.pitch;
            auto& root = pose["root"];
            root.rotation.x = c.swimAmount * (90.0f + pitch);
            root.position = c.swimAmount * glm::vec3(0, 5 + 17 * std::sin(glm::radians(pitch)),
                                                     17 * std::cos(glm::radians(pitch)));

            // Crawling follows distance, so stopping mid-stride holds the arms in place.
            const float phase = std::fmod(crawl ? c.limbSwing / 15.0f : c.swimTime, 1.3f);
            Stroke stroke;
            stroke.reach = std::clamp((phase - 0.7f) / 0.4f, 0.0f, 1.0f);
            stroke.recover = std::max(0.0f, (phase - 1.1f) / 0.2f);
            stroke.sweep = 107.2f * std::min(phase / 0.7f, 1.0f - stroke.reach);
            stroke.kick = 17.2f * std::cos(glm::radians(crawl ? 30 * c.limbSwing : 390 * c.life));
            return stroke;
        }

        float SwimmingHeadPitch(const QueryContext& c) {
            return std::lerp(c.pitch, -45.0f, c.swimAmount);
        }

        glm::vec3 ToolAim(HeldUse tool, const QueryContext& c, float side, float yaw) {
            if (tool == HeldUse::Spyglass) {
                const float crouch = c.e->Has(flag::Sneaking) ? 15.0f : 0.0f;
                return {std::clamp(c.pitch - 105 - crouch, -170.0f, 180.0f),
                        side * std::clamp(side * yaw - 15, -60.0f, 90.0f), side * 5};
            }
            const bool horn = tool == HeldUse::Horn;
            return {std::clamp(c.pitch, -43.0f, 14.0f) - (horn ? 75 : 50),
                    side * (std::clamp(side * yaw, -37.0f, 43.0f) - (horn ? 30 : 0)), side * 5};
        }

        bool Tool(HeldUse use) {
            return use == HeldUse::Spyglass || use == HeldUse::Horn || use == HeldUse::Brush;
        }

        const std::string& UsedItem(const QueryContext& c) {
            return c.useOffhand ? c.e->offHand : c.e->mainHand;
        }

        struct ConsumeProgress {
            float lift = 0, bite = 0;
        };

        // The arm rises over the ticks that come before the last 24, then bites every four ticks.
        ConsumeProgress ConsumeAt(float tick, float duration) {
            const float grace = duration - 24;
            if (tick < grace)
                return {tick / grace, 0};
            return {1, std::fmod(tick - grace, 4.0f) / 4};
        }

        ConsumeProgress Consume(float ticks, float duration) {
            const float tick = std::floor(ticks);
            const auto from = ConsumeAt(tick, duration), to = ConsumeAt(tick + 1, duration);
            return {std::lerp(from.lift, to.lift, ticks - tick), std::lerp(from.bite, to.bite, ticks - tick)};
        }

        void UseItem(attachable::Pose& pose, const QueryContext& c, HeldUse use, bool left, float yaw) {
            const auto& e = *c.e;
            auto& arm = pose[left ? "leftarm" : "rightarm"];
            auto& other = pose[left ? "rightarm" : "leftarm"];
            const float side = left ? -1.0f : 1.0f;
            if (use == HeldUse::Bow) {
                if (c.usedTicks <= 0 || c.usedTicks >= c.maxUseTicks)
                    return;
                arm.rotation.x = other.rotation.x = c.pitch - 90 - (e.Has(flag::Sneaking) ? 15.0f : 0.0f);
                arm.rotation.y += yaw - side * 5;
                other.rotation.y += yaw + side * 27.5f;
                pose[left ? "leftitem" : "rightitem"].rotation.y -= side * 10;
            } else if (use == HeldUse::Crossbow) {
                const auto& state = c.useOffhand ? e.offHandCrossbow : e.mainHandCrossbow;
                if (state.projectile != CrossbowState::Projectile::None)
                    return;
                const float draw = std::clamp(
                    c.usedTicks / static_cast<float>(CrossbowChargeTicks(state.quickCharge)), 0.0f, 1.0f);
                arm.rotation = {-60, -45 * side, -2.5f * side};
                other.position.z = 0.5f;
                other.rotation = {-65 - 5 * draw, side * 30 * draw, side * (20 + 10 * draw)};
            } else if (use == HeldUse::Trident) {
                const float charge = std::clamp(c.usedTicks / 10.0f, 0.0f, 1.0f);
                arm.rotation = {0.5f * arm.rotation.x - 143.5f - 22.5f * charge, 0,
                                arm.rotation.z - side * IdleSway(c)};
            } else if (use == HeldUse::Spear) {
                const auto angles = hand::spear::ThirdPersonArmUse(
                    UsedItem(c), c.usedTicks, !left, glm::radians(c.pitch), glm::radians(yaw),
                    e.Has(flag::Gliding) || c.swimAmount > 0.0f);
                arm.rotation = glm::degrees(glm::vec3(angles.x, angles.y, angles.z));
            } else if (use == HeldUse::Food) {
                const auto [lift, bite] = Consume(c.usedTicks, c.maxUseTicks);
                arm.rotation += lift * glm::vec3(-60, side * -22.5f, side * -5.625f) +
                                11.25f * bite * glm::vec3(1, side, side);
            }
        }

        void Walk(attachable::Pose& pose, const QueryContext& c, bool leftHanded, float speed, float idle) {
            const auto& e = *c.e;
            const bool riding = e.Has(flag::Riding);
            const float stride = riding ? 0.0f
                                        : std::cos(glm::radians(38.17f * c.limbSwing)) * speed /
                                              c.glidingSpeed * 57.3f;
            for (const bool left : {false, true}) {
                const float side = left ? -1.0f : 1.0f;
                auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
                pose[left ? "leftleg" : "rightleg"].rotation =
                    riding ? glm::vec3(-81, side * 18, 0) : side * glm::vec3(stride * 1.4f, 0.1f, 0.1f);
                arm = {-side * stride - (riding ? 36 : 0), 0, side * idle};
                if (!EmptyHand(left == leftHanded ? e.mainHand : e.offHand))
                    arm.x = arm.x * 0.5f - 18;
            }
        }

        bool Crouching(const Entity& e) {
            return e.Has(flag::Sneaking) && !e.Has(flag::Riding) && !e.sleeping;
        }

        void Crouch(attachable::Pose& pose) {
            for (const char* arm : {"rightarm", "leftarm"})
                pose[arm].rotation.x -= 5.7f;
            for (const char* leg : {"rightleg", "leftleg"})
                pose[leg].rotation.x -= 28;
            pose["root"].position = {0, 1.25f, 9};
            pose["root"].rotation.x = 28;
            pose["body"].position.y = -2;
            pose["head"].position.y = -1;
            pose["head"].rotation.x -= 28;
        }

        void RaiseShield(attachable::Pose& pose, bool left, bool main) {
            const float side = left ? -1.0f : 1.0f;
            pose[left ? "leftarm" : "rightarm"].rotation +=
                glm::vec3(-20, side * (main ? -30 : -20), -side * (main ? 25 : 20));
        }

        void Strike(attachable::Pose& pose, float attack, bool left, float twist) {
            const float side = left ? -1.0f : 1.0f;
            const float remaining = 1 - attack;
            const float square = remaining * remaining;
            const float windup = std::sin(pi * square * square);
            const float strike = std::sin(pi * attack) + 1.2f * windup;
            pose["body"].rotation.y = side * twist * std::sin(2 * pi * std::sqrt(attack));
            auto& lead = pose[left ? "leftarm" : "rightarm"].rotation;
            lead.x -= 30 * strike;
            lead.y += side * (90 * windup - 30);
            pose[left ? "rightarm" : "leftarm"].rotation.x -= 10 * strike;
        }
    }

    float RiderRootYOffset(std::string_view mountType) {
        return mountType == "minecraft:minecart" || mountType == "minecraft:boat" ||
                       mountType == "minecraft:chest_boat" || mountType == "minecraft:strider"
                   ? -3.0f
                   : 0.0f;
    }

    bool UsePlayerPose(bool standardRig, bool firstPerson, bool bedrockAnimations) {
        const PlayerLook look = ChooseLook(firstPerson, bedrockAnimations);
        return look == PlayerLook::Bedrock || (look == PlayerLook::BedrockPosesOnly && standardRig);
    }

    void SwimBlend::Reset(const Entity& entity) {
        previous = current = entity.Has(flag::Swimming) ? 1.0f : 0.0f;
    }

    void SwimBlend::Tick(const Entity& entity) {
        previous = current;
        const bool horizontal = entity.Has(flag::Swimming);
        current = std::clamp(current + (horizontal ? 0.1f : -0.1f), 0.0f, 1.0f);
    }

    float SwimBlend::Sample(float partialTick) const {
        return std::lerp(previous, current, partialTick);
    }

    molang::Scope PlayerRenderScope(const QueryContext& c, float attackTime, molang::VariableTable memory) {
        // Interned once; setting variables by symbol avoids string hashing per frame.
        static const std::array names{
            molang::Intern("is_first_person"),      molang::Intern("is_paperdoll"),
            molang::Intern("attack_time"),          molang::Intern("player_x_rotation"),
            molang::Intern("swim_amount"),          molang::Intern("helmet_layer_visible"),
            molang::Intern("chest_layer_visible"),  molang::Intern("leg_layer_visible"),
            molang::Intern("boot_layer_visible"),   molang::Intern("mainhand_map_or_photo"),
            molang::Intern("offhand_map_or_photo"), molang::Intern("two_handed_map"),
            molang::Intern("item_use_normalized"),
        };
        const Entity& player = *c.e;
        const auto empty = [](std::string_view item) {
            return item.empty() || item == "minecraft:air";
        };
        const auto mapOrPhoto = [](std::string_view item) {
            return item == "minecraft:filled_map" || item == "minecraft:photo_item";
        };
        const bool mainMap = mapOrPhoto(player.mainHand);
        const float remaining = c.using_ && !c.useOffhand && c.maxUseTicks > 0
                                    ? 1 - std::clamp(c.usedTicks / c.maxUseTicks, 0.0f, 1.0f)
                                    : 0.0f;
        const std::array<double, names.size()> values{
            double(c.firstPerson),
            0,
            attackTime,
            c.pitch,
            c.swimAmount,
            double(empty(player.armor[0])),
            1,
            1,
            1,
            double(mainMap),
            double(mapOrPhoto(player.offHand)),
            double(mainMap && empty(player.offHand)),
            remaining,
        };
        molang::Scope scope;
        scope.variables = std::move(memory);
        scope.variables.AssignNumbers(names, values);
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

    float GlidingSpeed(glm::vec3 velocity) {
        const float energy = glm::dot(velocity, velocity) / 0.2f;
        return std::max(1.0f, energy * energy * energy);
    }

    FlightRotation GlidingRotation(float seconds, float pitch, float yaw, glm::vec2 velocity) {
        const float ticks = seconds * 20.0f;
        FlightRotation rotation{(-90.0f - pitch) * std::clamp(ticks * ticks / 100.0f, 0.0f, 1.0f)};

        using physics::bds::CurrentSineEntry;
        using physics::bds::SineIndex;
        const float azimuth = (-glm::radians(yaw) - pi) * 10430.378f;
        const float elevation = -glm::radians(pitch) * 10430.378f;
        const glm::vec2 look =
            -CurrentSineEntry(SineIndex(elevation + 16384.0f)) *
            glm::vec2(CurrentSineEntry(SineIndex(azimuth)), CurrentSineEntry(SineIndex(azimuth + 16384.0f)));
        const float cross = look.y * velocity.x - look.x * velocity.y;
        if (std::abs(cross) >= 0.0625f) {
            // Bedrock retains the horizontal component's length when looking up or down.
            const float dot = glm::dot(look, velocity) / glm::length(velocity);
            rotation.bank = std::copysign(glm::degrees(std::acos(std::clamp(dot, -1.0f, 1.0f))), cross);
        }
        return rotation;
    }

    attachable::BoneXform ElytraWingPose(ElytraMode mode, glm::vec2 speed, float swimAmount) {
        const glm::vec3 scale(1, 1, 2);
        switch (mode) {
        case ElytraMode::Gliding: {
            const float length = glm::length(speed);
            const float ratio =
                speed.y < 0 && length > 1e-4f ? 1 - std::pow(std::min(1.0f, -speed.y / length), 1.5f) : 1.0f;
            return {{2, 2, -2}, {15 + 5 * ratio, 0, -15 - 75 * ratio}, scale};
        }
        case ElytraMode::Sneaking:
            return {{2, 3, -2}, {20, -15, -45}, scale};
        case ElytraMode::Sleeping:
            return {{5, 4, -2}, {0, 0, -15}, scale};
        case ElytraMode::Swimming:
            return {{5, 2, -2}, {15 * swimAmount, 0, -15}, scale};
        default:
            return {{4.5f, 4, -2}, {15, 0, -13}, scale};
        }
    }

    attachable::BoneXform ElytraAnimation::Sample(const QueryContext& c, glm::vec2 speed) {
        using enum ElytraMode;
        static constexpr ElytraMode transitions[][4] = {
            {Gliding, Sneaking, Sleeping, Swimming}, {Sleeping, Swimming, Gliding, Resting},
            {Gliding, Sleeping, Swimming, Sneaking}, {Gliding, Sneaking, Swimming, Sleeping},
            {Gliding, Sneaking, Sleeping, Swimming},
        };
        if (c.now < sampled)
            *this = {};
        const bool active[] = {true, c.e->Has(flag::Gliding), c.e->Has(flag::Sneaking), c.e->sleeping,
                               (c.e->flags & flag::Swimming) != 0};
        const auto step = sampled < 0 ? 0.0f : static_cast<float>(c.now - sampled);
        sampled = c.now;
        if (step > 0) {
            ElytraMode next = Resting;
            for (const ElytraMode candidate : transitions[static_cast<size_t>(mode)])
                if (active[static_cast<size_t>(candidate)]) {
                    next = candidate;
                    break;
                }
            fade += step;
            if (next != mode) {
                previous = std::exchange(mode, next);
                fade = step;
            }
        }
        const float arrived = std::min(fade / 0.1f, 1.0f);
        attachable::BoneXform wing = ElytraWingPose(mode, speed, c.swimAmount);
        const attachable::BoneXform left = ElytraWingPose(previous, speed, c.swimAmount);
        wing.position = glm::mix(left.position, wing.position, arrived);
        wing.rotation = glm::mix(left.rotation, wing.rotation, arrived);
        return wing;
    }

    namespace {
        constexpr float sleepDuration = 5.0f;

        glm::dvec3 SleepingEye(glm::ivec3 bedHead, bool strawBed) {
            const double eyeY = strawBed ? 19.0 / 32.0 : 29.0 / 32.0;
            return glm::dvec3(bedHead) + glm::dvec3(0.5, eyeY, 0.5);
        }
    }

    glm::dvec3 SleepingAnchor(glm::ivec3 bedHead, bool strawBed) {
        constexpr double eyeOffset = 0.2;
        return SleepingEye(bedHead, strawBed) - glm::dvec3(0, eyeOffset, 0);
    }

    CameraPose SleepingCamera(glm::ivec3 bedHead, int direction, bool strawBed, float seconds) {
        const float t = std::clamp(seconds / sleepDuration, 0.0f, 1.0f);
        const float remaining = 1.0f - t;
        const float weight = t < 0.5f ? 1.0f - 4.0f * t * t * t : 4.0f * remaining * remaining * remaining;
        const float pitch = 40.0f * weight;
        const float bedYaw = -90.0f * (direction & 3);
        auto rotation = glm::rotate(glm::mat4(1), glm::radians(bedYaw), glm::vec3(0, 1, 0));
        rotation = glm::rotate(rotation, glm::radians(pitch), glm::vec3(1, 0, 0));
        const glm::vec3 offset = glm::vec3(rotation * glm::vec4(0, -0.9f, 0.8f, 0)) + glm::vec3(0, 1.55f, 0);
        return {glm::vec3(SleepingEye(bedHead, strawBed) + glm::dvec3(offset)), -90.0f - bedYaw, pitch};
    }

    float SleepingFade(float seconds) {
        const float opacity =
            seconds < sleepDuration ? seconds / sleepDuration : 1 - (seconds - sleepDuration) / 0.5f;
        return 0.863f * std::clamp(opacity, 0.0f, 1.0f);
    }

    glm::mat4 RiptideTransform(float pitch, double lifeTicks) {
        const auto tilt = glm::rotate(glm::mat4(1), glm::radians(-90.0f - pitch), glm::vec3(1, 0, 0));
        // The entity renderer mirrors the model's Z axis before applying this transform.
        const float spin = static_cast<float>(std::fmod(75.0 * lifeTicks, 360.0));
        return glm::rotate(tilt, glm::radians(spin), glm::vec3(0, 1, 0));
    }

    std::vector<attachable::Quad> RiptideEffect(double lifeTicks) {
        static const std::vector<attachable::Quad> shell = [] {
            attachable::Geometry geo;
            auto& box = geo.bones.emplace_back().cubes.emplace_back();
            box.origin = {-8, -16, -8};
            box.size = {16, 32, 16};
            attachable::BuiltMesh mesh;
            attachable::BuildMesh(geo, {}, {}, mesh);
            return std::move(mesh.body);
        }();

        std::vector<attachable::Quad> quads;
        quads.reserve(2 * shell.size());
        // The native renderer's first shell has zero scale.
        for (const int index : {1, 2}) {
            const float scale = 0.75f * index;
            const float offset = 24.0f - 16.0f * scale * (0.6f * index - 0.2f);
            const float angle = static_cast<float>(std::fmod((-45 - 5 * index) * lifeTicks, 360.0));
            const auto rotation =
                glm::mat3(glm::rotate(glm::mat4(1), glm::radians(angle), glm::vec3(0, 1, 0)));
            for (auto quad : shell) {
                for (auto& vertex : quad.p)
                    vertex = rotation * vertex * scale + glm::vec3(0, offset, 0);
                quad.n = rotation * quad.n;
                quads.push_back(quad);
            }
        }
        return quads;
    }

    float LookYaw(const QueryContext& c) {
        return std::clamp(math::WrapDegrees(c.headYaw - c.bodyYaw), -85.0f, 85.0f);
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
        const float yaw = side * LookYaw(c);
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

    attachable::Pose JavaPlayerPose(const QueryContext& c, float attack, bool leftHanded, bool offhandSwing,
                                    attachable::Pose pose) {
        const auto& e = *c.e;
        const float yaw = math::WrapDegrees(c.headYaw - c.bodyYaw);
        pose["head"].rotation = {e.Has(flag::Gliding) ? -45.0f : c.pitch, yaw, 0};
        Walk(pose, c, leftHanded, std::min(c.limbAmount, 1.0f), IdleSway(c));
        if (Crouching(e))
            Crouch(pose);
        for (const bool main : {true, false})
            if (c.blocking && HeldUseOf(main ? e.mainHand : e.offHand) == HeldUse::Shield)
                RaiseShield(pose, main == leftHanded, main);
        if (c.swimAmount > 0) {
            const Stroke stroke = LieInWater(pose, c);
            pose["head"].rotation.x = SwimmingHeadPitch(c);
            for (const bool left : {false, true}) {
                const float side = left ? -1.0f : 1.0f;
                auto& leg = pose[left ? "leftleg" : "rightleg"].rotation;
                auto& arm = pose[left ? "leftarm" : "rightarm"].rotation;
                leg.x = std::lerp(leg.x, side * stroke.kick, c.swimAmount);
                arm = glm::mix(arm, stroke.Turn(side), c.swimAmount);
            }
        }
        if (e.sleeping)
            pose["head"].rotation = {30, 0, 0};
        if (attack > 0 && attack < 1)
            Strike(pose, attack, leftHanded != offhandSwing, 5);
        if (c.using_) {
            const bool left = leftHanded != c.useOffhand;
            const HeldUse use = HeldUseOf(UsedItem(c));
            if (Tool(use))
                pose[left ? "leftarm" : "rightarm"].rotation = ToolAim(use, c, left ? -1.0f : 1.0f, yaw);
            else
                UseItem(pose, c, use, left, yaw);
        }
        return pose;
    }

    attachable::Pose PlayerPose(const QueryContext& c, float attack, bool leftHanded, bool offhandSwing,
                                std::array<SpearAttachmentMotion, 2>* spearMotion, attachable::Pose pose) {
        const auto& e = *c.e;
        const auto* mainSpear = spearMotion ? perlin::bedrock::FindSpear(e.mainHand) : nullptr;
        const auto* offSpear = spearMotion ? perlin::bedrock::FindSpear(e.offHand) : nullptr;
        const bool activeLeft = leftHanded != c.useOffhand;
        const bool attackLeft = leftHanded != offhandSwing;
        const HeldUse use = c.using_ ? HeldUseOf(UsedItem(c)) : HeldUse::None;
        const bool crouch = e.Has(flag::Sneaking) && !e.sleeping;
        const float yaw = LookYaw(c);
        const auto aimTool = [&](attachable::Pose& pose) {
            pose[activeLeft ? "leftarm" : "rightarm"].rotation +=
                ToolAim(use, c, activeLeft ? -1.0f : 1.0f, yaw);
        };
        Walk(pose, c, leftHanded, std::min(c.limbAmount, 1.0f) * (e.Has(flag::Baby) ? 1.5f : 1.0f),
             Tool(use) ? 0.0f : IdleSway(c));
        // Spyglass and trident aim precede the swim and attack layers.
        if (use == HeldUse::Spyglass)
            aimTool(pose);
        else if (use == HeldUse::Trident)
            UseItem(pose, c, use, activeLeft, yaw);
        if (crouch) {
            Crouch(pose);
            pose["rightleg"].rotation += glm::vec3(0, 0.1f, 0.1f);
            pose["leftleg"].rotation -= glm::vec3(0, 0.1f, 0.1f);
        }
        if (e.Has(flag::Riding) && e.riderRootYOffset != 0)
            pose["root"].position.y += e.riderRootYOffset;
        if (e.Has(flag::SpinAttack) && !e.Has(flag::Gliding)) {
            pose["leftarm"].rotation = {-45, 0, 0};
            pose["rightarm"].rotation = {45, 0, 0};
            pose["leftleg"].rotation = {45, -0.1f, -0.1f};
            pose["rightleg"].rotation = {-45, 0.1f, 0.1f};
        }
        if (c.swimAmount > 0 || e.crawling) {
            const Stroke stroke = LieInWater(pose, c);
            for (const bool left : {false, true}) {
                const float side = left ? -1.0f : 1.0f;
                pose[left ? "leftleg" : "rightleg"].rotation = {side * stroke.kick * c.swimAmount,
                                                                side * 0.1f, side * 0.1f};
                if (!(left == leftHanded ? mainSpear : offSpear))
                    pose[left ? "leftarm" : "rightarm"].rotation = stroke.Arm(side);
            }
        }
        if (e.sleeping) {
            pose["head"].rotation = {30, 0, 0};
            if (e.bedDirection >= 0) {
                constexpr std::array<float, 4> rotations = {90, 0, 270, 180};
                const float bedYaw = rotations[e.bedDirection & 3] + c.bodyYaw;
                const float radians = glm::radians(bedYaw);
                auto& root = pose["root"];
                root.position = {24 * std::cos(radians), 0, 24 * std::sin(radians)};
                root.rotation = {-90, 270 - bedYaw, 0};
            }
        }
        if (attack > 0 && attack < 1 && !(offhandSwing ? offSpear : mainSpear))
            Strike(pose, attack, attackLeft, 10);
        for (const bool left : {false, true}) {
            const bool main = left == leftHanded;
            if (!c.blocking ||
                !ShieldBlocksInHand(e.mainHand, e.offHand, main, c.offhandParity && !c.useOffhand))
                continue;
            RaiseShield(pose, left, main);
            const float side = left ? -1.0f : 1.0f;
            auto& grip = pose[left ? "leftitem" : "rightitem"];
            const bool loaded = !main && HeldUseOf(e.mainHand) == HeldUse::Crossbow &&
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
        // The default look animation is entity-relative. The special poses face with the body.
        if (!e.sleeping) {
            const bool gliding = e.Has(flag::Gliding), swimming = e.Has(flag::Swimming);
            auto& head = pose["head"];
            head.rotation = {gliding ? -45.0f : swimming ? SwimmingHeadPitch(c) : c.pitch, yaw, 0};
            head.entityRelativeRotation = !gliding && !swimming;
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
            arm.y = side * (std::clamp(side * yaw, -60.0f, 45.0f) + motion.armRotation.y) - twist;
            arm.z += side * motion.armRotation.z;
            auto& grip = pose[left ? "leftitem" : "rightitem"];
            grip.position = {0, -1.5f, -1.5f};
            grip.rotation.x = motion.thirdPitch;
            (*spearMotion)[left] = {grip, kSpearMotionScale * motion.thirdReach, side * motion.thirdRoll};
        }
        if (use == HeldUse::Horn || use == HeldUse::Brush)
            aimTool(pose);
        else if (use != HeldUse::Trident && !(c.useOffhand ? offSpear : mainSpear))
            UseItem(pose, c, use, activeLeft, yaw);
        if (use == HeldUse::Horn) {
            const float side = activeLeft ? -1.0f : 1.0f;
            auto& grip = pose[activeLeft ? "leftitem" : "rightitem"];
            grip.rotation = {15, 0, side * 100};
            grip.position = {side * 4, 0, 1};
        }
        return pose;
    }

    void BlendEmote(attachable::Pose& pose, const emotes::Pose& emote) {
        using attachable::EulerZYX;
        auto& head = pose["head"];
        if (head.entityRelativeRotation && !emote.wave) {
            // The emote turns the head with the torso, starting from where the player looks.
            const glm::mat3 torso(EulerZYX(pose["root"].rotation) * EulerZYX(pose["body"].rotation));
            head.rotation = attachable::AnglesZYX(glm::transpose(torso) * glm::mat3(EulerZYX(head.rotation)));
            head.entityRelativeRotation = false;
        }
        for (const char* arm : {"rightarm", "leftarm"}) {
            // The swimming arms are authored with half-turns on Y and Z.
            auto& angles = pose[arm].rotation;
            if (std::abs(angles.y) > 90)
                angles = {math::WrapDegrees(angles.x + 180), math::WrapDegrees(180 - angles.y),
                          math::WrapDegrees(angles.z + 180)};
        }
        emote.Blend(pose["rightarm"].rotation, pose["leftarm"].rotation, head.rotation, pose["body"].rotation,
                    pose["rightleg"].rotation, pose["leftleg"].rotation);
    }

    float PlayerBodyYaw(float body, float facing, glm::vec2 movement, bool swinging) {
        float target = body;
        if (swinging)
            target = facing;
        else if (glm::length(movement) > 0.05f)
            target = glm::degrees(std::atan2(movement.y, movement.x)) - 90.0f;
        return BodyWithinReach(body + 0.3f * math::WrapDegrees(target - body), facing, 75.0f);
    }

    void WalkCycle::Tick(const Entity& e, float horizontal, float bodyTurn, bool hurt) {
        if (e.Has(flag::Riding) || e.vehicleUid != 0) {
            previousSpeed = speed = 0;
            return;
        }
        const float input =
            horizontal > 0 ? std::min(0.4f, horizontal * 1.6f) : std::min(0.2f, std::abs(bodyTurn) * 0.02f);
        const float modifier = (hurt || e.Has(flag::Onfire) ? 1.5f : 1.0f) * (e.jumpGait ? 0.35f : 1.0f);
        previousSpeed = speed;
        speed = speed * 0.6f + modifier * input;
        distance += speed;
    }

    WalkSample WalkCycle::Sample(float partialTick) const {
        return {distance - speed * (1.0f - partialTick), std::lerp(previousSpeed, speed, partialTick)};
    }

    void PlayerGait::Reset(glm::dvec3 at, float facing) {
        *this = {};
        position = at;
        Face(facing);
    }

    void PlayerGait::Tick(const Entity& e, glm::dvec3 at, float facing, bool swinging, bool hurt) {
        const glm::vec2 step(at.x - position.x, at.z - position.z);
        const float horizontal = glm::length(step);
        if (horizontal > 8.0f) {
            Reset(at, facing);
            return;
        }
        const bool rider = e.Has(flag::Riding) || e.vehicleUid != 0;
        position = at;
        previousBodyYaw = bodyYaw;
        bodyYaw = rider ? facing : PlayerBodyYaw(bodyYaw, facing, step, swinging);
        // Interpolated positions of a player at rest differ by rounding.
        walk.Tick(e, horizontal > 1e-5f ? horizontal : 0.0f, math::WrapDegrees(bodyYaw - previousBodyYaw),
                  hurt);
    }

    float PlayerGait::BodyYaw(float partialTick) const {
        return previousBodyYaw + math::WrapDegrees(bodyYaw - previousBodyYaw) * partialTick;
    }

    bool RemoteUseOffhand(const Entity& player) {
        return offhand::MainIdle(player.mainHand) &&
               (DrawnFromHand(player.offHand) || HeldUseOf(player.offHand) == HeldUse::Food);
    }

    bool DrawnFromHand(const std::string& item) {
        const HeldUse use = HeldUseOf(item);
        return use == HeldUse::Bow || use == HeldUse::Crossbow || use == HeldUse::Trident || Tool(use) ||
               perlin::bedrock::FindSpear(item);
    }

}
