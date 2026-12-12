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
    namespace {
        class RoutingTestTransport final : public perlin::Transport {
        public:
            std::vector<uint8_t> incoming;
            std::vector<uint8_t> outgoing;
            bool loopback = false;

            void Disconnect() override {
                connected = false;
            }
            bool IsConnected() const override {
                return connected;
            }
            bool IsLocalLoopback() const override {
                return loopback;
            }
            bool SendReliable(const std::vector<uint8_t>& data) override {
                outgoing = data;
                return true;
            }
            bool SendUnreliable(const std::vector<uint8_t>& data) override {
                return SendReliable(data);
            }
            bool TryReceive(std::vector<uint8_t>& out) override {
                out = std::exchange(incoming, {});
                connected = !out.empty();
                return connected;
            }
            std::string LastError() const override {
                return {};
            }
            const perlin::NetherNetServerInfo& Info() const override {
                return info;
            }

        private:
            bool connected = true;
            perlin::NetherNetServerInfo info{.protocol = perlin::kBedrockProtocol,
                                             .version = perlin::kBedrockVersion};
        };

        void EmbeddedLoginWithoutCachedIdentity() {
            using namespace perlin;
            GameSession session;
            auto transport = std::make_unique<RoutingTestTransport>();
            transport->loopback = true;

            proto::NetworkSettingsPacket settings;
            const auto body = net::Encode(settings);
            const uint32_t header = wire::PacketHeader{.id = settings.kId}.Encode();
            wire::WriteVarUint32(transport->incoming,
                                 static_cast<uint32_t>(body.size() + wire::VarUint32Size(header)));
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
            Check(offlineLogin,
                  "embedded solo sends an offline login when Microsoft's cached identity is missing");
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
            skin.geometryData =
                R"({"format_version":"1.12.0","minecraft:geometry":[{"description":)"
                R"({"identifier":"geometry.test.short","texture_width":64,"texture_height":32},)"
                R"("bones":[{"name":"head","pivot":[0,0,0],)"
                R"("cubes":[{"origin":[0,0,0],"size":[8,8,8],"uv":[0,0]}]}]}]})";
            auto converted = handlers::ConvertSkin(skin);
            Check(converted->skinWidth == 64 && converted->skinHeight == 32 &&
                      converted->skinRgba == skin.skinData.data &&
                      converted->geometryJson == skin.geometryData &&
                      converted->geometryName == "geometry.test.short",
                  "custom 64x32 skins preserve the atlas and its geometry UV dimensions");

            skin.geometryData.clear();
            converted = handlers::ConvertSkin(skin);
            Check(converted->geometryName == "geometry.test.short" && converted->skinHeight == 32,
                  "geometry patch naming a resource-pack rig survives without inline geometry");
            const char* classicPatches[] = {
                "",
                "{",
                "{}",
                R"({"geometry":{}})",
                R"({"geometry":{"default":""}})",
                R"({"geometry":{"default":null}})",
                R"({"geometry":{"default":42}})",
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
                    Check(body == std::vector<uint8_t>{3},
                          "replay tap receives only the primary slot's packet");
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
            Check(session.World().Settings().difficulty == 3 && recorded == 1,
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
                session.SetSentTap([&](uint32_t, const std::vector<uint8_t>&) {
                    ++replies;
                });
                UpdateAbilitiesPacket packet;
                packet.entityUniqueId = 71;
                packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(1);
                std::array<proto::AbilityLayers, 6> layers{};
                constexpr uint32_t all = (1u << 1) | (1u << 9) | (1u << 10) | (1u << 11) | (1u << 13) |
                                         (1u << 14) | (1u << 17) | (1u << 19);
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
                    Check(!session.Player().MayFly() && !session.Player().MayMine() &&
                              session.Player().Instabuild() && !session.Player().IsFlying() &&
                              session.NoClip(),
                          "abilities: fixed native layer priority survives every packet order");
                    Check(session.Player().FlySpeed() == .2f && session.Player().WalkSpeed() == .3f &&
                              (protocol == 944 || session.Player().VFlySpeed() == .4f),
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
                Check(session.Player().MayMine() && !session.Player().Instabuild() &&
                          session.Player().FlySpeed() == .6f,
                      "abilities: duplicate layer replaces omitted abilities as well as values");

                packet.abilities = {layers[1]};
                Inject(session, packet);
                Check(session.Player().MayFly() && session.Player().MayMine() && !session.NoClip() &&
                          !session.Player().IsFlying() && !session.Player().Instabuild() &&
                          session.Player().FlySpeed() == .05f && session.Player().WalkSpeed() == .1f,
                      "abilities: replacement packet removes previous overriding layers");
                packet.abilities[0].flySpeed = 0;
                packet.abilities[0].verticalFlySpeed = 0;
                packet.abilities[0].walkSpeed = 0;
                Inject(session, packet);
                Check(session.Player().FlySpeed() == 0 && session.Player().WalkSpeed() == 0 &&
                          (protocol == 944 || session.Player().VFlySpeed() == 0),
                      "abilities: explicit zero speeds remain zero");

                packet.abilities.clear();
                Inject(session, packet);
                Check(session.Player().MayMine() && !session.Player().MayFly() &&
                          !session.Player().IsFlying() && !session.Player().Instabuild() &&
                          !session.NoClip() && session.Player().FlySpeed() == 0 &&
                          session.Player().VFlySpeed() == 0 && session.Player().WalkSpeed() == 0,
                      "abilities: empty update restores permission layer and clears stale speeds");
                packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(0);
                Inject(session, packet);
                Check(!session.Player().MayMine(),
                      "abilities: visitor permission disables mining without a layer");
                packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(3);
                Inject(session, packet);
                Check(!session.Player().MayMine(),
                      "abilities: custom permission does not invent a mining grant");
                packet.permissionLevel = static_cast<decltype(packet.permissionLevel)>(1);
                layers[0].allowed = 1u << 1;
                layers[0].enabled = 0;
                packet.abilities = {layers[0]};
                Inject(session, packet);
                Check(session.Player().MayMine(), "abilities: generated permission Base outranks Cache");

                // Native deserialization maps an unknown layer number to Base.
                replacement.type = static_cast<AbilityLayersType>(65535);
                replacement.allowed = (1u << 10) | (1u << 13);
                replacement.enabled = 1u << 10;
                replacement.flySpeed = .7f;
                packet.abilities = {replacement};
                Inject(session, packet);
                Check(session.Player().MayFly() && !session.Player().MayMine() &&
                          session.Player().FlySpeed() == .7f,
                      "abilities: unknown layer maps to Base and replaces its permission abilities");
                const auto sequence = session.Player().AbilitiesSeq();
                packet.entityUniqueId = 99;
                packet.abilities.clear();
                Inject(session, packet);
                Check(session.Player().MayFly() && session.Player().FlySpeed() == .7f &&
                          session.Player().AbilitiesSeq() == sequence,
                      "abilities: other player update leaves local state untouched");
                packet.entityUniqueId = 0;
                Inject(session, packet);
                Check(session.Player().MayFly() && session.Player().AbilitiesSeq() == sequence,
                      "abilities: zero target is not a broadcast to the local player");
                packet.entityUniqueId = 71;
                auto truncated = net::Encode(packet);
                truncated.pop_back();
                session.InjectIncoming(UpdateAbilitiesPacket::kId, truncated);
                Check(session.Player().MayFly() && session.Player().AbilitiesSeq() == sequence,
                      "abilities: malformed update does not partially clear movement state");

                MovementProtocolTestAccess::ResetPlayerState(session);
                Check(!session.Player().MayFly() && !session.Player().IsFlying() && !session.NoClip() &&
                          !session.Player().Instabuild() && session.Player().MayMine() &&
                          session.Player().FlySpeed() == .05f && session.Player().VFlySpeed() == 1 &&
                          session.Player().WalkSpeed() == .1f,
                      "abilities: transfer reset restores fresh player movement defaults");
                packet.abilities = {replacement};
                Inject(session, packet);
                session.BeginReplayMode("replacement", 8, protocol);
                Check(!session.Player().MayFly() && session.Player().FlySpeed() == .05f &&
                          session.Player().VFlySpeed() == 1 && session.Player().WalkSpeed() == .1f,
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
                Check(
                    events.size() == 2 && events[0].tick == 41 && events[1].tick == 0 &&
                        events[0].attributes.size() == 1 && events[1].attributes.size() == 1 &&
                        events[0].attributes[0].current == .3f && events[1].attributes[0].current == .4f,
                    "attributes: queued local updates preserve stamp, arrival order and independent snapshots");
                Check(events.size() == 2 && events[0].attributes[0].modifiers.size() == 1 &&
                          events[0].attributes[0].modifiers[0].id == modifier.id &&
                          events[0].attributes[0].modifiers[0].amount == .1f &&
                          session.TakeAttributeUpdates().empty(),
                      "attributes: replay events preserve full modifiers and are consumed once");
                Check(!session.Player().CaptureMovementAttribute().known,
                      "attributes: movement updates wait for history comparison before live mutation");
                for (const auto& event : events)
                    session.ApplyAttributeUpdate(event);
                const auto original = session.Player().CaptureMovementAttribute();
                auto replay = original;
                const float sprint = GameSession::PredictedMovementSpeed(replay, true);
                Check(original.known && original.value == .4f && replay.modifiers.size() == 2 &&
                          sprint > original.value &&
                          session.Player().CaptureMovementAttribute().modifiers.size() == 1 &&
                          session.Player().CaptureMovementAttribute().value == .4f,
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
                Check(session.Player().ActorSize() == std::array<float, 2>{2, 5} &&
                          session.Player().Scale() == 2 && session.Player().Sleeping() &&
                          session.Player().Invisible() && session.Player().IsImmobile() &&
                          session.Player().InputLocks() == 512u,
                      "attributes: size, sleeping, visibility and input locks are populated before reset");
                Check(session.TakeFreezeUpdates().size() == 1,
                      "attributes: server freezing update reaches the replay queue");
                auto release = metadata;
                flags.value.emplace<1>(1ll << 5);
                release.metadata = {flags};
                Inject(session, release);
                Check(!session.Player().IsImmobile() && session.Player().InputLocks() == 512u,
                      "clearing immobility leaves explicit input locks active");
                Inject(session, metadata);
                attributes.runtimeEntityId = 7;
                Inject(session, attributes);
                MovementProtocolTestAccess::ResetPlayerState(session);
                Check(
                    session.Player().ActorSize() == std::array<float, 2>{.6f, 1.8f} &&
                        session.Player().Scale() == 1 && !session.Player().Sleeping() &&
                        !session.Player().Invisible() && !session.Player().IsImmobile() &&
                        session.Player().InputLocks() == 0 && !session.Player().MovementAttribute() &&
                        !session.Player().CaptureMovementAttribute().known &&
                        session.PredictedMovementSpeed(false) == .1f &&
                        session.TakeAttributeUpdates().empty() && session.TakeFreezeUpdates().empty() &&
                        (session.Player().ActorFlags()[0] & FlagsMetadataFlags1::AffectedByGravity) != 0,
                    "attributes: player replacement clears old size, flags, modifier history and input restrictions");
                Inject(session, metadata);
                Inject(session, attributes);
                Inject(session, locks);
                session.BeginReplayMode("replacement", 8, protocol);
                Check(session.Player().ActorSize() == std::array<float, 2>{.6f, 1.8f} &&
                          session.Player().InputLocks() == 0 && !session.Player().Sleeping() &&
                          !session.Player().IsImmobile() && !session.Player().MovementAttribute() &&
                          session.TakeAttributeUpdates().empty() && session.TakeFreezeUpdates().empty(),
                      "attributes: replay replacement also clears previous movement metadata");
            }
        }

    }
    void CheckLoginAndPlayer() {
        EmbeddedLoginWithoutCachedIdentity();
        SkinConversion();
        SubClientRouting();
        AbilityLayers();
        PlayerAttributeLifecycle();
    }
}
