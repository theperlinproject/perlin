#include "network/java/1.20.1/Java1201Play.hpp"
#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/model/SpearTiming.hpp"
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
#include <limits>

namespace perlin::interaction {
    void Player::UpdateBlockUse(FrameContext& f, const ui::HudItem& held, bool creative) {
        auto& live = f.live;
        auto& earlyItemUse = f.earlyItemUse;
        auto& blockedFoodUse = f.blockedFoodUse;
        auto& previewLevel = *view.previewLevel;
        ReconcileHeldItemUse(held, live);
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
        const bool brush = live && !java && held.name == "minecraft:brush";
        const int32_t placeRuntime =
            !holdsBlock ? 0
            : java ? static_cast<int32_t>(held.blockRuntimeId)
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
                useAim.face, holdsItem, holdsBlock, player.Sneaking(),
                brush && !live->HeldItemUseOnCooldown());
            use = r.use;
            if (use == blockuse::Use::Place && live && live->World().Adventure().immutableWorld)
                use = blockuse::Use::Nothing;
            std::copy(r.dest, r.dest + 3, dest);
        }
        if (!inputManager.IsDown(Action::Use))
            heldBuild.Stop();
        const glm::ivec3 destination{dest[0], dest[1], dest[2]};
        if (brushingBlock && (!useHeld || use != blockuse::Use::Brush || destination != *brushingBlock))
            ReleaseHeldItem(live, held, eyeF);
        const uint64_t useTime = detail::MsNow();
        const bool tooSoon = detail::Clock::now() - lastUseSent < std::chrono::milliseconds(60);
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
            lastUseSent = detail::Clock::now();
            useClock = 0;
            bool interactedEntity = false;
            if (!earlyItemUse && (usePressed || java) && live && useAim.kind == AimHit::Kind::Entity) {
                entity::Entity target;
                if (live->Entities().Find(useAim.entity, target) &&
                    (java ? !target.spectator : frame::IsInteractable(target.type)) &&
                    !(live->Player().InputLocks() & 128u) &&
                    !dispatchModInteract(abi::InteractKind::InteractEntity, 0, 0, 0, 0, useAim.entity)) {

                    const float click[3] = {static_cast<float>(useAim.point.x),
                                            static_cast<float>(useAim.point.y),
                                            static_cast<float>(useAim.point.z)};
                    if (!java) {
                        SwingHand();
                        live->Actions().SendSwingArm("interact");
                    }
                    live->Actions().SendInteractEntity(useAim.entity, eyeF, click);
                    interactedEntity = java || frame::InteractionTakesUse(target.type, ui::IsFood(held.name));
                }
            }
            const bool allowed =
                java || usePressed || use == blockuse::Use::Place || use == blockuse::Use::Brush;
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
                    sent = live->Actions().SendUseItemOnBlock(useAim.bx, useAim.by, useAim.bz, useAim.face,
                                                              click, eyeF, static_cast<int>(use), dest,
                                                              !usePressed);
                }
                if (sent && use == blockuse::Use::Brush) {
                    BeginHeldItemUse(held, *live);
                    brushingBlock = destination;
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
                if (sent && !overlapsPadded && use != blockuse::Use::Nothing && use != blockuse::Use::Brush &&
                    (usePressed || use == blockuse::Use::Place)) {
                    if (offhandUse)
                        handRenderer.SwingOffhand();
                    else
                        handRenderer.Swing(options.hand);
                    selfSwing++;
                    if (live)
                        live->Actions().SendSwingArm(use == blockuse::Use::Place ? "build" : "interact");
                }
                if (sent && !overlapsPadded && use == blockuse::Use::Place && holdsBlock) {
                    if (placeRuntime == 0) {
                        // No block state can be predicted; the server's update places it.
                    } else if (live && bedrockBuild) {
                        float click[3];
                        clickOf(useAim, click);
                        live->bedrockPlayer.PredictBridgePlace(dest[0], dest[1], dest[2], placeRuntime,
                                                               useAim.face, click);
                    } else if (live && !java) {
                        live->bedrockPlayer.PredictPlace(dest[0], dest[1], dest[2], placeRuntime);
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
                const bool heldUse = !brush && !ammoBlocked && live->CanStartUsingHeldItem(wet) &&
                                     (held.name == "minecraft:crossbow" || HeldUseDuration(held, *live) != 0);
                const bool onCooldown = live->HeldItemUseOnCooldown();
                const bool sent = live->Actions().SendUseItemInAir(eyeF, heldUse);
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
            live->bedrockPlayer.EndItemUseOn();
        if (usingItem && !useHeld)
            ReleaseHeldItem(live, held, eyeF);

        if (live && inputManager.Pressed(Action::PickBlock)) {
            entity::Entity picked;
            if (aimHit.kind == AimHit::Kind::Block)
                live->Actions().SendPickBlock(aimHit.bx, aimHit.by, aimHit.bz);
            else if (aimHit.kind == AimHit::Kind::Entity && live->Entities().Find(aimHit.entity, picked))
                live->Actions().SendPickEntity(picked.runtimeId);
        }

        if (live && inputManager.Pressed(Action::SwapOffhand))
            live->Inventory().SwapOffhand();

        if (live && inputManager.Pressed(Action::Drop))
            DropSelected(*live, inputManager.PressedWithControl(Action::Drop));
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
                live->bedrockPlayer.EndItemUseOn();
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
                live->bedrockPlayer.EndItemUseOn();
            StopBreaking(live);
            return;
        }
        UpdateBlockBreaking(f, held, creative);
        std::string targetName;
        if (live && live->BedrockOffhandParity() && !usingItem && aimHit.kind == AimHit::Kind::Block) {
            bool loaded = false;
            const auto id = live->NetLevel().GetBlock(aimHit.bx, aimHit.by, aimHit.bz, loaded);
            if (loaded)
                targetName = blockPalette.Name(id);
        }
        offhandUse = usingItem ? useItemOffhand
                               : offhand::UseOffhand(held, hudState.offhand,
                                                     live && live->BedrockOffhandParity(), targetName);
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
        std::string targetName;
        if (live.BedrockOffhandParity() && !usingItem && aimHit.kind == AimHit::Kind::Block) {
            bool loaded = false;
            const auto id = live.NetLevel().GetBlock(aimHit.bx, aimHit.by, aimHit.bz, loaded);
            if (loaded)
                targetName = blockPalette.Name(id);
        }
        offhandUse = usingItem ? useItemOffhand
                               : offhand::UseOffhand(mainHeld, hudState.offhand, live.BedrockOffhandParity(),
                                                     targetName);
        live.SetUseOffhand(offhandUse);
        const auto& held = offhandUse ? hudState.offhand : mainHeld;
        ReconcileHeldItemUse(held, &live);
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
        const bool eating = (hudState.Survival() || drinkInCreative) && ui::CanEatNow(name, hudState.food);
        blockedFoodUse = ui::IsFood(name) && !eating;
        bool aimInteracts = false;
        bool bowCanDrawHere = aimHit.kind == AimHit::Kind::None;
        if (aimHit.kind == AimHit::Kind::Block) {
            bool loaded = false;
            const uint16_t id = live.NetLevel().GetBlock(aimHit.bx, aimHit.by, aimHit.bz, loaded);
            aimInteracts = !loaded || (blockuse::IsInteractive(blockPalette.Name(id)) && !player.Sneaking());
        } else if (aimHit.kind == AimHit::Kind::Entity) {
            entity::Entity target;
            const bool found = live.Entities().Find(aimHit.entity, target);
            aimInteracts = !found || (frame::IsInteractable(target.type) &&
                                      frame::InteractionTakesUse(target.type, ui::IsFood(name)));
            bowCanDrawHere = found && target.isPlayer;
        }
        // Drawing at a player uses the bow just as aiming into empty space does.
        // Start before movement so the first input reports both use and slowdown.
        const bool bowDraw = use && !usingItem && inputManager.Pressed(Action::Use) &&
                             name == "minecraft:bow" && bowCanDrawHere && !useRestartBlocked &&
                             detail::HasAmmo(hudState, &live, name) && live.CanStartUsingHeldItem(false) &&
                             !live.HeldItemUseOnCooldown();
        const bool shieldUse = live.BedrockOffhandParity() && name == "minecraft:shield" &&
                               live.CanStartUsingHeldItem(false) && !live.HeldItemUseOnCooldown();
        const bool spearUse = bedrock::FindSpear(name) && !useRestartBlocked &&
                              live.CanStartUsingHeldItem(false) && !live.HeldItemUseOnCooldown();
        if (use && !usingItem && (eating || bowDraw || shieldUse || spearUse) && !aimInteracts &&
            inputManager.Pressed(Action::Use) &&
            !dispatchModInteract(abi::InteractKind::UseItem, 0, 0, 0, 0, 0)) {
            const float eye[3] = {static_cast<float>(camera.x), static_cast<float>(camera.y),
                                  static_cast<float>(camera.z)};
            earlyItemUse = live.Actions().SendUseItemInAir(eye, true);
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
            if (brushingBlock) {
                live.bedrockPlayer.EndItemUseOn();
                brushingBlock.reset();
            }
            usingItem = false;
            useConsumed = true;
            if (name.ends_with("_spear"))
                useRestartBlocked = use;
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

    int Player::HeldItemUseTicks() const {
        if (!usingItem)
            return -1;
        const uint64_t now = player.TickCount();
        const uint64_t elapsed = now - std::min(now, useStartTick);
        return static_cast<int>(std::min(elapsed, uint64_t{std::numeric_limits<int>::max()}));
    }

    void Player::UpdateHeldItemMovement(bool active, const std::string& name, GameSession& live) {
        if (live.IsJava() && live.ServerProtocol() == 763) {
            player.SetFovItemUse(active && name == "minecraft:bow", active && name == "minecraft:spyglass");
            player.SetItemSlow(active);
            return;
        }
        const bool shieldSlow =
            (live.IsJava1122() || live.BedrockOffhandParity()) && name == "minecraft:shield";
        CustomItemDef custom;
        const bool customUse = serverBlocks.Item(name, custom) && custom.useTicks > 0;
        player.SetFovItemUse(active && name == "minecraft:bow", active && name == "minecraft:spyglass");
        player.SetItemSlow(active &&
                               (customUse || ui::IsFood(name) || name == "minecraft:potion" ||
                                name == "minecraft:milk_bucket" || name == "minecraft:honey_bottle" ||
                                name == "minecraft:ominous_bottle" || name == "minecraft:bow" ||
                                name == "minecraft:crossbow" || name == "minecraft:trident" ||
                                name == "minecraft:spyglass" || name == "minecraft:brush" || shieldSlow ||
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
                    held.name == "minecraft:potion" ||
                    (live.IsJava1122() && held.name == "minecraft:chorus_fruit"))
                       ? 32
                       : 0;
        }
        if ((held.name == "minecraft:shield" && live.BedrockOffhandParity()) ||
            held.name == "minecraft:brush" || bedrock::FindSpear(held.name))
            return -1; // Retain use until the button is released.
        if (held.name == "minecraft:crossbow")
            return blockuse::VanillaUseTicks(held.name, false, live.HeldItemEnchantLevel(35));
        CustomItemDef custom;
        if (serverBlocks.Item(held.name, custom) && custom.useTicks > 0)
            return custom.useTicks;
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
        if (held.name.ends_with("_spear")) {
            const auto& state = player.State();
            sounds.PlayNamed("item.spear.use", {state.x, state.y, state.z}, 1.0f, 1.0f);
        }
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
        brushingBlock.reset();
        player.SetItemSlow(false);
        player.SetFovItemUse(false, false);
    }

    void Player::ReconcileHeldItemUse(const ui::HudItem& held, GameSession* live) {
        // For the ordinary supported use-item classes, the matched client's
        // relevant-user-data comparison returns true and its continuity check
        // explicitly excludes aux/durability. Count changes refresh the copied
        // stack; only an empty stack cancels it.
        if ((usingItem || useConsumed || repeatAirUse) &&
            (held.Empty() || held.name != useItemName ||
             (!useItemOffhand && hudState.selectedSlot != useItemSlot) || offhandUse != useItemOffhand)) {
            if (live && brushingBlock)
                live->bedrockPlayer.EndItemUseOn();
            StopHeldItemUse();
        }
    }

    bool Player::RainingOnPlayer(GameSession& live) const {
        if (live.World().DimensionId() != 0)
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
        if (live && brushingBlock)
            live->bedrockPlayer.EndItemUseOn();
        StopHeldItemUse();
        if (!live)
            return;
        live->Actions().SendReleaseItem(eye);
        if (held.name == "minecraft:trident")
            player.ReleaseTrident(live->HeldItemEnchantLevel(30), RainingOnPlayer(*live));
    }
}
