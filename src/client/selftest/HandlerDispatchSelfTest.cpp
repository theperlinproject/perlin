#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "network/Stream.hpp"
#include "client/selftest/SelfTests.hpp"
#include "client/selftest/ItemFixtures.hpp"
#include "client/selftest/MovementProtocolFixtures.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "util/Json.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <utility>

#include "client/selftest/HandlerChecks.hpp"
namespace perlin::selftest::handler {
    int failures = 0;

    void Check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            failures++;
        }
    }

}
namespace {
    using namespace perlin::selftest::handler;
    void ProjectilePackets() {
        using namespace perlin;
        GameSession session;
        session.BeginReplayMode("projectile", 7, kBedrockProtocol);
        constexpr int64_t ownerId = (1LL << 54) + 1;
        proto::MetadataDictionaryEntry owner;
        owner.key = proto::MetadataDictionaryEntryKey::OwnerEid;
        owner.type = proto::MetadataDictionaryEntryType::Long;
        owner.value.emplace<4>().emplace<8>(ownerId);
        proto::AddEntityPacket spawn;
        spawn.entityType = "minecraft:arrow";
        spawn.runtimeId = 8;
        spawn.uniqueId = 27;
        spawn.position = {2, 65.5f, 4};
        spawn.velocity = {3, 0, 0};
        spawn.metadata.push_back(owner);
        Inject(session, spawn);
        entity::Entity arrow;
        Check(session.Entities().Find(8, arrow) && arrow.ownerUid == ownerId &&
                  arrow.pos == glm::dvec3(2, 65.5, 4) && arrow.vel == glm::dvec3(3, 0, 0),
              "arrow spawn preserves the full owner ID, origin and velocity");
        proto::EntityEventPacket shake;
        shake.runtimeEntityId = 8;
        shake.eventId = proto::EntityEventPacketEventId::ArrowShake;
        Inject(session, shake);
        Check(session.Entities().Find(8, arrow) && arrow.arrowShakeTicks == 7 && arrow.vel == glm::dvec3(0),
              "impact stops a spawned arrow");
        proto::MotionPredictionHintsPacket hint;
        hint.entityRuntimeId = 8;
        hint.velocity = {-1, 0, 0};
        Inject(session, hint);
        Check(session.Entities().Find(8, arrow) && !arrow.arrowStopped && arrow.arrowShakeTicks == 0 &&
                  arrow.vel == glm::dvec3(-1, 0, 0),
              "a moving hint supersedes the impact");
    }

    struct InventoryRig {
        perlin::GameSession session;
        std::vector<perlin::proto::ItemStackRequest> requests;

        explicit InventoryRig(int protocol = perlin::kBedrockProtocol) {
            using namespace perlin;
            session.BeginReplayMode("inventory", 7, protocol);
            session.SetSentTap([this](uint32_t id, const std::vector<uint8_t>& bytes) {
                if (id != proto::ItemStackRequestPacket::kId)
                    return;
                proto::ItemStackRequestPacket packet;
                net::ReadStream stream(bytes.data(), bytes.size());
                Check(proto::Read(stream, packet) && stream.remaining() == 0,
                      "inventory request encodes fully");
                for (const auto& request : packet.requests)
                    requests.push_back(request);
            });
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry item;
            item.name = "minecraft:arrow";
            item.runtimeId = 5;
            registry.itemstates.push_back(item);
            item.name = "minecraft:saddle";
            item.runtimeId = 6;
            registry.itemstates.push_back(item);
            Inject(session, registry);
        }

        ~InventoryRig() {
            session.SetSentTap({});
        }

        void Open(perlin::proto::WindowType type) {
            perlin::proto::ContainerOpenPacket packet;
            packet.windowId = static_cast<perlin::proto::WindowID>(1);
            packet.windowType = type;
            Inject(session, packet);
        }

        void Store(int window, perlin::proto::ContainerSlotType type, int slot, int count, int stackId) {
            using namespace perlin::proto;
            InventorySlotPacket packet;
            packet.windowId = static_cast<WindowIDVarint>(window);
            packet.container = FullContainerName{};
            packet.container->containerId = type;
            packet.slot = slot;
            packet.item.networkId = type == ContainerSlotType::HorseEquip && slot == 0 ? 6 : 5;
            packet.item.count = static_cast<uint16_t>(count);
            packet.item.hasStackId = true;
            packet.item.stackId = stackId;
            packet.item.extra = ItemExtraDataWithoutBlockingTick{};
            Inject(session, packet);
        }

        // An idle client accepts authoritative corrections starting at its initial request ID.
        void Respond(perlin::proto::ContainerSlotType type, int slot, int count, int stackId,
                     int32_t requestId = -3) {
            using namespace perlin::proto;
            ItemStackResponsePacket packet;
            ItemStackResponsesEntry response;
            response.status = ItemStackResponsesEntryStatus::Ok;
            response.requestId = requestId;
            response.containers.emplace();
            ItemStackResponsesEntryContainersEntry container;
            container.slotType.containerId = type;
            ItemStackResponsesEntryContainersEntrySlotsEntry entry;
            entry.slot = static_cast<uint8_t>(slot);
            entry.hotbarSlot = static_cast<uint8_t>(slot);
            entry.count = static_cast<uint8_t>(count);
            if (count > 0)
                entry.itemStackId = stackId;
            container.slots.push_back(entry);
            response.containers->push_back(container);
            packet.responses.push_back(response);
            Inject(session, packet);
        }
    };
}

