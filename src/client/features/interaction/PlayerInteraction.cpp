#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/player/BlockDestroy.hpp"
#include "network/Java1201Play.hpp"
#include "world/movement/Java189Mining.hpp"
#include "world/movement/Java189Physics.hpp"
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
    using detail::Clock;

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
                live->JavaSpectatorMenu(); // GuiSpectator.onHotbarSelected opens the SpectatorMenu
            if (!inputManager.IsDown(Action::Zoom)) {
                scrollAccum += inputManager.Scroll();
                while (scrollAccum >= 1.0f || scrollAccum <= -1.0f) {
                    const int step = scrollAccum > 0.0f ? 1 : -1;
                    scrollAccum -= static_cast<float>(step);
                    live->JavaAdjustFlySpeed(static_cast<float>(step) * 0.005f);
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
                live->SelectHotbarSlot(newSlot);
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
            const int64_t selfUid = live ? live->SelfUid() : 0;
            const auto ridesSelf = [&](const entity::Entity& e) {
                int64_t vehicle = e.vehicleUid;
                for (int depth = 0; vehicle != 0 && depth < 8; depth++) {
                    if (vehicle == selfUid || (live && vehicle == live->RidingUid()))
                        return true;
                    const auto it = std::ranges::find_if(
                        frameEntities, [&](const entity::Entity& o) { return o.uniqueId == vehicle; });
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
                java ? physics::java189::EntityReach(creative) : EntityPickRange(creative),
                FluidAimFor(hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)].name), java,
                live && !java ? player.PartialTick() : 1.0);

            const glm::dvec3 look(targeting::ViewVector(camera.yaw, camera.pitch));
            if (!java && aimHit.kind == AimHit::Kind::None && look.y < -0.7 && !touchAim) {
                const std::vector<entity::Entity> noEntities;
                AimHit below = Raycast(
                    live ? live->NetLevel() : *previewLevel, &levelRenderer->Blocks(), noEntities,
                    [](const entity::Entity&) { return glm::vec2(0.0f); }, eye, glm::dvec3(0.0, -1.0, 0.0),
                    2.0, 0.0);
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
            if (live.Spectator() || !live.MayMine())
                return false;
            const int type = live.GameType() == 5 ? live.World().worldGameMode : live.GameType();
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
            return live.IsJava() || destroy::Lookup(blockName).hardness >= 0.0f;
        }
    }

    void Player::StopBreaking(GameSession* live) {
        if (live && live->IsJava()) {
            mining.breaking = false;
            mining.progress = 0.0f;
            return;
        }
        if (mining.breaking && live) {
            live->SendPlayerAuthInputBlockAction(1, mining.x, mining.y, mining.z,
                                                 live->IsJava() ? 0 : mining.face);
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
        if (!live.SendDropSelected(wholeStack ? 0 : 1) || live.IsJava())
            return;
        SwingHand();
        live.SendSwingArm("dropitem");
    }

    bool Player::ExtinguishTargetFire(GameSession& live, int x, int y, int z, int face) {
        static constexpr glm::ivec3 offsets[] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                                 {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
        const auto fire = glm::ivec3{x, y, z} + offsets[face];
        const std::string name = BlockNameAt(live, blockPalette, fire.x, fire.y, fire.z);
        if (name != "minecraft:fire" && name != "minecraft:soul_fire")
            return false;
        live.SendPlayerAuthInputBlockAction(0, x, y, z, face);
        live.SendPlayerAuthInputBlockAction(1, x, y, z, face);
        live.NetLevel().SetBlock(fire.x, fire.y, fire.z, 0);
        sounds.PlayBlockEvent(name, "break", glm::dvec3(fire) + 0.5);
        vibrateBlockBroken();
        return true;
    }

    bool Player::TrackCreativeHold(GameSession& live, const ui::HudItem& held) {
        const uint64_t world = live.WorldSerial();
        const uint64_t teleport = player.TeleportSerial();
        const int dimension = live.DimensionId();
        if (creativeBreakSession != &live || creativeBreakWorld != world ||
            creativeBreakTeleport != teleport || creativeBreakDimension != dimension) {
            heldDestroy.Reset();
            creativeBreakSession = &live;
            creativeBreakWorld = world;
            creativeBreakTeleport = teleport;
            creativeBreakDimension = dimension;
        }
        return live.MayMine() && !live.Spectator() && !live.DimensionChanging() &&
               !live.Adventure().immutableWorld && !held.name.ends_with("_sword");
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
        live.SendPlayerAuthInputBlockAction(0, x, y, z, face);
        if (live.ServerAuthoritativeBlockBreaking()) {
            live.SendPlayerAuthInputBlockAction(27, x, y, z, face);
            live.SendPlayerAuthInputBlockAction(26, x, y, z, face);
        } else {
            live.SendPlayerAuthInputBlockAction(2, x, y, z, face);
        }
        FinishBlockBreak(live, x, y, z, blockPalette.Name(id));
        SwingHand();
        if (mining.swingClock > 0.3) {
            mining.swingClock = 0;
            live.SendSwingArm("mine");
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
        if (heldDestroy.Tick(player.TickCount() + 1,
                             [&](helddestroy::Target target) { return BreakCreativeTarget(live, target); }))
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
            live.PredictJavaBreak(x, y, z);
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
        const bool attackHeld = inputManager.IsDown(Action::Attack);
        const bool attackPressed = inputManager.Pressed(Action::Attack);
        if (attackPressed) {
            const bool offAttack =
                offhand::AttackOffhand(held, hudState.offhand) && aimHit.kind != AimHit::Kind::Block;
            if (offAttack)
                handRenderer.SwingOffhand();
            else
                handRenderer.Attack(options.hand, hudState.Survival());
            selfSwing++;
            swingClock = 0;
            if (live)
                live->SetAttackOffhand(offAttack);
            if (live) {
                live->SendSwingArm(aimHit.kind == AimHit::Kind::Block ? "mine" : "attack");
                if (aimHit.kind == AimHit::Kind::None)
                    live->QueueInputFlag(InputFlag::MissedSwing);
                entity::Entity attacked;
                const bool mobBlocked = live->Adventure().noPvm &&
                                        live->Entities().Find(aimHit.entity, attacked) && !attacked.isPlayer;
                if (aimHit.kind == AimHit::Kind::Entity && !mobBlocked &&
                    !dispatchModInteract(abi::InteractKind::Attack, 0, 0, 0, 0, aimHit.entity)) {

                    const float click[3] = {static_cast<float>(aimHit.point.x),
                                            static_cast<float>(aimHit.point.y),
                                            static_cast<float>(aimHit.point.z)};
                    live->SendAttackEntity(aimHit.entity, eyeF, click);
                }
                live->SetAttackOffhand(false);
            }
        }
        if (creative) {
            StopBreaking(live);
            breakDelayTicks = 0;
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
        constexpr double tickSeconds = 0.05;
        if (!attackHeld)
            breakDelayTicks = 0;
        while (breakDelayTicks > 0 && breakClock >= tickSeconds) {
            breakClock -= tickSeconds;
            --breakDelayTicks;
        }
        if (live && attackHeld && !live->Adventure().immutableWorld && aimHit.kind == AimHit::Kind::Block) {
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
                } else if (const std::string targetName =
                               BlockNameAt(*live, blockPalette, aimHit.bx, aimHit.by, aimHit.bz);
                           !MayStartBreaking(*live, held, targetName)) {

                } else {
                    bkx = aimHit.bx;
                    bky = aimHit.by;
                    bkz = aimHit.bz;
                    bkFace = aimHit.face;
                    breaking = true;
                    breakProgress = 0.0f;
                    breakClock = std::min(breakClock, tickSeconds);
                    hitTicks = 0;
                    live->SendPlayerAuthInputBlockAction(0, bkx, bky, bkz, bkFace);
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
                    step = destroy::ProgressPerTick(destroy::Lookup(blockName), c);
                }
                if (!live->ServerAuthoritativeBlockBreaking())
                    live->SendPlayerAuthInputBlockAction(18, bkx, bky, bkz, bkFace);
                else
                    live->SendPlayerAuthInputBlockAction(27, bkx, bky, bkz, bkFace);
                breakProgress += step;
                {
                    bool loadedHere = false;
                    const uint16_t hitId = live->NetLevel().GetBlock(bkx, bky, bkz, loadedHere);
                    if (loadedHere && hitId != 0)
                        particles.Crack(bkx, bky, bkz, bkFace, hitId);
                }
                if (++hitTicks % 4 == 0 && !blockName.empty())
                    sounds.PlayBlockEvent(blockName, "hit", glm::dvec3(bkx + 0.5, bky + 0.5, bkz + 0.5));
                if (breakProgress >= 1.0f) {
                    live->SendPlayerAuthInputBlockAction(26, bkx, bky, bkz, bkFace);
                    if (!live->ServerAuthoritativeBlockBreaking())
                        live->SendPlayerAuthInputBlockAction(2, bkx, bky, bkz, bkFace);
                    FinishBlockBreak(*live, bkx, bky, bkz, blockName);
                    breaking = false;
                    breakProgress = 0.0f;
                    localCrack.active = false;
                    live->ClearCrack(bkx, bky, bkz);
                    SwingHand();
                    // A Survival break that takes only one tick can chain
                    // directly into the next target while Attack is held.
                    breakDelayTicks = hitTicks > 1 ? 5 : 0;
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
                live->SendSwingArm("mine");
            }
        } else if (breaking) {
            StopBreaking(live);
        } else {
            localCrack.active = false;
        }
    }

    void Player::UpdateBlockUse(FrameContext& f, const ui::HudItem& held, bool creative) {
        auto& live = f.live;
        auto& earlyItemUse = f.earlyItemUse;
        auto& blockedFoodUse = f.blockedFoodUse;
        auto& previewLevel = *view.previewLevel;
        ReconcileHeldItemUse(held);
        const float eyeF[3] = {camera.x, camera.y, camera.z};
        const auto clickOf = [](const AimHit& aim, float out[3]) {
            out[0] = static_cast<float>(aim.point.x - aim.bx);
            out[1] = static_cast<float>(aim.point.y - aim.by);
            out[2] = static_cast<float>(aim.point.z - aim.bz);
        };
        double& useClock = mining.useClock;
        AimHit useAim = aimHit;
        const bool java = live && live->IsJava();
        const bool bedrockBuild = !java && !held.Empty() && held.blockRuntimeId != 0;
        const glm::vec3 buildEye(camera.x, camera.y, camera.z);
        const int64_t buildNow =
            std::chrono::duration_cast<std::chrono::nanoseconds>(detail::Clock::now().time_since_epoch())
                .count();
        const auto aimAt = [&](glm::ivec3 support, int face, glm::dvec3 point) {
            useAim.kind = AimHit::Kind::Block;
            useAim.bx = support.x;
            useAim.by = support.y;
            useAim.bz = support.z;
            useAim.face = face;
            useAim.point = point;
        };
        if (bedrockBuild && inputManager.Pressed(Action::Use))
            heldBuild.Start(player.TickCount(), useAim.kind == AimHit::Kind::Block);
        bool heldRepeat = false;
        if (bedrockBuild && inputManager.IsDown(Action::Use) && !inputManager.Pressed(Action::Use)) {
            heldbuild::Hit hit;
            hit.block = aimHit.kind == AimHit::Kind::Block;
            hit.assist = aimHit.buildAssist;
            hit.target = {{aimHit.bx, aimHit.by, aimHit.bz}, aimHit.face};
            hit.point = aimHit.kind != AimHit::Kind::None && !aimHit.buildAssist
                            ? glm::vec3(aimHit.point)
                            : buildEye + glm::normalize(camera.Direction()) *
                                             static_cast<float>(
                                                 PickRange(creative, static_cast<int>(input.ActiveDevice())));
            const glm::vec3 velocity(static_cast<float>(player.State().vx),
                                     static_cast<float>(player.State().vy),
                                     static_cast<float>(player.State().vz));
            const auto chosen =
                heldBuild.Next(hit, buildEye, velocity, player.TickDisplacement(), player.Sneaking(),
                               buildNow, player.TickCount(), [&](glm::ivec3 p) {
                                   if (!live)
                                       return false;
                                   bool loaded = false;
                                   const uint16_t id = live->NetLevel().GetBlock(p.x, p.y, p.z, loaded);
                                   return blockuse::IsReplaceableCell(loaded, id, blockPalette.Name(id));
                               });
            if (!chosen) {
                useAim.kind = AimHit::Kind::None;
            } else {
                heldRepeat = true;
                if (!hit.block || chosen->support != hit.target.support || chosen->face != hit.target.face)
                    aimAt(chosen->support, chosen->face,
                          hit.block ? glm::dvec3(aimHit.point) : glm::dvec3(chosen->support));
            }
        }
        const bool ammoBlocked = !detail::HasAmmo(hudState, live, held.name);
        // A block or entity handles interaction before the held item's use
        // method. Missing ammunition must not prevent opening a chest.
        const bool useHeld = inputManager.IsDown(Action::Use);
        const bool usePressed = inputManager.Pressed(Action::Use);
        const bool holdsItem = !held.Empty();
        const bool holdsBlock = holdsItem && held.blockRuntimeId != 0;
        const int32_t placeRuntime =
            !holdsBlock ? 0
            : java      ? static_cast<int32_t>(held.blockRuntimeId)
                   : blockPalette.PlacementRuntimeId(held.name, static_cast<int32_t>(held.blockRuntimeId));
        blockuse::Use use = blockuse::Use::Nothing;
        int dest[3] = {0, 0, 0};
        if (useAim.kind == AimHit::Kind::Block && (live || previewLevel)) {
            Level& lv = live ? live->NetLevel() : *previewLevel;
            const auto nameAt = [&](int x, int y, int z) {
                bool loaded = false;
                const uint16_t id = lv.GetBlock(x, y, z, loaded);
                return loaded ? blockPalette.Name(id) : std::string();
            };
            int clicked[3] = {useAim.bx, useAim.by, useAim.bz};
            static const int kOff[6][3] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                           {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
            const int f = std::clamp(useAim.face, 0, 5);
            const blockuse::Result r = blockuse::Classify(
                nameAt(clicked[0], clicked[1], clicked[2]),
                nameAt(clicked[0] + kOff[f][0], clicked[1] + kOff[f][1], clicked[2] + kOff[f][2]), clicked,
                useAim.face, holdsItem, holdsBlock, player.Sneaking());
            use = r.use;
            if (use == blockuse::Use::Place && live && live->Adventure().immutableWorld)
                use = blockuse::Use::Nothing;
            std::copy(r.dest, r.dest + 3, dest);
        }
        if (!inputManager.IsDown(Action::Use))
            heldBuild.Stop();
        const glm::ivec3 destination{dest[0], dest[1], dest[2]};
        const uint64_t useTime = detail::MsNow();
        const bool tooSoon = Clock::now() - lastUseSent < std::chrono::milliseconds(60);
        // Java's rightClickDelayTimer is four game ticks, independent of render FPS.
        const bool repeatReady = java ? player.TickCount() >= javaNextUseTick
                                 : bedrockBuild && use == blockuse::Use::Place ? heldRepeat
                                                                               : useClock >= 0.2 && !tooSoon;
        const bool sameCell =
            !java && !bedrockBuild && destination == lastBuildCell && useTime - lastBuildAt < 200;
        if (use == blockuse::Use::Place && holdsBlock && sameCell && useHeld && !usePressed)
            use = blockuse::Use::Nothing;
        bool intoBody = false;
        if (!java && use == blockuse::Use::Place && holdsBlock) {
            uint16_t placedId = placeRuntime != 0 ? blockPalette.InternRuntime(placeRuntime) : 0;
            if (held.name == "minecraft:ladder")
                if (const uint16_t oriented = blockPalette.LadderFacing(useAim.face))
                    placedId = oriented;
            const auto& placed = LevelCollision::ShapeOf(placedId);
            std::vector<physics::Box> shape(placed.boxes.begin(), placed.boxes.end());
            if (placed.randomOffset) {
                const auto offset = placed.OffsetAt(destination.x, destination.y, destination.z);
                for (auto& box : shape)
                    box = box.Offset(offset.x, offset.y, offset.z);
            }
            if (placedId == 0)
                shape = {physics::Box{0, 0, 0, 1, 1, 1}};
            if (heldbuild::OverlapsBody(destination, shape,
                                        physics::BoundingBox(player.State(), player.Sneaking()))) {
                use = blockuse::Use::Nothing;
                intoBody = true;
            }
        }
        if (!usingItem && (usePressed || (useHeld && repeatReady))) {
            if (java)
                javaNextUseTick = player.TickCount() + 4;
            lastUseSent = Clock::now();
            useClock = 0;
            bool interactedEntity = false;
            if (!earlyItemUse && (usePressed || java) && live && useAim.kind == AimHit::Kind::Entity) {
                entity::Entity target;
                if (live->Entities().Find(useAim.entity, target) &&
                    (java ? !target.spectator : frame::IsInteractable(target.type)) &&
                    !(live->InputLocks() & 128u) &&
                    !dispatchModInteract(abi::InteractKind::InteractEntity, 0, 0, 0, 0, useAim.entity)) {

                    const float click[3] = {static_cast<float>(useAim.point.x),
                                            static_cast<float>(useAim.point.y),
                                            static_cast<float>(useAim.point.z)};
                    if (!java) {
                        SwingHand();
                        live->SendSwingArm("interact");
                    }
                    live->SendInteractEntity(useAim.entity, eyeF, click);
                    interactedEntity = java || frame::InteractionTakesUse(target.type, ui::IsFood(held.name));
                }
            }
            const bool allowed = java || usePressed || (use == blockuse::Use::Place);
            const bool consumableInAir =
                holdsItem && !holdsBlock && use == blockuse::Use::Nothing && ui::IsFood(held.name);
            if (!earlyItemUse && !interactedEntity && useAim.kind == AimHit::Kind::Block && allowed &&
                !consumableInAir && !intoBody &&
                !dispatchModInteract(abi::InteractKind::UseOnBlock, useAim.bx, useAim.by, useAim.bz,
                                     useAim.face, 0)) {
                bool sent = !live;
                if (live) {
                    float click[3];
                    clickOf(useAim, click);
                    sent = live->SendUseItemOnBlock(useAim.bx, useAim.by, useAim.bz, useAim.face, click, eyeF,
                                                    static_cast<int>(use), dest, !usePressed);
                }
                if (use == blockuse::Use::Place && holdsBlock) {
                    lastBuildAt = useTime;
                    lastBuildCell = destination;
                    if (sent && bedrockBuild) {
                        const auto& placedShape = LevelCollision::ShapeOf(
                            placeRuntime != 0 ? blockPalette.InternRuntime(placeRuntime) : 0);
                        heldBuild.Built({{useAim.bx, useAim.by, useAim.bz}, useAim.face}, destination,
                                        heldbuild::IsSnappable(
                                            held.name, std::vector<physics::Box>(placedShape.boxes.begin(),
                                                                                 placedShape.boxes.end())),
                                        false, buildNow, !usePressed);
                    }
                }
                bool overlapsPadded = false;
                if (sent && live && !java && use == blockuse::Use::Place && holdsBlock && !bedrockBuild &&
                    !player.Flying()) {
                    const physics::State& pst = player.State();
                    const double pad = pst.onGround ? 0.0 : 0.6;
                    const double lo = pst.y - pad + std::min(0.0, pst.vy * 2.0);
                    const double hi = pst.y + 1.85 + pad + std::max(0.0, pst.vy * 2.0);
                    overlapsPadded =
                        pst.x + 0.35 + pad * 0.3 > dest[0] && pst.x - 0.35 - pad * 0.3 < dest[0] + 1 &&
                        pst.z + 0.35 + pad * 0.3 > dest[2] && pst.z - 0.35 - pad * 0.3 < dest[2] + 1 &&
                        hi > dest[1] && lo < dest[1] + 1;
                }
                if (sent && !overlapsPadded && use != blockuse::Use::Nothing &&
                    (usePressed || use == blockuse::Use::Place)) {
                    if (offhandUse)
                        handRenderer.SwingOffhand();
                    else
                        handRenderer.Swing(options.hand);
                    selfSwing++;
                    if (live)
                        live->SendSwingArm(use == blockuse::Use::Place ? "build" : "interact");
                }
                if (sent && !overlapsPadded && use == blockuse::Use::Place && holdsBlock) {
                    if (placeRuntime == 0) {
                        // No block state can be predicted; the server's update places it.
                    } else if (live && bedrockBuild) {
                        float click[3];
                        clickOf(useAim, click);
                        live->PredictBridgePlace(dest[0], dest[1], dest[2], placeRuntime, useAim.face, click);
                    } else if (live && !java) {
                        live->PredictPlace(dest[0], dest[1], dest[2], placeRuntime);
                    }
                    sounds.PlayBlockEvent(held.name, "place",
                                          glm::dvec3(dest[0] + 0.5, dest[1] + 0.5, dest[2] + 0.5));
                    audioDirector.NoteLocalPlace(dest[0], dest[1], dest[2], std::chrono::steady_clock::now());
                }
            }
            const bool continueAirUse = useHeld && repeatReady && (java || useConsumed || repeatAirUse);
            if ((usePressed || continueAirUse) && !useRestartBlocked && !earlyItemUse && !blockedFoodUse &&
                live && holdsItem && use == blockuse::Use::Nothing && !interactedEntity && !intoBody &&
                !dispatchModInteract(abi::InteractKind::UseItem, 0, 0, 0, 0, 0)) {
                const bool wet =
                    held.name == "minecraft:trident" && (player.State().inWater || RainingOnPlayer(*live));
                const bool heldUse = !ammoBlocked && live->CanStartUsingHeldItem(wet) &&
                                     ((OffhandExperiment() && held.name == "minecraft:shield") ||
                                      held.name == "minecraft:crossbow" || HeldUseDuration(held, *live) > 0);
                const bool onCooldown = live->HeldItemUseOnCooldown();
                const bool sent = live->SendUseItemInAir(eyeF, heldUse);
                if (sent && !onCooldown && held.name == "minecraft:firework_rocket")
                    player.UseFirework();
                usingItem = sent && heldUse && !onCooldown;
                if (usingItem)
                    BeginHeldItemUse(held, *live);
                if (sent && (held.name == "minecraft:ender_pearl" || held.name == "minecraft:wind_charge")) {
                    const auto inventory = live->GetEquipment();
                    const auto& remaining = offhandUse
                                                ? inventory.offhand
                                                : inventory.hotbar[std::clamp(inventory.selected, 0, 8)];
                    repeatAirUse = !remaining.Empty() && remaining.name == held.name;
                    useItemName = held.name;
                    useItemSlot = hudState.selectedSlot;
                    useItemOffhand = offhandUse;
                }
            }
        }
        if (!useHeld && live)
            live->EndItemUseOn();
        if (usingItem && !useHeld)
            ReleaseHeldItem(live, held, eyeF);

        if (live && inputManager.Pressed(Action::PickBlock)) {
            entity::Entity picked;
            if (aimHit.kind == AimHit::Kind::Block)
                live->SendPickBlock(aimHit.bx, aimHit.by, aimHit.bz);
            else if (aimHit.kind == AimHit::Kind::Entity && live->Entities().Find(aimHit.entity, picked))
                live->SendPickEntity(picked.runtimeId);
        }

        if (live && inputManager.Pressed(Action::SwapOffhand))
            live->SwapOffhand();

        if (live && inputManager.Pressed(Action::Drop) && !held.Empty())
            DropSelected(*live, inputManager.IsDown(Action::Sprint));
    }

    void Player::UpdateGameInput(FrameContext& f, const View& frameView) {
        view = frameView;
        auto& dt = f.dt;
        auto& live = f.live;
        const bool preview = view.preview;
        if (inputManager.Pressed(Action::ToggleHud))
            options.showHud = !options.showHud;
        if (f.localPaused || !(live || preview) || !input.Captured() || input.TextMode() || replayPlaying()) {
            if (!live || f.localPaused)
                StopHeldItemUse();
            if (live)
                live->SetUseOffhand(false);
            aimHit = AimHit{};
            heldDestroy.Reset();
            heldBuild.Stop();
            if (live)
                live->EndItemUseOn();
            StopBreaking(live);
            return;
        }
        UpdateHotbar(f);
        const bool spectator = hudState.mode == ui::GameMode::Spectator;
        const bool creative = live ? live->GameType() == 1 : hudState.mode == ui::GameMode::Creative;
        const ui::HudItem& held = hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        if (levelRenderer)
            UpdateTechnicalBlocks(held, creative, live);
        UpdateAim(f, spectator, creative);
        ApplyTouchActions();
        if (live && live->TakeBlockNamesLearned()) {
            MesherInvalidateCaches();
            live->NetLevel().MarkAllDirty();
        }
        mining.breakClock += dt;
        mining.useClock += dt;
        mining.swingClock += dt;
        if (live && live->IsJava()) {
            UpdateJavaInput(*live);
            return;
        }
        if (spectator) {
            heldDestroy.Reset();
            heldBuild.Stop();
            if (live)
                live->EndItemUseOn();
            StopBreaking(live);
            return;
        }
        UpdateBlockBreaking(f, held, creative);
        offhandUse = offhand::UseOffhand(held, hudState.offhand);
        if (live)
            live->SetUseOffhand(offhandUse);
        UpdateBlockUse(f, offhandUse ? hudState.offhand : held, creative);
    }

    void Player::UpdateEatingAndDrinking(FrameContext& f, GameSession& live) {
        if (live.IsJava()) {
            UpdateJavaItemUse(live);
            return;
        }
        auto& earlyItemUse = f.earlyItemUse;
        auto& blockedFoodUse = f.blockedFoodUse;
        const auto& mainHeld = hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        offhandUse = offhand::UseOffhand(mainHeld, hudState.offhand);
        live.SetUseOffhand(offhandUse);
        const auto& held = offhandUse ? hudState.offhand : mainHeld;
        ReconcileHeldItemUse(held);
        const bool serverStopped = live.TakeServerStoppedUsingItem();
        const auto& name = held.name;
        const bool use = input.Captured() && !input.TextMode() && inputManager.IsDown(Action::Use);
        if (!use) {
            useRestartBlocked = false;
            repeatAirUse = false;
        }
        // FinishedChargingItem can precede the chargedItem inventory update.
        // The native callback retains its reset flag until the held stack is
        // charged, then clears the retained use intention. It does not release
        // the weapon or stop an independently active item-use timer.
        if (live.HeldItemIsChargedCrossbow() && live.TakeChargedItemUseReset())
            useRestartBlocked = use;
        const bool drinkInCreative = hudState.mode == ui::GameMode::Creative && name == "minecraft:potion";
        const bool eating =
            live.IsJava() ? hudState.mode != ui::GameMode::Spectator && name != "minecraft:splash_potion" &&
                                (ui::CanEatNow(name, hudState.food) || name == "minecraft:milk_bucket" ||
                                 name == "minecraft:potion")
                          : (hudState.Survival() || drinkInCreative) && ui::CanEatNow(name, hudState.food);
        blockedFoodUse = ui::IsFood(name) && !eating;
        bool aimInteracts = false;
        if (aimHit.kind == AimHit::Kind::Block) {
            bool loaded = false;
            const uint16_t id = live.NetLevel().GetBlock(aimHit.bx, aimHit.by, aimHit.bz, loaded);
            aimInteracts = !loaded || (blockuse::IsInteractive(blockPalette.Name(id)) && !player.Sneaking());
        } else if (aimHit.kind == AimHit::Kind::Entity) {
            entity::Entity target;
            aimInteracts = live.IsJava() || !live.Entities().Find(aimHit.entity, target) ||
                           frame::TakesItemUse(target.type);
        }
        // An unobstructed bow draw starts before the first movement tick, like
        // eating. Block and entity interactions retain their existing precedence.
        const bool bowDraw = use && !usingItem && inputManager.Pressed(Action::Use) &&
                             name == "minecraft:bow" && aimHit.kind == AimHit::Kind::None &&
                             !useRestartBlocked && detail::HasAmmo(hudState, &live, name) &&
                             live.CanStartUsingHeldItem(false) && !live.HeldItemUseOnCooldown();
        const bool swordBlock = live.IsJava() && !held.Empty() && name.ends_with("_sword");
        if (use && !usingItem && (eating || bowDraw || swordBlock) && !aimInteracts &&
            inputManager.Pressed(Action::Use) &&
            !dispatchModInteract(abi::InteractKind::UseItem, 0, 0, 0, 0, 0)) {
            const float eye[3] = {static_cast<float>(camera.x), static_cast<float>(camera.y),
                                  static_cast<float>(camera.z)};
            earlyItemUse = live.SendUseItemInAir(eye, true);
            usingItem = earlyItemUse && !live.HeldItemUseOnCooldown();
            if (usingItem)
                BeginHeldItemUse(held, live);
        }
        if (!use && usingItem) {
            const float eye[3] = {static_cast<float>(camera.x), static_cast<float>(camera.y),
                                  static_cast<float>(camera.z)};
            ReleaseHeldItem(&live, held, eye);
        }
        // A server that ends the use clears the local player's UsingItem flag,
        // for example one that completes eating on the next air use. Like the
        // game, stop the use without a release and let the held button start
        // the next one. A clear taken in the frame of a fresh press predates it.
        if (serverStopped && usingItem && !earlyItemUse) {
            usingItem = false;
            useConsumed = true;
        }
        {
            const uint64_t now = player.TickCount();
            const bool held_ = use && usingItem;
            if (held_ && !useWasHeld) {
                Log("item", "started using {}", name);
                useStartTick = now;
                useConsumed = false;
            }
            if (held_ && !useConsumed) {
                const int need = useDuration;
                // Native positive durations count down; zero completes and a
                // negative duration is retained. Quick Charge can produce all
                // three, so do not cast a negative duration to unsigned ticks.
                const bool finite = need > 0 || (need == 0 && name == "minecraft:crossbow");
                if (finite && now >= useStartTick && now - useStartTick >= static_cast<uint64_t>(need)) {
                    Log("item", "finished using {} after {} ticks", name, now - useStartTick);
                    useConsumed = true;
                    usingItem = false;
                }
            }
            useWasHeld = held_ || (use && useConsumed);
            if (!use) {
                useWasHeld = false;
                useConsumed = false;
            }
        }
        UpdateHeldItemMovement(use && usingItem, name, live);
    }

    void Player::UpdateHeldItemMovement(bool active, const std::string& name, GameSession& live) {
        if (live.IsJava() && live.ServerProtocol() == 763) {
            player.SetFovItemUse(active && name == "minecraft:bow", active && name == "minecraft:spyglass");
            player.SetItemSlow(active);
            return;
        }

        const bool shieldSlow = (live.IsJava1122() || (OffhandExperiment() && live.previewOffhand)) && name == "minecraft:shield";
        CustomItemDef custom;
        const bool customUse = serverBlocks.Item(name, custom) && custom.useTicks > 0;
        player.SetFovItemUse(active && name == "minecraft:bow", active && name == "minecraft:spyglass");
        player.SetItemSlow(active && (customUse || ui::IsFood(name) || name == "minecraft:potion" ||
                                      name == "minecraft:milk_bucket" || name == "minecraft:honey_bottle" ||
                                      name == "minecraft:ominous_bottle" || name == "minecraft:bow" ||
                                      name == "minecraft:crossbow" || name == "minecraft:trident" ||
                                      name == "minecraft:spyglass" || shieldSlow ||
                                      (live.IsJava() && !live.IsJava1122() && name.ends_with("_sword"))),
                           0, false, customUse ? custom.useMovementModifier : 0.35f);
    }

    int Player::HeldUseDuration(const ui::HudItem& held, GameSession& live) const {
        if (live.IsJava()) {
            if (live.ServerProtocol() == 763)
                return java::v763::UseDuration(held.name, held.enchants);

            if ((!live.IsJava1122() && held.name.ends_with("_sword")) || held.name == "minecraft:bow" ||
                (live.IsJava1122() && held.name == "minecraft:shield"))
                return 72000;
            if (held.name == "minecraft:splash_potion")
                return 0;
            return (ui::IsFood(held.name) || held.name == "minecraft:milk_bucket" ||
                    held.name == "minecraft:potion" || (live.IsJava1122() && held.name == "minecraft:chorus_fruit"))
                       ? 32
                       : 0;
        }
        if (held.name == "minecraft:crossbow")
            return blockuse::VanillaUseTicks(held.name, false, live.HeldItemEnchantLevel(35));
        CustomItemDef custom;
        if (serverBlocks.Item(held.name, custom) && custom.useTicks > 0)
            return custom.useTicks;
        if (held.name == "minecraft:dried_kelp")
            return 16;
        return blockuse::VanillaUseTicks(held.name, ui::IsFood(held.name));
    }

    void Player::BeginHeldItemUse(const ui::HudItem& held, GameSession& live) {
        usingItem = true;
        useConsumed = false;
        useWasHeld = true;
        useStartTick = player.TickCount();
        Log("item", "started using {}", held.name);
        useRestartBlocked = false;
        repeatAirUse = false;
        useDuration = HeldUseDuration(held, live);
        useItemName = held.name;
        useItemSlot = hudState.selectedSlot;
        useItemOffhand = offhandUse;
        player.BeginItemUse();
        UpdateHeldItemMovement(true, held.name, live);
    }

    void Player::StopHeldItemUse() {
        usingItem = false;
        useConsumed = false;
        useWasHeld = false;
        useRestartBlocked = false;
        repeatAirUse = false;
        useStartTick = 0;
        useDuration = 0;
        useItemName.clear();
        player.SetItemSlow(false);
        player.SetFovItemUse(false, false);
    }

    void Player::ReconcileHeldItemUse(const ui::HudItem& held) {
        // For the ordinary supported use-item classes, the matched client's
        // relevant-user-data comparison returns true and its continuity check
        // explicitly excludes aux/durability. Count changes refresh the copied
        // stack; only an empty stack cancels it.
        if ((usingItem || useConsumed || repeatAirUse) &&
            (held.Empty() || held.name != useItemName || hudState.selectedSlot != useItemSlot ||
             offhandUse != useItemOffhand))
            StopHeldItemUse();
    }

    bool Player::RainingOnPlayer(GameSession& live) const {
        if (live.DimensionId() != 0)
            return false;
        const float delta = rainLevel - previousRainLevel;
        if (!(delta + previousRainLevel > 0.2f) || !levelRenderer)
            return false;
        const physics::State& pst = player.State();
        const float eyeY = static_cast<float>(pst.y) + static_cast<float>(physics::kStandEye);
        const int x = static_cast<int>(std::floor(static_cast<float>(pst.x)));
        const int y = static_cast<int>(std::floor(eyeY + pst.collisionHeight));
        const int z = static_cast<int>(std::floor(static_cast<float>(pst.z)));
        auto& level = live.NetLevel();
        for (int top = 319; top >= y; --top) {
            bool loaded = false;
            const uint16_t id = level.GetBlock(x, top, z, loaded);
            if (!loaded || weather.BlocksRain(level, id) || level.GetLiquid(x, top, z) != 0)
                return false;
        }
        const BiomeTints& tints = levelRenderer->Tints();
        float temperature = 0.5f, downfall = 0.5f;
        if (!tints.Ready() || !tints.Climate(tints.NameForId(level.GetBiome(x, y, z)), temperature, downfall))
            return false;
        return downfall > 0.0f && temperature > 0.15f;
    }

    void Player::ReleaseHeldItem(GameSession* live, const ui::HudItem& held, const float eye[3]) {
        StopHeldItemUse();
        if (!live)
            return;
        live->SendReleaseItem(eye);
        if (held.name == "minecraft:trident")
            player.ReleaseTrident(live->HeldItemEnchantLevel(30), RainingOnPlayer(*live));
    }
}
