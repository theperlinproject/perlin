#include "client/ui/HoverItems.hpp"
#include "client/application/ClientApplication.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/camera/CameraEffects.hpp"
#include "client/systems/diagnostics/Benchmark.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/systems/diagnostics/MemoryTrim.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/input/TouchControls.hpp"
#include "client/systems/actor/EntityMotion.hpp"
#include "client/systems/player/DamageEffect.hpp"
#include "client/systems/player/InteractionRules.hpp"
#include "client/systems/player/PlayerFov.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/TextEdit.hpp"
#include "util/Clock.hpp"
#include "util/Env.hpp"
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
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif
#ifdef PERLIN_UWP
#include <windows.h>
#include <roapi.h>
#endif

namespace perlin {
    void ClientApplication::updateSession(FrameContext& f) {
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
        if (replayCtl.Playing())
            f.replayTicks = replayStudio.ActorTicks();

        if (connectsInFlight.load() == 0)
            std::erase_if(retiredSessions, [](const std::unique_ptr<GameSession>& s) {
                if (s->Connection().transferring)
                    return false;
                // Its chunks are freed on another thread.
                s->NetLevel().Clear();
                return true;
            });
        if (GameSession* owned = OwnedSession())
            owned->StartRequestedTransfer();
        live = OwnedSession();
        if (live) {
            const physics::State& viewerState = player.State();
            live->Entities().SetViewer(live->Movement().RuntimeId(),
                                       {viewerState.x, viewerState.y, viewerState.z});
            if (live->Rules().solidActors)
                // Only Riptide consumes mob boxes. An item release later in
                // this frame can start the spin before the next snapshot.
                live->Entities().SnapshotCollision(frameLocals.collisionActors,
                                                   player.NeedsMobBoxes() ||
                                                       interaction.ItemInUse() != nullptr);
            else
                frameLocals.collisionActors.clear();
        } else {
            frameLocals.collisionActors.clear();
            if (frameLocals.collisionActors.capacity() > 512)
                std::vector<entity::CollisionActor>().swap(frameLocals.collisionActors);
            previewEntities.Snapshot(frameEntities, workers.get());
            if (loop->preview)
                previewScene.fillItems(player.Equipped());
        }
        modHost.PumpMods(live, live ? &live->NetLevel() : previewLevel.get(), hud.get(), dt);
        if (!live)
            return;
        live->Update();
        live->RequestChunks(256);
        player.ReadEquipment(*live);
        const auto snapshotEntities = [&] {
            live->Entities().Snapshot(frameEntities, workers.get());
            if (live->Rules().hidesSpectators && !live->Spectator())
                std::erase_if(frameEntities, [](const entity::Entity& e) {
                    return e.spectator;
                });
        };
        if (f.localPaused) {
            // Drain network/terrain updates without advancing player physics.
            snapshotEntities();
            return;
        }
        updateRiding(*live, frameLocals.collisionActors);
        player.SetToggleModes(options.sprintMode == "toggle", options.sneakMode == "toggle");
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
                          live->Rules().catchesUpLongFrames ? f.javaSimulationDt : dt, [&] {
                              interaction.TickHeldAttack(*live);
                          });
        }

        snapshotEntities();
    }

    void ClientApplication::updateRiding(GameSession& live,
                                         const std::vector<entity::CollisionActor>& frameEntities) {
        const int64_t rideUid = live.Movement().RidingUid();
        std::vector<physics::Box> solid;
        entity::Entity& seatVehicle = frameLocals.seatVehicle;
        bool seated = false;
        bool lockView = false;
        if (rideUid != 0 && live.Entities().FindUnique(rideUid, seatVehicle)) {
            glm::dvec3 seat;
            if (options.bedrockAnimations && live.Rules().bedrockPoses) {
                if (const auto offset = live.Movement().ownSeatOffset) {
                    seat = entity::motion::BedrockPlayerSeat(seatVehicle.pos, seatVehicle.yaw, *offset);
                } else {
                    const auto& feet = player.State();
                    seat = {feet.x, feet.y, feet.z};
                }
                const auto rotation = live.Movement().ownRiderRotation;
                lockView = rotation.locked.value_or(false) && !replayCtl.Playing();
                if (lockView) {
                    const auto& lastSeat = frameLocals.lastSeat;
                    const float turn = frameLocals.rideViewLocked && lastSeat.uniqueId == rideUid
                                           ? math::WrapDegrees(seatVehicle.yaw - lastSeat.yaw)
                                           : 0.0f;
                    camera.yaw = rotation.ViewYaw(seatVehicle.yaw, camera.yaw - 90.0f, turn) + 90.0f;
                }
            } else {
                seat = entityRenderer.SeatPosition(seatVehicle);
            }
            player.Sit(seat);
            seated = true;
        }
        frameLocals.rideViewLocked = lockView;
        {
            bool& wasSeated = frameLocals.wasSeated;
            entity::Entity& lastSeat = frameLocals.lastSeat;
            if (seated) {
                wasSeated = true;
                std::swap(lastSeat, seatVehicle);
            } else if (wasSeated) {
                wasSeated = false;
                if (lastSeat.type == "minecraft:cushion")
                    player.ModTeleport(lastSeat.pos.x, lastSeat.pos.y + 0.26, lastSeat.pos.z, false);
            }
        }
        if (!seated)
            player.StandUp();
        const double feetY = player.State().y;
        auto& mobs = frameLocals.mobScratch;
        mobs.clear();
        const auto localId = live.Movement().RuntimeId();
        for (const entity::CollisionActor& e : frameEntities) {
            if (e.runtimeId == localId || (seated && e.uniqueId == rideUid))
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
        player.SwapMobBoxes(mobs);
    }

    void ClientApplication::applyRendererSwitch() {

        if (options.renderer == notifiedRenderer || pause.optionsUi.drag >= 0)
            return;
        notifiedRenderer = options.renderer;
        options.Save();
        if (options.renderer == runningRenderer)
            chat.AddMessage("Renderer change cancelled", hudAnim.ticks);
        else
            chat.AddMessage("Restart the game to use the new renderer", hudAnim.ticks);
    }

    void ClientApplication::updateViewSettings(FrameContext& f) {
        auto& live = f.live;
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
        const bool serverCamera = live && !replayStudio.UsesEditorCamera();
        camera.fov = options.fov;
        if (!serverCamera || live->Camera().GameplayAffectsFov())
            camera.fov *= movementFov * fluidFov;
        if (serverCamera)
            camera.fov = live->Camera().Fov(camera.fov);
        if (const char* g = PERLIN_ENV("PERLIN_GLASS"))
            options.glass = g;
        applyRendererSwitch();
        // Allocator trimming can serialize allocations across threads, even
        // from a worker. Leave it to menus and the existing minimize path.
        if (!live && !preview && !replayStudio.Exporting()) {
            auto& lastTrim = frameLocals.lastTrim;
            const auto nowTrim = std::chrono::steady_clock::now();
            if (nowTrim - lastTrim > std::chrono::seconds(45)) {
                lastTrim = nowTrim;
                tasks.Run([] {
                    TrimMemory(false);
                });
            }
        }
        levelRenderer->SetBetterGrass(options.ActiveBetterGrass() ? 1 : 0);
        levelRenderer->SetGlassMode(options.glass == "connected"        ? 1
                                    : options.glass == "connectedClear" ? 2
                                    : options.glass == "clear"          ? 3
                                                                        : 0);
#ifdef PERLIN_SINGLEPLAYER
        const bool localTerrain =
            live && options.HorizonRadius() && live->World().DimensionId() == 0 && !replayCtl.Playing();
        levelRenderer->SetTerrainSeed(localTerrain ? singleplayerServer.TerrainSeed() : std::nullopt);
#endif
        const int requested = levelRenderer->RequestedDistance();
        if (live && live->Loading().RequestedRadius() != requested) {
            live->Loading().SetChunkRadius(requested);
            live->Loading().maxViewDistance = std::max(32, requested);
            live->RequestChunkRadiusNow();
        }
        levelRenderer->SetServerRadius(live ? live->Loading().GrantedRadius() : 0);
        levelRenderer->ReloadAssetsIfNeeded(session || loop->previewLevel || preview);
        packManager.PollJavaPack(live);
        packManager.PollJavaServerPack(live);
        ui::McFont::SetJavaMetrics(live && live->Rules().hud == ui::HudStyle::Java);
    }

    void ClientApplication::updateChat(FrameContext& f) {
        auto& live = f.live;
        auto& preview = loop->preview;
        chat.SetLocalPlayer(live ? std::string_view(live->Connection().playerName) : std::string_view{});
        chat.UseServerCompletion(live && live->Rules().serverCompletion);
        if (live)
            if (auto completion = live->TakeCompletion())
                chat.ApplyServerCompletion(completion->first, std::move(completion->second));
        if (live)
            for (auto& line : live->Events().TakeChat())
                if (line.deleted || !modHost.FilterIncomingChat(line.text)) {
                    if (line.actions.empty() && line.signature.empty())
                        chat.AddMessage(line.text, hudAnim.ticks);
                    else {
                        ui::DescribeHoveredItems(line, debugOverlay.state.advancedTooltips);
                        chat.AddRichMessage(std::move(line), hudAnim.ticks);
                    }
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
                    input.SetTextMode(true);
                }
            } else {
                // The opening key was polled before text mode was enabled.
                const ui::ChatLog::Result r = chat.Type(inputManager.TakeTyped(), inputManager.Scroll());
                if (live && !r.completion.empty())
                    live->RequestCompletion(r.completion);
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
