#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    std::string GameSession::BrandFrom(const std::string& engine, const std::string& gameVersion) {
        const auto trim = [](const std::string& v) {
            const size_t a = v.find_first_not_of(" \t\r\n");
            if (a == std::string::npos)
                return std::string();
            return v.substr(a, v.find_last_not_of(" \t\r\n") - a + 1);
        };
        const auto numeric = [](const std::string& v) {
            if (v.empty())
                return false;
            for (char c : v)
                if (!((c >= '0' && c <= '9') || c == '.'))
                    return false;
            return true;
        };
        const std::string e = trim(engine);
        bool letters = false;
        for (char c : e)
            letters = letters || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (letters) {
            std::string lower;
            for (char c : e)
                lower += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            if (lower == "vanilla" || lower == "bedrock" || lower == "bds" || lower == "minecraft" ||
                lower == "bedrock dedicated server")
                return "vanilla";
            return e;
        }
        if (numeric(trim(gameVersion)) && (e.empty() || numeric(e)))
            return "vanilla";
        return "custom";
    }

    void GameSession::RegisterSessionHandlers() {
        On<NetworkSettingsPacket>([this](const NetworkSettingsPacket& p) {
            bedrockSession.ConfigureCompression(p.compressionThreshold,
                                                static_cast<uint16_t>(p.compressionAlgorithm));
            Log("bedrock", "NetworkSettings threshold={} algorithm={}", p.compressionThreshold,
                bedrockSession.compressAlgorithm);
            if (!SendLogin()) {
                lastError = "failed to send Login";
                state = State::Failed;
            } else {
                state = State::WaitingPlayStatus;
            }
        });

        On<PlayStatusPacket>([this](const PlayStatusPacket& p) {
            Log("bedrock", "PlayStatus {}", static_cast<int>(p.status));
            using Kind = session::PlayStatusKind;
            const Kind kind = p.status == PlayStatusPacketStatus::LoginSuccess   ? Kind::LoginSuccess
                              : p.status == PlayStatusPacketStatus::FailedClient ? Kind::FailedClient
                              : p.status == PlayStatusPacketStatus::FailedSpawn  ? Kind::FailedSpawn
                              : p.status == PlayStatusPacketStatus::PlayerSpawn  ? Kind::PlayerSpawn
                                                                                 : Kind::Other;
            const auto phase = state == State::WaitingNetworkSettings ? session::Phase::WaitingNetworkSettings
                               : state == State::WaitingPlayStatus    ? session::Phase::WaitingPlayStatus
                               : state == State::InGame               ? session::Phase::InGame
                                                                      : session::Phase::Other;
            const auto decision = session::DecidePlayStatus(kind, static_cast<int>(p.status), phase,
                                                            loadProgress.cacheStatusSent);
            using Action = session::PlayStatusDecision::Action;
            switch (decision.action) {
            case Action::Fail:
                connectionState.loginRejection = decision.loginRejection;
                lastError = decision.error;
                if (decision.outdated != session::OutdatedSide::None)
                    SetOutdated(decision.outdated == session::OutdatedSide::Client ? 1 : 2);
                state = State::Failed;
                break;
            case Action::SendCacheStatus:
                SendClientCacheStatus();
                loadProgress.cacheStatusSent = true;
                break;
            case Action::EnterGame:
                if (session::BeginsSpawnCycle(loadProgress.spawnSeen, loadProgress.initializedSent.load())) {
                    loadProgress.repeatSpawn = loadProgress.initializedSent.load();
                    loadProgress.initializedSent = false;
                    loadProgress.spawnPlacementPending = false;
                    loadProgress.spawnSeen = true;
                    loadProgress.spawnAt = std::chrono::steady_clock::now();
                    Log("bedrock", "PlayerSpawn -> waiting for local terrain before initialising (repeat={})",
                        loadProgress.repeatSpawn);
                }
                state = State::InGame;
                break;
            case Action::Ignore:
                break;
            }
        });

        On<DisconnectPacket>([this](const DisconnectPacket& p) {
            connectionState.loginRejection = session::OutdatedSide::None;
            if (p.reason == DisconnectFailReason::OutdatedClient && !loadProgress.cacheStatusSent &&
                (state == State::WaitingNetworkSettings || state == State::WaitingPlayStatus))
                connectionState.loginRejection = session::OutdatedSide::Client;
            lastError = session::DescribeDisconnect(static_cast<int>(p.reason), p.message);
            Log("bedrock", "{}", lastError);
            SetDisconnectInfo(static_cast<int>(p.reason), p.message, false);
            if (p.reason == DisconnectFailReason::OutdatedClient ||
                p.reason == DisconnectFailReason::OutdatedServer ||
                p.reason == DisconnectFailReason::VersionMismatch)
                SetOutdated(p.reason == DisconnectFailReason::OutdatedClient   ? 1
                            : p.reason == DisconnectFailReason::OutdatedServer ? 2
                                                                               : 0);
            state = State::Failed;
        });

        On<ServerToClientHandshakePacket>([this](const ServerToClientHandshakePacket&) {
            // NetherNet already provides DTLS protection.
            Log("bedrock", "ServerToClientHandshake over NetherNet -> replying without encryption");
            Send(ClientToServerHandshakePacket{});
        });

        On<ResourcePacksInfoPacket>([this](const ResourcePacksInfoPacket& info) {
            Log("bedrock", "ResourcePacksInfo ({} packs)", info.texturePacks.size());
            state = State::ResourcePacks;
            std::vector<std::string> wanted = connectionState.packs.Plan(info.texturePacks);
            if (wanted.empty()) {
                connectionState.packs.MountAll();
                i18n::Lang::Get().Invalidate();
                SendResourcePackResponse(PackStatus::HaveAllPacks);
            } else {
                connectionState.packsExpected = wanted.size();
                proto::ResourcePackClientResponsePacket ask;
                ask.responseStatus = PackStatus::SendPacks;
                ask.responseStatusName = "downloading";
                ask.resourcepackids = wanted;
                Log("bedrock", "asking the server for {} resource pack(s)", wanted.size());
                Send(ask);
            }
        });

        OnPartial<TextPacket>([this](const TextPacket& t) {
            const int type = static_cast<int>(t.type);
            if (type == 3 || type == 4 || type == 5)
                return;
            const std::string line =
                ui::FormatTextPacket(type, t.needsTranslation, t.sourceName, t.message, t.parameters);
            if (line.empty())
                return;
            Log("chat", "{}", line);
            PushChat(line);
        });
        OnPartial<CommandOutputPacket>([this](const CommandOutputPacket& c) {
            for (const auto& e : c.output) {
                // A rawtext payload replaces the message and its parameters.
                const std::string line = e.rawMessage
                                             ? ui::FormatRawText(*e.rawMessage)
                                             : ui::FormatCommandOutput(e.messageId, e.success, e.parameters);
                if (!line.empty())
                    PushChat(line);
            }
        });
        // Player chat a server routes through Mojang Managed Chat. Show the
        // redacted text when the chat service redacted it, with the server's
        // decoration around the name and message.
        OnPartial<ChatPacket>([this](const ChatPacket& c) {
            const auto& signedChat = c.signedChat;
            const std::string& text =
                signedChat.redactedText.empty() ? signedChat.scanText : signedChat.redactedText;
            if (text.empty())
                return;
            std::string line;
            if (c.formatting && (c.formatting->namePrefix || c.formatting->namePostfix ||
                                 c.formatting->messagePrefix || c.formatting->messagePostfix)) {
                const auto& f = *c.formatting;
                line = f.namePrefix.value_or("") + signedChat.authorName + f.namePostfix.value_or("") +
                       f.messagePrefix.value_or("") + text + f.messagePostfix.value_or("");
            } else {
                line = ui::FormatTextPacket(static_cast<int>(TextPacketType::Chat), false,
                                            signedChat.authorName, text, {});
            }
            if (line.empty())
                return;
            Log("chat", "{}", line);
            PushChat(line);
        });

        On<ResourcePackDataInfoPacket>([this](const ResourcePackDataInfoPacket& info) {
            const auto step = connectionState.packs.OnDataInfo(info);
            if (step.step == PackDownloader::Step::RequestChunk) {
                for (const uint32_t index : step.chunks)
                    if (!Send(proto::ResourcePackChunkRequestPacket{.packId = step.packId,
                                                                    .chunkIndex = index}))
                        Log("packs", "could not send request for chunk {} of {}", index, step.packId);
            } else if (step.step == PackDownloader::Step::Failed) {
                lastError = "resource pack download failed: " + step.message;
                state = State::Failed;
            } else if (step.step == PackDownloader::Step::PackDone) {
                for (const uint32_t index : step.chunks)
                    if (!Send(proto::ResourcePackChunkRequestPacket{.packId = step.nextPackId,
                                                                    .chunkIndex = index}))
                        Log("packs", "could not send request for chunk {} of {}", index, step.nextPackId);
                if (connectionState.packs.AllReceived()) {
                    connectionState.packs.MountAll();
                    i18n::Lang::Get().Invalidate();
                    SendResourcePackResponse(PackStatus::HaveAllPacks);
                }
            } else if (step.step == PackDownloader::Step::Ignore && !step.message.empty()) {
                Log("packs", "{}", step.message);
            }
        });

        On<ResourcePackChunkDataPacket>([this](const ResourcePackChunkDataPacket& chunk) {
            const auto step = connectionState.packs.OnChunk(chunk);
            if (step.step == PackDownloader::Step::RequestChunk) {
                for (const uint32_t index : step.chunks)
                    if (!Send(proto::ResourcePackChunkRequestPacket{.packId = step.packId,
                                                                    .chunkIndex = index}))
                        Log("packs", "could not send request for chunk {} of {}", index, step.packId);
            } else if (step.step == PackDownloader::Step::Failed) {
                lastError = "resource pack download failed: " + step.message;
                state = State::Failed;
            } else if (step.step == PackDownloader::Step::PackDone) {
                for (const uint32_t index : step.chunks)
                    if (!Send(proto::ResourcePackChunkRequestPacket{.packId = step.nextPackId,
                                                                    .chunkIndex = index}))
                        Log("packs", "could not send request for chunk {} of {}", index, step.nextPackId);
                if (connectionState.packs.AllReceived()) {
                    connectionState.packs.MountAll();
                    i18n::Lang::Get().Invalidate();
                    SendResourcePackResponse(PackStatus::HaveAllPacks);
                }
            }
        });

        On<TransferPacket>([this](const TransferPacket& t) {
            Log("bedrock", "Transfer -> {}:{}", t.serverAddress, t.port);
            connectionState.transferHost = t.serverAddress;
            connectionState.transferPort = t.port;
            connectionState.transferRequested = true;
        });

        On<ResourcePackStackPacket>([this](const ResourcePackStackPacket&) {
            Log("bedrock", "ResourcePackStack");
            if (!loadProgress.packsCompletedSent) {
                SendResourcePackResponse(PackStatus::Completed);
                loadProgress.packsCompletedSent = true;
            }
            if (!loadProgress.cacheStatusSent) {
                SendClientCacheStatus();
                loadProgress.cacheStatusSent = true;
            }
        });

        On<ResourcePacksReadyForValidationPacket>([this](const ResourcePacksReadyForValidationPacket&) {
            Log("bedrock", "ResourcePacksReadyForValidation");
            if (!loadProgress.packsCompletedSent) {
                SendResourcePackResponse(PackStatus::Completed);
                loadProgress.packsCompletedSent = true;
            }
            if (!loadProgress.cacheStatusSent) {
                SendClientCacheStatus();
                loadProgress.cacheStatusSent = true;
            }
        });

        On<PacketViolationWarningPacket>([this](const PacketViolationWarningPacket& p) {
            {
                std::lock_guard<std::mutex> lk(connectionState.disconnectMutex);
                networkStats.lastViolation = std::string("it could not read our ") +
                                             PacketName(static_cast<uint32_t>(p.packetId)) + " packet (" +
                                             p.reason.substr(0, 120) + ")";
            }
            if (static_cast<int>(p.severity) >= 2)
                SetDisconnectInfo(-1,
                                  std::string("The server disconnected you: it rejected a packet from Perlin "
                                              "as invalid.\nPacket: ") +
                                      PacketName(static_cast<uint32_t>(p.packetId)) + "\n" +
                                      p.reason.substr(0, 200),
                                  true);
            Log("bedrock", "VIOLATION type={} severity={} packet={} ({}) reason='{}'",
                static_cast<int>(p.violationType), static_cast<int>(p.severity), p.packetId,
                PacketName(static_cast<uint32_t>(p.packetId)), p.reason.substr(0, 200));
        });

        OnPartial<StartGamePacket>([this](const StartGamePacket& p) {
            DropFormsForWorldChange();
            blockPalette.UseProtocol(connectionState.serverProtocol);
            {
                std::lock_guard lock(worldState.settingsMutex);
                worldState.name = p.worldName;
            }
            ParsePropertySchema(p.propertyData.bytes);
            if (!p.blockProperties.empty()) {
                const size_t n = RegisterCustomBlocks(p.blockProperties);
                Log("blocks", "server defines {} custom blocks ({} states)", p.blockProperties.size(), n);
            } else {
                blockPalette.TruncateSequence();
            }
            const float x = p.playerPosition.x, y = p.playerPosition.y, z = p.playerPosition.z;
            motionState.runtimeId = p.runtimeEntityId;
            motionState.uniqueId = p.entityId;
            playerState.gameType = static_cast<int>(p.playerGamemode);
            {
                std::lock_guard<std::mutex> lk(worldState.settingsMutex);
                worldState.settings.difficulty = p.difficulty;
                worldState.settings.worldGameMode = static_cast<int>(p.worldGamemode);
                worldState.settings.commandsEnabled = p.enableCommands;
                worldState.settings.known = true;
                worldState.settings.rules.clear();
                for (const GameRuleI32& rule : p.gamerules) {
                    std::string name = rule.name;
                    std::transform(name.begin(), name.end(), name.begin(), ::tolower);
                    if (const bool* b = std::get_if<bool>(&rule.value))
                        worldState.settings.rules[name] = *b ? 1 : 0;
                    else if (const int32_t* i = std::get_if<int32_t>(&rule.value))
                        worldState.settings.rules[name] = *i;
                }
            }
            if (AbilitiesSeq() == 0)
                ApplyGameTypeAbilities(static_cast<int>(p.worldGamemode));
            if (!motionState.pose.known && SaneWorldPos(x, y, z))
                motionState.pose = {x, y, z, p.rotation.z, p.rotation.x, p.rotation.z, false, true};
            if (SaneWorldPos(x, y, z)) {
                loadProgress.startPos[0] = x;
                loadProgress.startPos[1] = y;
                loadProgress.startPos[2] = z;
                loadProgress.haveStartPos = true;
            }
            worldState.clientGen = p.clientSideGeneration;
            worldState.flatWorld = p.generator == 2;
            {
                static std::atomic<uint64_t> nextWorld{0};
                worldState.serial.store(++nextWorld, std::memory_order_release);
            }
            worldState.hardcore = p.hardcore;
            serverAuthBreaking = p.serverAuthoritativeBlockBreaking;
            Log("bedrock", "serverAuthoritativeBlockBreaking={}",
                (p.serverAuthoritativeBlockBreaking ? "true" : "false"));
            Log("bedrock", "serverAuthoritativeInventory={}",
                (p.serverAuthoritativeInventory ? "true" : "false"));
            inventoryState.legacyInventory = !p.serverAuthoritativeInventory;
            blockPalette.SetSequential(!p.blockNetworkIdsAreHashes);
            Log("bedrock", "blockNetworkIdsAreHashes={}", (p.blockNetworkIdsAreHashes ? "true" : "false"));
            Log("bedrock", "StartGame gameVersion={} engine={} paletteChecksum={} blockProperties={}",
                p.gameVersion, p.engine, p.blockPalletteChecksum, p.blockProperties.size());
            {
                std::lock_guard lock(brandMutex);
                serverBrand = BrandFrom(p.engine, p.gameVersion);
            }
            previewOffhand = p.engine.find("Perlin Server") != std::string::npos;
            Log("bedrock", "client_side_generation={} (requested chunk radius {}, max view distance {})",
                (worldState.clientGen ? "true" : "false"), loadProgress.chunkRadius,
                loadProgress.maxViewDistance);
            loadProgress.gotSpawn = true;
            motionState.serverTick = static_cast<uint64_t>(std::max<int64_t>(p.currentTick, 0));
            motionState.authTick = motionState.serverTick;
            worldState.dimensionId = static_cast<int>(p.dimension);
            worldState.rainTarget = p.rainLevel > 0.0f ? 1.0f : 0.0f;
            worldState.thunderTarget = p.lightningLevel > 0.0f ? 1.0f : 0.0f;
            Log("bedrock", "StartGame spawn=({},{},{}) runtime={} gamerules={}", x, y, z,
                motionState.runtimeId, p.gamerules.size());
            for (const GameRuleI32& rule : p.gamerules) {
                if (!EqualsIgnoreCase(rule.name, "dodaylightcycle"))
                    continue;
                if (const bool* enabled = std::get_if<bool>(&rule.value)) {
                    SetDayCycle(*enabled);
                    Log("bedrock", "doDaylightCycle={}", *enabled);
                }
            }
            Log("bedrock", "time: dayCycleStopTime={} currentTick={}", p.dayCycleStopTime, p.currentTick);
            double known = 0.0;
            if (!GetWorldTicks(known) && p.currentTick > 0)
                NoteTime(p.currentTick);
            SendRequestChunkRadius();
            SendLoadingScreen(true);
            loadProgress.startGameSeen = true;
            loadProgress.spawnPoseConfirmed = false;
            loadProgress.spawnPlacementPending = false;
            loadProgress.startGameAt = std::chrono::steady_clock::now();
            state = State::InGame;
            Log("bedrock", "StartGame handled -> waiting for PlayerSpawn");
        });
    }
}