namespace perlin::selftest {
    int HandlerDispatch() {
        handler::CheckLoginAndPlayer();
        ProjectilePackets();
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            using C = proto::ContainerSlotType;
            InventoryRig rig(protocol);
            rig.Store(0, C::HotbarAndInventory, 0, 5, 13);
            rig.Store(119, C::Offhand, 0, 7, 26);
            proto::MobEquipmentPacket equipment;
            equipment.runtimeEntityId = 7;
            equipment.windowId = proto::WindowID::Inventory;
            equipment.slot = 0;
            equipment.selectedSlot = 2;
            equipment.item.networkId = 6;
            equipment.item.count = 1;
            equipment.item.hasStackId = true;
            equipment.item.stackId = 77;
            equipment.item.extra = proto::ItemExtraDataWithoutBlockingTick{};
            Inject(rig.session, equipment);
            Check(rig.session.GetInventory().selected == 2 &&
                      rig.session.GetInventory().hotbar[0].name == "minecraft:arrow" &&
                      rig.session.GetInventory().hotbar[0].count == 5,
                  "equipment: local Inventory update selects the slot without replacing item contents");
            equipment.windowId = static_cast<proto::WindowID>(119);
            equipment.selectedSlot = 4;
            Inject(rig.session, equipment);
            Check(rig.session.GetInventory().selected == 2 &&
                      rig.session.GetInventory().hotbar[0].count == 5 &&
                      rig.session.GetInventory().offhand.count == 7,
                  "equipment: local offhand equipment packet changes neither selection nor either hand");
            equipment.windowId = static_cast<proto::WindowID>(1);
            Inject(rig.session, equipment);
            Check(rig.session.GetInventory().selected == 2,
                  "equipment: other local equipment containers do not select the hotbar");
            equipment.windowId = proto::WindowID::Inventory;
            for (uint8_t slot : {uint8_t{9}, uint8_t{255}}) {
                equipment.selectedSlot = slot;
                Inject(rig.session, equipment);
                Check(rig.session.GetInventory().selected == 2,
                      "equipment: invalid selected slot is ignored instead of clamped");
            }
            equipment.runtimeEntityId = 8;
            equipment.selectedSlot = 3;
            Inject(rig.session, equipment);
            Check(rig.session.GetInventory().selected == 2,
                  "equipment: another actor cannot change local selection");
            for (int32_t request : {0, 1, 2, -2, -4}) {
                rig.Respond(C::HotbarAndInventory, 0, 1, 99, request);
                Check(rig.session.GetInventory().hotbar[0].count == 5 && rig.requests.empty(),
                      "inventory response: invalid and legacy IDs do not change ordinary inventory state");
            }
            rig.session.Inventory().ClickSlot(0, false);
            Check(rig.requests.size() == 1 && rig.requests[0].actions.size() == 1 &&
                      rig.requests[0].actions[0].source.stackId == 13,
                  "equipment: the next inventory request retains the authoritative slot's original stack ID");

            GameSession noPlayer;
            equipment.runtimeEntityId = 7;
            Inject(noPlayer, equipment);
            Check(noPlayer.GetInventory().selected == 0,
                  "equipment: no local player means no local selection mutation");

            proto::PlayerHotbarPacket hotbar;
            hotbar.selectedSlot = 6;
            hotbar.windowId = static_cast<proto::WindowID>(119);
            hotbar.selectSlot = true;
            Inject(rig.session, hotbar);
            Check(rig.session.GetInventory().selected == 6,
                  "hotbar: selection accepts the packet's nonzero container identifier");
            for (uint32_t slot : {9u, 255u, 0xffffffffu}) {
                hotbar.selectedSlot = slot;
                Inject(rig.session, hotbar);
                Check(rig.session.GetInventory().selected == 6,
                      "hotbar: invalid unsigned selected slots are ignored instead of clamped");
            }
            hotbar.selectedSlot = 1;
            hotbar.selectSlot = false;
            Inject(rig.session, hotbar);
            Check(rig.session.GetInventory().selected == 6,
                  "hotbar: a packet without shouldSelectSlot cannot change selection");
            hotbar.selectSlot = true;
            Inject(noPlayer, hotbar);
            Check(noPlayer.GetInventory().selected == 0,
                  "hotbar: no local player means no selection mutation");
        }
        {
            using namespace perlin;
            GameSession session;
            session.Entities().AddEntity(9, 90, "minecraft:armor_stand", {}, 0, 0, 0, 0, 1, 0, 0, 0);
            proto::SetEntityDataPacket packet;
            packet.runtimeEntityId = 9;
            auto& tag = packet.metadata.emplace_back();
            tag.key = proto::MetadataDictionaryEntryKey::ScoreTag;
            tag.type = proto::MetadataDictionaryEntryType::String;
            tag.value.emplace<4>().emplace<5>("13.5 ♥\n117ms 0 CPS");
            Inject(session, packet);
            entity::Entity actor;
            Check(session.Entities().Find(9, actor) && actor.scoreTag == "13.5 ♥\n117ms 0 CPS",
                  "score tag: actor metadata preserves the secondary nametag's text and newlines");
            tag.value.emplace<4>().emplace<5>("");
            Inject(session, packet);
            Check(session.Entities().Find(9, actor) && actor.scoreTag.empty(),
                  "score tag: an empty update removes the previous secondary nametag");
        }
        {
            using namespace perlin;
            using namespace proto;
            GameSession session;
            AddPlayerPacket spawn;
            spawn.runtimeId = 91;
            spawn.uniqueId = 910;
            spawn.username = "Visible player";
            MetadataDictionaryEntry tag;
            tag.key = MetadataDictionaryEntryKey::Nametag;
            tag.type = MetadataDictionaryEntryType::String;
            tag.value.emplace<4>().emplace<5>("");
            MetadataDictionaryEntry flags;
            flags.key = MetadataDictionaryEntryKey::Flags;
            flags.type = MetadataDictionaryEntryType::Long;
            flags.value.emplace<1>(0);
            spawn.metadata = {flags, tag};
            Inject(session, spawn);
            entity::Entity actor;
            Check(session.Entities().Find(91, actor) && actor.NameAllowedByMetadata() &&
                      actor.NameTagText() == "Visible player",
                  "nametag: empty spawn metadata does not erase the player username");
            SetEntityDataPacket update;
            update.runtimeEntityId = 91;
            update.metadata = {tag};
            Inject(session, update);
            Check(session.Entities().Find(91, actor) && actor.NameTagText().empty(),
                  "nametag: a subsequent explicit empty update removes the tag");
            tag.value.emplace<4>().emplace<5>("Custom name");
            update.metadata = {tag};
            Inject(session, update);
            Check(session.Entities().Find(91, actor) && actor.NameTagText() == "Custom name",
                  "nametag: explicit name can be restored");
            flags.value.emplace<1>(static_cast<int64_t>(entity::flag::Invisible));
            update.metadata = {flags};
            Inject(session, update);
            Check(session.Entities().Find(91, actor) && actor.HiddenByMetadata() &&
                      !actor.NameAllowedByMetadata(),
                  "nametag: invisible player stays hidden");
            flags.value.emplace<1>(0);
            update.metadata = {flags};
            Inject(session, update);
            Check(session.Entities().Find(91, actor) && actor.NameAllowedByMetadata() &&
                      actor.NameTagText() == "Custom name",
                  "nametag: visibility returns without requiring show-name bits");

            session.Entities().AddEntity(92, 920, "minecraft:armor_stand", {}, 0, 0, 0,
                                         entity::flag::Invisible, 0, 0, 0, 0);
            tag.value.emplace<4>().emplace<5>("Hologram");
            MetadataDictionaryEntry always;
            always.key = MetadataDictionaryEntryKey::AlwaysShowNametag;
            always.type = MetadataDictionaryEntryType::Byte;
            always.value.emplace<4>().emplace<1>(1);
            update.runtimeEntityId = 92;
            update.metadata = {tag, always};
            Inject(session, update);
            Check(session.Entities().Find(92, actor) && actor.HiddenByMetadata() &&
                      actor.NameAllowedByMetadata() && actor.NameTagText() == "Hologram",
                  "nametag: server can display text without displaying an invisible model");
            always.value.emplace<4>().emplace<1>(-1);
            update.metadata = {always};
            Inject(session, update);
            Check(session.Entities().Find(92, actor) && actor.NameAllowedByMetadata(),
                  "nametag: 0xff leaves the dedicated always-show state unchanged");
            always.value.emplace<4>().emplace<1>(0);
            update.metadata = {always};
            Inject(session, update);
            Check(session.Entities().Find(92, actor) && !actor.NameAllowedByMetadata(),
                  "nametag: removing always-show hides a text-only actor's tag");
            session.Entities().AddEntity(92, 921, "minecraft:armor_stand", {}, 0, 0, 0,
                                         entity::flag::Invisible, 0, 0, 0, 0);
            Check(session.Entities().Find(92, actor) && !actor.alwaysShowNameTag.has_value() &&
                      actor.NameTagText().empty(),
                  "nametag: reused runtime ID cannot inherit prior actor's label or display policy");
        }
        {
            perlin::proto::MetadataDictionaryEntry e;
            e.value.emplace<1>(7);
            double d = 0;
            Check(perlin::handlers::MetaNumber(e, d) && d == 7.0, "MetaNumber reads integer metadata");
            Check(perlin::handlers::SaneWorldPos(1, 2, 3), "sane position accepted");
            Check(!perlin::handlers::SaneWorldPos(1e9f, 0, 0), "huge position rejected");
            Check(!perlin::handlers::SaneWorldPos(0, std::nanf(""), 0), "nan rejected");
            perlin::proto::MovePlayerPacket move;
            move.position = {200000, 20000, -200000};
            Check(perlin::handlers::SanePlayerMove(move),
                  "MovePlayer accepts positions beyond the former local limits");
            move.position.x = 33554432.0f;
            Check(!perlin::handlers::SanePlayerMove(move), "MovePlayer position limit is exclusive");
            move.position.x = 0;
            move.headYaw = 33554432.0f;
            Check(perlin::handlers::SanePlayerMove(move), "MovePlayer head yaw limit is inclusive");
            move.headYaw = std::nextafter(move.headYaw, std::numeric_limits<float>::infinity());
            Check(!perlin::handlers::SanePlayerMove(move), "MovePlayer head yaw over the limit is rejected");
            Check(perlin::handlers::EqualsIgnoreCase("AbC", "aBc"), "case-insensitive equal");
            Check(!perlin::handlers::EqualsIgnoreCase("abc", "abd"), "different strings unequal");
            Check(!perlin::handlers::EqualsIgnoreCase("ab", "abc"), "different lengths unequal");
            perlin::proto::Uuid u{};
            u.bytes[0] = 0xab;
            u.bytes[15] = 0x01;
            const std::string key = perlin::handlers::UuidKey(u);
            Check(key.size() == 32 && key.substr(0, 2) == "ab" && key.substr(30) == "01", "uuid key format");
        }
        {
            perlin::GameSession session;
            Check(session.World().Settings().difficulty == 2, "difficulty default");
            perlin::proto::SetDifficultyPacket diff;
            diff.difficulty = 3;
            Inject(session, diff);
            Check(session.World().Settings().difficulty == 3, "level handler: set_difficulty applied");

            perlin::proto::SetPlayerGameTypePacket gt;
            gt.gamemode = static_cast<decltype(gt.gamemode)>(1);
            Inject(session, gt);
            Check(session.GameType() == 1, "player-rule handler: set_player_game_type applied");
            perlin::proto::SetDefaultGameTypePacket defaultMode;
            defaultMode.gamemode = static_cast<decltype(defaultMode.gamemode)>(1);
            Inject(session, defaultMode);
            gt.gamemode = static_cast<decltype(gt.gamemode)>(5);
            Inject(session, gt);
            Check(session.GameType() == 1 && session.Player().MayFly() && session.Player().Instabuild(),
                  "default mode inherits Creative");
            defaultMode.gamemode = static_cast<decltype(defaultMode.gamemode)>(0);
            Inject(session, defaultMode);
            Check(session.GameType() == 0 && !session.Player().MayFly() && !session.Player().Instabuild(),
                  "default mode follows Survival");

            perlin::proto::SetTimePacket t;
            t.time = 6000;
            Inject(session, t);
            int64_t day = 0;
            int ticks = 0;
            Check(session.World().GetTime(day, ticks) && day == 0 && ticks >= 6000 && ticks < 6100,
                  "world-state handler: set_time applied");

            session.InjectIncoming(perlin::proto::SetDifficultyPacket::kId, {});
            Check(session.World().Settings().difficulty == 3, "truncated packet leaves state unchanged");
            session.InjectIncoming(0x7fffffff, {1, 2, 3});
            Check(session.World().Settings().difficulty == 3, "unknown packet id ignored");

            perlin::proto::SetDifficultyPacket again;
            again.difficulty = 0;
            Inject(session, again);
            Check(session.World().Settings().difficulty == 0, "later packet supersedes earlier state");
        }
        {
            using namespace perlin;
            GameSession session;
            session.BeginReplayMode("animation", 7, kBedrockProtocol);
            session.Entities().AddEntity(9, 90, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
            proto::AnimateEntityPacket animation;
            animation.animation = "animation.test.wave";
            animation.stopCondition = "query.any_animation_finished";
            animation.controller = "test";
            animation.nextState = "default";
            animation.blendOutTime = .25f;
            animation.runtimeEntityIds = {90, 7, 9};
            Inject(session, animation);
            entity::Entity actor;
            const auto local = session.Entities().LocalServerAnimations();
            Check(session.Entities().Find(9, actor) && local.size() == 1 && actor.serverAnimations == local,
                  "AnimateEntity is delivered to local and remote actors by runtime ID");
            Check(!local.empty() && local.front()->animation == animation.animation && local.front()->stop &&
                      local.front()->controller == animation.controller &&
                      local.front()->nextState == animation.nextState &&
                      local.front()->blendOutTime == animation.blendOutTime,
                  "AnimateEntity preserves the clip, transition and blend parameters");

            animation.blendOutTime = std::numeric_limits<float>::infinity();
            Inject(session, animation);
            Check(session.Entities().LocalServerAnimations() == local,
                  "AnimateEntity with a nonfinite blend does not replace playback");
        }
        {
            perlin::GameSession session;
            session.Entities().AddItem(7, 70, {1, 2, 3}, "minecraft:stone", 1, 0, 0, false);
            perlin::proto::TakeItemEntityPacket take;
            take.runtimeEntityId = 7;
            take.target = 99;
            Inject(session, take);
            const auto sounds = session.TakeSounds();
            Check(sounds.size() == 1 && sounds[0].name == "pop" &&
                      sounds[0].kind == perlin::GameSession::SoundRequest::Kind::Named,
                  "pickup by another collector pops");
            Check(sounds.size() == 1 && sounds[0].x == 1.0f && sounds[0].y == 2.0f && sounds[0].z == 3.0f,
                  "pickup pop plays at the item");
            perlin::proto::RemoveEntityPacket remove;
            remove.entityIdSelf = 70;
            Inject(session, remove);
            perlin::entity::Entity item;
            Check(session.Entities().Find(7, item), "a collected item outlives its removal while it flies");
        }
        {
            perlin::GameSession session;
            session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
            session.SetPose(1, 64, 3, 20, -5);
            perlin::proto::MovePlayerPacket head;
            head.runtimeId = 7;
            head.mode = perlin::proto::MovePlayerPacketMode::Rotation;
            head.position = {200000, 20000, -200000};
            head.yaw = 120;
            head.pitch = 10;
            head.headYaw = 90;
            head.onGround = true;
            Inject(session, head);
            auto pose = session.Movement().Pose();
            Check(pose.x == 1 && pose.y == 64 && pose.z == 3 && pose.yaw == 20,
                  "OnlyHeadRot does not replace local position or body yaw");
            Check(pose.pitch == 10 && pose.headYaw == 90 && pose.onGround,
                  "OnlyHeadRot applies local head rotation and ground state");
            perlin::GameSession::ServerMotion motion;
            Check(session.TakeServerMotion(motion) && motion.hasRotation && motion.yaw == 20 &&
                      motion.pitch == 10 && !motion.poseChanged && !motion.teleport && !motion.hasVelocity,
                  "OnlyHeadRot updates local pitch without changing body yaw, position, or velocity");
            Check(!session.TakeServerMotion(motion), "OnlyHeadRot queues one rotation update");

            head.pitch = std::numeric_limits<float>::quiet_NaN();
            Inject(session, head);
            Check(session.Movement().Pose().pitch == 10 && !session.TakeServerMotion(motion),
                  "invalid local rotation leaves pose and motion queue unchanged");

            head.pitch = 15;
            head.mode = perlin::proto::MovePlayerPacketMode::Teleport;
            Inject(session, head);
            Check(session.Movement().Pose().x == 1 && !session.TakeServerMotion(motion),
                  "teleport mode without teleport data leaves the player unchanged");
            head.teleport = perlin::proto::MovePlayerPacketTeleport{};
            head.tick = 42;
            Inject(session, head);
            pose = session.Movement().Pose();
            Check(pose.x == 200000 && pose.z == -200000 && pose.yaw == 120 && pose.pitch == 15,
                  "teleport applies valid distant position and full rotation");
            Check(session.TakeServerMotion(motion) && motion.poseChanged && motion.teleport &&
                      motion.filterTravel && motion.hasVelocity && motion.tick == 42,
                  "teleport still queues its existing simulation reset");
            head.position.x = movement::kPositionLimit;
            Inject(session, head);
            Check(session.Movement().Pose().x == 200000 && !session.TakeServerMotion(motion),
                  "out-of-range teleport cannot change pose or queue motion");
            session.SetPose(-200000, 20000, 200000, 30, 5);
            Check(session.Movement().Pose().x == -200000 && session.Movement().Pose().y == 20000,
                  "local pose synchronization accepts valid distant coordinates");
            session.SetPose(movement::kPositionLimit, 64, 0, 30, 5);
            Check(session.Movement().Pose().x == -200000, "out-of-range local pose is rejected");
        }
        {
            perlin::GameSession session;
            session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
            perlin::proto::MovePlayerPacket head;
            head.runtimeId = 7;
            head.mode = perlin::proto::MovePlayerPacketMode::Rotation;
            Inject(session, head);
            Check(!session.Movement().Pose().known,
                  "head rotation cannot manufacture an initial spawn position");
            session.Entities().AddPlayer(8, 80, "remote", "Remote", {5, 64, -7}, 0, 25, 25, 0, "");
            head.runtimeId = 8;
            head.position = {999, 500, 999};
            head.pitch = 15;
            head.yaw = 150;
            head.headYaw = 65;
            Inject(session, head);
            perlin::entity::Entity remote;
            Check(session.Entities().Find(8, remote) && remote.pos.x == 5 && remote.pos.y == 64 &&
                      remote.pos.z == -7 && remote.yaw == 25,
                  "OnlyHeadRot does not move a remote player or replace its body yaw");
            Check(remote.pitch == 15 && remote.headYaw == 65,
                  "OnlyHeadRot updates remote pitch and head yaw");
        }
        {
            perlin::GameSession session;
            session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
            session.SetPose(1, 64, 3, 0, 0);
            perlin::proto::CorrectPlayerMovePredictionPacket correction;
            correction.predictionType =
                perlin::proto::CorrectPlayerMovePredictionPacketPredictionType::Player;
            correction.position = {4, 65.62001f, 6};
            correction.delta = {0.1f, std::numeric_limits<float>::quiet_NaN(), 0};
            correction.tick = 12;
            Inject(session, correction);
            perlin::GameSession::ServerMotion motion;
            Check(session.Movement().Pose().x == 1 && session.Movement().CorrectionCount() == 0 &&
                      !session.TakeServerMotion(motion),
                  "non-finite correction velocity cannot poison local prediction state");
            correction.delta.y = -0.0784f;
            Inject(session, correction);
            Check(session.Movement().Pose().x == 4 && session.Movement().CorrectionCount() == 1 &&
                      session.TakeServerMotion(motion) && motion.correction && motion.tick == 12 &&
                      motion.velocity[1] == -0.0784f,
                  "finite player correction still updates pose and queues velocity replay");

            correction.predictionType =
                perlin::proto::CorrectPlayerMovePredictionPacketPredictionType::Vehicle;
            correction.rotation = {0, 90};
            correction.angularVelocity = std::numeric_limits<float>::infinity();
            Inject(session, correction);
            perlin::GameSession::VehicleCorrection vehicle;
            Check(!session.TakeVehicleCorrection(vehicle), "non-finite vehicle angular velocity is rejected");
            correction.angularVelocity = 0.25f;
            Inject(session, correction);
            Check(session.TakeVehicleCorrection(vehicle) && vehicle.tick == 12 && vehicle.rotation[1] == 90 &&
                      vehicle.angularVelocity == 0.25f,
                  "finite vehicle correction still reaches vehicle prediction");

            perlin::proto::SetEntityMotionPacket knockback;
            knockback.runtimeEntityId = 7;
            knockback.velocity = {std::numeric_limits<float>::infinity(), 0.4f, 0};
            knockback.tick = 13;
            Inject(session, knockback);
            Check(!session.TakeServerMotion(motion), "non-finite local entity motion is rejected");
            knockback.velocity.x = 0.2f;
            Inject(session, knockback);
            Check(session.TakeServerMotion(motion) && motion.stampedVelocity && motion.tick == 13 &&
                      motion.velocity[0] == 0.2f && motion.velocity[1] == 0.4f,
                  "finite knockback retains its tick and velocity");
        }
        {
            using C = proto::ContainerSlotType;
            InventoryRig rig;
            rig.Store(119, C::Offhand, 0, 3, 91);
            rig.Respond(C::Armor, 4, 0, 0);
            rig.Respond(C::Hotbar, perlin::inventory::kOffhand, 0, 0);
            Check(rig.session.GetInventory().offhand.count == 3,
                  "out-of-range armor and hotbar responses cannot clear the offhand slot");
        }
        {
            using C = proto::ContainerSlotType;
            InventoryRig rig;
            rig.Open(proto::WindowType::Container);
            rig.Store(1, C::Container, 0, 12, 50);
            rig.Store(1, C::Cursor, 0, 2, 51);
            rig.Store(1, C::Hotbar, 0, 3, 52);
            const auto view = rig.session.GetInventory();
            Check(view.chest[0].count == 12 && view.cursor.count == 2 && view.hotbar[0].count == 3,
                  "explicit cursor and player inventory updates cannot replace chest contents");
        }
        {
            using C = proto::ContainerSlotType;
            InventoryRig rig;
            proto::VirtualContainerOpenPacket packet;
            packet.windowId = static_cast<decltype(packet.windowId)>(2);
            packet.sessionId = 42;
            packet.title = "Virtual menu";
            packet.content.resize(9);
            Inject(rig.session, packet);
            rig.Store(2, C::VirtualContainer, 0, 7, 88);
            const auto view = rig.session.GetInventory();
            Check(view.chestOpen && view.chestFitRows && view.chestSlots == 9 && view.chest[0].count == 7,
                  "a virtual container retains its own size and contents");
            rig.session.Inventory().ClickSlot(perlin::inventory::kChest0, false);
            Check(rig.requests.size() == 1 && rig.requests[0].actions.size() == 1 &&
                      rig.requests[0].actions[0].source.slotType.containerId == C::VirtualContainer &&
                      rig.requests[0].actions[0].source.stackId == 88 &&
                      rig.requests[0].actions[0].destination.slotType.containerId == C::Cursor,
                  "virtual-container pickup uses its own wire container and stack ID");
        }
        for (const auto type :
             {proto::WindowType::Furnace, proto::WindowType::BlastFurnace, proto::WindowType::Smoker}) {
            using C = proto::ContainerSlotType;
            InventoryRig rig;
            rig.Open(type);
            for (int slot = 0; slot < 3; ++slot)
                rig.Store(1, C::Container, slot, 4, 10 + slot);
            const C ingredient = type == proto::WindowType::BlastFurnace ? C::BlastFurnaceIngredient
                                 : type == proto::WindowType::Smoker     ? C::SmokerIngredient
                                                                         : C::FurnaceIngredient;
            rig.Respond(ingredient, 0, 1, 100);
            rig.Respond(C::FurnaceFuel, 1, 2, 101);
            rig.Respond(C::FurnaceOutput, 2, 3, 102);
            const auto view = rig.session.GetInventory();
            Check(view.chest[0].count == 1 && view.chest[1].count == 2 && view.chest[2].count == 3,
                  "furnace ingredient, fuel and output responses update their own slots");
            rig.session.Inventory().ClickSlot(perlin::inventory::kChest0, false);
            Check(rig.requests.size() == 1 && rig.requests[0].actions.size() == 1 &&
                      rig.requests[0].actions[0].source.slotType.containerId == ingredient &&
                      rig.requests[0].actions[0].source.stackId == 100,
                  "the next furnace action uses the server-confirmed stack ID");
        }
        {
            using C = proto::ContainerSlotType;
            InventoryRig rig;
            rig.Open(proto::WindowType::Horse);
            rig.Store(1, C::HorseEquip, 0, 1, 31);
            rig.Store(1, C::Container, 0, 4, 32);
            rig.Respond(C::HorseEquip, 0, 1, 71);
            rig.Respond(C::Container, 0, 3, 72);
            const auto view = rig.session.GetInventory();
            Check(view.horse[0].count == 1 && view.horse[2].count == 3,
                  "horse equipment and horse chest responses reach separate local slots");
            rig.session.Inventory().ClickSlot(perlin::inventory::kHorse0, false);
            Check(rig.requests.size() == 1 && rig.requests[0].actions.size() == 1 &&
                      rig.requests[0].actions[0].source.stackId == 71,
                  "the next horse action uses the server-confirmed stack ID");
        }
        {
            using C = proto::ContainerSlotType;
            InventoryRig rig;
            rig.Open(proto::WindowType::Horse);
            rig.Store(1, C::HorseEquip, 0, 1, 51);
            rig.session.Inventory().ClickSlot(perlin::inventory::kHorse0, false);
            Check(rig.requests.size() == 1 && rig.session.GetInventory().horse[0].Empty(),
                  "taking horse equipment creates an optimistic request");
            if (!rig.requests.empty()) {
                proto::ItemStackResponsePacket reject;
                proto::ItemStackResponsesEntry response;
                response.status = proto::ItemStackResponsesEntryStatus::Error;
                response.requestId = rig.requests[0].requestId;
                reject.responses.push_back(response);
                Inject(rig.session, reject);
                Check(rig.session.GetInventory().horse[0].count == 1 &&
                          rig.session.GetInventory().cursor.Empty(),
                      "a rejected horse request restores the visible inventory");
                rig.session.Inventory().ClickSlot(perlin::inventory::kHorse0, false);
                Check(rig.requests.size() == 2 && rig.requests[1].actions.size() == 1 &&
                          rig.requests[1].actions[0].source.stackId == 51,
                      "a rejected horse request restores the raw item and stack ID for the next request");
            }
        }
        {
            using C = proto::ContainerSlotType;
            InventoryRig rig;
            rig.Store(0, C::HotbarAndInventory, 0, 1, 81);
            rig.session.previewOffhand = true;
            rig.session.Inventory().SwapOffhand();
            Check(rig.session.GetInventory().offhand.count == 1 && rig.requests.size() == 1 &&
                      rig.requests[0].actions.size() == 1 &&
                      rig.requests[0].actions[0].typeId == proto::ItemStackRequestActionsEntryTypeId::Swap &&
                      rig.requests[0].actions[0].destination.slotType.containerId == C::Offhand,
                  "offhand swap uses an inventory transaction even when preview offhand is enabled");
        }
        {
            GameSession session;
            session.BeginReplayMode("cooldown", 7, kBedrockProtocol);
            std::vector<proto::TransactionUseItem> attempts;
            int cooldownEchoes = 0;
            session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
                if (id == proto::ClientStartItemCooldownPacket::kId)
                    ++cooldownEchoes;
                if (id != proto::InventoryTransactionPacket::kId)
                    return;
                proto::InventoryTransactionPacket packet;
                net::ReadStream stream(bytes.data(), bytes.size());
                Check(proto::Read(stream, packet) && stream.remaining() == 0,
                      "cooldown transaction encodes fully");
                if (const auto* use =
                        std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData))
                    attempts.push_back(*use);
            });
            proto::ItemRegistryPacket registry;
            proto::ItemstatesEntry horn;
            horn.name = "minecraft:goat_horn";
            horn.runtimeId = 21;
            horn.nbt = CooldownItem("unused", 0, "test:incorrect_override").nbt;
            registry.itemstates.push_back(horn);
            registry.itemstates.push_back(CooldownItem("test:first", 22, "test:shared"));
            registry.itemstates.push_back(CooldownItem("test:second", 23, "test:shared"));
            registry.itemstates.push_back(CooldownItem("test:attack", 24, "test:shared", "attack"));
            registry.itemstates.push_back(CooldownItem("minecraft:apple", 25, "food"));
            Inject(session, registry);

            Inject(session, proto::ClientStartItemCooldownPacket{"goat_horn", 3});
            Check(session.ItemCooldownTicks("minecraft:goat_horn") == 3 &&
                      session.ItemUseOnCooldown("minecraft:goat_horn"),
                  "a native item getter's cooldown category takes precedence over component metadata");
            Inject(session, proto::ClientStartItemCooldownPacket{"minecraft:goat_horn", 1});
            Check(session.ItemCooldownTicks("minecraft:goat_horn") == 1,
                  "qualified and unqualified categories replace the same cooldown");
            session.TickItemCooldowns();
            Check(!session.ItemUseOnCooldown("minecraft:goat_horn"),
                  "cooldown expires after its simulation tick");
            Inject(session, proto::ClientStartItemCooldownPacket{"food", 2});
            Check(session.ItemUseOnCooldown("minecraft:apple"),
                  "component cooldown metadata is read for vanilla item registry entries too");
            Inject(session, proto::ClientStartItemCooldownPacket{"test:shared", 2});
            Check(session.ItemUseOnCooldown("test:first") && session.ItemUseOnCooldown("test:second") &&
                      !session.ItemUseOnCooldown("test:attack") &&
                      session.ItemCooldownTicks("test:attack") == 2,
                  "shared categories affect all members while use and attack actions stay distinct");
            session.InjectIncoming(proto::ClientStartItemCooldownPacket::kId, {0x04, 't'});
            Check(session.ItemCooldownTicks("test:first") == 2,
                  "a truncated cooldown cannot reset valid state");
            Check(cooldownEchoes == 0, "received cooldowns are not echoed back to the server");

            proto::InventorySlotPacket held;
            held.windowId = proto::WindowIDVarint::Inventory;
            held.slot = 0;
            held.item.networkId = 22;
            held.item.count = 2;
            held.item.hasStackId = true;
            held.item.stackId = 9;
            Inject(session, held);
            Check(session.HeldItemUseOnCooldown(),
                  "the selected main-hand item resolves its cooldown by network ID");
            proto::InventorySlotPacket offhand = held;
            offhand.windowId = proto::WindowIDVarint::Offhand;
            offhand.item.networkId = 21;
            Inject(session, offhand);
            session.SetUseOffhand(true);
            Check(!session.HeldItemUseOnCooldown(),
                  "the off-hand query does not reuse the main-hand cooldown");
            session.SetUseOffhand(false);
            const float eye[3] = {0, 2, 0};
            Check(session.Actions().SendUseItemInAir(eye, true),
                  "an air-use attempt is sent while the item is on cooldown");
            Check(attempts.size() == 1 &&
                      attempts.back().actionType == proto::TransactionUseItemActionType::ClickAir &&
                      attempts.back().clientCooldownState ==
                          proto::TransactionUseItemClientCooldownState::Off &&
                      attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Failure,
                  "ordinary air attempts preserve the matched client's cooldown and prediction wire states");
            Check(session.GetInventory().hotbar[0].count == 2,
                  "a blocked air use does not consume inventory");
            held.item.blockRuntimeId = 1;
            Inject(session, held);
            session.NetLevel().EnsureChunk(0, 0);
            const int destination[3] = {0, 0, 0};
            const float click[3] = {0.5f, 0.5f, 0.5f};
            Check(!session.Actions().SendUseItemOnBlock(0, 0, 0, 1, click, eye, 2, destination),
                  "a cooling-down held block does not produce a successful placement prediction");
            Check(attempts.size() == 2 &&
                      attempts.back().actionType == proto::TransactionUseItemActionType::ClickBlock &&
                      attempts.back().clientCooldownState ==
                          proto::TransactionUseItemClientCooldownState::Off &&
                      attempts.back().clientPrediction ==
                          proto::TransactionUseItemClientPrediction::Failure &&
                      session.GetInventory().hotbar[0].count == 2,
                  "blocked placement still sends the failure transaction without consuming its item");
            Check(session.Actions().SendUseItemOnBlock(0, 0, 0, 1, click, eye, 1, destination) &&
                      attempts.size() == 3 &&
                      attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Success,
                  "a held-item cooldown does not block the block's own interaction");
            session.TickItemCooldowns();
            Check(session.ItemCooldownTicks("test:first") == 1, "one tick leaves one cooldown tick");
            session.TickItemCooldowns();
            Check(!session.ItemUseOnCooldown("test:first") && !session.ItemUseOnCooldown("test:second"),
                  "all members of a category become usable when the cooldown expires");
            Check(session.Actions().SendUseItemOnBlock(0, 0, 0, 1, click, eye, 2, destination) &&
                      attempts.size() == 4 &&
                      attempts.back().clientPrediction ==
                          proto::TransactionUseItemClientPrediction::Success &&
                      session.GetInventory().hotbar[0].count == 1,
                  "placement resumes and consumes one item after the server cooldown expires");
            Inject(session, proto::ClientStartItemCooldownPacket{"test:shared", 5});
            proto::ItemRegistryPacket replacement;
            replacement.itemstates.push_back(CooldownItem("test:first", 22, "test:changed"));
            Inject(session, replacement);
            Check(!session.ItemUseOnCooldown("test:first") && session.ItemUseOnCooldown("test:second"),
                  "a later registry updates the items it lists and keeps the others' categories");
            Inject(session, registry);
            Check(session.ItemCooldownTicks("test:first") == 5,
                  "registry replacement preserves the player's active category durations");
            Inject(session, proto::ItemRegistryPacket{});
            Check(session.ItemCooldownTicks("test:first") == 5,
                  "an ignored empty registry does not discard cooldown definitions");
            session.SetSentTap({});
        }
        {
            // Some networks resend only their custom items after the player spawns.
            GameSession session;
            session.BeginReplayMode("partial-registry", 7, kBedrockProtocol);
            proto::ItemRegistryPacket full;
            proto::ItemstatesEntry entry;
            entry.name = "minecraft:stone_sword";
            entry.runtimeId = 31;
            full.itemstates.push_back(entry);
            full.itemstates.push_back(CooldownItem("test:knockback_stick", 900, "test:stick"));
            Inject(session, full);
            proto::ItemRegistryPacket customOnly;
            customOnly.itemstates.push_back(CooldownItem("test:knockback_stick", 900, "test:stick"));
            Inject(session, customOnly);
            proto::InventorySlotPacket sword;
            sword.windowId = proto::WindowIDVarint::Inventory;
            sword.slot = 0;
            sword.item.networkId = 31;
            sword.item.count = 1;
            sword.item.hasStackId = true;
            sword.item.stackId = 3;
            Inject(session, sword);
            Check(session.GetInventory().hotbar[0].name == "minecraft:stone_sword",
                  "a registry listing only custom items keeps the vanilla items from the first one");
        }
        if (failures == 0)
            std::puts("handler_dispatch_test: ok");
        return failures == 0 ? 0 : 1;
    }
}
