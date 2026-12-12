#include "client/systems/multiplayer/BlobCache.hpp"
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    std::string bedrock::Session::BrandFrom(const std::string& engine, const std::string& gameVersion) {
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
        const std::string engineName = trim(engine);
        bool letters = false;
        for (char c : engineName)
            letters = letters || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (letters) {
            std::string lower;
            for (char c : engineName)
                lower += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            if (lower == "vanilla" || lower == "bedrock" || lower == "bds" || lower == "minecraft" ||
                lower == "bedrock dedicated server")
                return "vanilla";
            return engineName;
        }
        if (numeric(trim(gameVersion)) && (engineName.empty() || numeric(engineName)))
            return "vanilla";
        return "custom";
    }

    namespace {
        session::PlayStatusKind ClassifyStatus(PlayStatusPacketStatus status) {
            using Kind = session::PlayStatusKind;
            switch (status) {
            case PlayStatusPacketStatus::LoginSuccess:
                return Kind::LoginSuccess;
            case PlayStatusPacketStatus::FailedClient:
                return Kind::FailedClient;
            case PlayStatusPacketStatus::FailedSpawn:
                return Kind::FailedSpawn;
            case PlayStatusPacketStatus::PlayerSpawn:
                return Kind::PlayerSpawn;
            default:
                return Kind::Other;
            }
        }

        session::Phase LoginPhase(GameSession::State state) {
            switch (state) {
            case GameSession::State::WaitingNetworkSettings:
                return session::Phase::WaitingNetworkSettings;
            case GameSession::State::WaitingPlayStatus:
                return session::Phase::WaitingPlayStatus;
            case GameSession::State::InGame:
                return session::Phase::InGame;
            default:
                return session::Phase::Other;
            }
        }

        void RespondToPacks(GameSession& game, PackStatus status, const char* name) {
            Log("bedrock", "ResourcePackClientResponse {}", static_cast<int>(status));
            ResourcePackClientResponsePacket response;
            response.responseStatus = status;
            response.responseStatusName = name;
            game.Send(response);
        }
    }

    void bedrock::Session::ResetNegotiation() {
        cacheStatusSent = false;
        packsCompletedSent = false;
        game.loadProgress.lastRequestedChunkRadius = 0;
    }

    void bedrock::Session::MountPacks() {
        packs.MountAll();
        i18n::Lang::Get().Invalidate();
        RespondToPacks(game, PackStatus::HaveAllPacks, "downloadingfinished");
    }

    void bedrock::Session::HandlePackDownload(const PackDownloader::Result& result) {
        using Step = PackDownloader::Step;
        if (result.step == Step::Ignore)
            return;
        if (result.step == Step::Failed) {
            game.lastError = "resource pack download failed: " + result.message;
            game.state = GameSession::State::Failed;
            return;
        }

        const bool finished = result.step == Step::PackDone;
        const auto& id = finished ? result.nextPackId : result.packId;
        for (const uint32_t index : result.chunks) {
            if (!game.Send(ResourcePackChunkRequestPacket{.packId = id, .chunkIndex = index}))
                Log("packs", "could not send request for chunk {} of {}", index, id);
        }
        if (finished && packs.AllReceived())
            MountPacks();
    }

    void bedrock::Session::AdvertiseCache() {
        if (cacheStatusSent)
            return;
        game.Send(ClientCacheStatusPacket{.enabled = BlobCache::Instance().Usable()});
        cacheStatusSent = true;
    }

    void bedrock::Session::CompletePackNegotiation() {
        if (!packsCompletedSent) {
            RespondToPacks(game, PackStatus::Completed, "resourcepackstackfinished");
            packsCompletedSent = true;
        }
        AdvertiseCache();
    }

    void bedrock::Session::BindSessionPackets() {
        game.On<NetworkSettingsPacket>([this](const NetworkSettingsPacket& p) {
            ConfigureCompression(p.compressionThreshold, static_cast<uint16_t>(p.compressionAlgorithm));
            Log("bedrock", "NetworkSettings threshold={} algorithm={}", p.compressionThreshold,
                compressAlgorithm);
            if (!SendLogin()) {
                game.lastError = "failed to send Login";
                game.state = GameSession::State::Failed;
            } else {
                game.state = GameSession::State::WaitingPlayStatus;
            }
        });

        game.On<PlayStatusPacket>([this](const PlayStatusPacket& p) {
            auto& loading = game.loadProgress;

            Log("bedrock", "PlayStatus {}", static_cast<int>(p.status));
            const auto decision =
                session::DecidePlayStatus(ClassifyStatus(p.status), static_cast<int>(p.status),
                                          LoginPhase(game.state), cacheStatusSent);
            using Action = session::PlayStatusDecision::Action;
            switch (decision.action) {
            case Action::Fail:
                game.connectionState.loginRejection = decision.loginRejection;
                game.lastError = decision.error;
                if (decision.outdated != session::OutdatedSide::None)
                    SetOutdated(decision.outdated == session::OutdatedSide::Client ? 1 : 2);
                game.state = GameSession::State::Failed;
                break;
            case Action::SendCacheStatus:
                AdvertiseCache();
                break;
            case Action::EnterGame:
                if (session::BeginsSpawnCycle(loading.spawnSeen, loading.initializedSent.load())) {
                    loading.repeatSpawn = loading.initializedSent.load();
                    loading.initializedSent = false;
                    loading.spawnPlacementPending = false;
                    loading.spawnSeen = true;
                    loading.spawnAt = std::chrono::steady_clock::now();
                    Log("bedrock", "PlayerSpawn -> waiting for local terrain before initialising (repeat={})",
                        loading.repeatSpawn);
                }
                game.state = GameSession::State::InGame;
                break;
            case Action::Ignore:
                break;
            }
        });

        game.On<DisconnectPacket>([this](const DisconnectPacket& p) {
            game.connectionState.loginRejection = session::OutdatedSide::None;
            if (p.reason == DisconnectFailReason::OutdatedClient && !cacheStatusSent &&
                (game.state == GameSession::State::WaitingNetworkSettings ||
                 game.state == GameSession::State::WaitingPlayStatus))
                game.connectionState.loginRejection = session::OutdatedSide::Client;
            game.lastError = session::DescribeDisconnect(static_cast<int>(p.reason), p.message);
            Log("bedrock", "{}", game.lastError);
            game.SetDisconnectInfo(static_cast<int>(p.reason), p.message, false);
            if (p.reason == DisconnectFailReason::OutdatedClient ||
                p.reason == DisconnectFailReason::OutdatedServer ||
                p.reason == DisconnectFailReason::VersionMismatch)
                SetOutdated(p.reason == DisconnectFailReason::OutdatedClient   ? 1
                            : p.reason == DisconnectFailReason::OutdatedServer ? 2
                                                                               : 0);
            game.state = GameSession::State::Failed;
        });

        game.On<ServerToClientHandshakePacket>([this](const ServerToClientHandshakePacket&) {
            // NetherNet already provides DTLS protection.
            Log("bedrock", "ServerToClientHandshake over NetherNet -> replying without encryption");
            game.Send(ClientToServerHandshakePacket{});
        });

        game.On<ResourcePacksInfoPacket>([this](const ResourcePacksInfoPacket& info) {
            Log("bedrock", "ResourcePacksInfo ({} packs)", info.texturePacks.size());
            game.state = GameSession::State::ResourcePacks;
            std::vector<std::string> wanted = packs.Plan(info.texturePacks);
            if (wanted.empty()) {
                MountPacks();
            } else {
                proto::ResourcePackClientResponsePacket ask;
                ask.responseStatus = PackStatus::SendPacks;
                ask.responseStatusName = "downloading";
                ask.resourcepackids = wanted;
                Log("bedrock", "asking the server for {} resource pack(s)", wanted.size());
                game.Send(ask);
            }
        });

        game.On<ResourcePackDataInfoPacket>([this](const ResourcePackDataInfoPacket& info) {
            const auto result = packs.OnDataInfo(info);
            if (result.step == PackDownloader::Step::Ignore && !result.message.empty())
                Log("packs", "{}", result.message);
            HandlePackDownload(result);
        });

        game.On<ResourcePackChunkDataPacket>([this](const ResourcePackChunkDataPacket& chunk) {
            HandlePackDownload(packs.OnChunk(chunk));
        });

        game.On<ResourcePackStackPacket>([this](const ResourcePackStackPacket&) {
            Log("bedrock", "ResourcePackStack");
            CompletePackNegotiation();
        });

        game.On<ResourcePacksReadyForValidationPacket>([this](const ResourcePacksReadyForValidationPacket&) {
            Log("bedrock", "ResourcePacksReadyForValidation");
            CompletePackNegotiation();
        });

        game.On<TransferPacket>([this](const TransferPacket& t) {
            auto& connection = game.connectionState;

            Log("bedrock", "Transfer -> {}:{}", t.serverAddress, t.port);
            connection.transferHost = t.serverAddress;
            connection.transferPort = t.port;
            connection.transferRequested = true;
        });

        game.OnPartial<TextPacket>([this](const TextPacket& t) {
            const int type = static_cast<int>(t.type);
            if (type == 3 || type == 4 || type == 5)
                return;
            const std::string line =
                ui::FormatTextPacket(type, t.needsTranslation, t.sourceName, t.message, t.parameters);
            if (line.empty())
                return;
            Log("chat", "{}", line);
            game.PushChat(line);
        });
        game.OnPartial<CommandOutputPacket>([this](const CommandOutputPacket& c) {
            for (const auto& e : c.output) {
                // A rawtext payload replaces the message and its parameters.
                const std::string line = e.rawMessage
                                             ? ui::FormatRawText(*e.rawMessage)
                                             : ui::FormatCommandOutput(e.messageId, e.success, e.parameters);
                if (!line.empty())
                    game.PushChat(line);
            }
        });
        // Player chat a server routes through Mojang Managed Chat. Show the
        // redacted text when the chat service redacted it, with the server's
        // decoration around the name and message.
        game.OnPartial<ChatPacket>([this](const ChatPacket& c) {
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
            game.PushChat(line);
        });

        game.On<PacketViolationWarningPacket>([this](const PacketViolationWarningPacket& p) {
            {
                std::lock_guard<std::mutex> lk(game.connectionState.disconnectMutex);
                game.networkStats.lastViolation = std::string("it could not read our ") +
                                                  game.PacketName(static_cast<uint32_t>(p.packetId)) +
                                                  " packet (" + p.reason.substr(0, 120) + ")";
            }
            if (static_cast<int>(p.severity) >= 2)
                game.SetDisconnectInfo(
                    -1,
                    std::string("The server disconnected you: it rejected a packet from Perlin "
                                "as invalid.\nPacket: ") +
                        game.PacketName(static_cast<uint32_t>(p.packetId)) + "\n" + p.reason.substr(0, 200),
                    true);
            Log("bedrock", "VIOLATION type={} severity={} packet={} ({}) reason='{}'",
                static_cast<int>(p.violationType), static_cast<int>(p.severity), p.packetId,
                game.PacketName(static_cast<uint32_t>(p.packetId)), p.reason.substr(0, 200));
        });

        game.OnPartial<StartGamePacket>([this](const StartGamePacket& p) {
            auto& palette = game.blockPalette;
            auto& world = game.worldState;
            auto& motion = game.motionState;
            auto& loading = game.loadProgress;

            game.DropFormsForWorldChange();
            palette.UseProtocol(game.connectionState.serverProtocol);
            {
                std::lock_guard lock(world.settingsMutex);
                world.name = p.worldName;
            }
            ParsePropertySchema(p.propertyData.bytes);
            if (!p.blockProperties.empty()) {
                const size_t n = RegisterCustomBlocks(p.blockProperties);
                Log("blocks", "server defines {} custom blocks ({} states)", p.blockProperties.size(), n);
            } else {
                palette.TruncateSequence();
            }
            const float x = p.playerPosition.x, y = p.playerPosition.y, z = p.playerPosition.z;
            motion.runtimeId = p.runtimeEntityId;
            motion.uniqueId = p.entityId;
            game.playerState.gameType = static_cast<int>(p.playerGamemode);
            {
                std::lock_guard<std::mutex> lk(world.settingsMutex);
                world.settings.difficulty = p.difficulty;
                world.settings.worldGameMode = static_cast<int>(p.worldGamemode);
                world.settings.commandsEnabled = p.enableCommands;
                world.settings.known = true;
                world.settings.rules.clear();
                for (const GameRuleI32& rule : p.gamerules) {
                    std::string name = rule.name;
                    std::transform(name.begin(), name.end(), name.begin(), ::tolower);
                    if (const bool* b = std::get_if<bool>(&rule.value))
                        world.settings.rules[name] = *b ? 1 : 0;
                    else if (const int32_t* i = std::get_if<int32_t>(&rule.value))
                        world.settings.rules[name] = *i;
                }
            }
            if (game.playerState.AbilitiesSeq() == 0)
                game.ApplyGameTypeAbilities(static_cast<int>(p.worldGamemode));
            if (!motion.pose.known && SaneWorldPos(x, y, z))
                motion.pose = {x, y, z, p.rotation.z, p.rotation.x, p.rotation.z, false, true};
            if (SaneWorldPos(x, y, z)) {
                loading.startPos[0] = x;
                loading.startPos[1] = y;
                loading.startPos[2] = z;
                loading.haveStartPos = true;
            }
            world.clientGen = p.clientSideGeneration;
            world.flatWorld = p.generator == 2;
            {
                static std::atomic<uint64_t> nextWorld{0};
                world.serial.store(++nextWorld, std::memory_order_release);
            }
            world.hardcore = p.hardcore;
            serverAuthBreaking = p.serverAuthoritativeBlockBreaking;
            Log("bedrock", "serverAuthoritativeBlockBreaking={}",
                (p.serverAuthoritativeBlockBreaking ? "true" : "false"));
            Log("bedrock", "serverAuthoritativeInventory={}",
                (p.serverAuthoritativeInventory ? "true" : "false"));
            game.inventoryState.legacyInventory = !p.serverAuthoritativeInventory;
            palette.SetSequential(!p.blockNetworkIdsAreHashes);
            Log("bedrock", "blockNetworkIdsAreHashes={}", (p.blockNetworkIdsAreHashes ? "true" : "false"));
            Log("bedrock", "StartGame gameVersion={} engine={} paletteChecksum={} blockProperties={}",
                p.gameVersion, p.engine, p.blockPalletteChecksum, p.blockProperties.size());
            {
                std::lock_guard lock(brandMutex);
                serverBrand = BrandFrom(p.engine, p.gameVersion);
            }
            game.previewOffhand = p.engine.find("Perlin Server") != std::string::npos;
            Log("bedrock", "client_side_generation={} (requested chunk radius {}, max view distance {})",
                (world.clientGen ? "true" : "false"), loading.chunkRadius, loading.maxViewDistance);
            loading.gotSpawn = true;
            motion.serverTick = static_cast<uint64_t>(std::max<int64_t>(p.currentTick, 0));
            motion.authTick = motion.serverTick;
            world.dimensionId = static_cast<int>(p.dimension);
            world.rainTarget = p.rainLevel > 0.0f ? 1.0f : 0.0f;
            world.thunderTarget = p.lightningLevel > 0.0f ? 1.0f : 0.0f;
            Log("bedrock", "StartGame spawn=({},{},{}) runtime={} gamerules={}", x, y, z, motion.runtimeId,
                p.gamerules.size());
            for (const GameRuleI32& rule : p.gamerules) {
                if (!EqualsIgnoreCase(rule.name, "dodaylightcycle"))
                    continue;
                if (const bool* enabled = std::get_if<bool>(&rule.value)) {
                    game.SetDayCycle(*enabled);
                    Log("bedrock", "doDaylightCycle={}", *enabled);
                }
            }
            Log("bedrock", "time: dayCycleStopTime={} currentTick={}", p.dayCycleStopTime, p.currentTick);
            double known = 0.0;
            if (!game.worldState.GetTicks(known) && p.currentTick > 0)
                game.NoteTime(p.currentTick);
            RequestChunkRadius();
            SendLoadingScreen(true);
            loading.startGameSeen = true;
            loading.spawnPoseConfirmed = false;
            loading.spawnPlacementPending = false;
            loading.startGameAt = std::chrono::steady_clock::now();
            game.state = GameSession::State::InGame;
            Log("bedrock", "StartGame handled -> waiting for PlayerSpawn");
        });
    }
}
