#include "world/level/GeneratorProfile.hpp"
#include "client/systems/multiplayer/BlobCache.hpp"
#include "util/Log.hpp"
#include "client/systems/multiplayer/OffhandParity.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "util/Strings.hpp"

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

        session::Phase LoginPhase(session::ConnectionStage state) {
            switch (state) {
            case session::ConnectionStage::WaitingNetworkSettings:
                return session::Phase::WaitingNetworkSettings;
            case session::ConnectionStage::WaitingPlayStatus:
                return session::Phase::WaitingPlayStatus;
            case session::ConnectionStage::InGame:
                return session::Phase::InGame;
            default:
                return session::Phase::Other;
            }
        }

        bool RespondToPacks(bedrock::GameSession& game, PackStatus status, const char* name) {
            Log("bedrock", "ResourcePackClientResponse {}", static_cast<int>(status));
            ResourcePackClientResponsePacket response;
            response.responseStatus = status;
            response.responseStatusName = name;
            return game.Send(response);
        }
    }

    void bedrock::Session::ResetNegotiation() {
        game.Carried().offhandParity = false;
        cacheStatusSent = false;
        packsCompletedSent = false;
        terrainProgressAt = {};
        terrainProgressColumns = 0;
        terrainProgressSections = 0;
        terrainProgressAck = false;
        game.Loading().lastRequestedChunkRadius = 0;
    }

    void bedrock::Session::MountPacks() {
        if (packs.ReadyToMount())
            packs.MountAll();
        if (!RespondToPacks(game, PackStatus::HaveAllPacks, "downloadingfinished")) {
            game.Connection().Lose("failed to send HaveAllPacks");
        }
    }

    void bedrock::Session::HandlePackDownload(const PackDownloader::Result& result) {
        using Step = PackDownloader::Step;
        if (result.step == Step::Ignore)
            return;
        if (result.step == Step::Failed) {
            game.Connection().Fail("resource pack download failed: " + result.message);
            return;
        }

        const bool finished = result.step == Step::PackDone;
        const auto& id = finished ? result.nextPackId : result.packId;
        for (const uint32_t index : result.chunks) {
            if (!game.Send(ResourcePackChunkRequestPacket{.packId = id, .chunkIndex = index}))
                Log("packs", "could not send request for chunk {} of {}", index, id);
        }
        if (finished && packs.AllReceived())
            FinishPackDownloads();
    }

    void bedrock::Session::FinishPackDownloads() {
        MountPacks();
        if (packs.ReadyToMount() && !game.Connection().Failed())
            CompletePackNegotiation();
    }

    void bedrock::Session::AskForPacks(std::vector<std::string> ids) {
        proto::ResourcePackClientResponsePacket ask;
        ask.responseStatus = PackStatus::SendPacks;
        ask.responseStatusName = "downloading";
        Log("bedrock", "asking the server for {} resource pack(s)", ids.size());
        ask.resourcepackids = std::move(ids);
        game.Send(ask);
    }

    void bedrock::Session::PollWebPacks() {
        auto web = packs.PollWeb();
        if (!web.request.empty())
            AskForPacks(std::move(web.request));
        else if (web.finished && packs.AllReceived())
            FinishPackDownloads();
    }

    void bedrock::Session::AdvertiseCache() {
        if (cacheStatusSent)
            return;
        const bool enabled = !disableCacheForRetry && BlobCache::Instance().Usable();
        cacheStatusSent = game.Send(ClientCacheStatusPacket{.enabled = enabled});
        Log("bedrock", "ClientCacheStatus enabled={} sent={}", enabled, cacheStatusSent);
        if (!cacheStatusSent) {
            game.Connection().Lose("failed to send ClientCacheStatus");
        }
    }

    void bedrock::Session::CompletePackNegotiation() {
        if (!packsCompletedSent) {
            packsCompletedSent = RespondToPacks(game, PackStatus::Completed, "resourcepackstackfinished");
            if (!packsCompletedSent) {
                game.Connection().Lose("failed to send resource pack completion");
                return;
            }
        }
        AdvertiseCache();
    }

    void bedrock::Session::BindSessionPackets() {
        game.On<NetworkSettingsPacket>([this](const NetworkSettingsPacket& p) {
            TraceJoin("network settings received");
            const auto algorithm = static_cast<uint16_t>(p.compressionAlgorithm);
            ConfigureCompression(p.compressionThreshold, algorithm);
            Log("bedrock", "NetworkSettings threshold={} algorithm={}", p.compressionThreshold, algorithm);
            if (SendLogin())
                game.Connection().stage = session::ConnectionStage::WaitingPlayStatus;
        });

        game.On<PlayStatusPacket>([this](const PlayStatusPacket& p) {
            auto& loading = game.Loading();

            Log("bedrock", "PlayStatus {}", static_cast<int>(p.status));
            const auto decision =
                session::DecidePlayStatus(ClassifyStatus(p.status), static_cast<int>(p.status),
                                          LoginPhase(game.Connection().stage), cacheStatusSent);
            using Action = session::PlayStatusDecision::Action;
            switch (decision.action) {
            case Action::Fail:
                game.Connection().loginRejection = decision.loginRejection;
                if (decision.outdated != session::OutdatedSide::None)
                    SetOutdated(decision.outdated == session::OutdatedSide::Client ? 1 : 2);
                game.Connection().Fail(decision.error);
                break;
            case Action::SendCacheStatus:
                AdvertiseCache();
                break;
            case Action::EnterGame:
                game.World().dimSpawnAnnounced = true;
                if (session::BeginsSpawnCycle(loading.spawnSeen, loading.initializedSent)) {
                    loading.repeatSpawn = loading.spawnSeen && loading.initializedSent;
                    loading.initializedSent = false;
                    loading.spawnPlacementPending = false;
                    loading.spawnSeen = true;
                    TraceJoin("spawn permission received");
                    loading.spawnAt = std::chrono::steady_clock::now();
                    Log("bedrock", "PlayerSpawn (repeat={})", loading.repeatSpawn);
                }
                game.Connection().stage = session::ConnectionStage::InGame;
                if (loading.startGameSeen && !loading.initializedSent)
                    FinishLoadingIfReady();
                break;
            case Action::Ignore:
                break;
            }
        });

        game.On<DisconnectPacket>([this](const DisconnectPacket& p) {
            game.Connection().loginRejection = session::OutdatedSide::None;
            if (p.reason == DisconnectFailReason::OutdatedClient && !cacheStatusSent &&
                (game.Connection().stage == session::ConnectionStage::WaitingNetworkSettings ||
                 game.Connection().stage == session::ConnectionStage::WaitingPlayStatus))
                game.Connection().loginRejection = session::OutdatedSide::Client;
            std::string error = session::DescribeDisconnect(static_cast<int>(p.reason), p.message);
            Log("bedrock", "{}", error);
            game.Connection().report.SetDisconnect(static_cast<int>(p.reason), p.message, false);
            if (p.reason == DisconnectFailReason::OutdatedClient ||
                p.reason == DisconnectFailReason::OutdatedServer ||
                p.reason == DisconnectFailReason::VersionMismatch)
                SetOutdated(p.reason == DisconnectFailReason::OutdatedClient   ? 1
                            : p.reason == DisconnectFailReason::OutdatedServer ? 2
                                                                               : 0);
            game.Connection().Fail(std::move(error));
        });

        game.On<ServerToClientHandshakePacket>([this](const ServerToClientHandshakePacket&) {
            // NetherNet already provides DTLS protection.
            Log("bedrock", "ServerToClientHandshake over NetherNet -> replying without encryption");
            game.Send(ClientToServerHandshakePacket{});
        });

        game.On<ResourcePacksInfoPacket>([this](const ResourcePacksInfoPacket& info) {
            Log("bedrock", "ResourcePacksInfo ({} packs)", info.texturePacks.size());
            game.Connection().stage = session::ConnectionStage::ResourcePacks;
            packsCompletedSent = false;
            std::vector<std::string> wanted = packs.Plan(info.texturePacks);
            if (!wanted.empty())
                AskForPacks(std::move(wanted));
            else if (packs.AllReceived())
                MountPacks();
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

        game.On<ResourcePackStackPacket>([this](const ResourcePackStackPacket& packet) {
            Log("bedrock", "ResourcePackStack ({} entries)", packet.resourcePacks.size());
            TraceJoin("resource pack stack received");
            packs.SetStack(packet.resourcePacks);
            // Apply only the authoritative stack before acknowledging it.
            // Previously the download order could override seasonal assets.
            if (!packs.AllReceived()) {
                Log("packs", "received stack before all pack downloads completed");
                return;
            }
            packs.MountAll();
            CompletePackNegotiation();
        });

        game.On<ResourcePacksReadyForValidationPacket>([this](const ResourcePacksReadyForValidationPacket&) {
            Log("bedrock", "ResourcePacksReadyForValidation");
            packs.RequestValidation();
            if (!packs.ReadyToMount())
                return;
            if (!packs.HasStack())
                packs.MountAll();
            CompletePackNegotiation();
        });

        game.On<TransferPacket>([this](const TransferPacket& t) {
            auto& connection = game.Connection();

            Log("bedrock", "Transfer -> {}:{}", t.serverAddress, t.port);
            connection.transferHost = t.serverAddress;
            connection.transferPort = t.port;
            connection.reconnectRequested = false;
            connection.transferRequested = true;
        });

        game.OnPartial<TextPacket>([this](const TextPacket& t) {
            if (t.type == TextPacketType::Popup || t.type == TextPacketType::JukeboxPopup ||
                t.type == TextPacketType::Tip)
                return;
            const std::string line = ui::FormatTextPacket(static_cast<int>(t.type), t.needsTranslation,
                                                          t.sourceName, t.message, t.parameters);
            if (line.empty())
                return;
            Log("chat", "{}", str::ReplaceAll(line, "\n", " "));
            java::RichChat chat{line};
            chat.senderXuid = t.xuid;
            chat.senderName = t.sourceName;
            game.Events().PushRichChat(std::move(chat));
        });
        game.OnPartial<CommandOutputPacket>([this](const CommandOutputPacket& c) {
            for (const auto& e : c.output) {
                // A rawtext payload replaces the message and its parameters.
                const std::string line = e.rawMessage
                                             ? ui::FormatRawText(*e.rawMessage)
                                             : ui::FormatCommandOutput(e.messageId, e.success, e.parameters);
                if (!line.empty())
                    game.Events().PushChat(line);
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
            Log("chat", "{}", str::ReplaceAll(line, "\n", " "));
            java::RichChat chat{line};
            chat.senderName = signedChat.authorName;
            game.Events().PushRichChat(std::move(chat));
        });

        game.On<PacketViolationWarningPacket>([this](const PacketViolationWarningPacket& p) {
            game.Stats().lastViolation = std::string("it could not read our ") +
                                         proto::PacketName(static_cast<uint32_t>(p.packetId)) + " packet (" +
                                         p.reason.substr(0, 120) + ")";
            if (static_cast<int>(p.severity) >= 2)
                game.Connection().report.SetDisconnect(
                    -1,
                    std::string("The server disconnected you: it rejected a packet from Perlin "
                                "as invalid.\nPacket: ") +
                        proto::PacketName(static_cast<uint32_t>(p.packetId)) + "\n" + p.reason.substr(0, 200),
                    true);
            Log("bedrock", "VIOLATION type={} severity={} packet={} ({}) reason='{}'",
                static_cast<int>(p.violationType), static_cast<int>(p.severity), p.packetId,
                proto::PacketName(static_cast<uint32_t>(p.packetId)), p.reason.substr(0, 200));
        });

        game.OnPartial<StartGamePacket>([this](const StartGamePacket& p) {
            auto& palette = game.Palette();
            auto& world = game.World();
            auto& motion = game.Movement();
            auto& loading = game.Loading();

            if (loading.startGameSeen) {
                loading.ResetSpawn();
                loading.ResetPlacement();
            }
            game.bedrockPlayer.ForgetReports();
            game.ClearLectern();
            game.ServerUi().DropForms();
            palette.UseProtocol(game.Connection().Protocol());
            world.betaWorld =
                game.Connection().forceBetaWorld || p.scenarioIdentifier == worldgen::kBetaServer;
            world.betaSeed.reset();
            if (world.betaWorld)
                world.betaSeed = static_cast<int64_t>(p.seed);
            world.name = p.worldName;
            ParsePropertySchema(p.propertyData.bytes);
            std::map<int, std::string> blockItems;
            const size_t n = RegisterCustomBlocks(p.blockProperties, blockItems);
            if (!blockItems.empty()) {
                // Explicit registry names win regardless of packet order.
                game.inventoryState.itemNames.merge(blockItems);
            }
            game.inventoryState.SeedVanillaItemNames();
            if (!p.blockProperties.empty())
                Log("blocks", "server defines {} custom blocks ({} states)", p.blockProperties.size(), n);
            const float x = p.playerPosition.x, y = p.playerPosition.y, z = p.playerPosition.z;
            motion.runtimeId = p.runtimeEntityId;
            game.Entities().SetSelf(p.runtimeEntityId, game.Connection().playerUuid);
            motion.uniqueId = p.entityId;
            game.Player().gameType = static_cast<int>(p.playerGamemode);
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
            if (game.Player().AbilitiesSeq() == 0)
                game.Player().ApplyGameTypeAbilities(static_cast<int>(p.worldGamemode));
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
                world.serial = ++nextWorld;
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
            { serverBrand = BrandFrom(p.engine, p.gameVersion); }
            bool offhandParity = false;
            for (const auto& experiment : p.experiments) {
                if (experiment.enabled) {
                    Log("bedrock", "enabled experiment: {}", experiment.name);
                    offhandParity |= offhand::IsParityExperiment(experiment.name);
                }
            }
            game.Carried().offhandParity = offhandParity;
            Log("bedrock", "offhand parity={}", offhandParity);
            Log("bedrock", "client_side_generation={} (requested chunk radius {}, max view distance {})",
                (world.clientGen ? "true" : "false"), loading.chunkRadius, loading.maxViewDistance);
            loading.gotSpawn = true;
            motion.serverTick = static_cast<uint64_t>(std::max<int64_t>(p.currentTick, 0));
            // The player counts its own ticks. Only the time of a trial world goes on from the server's.
            motion.lastPlayerCorrection = 0;
            motion.authTick = p.isTrial ? motion.serverTick : 0;
            motion.rewindHistorySize = p.rewindHistorySize;
            Log("bedrock", "movement rewind history={} ticks", motion.rewindHistorySize);
            world.dimensionId = static_cast<int>(p.dimension);
            world.rainTarget = p.rainLevel > 0.0f ? 1.0f : 0.0f;
            world.thunderTarget = p.lightningLevel > 0.0f ? 1.0f : 0.0f;
            Log("bedrock", "StartGame spawn=({},{},{}) runtime={} gamerules={}", x, y, z, motion.runtimeId,
                p.gamerules.size());
            for (const GameRuleI32& rule : p.gamerules) {
                if (!EqualsIgnoreCase(rule.name, "dodaylightcycle"))
                    continue;
                if (const bool* enabled = std::get_if<bool>(&rule.value)) {
                    game.World().SetDayCycle(*enabled);
                    Log("bedrock", "doDaylightCycle={}", *enabled);
                }
            }
            Log("bedrock", "time: dayCycleStopTime={} currentTick={}", p.dayCycleStopTime, p.currentTick);
            double known = 0.0;
            // Seed the sky until SetTime or SyncWorldClocks arrives. The simulation tick
            // can be unrelated to the daylight cycle, especially on server transfers.
            if (!game.World().GetTicks(known)) {
                if (p.dayCycleStopTime >= 0)
                    game.World().NoteTime(p.dayCycleStopTime);
                else if (p.currentTick > 0)
                    game.World().NoteTime(p.currentTick);
            }
            RequestChunkRadius();
            SendLoadingScreen(true);
            loading.startGameSeen = true;
            loading.spawnPoseConfirmed = false;
            loading.spawnPlacementPending = false;
            TraceJoin("StartGame handled");
            loading.startGameAt = std::chrono::steady_clock::now();
            game.Connection().stage = session::ConnectionStage::InGame;
            Log("bedrock", "StartGame handled -> waiting for PlayerSpawn");
        });
    }
}
