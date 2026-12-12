#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/EntityHost.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include <string_view>
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/entity/NametagGlyphMesh.hpp"
#include "client/systems/model/ClassicVisuals.hpp"
#include "client/systems/text/FontTexture.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/entity/CapeGeometry.hpp"
#include "client/systems/entity/CapePhysics.hpp"

#include <cstdio>
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Paths.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/entity/EntityScale.hpp"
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
#include <cmath>
#include <ranges>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/resources/Brand.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/sprites/PerlinBadge.hpp"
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
    void EntityRenderer::View::ServerController::Transition(std::shared_ptr<const ServerAnimation> next,
                                                            double now) {
        outgoing =
            current.request && current.request->blendOutTime > 0.0f ? std::move(current) : ServerPlayback{};
        current = {std::move(next), now};
        changed = now;
    }
    bool EntityHost::Query(const std::string& name, const molang::Args& args, Value& out) {
        return EvalEntityQuery(*this, name, args, out);
    }

    bool EntityHost::QueryFast(molang::QueryCode code, const std::string& name, const molang::Args& args,
                               Value& out) {
        return EvalEntityQueryFast(*this, code, name, args, out);
    }

    bool EntityHost::Volatile(const std::string& name) const {
        return name == "anim_time"sv || name == "all_animations_finished"sv ||
               name == "any_animation_finished"sv;
    }

    bool EntityHost::Context(const std::string& name, Value& out) {
        if (name == "is_first_person"sv) {
            out = Value::Num(firstPerson ? 1 : 0);
            return true;
        }
        if (name == "player_offhand_arm_height"sv) {
            out = Value::Num(offArmHeight);
            return true;
        }
        return false;
    }
    void EntityRenderer::TickPlayerBody(const Entity& e, View& v, float dt, float prevYaw, bool classic) {
        v.body.classic = classic;
        if (v.fp && v.bodyTickAt == v.now)
            return;
        if (v.bodyTickAt >= 0.0 && v.now - v.bodyTickAt > 0.5)
            v.body.Reset(v.pos.x, v.pos.z, v.headYaw);
        v.bodyTickAt = v.now;
        float body =
            v.body.Frame(v.pos.x, v.pos.z, v.headYaw, dt, v.attackTime > 0.0f, e.Has(flag::Riding), v.yaw);
        if (!e.Has(flag::Riding)) {
            // the body is ticked at 20 Hz but the head follows every frame: during a fast spin the sampled body
            // can trail far past the per-tick limit and then snap back, so the drawn body keeps that limit too
            const float limit = v.body.classic ? 75.0f : 50.0f;
            body = v.headYaw - std::clamp(math::WrapDegrees(v.headYaw - body), -limit, limit);
        }
        if (v.fp)
            return;
        v.yaw = body;
        v.yawSpeed = math::WrapDegrees(v.yaw - prevYaw) / std::max(dt, 0.001f);
    }

    void EntityRenderer::Track(const Entity& e, View& v, const FrameIn& in) {
        const float dt = std::clamp(in.dt, in.replay ? 0.0f : 0.001f, 0.25f);
        v.dt = dt;
        if (v.init && (in.time < v.now || in.time - v.now > 0.25)) {
            v.init = false;
            v.limbInit = false;
            v.headTickInit = false;
            v.bodyTickAt = -1.0;
            v.body.Reset(e.pos.x, e.pos.z, e.headYaw);
        }
        v.now = in.time;
        if (!v.init) {
            v.init = true;
            v.pos = v.lastPos = e.pos;
            v.yaw = e.yaw;
            v.headYaw = e.headYaw;
            v.pitch = e.pitch;
            v.born = in.time;
            v.moveSerial = e.moveSerial;
            v.hurtSerial = e.hurtSerial;
            v.swingSerial = e.swingSerial;
        }
        const bool projectile = motion::Profile(e.type).has_value();

        const bool buffered = !e.isSelf;
        const double follow = e.isSelf ? 1.0 : 1.0 - std::exp(-static_cast<double>(dt) / 0.06);
        v.lastPos = v.pos;
        const float prevYaw = v.yaw;
        glm::dvec3 d = e.pos - v.pos;
        if (buffered) {

            const double a = std::clamp(static_cast<double>(in.partialTick), 0.0, 1.0);
            v.pos = e.InterpolatedPosition(a);
            const auto mix = [&](float from, float to) {
                return from + math::WrapDegrees(to - from) * static_cast<float>(a);
            };
            v.yaw = mix(e.prevYaw, e.yaw);
            v.headYaw = mix(e.prevHeadYaw, e.headYaw);
            v.pitch = mix(e.prevPitch, e.pitch);
            if (dt > 0.0f)
                v.yawSpeed = math::WrapDegrees(v.yaw - prevYaw) / dt;
        } else {
            v.pos = glm::length(d) > 24.0 ? e.pos : v.pos + d * follow;
            const auto turn = [&](float cur, float target) {
                return cur + math::WrapDegrees(target - cur) * static_cast<float>(follow);
            };
            v.yaw = turn(v.yaw, e.yaw);
            if (dt > 0.0f)
                v.yawSpeed = math::WrapDegrees(v.yaw - prevYaw) / dt;
            v.headYaw = turn(v.headYaw, e.headYaw);
            if (e.isSelf && e.isPlayer && anim::ClassicThirdPerson(in.bedrockAnimations) && !in.replay) {
                if (!v.headTickInit) {
                    v.headTickInit = true;
                    v.headTickPrev = v.headTickCur = e.headYaw;
                    v.headTickClock = 0.0;
                }
                v.headTickClock += dt;
                for (int guard = 0; v.headTickClock >= 0.05 && guard < 8; ++guard) {
                    v.headTickClock -= 0.05;
                    v.headTickPrev = v.headTickCur;
                    v.headTickCur = e.headYaw;
                }
                v.headTickClock = std::min(v.headTickClock, 0.05);
                v.headYaw = v.headTickPrev + math::WrapDegrees(v.headTickCur - v.headTickPrev) *
                                                 static_cast<float>(v.headTickClock / 0.05);
            } else {
                v.headTickInit = false;
            }
            v.pitch = v.pitch + math::WrapDegrees(e.pitch - v.pitch) * static_cast<float>(follow);
        }
        if (projectile && e.javaEdition) {
            glm::dvec3 flight = e.vel;
            double len = glm::length(flight);
            if (!(len > 0.01 && len < 16.0)) {
                flight = e.pos - e.prevPos;
                len = glm::length(flight);
            }
            if (!e.arrowStopped && !e.projGrounded && !e.projBlocked && len > 0.01 && len < 64.0) {
                v.flightYaw = static_cast<float>(std::atan2(-flight.x, flight.z) * 180.0 / 3.14159265358979);
                v.flightPitch = static_cast<float>(-std::asin(std::clamp(flight.y / len, -1.0, 1.0)) * 180.0 /
                                                   3.14159265358979);
                v.flightKnown = true;
            }
            if (v.flightKnown) {
                v.yaw = v.flightYaw;
                v.pitch = v.flightPitch;
            }

        } else if (projectile && e.flightKnown) {
            const auto angles =
                glm::mix(e.prevFlightAngles, e.flightAngles, std::clamp(in.partialTick, 0.0f, 1.0f));
            v.yaw = angles.x;
            v.pitch = angles.y;
        }
        if (projectile) {
            v.headingPending = false; // never hide a newly spawned projectile
            v.headYaw = v.yaw;
            v.yawSpeed = 0.0f;
        }

        if (e.isPlayer)
            TickPlayerBody(e, v, dt, prevYaw, anim::ClassicThirdPerson(in.bedrockAnimations));

        const glm::dvec3 step = v.pos - v.lastPos;
        const float horizontal = static_cast<float>(std::sqrt(step.x * step.x + step.z * step.z));
        if (dt > 0.0f) {
            v.walkDistance += bedrock::WalkStep(horizontal, e.onGround, e.Has(flag::Sneaking));
            v.groundSpeed = horizontal / dt;
            v.verticalSpeed = static_cast<float>(step.y) / dt;
        }
        {
            if (!v.limbInit) {
                v.limbInit = true;
                v.tickPos = v.tickPosPrev = v.pos;
                v.cloak = v.cloakPrev = v.pos;
            }
            v.limbAcc += dt;
            int ticks = 0;
            while (v.limbAcc >= 0.05 && ticks < 8) {
                v.limbAcc -= 0.05;
                ticks++;
                v.tickPosPrev = v.tickPos;
                v.tickPos = v.pos;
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
                    ct.bodyYaw = v.yaw;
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
            v.limbAmount = v.limbSpdPrev + (v.limbSpd - v.limbSpdPrev) * p;
            v.limbSwing = v.limbPosPrev + (v.limbPos - v.limbPosPrev) * p;
            v.capeFlap = std::clamp(v.groundSpeed / 7.0f, 0.0f, 1.0f) * 0.25f;

            const double pd = static_cast<double>(p);
            const glm::dvec3 cl = v.cloakPrev + (v.cloak - v.cloakPrev) * pd;
            const glm::dvec3 ps = v.tickPosPrev + (v.tickPos - v.tickPosPrev) * pd;
            const double dx = cl.x - ps.x, dy = cl.y - ps.y, dz = cl.z - ps.z;
            const float rad = v.yaw * 0.017453292f;
            const double sn = std::sin(rad), cs = std::cos(rad);
            float flap = std::clamp(static_cast<float>(dy) * 10.0f, -6.0f, 32.0f);
            const float lean = std::clamp(static_cast<float>(dx * sn - dz * cs) * 100.0f, 0.0f, 150.0f);
            const float lean2 = std::clamp(static_cast<float>(-dx * cs - dz * sn) * 100.0f, -20.0f, 20.0f);
            const float bob = v.bobPrev + (v.bob - v.bobPrev) * p;
            const float walk = v.walkDistPrev + (v.walkDist - v.walkDistPrev) * p;
            flap += std::sin(walk * 6.0f) * 32.0f * bob;
            v.capeX = 6.0f + lean / 2.0f + flap;
            v.capeZ = lean2 / 2.0f;

            if (e.isPlayer)
                v.cape.Sample(p, in.capePhysics == 2, walk * 6.0f,
                              in.capePhysics > 0 ? std::clamp(v.groundSpeed / 3.0f, 0.0f, 1.0f) *
                                                       (std::fabs(v.verticalSpeed) < 2.0f ? 1.0f : 0.0f)
                                                 : 0.0f,
                              dt);
        }

        const bool usingItem = e.Has(flag::UsingItem) || e.AimingBow();
        if (usingItem && !v.wasUsing)
            v.usingSince = in.time;
        v.wasUsing = usingItem;
        if (e.swingSerial != v.swingSerial) {
            v.swingSerial = e.swingSerial;
            if (v.attackTime <= 0.0f || v.attackTime >= 0.5f)
                v.attackTime = 0.0001f;
        }
        if (static const char* forced = PERLIN_ENV("PERLIN_PREVIEW_ATTACK"); forced && e.isSelf)
            v.attackTime = static_cast<float>(std::atof(forced));
        else if (e.isSelf && in.ownAttackTime >= 0.0f)
            v.attackTime = in.ownAttackTime;
        else if (v.attackTime > 0) {
            const float seconds = 6.0f / 20.0f;
            v.attackTime = v.attackTime + dt / seconds >= 1.0f ? 0.0f : v.attackTime + dt / seconds;
        }
        if (e.hurtSerial != v.hurtSerial) {
            v.hurtSerial = e.hurtSerial;
            v.hurtTimer = 0.5f;
        }
        v.hurtTimer = std::max(0.0f, v.hurtTimer - dt);
        if (e.dying) {
            const bool fallen = v.deathTime >= 1.0f;
            v.deathTime = std::min(v.deathTime + dt, 1.0f);
            v.hurtTimer = 0.5f;
            if (!fallen && v.deathTime >= 1.0f && !(e.isSelf && in.firstPerson) &&
                particleRequests.size() < 256)
                particleRequests.push_back({{}, v.pos + glm::dvec3(0.0, 0.5, 0.0), {}, kDeathPoofEvent});
        } else
            v.deathTime = 0.0f;
        const auto ease = [&](float& value, bool on, float seconds) {
            const float step = dt / seconds;
            value = on ? std::min(1.0f, value + step) : std::max(0.0f, value - step);
        };
        ease(v.standAmount, e.Has(flag::Rearing), 0.5f);
        ease(v.sitAmount, e.Has(flag::Sitting), 0.3f);
        v.swimTime = v.swimAmount > 0.0f ? v.swimTime + dt : 0.0f;
        ease(v.swimAmount, e.Has(flag::Swimming), 0.4f);
        ease(v.lieAmount, e.Has(flag::LayingDown), 0.4f);
        v.glideTime = e.Has(flag::Gliding) ? v.glideTime + dt : 0.0f;
        ease(v.swellAmount, e.Has(flag::Ignited), 1.5f);
    }

    bool EntityRenderer::RunAnimations(const Entity& e, View& v, const ClientEntityDef& def, Pose& pose,
                                       const FrameIn& in, const attachable::Geometry* bindGeometry,
                                       bool nativePlayer) {
        if (nativePlayer) {
            v.ctrl.clear();
            if (e.serverAnimations.empty()) {
                v.animStart.clear();
                v.serverControllers.clear();
                return false;
            }
        }
        const bool classic = v.fp ? anim::ClassicFirstPerson(in.bedrockAnimations)
                                  : anim::ClassicThirdPerson(in.bedrockAnimations);
        const auto findAnimation = [&](const std::string& id) {
            return assets.animations.Find(id, classic ? &assets.javaAnimationOverrides : nullptr);
        };
        const attachable::BindLookup restRotation = attachable::RestRotationLookup(bindGeometry);
        const attachable::BindLookup defaultTranslation = attachable::DefaultTranslationLookup(bindGeometry);
        molang::Scope& scope = v.scope;
        const double now = v.now;
        const uint32_t epoch = ++v.animEpoch;
        const auto activate = [&](const std::string& key) -> View::AnimStamp& {
            auto it = v.animStart.find(key);
            if (it == v.animStart.end())
                it = v.animStart.emplace(key, View::AnimStamp{{now}, epoch}).first;
            it->second.seen = epoch;
            return it->second;
        };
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
            if (particleRequests.size() < 256)
                particleRequests.push_back({fx->second, at, cue.preScript});
        };

        std::function<void(const std::string&, float, int, const std::string&)> run;
        std::function<void(const std::string&, float, int, const std::string&)> runId;
        run = [&](const std::string& shortName, float weight, int depth, const std::string& path) {
            if (weight == 0.0f || depth > 4)
                return;
            const auto found = def.animations.find(shortName);
            if (found == def.animations.end())
                return;
            runId(found->second, weight, depth, path);
        };
        runId = [&](const std::string& id, float weight, int depth, const std::string& path) {
            if (id == "animation.actor.billboard")
                return;
            if (weight == 0.0f || depth > 4)
                return;
            if (const auto* controller = assets.animations.FindController(id)) {
                attachable::StateTimeGuard restore{scope};
                auto& cs = v.ctrl[path + id];
                const std::string stateBefore = cs.state;
                const bool startedBefore = cs.started;
                attachable::StartController(*controller, scope, cs.state, cs.entered, cs.started, now);
                std::string key;
                if (const auto st = controller->states.find(cs.state); st != controller->states.end()) {
                    host->animTime = static_cast<float>(now - cs.entered);
                    {
                        bool all = true, any = false;
                        for (const auto& [animShort, blend] : st->second.animations) {
                            (void)blend;
                            const auto child = def.animations.find(animShort);
                            const Animation* ca =
                                child != def.animations.end() ? findAnimation(child->second) : nullptr;
                            if (!ca) {
                                all = false;
                                continue;
                            }
                            key.assign(path).append(id).append("/").append(cs.state).append("/").append(
                                child->second);
                            const auto startIt = v.animStart.find(key);
                            const bool done =
                                startIt != v.animStart.end() && startIt->second.clock.Finished(*ca, now);
                            all = all && done;
                            any = any || done;
                        }
                        host->allFinished = all && !st->second.animations.empty();
                        host->anyFinished = any;
                    }
                    cs.Advance(*controller, scope, now);
                }
                const auto st = controller->states.find(cs.state);
                if (st == controller->states.end())
                    return;

                if (!startedBefore || cs.state != stateBefore)
                    for (const attachable::ParticleCue& cue : st->second.particles)
                        fire(cue);
                if (PERLIN_ENV("PERLIN_POSE_DEBUG"))
                    Log("ctrl", "{} state {}", id, cs.state);
                cs.BeginPose(st->second, pose);
                const std::string childPath = path + id + "/" + cs.state + "/";
                for (const auto& [animShort, blend] : st->second.animations) {
                    const float w = blend ? static_cast<float>(blend->Number(scope)) : 1.0f;
                    run(animShort, w * weight, depth + 1, childPath);
                }
                cs.FinishPose(st->second, pose);
                return;
            }
            const Animation* a = findAnimation(id);
            if (!a)
                return;
            auto& stamp = activate(path + id);
            const double since = stamp.clock.Update(*a, scope, now, host->animTime);
            if (!a->particles.empty()) {
                const double prev = stamp.last;
                for (const auto& [time, cue] : a->particles) {
                    const bool passed = prev < 0.0      ? time <= since
                                        : since >= prev ? time > prev && time <= since
                                                        : time > prev || time <= since;
                    if (passed)
                        fire(cue);
                }
                stamp.last = since;
            }
            if (PERLIN_ENV("PERLIN_POSE_DEBUG"))
                Log("anim", "{} {} w={}", e.type, id, weight);
            attachable::Apply(*a, scope, static_cast<float>(since), weight, pose, restRotation,
                              defaultTranslation);
        };
        // Standard Bedrock players have a native base pose. Only explicit server
        // requests may layer clips on it, even when a pack replaces the root controller.
        if (!nativePlayer) {
            for (const auto& entry : def.animate) {
                const float w = entry.weight ? static_cast<float>(entry.weight->Number(scope)) : 1.0f;
                if (entry.name.starts_with("ctrl:")) {
                    if (const auto c = def.controllers.find(entry.name.substr(5)); c != def.controllers.end())
                        runId(c->second, w, 0, "");
                } else {
                    run(entry.name, w, 0, "");
                }
            }
        }
        const auto resolveClip = [&](const std::string& name) -> const std::string& {
            if (const auto alias = def.animations.find(name); alias != def.animations.end())
                return alias->second;
            return name;
        };
        const auto applyServerClip = [&](const View::ServerPlayback& playback, float weight) {
            attachable::StateTimeGuard restore{scope};
            scope.stateTime = std::max(0.0, now - playback.started);
            const auto& id = resolveClip(playback.request->animation);
            const std::string path =
                "server/" + std::to_string(reinterpret_cast<uintptr_t>(playback.request.get())) + "/";
            auto& stamp = v.animStart[path + id];
            if (stamp.clock.start != playback.started)
                stamp = {{playback.started}, epoch};
            runId(id, weight, 0, path);
            return stamp.clock.sample;
        };

        if (v.serverAnimationOwner != e.uniqueId) {
            v.serverControllers.clear();
            v.serverAnimationOwner = e.uniqueId;
        }
        bool serverPosed = false;
        for (const auto& request : std::views::reverse(e.serverAnimations)) {
            const auto* clip = findAnimation(resolveClip(request->animation));
            if (!clip)
                continue;
            auto& controller = v.serverControllers[request->controller];
            if (controller.seen == epoch)
                continue;
            controller.seen = epoch;
            if (controller.latest != request) {
                controller.latest = request;
                controller.evaluatedAt = -1;
                controller.Transition(request, now);
            }

            float amount = 1.0f;
            if (controller.outgoing.request) {
                amount = static_cast<float>(std::clamp(
                    (now - controller.changed) / controller.outgoing.request->blendOutTime, 0.0, 1.0));
                if (amount < 1.0f) {
                    applyServerClip(controller.outgoing, 1.0f - amount);
                    serverPosed = true;
                } else {
                    controller.outgoing = {};
                }
            }

            const auto current = controller.current.request;
            if (!current)
                continue;
            clip = findAnimation(resolveClip(current->animation));
            if (!clip)
                continue;
            const double elapsed = now - controller.current.started;
            attachable::StateTimeGuard restore{scope};
            scope.stateTime = std::max(0.0, elapsed);
            bool finished =
                !clip->animTimeUpdate && clip->loop != Animation::Loop::Yes && elapsed >= clip->length;
            host->animTime = static_cast<float>(elapsed);
            host->allFinished = host->anyFinished = finished;
            if (amount > 0.0f) {
                const double sample = applyServerClip(controller.current, amount);
                if (clip->animTimeUpdate) {
                    finished = clip->loop != Animation::Loop::Yes && sample >= clip->length;
                    host->allFinished = host->anyFinished = finished;
                }
                serverPosed = true;
            }

            // The local view can be evaluated again for first-person rendering in the same frame.
            if (controller.evaluatedAt == now)
                continue;
            controller.evaluatedAt = now;
            const bool stop = current->stop ? current->stop->Eval(scope).Truthy()
                                            : finished && clip->loop == Animation::Loop::No;
            if (!stop)
                continue;
            const auto next = std::ranges::find_if(e.serverAnimations, [&](const auto& candidate) {
                return candidate->controller == current->controller &&
                       candidate->animation == current->nextState &&
                       findAnimation(resolveClip(candidate->animation));
            });
            controller.Transition(next == e.serverAnimations.end() ? nullptr : *next, now);
        }
        std::erase_if(v.serverControllers, [epoch](const auto& entry) {
            return entry.second.seen != epoch;
        });
        for (auto it = v.animStart.begin(); it != v.animStart.end();)
            it = it->second.seen == epoch ? std::next(it) : v.animStart.erase(it);
        return serverPosed;
    }

}
