#include "world/movement/java/1.20.1/Physics.hpp"
#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/AnimationRules.hpp"
#include "client/systems/entity/HeldItemView.hpp"
#include "client/systems/entity/HeldUse.hpp"
#include "client/systems/entity/EntityHost.hpp"
#include "client/systems/entity/AnimalVariables.hpp"
#include "client/systems/entity/MobVariables.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/actor/ProjectileMotion.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include <string_view>
#include "client/systems/actor/SpearTiming.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/entity/NametagGlyphMesh.hpp"
#include "client/systems/actor/ClassicVisuals.hpp"
#include "client/systems/text/FontTexture.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "world/level/block/Blocks.hpp"
#include "client/systems/entity/CapeGeometry.hpp"
#include "client/systems/entity/CapePhysics.hpp"

#include <cstdio>
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Paths.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/actor/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/Glint.hpp"
#include "client/systems/sprites/TrimTexture.hpp"

#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"

#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <deque>
#include <functional>
#include <cmath>
#include <ranges>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/resources/Brand.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/sprites/ClientBadge.hpp"
#include "util/Strings.hpp"
#include "util/Angles.hpp"

namespace perlin::entity {
    using namespace std::string_view_literals;
    using attachable::Animation;
    using attachable::Pose;
    using molang::Value;

    namespace {

