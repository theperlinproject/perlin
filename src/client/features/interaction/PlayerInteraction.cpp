#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/player/BlockDestroy.hpp"
#include "world/movement/java/1.8.9/Mining.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/player/AmmoRules.hpp"
#include "client/systems/player/OffhandRules.hpp"
#include "client/systems/player/InteractionRules.hpp"
#include "util/Clock.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::interaction {

    Player::Player(Deps d)
        : options(d.options), blockPalette(d.blockPalette), serverBlocks(d.serverBlocks), input(d.input),
          inputManager(d.inputManager), camera(d.camera), player(d.player), hudState(d.hudState),
          entityRenderer(d.entityRenderer), handRenderer(d.handRenderer), sounds(d.sounds),
          audioDirector(d.audioDirector), particles(d.particles), levelRenderer(d.levelRenderer),
          weather(d.weather), rainLevel(d.rainLevel), previousRainLevel(d.previousRainLevel),
          previewSlot(d.previewSlot), replayPlaying(std::move(d.replayPlaying)),
          dispatchModInteract(std::move(d.dispatchModInteract)),
          vibrateBlockBroken(std::move(d.vibrateBlockBroken)) {}

    void Player::UpdateHotbar(FrameContext& f) {
        auto& live = f.live;
        int newSlot = -1;
        for (int i = 0; i < 9; i++)
            if (inputManager.Pressed(static_cast<Action>(static_cast<int>(Action::Hotbar1) + i)))
                newSlot = i;
        static constexpr int kSpectatorSpeeds[5] = {1, 2, 5, 10, 20};
        // Java spectators never change InventoryPlayer.currentItem: number keys belong to the
        // spectator menu and the wheel changes the local fly speed by 0.005 per event.
        if (live && live->IsJava() && live->GameType() == 6) {
            if (newSlot >= 0)
                live->javaScreens
                    .OpenSpectatorMenu(); // GuiSpectator.onHotbarSelected opens the SpectatorMenu
            if (!inputManager.IsDown(Action::Zoom)) {
                scrollAccum += inputManager.Scroll();
                while (scrollAccum >= 1.0f || scrollAccum <= -1.0f) {
                    const int step = scrollAccum > 0.0f ? 1 : -1;
                    scrollAccum -= static_cast<float>(step);
                    live->javaPlayer.AdjustFlySpeed(static_cast<float>(step) * 0.005f);
                }
            }
            return;
        }
        const bool wheelFliesFaster = live && !live->IsJava() && hudState.mode == ui::GameMode::Spectator;
        if (!wheelFliesFaster)
            spectatorSpeed = 0;
        // A fractional notch collected in one mode must not leak into another.
        if (previousWheelHotbar != options.mouseWheelHotbar || previousSpectatorWheel != wheelFliesFaster) {
            scrollAccum = 0.0f;
            previousWheelHotbar = options.mouseWheelHotbar;
            previousSpectatorWheel = wheelFliesFaster;
        }
        if (!inputManager.IsDown(Action::Zoom)) {
            scrollAccum += wheelFliesFaster ? inputManager.Scroll() : inputManager.HotbarScroll();
            while (scrollAccum >= 1.0f || scrollAccum <= -1.0f) {
                const int step = scrollAccum > 0.0f ? 1 : -1;
                scrollAccum -= static_cast<float>(step);
                if (wheelFliesFaster) {
                    const int next = std::clamp(spectatorSpeed + step, 0, 4);
                    if (next != spectatorSpeed) {
                        spectatorSpeed = next;
                        live->SendCommand("flyspeed " + std::to_string(kSpectatorSpeeds[next]));
                    }
                    continue;
                }
                const int from = newSlot >= 0 ? newSlot : hudState.selectedSlot;
                newSlot = ((from - step) % 9 + 9) % 9;
            }
        }
        if (newSlot >= 0 && newSlot != hudState.selectedSlot) {
            // A selection change cancels ItemInUse; it is not a manual release
            // of a charged weapon and must not trigger a Riptide launch.
            StopHeldItemUse();
            hudState.selectedSlot = newSlot;
            if (live)
                live->Inventory().SelectHotbarSlot(newSlot);
            else
                previewSlot = newSlot;
        }
    }

    void Player::UpdateTechnicalBlocks(const ui::HudItem& held, bool creative, GameSession* live) {
        int technical = 0;
        if (creative && !held.Empty()) {
            const std::string heldShort =
                held.name.starts_with("minecraft:") ? held.name.substr(10) : held.name;
            if (heldShort == "barrier")
                technical = BlockLibrary::kBarrier;
            else if (heldShort.starts_with("light_block"))
                technical = BlockLibrary::kLightBlock;
            else if (heldShort == "structure_void")
                technical = BlockLibrary::kStructureVoid;
        }
        if (technical != levelRenderer->Blocks().TechnicalVisible()) {
            levelRenderer->Blocks().SetTechnicalVisible(technical);
            MesherInvalidateCaches();
            if (live)
                live->NetLevel().MarkAllDirty();
        }
    }

    glm::dvec3 Player::AimDirection(const FrameContext& f) const {
        glm::dvec3 forward(targeting::ViewVector(camera.yaw, camera.pitch));
        if (f.live && f.live->IsJava()) {
            using namespace physics::java189;
            const float yaw = -(camera.yaw - 90.0f) * .017453292f - 3.1415927f;
            const float pitch = camera.pitch * .017453292f;
            const float cp = -JavaCos(pitch);
            forward = {JavaSin(yaw) * cp, JavaSin(pitch), JavaCos(yaw) * cp};
        }
        float nx = 0.5f, ny = 0.5f;
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count();
        if (f.width <= 0 || f.height <= 0 || !input.TouchAim(now, nx, ny))
            return forward;
        const double len = glm::length(forward);
        if (len < 1e-9)
            return forward;
        forward /= len;
        glm::dvec3 right = glm::cross(forward, glm::dvec3(0.0, 1.0, 0.0));
        if (glm::length(right) < 1e-6) {
            const double yaw = glm::radians(static_cast<double>(camera.yaw));
            right = glm::dvec3(-std::cos(yaw), 0.0, -std::sin(yaw));
        }
        right = glm::normalize(right);
        const glm::dvec3 up = glm::cross(right, forward);
        const double th = std::tan(glm::radians(static_cast<double>(camera.fov)) * 0.5);
        const double aspect = static_cast<double>(f.width) / static_cast<double>(f.height);
        const double sx = (static_cast<double>(nx) * 2.0 - 1.0) * th * aspect;
        const double sy = (1.0 - static_cast<double>(ny) * 2.0) * th;
        return glm::normalize(forward + right * sx + up * sy);
    }

    void Player::ApplyTouchActions() {
        const auto now = std::chrono::steady_clock::now();
        if (input.TakeTouchTaps() > 0) {
            const Action a = aimHit.kind == AimHit::Kind::Entity ? Action::Attack : Action::Use;
            inputManager.Inject(a);
            inputManager.Hold(a, now + std::chrono::milliseconds(60));
        }
        if (input.TouchHold()) {
            if (touchHoldAction == Action::Count) {
                touchHoldAction = aimHit.kind == AimHit::Kind::None ? Action::Use : Action::Attack;
                inputManager.Inject(touchHoldAction);
            }
            inputManager.Hold(touchHoldAction, now + std::chrono::milliseconds(120));
        } else {
            touchHoldAction = Action::Count;
        }
    }

    void Player::UpdateAim(FrameContext& f, bool spectator, bool creative) {
        auto& live = f.live;
        auto& previewLevel = *view.previewLevel;
        auto& frameEntities = *view.entities;
        aimHit = AimHit{};
        float touchX = 0.5f, touchY = 0.5f;
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count();
        const bool touchAim = input.TouchAim(nowMs, touchX, touchY);
        if (input.TouchInteract() && !touchAim)
            return;
        if ((live || previewLevel) && (!spectator || (live && live->IsJava())) && levelRenderer) {
            const int64_t selfUid = live ? live->Movement().SelfUid() : 0;
            const auto ridesSelf = [&](const entity::Entity& e) {
                int64_t vehicle = e.vehicleUid;
                for (int depth = 0; vehicle != 0 && depth < 8; depth++) {
                    if (vehicle == selfUid || (live && vehicle == live->Movement().RidingUid()))
                        return true;
                    const auto it = std::ranges::find_if(frameEntities, [&](const entity::Entity& o) {
                        return o.uniqueId == vehicle;
                    });
                    if (it == frameEntities.end())
                        return false;
                    vehicle = it->vehicleUid;
                }
                return false;
            };
            std::vector<entity::Entity> unridden;
            const bool anyRider = selfUid != 0 && std::ranges::any_of(frameEntities, ridesSelf);
            if (anyRider)
                for (const entity::Entity& e : frameEntities)
                    if (!ridesSelf(e))
                        unridden.push_back(e);
            const std::vector<entity::Entity>& aimEntities = anyRider ? unridden : frameEntities;
            const bool java = live && live->IsJava();
            const auto& aimedItem = hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
            const bool bedrockSpear = !java && aimedItem.name.ends_with("_spear");
            double entityReach = EntityPickRange(creative);
            if (java)
                entityReach = physics::java189::EntityReach(creative);
            else if (bedrockSpear && !creative)
                entityReach = 4.5;
            const glm::dvec3 eye = live ? player.AimEye() : glm::dvec3(camera.x, camera.y, camera.z);
            aimHit = Raycast(
                live ? live->NetLevel() : *previewLevel, &levelRenderer->Blocks(), aimEntities,
                [&](const entity::Entity& e) {
                    const auto hb = entityRenderer.HitBox(e);
                    return glm::vec2(hb.first, hb.second);
                },
                eye, AimDirection(f),
                java ? physics::java189::BlockReach(creative)
                     : PickRange(creative, static_cast<int>(input.ActiveDevice())),
                entityReach, FluidAimFor(aimedItem.name), java, live && !java ? player.PartialTick() : 1.0,
                // 1.9+ removed the 0.1 hitbox margin; keeping it gave 1.12.2/1.20.1 extra reach.
                java && live->IsJavaModernCombat() ? 0.0 : 0.1);

            const glm::dvec3 look(targeting::ViewVector(camera.yaw, camera.pitch));
            if (!java && aimHit.kind == AimHit::Kind::None && look.y < -0.7 && !touchAim) {
                const std::vector<entity::Entity> noEntities;
                AimHit below = Raycast(
                    live ? live->NetLevel() : *previewLevel, &levelRenderer->Blocks(), noEntities,
                    [](const entity::Entity&) {
                        return glm::vec2(0.0f);
                    },
                    eye, glm::dvec3(0.0, -1.0, 0.0), 2.0, 0.0);
                if (below.kind == AimHit::Kind::Block) {
                    below.face = std::fabs(look.x) > std::fabs(look.z) ? (look.x < 0.0 ? 4 : 5)
                                                                       : (look.z < 0.0 ? 2 : 3);
                    below.buildAssist = true;
                    aimHit = below;
                }
            }
        }
        if (PERLIN_ENV("PERLIN_AIM_DEBUG"))
            Log("aim", "kind {} block {},{},{} face {} dist {}", static_cast<int>(aimHit.kind), aimHit.bx,
                aimHit.by, aimHit.bz, aimHit.face, aimHit.distance);
    }

    namespace {

        std::string BlockNameAt(GameSession& live, BlockPalette& palette, int x, int y, int z) {
            bool loaded = false;
            const uint16_t id = live.NetLevel().GetBlock(x, y, z, loaded);
            return loaded ? palette.Name(id) : std::string();
        }

        bool MayStartBreaking(GameSession& live, const ui::HudItem& held, const std::string& blockName) {
            if (live.Spectator() || !live.Player().MayMine())
                return false;
            const int type = live.GameType() == 5 ? live.World().Settings().worldGameMode : live.GameType();
            if (type == 2) {
                const std::string bare =
                    blockName.starts_with("minecraft:") ? blockName.substr(10) : blockName;
                const bool listed = std::ranges::any_of(held.canDestroy, [&](std::string n) {
                    if (n.starts_with("minecraft:"))
                        n.erase(0, 10);
                    return n == bare;
                });
                if (held.Empty() || !listed)
                    return false;
            }
            return true;
        }
    }

    void Player::StopBreaking(GameSession* live) {
        if (live && live->IsJava()) {
            mining.breaking = false;
            mining.progress = 0.0f;
            return;
        }
        if (mining.breaking && live) {
            live->Actions().SendBreakAction(1, mining.x, mining.y, mining.z, mining.face);
            live->ClearCrack(mining.x, mining.y, mining.z);
        }
        mining.breaking = false;
        mining.progress = 0.0f;
        localCrack.active = false;
    }

    void Player::SwingHand() {
        handRenderer.Swing(options.hand);
        selfSwing++;
    }

    void Player::DropSelected(GameSession& live, bool wholeStack) {
        if (!live.Actions().DropSelected(wholeStack ? 0 : 1) || live.IsJava())
            return;
        SwingHand();
        live.Actions().SendSwingArm("dropitem");
    }

    bool Player::ExtinguishTargetFire(GameSession& live, int x, int y, int z, int face) {
        static constexpr glm::ivec3 offsets[] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                                 {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
        const auto fire = glm::ivec3{x, y, z} + offsets[face];
        const std::string name = BlockNameAt(live, blockPalette, fire.x, fire.y, fire.z);
        if (name != "minecraft:fire" && name != "minecraft:soul_fire")
            return false;
        live.Actions().SendBreakAction(0, x, y, z, face);
        live.Actions().SendBreakAction(1, x, y, z, face);
        live.NetLevel().SetBlock(fire.x, fire.y, fire.z, 0);
        sounds.PlayBlockEvent(name, "break", glm::dvec3(fire) + 0.5);
        vibrateBlockBroken();
        return true;
    }

    bool Player::TrackCreativeHold(GameSession& live, const ui::HudItem& held) {
        const uint64_t world = live.World().Serial();
        const uint64_t teleport = player.TeleportSerial();
        const int dimension = live.World().DimensionId();
        if (creativeBreakSession != &live || creativeBreakWorld != world ||
            creativeBreakTeleport != teleport || creativeBreakDimension != dimension) {
            heldDestroy.Reset();
            creativeBreakSession = &live;
            creativeBreakWorld = world;
            creativeBreakTeleport = teleport;
            creativeBreakDimension = dimension;
        }
        return live.Player().MayMine() && !live.Spectator() && !live.World().DimensionChanging() &&
               !live.World().Adventure().immutableWorld && !held.name.ends_with("_sword");
    }

    bool Player::BreakCreativeTarget(GameSession& live, helddestroy::Target target) {
        const int x = target.cell.x, y = target.cell.y, z = target.cell.z;
        const int face = target.face;
        bool loaded = false;
        const uint16_t id = live.NetLevel().GetBlock(x, y, z, loaded);
        if (!loaded || id == 0)
            return false;
        if (dispatchModInteract(abi::InteractKind::StartBreak, x, y, z, face, 0))
            return false;
        if (ExtinguishTargetFire(live, x, y, z, face))
            return true;
        live.Actions().SendBreakAction(0, x, y, z, face);
        if (live.ServerAuthoritativeBlockBreaking()) {
            live.Actions().SendBreakAction(27, x, y, z, face);
            live.Actions().SendBreakAction(26, x, y, z, face);
        } else {
            live.Actions().SendBreakAction(2, x, y, z, face);
        }
        FinishBlockBreak(live, x, y, z, blockPalette.Name(id));
        SwingHand();
        if (mining.swingClock > 0.3) {
            mining.swingClock = 0;
            live.Actions().SendSwingArm("mine");
        }
        return true;
    }

    void Player::TickCreativeBreaking(GameSession& live) {
        if (live.IsJava()) {
            heldDestroy.Reset();
            TickJavaInput(live);
            return;
        }
        const auto& held = hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        if (live.GameType() != 1 || !input.Captured() || input.TextMode() || replayPlaying() ||
            !inputManager.IsDown(Action::Attack) || inputManager.Pressed(Action::Attack) ||
            !TrackCreativeHold(live, held)) {
            heldDestroy.Reset();
            return;
        }
        if (heldDestroy.Tick(player.TickCount() + 1, [&](helddestroy::Target target) {
                return BreakCreativeTarget(live, target);
            }))
            live.EndBlockActionTick();
    }

    void Player::FinishBlockBreak(GameSession& live, int x, int y, int z, const std::string& blockName) {
        if (!blockName.empty())
            sounds.PlayBlockEvent(blockName, "break", glm::dvec3(x + 0.5, y + 0.5, z + 0.5));
        vibrateBlockBroken();
        {
            bool loadedHere = false;
            const uint16_t oldId = live.NetLevel().GetBlock(x, y, z, loadedHere);
            if (loadedHere && oldId != 0)
                particles.Destroy(x, y, z, oldId);
            lastLocalBreak = {x, y, z, std::chrono::steady_clock::now()};
        }
        if (live.IsJava()) {
            live.javaWorld.PredictBreak(x, y, z);
            return; // Java server supplies changes to dependent blocks.
        }
        live.NetLevel().SetBlock(x, y, z, 0);
        std::vector<std::pair<int, uint16_t>> clearedAbove;
        for (int up = 1; up <= 4; up++) {
            bool aboveLoaded = false;
            const uint16_t aboveId = live.NetLevel().GetBlock(x, y + up, z, aboveLoaded);
            const std::string aboveName = aboveLoaded ? blockPalette.Name(aboveId) : std::string();
            if (aboveName.empty() || !destroy::NeedsSupportBelow(aboveName))
                break;
            live.NetLevel().SetBlock(x, y + up, z, 0);
            clearedAbove.emplace_back(y + up, aboveId);
            if (up == 1 && !destroy::BreaksWholeStack(aboveName))
                break;
        }
        if (!clearedAbove.empty())
            live.NoteBrokenSupport(x, y, z, std::move(clearedAbove));
    }

    void Player::UpdateBlockBreaking(FrameContext& f, const ui::HudItem& held, bool creative) {
        auto& live = f.live;
        const glm::vec3 eye = live ? glm::vec3(player.AimEye()) : glm::vec3(camera.x, camera.y, camera.z);
        const float eyeF[3] = {eye.x, eye.y, eye.z};
        bool& breaking = mining.breaking;
        int& bkx = mining.x;
        int& bky = mining.y;
        int& bkz = mining.z;
        int& bkFace = mining.face;
        float& breakProgress = mining.progress;
        int& breakDelayTicks = mining.delayTicks;
        int& hitTicks = mining.hitTicks;
        double& breakClock = mining.breakClock;
        double& swingClock = mining.swingClock;
        const bool spear = !held.Empty() && held.name.ends_with("_spear");
        const bool spearJab = spear;
        const bool attackHeld = inputManager.IsDown(Action::Attack) && !spear;
        const bool attackPressed = inputManager.Pressed(Action::Attack);
        const bool spearJabReady = !spearJab || (!usingItem && !handRenderer.SpearJabActive());
        if (attackPressed && (!spearJab || spearJabReady)) {
            const bool offAttack =
                offhand::AttackOffhand(held, hudState.offhand, live && live->BedrockOffhandParity()) &&
                aimHit.kind != AimHit::Kind::Block;
            if (offAttack)
                handRenderer.SwingOffhand();
            else {
                handRenderer.Attack(options.hand, hudState.Survival());
                if (spearJab)
                    handRenderer.SpearJab(held.name);
            }
            selfSwing++;
            swingClock = 0;
            if (live)
                live->SetAttackOffhand(offAttack);
            if (live) {
                if (!spearJab)
                    live->Actions().SendSwingArm(aimHit.kind != AimHit::Kind::Block ? "attack" : "mine");
                if (aimHit.kind == AimHit::Kind::None && !spearJab)
                    live->QueueInputFlag(InputFlag::MissedSwing);
                entity::Entity attacked;
                const bool mobBlocked = aimHit.kind == AimHit::Kind::Entity &&
                                        live->World().Adventure().noPvm &&
                                        live->Entities().Find(aimHit.entity, attacked) && !attacked.isPlayer;
                const bool modIntercepted =
                    aimHit.kind == AimHit::Kind::Entity && !mobBlocked &&
                    dispatchModInteract(abi::InteractKind::Attack, 0, 0, 0, 0, aimHit.entity);
                if (spearJab && !mobBlocked && !modIntercepted) {
                    const double missDistance = PickRange(creative, static_cast<int>(input.ActiveDevice()));
                    glm::dvec3 point = aimHit.kind == AimHit::Kind::None
                                           ? glm::dvec3(eye) + AimDirection(f) * missDistance
                                           : aimHit.point;
                    const float click[3] = {static_cast<float>(point.x), static_cast<float>(point.y),
                                            static_cast<float>(point.z)};
                    if (live->IsJava()) {
                        if (aimHit.kind == AimHit::Kind::Entity)
                            live->Actions().SendAttackEntity(aimHit.entity, eyeF, click);
                        live->Actions().SendSwingArm("attack");
                    } else {
                        const glm::dvec3 direction = AimDirection(f);
                        const float directionF[3] = {static_cast<float>(direction.x),
                                                     static_cast<float>(direction.y),
                                                     static_cast<float>(direction.z)};
                        live->Actions().SendSpearAttack(eyeF, directionF);
                        if (!live->ItemAttackOnCooldown(held.name))
                            live->Actions().SendSwingArm("attack");
                    }
                } else if (aimHit.kind == AimHit::Kind::Entity && !mobBlocked && !modIntercepted) {
                    const float click[3] = {static_cast<float>(aimHit.point.x),
                                            static_cast<float>(aimHit.point.y),
                                            static_cast<float>(aimHit.point.z)};
                    live->Actions().SendAttackEntity(aimHit.entity, eyeF, click);
                }
                live->SetAttackOffhand(false);
            }
        }
        if (creative) {
            StopBreaking(live);
            breakDelayTicks = 0;
            if (spearJab) {
                heldDestroy.Reset();
                return;
            }
            if (!live || !(attackHeld || attackPressed) || !TrackCreativeHold(*live, held)) {
                heldDestroy.Reset();
                return;
            }
            std::optional<helddestroy::Target> target;
            if (aimHit.kind == AimHit::Kind::Block)
                target = helddestroy::Target{{aimHit.bx, aimHit.by, aimHit.bz}, aimHit.face};
            if (attackPressed) {
                heldDestroy.Reset();
                if (target && BreakCreativeTarget(*live, *target)) {
                    heldDestroy.BrokeOnPress(player.TickCount(), player.TravelDistance());
                    live->EndBlockActionTick();
                }
            } else {
                heldDestroy.Sample(target, player.TravelDistance(), player.TraveledLastTick());
            }
            return;
        }
        heldDestroy.Reset();
        if (spear) {
            StopBreaking(live);
            breakDelayTicks = 0;
            breakClock = 0.0;
            localCrack.active = false;
            return;
        }
        constexpr double tickSeconds = 0.05;
        if (!attackHeld)
            breakDelayTicks = 0;
        while (breakDelayTicks > 0 && breakClock >= tickSeconds) {
            breakClock -= tickSeconds;
            --breakDelayTicks;
        }
        if (live && attackHeld && !live->World().Adventure().immutableWorld &&
            aimHit.kind == AimHit::Kind::Block) {
            const bool newTarget = !breaking || aimHit.bx != bkx || aimHit.by != bky || aimHit.bz != bkz;
            if (newTarget && breakDelayTicks > 0 && !breaking) {
            } else if (newTarget && dispatchModInteract(abi::InteractKind::StartBreak, aimHit.bx, aimHit.by,
                                                        aimHit.bz, aimHit.face, 0)) {
            } else if (newTarget) {
                StopBreaking(live);
                if (ExtinguishTargetFire(*live, aimHit.bx, aimHit.by, aimHit.bz, aimHit.face)) {
                    live->EndBlockActionTick();
                    breakClock = 0.0;
                    breakDelayTicks = 5;
                } else {
                    const std::string targetName =
                        BlockNameAt(*live, blockPalette, aimHit.bx, aimHit.by, aimHit.bz);
                    const auto customHardness = serverBlocks.MiningHardness(targetName);
                    if (MayStartBreaking(*live, held, targetName) &&
                        destroy::Lookup(targetName, customHardness).hardness >= 0.0f) {
                        bkx = aimHit.bx;
                        bky = aimHit.by;
                        bkz = aimHit.bz;
                        bkFace = aimHit.face;
                        breaking = true;
                        breakProgress = 0.0f;
                        breakClock = customHardness == 0.0f ? tickSeconds : std::min(breakClock, tickSeconds);
                        hitTicks = 0;
                        live->Actions().SendBreakAction(0, bkx, bky, bkz, bkFace);
                    }
                }
            }
            if (breaking) {
                bool present = false;
                const uint16_t cur = live->NetLevel().GetBlock(bkx, bky, bkz, present);
                if (present && cur == 0)
                    StopBreaking(live);
            }
            while (breaking && breakClock >= tickSeconds) {
                breakClock -= tickSeconds;
                SwingHand();
                bool loaded = false;
                const uint16_t id = live->NetLevel().GetBlock(bkx, bky, bkz, loaded);
                const std::string blockName = loaded ? blockPalette.Name(id) : std::string();
                const auto customHardness = serverBlocks.MiningHardness(blockName);
                float step = 0.0f;
                if (!blockName.empty() && blockName != "minecraft:air") {
                    destroy::Conditions c;
                    c.heldItem = held.Empty() ? std::string() : held.name;
                    c.onGround = player.State().onGround;
                    c.inWater = hudState.inWater;
                    constexpr int efficiencyEnchantment = 15;
                    for (const auto& [id, level] : held.enchants)
                        if (id == efficiencyEnchantment)
                            c.efficiency = std::max(c.efficiency, level);
                    for (const auto& fx : live->GetEffects()) {
                        if (fx.id == 3 || fx.id == 26)
                            c.haste = std::max(c.haste, fx.amplifier + 1);
                        else if (fx.id == 4)
                            c.miningFatigue = fx.amplifier + 1;
                    }
                    step = destroy::ProgressPerTick(destroy::Lookup(blockName, customHardness), c);
                }
                if (!live->ServerAuthoritativeBlockBreaking())
                    live->Actions().SendBreakAction(18, bkx, bky, bkz, bkFace);
                else
                    live->Actions().SendBreakAction(27, bkx, bky, bkz, bkFace);
                breakProgress += step;
                {
                    bool loadedHere = false;
                    const uint16_t hitId = live->NetLevel().GetBlock(bkx, bky, bkz, loadedHere);
                    if (loadedHere && hitId != 0)
                        particles.Crack(bkx, bky, bkz, bkFace, hitId);
                }
                if (++hitTicks % 4 == 0 && !blockName.empty())
                    sounds.PlayBlockEvent(blockName, "hit", glm::dvec3(bkx + 0.5, bky + 0.5, bkz + 0.5));
                if (breakProgress >= 0.99999f) {
                    live->Actions().SendBreakAction(26, bkx, bky, bkz, bkFace);
                    if (!live->ServerAuthoritativeBlockBreaking())
                        live->Actions().SendBreakAction(2, bkx, bky, bkz, bkFace);
                    FinishBlockBreak(*live, bkx, bky, bkz, blockName);
                    breaking = false;
                    breakProgress = 0.0f;
                    localCrack.active = false;
                    live->ClearCrack(bkx, bky, bkz);
                    SwingHand();
                    // A positive custom hardness cleared in one tick can chain while Attack is held.
                    breakDelayTicks = hitTicks > 1 || customHardness == 0.0f ? 5 : 0;
                } else {
                    localCrack = {breakProgress > 0.0f,
                                  bkx,
                                  bky,
                                  bkz,
                                  std::clamp(static_cast<int>(breakProgress * 10.0f), 0, 9),
                                  std::clamp(breakProgress, 0.0f, 1.0f)};
                }
                live->EndBlockActionTick();
            }
            if (swingClock > 0.3) {
                swingClock = 0;
                live->Actions().SendSwingArm("mine");
            }
        } else if (breaking) {
            StopBreaking(live);
        } else {
            localCrack.active = false;
        }
    }

}
