#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/systems/mods/ActorWatch.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/blocks/BucketUse.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/actor/EntityMotion.hpp"
#include "client/systems/actor/SpearTiming.hpp"
#include "client/systems/player/AmmoRules.hpp"
#include "client/systems/player/OffhandRules.hpp"
#include "client/systems/player/InteractionRules.hpp"
#include "client/systems/player/component/bedrock/interaction/AttackInput.hpp"
#include "client/systems/player/component/bedrock/interaction/BreakClock.hpp"
#include "client/systems/player/component/bedrock/interaction/CrossbowCharged.hpp"
#include "client/systems/player/component/bedrock/interaction/EndUseRequest.hpp"
#include "client/systems/player/component/bedrock/interaction/PressAnswered.hpp"
#include "client/systems/player/component/bedrock/interaction/RepeatingUse.hpp"
#include "client/systems/player/component/bedrock/interaction/ServerStoppedUse.hpp"
#include "client/systems/player/component/bedrock/interaction/StartUseRequest.hpp"
#include "client/systems/player/component/bedrock/interaction/StartsOnPress.hpp"
#include "client/systems/player/component/bedrock/interaction/UseClock.hpp"
#include "world/level/ItemRules.hpp"
#include "client/systems/player/component/bedrock/interaction/UseInput.hpp"
#include "client/systems/player/system/bedrock/interaction/ItemUseTick.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "util/Clock.hpp"
#include "util/Log.hpp"
#include "util/Strings.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace perlin::interaction {
    namespace {
        std::array<float, 3> EyeOf(const Camera& camera) {
            return {camera.x, camera.y, camera.z};
        }

        glm::dvec3 PointInBlock(const AimHit& aim) {
            return aim.point - glm::dvec3(aim.bx, aim.by, aim.bz);
        }

        int64_t BuildTime() {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(
                       detail::Clock::now().time_since_epoch())
                .count();
        }

        std::vector<physics::Box> ShapeInCell(uint16_t block, glm::ivec3 cell) {
            if (block == 0)
                return {physics::Box{0, 0, 0, 1, 1, 1}};
            const auto& placed = LevelCollision::ShapeOf(block);
            std::vector<physics::Box> shape(placed.boxes.begin(), placed.boxes.end());
            if (placed.randomOffset) {
                const auto offset = placed.OffsetAt(cell.x, cell.y, cell.z);
                for (auto& box : shape)
                    box = box.Offset(offset.x, offset.y, offset.z);
            }
            return shape;
        }

        // Items, orbs and what flies through the air make room for a block; the rest does not.
        bool KeepsBlocksOut(const entity::Entity& e) {
            static constexpr std::string_view kThings[] = {"armor_stand",   "boat", "chest_boat",
                                                           "cushion",       "tnt",  "ender_crystal",
                                                           "falling_block", "npc"};
            const std::string_view type = str::StripNamespace(e.type);
            return !e.spectator && !e.isItem &&
                   (e.isPlayer || e.attributes.contains("minecraft:health") || type.ends_with("minecart") ||
                    std::ranges::contains(kThings, type));
        }

        template <class Component> std::optional<Component> Take(entt::handle actor) {
            const auto* component = actor.try_get<Component>();
            if (!component)
                return std::nullopt;
            std::optional<Component> taken(*component);
            actor.remove<Component>();
            return taken;
        }
    }

    void Player::ReadButtons(const FrameContext& f) {
        const auto actor = player.Actor();
        const bool listening = input.Captured() && !input.TextMode();
        const bool useHeld = listening && inputManager.IsDown(Action::Use);
        actor.emplace_or_replace<UseInput>(useHeld, inputManager.Pressed(Action::Use));
        actor.emplace_or_replace<AttackInput>(inputManager.IsDown(Action::Attack),
                                              inputManager.Pressed(Action::Attack));
        auto& clock = actor.get_or_emplace<UseClock>();
        if (!useHeld)
            clock.entityUse = false;
        clock.tick = player.TickCount();
        clock.beta = f.live && f.live->World().betaWorld;
        clock.frame = f.frameStart;
    }

    void Player::PassTime(double seconds) {
        const auto actor = player.Actor();
        actor.get_or_emplace<UseClock>().sinceUse += seconds;
        actor.get_or_emplace<BreakClock>().elapsed += seconds;
    }

    void Player::Run(std::span<const ecs::System> systems) {
        ecs::run(systems, *player.Actor().registry());
    }

    void Player::UpdateGameInput(FrameContext& f, const View& frameView) {
        view = frameView;
        auto& live = f.live;
        if (inputManager.Pressed(Action::ToggleHud))
            options.showHud = !options.showHud;
        if (f.localPaused || !(live || view.preview) || !input.Captured() || input.TextMode() ||
            replayPlaying()) {
            LoseInput(f);
            return;
        }
        const bool java = live && live->gameEdition() == SessionEdition::Java;
        if (!java)
            UpdateHotbar(f);
        const auto mode = SessionGameMode(live);
        const bool spectator = mode == ui::GameMode::Spectator;
        const bool creative = mode == ui::GameMode::Creative;
        const ui::HudItem& held = player.Equipped().held();
        if (levelRenderer)
            UpdateTechnicalBlocks(held, creative, live);
        UpdateAim(f, spectator, creative);
        ApplyTouchActions();
        if (live && live->BlockChanges().TakeNamesLearned()) {
            MesherInvalidateCaches();
            live->NetLevel().MarkAllDirty();
        }
        if (java) {
            heldDestroy.Reset();
            heldBuild.Stop();
            Java(*live).finishFrame(java::Of(*live));
            return;
        }
        ReadButtons(f);
        PassTime(f.dt);
        if (spectator) {
            StopHeldBuilding(live);
            return;
        }
        UpdateBlockBreaking(f, held, creative);
        UpdateBlockUse(f, creative);
    }

    void Player::LoseInput(FrameContext& f) {
        auto& live = f.live;
        if (!live || f.localPaused)
            StopItemUse();
        if (live)
            live->Carried().useOffhand = false;
        aimHit = AimHit{};
        StopHeldBuilding(live);
        if (live && replayPlaying())
            PlayRecordedActions(*live);
    }

    void Player::StopHeldBuilding(GameSession* live) {
        heldDestroy.Reset();
        heldBuild.Stop();
        if (live)
            live->Actions().EndItemUseOn();
        StopBreaking(live);
    }

    // Food, bows, shields and spears start here so that the first movement packet reports the use.
    void Player::UpdateEatingAndDrinking(FrameContext& f, GameSession& live) {
        if (live.gameEdition() == SessionEdition::Java) {
            // Minecraft.runTick handles clicks and slot keys in the same tick as movement keys, so
            // this frame's presses are queued before its ticks run.
            auto& clicks = Java(live);
            clicks.presses.beginFrame();
            if (input.Captured() && !input.TextMode() && !replayPlaying()) {
                UpdateHotbar(f);
                clicks.queuePresses(java::Of(live));
            }
            clicks.settleItemUse(java::Of(live));
            return;
        }
        ReadButtons(f);
        const auto& held = SettleHeldUse(&live, UseHand(&live));
        DescribeHeldItem(live, held);
        Run(bedrockItemUse.beforeMovement);
        if (Take<UseRequest>(player.Actor()) &&
            !dispatchModInteract(abi::InteractKind::UseItem, 0, 0, 0, 0, 0) && UseInAir(live, held, true))
            player.Actor().emplace_or_replace<PressAnswered>();
        EndUse(&live);
        SlowForItemUse(&live);
    }

    void Player::UpdateBlockUse(FrameContext& f, bool creative) {
        auto& live = f.live;
        const auto actor = player.Actor();
        const auto& held = SettleHeldUse(live, UseHand(live));
        const Click click = ChooseClick(f, held, creative);
        actor.emplace_or_replace<UseTarget>(click.target);
        Run(bedrockItemUse.afterAim);
        EndUse(live);
        Run(bedrockItemUse.click);
        if (const auto request = Take<UseRequest>(actor))
            AnswerUse(live, held, click, *request);
        if (live && !actor.get<UseInput>().held)
            live->Actions().EndItemUseOn();
        Run(bedrockItemUse.release);
        EndUse(live);
        SlowForItemUse(live);
        if (live)
            PressItemKeys(*live);
    }

    void Player::PressItemKeys(GameSession& live) {
        if (inputManager.Pressed(Action::PickBlock)) {
            entity::Entity picked;
            if (!aimHit.fluidHit && aimHit.kind == AimHit::Kind::Block)
                live.Actions().SendPickBlock(aimHit.bx, aimHit.by, aimHit.bz);
            else if (aimHit.kind == AimHit::Kind::Entity && live.Entities().Find(aimHit.entity, picked))
                live.Actions().SendPickEntity(picked.runtimeId);
        }
        if (inputManager.Pressed(Action::SwapOffhand))
            live.Inventory().SwapOffhand();
        if (inputManager.Pressed(Action::Drop))
            DropSelected(live, inputManager.PressedWithControl(Action::Drop));
    }

    AimHit Player::AimToBuild(FrameContext& f, bool creative, bool& due) {
        const auto& live = f.live;
        const auto button = player.Actor().get<UseInput>();
        if (button.pressed)
            heldBuild.Start(player.TickCount(), aimHit.kind == AimHit::Kind::Block);
        if (!button.held || button.pressed)
            return aimHit;
        const glm::vec3 eye = live ? glm::vec3(player.AimEye()) : glm::vec3(camera.x, camera.y, camera.z);
        heldbuild::Hit hit;
        hit.block = aimHit.kind == AimHit::Kind::Block;
        hit.assist = aimHit.buildAssist;
        hit.target = {{aimHit.bx, aimHit.by, aimHit.bz}, aimHit.face};
        hit.point =
            aimHit.kind != AimHit::Kind::None
                ? glm::vec3(aimHit.point)
                : eye + glm::vec3(AimDirection(f)) *
                            static_cast<float>(PickRange(creative, static_cast<int>(input.ActiveDevice())));
        const auto& state = player.State();
        const glm::vec3 velocity(static_cast<float>(state.vx), static_cast<float>(state.vy),
                                 static_cast<float>(state.vz));
        const auto chosen = heldBuild.Next(
            hit, eye, velocity, player.TickDisplacement(), player.Sneaking(), BuildTime(), player.TickCount(),
            [&](glm::ivec3 p) {
                if (!live)
                    return false;
                bool loaded = false;
                const uint16_t id = live->NetLevel().GetBlock(p.x, p.y, p.z, loaded);
                return loaded && MakesRoom(blockPalette.Registry(), id);
            },
            creative);
        AimHit aim = aimHit;
        due = chosen.has_value();
        if (!chosen) {
            aim.kind = AimHit::Kind::None;
        } else if (!hit.block || chosen->support != hit.target.support || chosen->face != hit.target.face) {
            aim.kind = AimHit::Kind::Block;
            aim.bx = chosen->support.x;
            aim.by = chosen->support.y;
            aim.bz = chosen->support.z;
            aim.face = chosen->face;
            // Bedrock sends the point of the ray, wherever it is, and a corner when it hit nothing.
            if (aimHit.kind == AimHit::Kind::None)
                aim.point = glm::dvec3(chosen->support);
        }
        return aim;
    }

    Player::Click Player::ChooseClick(FrameContext& f, const ui::HudItem& held, bool creative) {
        auto& live = f.live;
        const bool holdsItem = !held.Empty();
        const uint16_t block = BlockInHand(held);
        const bool holdsBlock = block != BlockRegistry::kAir;
        const auto button = player.Actor().get<UseInput>();
        if (!button.held && !button.pressed) {
            heldBuild.Stop();
            return {};
        }
        bool buildDue = false;
        auto& registry = blockPalette.Registry();
        Click click;
        click.block = block;
        click.aim =
            holdsBlock || blockuse::SpawnsEntity(held.name) ? AimToBuild(f, creative, buildDue) : aimHit;
        const auto point = PointInBlock(click.aim);
        const auto buildPoint = heldBuild.ClickPoint(
            point, holdsBlock && std::ranges::any_of(registry.States(block), [](const auto& state) {
                       return heldbuild::TurnsWithClick(state.first);
                   }));
        if (!button.held)
            heldBuild.Stop();
        if (click.aim.kind != AimHit::Kind::Block || !(live || *view.previewLevel))
            return click;

        Level& level = live ? live->NetLevel() : **view.previewLevel;
        const auto nameAt = [&](glm::ivec3 cell) {
            bool loaded = false;
            const uint16_t id = level.GetBlock(cell.x, cell.y, cell.z, loaded);
            return loaded ? registry.Name(id) : std::string();
        };
        const auto airAt = [&](glm::ivec3 at) {
            bool loaded = false;
            const uint16_t id = level.GetBlock(at.x, at.y, at.z, loaded);
            return loaded && id == BlockRegistry::kAir;
        };
        static constexpr glm::ivec3 kBeside[6] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                                  {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
        int clicked[3] = {click.aim.bx, click.aim.by, click.aim.bz};
        const glm::ivec3 cell{clicked[0], clicked[1], clicked[2]};
        const std::string clickedName = nameAt(cell);
        const bool again = !button.pressed;
        const float yaw = live ? live->Movement().pose.yaw : 0;
        // A block or entity answers before the held item's own use. Missing ammunition must not
        // prevent opening a chest.
        const bool usable = blockuse::TakesUse(registry, level.GetBlock(cell.x, cell.y, cell.z), held.name,
                                               holdsBlock, yaw) &&
                            !(again && holdsBlock && heldBuild.BuildsOnUsableBlocks());
        const blockuse::Result result =
            blockuse::Classify(clickedName, usable, nameAt(cell + kBeside[std::clamp(click.aim.face, 0, 5)]),
                               clicked, click.aim.face, holdsItem, false, player.SneakHeld(),
                               live && held.name == "minecraft:brush" && !live->HeldItemUseOnCooldown());
        click.target.use = result.use;
        click.target.cell = {result.dest[0], result.dest[1], result.dest[2]};
        const auto roomToSpawn = [&] {
            const glm::dvec3 low(cell);
            if (blockuse::RidesOnRails(held.name))
                return !EntityInside(live, {low.x, low.y, low.z, low.x + 1, low.y + 1, low.z + 1}, false);
            return airAt(cell + glm::ivec3{0, 1, 0}) && airAt(cell + glm::ivec3{0, 2, 0}) &&
                   !EntityInside(live, {low.x, low.y + 1, low.z, low.x + 1, low.y + 3, low.z + 1}, true);
        };
        if (result.use == blockuse::Use::Nothing && blockuse::SpawnsEntityOn(held.name, clickedName) &&
            roomToSpawn()) {
            click.target.use = blockuse::Use::Spawn;
            click.target.buildDue = buildDue;
        }
        if (holdsBlock && result.use == blockuse::Use::Interact)
            click.target.buildDue = buildDue;
        if (!holdsBlock && result.use == blockuse::Use::Nothing &&
            (!live || MayPlaceOn(*live, held, clickedName)))
            if (const auto bucket = blockuse::UseBucket(registry, level, held.name, cell, click.aim.face)) {
                click.target.use = blockuse::Use::Bucket;
                click.target.cell = bucket->cell;
            }
        if (!holdsBlock || result.use != blockuse::Use::Nothing || (again && !heldBuild.MayBuild()) ||
            (live && !MayPlaceOn(*live, held, clickedName)))
            return click;
        // The server turns a block to where the last movement packet had the player.
        const auto& body = player.State();
        std::array<double, 3> feet{body.x, body.y, body.z};
        if (live && live->Movement().haveLastAuthPos)
            std::ranges::copy(live->Movement().lastAuthPos, feet.begin());
        click.plan = PlanPlacement(registry, block,
                                   {.cell = {cell.x, cell.y, cell.z},
                                    .face = click.aim.face,
                                    .height = buildPoint.y,
                                    .yaw = yaw,
                                    .feet = feet,
                                    .sneaking = player.SneakHeld()},
                                   bedrock::LevelForPlacing(level, live ? live->World().DimensionId() : 0));
        if (click.plan.refused)
            return click;
        click.aim.point += buildPoint - point;
        click.target.use = blockuse::Use::Place;
        click.target.cell = {click.plan.cell[0], click.plan.cell[1], click.plan.cell[2]};
        click.target.buildDue = buildDue;
        const physics::Box standing = physics::BoundingBox(body, player.Sneaking());
        // The aim is as old as the drawn position. A walking player would otherwise put a block on the one
        // that was just left.
        const glm::vec3 moved = player.TickDisplacement();
        if (BuildsInto(click, standing) || BuildsInto(click, standing.Offset(-moved.x, 0, -moved.z)) ||
            (live && BuildsIntoEntity(click, live->Movement().RuntimeId())))
            click.target.use = blockuse::Use::Nothing;
        return click;
    }

    uint16_t Player::BlockInHand(const ui::HudItem& held) const {
        if (held.Empty())
            return BlockRegistry::kAir;
        const int32_t runtime =
            held.blockRuntimeId != 0
                ? blockPalette.PlacementRuntimeId(held.name, static_cast<int32_t>(held.blockRuntimeId))
                : 0;
        return runtime != 0 ? blockPalette.InternRuntime(runtime)
                            : BlockOfItem(blockPalette.Registry(), held.name);
    }

    // In adventure mode an item says itself what it can be placed on.
    bool Player::MayPlaceOn(const GameSession& live, const ui::HudItem& held,
                            const std::string& clicked) const {
        if (SessionGameMode(live) == ui::GameMode::Adventure)
            return ListsDestroyableBlock(held.canPlaceOn, clicked);
        return !live.World().Adventure().immutableWorld;
    }

    bool Player::BuildsInto(const Click& click, const physics::Box& body) const {
        // The server hangs a sign even where its beam meets a body.
        if (blockPalette.Registry().Name(click.block).ends_with("hanging_sign"))
            return false;
        if (click.plan.blocks.empty())
            return heldbuild::OverlapsBody(click.target.cell, ShapeInCell(click.block, click.target.cell),
                                           body);
        const auto placed = std::span(click.plan.blocks).first(click.plan.placedCount);
        return std::ranges::any_of(placed, [&](const PlacedBlock& change) {
            if (change.block == BlockRegistry::kAir)
                return false;
            const auto& [x, y, z] = change.cell;
            const glm::ivec3 cell{x, y, z};
            return heldbuild::OverlapsBody(cell, ShapeInCell(change.block, cell), body);
        });
    }

    bool Player::BuildsIntoEntity(const Click& click, uint64_t self) const {
        return view.entities && std::ranges::any_of(*view.entities, [&](const entity::Entity& e) {
                   if (e.runtimeId == self || e.NoBox() || !KeepsBlocksOut(e))
                       return false;
                   const auto [width, height] = entityRenderer.HitBox(e);
                   const double half = width / 2;
                   const double feet = e.pos.y - entity::motion::VehicleHeight(e);
                   return BuildsInto(click, {e.pos.x - half, feet, e.pos.z - half, e.pos.x + half,
                                             feet + height, e.pos.z + half});
               });
    }

    bool Player::EntityInside(const GameSession* live, const physics::Box& room, bool countItems) const {
        if (physics::BoundingBox(player.State(), player.Sneaking()).Intersects(room))
            return true;
        const uint64_t self = live ? live->Movement().RuntimeId() : 0;
        return view.entities && std::ranges::any_of(*view.entities, [&](const entity::Entity& e) {
                   if (e.runtimeId == self || e.localOnly || e.spectator || (e.isItem && !countItems))
                       return false;
                   const auto [width, height] = entityRenderer.HitBox(e);
                   const double half = width / 2;
                   const double feet = e.pos.y - entity::motion::VehicleHeight(e);
                   return room.Intersects(
                       {e.pos.x - half, feet, e.pos.z - half, e.pos.x + half, feet + height, e.pos.z + half});
               });
    }

    void Player::AnswerUse(GameSession* live, const ui::HudItem& held, const Click& click,
                           UseRequest request) {
        const auto actor = player.Actor();
        // An attack or a use holds the next interaction back, but never a click on a block.
        const bool entityAnswered =
            live && actor.get<UseInput>().pressed && click.aim.kind == AimHit::Kind::Entity &&
            actor.get<UseClock>().airUseReady() && InteractWithEntity(*live, held, click.aim);
        auto& clock = actor.get<UseClock>();
        if (entityAnswered) {
            clock.delayAirUse();
            clock.entityUse = true;
        }
        if (request.click && !entityAnswered && !clock.entityUse)
            UseOnBlock(live, held, click);
        if (request.inAir && !entityAnswered && !clock.entityUse && live && !held.Empty())
            UseHeldInAir(*live, held);
    }

    bool Player::InteractWithEntity(GameSession& live, const ui::HudItem& held, const AimHit& aim) {
        entity::Entity target;
        if (!live.Entities().Find(aim.entity, target) || !frame::IsInteractable(target.type) ||
            (live.Player().InputLocks() & 128u) ||
            dispatchModInteract(abi::InteractKind::InteractEntity, 0, 0, 0, 0, aim.entity))
            return false;
        const float click[3] = {static_cast<float>(aim.point.x), static_cast<float>(aim.point.y),
                                static_cast<float>(aim.point.z)};
        const bool answers = frame::InteractionTakesUse(target.type, ui::IsFood(held.name));
        if (answers) {
            SwingHand();
            live.Actions().SendSwingArm("interact");
        }
        live.Actions().SendInteractEntity(aim.entity, EyeOf(camera).data(), click);
        return answers;
    }

    void Player::UseOnBlock(GameSession* live, const ui::HudItem& held, const Click& click) {
        const auto& [aim, target, block, plan] = click;
        const auto use = target.use;
        const bool pressed = player.Actor().get<UseInput>().pressed;
        const bool holdsBlock = block != BlockRegistry::kAir;
        const bool eatsInstead = use == blockuse::Use::Nothing && !held.Empty() && ui::IsFood(held.name) &&
                                 (!live || CanEat(*live, held.name));
        if (aim.kind != AimHit::Kind::Block || eatsInstead ||
            dispatchModInteract(abi::InteractKind::UseOnBlock, aim.bx, aim.by, aim.bz, aim.face, 0))
            return;
        const auto local = PointInBlock(aim);
        const float point[3] = {static_cast<float>(local.x), static_cast<float>(local.y),
                                static_cast<float>(local.z)};
        const int dest[3] = {target.cell.x, target.cell.y, target.cell.z};
        if (live &&
            !live->Actions().SendUseItemOnBlock(aim.bx, aim.by, aim.bz, aim.face, point, EyeOf(camera).data(),
                                                static_cast<int>(use), dest, !pressed))
            return;
        if (use == blockuse::Use::Brush)
            BeginItemUse(*live, player.Actor().get<HeldItem>().hand, HeldUseDuration(held, *live),
                         target.cell);
        if (live && use == blockuse::Use::Interact && held.name == "minecraft:glowstone")
            bedrock::Of(*live).bedrockPlayer.PredictAnchorCharge(aim.bx, aim.by, aim.bz);
        if (live && use == blockuse::Use::Interact)
            bedrock::Of(*live).bedrockPlayer.PredictSwing(aim.bx, aim.by, aim.bz);
        if (holdsBlock && use == blockuse::Use::Interact)
            heldBuild.Used(BuildTime(), !pressed, local);
        const bool places = use == blockuse::Use::Place;
        if (places && holdsBlock) {
            if (live && live->World().betaWorld && held.count > 1 &&
                SessionGameMode(*live) != ui::GameMode::Creative)
                handRenderer.LowerAfterUse();
            const auto& shape = LevelCollision::ShapeOf(block);
            heldBuild.Built(target.cell,
                            heldbuild::IsSnappable(
                                held.name, std::vector<physics::Box>(shape.boxes.begin(), shape.boxes.end())),
                            BuildTime(), !pressed, local);
        }
        const bool spawns = use == blockuse::Use::Spawn;
        if (spawns)
            heldBuild.Built(target.cell, false, BuildTime(), !pressed, local);
        if (places || use == blockuse::Use::Interact || use == blockuse::Use::Bucket || spawns) {
            if (player.Actor().get<HeldItem>().hand == Hand::Off)
                handRenderer.SwingOffhand();
            else
                handRenderer.Swing(options.hand);
            selfSwing++;
            if (live)
                live->Actions().SendSwingArm(places ? "build" : "interact");
        }
        if (!places || !holdsBlock)
            return;
        if (live)
            bedrock::Of(*live).bedrockPlayer.PredictPlacement(plan);
        if (live && !plan.refused)
            mods::ActorWatch::Get().Add(
                mods::note::Block{target.cell, blockPalette.Registry().Name(block), aim.face, true});
        // The sound of the server is only an echo when this one was heard.
        if (sounds.PlayBlockEvent(blockPalette.Registry().Name(block), "place",
                                  glm::dvec3(target.cell) + 0.5))
            audioDirector.NoteLocalPlace(dest[0], dest[1], dest[2], std::chrono::steady_clock::now());
    }

    bool Player::LineIsOut(const GameSession& live) const {
        const auto self = live.Movement().uniqueId;
        return self != 0 && view.entities &&
               std::ranges::any_of(*view.entities, [&](const entity::Entity& e) {
                   return e.ownerUid == self && e.type == "minecraft:fishing_hook";
               });
    }

    void Player::SwingUsedHand(GameSession& live, const char* source) {
        if (player.Actor().get<HeldItem>().hand == Hand::Off)
            handRenderer.SwingOffhand();
        else
            handRenderer.Swing(options.hand);
        selfSwing++;
        live.Actions().SendSwingArm(source);
    }

    void Player::UseHeldInAir(GameSession& live, const ui::HudItem& held) {
        if (dispatchModInteract(abi::InteractKind::UseItem, 0, 0, 0, 0, 0))
            return;
        const bool pressed = player.Actor().get<UseInput>().pressed;
        if (pressed)
            player.Actor().remove<RepeatingUse>();
        const bool wet =
            held.name == "minecraft:trident" && (player.State().inWater || RainingOnPlayer(live));
        // Food that nobody can eat now is still used, only not eaten: servers open menus with it.
        const bool starts =
            held.name != "minecraft:brush" && (!ui::IsFood(held.name) || CanEat(live, held.name)) &&
            detail::HasAmmo(player.Equipped(), &live, held.name) && live.CanStartUsingHeldItem(wet) &&
            (held.name == "minecraft:crossbow" || HeldUseDuration(held, live) != 0);
        const bool onCooldown = live.HeldItemUseOnCooldown();
        if (!UseInAir(live, held, starts))
            return;
        if (!onCooldown && held.name == "minecraft:firework_rocket") {
            player.UseFirework();
            if (player.Gliding())
                SwingUsedHand(live, "useitem");
        }
        if (!onCooldown && live.gameEdition() == SessionEdition::Bedrock && !live.World().betaWorld &&
            interaction::SoundsLikeThrow(held.name) &&
            !(held.name == "minecraft:fishing_rod" && LineIsOut(live)))
            audioDirector.PlayLocalThrow(glm::dvec3(camera.x, camera.y, camera.z),
                                         std::chrono::steady_clock::now());
        if (ItemInUse())
            return;
        CustomItemDef custom;
        const bool known = serverBlocks.Item(held.name, custom);
        if (!onCooldown && (!live.World().betaWorld || held.name == "minecraft:fishing_rod") &&
            (ThrowSwingsArm(held.name) || (known && custom.throwSwingsArm))) {
            SwingUsedHand(live, held.name == "minecraft:fishing_rod" ? "useitem" : "throwitem");
        }
        if (!pressed)
            return;
        const bool throwable = RepeatsAirUse(held.name) || (known && custom.repeatsAirUse);
        const auto& inventory = live.Carried().inventory;
        const auto& remaining = player.Actor().get<HeldItem>().hand == Hand::Off
                                    ? inventory.offhand
                                    : inventory.hotbar[std::clamp(inventory.selected, 0, 8)];
        movement::setFlag<RepeatingUse>(*player.Actor().registry(), player.Actor(),
                                        throwable && !remaining.Empty() && remaining.name == held.name);
    }

    bool Player::UseInAir(GameSession& live, const ui::HudItem& held, bool starts) {
        if (live.World().betaWorld)
            starts = false;
        player.Actor().get<UseClock>().delayAirUse();
        const bool onCooldown = live.HeldItemUseOnCooldown();
        if (!live.Actions().SendUseItemInAir(EyeOf(camera).data(), starts))
            return false;
        if (live.World().betaWorld && !onCooldown &&
            (worldgen::BetaHealing(held.name, 0) > 0 || held.name == "minecraft:egg" ||
             held.name == "minecraft:snowball"))
            handRenderer.LowerAfterUse();
        if (starts && !onCooldown)
            BeginItemUse(live, player.Actor().get<HeldItem>().hand, HeldUseDuration(held, live));
        return true;
    }

    Hand Player::UseHand(GameSession* live) const {
        if (const auto* use = ItemInUse())
            return use->item.hand;
        const bool parity = live && live->Carried().offhandParity;
        std::string targetName;
        if (parity && aimHit.kind == AimHit::Kind::Block) {
            bool loaded = false;
            const auto id = live->NetLevel().GetBlock(aimHit.bx, aimHit.by, aimHit.bz, loaded);
            if (loaded)
                targetName = blockPalette.Registry().Name(id);
        }
        return offhand::UseOffhand(player.Equipped().held(), player.Equipped().offhand, parity, targetName)
                   ? Hand::Off
                   : Hand::Main;
    }

    void Player::HoldItem(Hand hand) {
        const auto& equipment = player.Equipped();
        const auto& item = equipment.inHand(hand == Hand::Off);
        const std::string_view name = item.Empty() ? std::string_view{} : std::string_view{item.name};
        const auto actor = player.Actor();
        const auto* known = actor.try_get<HeldItem>();
        if (!known || known->name != name || known->slot != equipment.selected || known->hand != hand)
            actor.emplace_or_replace<HeldItem>(std::string(name), equipment.selected, hand);
    }

    const ui::HudItem& Player::SettleHeldUse(GameSession* live, Hand hand) {
        if (live)
            live->Carried().useOffhand = hand == Hand::Off;
        HoldItem(hand);
        Run(settleUse);
        EndUse(live);
        return player.Equipped().inHand(hand == Hand::Off);
    }

    void Player::DescribeHeldItem(GameSession& live, const ui::HudItem& held) {
        const auto set = [&]<class Flag>(Flag, bool on) {
            movement::setFlag<Flag>(*player.Actor().registry(), player.Actor(), on);
        };
        set(StartsOnPress{}, StartsBeforeMovement(live, held.name));
        set(ServerStoppedUse{}, live.Player().TakeServerStoppedUsingItem());
        // The event can precede the inventory update that loads the crossbow.
        set(CrossbowCharged{}, live.HeldItemIsChargedCrossbow() && live.Player().TakeChargedItemUseReset());
    }

    bool Player::CanEat(const GameSession& live, const std::string& name) const {
        const auto mode = SessionGameMode(live);
        const bool may =
            mode == ui::GameMode::Creative ? name == "minecraft:potion" : mode != ui::GameMode::Spectator;
        return may && ui::CanEatNow(name, live.World().betaWorld
                                              ? 0
                                              : static_cast<int>(std::lround(live.Player().vitals.hunger)));
    }

    bool Player::AimTakesUse(GameSession& live, const std::string& name) const {
        if (aimHit.kind == AimHit::Kind::Block) {
            bool loaded = false;
            const uint16_t id = live.NetLevel().GetBlock(aimHit.bx, aimHit.by, aimHit.bz, loaded);
            return !loaded ||
                   (!player.Sneaking() && blockuse::TakesUse(blockPalette.Registry(), id, name, false, 0));
        }
        if (aimHit.kind == AimHit::Kind::Entity) {
            entity::Entity target;
            return !live.Entities().Find(aimHit.entity, target) ||
                   (frame::IsInteractable(target.type) &&
                    frame::InteractionTakesUse(target.type, ui::IsFood(name)));
        }
        return false;
    }

    bool Player::StartsBeforeMovement(GameSession& live, const std::string& name) const {
        if (AimTakesUse(live, name))
            return false;
        if (CanEat(live, name))
            return true;
        if (!live.CanStartUsingHeldItem(false) || live.HeldItemUseOnCooldown())
            return false;
        if (name == "minecraft:shield")
            return live.Carried().offhandParity;
        if (name == "minecraft:bow") {
            // Drawing at a player uses the bow just as aiming into empty space does.
            entity::Entity target;
            const bool clear = aimHit.kind == AimHit::Kind::None ||
                               (aimHit.kind == AimHit::Kind::Entity &&
                                live.Entities().Find(aimHit.entity, target) && target.isPlayer);
            return clear && detail::HasAmmo(player.Equipped(), &live, name);
        }
        return bedrock::FindSpear(name) != nullptr;
    }

    const UsingItem* Player::ItemInUse() const {
        return player.Actor().try_get<UsingItem>();
    }

    bool Player::UsesOffhand() const {
        const auto* use = ItemInUse();
        return use && use->item.hand == Hand::Off;
    }

    int Player::HeldItemUseTicks() const {
        const auto* use = ItemInUse();
        return use ? use->ticks(player.TickCount()) : -1;
    }

    void Player::SlowForItemUse(const GameSession* live) {
        const auto* use = ItemInUse();
        if (!use || !live) {
            player.SetFovItemUse(false, false);
            player.SetItemSlow(false);
            return;
        }
        const std::string& name = use->item.name;
        player.SetFovItemUse(name == "minecraft:bow", name == "minecraft:spyglass");
        if (live->Rules().everyUseSlows) {
            player.SetItemSlow(true);
            return;
        }
        CustomItemDef custom;
        const bool customUse = serverBlocks.Item(name, custom) && custom.useTicks > 0;
        const bool slows = customUse || ui::IsFood(name) || name == "minecraft:potion" ||
                           name == "minecraft:milk_bucket" || name == "minecraft:honey_bottle" ||
                           name == "minecraft:ominous_bottle" || name == "minecraft:bow" ||
                           name == "minecraft:crossbow" || name == "minecraft:trident" ||
                           name == "minecraft:spyglass" || name == "minecraft:brush" ||
                           (live->Carried().offhandParity && name == "minecraft:shield");
        player.SetItemSlow(slows, 0, false, customUse ? custom.useMovementModifier : 0.35f);
    }

    int Player::HeldUseDuration(const ui::HudItem& held, const GameSession& live) const {
        if ((held.name == "minecraft:shield" && live.Carried().offhandParity) ||
            held.name == "minecraft:brush" || bedrock::FindSpear(held.name))
            return kUseUntilReleased;
        if (held.name == "minecraft:crossbow")
            return items::useTicks(items::find(held.name), live.HeldItemEnchantLevel(35));
        CustomItemDef custom;
        if (serverBlocks.Item(held.name, custom) && custom.useTicks > 0)
            return custom.useTicks;
        return items::find(held.name).useTicks;
    }

    void Player::BeginItemUse(GameSession& live, Hand hand, int duration,
                              std::optional<glm::ivec3> brushedBlock) {
        live.Player().PredictItemUseStart();
        HoldItem(hand);
        const auto actor = player.Actor();
        const auto& item = actor.get<HeldItem>();
        const bool spear = item.name.ends_with("_spear");
        actor.emplace_or_replace<StartUseRequest>(
            UsingItem{item, player.TickCount(), duration, spear, brushedBlock});
        Run(startUse);
        Log("item", "started using {}", item.name);
        player.BeginItemUse();
        if (spear) {
            const auto& state = player.State();
            sounds.PlayNamed("item.spear.use", {state.x, state.y, state.z}, 1.0f, 1.0f);
        }
        SlowForItemUse(&live);
    }

    void Player::StopItemUse() {
        player.Actor().emplace_or_replace<EndUseRequest>(EndUseRequest::Cancel);
        Run(endUse);
        SlowForItemUse(nullptr);
    }

    void Player::ReleaseItemUse(GameSession& live) {
        player.Actor().emplace_or_replace<EndUseRequest>(EndUseRequest::Release);
        EndUse(&live);
        SlowForItemUse(&live);
    }

    void Player::EndUse(GameSession* live) {
        const auto* request = player.Actor().try_get<EndUseRequest>();
        if (!request)
            return;
        if (live)
            live->Player().PredictItemUseEnd();
        const auto* use = ItemInUse();
        if (use && live) {
            if (use->brushedBlock)
                live->Actions().EndItemUseOn();
            if (*request == EndUseRequest::Release) {
                live->Actions().SendReleaseItem(EyeOf(camera).data());
                if (use->item.name == "minecraft:trident")
                    player.ReleaseTrident(live->HeldItemEnchantLevel(30), RainingOnPlayer(*live));
            }
            if (*request == EndUseRequest::Complete)
                Log("item", "finished using {} after {} ticks", use->item.name, HeldItemUseTicks());
        }
        Run(endUse);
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
}
