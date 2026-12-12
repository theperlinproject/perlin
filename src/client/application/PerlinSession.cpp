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
    void Perlin::UpdateSession(FrameContext& f) {
        auto& dt = f.dt;
        auto& width = f.width;
        auto& height = f.height;
        auto& live = f.live;
        auto& previewLevel = loop->previewLevel;
        auto& frameEntities = loop->frameEntities;

        replayStudio.FramebufferSizeEffective(width, height);
        if (width > 0 && height > 0)
            camera.aspect = static_cast<float>(width) / static_cast<float>(height);

        replayStudio.Pump(dt);

        if (connectsInFlight.load() == 0)
            std::erase_if(retiredSessions, [](const std::unique_ptr<GameSession>& s) {
                return !s->Transferring();
            });
        live = sessionReady && session && !session->Transferring() ? session.get() : nullptr;
        if (live) {
            const physics::State& viewerState = player.State();
            live->Entities().SetViewer(live->Movement().RuntimeId(),
                                       {viewerState.x, viewerState.y, viewerState.z});
            if (live->IsJava())
                frameLocals.collisionActors.clear();
            else
                live->Entities().SnapshotCollision(frameLocals.collisionActors);
        } else {
            frameLocals.collisionActors.clear();
            if (frameLocals.collisionActors.capacity() > 512)
                std::vector<entity::CollisionActor>().swap(frameLocals.collisionActors);
            previewEntities.Snapshot(frameEntities);
        }
        modHost.PumpMods(live, live ? &live->NetLevel() : previewLevel.get(), hud.get(), dt);
        if (!live)
            return;
        live->Update();
        live->chunkPipeline.PumpRequests(256);
        if (f.localPaused) {
            // Drain network/terrain updates without advancing player physics.
            live->Entities().Snapshot(frameEntities);
            return;
        }
        UpdateRiding(*live, frameLocals.collisionActors);
        player.SetToggleModes(options.sprintMode == "toggle", options.sneakMode == "toggle");
        hudState.moveStatus.clear();
        interaction.UpdateEatingAndDrinking(f, *live);
        {
            CameraEffects& cam = live->Camera();
            const int scheme = cam.ControlScheme();
            player.SetCameraControl(scheme, scheme >= 0 ? cam.Pose().yaw : 0.0f);
            if (cam.PoseActive()) {
                const auto pose = cam.Pose();
                const float yaw = glm::radians(pose.yaw), pitch = glm::radians(pose.pitch);
                player.SetCameraView(std::array<float, 3>{std::cos(yaw) * std::cos(pitch), std::sin(pitch),
                                                          std::sin(yaw) * std::cos(pitch)});
            } else {
                player.SetCameraView(std::nullopt);
            }
            if (cam.TakeControlPitchReset())
                player.RequestCameraControlPitchReset();
        }
        if (!replayCtl.Playing()) {
            player.SetFovEffects(options.fovEffects);
            player.Update(*live, inputManager, camera, levelRenderer->Blocks(),
                          live->IsJava() ? f.javaSimulationDt : dt, [&] {
                              interaction.TickCreativeBreaking(*live);
                          });
        }

        live->Entities().Snapshot(frameEntities);
    }

    void Perlin::UpdateRiding(GameSession& live, const std::vector<entity::CollisionActor>& frameEntities) {
        const int64_t rideUid = live.Movement().RidingUid();
        std::vector<physics::Box> solid;
        entity::Entity seatVehicle;
        bool seated = false;
        if (rideUid != 0 && live.Entities().FindUnique(rideUid, seatVehicle)) {
            const glm::dvec3 seat = entityRenderer.SeatPosition(seatVehicle);
            player.SetRidePosition(true, seat.x, seat.y, seat.z);
            seated = true;
        }
        {
            bool& wasSeated = frameLocals.wasSeated;
            entity::Entity& lastSeat = frameLocals.lastSeat;
            if (seated) {
                wasSeated = true;
                lastSeat = seatVehicle;
            } else if (wasSeated) {
                wasSeated = false;
                if (lastSeat.type == "minecraft:cushion")
                    player.ModTeleport(lastSeat.pos.x, lastSeat.pos.y + 0.26, lastSeat.pos.z, false);
            }
        }
        if (!seated)
            player.SetRidePosition(false, 0, 0, 0);
        const double feetY = player.State().y;
        std::vector<physics::Box> mobs;
        for (const entity::CollisionActor& e : frameEntities) {
            if (e.runtimeId == live.Movement().RuntimeId() || (seated && e.uniqueId == rideUid))
                continue;

            if (e.mob) {
                float w = 0.6f, h = 1.8f;
                if (e.boxWidth > 0.0f && e.boxHeight > 0.0f) {
                    w = e.boxWidth;
                    h = e.boxHeight;
                } else
                    entityRenderer.CollisionBoxOf(e.type, w, h);
                const double x = e.pos.x, y = e.pos.y, z = e.pos.z;
                mobs.push_back({x - w * 0.5f, y, z - w * 0.5f, x + w * 0.5f, y + h, z + w * 0.5f});
            }

            const bool fallingBlock = e.fallingBlock;
            if (!e.stackable && !fallingBlock && !e.cushion)
                continue;
            float w = 0.999f, h = 0.249f;
            if (e.boxWidth > 0.0f && e.boxHeight > 0.0f) {
                w = e.boxWidth;
                h = e.boxHeight;
            } else
                entityRenderer.CollisionBoxOf(e.type, w, h);

            const double x = e.pos.x, y = e.pos.y, z = e.pos.z;
            const double top = y + h;
            if (fallingBlock && !e.stackable && top > static_cast<float>(feetY))
                continue;
            solid.push_back({x - w * 0.5f, y, z - w * 0.5f, x + w * 0.5f, top, z + w * 0.5f});
        }
        SetEntityCollisionBoxes(std::move(solid));
        player.SetMobBoxes(std::move(mobs));
    }

    void Perlin::ApplyRendererSwitch() {

        if (options.renderer == notifiedRenderer || pause.optionsUi.drag >= 0)
            return;
        notifiedRenderer = options.renderer;
        options.Save();
        if (options.renderer == runningRenderer)
            chat.AddMessage("Renderer change cancelled", hudAnim.ticks);
        else
            chat.AddMessage("Restart the game to use the new renderer", hudAnim.ticks);
    }

    void Perlin::UpdateViewSettings(FrameContext& f) {
        auto& live = f.live;
        auto& zoom = loop->zoom;
        auto& preview = loop->preview;
        float movementFov = live ? player.FovModifier() : 1.0f;
        if (preview && !live) {
            if (const char* movement = PERLIN_ENV("PERLIN_PREVIEW_FOV_MOVEMENT")) {
                float speed = 0.1f, walk = 0.1f;
                int fly = 0, slowness = -1;
                if (std::sscanf(movement, "%f,%f,%d,%d", &speed, &walk, &fly, &slowness) >= 2)
                    movementFov = JavaMovementFovTarget(speed, walk, fly != 0, -1, false,
                                                        options.fovEffects ? 1.0f : 0.0f);
            }
        }
        const float fluidFov =
            JavaFluidFovFactor(live && (view.headUnderwater || view.headInLava), options.fovEffects);
        camera.fov = zoom.Fov(options.fov * movementFov * fluidFov);
        if (sessionReady && session && !replayStudio.UsesEditorCamera())
            camera.fov = session->Camera().Fov(camera.fov);
        if (const char* g = PERLIN_ENV("PERLIN_GLASS"))
            options.glass = g;
        ApplyRendererSwitch();
        {
            auto& lastTrim = frameLocals.lastTrim;
            const auto nowTrim = std::chrono::steady_clock::now();
            if (nowTrim - lastTrim > std::chrono::seconds(45)) {
                lastTrim = nowTrim;
                tasks.Run([] {
                    TrimMemory(false);
                });
            }
        }
        levelRenderer->SetBetterGrass(options.betterGrass ? 1 : 0);
        levelRenderer->SetGlassMode(options.glass == "connected"        ? 1
                                    : options.glass == "connectedClear" ? 2
                                    : options.glass == "clear"          ? 3
                                                                        : 0);
        if (live && live->Loading().RequestedRadius() != options.renderDistance) {
            live->SetChunkRadius(options.renderDistance);
            live->SetMaxViewDistance(std::max(32, options.renderDistance));
            live->RequestChunkRadiusNow();
        }
        levelRenderer->SetServerRadius(live ? live->Loading().GrantedRadius() : 0);
        levelRenderer->ReloadAssetsIfNeeded();
        packManager.PollJavaPack(live);
        packManager.PollJavaServerPack(live);
        ui::McFont::SetJavaMetrics(live && live->IsJava());
    }

    void Perlin::UpdateChat(FrameContext& f) {
        auto& live = f.live;
        auto& preview = loop->preview;
        chat.SetLocalPlayer(live ? std::string_view(live->PlayerName()) : std::string_view{});
        chat.UseServerCompletion(live && live->IsJava());
        if (live && live->IsJava())
            if (auto completion = live->javaScreens.TakeCompletion())
                chat.ApplyServerCompletion(completion->first, std::move(completion->second));
        if (live)
            for (auto& line : live->TakeChat())
                if (line.deleted || !modHost.FilterIncomingChat(line.text)) {
                    if (line.actions.empty() && line.signature.empty())
                        chat.AddMessage(line.text, hudAnim.ticks);
                    else
                        chat.AddRichMessage(std::move(line), hudAnim.ticks);
                }
        modHost.MergePluginCommands(live);
        if (live) {
            if (chat.IsOpen() && Clock::now() - playersAt > std::chrono::seconds(1)) {
                playersAt = Clock::now();
                chat.SetPlayers(live->ServerUi().PlayerNames());
            }
        }
        if ((live || preview) && !replayCtl.Playing()) {
            if (!chat.IsOpen()) {
                if (inputManager.Pressed(Action::Chat) || inputManager.Pressed(Action::Command)) {
                    // Refresh before opening: no stale names from a previous server or one-frame delay.
                    std::vector<std::string> names;
                    if (live)
                        names = live->ServerUi().PlayerNames();
                    chat.SetPlayers(std::move(names));
                    playersAt = Clock::now();
                    chat.Open(inputManager.Pressed(Action::Chat) ? "" : "/", detail::MsNow());
                    chatOpenedAt = Clock::now();
                    input.SetTextMode(true);
                }
            } else {
                auto typed = inputManager.TakeTyped();
                if (Clock::now() - chatOpenedAt < std::chrono::milliseconds(150))
                    typed.erase(std::remove_if(typed.begin(), typed.end(),
                                               [](const InputManager::Typed& t) {
                                                   return t.character &&
                                                          (t.key == 't' || t.key == 'T' || t.key == '/');
                                               }),
                                typed.end());
                const ui::ChatLog::Result r = chat.Type(typed, inputManager.Scroll());
                if (live && !r.completion.empty())
                    live->javaScreens.RequestCompletion(r.completion);
                if (r.send && modHost.InterceptOutgoing(live, r.text)) {
                } else if (r.send) {
                    if (live && r.text[0] == '/')
                        live->SendCommand(r.text.substr(1));
                    else if (live)
                        live->SendChat(r.text);
                    else
                        chat.AddMessage(
                            i18n::Tr("chat.type.text", {i18n::Tr("perlin.chat.preview_player"), r.text}),
                            hudAnim.ticks);
                }
                if (r.close) {
                    chat.Close();
                    input.SetTextMode(false);
                }
            }
        } else if (chat.IsOpen()) {
            chat.Close();
            input.SetTextMode(false);
        }
    }

}
