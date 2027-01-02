#include "client/application/ClientApplication.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/features/worldview/SleepingBed.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/camera/CameraEffects.hpp"
#include "client/systems/diagnostics/Benchmark.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/input/TouchControls.hpp"
#include "client/systems/input/Zoom.hpp"
#include "client/systems/player/DamageEffect.hpp"
#include "client/systems/player/InteractionRules.hpp"
#include "client/systems/renderer/DynamicLights.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/ui/TenFont.hpp"
#include "util/Clock.hpp"
#include "util/FileIo.hpp"
#include "util/GamePerformance.hpp"
#include "util/Log.hpp"
#include "util/PerformancePolicy.hpp"
#include "util/Platform.hpp"
#include "util/Strings.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <glm/glm.hpp>
#include <optional>
#include <thread>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif
#ifdef PERLIN_UWP
#include <windows.h>
#include <roapi.h>
#endif

namespace perlin {
    void ClientApplication::updateLook(FrameContext& f) {
        auto& dt = f.dt;
        auto& zoom = loop->zoom;
        if (replayCtl.Playing()) {
            inputManager.SetServerLocks(0);
            zoom.Update(dt, false, 0.0f, {});
            replayStudio.PrepareCameraInput(platform->WindowFocused() && !platform->WindowMinimized());
            return;
        }
        GameSession* live = OwnedSession();
        inputManager.SetServerLocks(live && live->Connection().InGame() ? live->Player().InputLocks() : 0u);
        const bool wasZoomed = zoom.Active();
        const LookDelta look =
            zoom.Update(dt, inputManager.IsDown(Action::Zoom), inputManager.Scroll(), inputManager.Look());
        const bool continuous = wasZoomed || zoom.Active();
        {
            auto& lookMods = mods::ModManager::Instance();
            bool lookTaken = false;
            if (lookMods.WantsEvent(abi::Event::Look)) {
                abi::EventLook ev;
                ev.dx = look.yaw;
                ev.dy = look.pitch;
                ev.dt = dt;
                const glm::vec3 dir = camera.Direction();
                ev.dirX = dir.x;
                ev.dirY = dir.y;
                ev.dirZ = dir.z;
                const physics::State& ps = player.State();
                ev.vx = ps.vx;
                ev.vy = ps.vy;
                ev.vz = ps.vz;
                ev.keys = (inputManager.IsDown(Action::Forward) ? 1u : 0u) |
                          (inputManager.IsDown(Action::Back) ? 2u : 0u) |
                          (inputManager.IsDown(Action::Left) ? 4u : 0u) |
                          (inputManager.IsDown(Action::Right) ? 8u : 0u) |
                          (inputManager.IsDown(Action::Jump) ? 16u : 0u) |
                          (inputManager.IsDown(Action::Sneak) ? 32u : 0u) |
                          (inputManager.IsDown(Action::Sprint) ? 64u : 0u);
                ev.gliding = player.Gliding() && !ps.onGround && !ps.inWater;
                ev.underwater = view.headUnderwater;
                ev.thirdPerson = camera.mode != PerspectiveMode::FirstPerson;
                ev.onGround = ps.onGround;
                {
                    std::lock_guard lock(modHost.modAdv.mutex);
                    modHost.modAdv.lookTaken = false;
                }
                float& glideLostFor = frameLocals.glideLostFor;
                glideLostFor = ev.gliding ? 0.0f : glideLostFor + dt;
                abi::Writer lw;
                lw.write(ev);
                lookMods.Dispatch(abi::Event::Look, lw, 20.0);
                if (glideLostFor > 0.35f) {
                    std::lock_guard lock(modHost.modAdv.mutex);
                    modHost.modAdv.cameraUntil = {};
                    modHost.modAdv.poseUntil = {};
                    modHost.modAdv.lookTaken = false;
                }
                std::lock_guard lock(modHost.modAdv.mutex);
                if (modHost.modAdv.lookTaken) {
                    lookTaken = true;
                    const glm::dvec3 d = modHost.modAdv.lookDir;
                    camera.yaw = static_cast<float>(glm::degrees(std::atan2(d.z, d.x)));
                    camera.pitch =
                        std::clamp(static_cast<float>(glm::degrees(std::asin(std::clamp(d.y, -1.0, 1.0)))),
                                   -89.9f, 89.9f);
                    modHost.modAdv.lookTaken = false;
                }
            }
            if (!lookTaken) {
                if (modHost.DetachTakesLook())
                    modHost.DetachLook(look.yaw, look.pitch);
                else if (!(live && live->Camera().ApplyLook(look.yaw, look.pitch))) {
                    if (live && live->Rules().turnsInDouble) {
                        player.JavaLook(camera, look.yaw, look.pitch, options.mouseSensitivity, continuous);
                        java::Of(*live).javaPlayer.SetRotation(player.JavaYaw(), player.JavaPitch());
                    } else {
                        const float scope = player.ScopeLook();
                        const LookDelta turn{look.yaw * scope, look.pitch * scope};
                        if (inputManager.Device() == InputDevice::Mouse)
                            player.Look(camera, turn, inputManager.MouseStep() * scope, continuous);
                        else
                            camera.Rotate(turn.yaw, turn.pitch);
                    }
                }
            }
        }
    }

