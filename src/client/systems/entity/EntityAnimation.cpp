#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/AnimationRules.hpp"
#include "client/systems/entity/EntityHost.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/actor/SpearTiming.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include <string_view>
#include "client/systems/entity/HeldUse.hpp"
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
#include "util/SimClock.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/actor/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/Glint.hpp"

#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"

#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <unordered_set>
#include <deque>
#include <functional>
#include <cmath>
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
        constexpr int kDeathPoofEvent = 2007;
    }
    void EntityRenderer::TickPlayerBody(const Entity& e, View& v, float dt, float prevYaw, PlayerLook look) {
        if (v.fp && v.bodyTickAt == v.now)
            return;
        v.bodyTickAt = v.now;
        const java::BodyModel& model =
            look == PlayerLook::Java ? java::kClassicPlayerBody : java::kPlayerBody;
        float body = v.body.Frame(model, v.pos.x, v.pos.z, v.headYaw, dt, v.attackTime > 0.0f,
                                  e.Has(flag::Riding), v.yaw);
        if (!e.Has(flag::Riding)) {
            // the body is ticked at 20 Hz but the head follows every frame: during a fast spin the sampled body
            // can trail far past the per-tick limit and then snap back, so the drawn body keeps that limit too
            body = v.headYaw - std::clamp(math::WrapDegrees(v.headYaw - body), -model.limit, model.limit);
        }
        if (v.fp)
            return;
        v.yaw = body;
        v.yawSpeed = math::WrapDegrees(v.yaw - prevYaw) / std::max(dt, 0.001f);
    }

    void EntityRenderer::Track(const Entity& e, View& v, const FrameIn& in) {
        if (AdvanceView(e, v, in) && particleRequests.size() < 256)
            particleRequests.push_back({{}, v.pos + glm::dvec3(0.0, 0.5, 0.0), {}, kDeathPoofEvent});
    }

    // Isolated to one view. Effects, input callbacks and draws stay in actor order.
    bool EntityRenderer::AdvanceView(const Entity& e, View& v, const FrameIn& in) const {
        const float dt = std::clamp(in.dt, 0.0f, 0.25f);
        v.dt = dt;
        // An actor that was not drawn for a while keeps its life and the way its body faces.
        const bool resumed = v.init && in.time >= v.now;
        if (v.init && (in.time < v.now || in.time - v.now > 0.25)) {
            v.init = false;
            v.headTicks.reset();
            if (!resumed) {
                v.bodyTickAt = -1.0;
                v.body.Reset(e.pos.x, e.pos.z, e.headYaw);
            }
        }
        v.now = in.time;
        const bool fresh = !v.init;
        if (fresh) {
            v.init = true;
            v.traits = TraitsOf(e.type);
            v.pos = v.lastPos = e.pos;
            v.yaw = e.yaw;
            v.headYaw = e.headYaw;
            v.pitch = e.pitch;
            if (!resumed)
                v.born = in.time;
            v.hurtSerial = e.hurtSerial;
            v.swingSerial = e.swingSerial;
            v.remotePlayerSwing = {};
            v.glideTime = 0.0f;
            v.glideVelocity = glm::vec3(0);
            v.elytra = {};
            v.swimBlend = {};
            v.swimTime = 0;
        }
        const AnimationRules& rules = animations.For(e);
        const PlayerLook look = animations.thirdPerson;
        const bool buffered = !e.isSelf;
        const bool bedrockMob = e.hasMobMotion && look == PlayerLook::Bedrock;
        v.lastPos = v.pos;
        const float prevYaw = v.yaw;
        glm::dvec3 d = e.pos - v.pos;
        if (buffered) {

            const double a = std::clamp(static_cast<double>(in.partialTick), 0.0, 1.0);
            v.pos = e.InterpolatedPosition(a);
            const auto mix = [&](float from, float to) {
                return from + math::WrapDegrees(to - from) * static_cast<float>(a);
            };
            const bool railed = e.onRail && !rules.java && look != PlayerLook::Java;
            v.yaw = railed ? mix(e.prevRailYaw, e.railYaw) : mix(e.prevYaw, e.yaw);
            v.headYaw = mix(e.prevHeadYaw, e.headYaw);
            v.pitch = mix(e.prevPitch, e.pitch);
            if (bedrockMob) {
                v.yaw = e.BodyYawAt(in.partialTick);
                v.yawSpeed = e.BodyTurn() * 20.0f;
            } else if (dt > 0.0f) {
                v.yawSpeed = math::WrapDegrees(v.yaw - prevYaw) / dt;
            }
        } else {
            v.pos = glm::length(d) > 24.0 ? e.pos : v.pos + d;
            const auto turn = [](float cur, float target) {
                return cur + math::WrapDegrees(target - cur);
            };
            v.yaw = turn(v.yaw, e.yaw);
            if (dt > 0.0f)
                v.yawSpeed = math::WrapDegrees(v.yaw - prevYaw) / dt;
            v.headYaw = turn(v.headYaw, e.headYaw);
            if (e.isSelf && e.isPlayer && look == PlayerLook::Java && !in.replay) {
                if (!v.headTicks)
                    v.headTicks = java::HeadTicks{e.headYaw, e.headYaw};
                v.headYaw = v.headTicks->Advance(e.headYaw, dt);
            } else {
                v.headTicks.reset();
            }
            v.pitch = turn(v.pitch, e.pitch);
        }
        if (v.traits.projectile) {
            rules.aimProjectile(e, in.partialTick, v.flightAngles);
            if (v.flightAngles) {
                v.yaw = v.flightAngles->x;
                v.pitch = v.flightAngles->y;
            }
            v.headYaw = v.yaw;
            v.yawSpeed = 0.0f;
        }

        const bool bedrockPlayer = e.isPlayer && !rules.java;
        const bool nativeBedrockPlayer = bedrockPlayer && look == PlayerLook::Bedrock;
        const bool rider = e.Has(flag::Riding) || e.vehicleUid != 0;
        const bool nativeBody = nativeBedrockPlayer && !rider;
        if (fresh && nativeBedrockPlayer) {
            // A player that comes into view already lies in the water or in the air.
            v.swimBlend.Reset(e);
            v.glideTime = e.Has(flag::Gliding) ? 0.5f : 0.0f;
        }
        const float facing = v.yaw;
        if (e.isPlayer && !nativeBedrockPlayer)
            TickPlayerBody(e, v, dt, prevYaw, look);

        const glm::dvec3 step = v.pos - v.lastPos;
        const float horizontal = static_cast<float>(std::sqrt(step.x * step.x + step.z * step.z));
        if (dt > 0.0f) {
            v.walkDistance += bedrock::WalkStep(horizontal, e.onGround, e.Has(flag::Sneaking)) *
                              bedrock::kWalkDistanceScale;
            v.groundSpeed = horizontal / dt;
            v.verticalSpeed = static_cast<float>(step.y) / dt;
        }
        if (e.Has(flag::Gliding)) {
            if (e.isSelf && !in.replay) {
                v.glideVelocity = glm::vec3(e.vel);
            } else if (dt > 0.0f) {
                const glm::dvec3 perTick = e.ticked && !in.replay ? e.pos - e.prevPos : step / (dt * 20.0);
                v.glideVelocity = glm::dot(perTick, perTick) <= 64.0 ? glm::vec3(perTick) : glm::vec3(0);
            }
        } else {
            v.glideVelocity = glm::vec3(0);
        }
        const bool remotePlayer = e.isPlayer && !e.isSelf;
        const bool newSwing = e.swingSerial != v.swingSerial;
        const auto swingTicks = [&](bool offhand) {
            if (in.betaAnimations)
                return 8;
            if (!nativeBedrockPlayer)
                return 6;
            const auto now = SimClock::Now();
            const int fast = std::max(e.swingHaste.AmplifierAt(now), e.swingConduit.AmplifierAt(now));
            return hand::ModifiedSwingTicks(perlin::bedrock::BaseSwingTicks(offhand ? e.offHand : e.mainHand),
                                            fast, e.swingFatigue.AmplifierAt(now));
        };
        if (remotePlayer && newSwing) {
            bool offhand = false;
            if (nativeBedrockPlayer) {
                offhand = e.swingOffhand.value_or(rules.offhandParity && EmptyHand(e.mainHand) &&
                                                  perlin::bedrock::FindSpear(e.offHand));
                v.remotePlayerSwing.duration = swingTicks(v.remotePlayerSwing.offhand);
            }
            if (in.betaAnimations)
                v.remotePlayerSwing.StartBeta();
            else
                v.remotePlayerSwing.Start(offhand);
        }
        {
            if (fresh) {
                v.tickPos = v.tickPosPrev = v.pos;
                v.cloak = v.cloakPrev = v.pos;
                if (!resumed)
                    v.gait.Reset(v.pos, facing);
                v.lastFacing = facing;
            }
            // A hit makes the legs of a Java actor kick.
            if (look == PlayerLook::Java && e.hurtSerial != v.hurtSerial)
                v.limbSpd = 1.5f;
            v.limbAcc += dt;
            int ticks = 0;
            while (v.limbAcc >= 0.05 && ticks < 8) {
                v.limbAcc -= 0.05;
                ticks++;
                if (bedrockPlayer || !e.isPlayer)
                    v.swimBlend.Tick(e);
                if (remotePlayer)
                    v.remotePlayerSwing.Tick(swingTicks(v.remotePlayerSwing.offhand));
                v.tickPosPrev = v.tickPos;
                v.tickPos = v.pos;
                if (bedrockPlayer && dt > 0) {
                    const double fraction = std::clamp(1.0 - v.limbAcc / dt, 0.0, 1.0);
                    const auto position = glm::mix(v.lastPos, v.pos, fraction);
                    const float tickFacing = java::Turn(v.lastFacing, facing, static_cast<float>(fraction));
                    const bool swinging = e.isSelf ? in.ownAttackTime > 0 : v.remotePlayerSwing.anim > 0;
                    v.gait.Tick(e, position, tickFacing, swinging,
                                v.hurtTimer > 0 || e.hurtSerial != v.hurtSerial);
                }
                const glm::dvec3 moved = v.tickPos - v.tickPosPrev;
                const float dist = static_cast<float>(std::sqrt(moved.x * moved.x + moved.z * moved.z));
                if (dist > 8.0f) {
                    v.tickPosPrev = v.tickPos;
                    v.limbSpd = v.limbSpdPrev = 0.0f;
                    v.cloak = v.cloakPrev = v.tickPos;
                    v.cape.Reset();
                    continue;
                }
                v.limbSpdPrev = v.limbSpd;
                v.limbPosPrev = v.limbPos;
                v.limbSpd += (std::min(dist * 4.0f, 1.0f) - v.limbSpd) * 0.4f;
                v.limbPos += v.limbSpd;
                const bool onGround = std::fabs(moved.y) < 0.02;
                v.bobPrev = v.bob;
                v.bob += ((onGround ? std::min(0.1f, dist) : 0.0f) - v.bob) * 0.4f;
                v.walkDistPrev = v.walkDist;
                v.walkDist += dist * 0.6f;
                v.cloakPrev = v.cloak;
                const glm::dvec3 off = v.tickPos - v.cloak;
                if (std::fabs(off.x) > 10.0 || std::fabs(off.y) > 10.0 || std::fabs(off.z) > 10.0)
                    v.cloak = v.cloakPrev = v.tickPos;
                else
                    v.cloak += off * 0.25;
                if (e.isPlayer) {
                    CapeTick ct;
                    ct.cloakX = static_cast<float>(v.cloak.x - v.tickPos.x);
                    ct.cloakZ = static_cast<float>(v.cloak.z - v.tickPos.z);
                    ct.bodyYaw = nativeBody ? v.gait.BodyYaw(1) : v.yaw;
                    ct.yaw = v.headYaw;
                    ct.moveX = static_cast<float>(moved.x);
                    ct.moveY = static_cast<float>(moved.y);
                    ct.moveZ = static_cast<float>(moved.z);
                    ct.crouching = e.Has(flag::Sneaking);
                    v.cape.Tick(ct);
                }
            }
            if (ticks > 1 || v.limbAcc > 0.25) {
                v.limbPosPrev = v.limbPos;
                v.limbSpdPrev = v.limbSpd;
                v.cloakPrev = v.cloak;
                v.tickPosPrev = v.tickPos;
                v.bobPrev = v.bob;
                v.walkDistPrev = v.walkDist;
            }
            v.limbAcc = std::min(v.limbAcc, 0.05);
            const float p = static_cast<float>(v.limbAcc / 0.05);
            v.lastFacing = facing;
            if (nativeBody && !v.fp) {
                v.yaw = v.gait.BodyYaw(p);
                if (dt > 0)
                    v.yawSpeed = math::WrapDegrees(v.yaw - prevYaw) / dt;
            }
            v.limbAmount = v.limbSpdPrev + (v.limbSpd - v.limbSpdPrev) * p;
            v.limbSwing = v.limbPosPrev + (v.limbPos - v.limbPosPrev) * p;
            if (bedrockMob) {
                v.limbAmount = e.WalkSpeedAt(in.partialTick);
                v.limbSwing = e.WalkDistanceAt(in.partialTick);
            }
            const double pd = static_cast<double>(p);
            const glm::dvec3 cl = v.cloakPrev + (v.cloak - v.cloakPrev) * pd;
            const glm::dvec3 ps = v.tickPosPrev + (v.tickPos - v.tickPosPrev) * pd;
            v.capeFlap = nativeBedrockPlayer ? bedrock::CapeFlapAmount(glm::vec3(cl - ps), v.yaw)
                                             : std::clamp(v.groundSpeed / 7.0f, 0.0f, 1.0f) * 0.25f;
            if (e.isPlayer) {
                const double dx = cl.x - ps.x, dy = cl.y - ps.y, dz = cl.z - ps.z;
                const float rad = v.yaw * 0.017453292f;
                const double sn = std::sin(rad), cs = std::cos(rad);
                float flap = std::clamp(static_cast<float>(dy) * 10.0f, -6.0f, 32.0f);
                const float lean = std::clamp(static_cast<float>(dx * sn - dz * cs) * 100.0f, 0.0f, 150.0f);
                const float lean2 =
                    std::clamp(static_cast<float>(-dx * cs - dz * sn) * 100.0f, -20.0f, 20.0f);
                const float bob = v.bobPrev + (v.bob - v.bobPrev) * p;
                const float walk = v.walkDistPrev + (v.walkDist - v.walkDistPrev) * p;
                flap += std::sin(walk * 6.0f) * 32.0f * bob;
                v.capeX = 6.0f + lean / 2.0f + flap;
                v.capeZ = lean2 / 2.0f;
                v.cape.Sample(p, in.capePhysics == 2, walk * 6.0f,
                              in.capePhysics > 0 ? std::clamp(v.groundSpeed / 3.0f, 0.0f, 1.0f) *
                                                       (std::fabs(v.verticalSpeed) < 2.0f ? 1.0f : 0.0f)
                                                 : 0.0f,
                              dt);
            }
        }

        const bool usingItem = e.Has(flag::UsingItem) || e.AimingBow();
        if (!usingItem)
            v.usingSince.reset();
        else if (!v.usingSince)
            v.usingSince = in.time;
        if (newSwing) {
            v.swingSerial = e.swingSerial;
            if (v.attackTime <= 0.0f || v.attackTime >= 0.5f)
                v.attackTime = 0.0001f;
        }
        if (e.isSelf && in.ownAttackTime >= 0.0f)
            v.attackTime = in.ownAttackTime;
        else if (remotePlayer && look == PlayerLook::Bedrock)
            v.attackTime = v.remotePlayerSwing.Progress(static_cast<float>(v.limbAcc / 0.05));
        else if (v.attackTime > 0) {
            const float seconds = 6.0f / 20.0f;
            v.attackTime = v.attackTime + dt / seconds >= 1.0f ? 0.0f : v.attackTime + dt / seconds;
        }
        if (e.hurtSerial != v.hurtSerial) {
            v.hurtSerial = e.hurtSerial;
            v.hurtTimer = in.hurtSeconds;
        }
        v.hurtTimer = std::max(0.0f, v.hurtTimer - dt);
        bool deathPoof = false;
        if (e.dying) {
            // Bedrock corpses fall to their left.
            v.deathFall = look == PlayerLook::Java ? 90.0f : -v.traits.bedrockDeathFall;
            v.deathSeconds = v.deathFall == 0.0f ? 10.0f : 1.0f;
            const bool fallen = v.deathTime >= v.deathSeconds;
            v.deathTime = std::min(v.deathTime + dt, v.deathSeconds);
            if (!e.flightFrames) // a dragon dissolves instead of turning red
                v.hurtTimer = 0.5f;
            deathPoof = !fallen && v.deathTime >= v.deathSeconds && !(e.isSelf && in.firstPerson);
        } else
            v.deathTime = 0.0f;
        const auto ease = [&](float& value, bool on, float seconds) {
            const float step = dt / seconds;
            value = on ? std::min(1.0f, value + step) : std::max(0.0f, value - step);
        };
        ease(v.standAmount, e.Has(flag::Rearing), 0.5f);
        ease(v.sitAmount, e.Has(flag::Sitting), 0.3f);
        const float swimAmount =
            nativeBedrockPlayer ? v.swimBlend.Sample(static_cast<float>(v.limbAcc / 0.05)) : v.swimAmount;
        // The swimming clip goes on where the last swim left it.
        if (swimAmount > 0.0f)
            v.swimTime += dt;
        ease(v.swimAmount, e.Has(flag::Swimming), 0.4f);
        ease(v.lieAmount, e.Has(flag::LayingDown), 0.4f);
        v.glideTime = e.Has(flag::Gliding) ? v.glideTime + dt : 0.0f;
        ease(v.swellAmount, e.Has(flag::Ignited), 1.5f);
        return deathPoof;
    }

    bool EntityRenderer::RunAnimations(const Entity& e, View& v, const ClientEntityDef& def, Pose& pose,
                                       const attachable::Geometry* bindGeometry, bool nativePlayer,
                                       bool ownRig, const std::function<void()>& poseBody) {
        const PlayerLook look = v.fp ? animations.firstPerson : animations.thirdPerson;
        const bool added = &def == assets.PlayerExtras();
        const bool classic = look == PlayerLook::Java;
        const auto findAnimation = [&](const std::string& id) {
            // The Java clip is empty, as the Java pose bends the body. A rig of its own does not get that pose.
            const bool java = classic && !(ownRig && id == "animation.player.sneaking");
            return assets.animations.Find(id, java ? &assets.javaAnimationOverrides : nullptr);
        };
        const uint64_t skinSerial = !classic && e.isPlayer && e.skin ? e.skin->serial : 0;
        const auto findPlayable = [&](const std::string& id) {
            return attachable::Playable{findAnimation(id), assets.animations.FindController(id)};
        };
        const auto isPlayable = [&](const std::string& id) {
            const auto playable = findPlayable(id);
            return playable.animation || playable.controller;
        };
        const bool hasSkinAnimations =
            nativePlayer && !classic && e.skin &&
            std::ranges::any_of(e.skin->animations, [&](const auto& entry) {
                return def.animations.contains(entry.first) && isPlayable(entry.second);
            });
        if (nativePlayer) {
            if (!added && !hasSkinAnimations)
                v.playing.clear();
            if (look == PlayerLook::Bedrock && v.fp)
                return false;
            if (e.serverAnimations.empty() && !hasSkinAnimations && !added) {
                v.serverAnimations.rest();
                return false;
            }
        }
        const auto routeOf = [&](const std::string& shortName) -> attachable::Playable {
            if (e.isPlayer && !classic && e.skin) {
                if (const auto found = e.skin->animations.find(shortName);
                    found != e.skin->animations.end()) {
                    const auto requested = findPlayable(found->second);
                    if (requested.animation || requested.controller)
                        return requested;
                }
            }
            const auto found = def.animations.find(shortName);
            if (found == def.animations.end() || found->second == "animation.actor.billboard")
                return {};
            return findPlayable(found->second);
        };
        if (v.routes.def != &def || v.routes.classic != classic || v.routes.ownRig != ownRig ||
            v.routes.skinSerial != skinSerial) {
            if (v.routes.def != &def || v.routes.skinSerial != skinSerial)
                v.playing.clear();
            v.routes = {.def = &def,
                        .classic = classic,
                        .ownRig = ownRig,
                        .skinSerial = skinSerial,
                        .serial = v.routes.serial + 1,
                        .animate = {}};
            for (const auto& entry : def.animate) {
                auto& route = v.routes.animate.emplace_back();
                if (!entry.controller)
                    route = routeOf(entry.name);
                else if (const auto found = def.controllers.find(entry.name); found != def.controllers.end())
                    route.controller = assets.animations.FindController(found->second);
            }
        }
        molang::Scope& scope = v.scope;
        EntityHost* host = static_cast<EntityHost*>(scope.host);

        const auto fire = [&](const attachable::ParticleCue& cue) {
            const auto fx = def.particleEffects.find(str::Lower(cue.effect));
            if (fx == def.particleEffects.end() || v.fp)
                return;
            glm::dvec3 at = v.pos;
            if (!cue.locator.empty() && bindGeometry)
                if (const auto loc = bindGeometry->locators.find(str::Lower(cue.locator));
                    loc != bindGeometry->locators.end()) {
                    const float scale = e.scale > 0.0f ? e.scale : 1.0f;
                    const glm::vec3 local = loc->second / 16.0f * scale * glm::vec3(1.0f, 1.0f, -1.0f);
                    const float yaw = glm::radians(-v.yaw);
                    const float c = std::cos(yaw), s = std::sin(yaw);
                    at += glm::dvec3(c * local.x + s * local.z, local.y, -s * local.x + c * local.z);
                }
            std::lock_guard lock(sharedMutex);
            if (particleRequests.size() < 256)
                particleRequests.push_back({fx->second, at, cue.preScript});
        };

        attachable::PlaybackFrame playback{scope,
                                           host->dt,
                                           host->animTime,
                                           host->allFinished,
                                           host->anyFinished,
                                           std::ref(routeOf),
                                           std::ref(fire),
                                           v.routes.serial};
        pose.skeleton = bindGeometry;
        // The clips of a pack find the body already posed, so they only move the parts that it adds.
        thread_local Pose parts;
        parts.clear();
        parts.skeleton = bindGeometry;
        const bool animateNativePlayer = hasSkinAnimations;
        if (animateNativePlayer) {
            pose.clear();
            pose.skeleton = bindGeometry;
        }
        Pose& played = nativePlayer && !animateNativePlayer ? parts : pose;
        // A plugin can select the Bedrock base pose independently of the built-in mode.
        if (!nativePlayer || added || animateNativePlayer) {
            v.playing.resize(def.animate.size());
            for (size_t i = 0; i < def.animate.size(); ++i) {
                const auto& entry = def.animate[i];
                const float weight = entry.weight ? static_cast<float>(entry.weight->Number(scope)) : 1.0f;
                v.playing[i].Play(v.routes.animate[i], playback, weight, played);
            }
        }
        for (const auto& [bone, transform] : parts)
            if (!pose.contains(bone) && !assets.NativePlayerBone(bone))
                pose[bone] = transform;
        if (poseBody)
            poseBody();
        if (e.serverAnimations.empty()) {
            v.serverAnimations.rest();
            return animateNativePlayer;
        }
        const bool serverPosed =
            v.serverAnimations.play(e.serverAnimations, {def.animations, findAnimation}, playback, pose);
        return animateNativePlayer || serverPosed;
    }

}
