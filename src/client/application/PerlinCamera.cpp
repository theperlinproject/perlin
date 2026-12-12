#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/application/PerlinFrame.hpp"
#include "client/ui/TenFont.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Log.hpp"
#include "util/FileIo.hpp"
#include "util/JsonValue.hpp"
#include "util/GamePerformance.hpp"
#include "util/PerformancePolicy.hpp"
#include "client/systems/diagnostics/Benchmark.hpp"
#include <filesystem>
#include <algorithm>
#include <cmath>
#include "util/Platform.hpp"
#include <functional>
#include <ctime>
#include <vector>
#include <thread>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif
#ifdef PERLIN_UWP
#include <windows.h>
#include <roapi.h>
#endif

namespace perlin {
    void Perlin::UpdateLook(FrameContext& f) {
        auto& dt = f.dt;
        auto& zoom = loop->zoom;
        if (replayCtl.Playing()) {
            inputManager.SetServerLocks(0);
            zoom.Update(dt, false, 0.0f, {});
            replayStudio.PrepareCameraInput(platform->WindowFocused() && !platform->WindowMinimized());
            return;
        }
        inputManager.SetServerLocks(sessionReady && session &&
                                            session->GetState() == GameSession::State::InGame
                                        ? session->Player().InputLocks()
                                        : 0u);
        const LookDelta look =
            zoom.Update(dt, inputManager.IsDown(Action::Zoom), inputManager.Scroll(), inputManager.Look());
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
                else if (!(sessionReady && session && session->Camera().ApplyLook(look.yaw, look.pitch))) {
                    if (sessionReady && session && session->IsJava())
                        player.JavaLook(camera, look.yaw, look.pitch, options.mouseSensitivity);
                    else
                        camera.Rotate(look.yaw, look.pitch, false);
                }
            }
        }
    }

    void Perlin::RestorePlayerCamera() {
        if (!cameraOverridden)
            return;
        cameraOverridden = false;
        camera.x = cameraPlayerView[0];
        camera.y = cameraPlayerView[1];
        camera.z = cameraPlayerView[2];
        camera.yaw = cameraPlayerView[3];
        camera.pitch = cameraPlayerView[4];
    }

    void Perlin::UpdateCameraEffects() {
        if (replayStudio.UsesEditorCamera()) {
            cameraDetached = false;
            cameraModeForced = false;
            modDetachForced = false;
            camera.mode = PerspectiveMode::FirstPerson;
            return;
        }
        UpdateServerCameraEffects();
        if (cameraDetached)
            return;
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

    void Perlin::UpdateServerCameraEffects() {
        cameraDetached = false;
        if (!(sessionReady && session)) {
            if (cameraModeForced) {
                camera.mode = cameraSavedMode;
                cameraModeForced = false;
            }
            return;
        }
        CameraEffects& fx = session->Camera();
        const CameraPose base{glm::vec3(camera.x, camera.y, camera.z), camera.yaw, camera.pitch};
        const auto& state = player.State();
        const glm::vec3 playerCenter(static_cast<float>(state.x),
                                     static_cast<float>(state.y + state.Height(player.Sneaking()) * 0.5),
                                     static_cast<float>(state.z));
        const bool front = camera.mode == PerspectiveMode::ThirdPersonFront;
        const CameraPose renderedBase{camera.EyePosition(), camera.yaw + (front ? 180.0f : 0.0f),
                                      front ? -camera.pitch : camera.pitch};
        const EntityLookup lookup = [this, &base, &playerCenter](int64_t uid, TrackedEntity& out) {
            entity::Entity e;
            if (!session->Entities().FindUnique(uid, e))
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
        if (session->IsJava())
            if (auto eid = session->javaWorld.CameraEntity()) {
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

    void Perlin::TrackDamage() {
        auto& damage = loop->damage;
        auto& lastHurtCount = loop->lastHurtCount;
        auto& lastHurtSerial = loop->lastHurtSerial;
        auto& hurtSession = loop->hurtSession;
        if (sessionReady && session) {
            const uint32_t hurts = session->Player().HurtCount();
            const auto source = session->Player().LatestHurtSource();
            if (hurtSession != session.get()) {
                hurtSession = session.get();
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
        }
    }

}