    void ClientApplication::restorePlayerCamera() {
        if (!cameraOverridden)
            return;
        cameraOverridden = false;
        camera.x = cameraPlayerView[0];
        camera.y = cameraPlayerView[1];
        camera.z = cameraPlayerView[2];
        camera.yaw = cameraPlayerView[3];
        camera.pitch = cameraPlayerView[4];
    }

    void ClientApplication::updateCameraEffects(FrameContext& f) {
        if (replayStudio.UsesEditorCamera()) {
            cameraDetached = false;
            cameraModeForced = false;
            modDetachForced = false;
            camera.mode = PerspectiveMode::FirstPerson;
            return;
        }
        const CameraPose playerView{{camera.x, camera.y, camera.z}, camera.yaw, camera.pitch};
        updateServerCameraEffects();
        if (cameraDetached) {
            // The server camera can fly independently of the local player's model.
            f.playerViewBeforeOverride = playerView;
            return;
        }
        const glm::vec3 eye(camera.x, camera.y, camera.z);
        const float yaw = camera.yaw, pitch = camera.pitch;
        const float fov = camera.fov;
        PerspectiveMode mode = camera.mode;
        bool showSelf = true;
        const auto now = std::chrono::steady_clock::now();
        const float dt = modDetachClock.time_since_epoch().count() == 0
                             ? 0.0f
                             : std::chrono::duration<float>(now - modDetachClock).count();
        modDetachClock = now;
        if (!modHost.DetachCamera(dt, eye, mode, showSelf)) {
            if (modDetachForced) {
                camera.mode = modDetachSavedMode;
                modDetachForced = false;
            }
            return;
        }
        cameraPlayerView[0] = eye.x;
        cameraPlayerView[1] = eye.y;
        cameraPlayerView[2] = eye.z;
        cameraPlayerView[3] = yaw;
        cameraPlayerView[4] = pitch;
        cameraOverridden = true;
        (void)fov;
        if (!modDetachForced) {
            modDetachSavedMode = camera.mode;
            modDetachForced = true;
        }
        camera.mode = mode;
        cameraDetached = true;
        (void)showSelf;
    }

    void ClientApplication::updateSleepingCamera(FrameContext& f) {
        auto* live = f.live;
        const double now = replayCtl.Playing() ? replayCtl.TimeMs() / 1000.0 : f.gameSeconds;
        if (sleepSession != live || now < lastSleepFrame)
            sleepStart = -1.0;
        sleepSession = live;
        lastSleepFrame = now;
        if (!live || !live->Rules().bedrockPoses || !options.BedrockAnimations() ||
            anim::ClassicFirstPerson(options.BedrockAnimations()) || !live->Player().Sleeping()) {
            sleepStart = -1.0;
            return;
        }
        if (sleepStart < 0.0)
            sleepStart = now;
        if (camera.mode != PerspectiveMode::FirstPerson || cameraDetached || replayStudio.UsesEditorCamera())
            return;

        f.bedrockSleepTime = static_cast<float>(now - sleepStart);
        const auto& state = player.State();
        const auto bed =
            worldview::FindSleepingBed(blockPalette.Registry(), live->NetLevel(), {state.x, state.y, state.z},
                                       live->Player().BedPosition(), true);
        if (!bed)
            return;

        f.playerViewBeforeOverride = CameraPose{{camera.x, camera.y, camera.z}, camera.yaw, camera.pitch};
        cameraPlayerView[0] = camera.x;
        cameraPlayerView[1] = camera.y;
        cameraPlayerView[2] = camera.z;
        cameraPlayerView[3] = camera.yaw;
        cameraPlayerView[4] = camera.pitch;
        cameraOverridden = true;
        cameraDetached = true;
        const auto view =
            entity::bedrock::SleepingCamera(bed->head, bed->direction, bed->straw, *f.bedrockSleepTime);
        camera.x = view.position.x;
        camera.y = view.position.y;
        camera.z = view.position.z;
        camera.yaw = view.yaw;
        camera.pitch = view.pitch;
    }

