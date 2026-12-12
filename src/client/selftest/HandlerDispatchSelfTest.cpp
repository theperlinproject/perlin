#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "network/Stream.hpp"
#include "client/selftest/SelfTests.hpp"
#include "client/selftest/ItemFixtures.hpp"
#include "client/selftest/MovementProtocolFixtures.hpp"
#include "network/PacketHeader.hpp"
#include "util/Json.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <utility>

namespace {
    int failures = 0;

    void Check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            failures++;
        }
    }

    template <class P> void Inject(perlin::GameSession& s, const P& packet) {
        s.InjectIncoming(P::kId, perlin::net::Encode(packet));
    }

    class RoutingTestTransport final : public perlin::Transport {
    public:
        std::vector<uint8_t> incoming;
        std::vector<uint8_t> outgoing;
        bool loopback = false;

        void Disconnect() override { connected = false; }
        bool IsConnected() const override { return connected; }
        bool IsLocalLoopback() const override { return loopback; }
        bool SendReliable(const std::vector<uint8_t>& data) override {
            outgoing = data;
            return true;
        }
        bool SendUnreliable(const std::vector<uint8_t>& data) override { return SendReliable(data); }
        bool TryReceive(std::vector<uint8_t>& out) override {
            out = std::exchange(incoming, {});
            connected = !out.empty();
            return connected;
        }
        std::string LastError() const override { return {}; }
        const perlin::NetherNetServerInfo& Info() const override { return info; }

    private:
        bool connected = true;
        perlin::NetherNetServerInfo info{.protocol = perlin::kBedrockProtocol, .version = perlin::kBedrockVersion};
    };

    void EmbeddedLoginWithoutCachedIdentity() {
        using namespace perlin;
        GameSession session;
        auto transport = std::make_unique<RoutingTestTransport>();
        transport->loopback = true;

        proto::NetworkSettingsPacket settings;
        const auto body = net::Encode(settings);
        const uint32_t header = wire::PacketHeader{.id = settings.kId}.Encode();
        wire::WriteVarUint32(transport->incoming, static_cast<uint32_t>(body.size() + wire::VarUint32Size(header)));
        wire::WriteVarUint32(transport->incoming, header);
        transport->incoming.insert(transport->incoming.end(), body.begin(), body.end());

        session.SetInjectedTransport(std::move(transport));
        session.SetEmbeddedAccountCacheKey("selftest-uncached-microsoft-account");
        bool offlineLogin = false;
        session.SetSentTap([&](uint32_t id, const std::vector<uint8_t>& bytes) {
            if (id != proto::LoginPacket::kId)
                return;
            net::ReadStream stream(bytes.data(), bytes.size());
            proto::LoginPacket login;
            if (proto::Read(stream, login)) {
                if (auto identity = json::Document::Parse(login.tokens.identity))
                    offlineLogin = identity->root()["AuthenticationType"].integer(-1) == 2;
            }
        });
        session.Connect("singleplayer", 1);
        Check(offlineLogin, "embedded solo sends an offline login when Microsoft's cached identity is missing");
        Check(!session.RequestReconnect(), "embedded solo never requests a remote reconnect");
        session.SetSentTap({});
    }

    void SkinConversion() {
        using namespace perlin;
        proto::Skin skin{};
        skin.skinData.width = 64;
        skin.skinData.height = 32;
        skin.skinData.data.resize(64 * 32 * 4);
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x) {
                const size_t i = (y * 64 + x) * 4;
                skin.skinData.data[i] = static_cast<uint8_t>(x);
                skin.skinData.data[i + 1] = static_cast<uint8_t>(y);
                skin.skinData.data[i + 3] = 255;
            }
        skin.skinResourcePack = R"({"geometry":{"default":"geometry.test.short"}})";
        skin.geometryData = R"({"format_version":"1.12.0","minecraft:geometry":[{"description":)"
                            R"({"identifier":"geometry.test.short","texture_width":64,"texture_height":32},)"
                            R"("bones":[{"name":"head","pivot":[0,0,0],)"
                            R"("cubes":[{"origin":[0,0,0],"size":[8,8,8],"uv":[0,0]}]}]}]})";
        auto converted = handlers::ConvertSkin(skin);
        Check(converted->skinWidth == 64 && converted->skinHeight == 32 &&
                  converted->skinRgba == skin.skinData.data &&
                  converted->geometryJson == skin.geometryData && converted->geometryName == "geometry.test.short",
              "custom 64x32 skins preserve the atlas and its geometry UV dimensions");

        skin.geometryData.clear();
        converted = handlers::ConvertSkin(skin);
        Check(converted->geometryName == "geometry.test.short" && converted->skinHeight == 32,
              "geometry patch naming a resource-pack rig survives without inline geometry");
        const char* classicPatches[] = {
            "", "{", "{}", R"({"geometry":{}})", R"({"geometry":{"default":""}})",
            R"({"geometry":{"default":null}})", R"({"geometry":{"default":42}})",
            R"({"geometry":{"default":"geometry.humanoid.custom"}})",
            R"({"geometry":{"default":"geometry.humanoid.customSlim"}})",
        };
        for (const char* patch : classicPatches) {
            skin.skinResourcePack = patch;
            converted = handlers::ConvertSkin(skin);
            Check(converted->skinWidth == 64 && converted->skinHeight == 64 &&
                      converted->skinRgba.size() == 64 * 64 * 4 && converted->legacyUpgraded,
                  "classic 64x32 skins still expand to 64x64");
            if (converted->skinRgba.size() == 64 * 64 * 4) {
                const size_t mirrored = (52 * 64 + 23) * 4;
                Check(converted->skinRgba[mirrored] == 4 && converted->skinRgba[mirrored + 1] == 20,
                      "classic legacy skins still receive mirrored limb texels");
            }
        }

        skin.skinData.height = 64;
        skin.skinData.data.assign(64 * 64 * 4, 0);
        constexpr size_t faceAlpha = (8 * 64 + 8) * 4 + 3;
        constexpr size_t overlayAlpha = (8 * 64 + 40) * 4 + 3;
        for (const char* patch : classicPatches) {
            skin.skinResourcePack = patch;
            converted = handlers::ConvertSkin(skin);
            Check(converted->skinRgba[faceAlpha] == 255 && converted->skinRgba[overlayAlpha] == 0,
                  "missing, empty and classic geometry names repair base alpha without filling overlays");
        }
        skin.skinResourcePack = R"({"geometry":{"default":"geometry.test.short"}})";
        converted = handlers::ConvertSkin(skin);
        Check(converted->skinRgba[faceAlpha] == 0,
              "a nonempty custom geometry name preserves transparent base-layer texels");

        skin.persona = true;
        skin.skinResourcePack = "{}";
        skin.skinData.height = 32;
        skin.skinData.data.resize(64 * 32 * 4);
        converted = handlers::ConvertSkin(skin);
        Check(converted->skinHeight == 32 && converted->skinRgba == skin.skinData.data,
              "persona skins bypass classic atlas conversion and alpha repair");
    }

    void SubClientRouting() {
        using namespace perlin;
        size_t recorded = 0;
        auto transport = std::make_unique<RoutingTestTransport>();
        auto& wireTransport = *transport;
        GameSession session;
        session.SetInjectedTransport(std::move(transport));
        session.SetRecordTap([&](int direction, uint32_t id, const auto& body) {
            if (direction == 0 && id == proto::SetDifficultyPacket::kId) {
                ++recorded;
                Check(body == std::vector<uint8_t>{3}, "replay tap receives only the primary slot's packet");
            }
        });
        static_assert(proto::SetDifficultyPacket::kId == 60 && proto::DisconnectPacket::kId == 5);
        // Difficulty 1 to local slot 1, then difficulty 3 from remote slot 1 to local slot 0.
        // A primary-slot disconnect ends the fixture's handshake.
        wireTransport.incoming = {3, 0xbc, 0x08, 1, 3, 0xbc, 0x20, 3, 3, 5, 0, 1};
        const bool joined = session.Connect("127.0.0.1", 19132);
        const auto disconnect = session.GetDisconnectInfo();
        Check(!joined && disconnect.happened && !disconnect.connectionLost,
              "fixture ends on the primary-slot disconnect");
        Check(session.World().difficulty == 3 && recorded == 1,
              "the addressed player receives its packet after an ignored packet in the same batch");

        if (wireTransport.outgoing.empty()) {
            Check(false, "fixture sends a primary network settings request");
            return;
        }
        wire::Reader sent(wireTransport.outgoing.data(), wireTransport.outgoing.size());
        wire::FramedPacket packet;
        Check(wire::ReadFramedPacket(sent, packet) == wire::PacketReadResult::Packet &&
                  packet.header.id == proto::RequestNetworkSettingsPacket::kId &&
                  packet.header.senderSubClientId == 0 && packet.header.targetSubClientId == 0,
              "primary network settings request uses slot zero in both directions");
    }

    void AbilityLayers() {
        using namespace perlin;
        using namespace perlin::proto;
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            GameSession session;
            session.BeginReplayMode("abilities", 7, protocol);
            MovementProtocolTestAccess::SetUniqueId(session, 71);
            int replies = 0;
            session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) { ++replies; });
            UpdateAbilitiesPacket packet;
            packet.entityUniqueId = 71;
            packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(1);
            std::array<proto::AbilityLayers, 6> layers{};
            constexpr uint32_t all = (1u << 1) | (1u << 9) | (1u << 10) | (1u << 11) |
                                     (1u << 13) | (1u << 14) | (1u << 17) | (1u << 19);
            for (size_t i = 0; i < layers.size(); ++i)
                layers[i].type = static_cast<AbilityLayersType>(i);
            layers[0].allowed = layers[0].enabled = all;
            layers[0].flySpeed = .99f;
            layers[0].verticalFlySpeed = 9;
            layers[0].walkSpeed = .9f;
            layers[1].allowed = all;
            layers[1].enabled = (1u << 1) | (1u << 10);
            layers[1].flySpeed = .05f;
            layers[1].verticalFlySpeed = 1;
            layers[1].walkSpeed = .1f;
            layers[2].allowed = layers[2].enabled = (1u << 9) | (1u << 10) | (1u << 17);
            layers[3].allowed = (1u << 1) | (1u << 11) | (1u << 13);
            layers[3].enabled = 1u << 11;
            layers[3].flySpeed = .2f;
            layers[4].allowed = (1u << 9) | (1u << 14);
            layers[4].walkSpeed = .3f;
            layers[5].allowed = (1u << 10) | (1u << 19);
            layers[5].verticalFlySpeed = .4f;
            std::array<size_t, 6> order{0, 1, 2, 3, 4, 5};
            do {
                packet.abilities.clear();
                for (size_t i : order)
                    packet.abilities.push_back(layers[i]);
                Inject(session, packet);
                Check(!session.MayFly() && !session.MayMine() && session.Instabuild() &&
                          !session.IsFlying() && session.NoClip(),
                      "abilities: fixed native layer priority survives every packet order");
                Check(session.FlySpeed() == .2f && session.WalkSpeed() == .3f &&
                          (protocol == 944 || session.VFlySpeed() == .4f),
                      "abilities: each speed resolves independently from its highest set layer");
            } while (std::next_permutation(order.begin(), order.end()));

            // The second Commands record removes Mine/Instabuild from that
            // layer, exposing Base. It must not merge with the first record.
            packet.abilities.assign(layers.begin(), layers.end());
            proto::AbilityLayers replacement;
            replacement.type = AbilityLayersType::Commands;
            replacement.allowed = 1u << 13;
            replacement.flySpeed = .6f;
            packet.abilities.push_back(replacement);
            Inject(session, packet);
            Check(session.MayMine() && !session.Instabuild() && session.FlySpeed() == .6f,
                  "abilities: duplicate layer replaces omitted abilities as well as values");

            packet.abilities = {layers[1]};
            Inject(session, packet);
            Check(session.MayFly() && session.MayMine() && !session.NoClip() &&
                      !session.IsFlying() && !session.Instabuild() && session.FlySpeed() == .05f &&
                      session.WalkSpeed() == .1f,
                  "abilities: replacement packet removes previous overriding layers");
            packet.abilities[0].flySpeed = 0;
            packet.abilities[0].verticalFlySpeed = 0;
            packet.abilities[0].walkSpeed = 0;
            Inject(session, packet);
            Check(session.FlySpeed() == 0 && session.WalkSpeed() == 0 &&
                      (protocol == 944 || session.VFlySpeed() == 0),
                  "abilities: explicit zero speeds remain zero");

            packet.abilities.clear();
            Inject(session, packet);
            Check(session.MayMine() && !session.MayFly() && !session.IsFlying() &&
                      !session.Instabuild() && !session.NoClip() && session.FlySpeed() == 0 &&
                      session.VFlySpeed() == 0 && session.WalkSpeed() == 0,
                  "abilities: empty update restores permission layer and clears stale speeds");
            packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(0);
            Inject(session, packet);
            Check(!session.MayMine(), "abilities: visitor permission disables mining without a layer");
            packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(3);
            Inject(session, packet);
            Check(!session.MayMine(), "abilities: custom permission does not invent a mining grant");
            packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(1);
            layers[0].allowed = 1u << 1;
            layers[0].enabled = 0;
            packet.abilities = {layers[0]};
            Inject(session, packet);
            Check(session.MayMine(), "abilities: generated permission Base outranks Cache");

            // Native deserialization maps an unknown layer number to Base.
            replacement.type = static_cast<AbilityLayersType>(65535);
            replacement.allowed = (1u << 10) | (1u << 13);
            replacement.enabled = 1u << 10;
            replacement.flySpeed = .7f;
            packet.abilities = {replacement};
            Inject(session, packet);
            Check(session.MayFly() && !session.MayMine() && session.FlySpeed() == .7f,
                  "abilities: unknown layer maps to Base and replaces its permission abilities");
            const auto sequence = session.AbilitiesSeq();
            packet.entityUniqueId = 99;
            packet.abilities.clear();
            Inject(session, packet);
            Check(session.MayFly() && session.FlySpeed() == .7f && session.AbilitiesSeq() == sequence,
                  "abilities: other player update leaves local state untouched");
            packet.entityUniqueId = 0;
            Inject(session, packet);
            Check(session.MayFly() && session.AbilitiesSeq() == sequence,
                  "abilities: zero target is not a broadcast to the local player");
            packet.entityUniqueId = 71;
            auto truncated = net::Encode(packet);
            truncated.pop_back();
            session.InjectIncoming(UpdateAbilitiesPacket::kId, truncated);
            Check(session.MayFly() && session.AbilitiesSeq() == sequence,
                  "abilities: malformed update does not partially clear movement state");

            MovementProtocolTestAccess::ResetPlayerState(session);
            Check(!session.MayFly() && !session.IsFlying() && !session.NoClip() &&
                      !session.Instabuild() && session.MayMine() && session.FlySpeed() == .05f &&
                      session.VFlySpeed() == 1 && session.WalkSpeed() == .1f,
                  "abilities: transfer reset restores fresh player movement defaults");
            packet.abilities = {replacement};
            Inject(session, packet);
            session.BeginReplayMode("replacement", 8, protocol);
            Check(!session.MayFly() && session.FlySpeed() == .05f && session.VFlySpeed() == 1 &&
                      session.WalkSpeed() == .1f,
                  "abilities: replay replacement resets previous player overrides");
            Check(replies == 0, "abilities: server updates and resets emit no unsolicited reply");
            session.SetSentTap({});
        }
    }

    void PlayerAttributeLifecycle() {
        using namespace perlin;
        using namespace perlin::proto;
        for (int protocol : {944, 2193, kBedrockProtocol}) {
            GameSession session;
            session.BeginReplayMode("attributes", 7, protocol);
            UpdateAttributesPacket attributes;
            attributes.runtimeEntityId = 7;
            attributes.tick = 41;
            PlayerAttributesEntry speed;
            speed.name = "minecraft:movement";
            speed.min = speed.defaultMin = 0;
            speed.max = speed.defaultMax = 1;
            speed.current = speed.default_ = .3f;
            PlayerAttributesEntryModifiersEntry modifier;
            modifier.id = "53f4775d-4f51-4327-9e07-7f3929cbe017";
            modifier.name = "Server movement adjustment";
            modifier.amount = .1f;
            modifier.operation = 0;
            modifier.operand = 2;
            modifier.serializable = true;
            speed.modifiers.push_back(modifier);
            attributes.attributes.push_back(speed);
            Inject(session, attributes);
            attributes.tick = 0;
            attributes.attributes[0].current = .4f;
            Inject(session, attributes);
            attributes.runtimeEntityId = 8;
            attributes.tick = 99;
            attributes.attributes[0].current = .9f;
            Inject(session, attributes);
            const auto events = session.TakeAttributeUpdates();
            Check(events.size() == 2 && events[0].tick == 41 && events[1].tick == 0 &&
                      events[0].attributes.size() == 1 && events[1].attributes.size() == 1 &&
                      events[0].attributes[0].current == .3f && events[1].attributes[0].current == .4f,
                  "attributes: queued local updates preserve stamp, arrival order and independent snapshots");
            Check(events.size() == 2 && events[0].attributes[0].modifiers.size() == 1 &&
                      events[0].attributes[0].modifiers[0].id == modifier.id &&
                      events[0].attributes[0].modifiers[0].amount == .1f &&
                      session.TakeAttributeUpdates().empty(),
                  "attributes: replay events preserve full modifiers and are consumed once");
            Check(!session.CaptureMovementAttribute().known,
                  "attributes: movement updates wait for history comparison before live mutation");
            for (const auto& event : events)
                session.ApplyAttributeUpdate(event);
            const auto original = session.CaptureMovementAttribute();
            auto replay = original;
            const float sprint = GameSession::PredictedMovementSpeed(replay, true);
            Check(original.known && original.value == .4f && replay.modifiers.size() == 2 &&
                      sprint > original.value && session.CaptureMovementAttribute().modifiers.size() == 1 &&
                      session.CaptureMovementAttribute().value == .4f,
                  "attributes: replay sprint evaluation does not mutate live server modifier state");

            SetEntityDataPacket metadata;
            metadata.runtimeEntityId = 7;
            metadata.tick = 12;
            const auto number = [&](MetadataDictionaryEntryKey key, float value) {
                MetadataDictionaryEntry entry;
                entry.key = key;
                entry.type = MetadataDictionaryEntryType::Float;
                entry.value.emplace<4>().emplace<4>(value);
                metadata.metadata.push_back(std::move(entry));
            };
            number(MetadataDictionaryEntryKey::Scale, 2);
            number(MetadataDictionaryEntryKey::BoundingboxWidth, 1);
            number(MetadataDictionaryEntryKey::BoundingboxHeight, 2.5f);
            number(MetadataDictionaryEntryKey::FreezingEffectStrength, .75f);
            MetadataDictionaryEntry flags;
            flags.key = MetadataDictionaryEntryKey::Flags;
            flags.type = MetadataDictionaryEntryType::Long;
            flags.value.emplace<1>((1ll << 16) | (1ll << 5));
            metadata.metadata.push_back(flags);
            MetadataDictionaryEntry playerFlags;
            playerFlags.key = MetadataDictionaryEntryKey::PlayerFlags;
            playerFlags.type = MetadataDictionaryEntryType::Int;
            playerFlags.value.emplace<4>().emplace<3>(2);
            metadata.metadata.push_back(playerFlags);
            Inject(session, metadata);
            UpdateClientInputLocksPacket locks;
            locks.locks = 512;
            Inject(session, locks);
            Check(session.ActorSize() == std::array<float, 2>{2, 5} && session.OwnScale() == 2 &&
                      session.Sleeping() && session.Invisible() && session.IsImmobile() && session.InputLocks() == 512u,
                  "attributes: size, sleeping, visibility and input locks are populated before reset");
            Check(session.TakeFreezeUpdates().size() == 1,
                  "attributes: server freezing update reaches the replay queue");
            auto release = metadata;
            flags.value.emplace<1>(1ll << 5);
            release.metadata = {flags};
            Inject(session, release);
            Check(!session.IsImmobile() && session.InputLocks() == 512u,
                  "clearing immobility leaves explicit input locks active");
            Inject(session, metadata);
            attributes.runtimeEntityId = 7;
            Inject(session, attributes);
            MovementProtocolTestAccess::ResetPlayerState(session);
            Check(session.ActorSize() == std::array<float, 2>{.6f, 1.8f} && session.OwnScale() == 1 &&
                      !session.Sleeping() && !session.Invisible() && !session.IsImmobile() && session.InputLocks() == 0 &&
                      !session.MovementAttribute() && !session.CaptureMovementAttribute().known &&
                      session.PredictedMovementSpeed(false) == .1f && session.TakeAttributeUpdates().empty() &&
                      session.TakeFreezeUpdates().empty() &&
                      (session.OwnActorFlags()[0] & FlagsMetadataFlags1::AffectedByGravity) != 0,
                  "attributes: player replacement clears old size, flags, modifier history and input restrictions");
            Inject(session, metadata);
            Inject(session, attributes);
            Inject(session, locks);
            session.BeginReplayMode("replacement", 8, protocol);
            Check(session.ActorSize() == std::array<float, 2>{.6f, 1.8f} && session.InputLocks() == 0 &&
                      !session.Sleeping() && !session.IsImmobile() && !session.MovementAttribute() &&
                      session.TakeAttributeUpdates().empty() && session.TakeFreezeUpdates().empty(),
                  "attributes: replay replacement also clears previous movement metadata");
        }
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
                Check(proto::Read(stream, packet) && stream.remaining() == 0, "inventory request encodes fully");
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

        ~InventoryRig() { session.SetSentTap({}); }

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
    EmbeddedLoginWithoutCachedIdentity();
    SkinConversion();
    SubClientRouting();
    AbilityLayers();
    PlayerAttributeLifecycle();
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
        rig.session.InvClick(0, false);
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
        Check(session.Entities().Find(91, actor) && actor.HiddenByMetadata() && !actor.NameAllowedByMetadata(),
              "nametag: invisible player stays hidden");
        flags.value.emplace<1>(0);
        update.metadata = {flags};
        Inject(session, update);
        Check(session.Entities().Find(91, actor) && actor.NameAllowedByMetadata() && actor.NameTagText() == "Custom name",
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
        Check(session.Entities().Find(92, actor) && actor.HiddenByMetadata() && actor.NameAllowedByMetadata() &&
                  actor.NameTagText() == "Hologram",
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
        Check(session.Entities().Find(92, actor) && !actor.alwaysShowNameTag.has_value() && actor.NameTagText().empty(),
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
        Check(session.World().difficulty == 2, "difficulty default");
        perlin::proto::SetDifficultyPacket diff;
        diff.difficulty = 3;
        Inject(session, diff);
        Check(session.World().difficulty == 3, "level handler: set_difficulty applied");

        perlin::proto::SetPlayerGameTypePacket gt;
        gt.gamemode = static_cast<decltype(gt.gamemode)>(1);
        Inject(session, gt);
        Check(session.GameType() == 1, "player-rule handler: set_player_game_type applied");
        perlin::proto::SetDefaultGameTypePacket defaultMode;
        defaultMode.gamemode = static_cast<decltype(defaultMode.gamemode)>(1);
        Inject(session, defaultMode);
        gt.gamemode = static_cast<decltype(gt.gamemode)>(5);
        Inject(session, gt);
        Check(session.GameType() == 1 && session.MayFly() && session.Instabuild(), "default mode inherits Creative");
        defaultMode.gamemode = static_cast<decltype(defaultMode.gamemode)>(0);
        Inject(session, defaultMode);
        Check(session.GameType() == 0 && !session.MayFly() && !session.Instabuild(), "default mode follows Survival");


        perlin::proto::SetTimePacket t;
        t.time = 6000;
        Inject(session, t);
        int64_t day = 0;
        int ticks = 0;
        Check(session.GetWorldTime(day, ticks) && day == 0 && ticks >= 6000 && ticks < 6100,
              "world-state handler: set_time applied");

        session.InjectIncoming(perlin::proto::SetDifficultyPacket::kId, {});
        Check(session.World().difficulty == 3, "truncated packet leaves state unchanged");
        session.InjectIncoming(0x7fffffff, {1, 2, 3});
        Check(session.World().difficulty == 3, "unknown packet id ignored");

        perlin::proto::SetDifficultyPacket again;
        again.difficulty = 0;
        Inject(session, again);
        Check(session.World().difficulty == 0, "later packet supersedes earlier state");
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
                  local.front()->controller == animation.controller && local.front()->nextState == animation.nextState &&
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
        auto pose = session.GetPose();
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
        Check(session.GetPose().pitch == 10 && !session.TakeServerMotion(motion),
              "invalid local rotation leaves pose and motion queue unchanged");

        head.pitch = 15;
        head.mode = perlin::proto::MovePlayerPacketMode::Teleport;
        Inject(session, head);
        Check(session.GetPose().x == 1 && !session.TakeServerMotion(motion),
              "teleport mode without teleport data leaves the player unchanged");
        head.teleport = perlin::proto::MovePlayerPacketTeleport{};
        head.tick = 42;
        Inject(session, head);
        pose = session.GetPose();
        Check(pose.x == 200000 && pose.z == -200000 && pose.yaw == 120 && pose.pitch == 15,
              "teleport applies valid distant position and full rotation");
        Check(session.TakeServerMotion(motion) && motion.poseChanged && motion.teleport &&
                  motion.filterTravel && motion.hasVelocity && motion.tick == 42,
              "teleport still queues its existing simulation reset");
        head.position.x = movement::kPositionLimit;
        Inject(session, head);
        Check(session.GetPose().x == 200000 && !session.TakeServerMotion(motion),
              "out-of-range teleport cannot change pose or queue motion");
        session.SetPose(-200000, 20000, 200000, 30, 5);
        Check(session.GetPose().x == -200000 && session.GetPose().y == 20000,
              "local pose synchronization accepts valid distant coordinates");
        session.SetPose(movement::kPositionLimit, 64, 0, 30, 5);
        Check(session.GetPose().x == -200000, "out-of-range local pose is rejected");
    }
    {
        perlin::GameSession session;
        session.BeginReplayMode("local", 7, perlin::kBedrockProtocol);
        perlin::proto::MovePlayerPacket head;
        head.runtimeId = 7;
        head.mode = perlin::proto::MovePlayerPacketMode::Rotation;
        Inject(session, head);
        Check(!session.GetPose().known, "head rotation cannot manufacture an initial spawn position");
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
        correction.predictionType = perlin::proto::CorrectPlayerMovePredictionPacketPredictionType::Player;
        correction.position = {4, 65.62001f, 6};
        correction.delta = {0.1f, std::numeric_limits<float>::quiet_NaN(), 0};
        correction.tick = 12;
        Inject(session, correction);
        perlin::GameSession::ServerMotion motion;
        Check(session.GetPose().x == 1 && session.CorrectionCount() == 0 &&
                  !session.TakeServerMotion(motion),
              "non-finite correction velocity cannot poison local prediction state");
        correction.delta.y = -0.0784f;
        Inject(session, correction);
        Check(session.GetPose().x == 4 && session.CorrectionCount() == 1 &&
                  session.TakeServerMotion(motion) && motion.correction && motion.tick == 12 &&
                  motion.velocity[1] == -0.0784f,
              "finite player correction still updates pose and queues velocity replay");

        correction.predictionType = perlin::proto::CorrectPlayerMovePredictionPacketPredictionType::Vehicle;
        correction.rotation = {0, 90};
        correction.angularVelocity = std::numeric_limits<float>::infinity();
        Inject(session, correction);
        perlin::GameSession::VehicleCorrection vehicle;
        Check(!session.TakeVehicleCorrection(vehicle), "non-finite vehicle angular velocity is rejected");
        correction.angularVelocity = 0.25f;
        Inject(session, correction);
        Check(session.TakeVehicleCorrection(vehicle) && vehicle.tick == 12 &&
                  vehicle.rotation[1] == 90 && vehicle.angularVelocity == 0.25f,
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
        rig.Respond(C::Hotbar, GameSession::kInvOffhand, 0, 0);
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
        rig.session.InvClick(GameSession::kInvChest0, false);
        Check(rig.requests.size() == 1 && rig.requests[0].actions.size() == 1 &&
                  rig.requests[0].actions[0].source.slotType.containerId == C::VirtualContainer &&
                  rig.requests[0].actions[0].source.stackId == 88 &&
                  rig.requests[0].actions[0].destination.slotType.containerId == C::Cursor,
              "virtual-container pickup uses its own wire container and stack ID");
    }
    for (const auto type : {proto::WindowType::Furnace, proto::WindowType::BlastFurnace,
                            proto::WindowType::Smoker}) {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Open(type);
        for (int slot = 0; slot < 3; ++slot)
            rig.Store(1, C::Container, slot, 4, 10 + slot);
        const C ingredient = type == proto::WindowType::BlastFurnace ? C::BlastFurnaceIngredient
                             : type == proto::WindowType::Smoker    ? C::SmokerIngredient
                                                                   : C::FurnaceIngredient;
        rig.Respond(ingredient, 0, 1, 100);
        rig.Respond(C::FurnaceFuel, 1, 2, 101);
        rig.Respond(C::FurnaceOutput, 2, 3, 102);
        const auto view = rig.session.GetInventory();
        Check(view.chest[0].count == 1 && view.chest[1].count == 2 && view.chest[2].count == 3,
              "furnace ingredient, fuel and output responses update their own slots");
        rig.session.InvClick(GameSession::kInvChest0, false);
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
        rig.session.InvClick(GameSession::kInvHorse0, false);
        Check(rig.requests.size() == 1 && rig.requests[0].actions.size() == 1 &&
                  rig.requests[0].actions[0].source.stackId == 71,
              "the next horse action uses the server-confirmed stack ID");
    }
    {
        using C = proto::ContainerSlotType;
        InventoryRig rig;
        rig.Open(proto::WindowType::Horse);
        rig.Store(1, C::HorseEquip, 0, 1, 51);
        rig.session.InvClick(GameSession::kInvHorse0, false);
        Check(rig.requests.size() == 1 && rig.session.GetInventory().horse[0].Empty(),
              "taking horse equipment creates an optimistic request");
        if (!rig.requests.empty()) {
            proto::ItemStackResponsePacket reject;
            proto::ItemStackResponsesEntry response;
            response.status = proto::ItemStackResponsesEntryStatus::Error;
            response.requestId = rig.requests[0].requestId;
            reject.responses.push_back(response);
            Inject(rig.session, reject);
            Check(rig.session.GetInventory().horse[0].count == 1 && rig.session.GetInventory().cursor.Empty(),
                  "a rejected horse request restores the visible inventory");
            rig.session.InvClick(GameSession::kInvHorse0, false);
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
        rig.session.SwapOffhand();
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
            Check(proto::Read(stream, packet) && stream.remaining() == 0, "cooldown transaction encodes fully");
            if (const auto* use = std::get_if<proto::TransactionUseItem>(&packet.transaction.transactionData))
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
        Check(!session.ItemUseOnCooldown("minecraft:goat_horn"), "cooldown expires after its simulation tick");
        Inject(session, proto::ClientStartItemCooldownPacket{"food", 2});
        Check(session.ItemUseOnCooldown("minecraft:apple"),
              "component cooldown metadata is read for vanilla item registry entries too");
        Inject(session, proto::ClientStartItemCooldownPacket{"test:shared", 2});
        Check(session.ItemUseOnCooldown("test:first") && session.ItemUseOnCooldown("test:second") &&
                  !session.ItemUseOnCooldown("test:attack") && session.ItemCooldownTicks("test:attack") == 2,
              "shared categories affect all members while use and attack actions stay distinct");
        session.InjectIncoming(proto::ClientStartItemCooldownPacket::kId, {0x04, 't'});
        Check(session.ItemCooldownTicks("test:first") == 2, "a truncated cooldown cannot reset valid state");
        Check(cooldownEchoes == 0, "received cooldowns are not echoed back to the server");

        proto::InventorySlotPacket held;
        held.windowId = proto::WindowIDVarint::Inventory;
        held.slot = 0;
        held.item.networkId = 22;
        held.item.count = 2;
        held.item.hasStackId = true;
        held.item.stackId = 9;
        Inject(session, held);
        Check(session.HeldItemUseOnCooldown(), "the selected main-hand item resolves its cooldown by network ID");
        proto::InventorySlotPacket offhand = held;
        offhand.windowId = proto::WindowIDVarint::Offhand;
        offhand.item.networkId = 21;
        Inject(session, offhand);
        session.SetUseOffhand(true);
        Check(!session.HeldItemUseOnCooldown(), "the off-hand query does not reuse the main-hand cooldown");
        session.SetUseOffhand(false);
        const float eye[3] = {0, 2, 0};
        Check(session.SendUseItemInAir(eye, true), "an air-use attempt is sent while the item is on cooldown");
        Check(attempts.size() == 1 &&
                  attempts.back().actionType == proto::TransactionUseItemActionType::ClickAir &&
                  attempts.back().clientCooldownState == proto::TransactionUseItemClientCooldownState::Off &&
                  attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Failure,
              "ordinary air attempts preserve the matched client's cooldown and prediction wire states");
        Check(session.GetInventory().hotbar[0].count == 2, "a blocked air use does not consume inventory");
        held.item.blockRuntimeId = 1;
        Inject(session, held);
        session.NetLevel().EnsureChunk(0, 0);
        const int destination[3] = {0, 0, 0};
        const float click[3] = {0.5f, 0.5f, 0.5f};
        Check(!session.SendUseItemOnBlock(0, 0, 0, 1, click, eye, 2, destination),
              "a cooling-down held block does not produce a successful placement prediction");
        Check(attempts.size() == 2 &&
                  attempts.back().actionType == proto::TransactionUseItemActionType::ClickBlock &&
                  attempts.back().clientCooldownState == proto::TransactionUseItemClientCooldownState::Off &&
                  attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Failure &&
                  session.GetInventory().hotbar[0].count == 2,
              "blocked placement still sends the failure transaction without consuming its item");
        Check(session.SendUseItemOnBlock(0, 0, 0, 1, click, eye, 1, destination) &&
                  attempts.size() == 3 &&
                  attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Success,
              "a held-item cooldown does not block the block's own interaction");
        session.TickItemCooldowns();
        Check(session.ItemCooldownTicks("test:first") == 1, "one tick leaves one cooldown tick");
        session.TickItemCooldowns();
        Check(!session.ItemUseOnCooldown("test:first") && !session.ItemUseOnCooldown("test:second"),
              "all members of a category become usable when the cooldown expires");
        Check(session.SendUseItemOnBlock(0, 0, 0, 1, click, eye, 2, destination) &&
                  attempts.size() == 4 &&
                  attempts.back().clientPrediction == proto::TransactionUseItemClientPrediction::Success &&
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
