#include "client/systems/player/system/shared/BetaInteraction.hpp"
#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/mods/ActorWatch.hpp"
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
#include "client/systems/player/component/bedrock/interaction/AimedBlock.hpp"
#include "client/systems/player/component/bedrock/interaction/AttackInput.hpp"
#include "client/systems/player/component/bedrock/interaction/BlockReplaced.hpp"
#include "client/systems/player/component/bedrock/interaction/BreakClock.hpp"
#include "client/systems/player/component/bedrock/interaction/BreakDelay.hpp"
#include "client/systems/player/component/bedrock/interaction/HeldUseEnded.hpp"
#include "client/systems/player/component/bedrock/interaction/ReportedBreak.hpp"
#include "client/systems/player/component/bedrock/interaction/StopBreakRequest.hpp"
#include "client/systems/player/component/bedrock/interaction/UseClock.hpp"
#include "client/systems/player/system/bedrock/interaction/BlockBreakTick.hpp"
#include "util/Clock.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"
#include "world/level/block/PlacementState.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>

namespace perlin::interaction {

    Player::Player(Deps d)
        : options(d.options), blockPalette(d.blockPalette), serverBlocks(d.serverBlocks), input(d.input),
          inputManager(d.inputManager), camera(d.camera), player(d.player), entityRenderer(d.entityRenderer),
          handRenderer(d.handRenderer), sounds(d.sounds), audioDirector(d.audioDirector),
          particles(d.particles), levelRenderer(d.levelRenderer), weather(d.weather), rainLevel(d.rainLevel),
          previousRainLevel(d.previousRainLevel), replayPlaying(std::move(d.replayPlaying)),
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
        if (live && live->gameEdition() == SessionEdition::Java &&
            SessionGameMode(*live) == ui::GameMode::Spectator) {
            if (newSlot >= 0)
                java::Of(*live)
                    .javaScreens.OpenSpectatorMenu(); // GuiSpectator.onHotbarSelected opens the SpectatorMenu
            if (!inputManager.IsDown(Action::Zoom)) {
                scrollAccum += inputManager.Scroll();
                while (scrollAccum >= 1.0f || scrollAccum <= -1.0f) {
                    const int step = scrollAccum > 0.0f ? 1 : -1;
                    scrollAccum -= static_cast<float>(step);
                    java::Of(*live).javaPlayer.AdjustFlySpeed(static_cast<float>(step) * 0.005f);
                }
            }
            return;
        }
        const bool wheelFliesFaster = SessionGameMode(live) == ui::GameMode::Spectator;
        if (!wheelFliesFaster)
            spectatorSpeed = 0;
        // A fractional notch collected in one mode must not leak into another.
        if (previousWheelHotbar != options.mouseWheelHotbar || previousSpectatorWheel != wheelFliesFaster) {
            scrollAccum = 0.0f;
            previousWheelHotbar = options.mouseWheelHotbar;
            previousSpectatorWheel = wheelFliesFaster;
        }
        bool wheelMoved = false;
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
                const int selected = player.Equipped().selected;
                const int queued = javaClicks ? javaClicks->presses.hotbarSlot.value_or(selected) : selected;
                const int from = newSlot >= 0 ? newSlot : queued;
                newSlot = ((from - step) % 9 + 9) % 9;
                wheelMoved = true;
            }
        }
        if (live && live->gameEdition() == SessionEdition::Java) {
            // Minecraft.runTick reads the hotbar keys after the controller reported the held slot.
            if (newSlot >= 0)
                Java(*live).presses.hotbarSlot = newSlot;
            return;
        }
        if (wheelMoved && inputManager.IsDown(Action::Use) && !inputManager.Pressed(Action::Use))
            player.Actor().emplace_or_replace<HeldUseEnded>();
        if (newSlot >= 0 && newSlot != player.Equipped().selected) {
            // A selection change cancels ItemInUse; it is not a manual release
            // of a charged weapon and must not trigger a Riptide launch.
            StopItemUse();
            player.Equipped().selected = newSlot;
            if (!live)
                return;
            // The jab belongs to the previous slot. Server attack cooldowns remain in the inventory.
            handRenderer.CancelSpearJab();
            live->Inventory().SelectHotbarSlot(newSlot);
        }
    }

    void Player::UpdateTechnicalBlocks(const ui::HudItem& held, bool creative, GameSession* live) {
        int technical = 0;
        if (creative && !held.Empty()) {
            std::string_view heldShort = held.name;
            if (heldShort.starts_with("minecraft:"))
                heldShort.remove_prefix(10);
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
        if (tickAim)
            return tickAim->direction;
        glm::dvec3 forward(targeting::ViewVector(camera.yaw, camera.pitch));
        if (f.live && f.live->gameEdition() == SessionEdition::Java) {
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

    void Player::AimFrom(GameSession& live, const TickAim& from,
                         const std::vector<entity::Entity>& entities) {
        if (!view.previewLevel)
            return;
        tickAim = from;
        const auto* rendered = std::exchange(view.entities, &entities);
        const auto mode = SessionGameMode(live);
        FrameContext frame;
        frame.live = &live;
        UpdateAim(frame, mode == ui::GameMode::Spectator, mode == ui::GameMode::Creative);
        view.entities = rendered;
        tickAim.reset();
    }

    std::string Player::BlockNameAt(GameSession& live, int x, int y, int z) const {
        bool loaded = false;
        const uint16_t id = live.NetLevel().GetBlock(x, y, z, loaded);
        return loaded ? blockPalette.Registry().Name(id) : std::string();
    }

    JavaInteraction& Player::Java(GameSession& live) {
        const auto version = static_cast<java::Version>(live.Connection().Protocol());
        if (!javaClicks || javaClicks->version != version)
            javaClicks = JavaInteraction::create(version, *this,
                                                 {input, inputManager, player, entityRenderer, handRenderer,
                                                  sounds, particles, replayPlaying, dispatchModInteract});
        return *javaClicks;
    }

    Player::Reach Player::ReachOf(const GameSession* live, bool creative) const {
        if (live && live->World().betaWorld)
            return {4.0, 3.0};
        if (live && live->gameEdition() == SessionEdition::Java)
            return {physics::java189::BlockReach(creative), physics::java189::EntityReach(creative)};
        const bool spear = player.Equipped().held().name.ends_with("_spear");
        return {PickRange(creative, static_cast<int>(input.ActiveDevice())),
                spear && !creative ? 4.5 : EntityPickRange(creative)};
    }

    Player::Readiness Player::ReadyState(GameSession& live) const {
        Readiness out;
        if (live.gameEdition() == SessionEdition::Java) {
            if (live.Rules().attackCooldown)
                out.attack = java::Of(live).javaPlayer.AttackStrength();
            if (javaClicks) {
                const auto pauses = javaClicks->pauses();
                out.useTicks = pauses.use;
                out.breakTicks = pauses.block;
            }
            return out;
        }
        const auto& interaction = player.Actor();
        const auto& clock = interaction.get<UseClock>();
        if (!clock.repeatDue())
            out.useTicks = static_cast<int>(std::ceil((UseClock::kRepeatSeconds - clock.sinceUse) * 20.0));
        if (const auto* delay = interaction.try_get<BreakDelay>())
            out.breakTicks = delay->ticks;
        return out;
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
                touchHoldAction =
                    aimHit.kind == AimHit::Kind::None || aimHit.buildAssist ? Action::Use : Action::Attack;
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
        if (inputManager.Interaction() == InputInteraction::Touch && !touchAim)
            return;
        const bool java = live && live->gameEdition() == SessionEdition::Java;
        if ((live || previewLevel) && (!spectator || java) && (levelRenderer || tickAim)) {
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
            const auto& aimedItem = player.Equipped().held();
            const bool beta = live && live->World().betaWorld;
            const auto [blockReach, entityReach] = ReachOf(live, creative);
            const BlockLibrary* blocks = levelRenderer ? &levelRenderer->Blocks() : nullptr;
            const glm::dvec3 eye = tickAim ? tickAim->eye
                                   : live  ? player.AimEye()
                                           : glm::dvec3(camera.x, camera.y, camera.z);
            const auto& rules = live ? live->Rules() : session::bedrockRules;
            const glm::dvec3 look = AimDirection(f);
            aimHit = Raycast(
                live ? live->NetLevel() : *previewLevel, blocks, frameEntities,
                [&](const entity::Entity& e) {
                    const auto hb = entityRenderer.HitBox(e);
                    return glm::vec2(hb.first, hb.second);
                },
                eye, look, blockReach, entityReach, FluidAimFor(aimedItem.name), rules.pick,
                live && !java ? player.PartialTick() : 1.0, tickAim ? tickAim->order : EntityOrder{},
                selfUid != 0 ? EntityFilter(std::cref(ridesSelf)) : EntityFilter{});

            if (const auto face = heldbuild::BridgeFace(look);
                face && !java && !beta && !spectator && aimHit.kind == AimHit::Kind::None &&
                !aimedItem.Empty() && aimedItem.blockRuntimeId != 0) {
                const std::vector<entity::Entity> noEntities;
                AimHit below = Raycast(
                    live ? live->NetLevel() : *previewLevel, blocks, noEntities,
                    [](const entity::Entity&) {
                        return glm::vec2(0.0f);
                    },
                    eye, glm::dvec3(0.0, -1.0, 0.0), 2.0, 0.0);
                if (below.kind == AimHit::Kind::Block) {
                    // Keep the downward ray’s contact point for placement and only redirect the face.
                    below.face = *face;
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
        bool EyeInWater(const physics::World& world, const glm::vec3& eye) {
            const glm::ivec3 cell(glm::floor(eye));
            const auto water = world.Query(cell.x, cell.y, cell.z);
            return water.fluid == 1 && (world.Query(cell.x, cell.y + 1, cell.z).fluid == 1 ||
                                        eye.y < static_cast<float>(cell.y) + water.fluidLevel);
        }

        bool MayStartBreaking(GameSession& live, const ui::HudItem& held, const std::string& blockName) {
            if (blockName == "minecraft:water" || blockName == "minecraft:flowing_water" ||
                blockName == "minecraft:lava" || blockName == "minecraft:flowing_lava")
                return false;
            if (live.Spectator() || !live.Player().MayMine())
                return false;
            constexpr int kUseWorldGameMode = 5;
            const auto mode = live.GameType() == kUseWorldGameMode
                                  ? static_cast<ui::GameMode>(live.World().Settings().worldGameMode)
                                  : SessionGameMode(live);
            if (mode == ui::GameMode::Adventure) {
                const bool listed = ListsDestroyableBlock(held.canDestroy, blockName);
                if (held.Empty() || !listed)
                    return false;
            }
            return true;
        }
    }

    void Player::StopBreaking(GameSession* live) {
        LeaveBlock(live);
        AbortReportedBreak(live);
    }

    void Player::LeaveBlock(GameSession* live) {
        const auto actor = player.Actor();
        const bool java = live && live->gameEdition() == SessionEdition::Java;
        if (const auto* breaking = actor.try_get<BreakingBlock>(); breaking && live && !java) {
            const glm::ivec3 cell = breaking->cell;
            live->BlockChanges().ClearCrack(cell.x, cell.y, cell.z);
        }
        (void)actor.get_or_emplace<StopBreakRequest>(StopBreakRequest::Abort);
        Run(stopBreak);
        if (!java)
            localCrack.active = false;
    }

    void Player::AbortReportedBreak(GameSession* live) {
        const auto actor = player.Actor();
        const auto* reported = actor.try_get<ReportedBreak>();
        if (!reported)
            return;
        // An abort carries the progress in place of the face.
        if (live)
            live->Actions().SendBreakAction(static_cast<uint32_t>(proto::Action::AbortBreak),
                                            reported->cell.x, reported->cell.y, reported->cell.z,
                                            reported->percent);
        actor.remove<ReportedBreak>();
    }

    void Player::SwingHand(bool offhand) {
        if (offhand)
            handRenderer.SwingOffhand();
        else
            handRenderer.Swing(options.hand);
        selfSwing++;
    }

    // A replay shows the swings from the packets that the recorded client sent.
    void Player::ShowServerSwing(GameSession& live) {
        const auto offhand = std::exchange(live.Events().ownSwing, std::nullopt);
        if (offhand && !replayPlaying())
            SwingHand(*offhand);
    }

    void Player::DropSelected(GameSession& live, bool wholeStack) {
        if (!live.Actions().DropSelected(wholeStack ? 0 : 1))
            return;
        SwingHand();
        live.Actions().SendSwingArm("dropitem");
    }

    bool Player::ExtinguishTargetFire(GameSession& live, int x, int y, int z, int face) {
        static constexpr glm::ivec3 offsets[] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                                 {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
        const auto fire = glm::ivec3{x, y, z} + offsets[face];
        const std::string name = BlockNameAt(live, fire.x, fire.y, fire.z);
        if (name != "minecraft:fire" && name != "minecraft:soul_fire")
            return false;
        live.Actions().SendBreakAction(0, x, y, z, face);
        live.Actions().SendBreakAction(1, x, y, z, face);
        live.NetLevel().SetBlock(fire.x, fire.y, fire.z, 0);
        sounds.PlayLocalExtinguish(glm::dvec3(fire) + 0.5);
        vibrateBlockBroken();
        return true;
    }

    bool Player::TrackCreativeHold(GameSession& live, const ui::HudItem& held) {
        const BreakScope scope{&live, live.World().Serial(), player.TeleportSerial(),
                               live.World().DimensionId()};
        if (scope != creativeBreakScope) {
            heldDestroy.Reset();
            creativeBreakScope = scope;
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
        const auto& name = blockPalette.Registry().Name(id);
        if (name == "minecraft:water" || name == "minecraft:flowing_water" || name == "minecraft:lava" ||
            name == "minecraft:flowing_lava")
            return false;
        if (dispatchModInteract(abi::InteractKind::StartBreak, x, y, z, face, 0))
            return false;
        if (ExtinguishTargetFire(live, x, y, z, face))
            return true;
        bool sent = live.Actions().SendBreakAction(
            static_cast<uint32_t>(proto::Action::CreativePlayerDestroyBlock), x, y, z, face);
        live.Actions().SendBreakAction(0, x, y, z, face);
        if (live.ServerAuthoritativeBlockBreaking()) {
            live.Actions().SendBreakAction(27, x, y, z, face);
            sent |= live.Actions().SendBreakAction(26, x, y, z, face);
        } else {
            sent |= live.Actions().SendBreakAction(2, x, y, z, face);
        }
        if (!sent)
            return false;
        FinishBlockBreak(live, x, y, z, blockPalette.Registry().Name(id));
        SwingAtBlock(live);
        return true;
    }

    void Player::TickHeldAttack(GameSession& live) {
        if (live.gameEdition() == SessionEdition::Java) {
            heldDestroy.Reset();
            Java(live).tick(java::Of(live));
            return;
        }
        const bool onEntity = aimHit.kind == AimHit::Kind::Entity;
        const glm::vec3 point(aimHit.point);
        live.Actions().PointAt(onEntity ? aimHit.entity : 0, {point.x, point.y, point.z});
        const auto& held = player.Equipped().held();
        // The frame of the press answers it after its ticks.
        const bool holds = input.Captured() && !input.TextMode() && !replayPlaying() &&
                           inputManager.IsDown(Action::Attack) && !inputManager.Pressed(Action::Attack);
        const bool repeat = !live.World().betaWorld ||
                            betaAttackDue(player.Actor(), holds, inputManager.Pressed(Action::Attack));
        if (repeat && holds && !held.name.ends_with("_spear") &&
            player.Actor().get<UseClock>().airUseReady() && MinesAimedBlock(live, held))
            SwingAtBlock(live);
        if (!holds || SessionGameMode(live) != ui::GameMode::Creative || !TrackCreativeHold(live, held)) {
            heldDestroy.Reset();
            return;
        }
        heldDestroy.Tick(player.TickCount() + 1, [&](helddestroy::Target target) {
            return BreakCreativeTarget(live, target);
        });
    }

    void Player::ShowBlockBreak(glm::ivec3 cell, uint16_t block) {
        if (block != 0) {
            sounds.PlayLocalBreak(blockPalette.Registry().Name(block), glm::dvec3(cell) + 0.5);
            particles.Destroy(cell.x, cell.y, cell.z, block);
        }
        lastLocalBreak = {cell.x, cell.y, cell.z, SimClock::Now()};
    }

    void Player::HitBlock(const BreakingBlock& target, const std::string& blockName) {
        const glm::ivec3 cell = target.cell;
        particles.Crack(cell.x, cell.y, cell.z, target.face, target.block);
        if (target.hits % 4 == (options.betaWorld ? 1 : 0) && !blockName.empty())
            sounds.PlayBlockEvent(blockName, "hit", glm::dvec3(cell) + 0.5);
    }

    // How much of the block one tick of mining removes.
    float Player::BreakStep(GameSession& live, const ui::HudItem& held, const std::string& blockName,
                            bool steady, bool inWater) const {
        if (blockName.empty() || blockName == "minecraft:air")
            return 0.0f;
        destroy::Conditions c;
        c.heldItem = held.Empty() ? std::string() : held.name;
        c.steady = steady;
        c.inWater = inWater;
        c.beta = live.World().betaWorld;
        if (c.beta)
            return destroy::ProgressPerTick(
                destroy::Lookup(blockName, serverBlocks.MiningHardness(blockName)), c);
        constexpr int efficiencyEnchantment = 15, aquaAffinityEnchantment = 8;
        for (const auto& [id, level] : held.enchants)
            if (id == efficiencyEnchantment)
                c.efficiency = std::max(c.efficiency, level);
        for (const auto& [id, level] : player.Equipped().armor[0].enchants)
            if (id == aquaAffinityEnchantment && level > 0)
                c.inWater = false;
        for (const auto& fx : live.Player().EffectsAt(live.Movement().LastAuthTick())) {
            if (fx.id == 3 || fx.id == 26)
                c.haste = std::max(c.haste, fx.amplifier + 1);
            else if (fx.id == 4)
                c.miningFatigue = fx.amplifier + 1;
        }
        return destroy::ProgressPerTick(destroy::Lookup(blockName, serverBlocks.MiningHardness(blockName)),
                                        c);
    }

    void Player::FinishBlockBreak(GameSession& live, int x, int y, int z, const std::string& blockName) {
        ShowBlockBreak({x, y, z}, live.NetLevel().GetBlock(x, y, z));
        if (auto& watch = mods::ActorWatch::Get(); watch.Wants<mods::note::Block>()) {
            const bool aimed = aimHit.kind == AimHit::Kind::Block &&
                               glm::ivec3(aimHit.bx, aimHit.by, aimHit.bz) == glm::ivec3(x, y, z);
            watch.Add(mods::note::Block{{x, y, z}, blockName, aimed ? aimHit.face : 1, false});
        }
        vibrateBlockBroken();
        if (live.gameEdition() == SessionEdition::Java) {
            java::Of(live).javaWorld.PredictBreak(x, y, z);
            return; // Java server supplies changes to dependent blocks.
        }
        RemoveBrokenBlock(live, {x, y, z});
    }

    // Bedrock clients also remove what the block held up.
    void Player::RemoveBrokenBlock(GameSession& live, glm::ivec3 cell) {
        const auto [x, y, z] = std::array{cell.x, cell.y, cell.z};
        auto& level = live.NetLevel();
        const auto otherHalf = OtherHalfOf(blockPalette.Registry(), level.GetBlock(x, y, z));
        // The water around a block takes its place.
        const auto remove = [&level](glm::ivec3 at) {
            const uint16_t liquid = level.GetLiquid(at.x, at.y, at.z);
            level.SetBlock(at.x, at.y, at.z, liquid);
            if (liquid != 0)
                level.SetLiquid(at.x, at.y, at.z, 0);
        };
        remove(cell);
        level.PrioritizeEdit(x, z);
        std::vector<std::pair<glm::ivec3, uint16_t>> gone;
        const auto clear = [&](glm::ivec3 at, uint16_t block) {
            remove(at);
            gone.emplace_back(at, block);
        };
        if (otherHalf) {
            const auto [dx, dy, dz] = otherHalf->offset;
            const glm::ivec3 at{x + dx, y + dy, z + dz};
            if (const uint16_t there = level.GetBlock(at.x, at.y, at.z);
                IsOtherHalf(blockPalette.Registry(), there, *otherHalf))
                clear(at, there);
        }
        for (int up = 1; up <= 4; up++) {
            bool aboveLoaded = false;
            const uint16_t aboveId = level.GetBlock(x, y + up, z, aboveLoaded);
            const std::string aboveName = aboveLoaded ? blockPalette.Registry().Name(aboveId) : std::string();
            if (aboveName.empty() || !destroy::NeedsSupportBelow(aboveName))
                break;
            clear({x, y + up, z}, aboveId);
            if (up == 1 && !destroy::BreaksWholeStack(aboveName))
                break;
        }
        if (!gone.empty())
            live.NoteBrokenSupport(cell, std::move(gone));
    }

    void Player::NoteAttack(GameSession& live, bool charged, bool sprintCrits) const {
        auto& watch = mods::ActorWatch::Get();
        if (!watch.WatchesHurt() && !watch.Wants<mods::note::Attack>())
            return;
        constexpr int blindness = 15;
        const auto& state = player.State();
        const bool blind = std::ranges::any_of(live.Player().EffectsAt(live.Movement().LastAuthTick()),
                                               [](const auto& effect) {
                                                   return effect.id == blindness;
                                               });
        const bool critical = charged && state.fallDistance > 0 && !state.onGround && !state.onClimbable &&
                              !state.inWater && !blind && !player.Riding() && !live.World().betaWorld &&
                              (sprintCrits || !player.Sprinting());
        watch.Attacked(
            {aimHit.entity, aimHit.point, static_cast<float>(aimHit.distance), critical, player.Sprinting()});
    }

    void Player::SwingAtBlock(GameSession& live) {
        SwingHand();
        live.Actions().SendSwingArm("mine");
    }

    bool Player::MinesAimedBlock(GameSession& live, const ui::HudItem& held) const {
        if (aimHit.fluidHit || aimHit.kind != AimHit::Kind::Block ||
            (SessionGameMode(live) == ui::GameMode::Creative && held.name.ends_with("_sword")))
            return false;
        bool loaded = false;
        // The block can have gone since the last frame aimed at it.
        const uint16_t block = live.NetLevel().GetBlock(aimHit.bx, aimHit.by, aimHit.bz, loaded);
        return loaded && block != 0 && MayStartBreaking(live, held, blockPalette.Registry().Name(block));
    }

    void Player::UpdateBlockBreaking(FrameContext& f, const ui::HudItem& held, bool creative) {
        const auto actor = player.Actor();
        const bool spear = !held.Empty() && held.name.ends_with("_spear");
        if (actor.get<AttackInput>().pressed && !(spear && ItemInUse()))
            AttackOnPress(f, held, creative);
        if (creative || spear || !f.live) {
            StopBreaking(f.live);
            actor.remove<BreakDelay>();
        }
        if (creative && !spear) {
            BreakCreative(f.live, held);
            return;
        }
        heldDestroy.Reset();
        if (spear)
            actor.get<BreakClock>().elapsed = 0.0;
        else if (f.live)
            BreakSurvival(*f.live, held);
    }

    void Player::AttackOnPress(FrameContext& f, const ui::HudItem& held, bool creative) {
        auto& live = f.live;
        const bool spear = !held.Empty() && held.name.ends_with("_spear");
        const bool offAttack =
            offhand::AttackOffhand(held, player.Equipped().offhand, live && live->Carried().offhandParity) &&
            aimHit.kind != AimHit::Kind::Block;
        const auto swing = [&] {
            if (offAttack)
                handRenderer.SwingOffhand();
            else {
                handRenderer.Swing(options.hand);
                if (spear)
                    handRenderer.SpearJab(held.name);
            }
            selfSwing++;
        };
        auto& clock = player.Actor().get<UseClock>();
        // An attack is followed by a pause in which a click alone does not move the arm.
        const bool swings = !spear && clock.airUseReady();
        if (swings || !live)
            swing();
        if (!live)
            return;
        live->Carried().attackOffhand = offAttack;
        if (swings)
            live->Actions().SendSwingArm(MinesAimedBlock(*live, held) ? "mine" : "attack");
        if (aimHit.kind == AimHit::Kind::None && !spear)
            live->Movement().QueueInputFlag(InputFlag::MissedSwing);
        const bool aimsAtEntity = aimHit.kind == AimHit::Kind::Entity;
        entity::Entity attacked;
        const bool intercepted =
            aimsAtEntity && ((live->World().Adventure().noPvm &&
                              live->Entities().Find(aimHit.entity, attacked) && !attacked.isPlayer) ||
                             dispatchModInteract(abi::InteractKind::Attack, 0, 0, 0, 0, aimHit.entity));
        const glm::vec3 eye(player.AimEye());
        const float eyeF[3] = {eye.x, eye.y, eye.z};
        if (spear && !intercepted) {
            const glm::vec3 direction(AimDirection(f));
            const float directionF[3] = {direction.x, direction.y, direction.z};
            // Cooldown is reported in the transaction. Only the swing is conditional.
            const bool onCooldown = live->Cooldowns().AttackOnCooldown(held.name);
            live->Actions().SendSpearAttack(eyeF, directionF);
            if (aimsAtEntity)
                NoteAttack(*live);
            clock.delayAirUse();
            if (!onCooldown) {
                swing();
                live->Actions().SendSwingArm("attack");
            }
        } else if (aimsAtEntity && !intercepted) {
            const float click[3] = {static_cast<float>(aimHit.point.x), static_cast<float>(aimHit.point.y),
                                    static_cast<float>(aimHit.point.z)};
            live->Actions().SendAttackEntity(aimHit.entity, eyeF, click);
            NoteAttack(*live);
            clock.delayAirUse();
            swing();
            live->Actions().SendSwingArm("attack");
        }
        live->Carried().attackOffhand = false;
    }

    void Player::BreakCreative(GameSession* live, const ui::HudItem& held) {
        const auto button = player.Actor().get<AttackInput>();
        if (!live || !(button.held || button.pressed) || !TrackCreativeHold(*live, held)) {
            heldDestroy.Reset();
            return;
        }
        std::optional<helddestroy::Target> target;
        if (!aimHit.fluidHit && aimHit.kind == AimHit::Kind::Block)
            target = helddestroy::Target{{aimHit.bx, aimHit.by, aimHit.bz}, aimHit.face};
        if (!button.pressed) {
            heldDestroy.Sample(target, player.TravelDistance(), player.TraveledLastTick());
            return;
        }
        heldDestroy.Reset();
        if (target && BreakCreativeTarget(*live, *target))
            heldDestroy.BrokeOnPress(player.TickCount(), player.TravelDistance());
    }

    void Player::BreakSurvival(GameSession& live, const ui::HudItem& held) {
        const auto actor = player.Actor();
        const bool aims = !aimHit.fluidHit && aimHit.kind == AimHit::Kind::Block &&
                          !live.World().Adventure().immutableWorld;
        if (aims)
            actor.emplace_or_replace<AimedBlock>(glm::ivec3{aimHit.bx, aimHit.by, aimHit.bz}, aimHit.face);
        else
            actor.remove<AimedBlock>();
        if (StopSurvivalBreak(live))
            return;
        if (!aims || !actor.get<AttackInput>().held)
            AbortReportedBreak(&live);
        Run(bedrockBlockBreaking.start);
        StartSurvivalBreak(live, held);
        const auto& clock = actor.get<BreakClock>();
        while (const auto* breaking =
                   clock.elapsed >= BreakClock::kTick ? actor.try_get<BreakingBlock>() : nullptr) {
            actor.emplace_or_replace<MiningSpeed>(SpeedOf(live, held, breaking->block));
            Run(bedrockBlockBreaking.mine);
            ReportMining(live, actor.get<MiningStep>());
        }
        ShowCrack();
    }

    // The server can finish a break first. The rest of the frame must not mine through the new hole.
    bool Player::StopSurvivalBreak(GameSession& live) {
        const auto actor = player.Actor();
        const auto* breaking = actor.try_get<BreakingBlock>();
        bool loaded = false;
        const bool replaced =
            breaking && (live.NetLevel().GetBlock(breaking->cell.x, breaking->cell.y, breaking->cell.z,
                                                  loaded) != breaking->block ||
                         !loaded);
        movement::setFlag<BlockReplaced>(*actor.registry(), actor, replaced);
        Run(bedrockBlockBreaking.stop);
        const auto* request = actor.try_get<StopBreakRequest>();
        if (!request)
            return false;
        if (*request == StopBreakRequest::Replaced) {
            StopBreaking(&live);
            return true;
        }
        LeaveBlock(&live);
        return false;
    }

    void Player::StartSurvivalBreak(GameSession& live, const ui::HudItem& held) {
        const auto actor = player.Actor();
        auto* request = actor.try_get<StartBreakRequest>();
        if (!request)
            return;
        if (!AcceptBreak(live, held, *request)) {
            actor.remove<StartBreakRequest>();
            AbortReportedBreak(&live);
            return;
        }
        const auto [cell, face, block, startsAtZero] = *request;
        Run(startBreak);
        // A held button reaches the next block with one report where the server counts the ticks.
        const bool movesOn = startsAtZero && actor.all_of<ReportedBreak>();
        if (!movesOn)
            AbortReportedBreak(&live);
        live.Actions().SendBreakAction(
            static_cast<uint32_t>(movesOn ? proto::Action::ContinueBreak : proto::Action::StartBreak), cell.x,
            cell.y, cell.z, face);
        actor.emplace_or_replace<ReportedBreak>(cell);
    }

    bool Player::AcceptBreak(GameSession& live, const ui::HudItem& held, StartBreakRequest& request) {
        const auto actor = player.Actor();
        const glm::ivec3 cell = request.cell;
        if (dispatchModInteract(abi::InteractKind::StartBreak, cell.x, cell.y, cell.z, request.face, 0))
            return false;
        if (ExtinguishTargetFire(live, cell.x, cell.y, cell.z, request.face)) {
            actor.get<BreakClock>().elapsed = 0.0;
            actor.emplace_or_replace<BreakDelay>();
            return false;
        }
        bool loaded = false;
        request.block = live.NetLevel().GetBlock(cell.x, cell.y, cell.z, loaded);
        if (!loaded || !request.block)
            return false;
        const std::string name = blockPalette.Registry().Name(request.block);
        if (!MayStartBreaking(live, held, name) ||
            destroy::Lookup(name, serverBlocks.MiningHardness(name)).hardness < 0.0f)
            return false;
        const MiningSpeed speed = SpeedOf(live, held, request.block);
        actor.emplace_or_replace<MiningSpeed>(speed);
        // A server that counts the ticks gives the first one no progress, unless it ends the break.
        request.startsAtZero =
            live.ServerAuthoritativeBlockBreaking() && speed.perTick < BreakingBlock::kBroken;
        return true;
    }

    MiningSpeed Player::SpeedOf(GameSession& live, const ui::HudItem& held, uint16_t block) const {
        const std::string name = blockPalette.Registry().Name(block);
        const LevelCollision world(live.NetLevel(), levelRenderer ? &levelRenderer->Blocks() : nullptr);
        const bool inWater = EyeInWater(world, glm::vec3(player.AimEye()));
        const bool steady = !player.Riding() && (player.State().onGround || player.Flying());
        return {BreakStep(live, held, name, steady, inWater), serverBlocks.MiningHardness(name) == 0.0f};
    }

    void Player::ReportMining(GameSession& live, const MiningStep& step) {
        const auto& [cell, face, block, progress, hits] = step.target;
        const bool authoritative = live.ServerAuthoritativeBlockBreaking();
        const std::string name = blockPalette.Registry().Name(block);
        const auto report = [&](proto::Action action) {
            return live.Actions().SendBreakAction(static_cast<uint32_t>(action), cell.x, cell.y, cell.z,
                                                  face);
        };
        if (!authoritative)
            report(proto::Action::CrackBreak);
        HitBlock(step.target, name);
        player.Actor().emplace_or_replace<ReportedBreak>(
            cell, step.finished ? 0 : static_cast<int>(progress * 100.0f));
        if (step.finished) {
            // Servers count a continued break as a click, so it is sent once, at the end.
            if (authoritative && hits > 1)
                report(proto::Action::ContinueBreak);
            if (report(authoritative ? proto::Action::PredictBreak : proto::Action::StopBreak))
                FinishBlockBreak(live, cell.x, cell.y, cell.z, name);
            live.BlockChanges().ClearCrack(cell.x, cell.y, cell.z);
            if (!live.World().betaWorld)
                SwingAtBlock(live);
        }
    }

    void Player::ShowCrack() {
        const auto* breaking = player.Actor().try_get<BreakingBlock>();
        if (!breaking) {
            localCrack.active = false;
            return;
        }
        const auto& [cell, face, block, progress, hits] = *breaking;
        localCrack = {progress > 0.0f,
                      cell.x,
                      cell.y,
                      cell.z,
                      std::clamp(static_cast<int>(progress * 10.0f), 0, 9),
                      std::clamp(progress, 0.0f, 1.0f)};
    }
}