    void ClientApplication::updateServerCameraEffects() {
        if (session && session->Connection().transferring)
            return;
        cameraDetached = false;
        GameSession* live = OwnedSession();
        if (!live) {
            if (cameraModeForced) {
                camera.mode = cameraSavedMode;
                cameraModeForced = false;
            }
            return;
        }
        CameraEffects& fx = live->Camera();
        const CameraPose base{glm::vec3(camera.x, camera.y, camera.z), camera.yaw, camera.pitch};
        const auto& state = player.State();
        const glm::vec3 playerCenter(static_cast<float>(state.x),
                                     static_cast<float>(state.y + state.Height(player.Sneaking()) * 0.5),
                                     static_cast<float>(state.z));
        const bool front = camera.mode == PerspectiveMode::ThirdPersonFront;
        const CameraPose renderedBase{camera.EyePosition(), camera.yaw + (front ? 180.0f : 0.0f),
                                      front ? -camera.pitch : camera.pitch};
        const EntityLookup lookup = [live, &base, &playerCenter](int64_t uid, TrackedEntity& out) {
            entity::Entity e;
            if (!live->Entities().FindUnique(uid, e))
                return false;
            const float h = e.boxHeight > 0.0f ? e.boxHeight : 1.8f;
            if (e.isSelf) {
                out.eye = base.position;
                out.center = playerCenter;
                out.yaw = base.yaw;
                out.pitch = base.pitch;
                return true;
            }
            const glm::vec3 feet(static_cast<float>(e.pos.x), static_cast<float>(e.pos.y),
                                 static_cast<float>(e.pos.z));
            out.center = feet + glm::vec3(0.0f, h * 0.5f, 0.0f);
            out.eye = feet + glm::vec3(0.0f, e.isPlayer ? 1.62f : h * 0.9f, 0.0f);
            out.yaw = e.headYaw + 90.0f;
            out.pitch = -e.pitch;
            return true;
        };
        fx.Tick(base, lookup, renderedBase, playerCenter);
        using Kind = CameraEffects::Kind;
        const Kind kind = fx.PresetKind();
        std::optional<PerspectiveMode> wanted;
        if (kind == Kind::FirstPerson)
            wanted = PerspectiveMode::FirstPerson;
        else if (kind == Kind::ThirdPerson)
            wanted = PerspectiveMode::ThirdPersonBack;
        else if (kind == Kind::ThirdPersonFront)
            wanted = PerspectiveMode::ThirdPersonFront;
        std::optional<CameraPose> javaView;
        if (const auto eid = live->WatchedActor()) {
            TrackedEntity e;
            if (lookup(static_cast<int64_t>(eid), e))
                javaView = CameraPose{e.eye, e.yaw, e.pitch};
        }
        const bool pose = fx.PoseActive() || javaView.has_value();
        if (pose)
            wanted = PerspectiveMode::FirstPerson;
        if (wanted) {
            if (!cameraModeForced) {
                cameraSavedMode = camera.mode;
                cameraModeForced = true;
            }
            camera.mode = *wanted;
        } else if (cameraModeForced) {
            camera.mode = cameraSavedMode;
            cameraModeForced = false;
        }
        if (pose) {
            cameraPlayerView[0] = camera.x;
            cameraPlayerView[1] = camera.y;
            cameraPlayerView[2] = camera.z;
            cameraPlayerView[3] = camera.yaw;
            cameraPlayerView[4] = camera.pitch;
            cameraOverridden = true;
            const CameraPose p = javaView ? *javaView : fx.Pose();
            camera.x = p.position.x;
            camera.y = p.position.y;
            camera.z = p.position.z;
            camera.yaw = p.yaw;
            camera.pitch = glm::clamp(p.pitch, -90.0f, 90.0f);
            cameraDetached = true;
        }
    }

    void ClientApplication::trackDamage() {
        auto& damage = loop->damage;
        auto& lastHurtCount = loop->lastHurtCount;
        auto& lastHurtSerial = loop->lastHurtSerial;
        auto& hurtSession = loop->hurtSession;
        if (const GameSession* live = OwnedSession()) {
            const uint32_t hurts = live->Player().HurtCount();
            const auto source = live->Player().LatestHurtSource();
            if (hurtSession != live) {
                hurtSession = live;
                lastHurtCount = hurts;
                lastHurtSerial = source.serial;
            }
            const auto bearing = [&] {
                if (!source.known)
                    return static_cast<float>(std::rand() % 2) * 180.0f;
                const float javaYaw = camera.yaw - 90.0f;
                return static_cast<float>(std::atan2(source.dz, source.dx) * 57.29577951308232) - javaYaw;
            };
            if (hurts != lastHurtCount) {
                lastHurtCount = hurts;
                lastHurtSerial = source.serial;
                damage.Hurt(bearing());
            } else if (source.serial != lastHurtSerial) {
                lastHurtSerial = source.serial;
                if (source.known)
                    damage.Redirect(bearing());
            }
        } else {
            damage = DamageEffect();
            hurtSession = nullptr;
        }
    }

}