        void ApplyJavaCrouch(attachable::Pose& pose, const attachable::Geometry* g) {
            const auto find = [&](const char* name) -> const attachable::Bone* {
                if (g)
                    for (const auto& b : g->bones)
                        if (b.name == name)
                            return &b;
                return nullptr;
            };
            const auto pivotOf = [&](const char* name, glm::vec3 fallback) {
                const auto* b = find(name);
                return b ? b->pivot : fallback;
            };
            const auto restOf = [&](const char* name) {
                const auto* b = find(name);
                return b ? b->rotation : glm::vec3(0.0f);
            };
            const auto local = [&](const char* name, const glm::vec3& c, const glm::vec3& rot,
                                   const glm::vec3& pos) {
                return glm::translate(glm::mat4(1.0f), pos) * glm::translate(glm::mat4(1.0f), c) *
                       attachable::EulerZYX(restOf(name) + rot) * glm::translate(glm::mat4(1.0f), -c);
            };
            auto& body = pose["body"];
            const glm::vec3 bodyPivot = pivotOf("body", {0.0f, 24.0f, 0.0f});
            const glm::mat4 oldBody = local("body", bodyPivot, body.rotation, body.position);
            body.rotation.x += 28.64789f;
            body.position.y -= 3.2f;
            const glm::mat4 newBody = local("body", bodyPivot, body.rotation, body.position);
            const glm::mat4 invNew = glm::inverse(newBody);
            const auto refit = [&](const char* name, glm::vec3 fallbackPivot, float down, float extraX) {
                auto& x = pose[name];
                const glm::vec3 c = pivotOf(name, fallbackPivot);
                const glm::mat4 lowered =
                    glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -down, 0.0f)) * oldBody;
                glm::vec3 rot = x.rotation;
                rot.x += extraX;
                if (x.entityRelativeRotation) {
                    // The torso does not turn this bone, only its joint moves.
                    x.rotation = rot;
                    x.position = glm::vec3(invNew * lowered * glm::vec4(c + x.position, 1.0f)) - c;
                    return;
                }
                const glm::mat4 desired = lowered * local(name, c, rot, x.position);
                const glm::mat4 fit = invNew * desired;
                const glm::vec3 euler = attachable::AnglesZYX(glm::mat3(fit));
                x.rotation = euler - restOf(name);
                const glm::mat3 r(attachable::EulerZYX(euler));
                const glm::vec3 t(fit[3]);
                x.position = t - c + r * c;
            };
            refit("head", {0.0f, 24.0f, 0.0f}, 4.2f, 0.0f);
            refit("leftarm", {5.0f, 22.0f, 0.0f}, 3.2f, 22.91831f);
            refit("rightarm", {-5.0f, 22.0f, 0.0f}, 3.2f, 22.91831f);
            pose["leftleg"].position.z += 4.0f;
            pose["rightleg"].position.z += 4.0f;
            pose["root"].position.y -= 2.0f;
        }

    }
    namespace {
        bool ClassicRig(const Entity& e, const attachable::Geometry* geometry) {
            if (!e.isPlayer || !geometry ||
                (e.skin && (e.skin->persona || !ClassicModelName(e.skin->geometryName))))
                return false;
            if (!ClassicModelName(geometry->id))
                return false;
            // A custom rig may deliberately reuse the stock identifier. Do not
            // impose Java limb transforms on additional independent bones.
            if (e.skin && !e.skin->geometryJson.empty() && !e.skin->legacyUpgraded) {
                for (const auto& b : geometry->bones) {
                    static constexpr std::string_view allowed[] = {"root",
                                                                   "body",
                                                                   "waist",
                                                                   "head",
                                                                   "hat",
                                                                   "jacket",
                                                                   "leftarm",
                                                                   "rightarm",
                                                                   "leftleg",
                                                                   "rightleg",
                                                                   "leftsleeve",
                                                                   "rightsleeve",
                                                                   "leftpants",
                                                                   "rightpants",
                                                                   "leftitem",
                                                                   "rightitem",
                                                                   "cape",
                                                                   "leftarmclothing",
                                                                   "rightarmclothing",
                                                                   "leftlegclothing",
                                                                   "rightlegclothing"};
                    if (std::ranges::find(allowed, std::string_view(b.name)) == std::end(allowed))
                        return false;
                }
            }
            return true;
        }
    }

    namespace {
        constexpr float kAttachDrop = -24.0f;

        float MaxUseTicks(const std::string& item, const CrossbowState& crossbow) {
            if (EmptyHand(item))
                return 0.0f;
            switch (HeldUseOf(item)) {
            case HeldUse::Crossbow:
                return static_cast<float>(bedrock::CrossbowChargeTicks(crossbow.quickCharge));
            case HeldUse::Food:
                return static_cast<float>(items::find(item).useTicks);
            case HeldUse::Spyglass:
                return 1200.0f;
            default:
                return 72000.0f;
            }
        }
    }

    namespace {
        // Lists that every pose fills again.
        struct Scratch {
            // What the actor, a layer with its own joints and one piece of armor wear.
            Pose pose, fitted, wings, offsets;
            molang::Scope player;
            std::string geometryName, textureName;
            std::vector<std::string> materialNames;
            std::vector<std::pair<std::string_view, std::string_view>> materialRules;
            std::vector<std::pair<std::string_view, bool>> visibility;
            std::vector<std::string_view> materials, controllers;
            // The bones of the last layer before any was hidden, and their skeleton.
            std::vector<glm::mat4> worlds;
            BoundedVectorPool<glm::mat4, 128 * 1024, 16> layerBones;
            const attachable::Geometry* posed = nullptr;
        };
    }

    void EntityRenderer::ResolveRig(const Entity& e, View& v, bool builtinPlayer) {
        const uint64_t serial = e.isPlayer && e.skin ? e.skin->serial : 0;
        if (v.rig.serial == serial && v.rig.isPlayer == e.isPlayer && v.rig.builtin == builtinPlayer)
            return;
        View::Rig resolved;
        resolved.serial = serial;
        resolved.builtin = builtinPlayer;
        resolved.isPlayer = e.isPlayer;
        if (e.isPlayer && e.skin) {
            const SkinData& s = *e.skin;
            static const std::string slim = "geometry.humanoid.customSlim";
            const std::string& name = s.geometryName.empty() && s.slim ? slim : s.geometryName;
            GeometryEntry<attachable::GeometryLibrary>* entry = nullptr;
            {
                std::lock_guard lock(sharedMutex);
                skinOwners[s.serial] = e.skin;
                if (!s.geometryJson.empty() && !s.legacyUpgraded)
                    entry = &skinGeometry[s.serial];
            }
            if (entry) {
                std::call_once(entry->ready, [&] {
                    entry->value.Load(s.geometryJson);
                });
                resolved.library = &entry->value;
                resolved.player = resolved.library->Find(name);
            }
            if (!resolved.player && !name.empty())
                resolved.player = assets.Geometry(name, builtinPlayer);
            if (s.legacyUpgraded && resolved.player && resolved.player->textureHeight == 32)
                resolved.player = nullptr;
        }
        v.rig = std::move(resolved);
    }

    bool EntityRenderer::Build(const Entity& e, View& v, const FrameIn& in, std::vector<Layer>& layers,
                               float& outScale, bool inUi) {
        thread_local Scratch scratch;
        // The last pose has been consumed. Recycle its matrix storage on this
        // worker, keeping the new layers independent until the next rebuild.
        for (auto& layer : layers | std::views::reverse)
            scratch.layerBones.Release(std::move(layer.bones));
        layers.clear();
        const AnimationRules& rules = animations.For(e);
        const PlayerLook look = v.fp ? animations.firstPerson : animations.thirdPerson;
        const bool javaLook = animations.thirdPerson == PlayerLook::Java;
        const bool bedrockPlayer = e.isPlayer && look == PlayerLook::Bedrock;
        // Its scripts then pose the player from the start, like those of a mob.
        const bool packPlayer = bedrockPlayer && assets.PackMovesPlayer();
        const bool builtinPlayer = bedrockPlayer && !packPlayer;
        const bool bedrockActor = bedrockPlayer && !rules.java;
        const bool nativePlayerActor = builtinPlayer && !rules.java;
        const ClientEntityDef* def = assets.Entity(e.type, builtinPlayer);
        if (!def)
            return false;
        EntityHost host;
        host.e = &e;
        if (in.time < v.posedAt)
            v.playing.clear();
        // A pose can be reused for a few frames, and one frame can need it twice.
        host.dt = v.posedAt < 0 || in.time < v.posedAt
                      ? v.dt
                      : static_cast<float>(std::min(in.time - v.posedAt, 0.25));
        v.posedAt = in.time;
        host.now = in.time;
        host.partial = in.partialTick;
        host.classic = javaLook;
        host.java = rules.java;
        host.bedrock = !rules.java && animations.thirdPerson == PlayerLook::Bedrock;
        host.walkDistance = v.walkDistance;
        if (e.isSelf)
            host.swingDuration = in.ownSwingDuration;
        host.limbSwing = v.limbSwing;
        host.limbAmount = v.limbAmount;
        if (bedrockActor) {
            const auto walk = v.gait.Walk(static_cast<float>(v.limbAcc / 0.05));
            host.limbSwing = walk.distance;
            host.limbAmount = walk.speed;
            if (e.Has(flag::Gliding))
                host.glidingSpeed = bedrock::GlidingSpeed(v.glideVelocity);
        }
        if (!e.isPlayer && !javaLook && !rules.java && e.ticked) {
            // The whole step of the last tick, so that a picture between two ticks never reads zero.
            const glm::dvec3 step = (e.pos - e.prevPos) * 20.0;
            host.groundSpeed = static_cast<float>(glm::length(step));
            host.verticalSpeed = static_cast<float>(step.y);
        } else {
            host.groundSpeed = v.groundSpeed;
            host.verticalSpeed = v.verticalSpeed;
        }
        host.capeFlap = v.capeFlap;
        host.bodyYaw = v.yaw;
        host.headYaw = v.headYaw;
        host.pitch = v.pitch;
        if (v.fp) {
            // The hand is drawn in front of the camera and already turns with it.
            host.pitch = 0;
            host.bodyYaw = v.headYaw;
        }
        host.life = static_cast<float>(in.time - v.born);
        host.dx = static_cast<float>(v.pos.x - v.lastPos.x) * 20.0f;
        host.dy = static_cast<float>(v.pos.y - v.lastPos.y) * 20.0f;
        host.dz = static_cast<float>(v.pos.z - v.lastPos.z) * 20.0f;
        host.yawSpeed = v.yawSpeed;
        host.standAmount = v.standAmount;
        host.sitAmount = v.sitAmount;
        const bool bedrockMob = !e.isPlayer && !javaLook;
        host.swimAmount = bedrockActor || bedrockMob
                              ? v.swimBlend.Sample(static_cast<float>(v.limbAcc / 0.05))
                              : v.swimAmount;
        host.swimTime = static_cast<float>(v.swimTime);
        host.lieAmount = v.lieAmount;
        host.swellAmount = v.swellAmount;
        host.hurtTime = v.hurtTimer * 20.0f;
        host.deathTicks = v.deathTime * 20.0f;
        host.attackTime = v.attackTime;
        host.pos = v.pos;
        host.camera = in.camera;
        host.cameraYaw = in.cameraYaw;
        host.cameraPitch = in.cameraPitch;
        host.firstPerson = v.fp;
        host.inUi = inUi;
        host.packSettings = &assets.packSettings;
        host.offhandParity = rules.offhandParity;
        {
            host.useOffhand = e.isSelf ? in.ownUseOffhand && !e.offHand.empty() : rules.remoteUsesOffhand(e);
            const std::string& usedItem = host.useOffhand ? e.offHand : e.mainHand;
            host.maxUseTicks =
                MaxUseTicks(usedItem, host.useOffhand ? e.offHandCrossbow : e.mainHandCrossbow);
            if (v.fp && fp) {
                host.using_ = fp->using_;
                host.usedTicks = fp->usedTicks;
                host.blocking = fp->blocking;
                host.offArmHeight = fp->offArmHeight;
            } else {
                host.using_ = v.usingSince.has_value();
                host.usedTicks = host.using_ ? static_cast<float>((v.now - *v.usingSince) * 20.0) : 0.0f;
                if (e.isSelf && animations.thirdPerson == PlayerLook::Bedrock)
                    if (const auto ticks =
                            rules.ownUseTicks(usedItem, {in.ownRangedUseTicks, in.ownConsumeTicks,
                                                         in.ownSpyglassScope, in.ownUsedItem})) {
                        host.using_ = *ticks >= 0.0f;
                        host.usedTicks = std::max(0.0f, *ticks);
                    }
                host.blocking = rules.blocking(host);
            }
        }
        v.blockingShield = host.blocking;
        v.nativeItemUse = {host.using_ ? host.usedTicks : -1.0f, host.useOffhand};
        host.timeOfDay = std::fmod(in.worldTicks, 24000.0) / 24000.0;
        host.day = std::floor(in.worldTicks / 24000.0);
        // Native poses only need a fresh render scope. Keep any pack variables
        // and script initialization in the persistent scope for the other mode.
        if (builtinPlayer)
            scratch.player = bedrock::PlayerRenderScope(host, v.fp && fp ? fp->attackTime : v.attackTime,
                                                        std::move(scratch.player.variables));
        molang::Scope& scope = builtinPlayer ? scratch.player : v.scope;
        struct HostGuard {
            molang::Scope& sc;
            HostGuard(molang::Scope& sc, molang::Host& host) : sc(sc) {
                sc.host = &host;
            }
            ~HostGuard() {
                sc.host = nullptr;
            }
        } hostGuard{scope, host};
        // The clips a server plays on a player use the names and variables of the packs.
        const ClientEntityDef* extras =
            e.isPlayer && look != PlayerLook::Java && !v.fp && !packPlayer ? assets.PlayerExtras() : nullptr;
        const bool scripted = !builtinPlayer || !v.fp;
        const ClientEntityDef& scripts = builtinPlayer && scripted ? *assets.Entity(e.type) : *def;
        std::optional<HostGuard> scriptGuard;
        if (builtinPlayer && scripted)
            scriptGuard.emplace(v.scope, host);
        v.hasArmR = v.hasArmL = false;
        v.hasItemR = v.hasItemL = v.hasHeadItem = false;
        v.springBones.clear();
        const bool firstPose = packPlayer && !v.initialised;
        if (scripted) {
            molang::Scope& script = v.scope;
            // Interned once: per-frame variable updates use symbols, not strings.
            static const molang::Symbol kAttackTime = molang::Intern("attack_time"),
                                        kGlidingSpeed = molang::Intern("gliding_speed_value"),
                                        kFirstPerson = molang::Intern("is_first_person"),
                                        kArmHeight = molang::Intern("player_arm_height"),
                                        kBob = molang::Intern("bob_animation"),
                                        kShortArmRight = molang::Intern("short_arm_offset_right"),
                                        kShortArmLeft = molang::Intern("short_arm_offset_left"),
                                        kVr = molang::Intern("is_using_vr"),
                                        kVerticalSplit = molang::Intern("is_vertical_splitscreen"),
                                        kHorizontalSplit = molang::Intern("is_horizontal_splitscreen"),
                                        kMapFace = molang::Intern("map_face_icon"),
                                        kXRotation = molang::Intern("player_x_rotation"),
                                        kPaperDoll = molang::Intern("is_paperdoll"),
                                        kSpear = molang::Intern("is_brandishing_spear"),
                                        kSwim = molang::Intern("swim_amount"),
                                        kHoldingRight = molang::Intern("is_holding_right"),
                                        kHoldingLeft = molang::Intern("is_holding_left"),
                                        kSpyglass = molang::Intern("is_holding_spyglass"),
                                        kGoatHorn = molang::Intern("is_tooting_goat_horn"),
                                        kBrush = molang::Intern("is_using_brush"),
                                        kSneaking = molang::Intern("is_sneaking"),
                                        kCharge = molang::Intern("charge_amount"),
                                        kNearbyMobs = molang::Intern("damage_nearby_mobs"),
                                        kUseStartup = molang::Intern("use_item_startup_progress"),
                                        kUseInterval = molang::Intern("use_item_interval_progress");
            auto& vars = script.variables;
            for (const auto& name : v.localVariableNames)
                if (!e.molangVariables.contains(name))
                    vars.erase(name);
            v.localVariableNames.clear();
            // Server-provided overrides, resolved to symbols once per frame and
            // reapplied after each script stage.
            thread_local std::vector<std::pair<molang::Symbol, double>> overrides;
            overrides.clear();
            for (const auto& [name, value] : e.molangVariables) {
                v.localVariableNames.push_back(name);
                overrides.emplace_back(molang::Intern(name), value);
            }
            if (in.modVariables) {
                auto entry = in.modVariables->find(e.isSelf ? 0 : e.runtimeId);
                if (entry != in.modVariables->end()) {
                    for (const auto& [name, value] : entry->second) {
                        v.localVariableNames.push_back(name);
                        overrides.emplace_back(molang::Intern(name), value);
                    }
                }
            }
            const auto applyOverrides = [&] {
                for (const auto& [id, value] : overrides)
                    vars.SetNumber(id, value);
            };
            vars.SetNumber(kAttackTime, v.attackTime);
            vars.SetNumber(kGlidingSpeed, packPlayer ? host.glidingSpeed : 1.0);
            vars.SetNumber(kFirstPerson, v.fp ? 1 : 0);
            if (v.fp && fp) {
                vars.SetNumber(kAttackTime, fp->attackTime);
                vars.SetNumber(kArmHeight, fp->armHeight);
                vars.SetNumber(kBob, fp->bob ? 1 : 0);
                vars.SetNumber(kShortArmRight, 0);
                vars.SetNumber(kShortArmLeft, 0);
                vars.SetNumber(kVr, 0);
                vars.SetNumber(kVerticalSplit, 0);
                vars.SetNumber(kHorizontalSplit, 0);
            }
            vars.SetNumber(kMapFace, 0);
            vars.SetNumber(kXRotation, v.pitch);
            // The dolls of the HUD and the inventory are the player itself, not a skin on display.
            vars.SetNumber(kPaperDoll, 0);
            vars.SetNumber(kSpear, 0);
            if (bedrockMob)
                SetMobVariables(host, vars);
            applyOverrides();
            if (!v.initialised) {
                v.initialised = true;
                script.random.Seed(e.runtimeId ^ (static_cast<uint64_t>(e.uniqueId) << 1));
                for (const auto& s : scripts.initialize)
                    s->Eval(script);
            }
            applyOverrides();
            for (const auto& s : scripts.preAnimation)
                s->Eval(script);
            applyOverrides();
            if (in.watches) {
                const auto it = in.watches->find(e.isSelf ? 0 : e.runtimeId);
                if (it != in.watches->end())
                    for (const auto& watch : it->second) {
                        std::unique_lock lock(watch->mutex, std::try_to_lock);
                        if (!lock)
                            continue;
                        watch->values.clear();
                        for (const auto& name : watch->names) {
                            const auto* value = vars.Find(molang::Intern(name));
                            if (value && value->IsNumber() && std::isfinite(value->n))
                                watch->values.emplace_back(name, value->n);
                        }
                        ++watch->sequence;
                    }
            }
            if (e.isPlayer) {
                const HeldUse tool = e.Has(flag::UsingItem) ? HeldUseOf(e.mainHand) : HeldUse::None;
                vars.SetNumber(kSwim, host.swimAmount);
                vars.SetNumber(kHoldingRight, e.mainHand.empty() ? 0.0 : 1.0);
                vars.SetNumber(kHoldingLeft, e.offHand.empty() ? 0.0 : 1.0);
                vars.SetNumber(kSpyglass, tool == HeldUse::Spyglass);
                vars.SetNumber(kGoatHorn, tool == HeldUse::Horn);
                vars.SetNumber(kBrush, tool == HeldUse::Brush);
            }
            if (packPlayer) {
                const HeldUse tool =
                    host.using_ ? HeldUseOf(host.useOffhand ? e.offHand : e.mainHand) : HeldUse::None;
                const int tick = static_cast<int>(host.usedTicks);
                const int grace = std::max(static_cast<int>(host.maxUseTicks) - 24, 1);
                const bool swinging = host.using_ && !host.useOffhand;
                vars.SetNumber(kSneaking, e.Has(flag::Sneaking));
                vars.SetNumber(kSpear, tool == HeldUse::Trident);
                vars.SetNumber(kCharge, tool == HeldUse::Trident ? std::min(tick / 10.0, 1.0) : 0.0);
                vars.SetNumber(kSpyglass, tool == HeldUse::Spyglass);
                vars.SetNumber(kGoatHorn, tool == HeldUse::Horn);
                vars.SetNumber(kBrush, tool == HeldUse::Brush);
                vars.SetNumber(kNearbyMobs, e.Has(flag::SpinAttack) && !e.Has(flag::Gliding));
                vars.SetNumber(kUseStartup, swinging ? std::min(double(tick) / grace, 1.0) : 0.0);
                vars.SetNumber(kUseInterval, swinging && tick > grace ? 0.25 * ((tick - grace) & 3) : 0.0);
            }
        }

        if (itemRenderer && !v.fp && !e.spectator) {
            for (int slot = 0; slot < 4; ++slot) {
                const auto& item = e.armor[slot];
                if (EmptyHand(item))
                    continue;
                // Armour resolution depends only on the item, the rig and the loaded
                // packs; remember it per view instead of asking the attachables each frame.
                auto& memo = v.armorMemo[slot];
                const uint64_t generation = assets.Revision() ^ (uint64_t(uiAssets.Generation()) << 32);
                if (memo.item != item || memo.builtinPlayer != builtinPlayer || memo.isPlayer != e.isPlayer ||
                    memo.generation != generation || !memo.valid) {
                    memo.item = item;
                    memo.builtinPlayer = builtinPlayer;
                    memo.isPlayer = e.isPlayer;
                    memo.generation = generation;
                    memo.geometryId.clear();
                    memo.texture.clear();
                    memo.parentSetup.reset();
                    std::lock_guard lock(itemMutex);
                    const auto lookupArmor = [&](bool vanillaOnly) {
                        return (e.isPlayer &&
                                itemRenderer->ArmorAttachable(item + ".player", memo.geometryId, memo.texture,
                                                              memo.parentSetup, vanillaOnly)) ||
                               itemRenderer->ArmorAttachable(item, memo.geometryId, memo.texture,
                                                             memo.parentSetup, vanillaOnly);
                    };
                    memo.native = builtinPlayer && item.starts_with("minecraft:") && lookupArmor(true);
                    memo.found = memo.native || lookupArmor(false);
                    memo.valid = true;
                }
                // Run the worn item's setup on the player before the skin's
                // render controllers choose which of its bones to draw.
                if (e.isPlayer && memo.parentSetup) {
                    memo.parentSetup->Eval(scope);
                    if (builtinPlayer && extras)
                        memo.parentSetup->Eval(v.scope);
                }
            }
        }

        ResolveRig(e, v, builtinPlayer);
        auto& rig = v.rig;
        const auto* library = rig.library;
        const auto* playerGeometry = rig.player;
        const attachable::Geometry* bindGeometry = playerGeometry;
        for (const auto& rcRef : def->renderControllers) {
            if (bindGeometry)
                break;
            if (rcRef.condition && !rcRef.condition->Eval(scope).Truthy())
                continue;
            const RenderControllerDef* rc = assets.RenderController(rcRef.id, builtinPlayer);
            if (!rc || !rc->geometry)
                continue;
            scope.UseArrays(rc->arrays);
            const auto id = def->geometries.find(rc->geometry.read(scope, scratch.geometryName));
            if (id != def->geometries.end())
                bindGeometry = assets.Geometry(id->second, builtinPlayer);
            if (bindGeometry)
                break;
        }
        Pose& pose = scratch.pose;
        pose.clear();
        host.bonePivot = [bindGeometry](const std::string& bone, int axis, double& out) {
            if (!bindGeometry || axis < 0 || axis > 2)
                return false;
            std::string lower = bone;
            for (char& ch : lower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            for (const auto& b : bindGeometry->bones)
                if (b.name == lower) {
                    out = b.pivot[axis];
                    return true;
                }
            return false;
        };
        if (rig.bind != bindGeometry) {
            rig.bind = bindGeometry;
            rig.classic = ClassicRig(e, bindGeometry);
        }
        const bool classicRig = rig.classic;
        v.isolatedRightArm = v.fp && classicRig && e.mainHand.empty() && e.offHand.empty();
        const bool nativePlayer =
            builtinPlayer || (e.isPlayer && classicRig && look == PlayerLook::BedrockPosesOnly);
        const bool skinAttachables = !e.isPlayer || !e.skin || e.skin->enableAttachables;
        const bool armorVisible = skinAttachables && (!e.isPlayer || !e.skin || !e.skin->hideArmor);
        const bool nativeElytra = bedrockActor && armorVisible && e.armor[1] == "minecraft:elytra";
        if (!nativeElytra)
            v.elytra = {};
        v.spearAttachment = {};
        if (nativePlayer) {
            if (v.fp && fp) {
                pose["rightarm"] = bedrock::FirstPersonArm(fp->attackTime, 1.0f - fp->armHeight);
            } else {
                const bool left = e.isSelf && in.ownLeftHanded;
                const bool offhandSwing = e.isSelf ? in.ownAttackOffhand : v.remotePlayerSwing.offhand;
                pose = rules.bedrockPose(host, v.attackTime, left, offhandSwing,
                                         builtinPlayer ? &v.spearAttachment : nullptr, std::move(pose));
                if (nativePlayerActor) {
                    bedrock::HoldCrossbow(pose, host, left);
                    for (const bool leftArm : {false, true}) {
                        const bool main = leftArm == left;
                        if (HeldUseOf(main ? e.mainHand : e.offHand) == HeldUse::Brush) {
                            const float ticks = host.using_ && main != host.useOffhand ? host.usedTicks : -1;
                            pose[leftArm ? "leftitem" : "rightitem"] = bedrock::BrushGrip(ticks, leftArm);
                        }
                    }
                }
            }
        }
        if (packPlayer && !v.fp && bedrockActor &&
            (perlin::bedrock::FindSpear(e.mainHand) || perlin::bedrock::FindSpear(e.offHand)))
            // The game itself draws a spear without a model of the pack.
            rules.bedrockPose(host, v.attackTime, e.isSelf && in.ownLeftHanded, false, &v.spearAttachment,
                              {});
        const bool ownRig = e.isPlayer && javaLook && !classicRig;
        if (firstPose) {
            // The controllers of a player start in first person and leave it in the next frame.
            RunAnimations(e, v, scripts, pose, bindGeometry, nativePlayer, ownRig);
            pose.clear();
        }
        emotes::Pose gesture;
        if (!v.fp && e.isPlayer && e.emote.id != emotes::Id::None && !e.dying && !e.sleeping)
            gesture = emotes::Sample(e.emote, SimClock::Now());

        v.classicLimbs.reset();
        const bool javaPose = classicRig && !v.fp && javaLook;
        static constexpr std::array kLimbs = {"head", "body", "rightarm", "leftarm", "rightleg", "leftleg"};
        std::array<attachable::BoneXform, kLimbs.size()> limbs;
        const auto poseBody = [&] {
            if (javaPose && bindGeometry && v.swimAmount < 0.01f && v.lieAmount < 0.01f &&
                !e.Has(flag::Gliding) && !e.Has(flag::SpinAttack) && !e.sleeping && !e.dying) {
                java::PlayerPose jp = JavaLookPose(rules, host, static_cast<float>((v.now - v.born) * 20.0),
                                                   v.attackTime, e.isSelf && in.ownLeftHanded);
                if (gesture.weight > 0)
                    gesture.Blend(jp.rightArm.rotation, jp.leftArm.rotation, jp.head.rotation,
                                  jp.body.rotation, jp.rightLeg.rotation, jp.leftLeg.rotation,
                                  glm::radians(1.f));
                // Only a seat moves the whole body. Packs also bend it to sneak, which the Java pose does itself.
                const attachable::BoneXform root =
                    e.Has(flag::Riding) ? pose["root"] : attachable::BoneXform{};
                if (java::ApplyPlayerPose(jp, bindGeometry, pose)) {
                    pose["root"] = root;
                    if (e.Has(flag::Sneaking) && !e.Has(flag::Riding))
                        pose["root"].position.y -= 2.0f;
                    v.classicLimbs = jp;
                }
            }
            if (!v.classicLimbs && javaPose && e.Has(flag::Riding) && v.swimAmount < 0.01f &&
                v.lieAmount < 0.01f) {

                pose["rightleg"].rotation = {-81.0f, 18.0f, 0.0f};
                pose["leftleg"].rotation = {-81.0f, -18.0f, 0.0f};
                pose["rightarm"].rotation.x += -36.0f;
                pose["leftarm"].rotation.x += -36.0f;
            }
            if (!v.classicLimbs && javaPose && e.Has(flag::Sneaking) && v.swimAmount < 0.01f &&
                v.lieAmount < 0.01f && !e.Has(flag::Riding))
                ApplyJavaCrouch(pose, bindGeometry);
            if (v.classicLimbs)
                for (size_t i = 0; i < kLimbs.size(); ++i)
                    limbs[i] = pose[kLimbs[i]];
        };
        const bool serverPosed = RunAnimations(e, v, nativePlayer && extras ? *extras : scripts, pose,
                                               bindGeometry, nativePlayer, ownRig, poseBody);
        // Layers with other joints repeat the Java pose, unless a clip of the server moved it.
        bool refitLimbs = v.classicLimbs.has_value();
        for (size_t i = 0; refitLimbs && serverPosed && i < kLimbs.size(); ++i) {
            const auto& now = pose[kLimbs[i]];
            refitLimbs = now.rotation == limbs[i].rotation && now.position == limbs[i].position &&
                         now.scale == limbs[i].scale;
        }
        if (!serverPosed && v.traits.paddles) {
            for (int side = 0; side < 2; ++side) {
                const auto angles = rules.java ? physics::java1201::PaddleAngles(e.javaRowing[side],
                                                                                 in.partialTick, side == 1)
                                               : BoatPaddleAngles(e, side, in.partialTick);
                auto& paddle = pose[side == 0 ? "paddle_left" : "paddle_right"];
                // The stroke adds to the paddle's authored rest rotation in the geometry.
                paddle.rotation.x = glm::degrees(angles[0]);
                paddle.rotation.y = glm::degrees(angles[1]) - (side == 0 ? 0.f : 180.f);
            }
        }

        if (v.fp && !serverPosed && !packPlayer)
            return false;
        if (e.isPlayer && e.isSelf) {
            const SkinParts& parts = in.ownParts;
            const auto hide = [&](bool shown, const char* bone) {
                if (!shown)
                    pose[bone].scale = glm::vec3(0.0f);
            };
            hide(parts.hat, "hat");
            hide(parts.jacket, "jacket");
            hide(parts.leftSleeve, "leftsleeve");
            hide(parts.rightSleeve, "rightsleeve");
            hide(parts.leftPants, "leftpants");
            hide(parts.rightPants, "rightpants");
        }
        if (e.isPlayer && !e.isSelf && e.javaSkinParts) {
            const auto parts = *e.javaSkinParts;
            const auto hide = [&](uint8_t bit, const char* bone) {
                if (!(parts & bit))
                    pose[bone].scale = glm::vec3(0.0f);
            };
            hide(2, "jacket");
            hide(4, "leftsleeve");
            hide(8, "rightsleeve");
            hide(16, "leftpants");
            hide(32, "rightpants");
            hide(64, "hat");
            hide(1, "cape");
        }
        if (packPlayer && in.capePhysics == 0) {
            // The clip of the pack moves it.
        } else if (nativePlayerActor && in.capePhysics == 0) {
            pose["cape"].rotation.x -= 6.0f + 126.0f * host.capeFlap;
        } else if (e.isPlayer && in.capePhysics == 0) {
            auto& r = pose["cape"].rotation;
            float simulated = 0.0f;
            for (const float a : v.cape.pitch)
                simulated += a;
            simulated /= static_cast<float>(CapeChain::kSegments);
            r.x = -std::max(v.capeX, simulated);
            r.z = -v.capeZ;
            r.y = v.capeZ;
        }
        if (e.isPlayer && in.capePhysics > 0) {
            pose["cape"].rotation = glm::vec3(0.0f);
            float previousPitch = 0.0f, previousRoll = 0.0f;
            for (int i = 0; i < CapeChain::kSegments; i++) {
                auto& part = pose["part" + std::to_string(i + 1)].rotation;
                part = glm::vec3(-(v.cape.pitch[i] - previousPitch), 0.0f, -(v.cape.roll[i] - previousRoll));
                previousPitch = v.cape.pitch[i];
                previousRoll = v.cape.roll[i];
            }
            const float turned = std::sin(math::WrapDegrees(v.yaw - v.headYaw) * 0.017453292f);
            pose["shoulders"].rotation = glm::vec3(
                0.0f, std::clamp(v.limbAmount, 0.0f, 1.0f) * turned * turned * turned * 60.0f, 0.0f);
        }
        // Emotes pose the head on the torso, so the look animation stops aiming it apart.
        if (!nativePlayer && !packPlayer && gesture.weight > 0 && !gesture.wave)
            pose["head"].entityRelativeRotation = false;
        if ((nativePlayer || packPlayer) && gesture.weight > 0)
            bedrock::BlendEmote(pose, gesture);
        else if (!v.classicLimbs && gesture.weight > 0)
            gesture.Blend(pose["rightarm"].rotation, pose["leftarm"].rotation, pose["head"].rotation,
                          pose["body"].rotation, pose["rightleg"].rotation, pose["leftleg"].rotation);
        if (gesture.weight > 0 && gesture.rise != 0)
            pose["root"].position.y += gesture.weight * gesture.rise;
        if (in.modBones && !v.fp) {
            const auto found = in.modBones->find(e.isSelf ? 0 : e.runtimeId);
            if (found != in.modBones->end())
                for (const auto& b : found->second) {
                    attachable::BoneXform& xf = pose[b.bone];
                    if (b.replace) {
                        xf.rotation = b.rotation;
                        xf.position = b.position;
                        xf.scale = b.scale;
                    } else {
                        xf.rotation += b.rotation;
                        xf.position += b.position;
                        xf.scale *= b.scale;
                    }
                }
        }

        const float nativeScale = nativePlayerActor ? kBedrockPlayerModelScale : 1.0f;
        const float scale = ModelScale(
            e, !builtinPlayer && def->scale ? static_cast<float>(def->scale->Number(scope)) : nativeScale);
        outScale = scale;
        for (int axis = 0; axis < 3; axis++) {
            float a = !builtinPlayer && def->scaleAxis[axis]
                          ? static_cast<float>(def->scaleAxis[axis]->Number(scope))
                          : 1.0f;
            if (!std::isfinite(a))
                a = 1.0f;
            v.axisScale[axis] = std::clamp(a, -64.0f, 64.0f);
        }

        attachable::WornPose armorPose;
        const bool jointArmor = look == PlayerLook::Bedrock;
        const bool bindArmor = itemRenderer && armorVisible && (e.isPlayer || jointArmor) && bindGeometry &&
                               !v.fp && !e.spectator && std::ranges::any_of(e.armor, [](const auto& item) {
                                   return !item.empty();
                               });
        struct LayerSource {
            const ClientEntityDef& def;
            molang::Scope& scope;
            bool builtin;
        };
        const LayerSource model{*def, scope, builtinPlayer};
        const auto addLayer = [&](const LayerSource& from, const std::string& controllerId,
                                  bool allowCapeOnly) {
            (void)allowCapeOnly;
            const RenderControllerDef* rc = assets.RenderController(controllerId, from.builtin);
            if (!rc) {
                return;
            }
            from.scope.UseArrays(rc->arrays);
            const bool implicit = controllerId == "controller.render.perlin_implicit_default";
            const auto choose = [&](const auto& choices, const std::string& name) {
                const auto chosen = choices.find(name);
                return implicit && chosen == choices.end() && choices.size() == 1 ? choices.begin() : chosen;
            };
            static const ResourceName unnamed;
            const auto geoId =
                choose(from.def.geometries, rc->geometry.read(from.scope, scratch.geometryName));
            const std::string& texture =
                (rc->textures.empty() ? unnamed : rc->textures.front()).read(from.scope, scratch.textureName);
            const auto textureId = choose(from.def.textures, texture);
            const std::string& texKey = textureId == from.def.textures.end() ? texture : textureId->first;
            if (geoId == from.def.geometries.end())
                return;
            // The body and the cape are drawn already.
            if (&from.def == extras && (geoId->first == "default" || texKey == "default" || texKey == "cape"))
                return;
            const attachable::Geometry* geometry = e.isPlayer && geoId->first == "default" && playerGeometry
                                                       ? playerGeometry
                                                       : assets.Geometry(geoId->second, from.builtin);
            if (!geometry) {
                if (assets.Current() && WarnOnce(geoId->second))
                    Log("entity", "geometry {} not found for {}", geoId->second, e.type);
                return;
            }
            bool voxelizedSkin = false;
            if (in.skins3d && classicRig && geometry == bindGeometry && e.skin && texKey == "default" &&
                !e.skin->skinRgba.empty() && geometry && glm::distance(e.pos, in.playerPos) < 16.0) {
                auto& voxel = rig.voxels[from.builtin];
                if (!voxel) {
                    GeometryEntry<attachable::Geometry>* entry;
                    {
                        std::lock_guard lock(sharedMutex);
                        entry = &voxelGeometry[from.builtin][e.skin->serial];
                    }
                    std::call_once(entry->ready, [&] {
                        entry->value = attachable::VoxelizeSkinLayers(*geometry, e.skin->skinRgba.data(),
                                                                      e.skin->skinWidth, e.skin->skinHeight);
                    });
                    voxel = &entry->value;
                }
                geometry = voxel;
                voxelizedSkin = true;
            }
            bool physicsCape = false;
            if (controllerId == "controller.render.player.cape" && e.isPlayer && in.capePhysics > 0) {
                std::call_once(capeGeometriesReady, [&] {
                    std::string capeError;
                    if (!LoadCapeGeometries(capeGeometries, capeError))
                        Log("entity", "cape geometry unavailable: {}", capeError);
                    plainCape = capeGeometries.Find(kCapeGeometryPlainId);
                    shoulderCape = capeGeometries.Find(kCapeGeometryShoulderId);
                });
                if (const auto* physics = in.capePhysics == 2 ? shoulderCape : plainCape) {
                    geometry = physics;
                    physicsCape = true;
                }
            }
            const attachable::Pose* layerPose = &pose;
            if (refitLimbs && geometry != bindGeometry && ClassicRig(e, geometry)) {
                Pose& fittedPose = scratch.fitted;
                fittedPose = pose;
                if (java::ApplyPlayerPose(*v.classicLimbs, geometry, fittedPose)) {
                    for (const char* kept :
                         {"root", "hat", "jacket", "leftsleeve", "rightsleeve", "leftpants", "rightpants"})
                        if (const auto found = pose.find(kept); found != pose.end())
                            fittedPose[kept] = found->second;
                    layerPose = &fittedPose;
                }
            }
            // All attachment anchors and render material groups share the same
            // unmasked transforms. Hidden bones still influence their children.
            const auto& layerWorlds = scratch.worlds;
            const bool posedAlready = scratch.posed == geometry;
            if (!posedAlready)
                attachable::ComputeBoneMatrices(*geometry, *layerPose, nullptr, nullptr, scratch.worlds,
                                                &v.boneMemo);
            scratch.posed = geometry;
            if (bindArmor && !armorPose.Ready() && geometry == bindGeometry && layerPose == &pose)
                armorPose.Capture(*geometry, layerWorlds);
            if (!allowCapeOnly && !posedAlready) {
                glm::vec3 pv;
                if (in.attachedMeshes && !v.fp) {
                    for (const auto& attachment : *in.attachedMeshes) {
                        if (!attachment.spring ||
                            (attachment.entity ? attachment.entity != e.runtimeId : !e.isSelf))
                            continue;
                        glm::mat4 bone;
                        if (attachable::BoneWorldFromMatrices(*geometry, layerWorlds, attachment.bone, bone,
                                                              pv))
                            v.springBones.emplace_back(attachment.bone, glm::translate(bone, pv));
                    }
                }
                // Item anchors come from every layer that has them; the arms from the first one.
                if (attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "rightitem", v.itemR, pv)) {
                    v.itemR = v.itemR * glm::translate(glm::mat4(1.0f), pv);
                    v.hasItemR = true;
                }
                if (attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "leftitem", v.itemL, pv)) {
                    v.itemL = v.itemL * glm::translate(glm::mat4(1.0f), pv);
                    v.hasItemL = true;
                }
                if (!v.hasArmR && !v.hasArmL) {
                    const glm::mat4 toJava = glm::scale(glm::mat4(1.0f), glm::vec3(16.0f, -16.0f, 16.0f));
                    glm::mat4 w;
                    if (attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "rightarm", w, pv)) {
                        v.armR = w * glm::translate(glm::mat4(1.0f), pv) * toJava;
                        v.hasArmR = true;
                    }
                    if (attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "leftarm", w, pv)) {
                        v.armL = w * glm::translate(glm::mat4(1.0f), pv) * toJava;
                        v.hasArmL = true;
                    }
                    if (e.isPlayer && e.skin && e.skin->slim && javaLook) {
                        glm::mat4 parentWorld;
                        glm::vec3 parentPivot;
                        if (attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "body", parentWorld,
                                                              parentPivot)) {
                            const glm::mat4 toParent = glm::inverse(parentWorld);
                            if (v.hasArmR)
                                v.armR = parentWorld *
                                         glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f)) *
                                         toParent * v.armR;
                            if (v.hasArmL)
                                v.armL = parentWorld *
                                         glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 0.0f, 0.0f)) *
                                         toParent * v.armL;
                        }
                    }
                    if (bedrockActor && !v.fp) {
                        v.hasHeadItem =
                            attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "head", v.headItem, pv);
                        if (v.hasHeadItem)
                            v.headItem = v.headItem * glm::translate(glm::mat4(1.0f), pv);
                    }
                }
            }
            Layer layer;
            if (e.isPlayer && e.skin && (texKey == "default" || texKey == "cape")) {
                if (texKey == "cape" && e.skin->capeWidth <= 0)
                    return;
                layer.texture = texKey == "cape" ? (physicsCape ? "#cape" : "#capemodel") : "#skin";
            } else {
                if (textureId == from.def.textures.end())
                    return;
                layer.texture = textureId->second;
            }
            auto& rules = scratch.visibility;
            rules.clear();
            for (const auto& part : rc->parts)
                rules.emplace_back(part.pattern,
                                   part.visible ? part.visible->Eval(from.scope).Truthy() : true);
            const auto worn = [&](int slot) {
                return armorVisible && !e.armor[slot].empty() && e.armor[slot] != "minecraft:air";
            };
            const bool maskSkin = voxelizedSkin && !v.fp && !e.spectator;
            const bool everyBone = rules.empty() && !maskSkin && !v.fp && !e.spectator;
            const auto shown = [&](const std::string& bone) {
                if (e.spectator && e.isPlayer && !v.fp)
                    return bone == "head" || bone == "hat" || bone == "headwear";
                if (maskSkin &&
                    policy::ArmorCoversSkinLayer(bone, worn(0), worn(1) && e.armor[1] != "minecraft:elytra",
                                                 worn(2), worn(3)))
                    return false;
                bool visible = true;
                for (const auto& [pattern, on] : rules)
                    if (policy::BoneMatches(pattern, bone))
                        visible = on;
                if (v.fp && visible && bone != "rightarm" && bone != "rightsleeve" &&
                    bone != "rightarmclothing") {
                    if (!packPlayer && (e.mainHand.empty() || (bone != "leftarm" && bone != "leftsleeve" &&
                                                               bone != "leftarmclothing")))
                        return false;
                    // A pack can show a full rig or other artwork alongside the hand.
                    v.isolatedRightArm = false;
                }
                return visible;
            };
            auto& materialRules = scratch.materialRules;
            materialRules.clear();
            scratch.materialNames.resize(std::max(scratch.materialNames.size(), rc->materials.size()));
            for (size_t i = 0; i < rc->materials.size(); ++i)
                if (const auto& [pattern, value] = rc->materials[i]; value)
                    materialRules.emplace_back(pattern, value.read(from.scope, scratch.materialNames[i]));
            const auto materialOf = [&](const std::string& bone) {
                std::string_view key = "default";
                for (const auto& [pattern, material] : materialRules)
                    if (policy::BoneMatches(pattern, bone))
                        key = material;
                return key;
            };
            auto& groups = scratch.materials;
            groups.clear();
            if (materialRules.empty())
                groups.push_back("default");
            // Last match wins. Evaluate every expression above even for a final wildcard.
            else if (!geometry->bones.empty() && materialRules.back().first == "*")
                groups.push_back(materialRules.back().second);
            else
                for (const auto& bone : geometry->bones) {
                    const auto key = materialOf(bone.name);
                    if (std::ranges::find(groups, key) == groups.end())
                        groups.push_back(key);
                }
            if (rc->hasColor) {
                for (int i = 0; i < 4; i++) {
                    from.scope.thisValue = 1.0f;
                    layer.tint[i] =
                        rc->color[i] ? static_cast<float>(rc->color[i]->Number(from.scope)) : 1.0f;
                }
            }
            layer.translucent = rc->translucent;
            layer.ignoreLighting = rc->ignoreLighting;
            layer.lightMultiplier = rc->lightMultiplierExpr
                                        ? static_cast<float>(rc->lightMultiplierExpr->Number(from.scope))
                                        : rc->lightMultiplier;
            const auto rgba = [&](const ExprPtr* exprs, float* out, float fallback) {
                for (int i = 0; i < 4; i++) {
                    from.scope.thisValue = fallback;
                    out[i] = exprs[i] ? static_cast<float>(exprs[i]->Number(from.scope)) : fallback;
                }
            };
            if (rc->hasOverlay) {
                rgba(rc->overlay, layer.overlay, 0.0f);
                layer.hasOverlay = true;
            }
            if (!in.bedrockAnimations && rc->hasHurtColor)
                rgba(rc->hurtColor, layer.hurtColor, 0.0f);
            if (rc->hasFireColor) {
                rgba(rc->fireColor, layer.fireColor, 0.0f);
                layer.hasFireColor = true;
            }
            if (rc->hasUvAnim) {
                for (int i = 0; i < 2; i++) {
                    layer.uvOffset[i] =
                        rc->uvOffset[i] ? static_cast<float>(rc->uvOffset[i]->Number(from.scope)) : 0.0f;
                    layer.uvScale[i] =
                        rc->uvScale[i] ? static_cast<float>(rc->uvScale[i]->Number(from.scope)) : 1.0f;
                }
                layer.uvAnim = true;
            }
            const bool single = groups.size() == 1;
            // A controller may split one skin into several material groups.
            // Keep the primary mesh on the view to avoid a locked lookup every pose.
            // Pack mobs use Bedrock box UVs independently of lighting and player animation style.
            // The underside of a quarter-turned torso is its rear face.
            const bool bedrockLayout = !e.isPlayer || in.bedrockStyle;
            const bool body = geometry == bindGeometry || voxelizedSkin;
            std::shared_ptr<SkinCache> extra;
            auto& skin = body ? rig.skin : extra;
            if (body && (rig.body != geometry || rig.bedrockStyle != bedrockLayout)) {
                rig.body = geometry;
                rig.bedrockStyle = bedrockLayout;
                skin.reset();
            }
            for (const std::string_view group : groups) {
                const auto shownInGroup = [&](const std::string& bone) {
                    return materialOf(bone) == group && (everyBone || shown(bone));
                };
                const attachable::BoneFilter filter = !single
                                                          ? attachable::BoneFilter(std::cref(shownInGroup))
                                                      : everyBone ? attachable::BoneFilter()
                                                                  : attachable::BoneFilter(std::cref(shown));
                // Every group masks a copy, never the shared unmasked skeleton.
                auto bones = scratch.layerBones.Acquire();
                bones = layerWorlds;
                if (!attachable::MaskSkinBones(*geometry, filter, bones))
                    continue;
                if (!skin)
                    skin = SkinFor(*geometry, bedrockLayout);
                if (skin->vertices.empty())
                    continue;
                Layer& copy = layers.emplace_back(single ? std::move(layer) : layer);
                const auto named = from.def.materials.find(group);
                copy.material = assets.Material(
                    named != from.def.materials.end() ? named->second : std::string(group), from.builtin);
                if (copy.material.colorMask)
                    copy.maskRgb = DyeColorRgb(e.color);
                copy.skin = skin;
                copy.bones = std::move(bones);
            }
        };

        auto& activeControllers = scratch.controllers;
        activeControllers.clear();
        scratch.posed = nullptr;
        for (const auto& rcRef : def->renderControllers) {
            if (rcRef.condition && !rcRef.condition->Eval(scope).Truthy())
                continue;
            if (std::ranges::contains(activeControllers, rcRef.id))
                continue;
            activeControllers.push_back(rcRef.id);
            addLayer(model, rcRef.id, false);
        }
        // The body stays the game's own, and packs still add their parts to it.
        if (builtinPlayer && extras)
            for (const auto& added : extras->renderControllers)
                if (!added.condition || added.condition->Eval(v.scope).Truthy())
                    addLayer({*extras, v.scope, false}, added.id, false);
        // A Persona face has independent UVs and bones but follows the body's pose and visibility.
        if (library && e.skin->face && !v.fp && std::ranges::any_of(layers, [](const Layer& layer) {
                return layer.texture == "#skin";
            })) {
            const auto& face = *e.skin->face;
            const auto* geometry = library->Find(face.geometry);
            if (geometry && geometry != playerGeometry) {
                Layer layer;
                layer.texture = "#persona_face";
                layer.material =
                    assets.Material(e.spectator ? "entity_alphablend" : "entity_alphatest", builtinPlayer);
                layer.bones = scratch.layerBones.Acquire();
                attachable::ComputeBoneMatrices(*geometry, pose, nullptr, nullptr, layer.bones, &v.boneMemo);
                const auto visible = [&](const std::string& bone) {
                    return !e.spectator || bone == "head" || bone == "hat";
                };
                if (attachable::MaskSkinBones(*geometry, visible, layer.bones)) {
                    layer.skin = SkinFor(*geometry, in.bedrockStyle);
                    if (face.frames > 1) {
                        layer.uvAnim = true;
                        layer.uvOffset[1] = v.personaAnimation.Offset(face, e.runtimeId, host.life);
                    }
                    if (!layer.skin->vertices.empty())
                        layers.push_back(std::move(layer));
                }
            }
        }
        if ((!e.javaSkinParts || (*e.javaSkinParts & 1)) &&
            !std::ranges::contains(activeControllers, "controller.render.player.cape"sv) && e.isPlayer &&
            !e.spectator && e.skin && e.skin->capeWidth > 0 && !e.Has(flag::Invisible) && !v.fp &&
            e.armor[1] != "minecraft:elytra" && (!e.isSelf || in.ownParts.cape))
            addLayer(model, "controller.render.player.cape", true);
        if (itemRenderer && e.isPlayer && !e.spectator && !v.fp) {
            const bool swapHands = e.isSelf && in.ownLeftHanded;
            const HeldItemView items{e, swapHands};
            const auto bind = [&](const std::string& name, const std::string& headTexture,
                                  const glm::mat4& wrist, bool left) {
                if (name.empty() || !headTexture.empty())
                    return;
                // A pack can bring its own model for an item of the game that needs no pose of its own.
                const HeldUse use = HeldUseOf(name);
                const bool poseless = use == HeldUse::None || (use == HeldUse::Sword && !javaLook);
                const bool fromPack = (poseless || packPlayer) && [&] {
                    std::lock_guard lock(itemMutex);
                    return itemRenderer->HasPackModel(name);
                }();
                if ((javaLook && (use == HeldUse::Bow || use == HeldUse::Crossbow)) ||
                    (!fromPack && ((bedrockActor && bedrock::DrawnFromHand(name)) ||
                                   (classicRig && name.starts_with("minecraft:")))))
                    return;
                attachable::Frame frame;
                attachable::ItemState item;
                const auto resources = assets.Resources();
                item.owner = &e;
                item.resources = &resources;
                item.ownerHost = &host;
                item.ownerVariables = &(scripted ? v.scope : scope).variables;
                item.identifier = name;
                item.mainHand = left == swapHands;
                item.firstPerson = false;
                item.lifeSeconds = in.time - v.born;
                item.partial = in.partialTick;
                item.using_ = host.using_ && item.mainHand != host.useOffhand;
                item.usedTicks = host.usedTicks;
                item.maxUseTicks = host.maxUseTicks;
                item.blocking = host.blocking;
                item.pose = builtinPlayer ? attachable::ItemPose::Native : attachable::ItemPose::Pack;
                item.mainHandItem = e.mainHand;
                item.offHandItem = e.offHand;
                {
                    std::lock_guard lock(itemMutex);
                    if (!skinAttachables && itemRenderer->HasBedrockAttachable(name))
                        return;
                    const CrossbowState& crossbow = item.mainHand ? e.mainHandCrossbow : e.offHandCrossbow;
                    if (!itemRenderer->PlayerAttachable(item, v.heldAnimation[left], frame, packPlayer,
                                                        bedrockActor, &crossbow))
                        return;
                }
                const glm::mat4 boneWorld = bedrockActor && item.mainHand && name == "minecraft:heavy_core"
                                                ? wrist * bedrock::HeavyCoreAttachmentTransform(left)
                                                : wrist;
                for (attachable::Part& part : frame.parts) {
                    Layer layer;
                    for (int channel = 0; channel < 4; ++channel)
                        layer.tint[channel] = part.tint[channel];
                    const glm::mat4 bone =
                        part.bound || part.texture.starts_with("textures/entity/")
                            ? boneWorld * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, kAttachDrop, 0.0f))
                            : boneWorld;
                    layer.material = assets.Material("entity_alphatest", builtinPlayer);
                    layer.texture = std::move(part.texture);
                    layer.quads = std::move(part.quads);
                    for (attachable::Quad& q : layer.quads) {
                        for (glm::vec3& p : q.p)
                            p = glm::vec3(bone * glm::vec4(p, 1.0f));
                        q.n = glm::normalize(glm::mat3(bone) * q.n);
                    }
                    layer.body = false;
                    layers.push_back(std::move(layer));
                }
                v.attachedItem[left ? 1 : 0] = true;
            };
            v.attachedItem[0] = v.attachedItem[1] = false;
            if (v.hasItemR)
                bind(items.RightName(), items.RightHeadTexture(), v.itemR, false);
            if (v.hasItemL)
                bind(items.LeftName(), items.LeftHeadTexture(), v.itemL, true);
            for (int hand = 0; hand < 2; ++hand)
                if (!v.attachedItem[hand])
                    v.heldAnimation[hand].reset();
        }
        if (itemRenderer && armorVisible && !layers.empty() && !v.fp && !e.spectator) {
            static const int kOrder[4] = {0, 1, 2, 3};
            for (int slot : kOrder) {
                const std::string& item = e.armor[slot];
                if (EmptyHand(item) || (in.pluginCull && !in.pluginCull->armor && !item.ends_with("elytra")))
                    continue;
                const auto& memo = v.armorMemo[slot];
                if (!memo.found)
                    continue;
                const bool nativeArmor = memo.native;
                std::optional<policy::BabyArmor> baby;
                if (jointArmor && !e.isPlayer && e.Has(flag::Baby) &&
                    memo.geometryId.starts_with("geometry.humanoid.armor.") &&
                    scope.NumberVariable("use_dedicated_baby_armor") != 0)
                    baby = policy::BabyArmorFor(slot, memo.texture);
                const std::string& geometryId = baby ? baby->geometry : memo.geometryId;
                const std::string& texture = baby ? baby->texture : memo.texture;
                const attachable::Geometry* geometry = assets.Geometry(geometryId, nativeArmor);
                if (!geometry && !nativeArmor && library)
                    geometry = library->Find(geometryId);
                if (!geometry) {
                    if (WarnOnce("armor:" + geometryId))
                        Log("entity", "armour geometry {} not found", geometryId);
                    continue;
                }
                if (bindArmor)
                    armorPose.Ensure(*bindGeometry, pose);
                const attachable::Pose* meshPose = &pose;
                const glm::mat4* elytraRoot = nullptr;
                using Fit = attachable::WornPose::Fit;
                Fit fit = jointArmor && bindArmor ? Fit::Joints : Fit::Bones;
                if (fit == Fit::Joints) {
                    Pose& armorOffsets = scratch.offsets;
                    armorOffsets.clear();
                    if (e.isPlayer && playerGeometry)
                        for (const auto& shift : policy::armorLocators)
                            if (shift.slot == slot)
                                if (const auto at = playerGeometry->locators.find(shift.name);
                                    at != playerGeometry->locators.end())
                                    armorOffsets[shift.bone].position = at->second;
                    meshPose = &armorOffsets;
                }
                if (item == "minecraft:elytra") {
                    fit = Fit::None;
                    Pose& elytraPose = scratch.wings;
                    elytraPose.clear();
                    attachable::BoneXform wing;
                    if (nativeElytra) {
                        elytraRoot = bindArmor ? armorPose.Find("body") : nullptr;
                        if (!elytraRoot)
                            elytraPose = pose;
                        wing = v.elytra.Sample(host,
                                               {glm::length(glm::vec2(v.glideVelocity.x, v.glideVelocity.z)),
                                                v.glideVelocity.y});
                    } else {
                        using enum bedrock::ElytraMode;
                        const auto mode = e.Has(flag::Gliding)    ? Gliding
                                          : e.Has(flag::Swimming) ? Swimming
                                          : e.Has(flag::Sneaking) ? Sneaking
                                                                  : Resting;
                        elytraPose = pose;
                        wing = bedrock::ElytraWingPose(mode, {v.groundSpeed, v.verticalSpeed}, v.swimAmount);
                    }
                    elytraPose["body"].scale *= 1.067f;
                    elytraPose["left_wing"] = wing;
                    wing.position.x = -wing.position.x;
                    wing.rotation.y = -wing.rotation.y;
                    wing.rotation.z = -wing.rotation.z;
                    elytraPose["right_wing"] = wing;
                    meshPose = &elytraPose;
                }
                auto bones = scratch.layerBones.Acquire();
                const size_t shownBones = armorPose.Skin(*geometry, *meshPose, fit, bones, elytraRoot);
                std::shared_ptr<SkinCache> skin = SkinFor(*geometry, in.bedrockStyle);
                if (!shownBones || skin->vertices.empty())
                    continue;
                Layer layer;
                layer.glint = e.armorEnchanted[slot];
                layer.texture =
                    (item == "minecraft:elytra" && e.isPlayer && e.skin && e.skin->capeWidth > 0 &&
                     !e.skin->plainElytra && (!e.skin->providerCape || in.providerElytra))
                        ? std::string("#cape")
                        : texture;
                if (const ArmorTrim& trim = e.armorTrim[slot]; !trim.Empty() && !baby) {
                    layer.trim = ui::WornTrim(trim.pattern, slot);
                    layer.trimPalette = WornTrimPalette(item, trim.material, rules.java);
                }
                layer.material = assets.Material("entity_alphatest", nativeArmor);
                // Leather armour textures are grey and coloured by the dye, as Bedrock's
                // entity_alphatest_change_color does; undyed leather is the default brown (#A06540).
                if (const std::string_view bare = std::string_view(item).substr(item.find(':') + 1);
                    bare.starts_with("leather_") && bare != "leather_horse_armor") {
                    layer.material.colorMask = true;
                    layer.maskRgb =
                        e.armorColor[slot] >= 0 ? static_cast<uint32_t>(e.armorColor[slot]) : 0xA06540u;
                }
                layer.skin = std::move(skin);
                layer.bones = std::move(bones);
                layer.body = false;
                layer.armor = true;
                layers.push_back(std::move(layer));
            }
        }
        if (bedrockActor && !v.fp && !e.spectator && !shadowOnlyPass && e.Has(flag::SpinAttack)) {
            Layer layer;
            layer.texture = "textures/entity/trident_riptide";
            static const auto material = MaterialLibrary::Builtin("entity_alphatest");
            layer.material = material;
            layer.quads = bedrock::RiptideEffect((v.now - v.born) * 20.0);
            layers.push_back(std::move(layer));
        }
        if (packPlayer && v.fp) {
            v.scriptHost = host;
            return true;
        }
        return !layers.empty();
    }

}
