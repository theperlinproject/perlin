#include "client/systems/resources/Brand.hpp"
#include "util/Paths.hpp"
#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"

#include "client/systems/mods/ModManager.hpp"
#include "util/SimClock.hpp"
#include "util/GamePerformance.hpp"
#include "util/SystemInfo.hpp"
#include "client/systems/multiplayer/NbtJson.hpp"
#include "client/systems/multiplayer/PacketLog.hpp"
#include "client/systems/multiplayer/BlobCache.hpp"
#include "client/systems/multiplayer/DeviceProfile.hpp"
#include "client/systems/multiplayer/DefaultSkinGeometry.hpp"

#include "network/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/LoginClaims.hpp"
#include "network/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/BatchCodec.hpp"

#include <algorithm>
#include <unordered_set>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <mutex>
#include <random>
#include <set>
#include <streambuf>
#include <thread>
#include "util/Log.hpp"

namespace perlin {
    namespace {
        struct CachedLogin {
            std::shared_ptr<EC_KEY> key;
            xbox::Credentials creds;
            int64_t expires = 0;
            std::shared_future<bool> pending;
        };
        std::mutex gLoginMutex;
        std::map<std::string, CachedLogin> gLogins;

        int64_t TokenExpiry(const std::string& jwt) {
            const size_t a = jwt.find('.');
            const size_t b = a == std::string::npos ? a : jwt.find('.', a + 1);
            if (b == std::string::npos)
                return 0;
            const auto payload = json::Document::Parse(B64UrlDecode(jwt.substr(a + 1, b - a - 1)));
            return payload ? static_cast<int64_t>(payload->root()["exp"].number(0)) : 0;
        }

        int64_t NowSeconds() {
            return std::chrono::duration_cast<std::chrono::seconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        }

        bool Fresh(const CachedLogin& c) {
            return c.key && c.expires - NowSeconds() > 300;
        }

        void StoreLogin(const std::string& loginKey, EC_KEY* key, const xbox::Credentials& creds) {
            if (loginKey.empty() || !key)
                return;
            EC_KEY_up_ref(key);
            std::lock_guard lock(gLoginMutex);
            CachedLogin& c = gLogins[loginKey];
            c.key = std::shared_ptr<EC_KEY>(key, EC_KEY_free);
            c.creds = creds;
            c.expires = TokenExpiry(creds.multiplayerToken);
        }
    }

    using namespace batchcodec;

    GameSession::GameSession() : GameSession(BlockPalette::Instance()) {}

    GameSession::GameSession(BlockPalette& palette) : blockPalette(palette) {
        RegisterPacketHandlers();
        StartChunkWorker();
    }
    GameSession::~GameSession() {
        Disconnect();
        StopChunkWorker();
    }

    const char* GameSession::PacketName(uint32_t id) {
        return proto::PacketName(id);
    }

    namespace {

        std::optional<proto::LoginPacket>
        BuildOfflineLogin(int protocol, const std::string& playerName, const std::string& gameVersion,
                          const std::string& serverAddress, ClientIdentity& identity, int maxViewDistance,
                          const LoadedSkin& loadedSkin, const xbox::Credentials* online,
                          const std::string& nonce, std::string& error) {
            if (!identity.Valid() || identity.MultiplayerToken().empty()) {
                error = "no client identity";
                return std::nullopt;
            }
            std::string cpk = identity.PublicKeyB64();
            if (cpk.empty()) {
                error = "no identity public key";
                return std::nullopt;
            }

            auto signJwt = [&](const auto& header, const auto& payload) -> std::string {
                std::string h = B64Url(json::Write(header));
                std::string p = B64Url(json::Write(payload));
                std::vector<uint8_t> raw;
                if (!identity.Sign(h + "." + p, raw))
                    return {};
                return h + "." + p + "." + B64Url(raw.data(), raw.size());
            };

            const std::string identityJson =
                BuildIdentityJson(identity, online ? &online->chainJson : nullptr, error, playerName);
            if (identityJson.empty())
                return std::nullopt;

            const std::string skinData =
                loadedSkin.hasSkin() ? std::string(loadedSkin.skinRgba.begin(), loadedSkin.skinRgba.end())
                                     : std::string(64 * 64 * 4, '\xFF');
            std::random_device rd;
            const DeviceProfile device = LoadDeviceProfile();
            const int64_t clientRandomId =
                static_cast<int64_t>(((static_cast<uint64_t>(rd()) << 32) | rd()) >> 1);
            claims::ClientData skin;
            skin.ClientRandomId = clientRandomId;
            skin.MaxViewDistance = maxViewDistance;
            skin.DeviceId = device.id;
            skin.GameVersion = gameVersion;
            skin.SelfSignedId = DeriveSelfSignedId(clientRandomId, device.id);
            skin.SkinId = brand::MarkSkinId(std::string("default_") + (loadedSkin.slimArms ? "CustomSlim" : "Custom"));
            skin.SkinColor = "#b37b62";
            skin.ServerAddress = serverAddress;
            skin.Nonce = nonce;
            skin.SkinData = B64Standard(skinData);
            skin.ThirdPartyName = playerName;
            if (loadedSkin.hasSkin()) {
                skin.SkinImageWidth = loadedSkin.skinWidth;
                skin.SkinImageHeight = loadedSkin.skinHeight;
                skin.SkinId = brand::MarkSkinId(loadedSkin.skinId);
            }
            const char* geometry =
                loadedSkin.slimArms ? "geometry.humanoid.customSlim" : "geometry.humanoid.custom";
            skin.ArmSize = loadedSkin.slimArms ? "slim" : "wide";
            skin.SkinGeometryData = kDefaultSkinGeometryB64;
            skin.SkinGeometryDataEngineVersion = B64Standard("0.0.0");
            skin.SkinResourcePatch =
                B64Standard(std::string("{\"geometry\":{\"default\":\"") + geometry + "\"}}");
            if (loadedSkin.hasCape()) {
                skin.CapeData =
                    B64Standard(std::string(loadedSkin.capeRgba.begin(), loadedSkin.capeRgba.end()));
                skin.CapeImageWidth = loadedSkin.capeWidth;
                skin.CapeImageHeight = loadedSkin.capeHeight;
                skin.CapeId = loadedSkin.capeId;
                skin.CapeOnClassicSkin = true;
            }
            skin.DeviceOS = 1;
            skin.DeviceModel = device.model;
            skin.PlatformType = 1;
            skin.CurrentInputMode = 1;
            skin.DefaultInputMode = 2;
            {
                const uint64_t gib = sysinfo::TotalMemory() >> 20;
                skin.MemoryTier = gib < 1536 ? 0 : gib < 2048 ? 1 : gib < 4096 ? 2 : gib < 8192 ? 3 : 4;
            }
            const claims::Header skinHeader{.x5u = cpk};
            std::string skinJwt = signJwt(skinHeader, skin);
            if (skinJwt.empty()) {
                error = "skin JWT failed";
                return std::nullopt;
            }

            if (online) {
                auto part = [](const std::string& jwt, size_t index) {
                    size_t from = 0;
                    for (size_t i = 0; i < index; i++) {
                        from = jwt.find('.', from);
                        if (from == std::string::npos)
                            return std::string();
                        from++;
                    }
                    const size_t to = jwt.find('.', from);
                    return to == std::string::npos ? std::string()
                                                   : B64UrlDecode(jwt.substr(from, to - from));
                };
                std::string tokenInfo = "unreadable", chainInfo = "unreadable";
                if (auto t = json::Document::Parse(part(identity.MultiplayerToken(), 1))) {
                    const json::View r = t->root();
                    tokenInfo = "iss=" + r["iss"].str() + " aud=" + r["aud"].str() +
                                " xid=" + r["xid"].str() + " xname=" + r["xname"].str() +
                                " mid=" + r["mid"].str() + " ipt=" + r["ipt"].str() + " cpk " +
                                (r["cpk"].str() == cpk ? "matches" : "DIFFERS FROM") + " our key";
                }
                if (auto c = json::Document::Parse(online->chainJson)) {
                    chainInfo.clear();
                    int links = 0;
                    for (const json::View link : c->root()["chain"].items()) {
                        links++;
                        if (auto p = json::Document::Parse(part(link.str(), 1))) {
                            const json::View extra = p->root()["extraData"];
                            if (extra["XUID"].isString())
                                chainInfo += "xuid=" + extra["XUID"].str() +
                                             " name=" + extra["displayName"].str() +
                                             " titleId=" + extra["titleId"].str() + " ";
                        }
                    }
                    chainInfo += "(" + std::to_string(links) + " links)";
                }
                Log("login", "multiplayer token: {}", tokenInfo);
                Log("login", "certificate chain: {}", chainInfo);
                Log("login",
                    "client data: DeviceOS={} model='{}' deviceId={} playFabId={} selfSignedId={} "
                    "thirdPartyName={} serverAddress={} gameVersion={} inputMode={}/{} platformType={}",
                    skin.DeviceOS, skin.DeviceModel, skin.DeviceId, skin.PlayFabId, skin.SelfSignedId,
                    skin.ThirdPartyName, skin.ServerAddress, skin.GameVersion, skin.CurrentInputMode,
                    skin.DefaultInputMode, skin.PlatformType);
            }
            proto::LoginPacket login;
            login.protocolVersion = protocol;
            login.tokens.identity = identityJson;
            login.tokens.client = skinJwt;
            return login;
        }

    }

    bool GameSession::Connect(const std::string& host, uint16_t port) {
        if (IsJava()) return ConnectJava(host, port);
        const bool direct = !friendLease && !injectedTransport;
        bool connected = ConnectImpl(host, port, false);
        if (!connected && direct && session::ShouldRetryLoginProtocol(serverProtocol.load(), protocolOverride,
                                                        !Cancelled() && loginRejectedAsOutdated)) {
            Log("bedrock", "initial login rejected protocol {} as outdated; retrying once with {}",
                serverProtocol.load(), kBedrockProtocol);
            ResetForTransfer();
            connected = ConnectImpl(host, port, false, true);
        }
        return connected;
    }

    void GameSession::SetDisconnectInfo(int reason, const std::string& message, bool lost) {
        std::lock_guard<std::mutex> lk(disconnectMutex);
        if (disconnectInfo.happened && !lost)
            return;
        disconnectInfo.happened = true;
        disconnectInfo.reason = reason;
        disconnectInfo.message = message;
        disconnectInfo.connectionLost = lost;
    }

    void GameSession::SetOutdated(int who) {
        const int theirs = net ? net->Info().advertisedProtocol : 0;
        const std::string version = net ? net->Info().advertisedVersion : std::string();
        const int attempted = serverProtocol.load(std::memory_order_relaxed);
        const bool informative = session::IsInformativeAdvertisement(theirs, version);

        if (who == 0 && informative && theirs != attempted)
            who = theirs > attempted ? 1 : 2;
        if (who == 0)
            return;
        std::lock_guard<std::mutex> lk(disconnectMutex);
        disconnectInfo.happened = true;
        disconnectInfo.outdated = who;
        disconnectInfo.serverProtocol = informative ? theirs : 0;
        disconnectInfo.serverVersion = informative ? version : std::string();
        disconnectInfo.clientProtocol = attempted;
        disconnectInfo.clientVersion = gameVersion;
    }

    bool GameSession::RequestReconnect() {
        if (IsJava() || lastHost.empty() || transferring || (net && net->IsLocalLoopback()))
            return false;
        transferHost = lastHost;
        transferPort = lastPort;
        {
            std::lock_guard<std::mutex> lk(disconnectMutex);
            disconnectInfo = DisconnectInfo{};
        }
        transferRequested = true;
        return true;
    }

    bool GameSession::FinishAuthentication() {
        if (!authTask.valid())
            return true;
        const auto result = authTask.get();
        if (!result.first) {
            lastError = "online login failed: " + result.second;
            state = State::Failed;
            return false;
        }
        if (swapKey) {
            identity = std::make_unique<ClientIdentity>(swapKey.get());
            swapKey.reset();
        }
        identity->SetMultiplayerToken(onlineCreds.multiplayerToken, onlineCreds.issuer);
        if (!onlineCreds.gamertag.empty())
            playerName = onlineCreds.gamertag;
        return true;
    }

    bool GameSession::ConnectImpl(const std::string& host, uint16_t port, bool transfer, bool retryCurrent) {
        if (Cancelled()) return false;
        const bool embedded = injectedTransport && injectedTransport->IsLocalLoopback();
        const bool direct = !injectedTransport && !friendLease;
        loginRejectedAsOutdated = false;
        const int previousProtocol = serverProtocol.load(std::memory_order_relaxed);
        const std::string previousVersion = gameVersion;
        lastHost = host;
        lastPort = port;
        {
            std::lock_guard<std::mutex> lk(disconnectMutex);
            disconnectInfo = DisconnectInfo{};
        }
        if (!transfer)
            Disconnect();
        shieldItemId = -1;
        // Item registries merge within a connection; start each one empty.
        ServerBlocks::Instance().ClearItems();
        ResetServerGui();
        cameraEffects.Reset();
        ResetPlayerAbilities();
        ResetPlayerAttributes();
        chargedItemUseReset = false;
        serverUsingItem = false;
        serverStoppedUsingItem = false;
        ChunkCodec::ResetDimensions();
        lastError.clear();
        state = State::Connecting;
        diagLostLogged = false;
        ResetMovementProtocolState();
        startGameSeen = false;
        spawnSeen = false;
        repeatSpawn = false;
        latencyRequests = 0;
        latencyReplies = 0;
        latencyReplyFailures = 0;
        batchPipelineAttempted = false;
        receiveLatency = {};
        codecLatency = {};
        dispatchLatency = {};
        { std::lock_guard lock(txMutex); transmitLatency = {}; }
        transportPingMs = -1.0f;
        nextTransportSample = {};

        {
            std::lock_guard lk(statusMutex);
            ++itemStateRevision;
            itemSlotRevisions.fill(0);
            itemCooldownRevisions.clear();
            ResetContainerStateLocked();
            ForgetInventoryRequestsLocked(false);
            activeEffects.clear();
            pendingMovementEffects.clear();
            pendingEffectUpdates.clear();
            serverMotions.clear();
            itemCooldowns.Clear();
            itemCooldownDefinitions.clear();
            itemNames.clear();
            recipeUnlocks.Clear();
            creative.groups.clear();
            creative.items.clear();
            ++creative.version;
            creativeRaw.clear();
        }

        {
            std::lock_guard<std::mutex> lk(txMutex);
            cipher.reset();
            net.reset();
        }
        packs.Reset();
        packsExpected = 0;
        if (transfer && identity && identity->Valid()) {
        } else {

            std::shared_ptr<EC_KEY> cachedKey;
            int64_t cachedMinutes = 0;

            std::shared_future<bool> pendingLogin;
            onlineCreds = {};
            if ((account || embedded) && !accountKey.empty()) {
                std::lock_guard lock(gLoginMutex);
                if (const auto it = gLogins.find(accountKey); it != gLogins.end()) {
                    const CachedLogin& c = it->second;
                    if (!embedded && c.pending.valid() &&
                        c.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                        pendingLogin = c.pending;
                    else if (Fresh(c)) {
                        cachedKey = c.key;
                        onlineCreds = c.creds;
                        cachedMinutes = (c.expires - NowSeconds()) / 60;
                    }
                }
            }
            identity = cachedKey ? std::make_unique<ClientIdentity>(cachedKey.get())
                                 : std::make_unique<ClientIdentity>();
            if (!identity->Valid()) {
                lastError = "identity keygen failed";
                state = State::Failed;
                return false;
            }
            playerUuid = RandomUuid();
            if (cachedKey) {
                Log("auth", "reusing the sign-in from earlier ({} min left)", cachedMinutes);
                authTask =
                    std::async(std::launch::deferred, [] { return std::make_pair(true, std::string()); });
            } else if (pendingLogin.valid()) {
                const std::string publicKey = identity->PublicKeyB64();
                ClientIdentity* identityPtr = identity.get();
                authTask = std::async(std::launch::async, [this, pendingLogin, publicKey, identityPtr] {
                    pendingLogin.wait();
                    {
                        std::lock_guard lock(gLoginMutex);
                        if (const CachedLogin& c = gLogins[accountKey]; Fresh(c)) {
                            onlineCreds = c.creds;
                            swapKey = c.key;
                            return std::make_pair(true, std::string());
                        }
                    }
                    std::string authError;
                    const bool ok = account->LoginMinecraft(publicKey, kBedrockVersion, onlineCreds, authError);
                    if (ok)
                        StoreLogin(accountKey, identityPtr->Key(), onlineCreds);
                    return std::make_pair(ok, authError);
                });
            } else if (account && !embedded) {
                constexpr const char* kServiceGameVersion = kBedrockVersion;
                ClientIdentity* identityPtr = identity.get();
                const std::string publicKey = identity->PublicKeyB64();
                authTask =
                    std::async(std::launch::async, [this, publicKey, kServiceGameVersion, identityPtr] {
                        std::string authError;
                        const bool ok =
                            account->LoginMinecraft(publicKey, kServiceGameVersion, onlineCreds, authError);
                        if (ok)
                            StoreLogin(accountKey, identityPtr->Key(), onlineCreds);
                        return std::make_pair(ok, authError);
                    });
            } else if (identity->BuildMultiplayerToken(playerName, playerUuid).empty()) {
                lastError = "multiplayer token build failed";
                state = State::Failed;
                return false;
            }
        }
        Log("perlin", "connecting to {}:{} transport=nethernet", host, port);
        if (!FinishAuthentication() || Cancelled()) return false;
        if (injectedTransport) {
            net = std::move(injectedTransport);
        } else {
            SignalingRoute route = signalingRoute;
            if (transfer || route.port == 0) {
                route.port = port;
                if (transfer) route.https = host != "localhost" && host != "127.0.0.1" && host != "::1";
                route.fallbackPort = route.https && port == 19132 ? 443 : 0;
                route.httpFallback = route.https;
            }
            auto nether = std::make_unique<NetherNet>();
            const nethernet::JoinPreference preference{previousProtocol, previousVersion, protocolOverride,
                                                       versionOverride, transfer, retryCurrent};
            if (!(friendLease ? nether->ConnectFriend(*friendLease, *identity)
                              : nether->Connect(host, route, *identity, 10, preference))) {
                lastError = "transport: NetherNet: " + nether->LastError();
                state = State::Failed;
                return false;
            }
            net = std::move(nether);
        }
        if (Cancelled()) { net->Disconnect(); return false; }
        Log("perlin", "connected via NetherNet");
        serverProtocol = net->Info().protocol;
        if (serverProtocol <= 0) {
            lastError = net->LastError().empty() ? "server reported no protocol version" : net->LastError();
            state = State::Failed;
            return false;
        }

        serverAddress = friendLease ? friendLease->hostNetworkId : host + ":" + std::to_string(port);
        gameVersion = net->Info().version;
        if (gameVersion.empty())
            gameVersion = kBedrockVersion;
        if (!direct) {
            const auto protocolSelection = session::SelectLoginProtocol(
                serverProtocol.load(std::memory_order_relaxed), net->Info().advertisedProtocol,
                previousProtocol, transfer, protocolOverride, retryCurrent);
            using ProtocolSource = session::LoginProtocolSelection::Source;
            if (protocolSelection.source == ProtocolSource::Override) {
                Log("bedrock", "announcing protocol {} ({}) instead of {}", protocolOverride,
                    versionOverride.empty() ? gameVersion : versionOverride, serverProtocol.load());
                serverProtocol = protocolOverride;
                if (!versionOverride.empty())
                    gameVersion = versionOverride;
            } else if (protocolSelection.source == ProtocolSource::CurrentRetry) {
                serverProtocol = protocolSelection.protocol;
                gameVersion = kBedrockVersion;
                Log("bedrock", "retrying the destination with current protocol {} ({})",
                    serverProtocol.load(), gameVersion);
            } else if (protocolSelection.source == ProtocolSource::Advertisement) {
                const int theirs = protocolSelection.protocol;
                Log("bedrock", "speaking the server's protocol {} ({})", theirs, net->Info().advertisedVersion);
                serverProtocol = theirs;
                if (!net->Info().advertisedVersion.empty())
                    gameVersion = net->Info().advertisedVersion;
            } else if (protocolSelection.source == ProtocolSource::Transfer) {
                serverProtocol = protocolSelection.protocol;
                if (!previousVersion.empty())
                    gameVersion = previousVersion;
                Log("bedrock", "keeping protocol {} ({}) across transfer; destination advertises {}",
                    serverProtocol.load(), gameVersion, net->Info().advertisedProtocol);
            }
        }
        // A remote server on an older version: join it with its protocol and say so, or refuse it if
        // the player turned that off. The singleplayer server is never refused.
        if (serverProtocol < kBedrockProtocol && !net->IsLocalLoopback()) {
            if (!joinOlderServers) {
                lastError = "this server runs an older Minecraft (" + gameVersion +
                            "); turn on Join Older Servers in the settings to join it";
                SetOutdated(2);
                state = State::Failed;
                return false;
            }
            if (!transfer || previousProtocol != serverProtocol) {
                std::lock_guard<std::mutex> lk(serverUiMutex);
                toasts.push_back({"Older server", "This server runs Minecraft " + gameVersion + ", older than Perlin's " +
                                                      kBedrockVersion + ". Some things may not work."});
            }
        }
        net::context::SetProtocol(serverProtocol);
        Log("bedrock", "login profile: protocol {} version {}", serverProtocol.load(), gameVersion);
        if (!SendRequestNetworkSettings()) {
            lastError = "failed to send RequestNetworkSettings";
            state = State::Failed;
            return false;
        }
        state = State::WaitingNetworkSettings;
        if (!FinishAuthentication())
            return false;

        auto start = std::chrono::steady_clock::now();
        uint64_t seenPackets = diagPackets;
        while (!Cancelled() && state != State::InGame && state != State::Failed) {
            Update();
            if (diagPackets != seenPackets) {
                seenPackets = diagPackets;
                start = std::chrono::steady_clock::now();
            }
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(60)) {
                lastError = "handshake timed out in state " + std::to_string(static_cast<int>(state.load()));
                state = State::Failed;
            }
            if (state == State::InGame || state == State::Failed) break;
            if (net && net->SupportsReceiveWait())
                net->WaitForData(std::chrono::milliseconds(10));
            else
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return !Cancelled() && state == State::InGame;
    }

    void GameSession::Retire() {
        CancelConnect();
        Disconnect();
        StopChunkWorker();
    }

    void GameSession::Disconnect() {
        transferRequested = false;
        if (transferThread.joinable() && std::this_thread::get_id() != transferThreadId)
            transferThread.join();
        state = State::Disconnected;
        if (JavaTransport()) JavaTransport()->Close();
        StopBatchPipeline();
        if (net)
            net->Disconnect();
        { std::lock_guard<std::mutex> lk(scriptMutex); scriptMessages.Clear(); }
        entities.ClearServerAnimations();
        compressEnabled = false;
        cacheStatusSent = false;
        packsCompletedSent = false;
        radiusSent = false;
        localRadiusLimited = false;
    }

    bool GameSession::Transmit(uint32_t packetId, const std::vector<uint8_t>& body, bool reliable) {
        if (IsJava() || packetId > wire::PacketHeader::kIdMask)
            return false;
        // Every caller binds the settings for these bytes. Keep that snapshot
        // through taps and logging even if a reconnect changes the session.
        if (sentTapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(tapMutex);
            if (sentTap)
                sentTap(packetId, body);
        }
        if (replayMode)
            return true;
        packetlog::Record(true, packetId, body.data(), body.size());
        if ((packetId == 144 || packetId == 36 || packetId == 44 || packetId == 31) &&
            tapActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> tl(tapMutex);
            if (recordTap)
                recordTap(1, packetId, body);
        }
        if (dropOutActive.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(dropMutex);
            if (std::ranges::find(droppedOut, packetId) != droppedOut.end())
                return true;
        }
        const auto started = NetworkClock::now();
        std::lock_guard<std::mutex> txLock(txMutex);
        if (!net || !net->IsConnected())
            return false;
        const uint32_t header = wire::PacketHeader{.id = packetId}.Encode();
        const size_t payloadSize = body.size() + wire::VarUint32Size(header);
        const size_t contentSize = wire::VarUint32Size(static_cast<uint32_t>(payloadSize)) + payloadSize;
        const auto compression = session::SelectBatchCompression(compressAlgorithm, compressThreshold, contentSize);
        // Send immediately on the caller; no additional queue or batching timer.
        std::vector<uint8_t> content;
        const bool prefixed = compressEnabled && compression == session::BatchCompression::None;
        content.reserve(contentSize + (prefixed ? 1 : 0));
        if (prefixed) content.push_back(static_cast<uint8_t>(compression));
        wire::WriteVarUint32(content, static_cast<uint32_t>(payloadSize));
        wire::WriteVarUint32(content, header);
        content.insert(content.end(), body.begin(), body.end());
        std::vector<uint8_t> batch;
        if (!compressEnabled || prefixed) {
            batch = std::move(content);
        } else {
            std::vector<uint8_t> deflated;
            if (compression == session::BatchCompression::Snappy) {
                SnappyCompress(content, deflated);
            } else if (!RawDeflate(content, deflated)) {
                return false;
            }
            batch.reserve(deflated.size() + 1);
            batch.push_back(static_cast<uint8_t>(compression));
            batch.insert(batch.end(), deflated.begin(), deflated.end());
        }
        if (cipher && cipher->Active()) {
            if (!cipher->EncryptInPlace(batch)) { state = State::Failed; return false; }
        }
        const bool sent = reliable ? net->SendReliable(batch) : net->SendUnreliable(batch);
        if (sent) {
            txPackets++;
            txBytes += body.size();
        }
        transmitLatency.Add(std::chrono::duration<double, std::milli>(NetworkClock::now() - started).count());
        return sent;
    }

    void GameSession::Update() {
        if (Cancelled()) return;
        if (transferring && std::this_thread::get_id() != transferThreadId)
            return;
        std::unique_lock<std::mutex> updateLock(updateMutex, std::defer_lock);
        if (std::this_thread::get_id() != transferThreadId)
            updateLock.lock();
        if (Cancelled()) return;
        if (IsJava()) { UpdateJava(); return; }
        if (transferRequested && !transferring && std::this_thread::get_id() != transferThreadId) {
            BeginTransfer();
            return;
        }
        ExpirePredictions();
        if (state == State::InGame) {
            InvPump();
            UpdateColumnLod();
            if (clientGen)
                FillUnstreamedColumns();
        }
        if (startGameSeen && !initializedSent)
            FinishLoadingIfReady();
        if (initializedSent && spawnPlacementPending && (!spawnPlacementNeedsPose || spawnPoseConfirmed)) {
            const auto current = GetPose();
            if (current.known && session::TerrainFootprintReady(current.x, current.z, 0.5,
                    [&](int cx, int cz) { return ColumnSettled(cx, cz) && netLevel.ColumnReady(cx, cz); })) {
                spawnPlacementPending = false;
                Log("bedrock", "spawn terrain ready at ({},{},{})", current.x, current.y, current.z);
            }
        }
        if (state == State::InGame && initializedSent && localRadiusLimited)
            SendRequestChunkRadius();
        if (dimAckPending) {
            const auto destination = GetPose();
            const bool local = net && net->IsLocalLoopback();
            // Perlite resumes interactions after the ack. Wait for the
            // destination columns intersecting the player's collision footprint.
            const bool ready = destination.known &&
                session::TerrainFootprintReady(destination.x, destination.z, local ? 0.5 : 16.0,
                    [&](int cx, int cz) {
                        return ColumnSettled(cx, cz) && (!local || netLevel.HasChunk(cx, cz));
                    });
            if (ready || std::chrono::steady_clock::now() - dimAckSince > std::chrono::seconds(4))
                FinishDimensionChange();
        }
        if (!replayMode && state == State::InGame && !transferring && !transferRequested && !diagLostLogged &&
            lastPacketMs.load() != 0 && net && !net->HasLivenessTimeout()) {
            const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch())
                                      .count();

            if (nowMs - lastPacketMs.load() > 120000) {
                diagLostLogged = true;
                std::string why = "The server stopped responding (no data for 2 minutes).";
                {
                    std::lock_guard<std::mutex> lk(disconnectMutex);
                    if (!lastViolation.empty())
                        why += "\nThe server had just reported: " + lastViolation;
                }
                SetDisconnectInfo(-1, why, true);
                lastError = "connection lost";
                state = State::Failed;
                Log("net", "CONNECTION LOST (silence watchdog) {}", why);
            }
        }
        if (!net || state == State::Disconnected || state == State::Failed)
            return;
        if (state == State::InGame && !batchPipelineAttempted && !transferring)
            StartBatchPipeline();
        if (NetworkClock::now() >= nextTransportSample) {
            const auto stats = net->Stats();
            transportPingMs.store(static_cast<float>(stats.rttMs), std::memory_order_relaxed);
            nextTransportSample = NetworkClock::now() + std::chrono::seconds(1);
        }
        if (!net->IsConnected()) {
            // The transport can close immediately after queueing a Bedrock
            // DisconnectPacket. Preserve that explicit reason if present.
            PreparedBatch finalBatch;
            while (NextBatch(finalBatch)) {
                HandleBatch(std::move(finalBatch));
                if (state == State::Failed)
                    return;
            }
            // The decoder may still be preparing the final DisconnectPacket.
            if (batchPipeline.Active() && !batchPipeline.Drained()) return;
            if (!diagLostLogged) {
                diagLostLogged = true;
                const std::string why = net->LastError().empty() ? "transport closed" : net->LastError();
                Log("net", "CONNECTION LOST (transport closed) state={} lastError='{}' transport='{}'",
                    static_cast<int>(state.load()), lastError, why);
                // During a normal transfer, the old connection may close. A
                // failed destination connection still must terminate the join.
                if (state != State::InGame || (!transferring && !transferRequested)) {
                    SetDisconnectInfo(-1, why, true);
                    lastError = "connection lost: " + why;
                    state = State::Failed;
                }
            }
            return;
        }
        {
            auto t = std::chrono::steady_clock::now();
            if (diagAt.time_since_epoch().count() == 0) {
                diagAt = t;
            } else if (t - diagAt >= std::chrono::seconds(5)) {
                diagAt = t;
                uint64_t n = diagPackets;
                bool known;
                {
                    std::lock_guard<std::mutex> lk(timeMutex);
                    known = timeTotal >= 0;
                }
                Log("net", "5s: {} packets (last id {} {}), state={}, time {}, chunks={}",
                    (n - diagPrevPackets), diagLastId.load(), PacketName(diagLastId),
                    static_cast<int>(state.load()), (known ? "known" : "UNKNOWN"), chunksReceived.load());
                const auto stats = net->Stats();
                const auto queue = receiveLatency.Read(), codec = codecLatency.Read(), dispatch = dispatchLatency.Read();
                LatencySamples txSnapshot;
                { std::unique_lock lock(txMutex, std::try_to_lock);
                  if (lock.owns_lock()) txSnapshot = transmitLatency; }
                const auto tx = txSnapshot.Read();
                Log("net-latency", "rtt={}ms jitter={}ms route={} mtu={} retransmits={} sendQueued={} receiveQueued={} preparedQueued={} async={}",
                    stats.rttMs, stats.jitterMs, stats.route, stats.mtu, stats.retransmits,
                    stats.bufferedSendBytes, stats.bufferedReceiveBytes, batchPipeline.PendingBytes(), batchPipeline.Active() && !batchPipeline.Drained());
                Log("net-latency", "arrival-to-dispatch p50/p95/p99={}/{}/{}ms n={} codec={}/{}/{}ms dispatch={}/{}/{}ms tx={}/{}/{}ms",
                    queue.p50, queue.p95, queue.p99, queue.count, codec.p50, codec.p95, codec.p99,
                    dispatch.p50, dispatch.p95, dispatch.p99, tx.p50, tx.p95, tx.p99);
                diagPrevPackets = n;
                const uint64_t other = otherSubClientPackets.load(std::memory_order_relaxed);
                if (other != diagPrevOtherSubClientPackets) {
                    Log("net", "sub-client routing: ignored {} packets for unsupported sub-clients ({} total)",
                        other - diagPrevOtherSubClientPackets, other);
                    diagPrevOtherSubClientPackets = other;
                }
                std::map<uint32_t, uint64_t> counts;
                {
                    std::lock_guard<std::mutex> lk(idCountMutex);
                    counts = idCounts;
                }
                std::string line;
                for (const auto& [pid, c] : counts)
                    line += " " + std::string(PacketName(pid)) + "=" + std::to_string(c);
                Log("net", "totals by packet:{}", line);
                Log("net", "latency requests={} replies={} failed={} txPackets={} initialized={}",
                    latencyRequests.load(), latencyReplies.load(), latencyReplyFailures.load(),
                    txPackets.load(), initializedSent.load());
            }
        }
        PreparedBatch msg;
        const auto receiveStart = std::chrono::steady_clock::now();
        int handled = 0;
        const auto receiveBudget = std::chrono::milliseconds(
            !Initialized() ? 12 : (batchPipeline.PendingCount() >= 32 || batchPipeline.PendingBytes() >= 1024 * 1024 ? 8 : 4));
        while (!Cancelled() && NextBatch(msg)) {
            HandleBatch(std::move(msg));
            if (state == State::Failed)
                return;
            ++handled;
            if (std::chrono::steady_clock::now() - receiveStart > receiveBudget) {
                if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                    Log("net", "receive budget reached batches={} afterAuthTick={}", handled, LastAuthTick());
                break;
            }
        }
        if (state == State::ResourcePacks) {
            const auto again = packs.Tick();
            if (again.step == PackDownloader::Step::Failed) {
                lastError = "resource pack download failed: " + again.message;
                state = State::Failed;
            } else if (again.step == PackDownloader::Step::RequestChunk) {
                for (const uint32_t index : again.chunks)
                    if (!Send(proto::ResourcePackChunkRequestPacket{.packId = again.packId, .chunkIndex = index}))
                        Log("packs", "could not send retry for chunk {} of {}", index, again.packId);
            }
        }
    }

    void GameSession::StartBatchPipeline() {
        batchPipelineAttempted = true;
        // NetherNet is already transport-encrypted. Keep the ordered codec
        // barriers for settings, handshake, transfer and disconnect.
        if (!net || replayMode || !compressEnabled || cipher || !net->SupportsReceiveWait()) return;
        if (batchPipeline.Start(*net, [](ReceivedBatch&& incoming) {
                constexpr uint32_t barriers[] = {proto::NetworkSettingsPacket::kId,
                    proto::ServerToClientHandshakePacket::kId, proto::TransferPacket::kId,
                    proto::DisconnectPacket::kId};
                return Prepare(std::move(incoming), nullptr, true, barriers);
            }))
            Log("net", "ordered asynchronous receive codec enabled");
    }

    void GameSession::StopBatchPipeline() {
        batchPipeline.Stop();
        transportPingMs = -1.0f;
    }

    bool GameSession::NextBatch(PreparedBatch& out) {
        if (batchPipeline.Active()) {
            if (batchPipeline.PopOrDecode(*net, out)) return true;
            if (!batchPipeline.Drained()) return false;
            // After a barrier, the worker cannot consume any more bytes.
            // Join it only on teardown: the frame must not wait for its
            // receive-wait timeout.
        }
        ReceivedBatch received;
        if (!net || !net->TryReceiveTimed(received)) return false;
        out = Prepare(std::move(received), cipher.get(), compressEnabled);
        out.ready = NetworkClock::now();
        return true;
    }

    void GameSession::HandleBatch(PreparedBatch batch) {
        if (Cancelled()) return;
        const auto dispatchStarted = NetworkClock::now();
        if (batch.received != NetworkClock::time_point{})
            receiveLatency.Add(std::chrono::duration<double, std::milli>(dispatchStarted - batch.received).count());
        if (batch.decoding != NetworkClock::time_point{} && batch.ready >= batch.decoding)
            codecLatency.Add(std::chrono::duration<double, std::milli>(batch.ready - batch.decoding).count());
        struct DispatchTimer {
            LatencySamples& samples;
            NetworkClock::time_point start;
            ~DispatchTimer() { samples.Add(std::chrono::duration<double, std::milli>(NetworkClock::now() - start).count()); }
        } timer{dispatchLatency, dispatchStarted};
        if (!batch.error.empty()) {
            lastError = std::move(batch.error);
            state = State::Failed;
            return;
        }
        rxWireBytes += batch.wireBytes;
        if (batch.bytes.size() == batch.offset) return;
        wire::Reader r(batch.bytes.data() + batch.offset, batch.bytes.size() - batch.offset);
        for (;;) {
            wire::FramedPacket packet;
            const auto result = wire::ReadFramedPacket(r, packet);
            if (result == wire::PacketReadResult::End) return;
            if (result != wire::PacketReadResult::Packet) {
                lastError = result == wire::PacketReadResult::TruncatedBatch
                    ? "truncated batch" : "truncated packet header";
                state = State::Failed;
                return;
            }
            if (!packet.header.ForPrimaryClient()) {
                otherSubClientPackets.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            const std::vector<uint8_t> body(packet.body.begin(), packet.body.end());
            if (Cancelled()) return;
            OnGamePacket(packet.header.id, body);
            if (Cancelled() || state == State::Failed) return;
        }
    }

    bool GameSession::SendRequestNetworkSettings() {
        proto::RequestNetworkSettingsPacket request;
        request.clientProtocol = serverProtocol;
        return Send(request);
    }

    bool GameSession::SendLogin() {
        std::string error;
        const bool useOnlineIdentity = !onlineCreds.multiplayerToken.empty();
        const auto login = BuildOfflineLogin(
            serverProtocol, playerName, gameVersion, serverAddress, *identity, maxViewDistance, skin,
            useOnlineIdentity ? &onlineCreds : nullptr, friendLease ? friendLease->nonce : std::string(), error);
        if (!login) {
            lastError = "login build failed: " + error;
            return false;
        }
        Log("bedrock", "sending Login (protocol {})", serverProtocol.load());
        return Send(*login);
    }

    bool
    GameSession::SendResourcePackResponse(proto::ResourcePackClientResponsePacketResponseStatus status) {
        using Status = proto::ResourcePackClientResponsePacketResponseStatus;
        const char* name = "resourcepackstackfinished";
        switch (status) {
        case Status::Refused:
            name = "cancel";
            break;
        case Status::SendPacks:
            name = "downloading";
            break;
        case Status::HaveAllPacks:
            name = "downloadingfinished";
            break;
        default:
            break;
        }
        Log("bedrock", "ResourcePackClientResponse {}", static_cast<int>(status));
        proto::ResourcePackClientResponsePacket p;
        p.responseStatus = status;
        p.responseStatusName = name;
        return Send(p);
    }

    void GameSession::FinishLoadingIfReady() {
        const auto now = std::chrono::steady_clock::now();
        const auto current = GetPose();
        const bool initialRemoteSpawn = spawnSeen && !repeatSpawn && !dimAckPending &&
            net && !net->IsLocalLoopback() && now - spawnAt >= std::chrono::seconds(1);
        const auto ready = session::SelectSpawnTerrain(
            current.x, current.z, current.known, initialRemoteSpawn && !spawnPoseConfirmed, viewCenterChunk[0],
            viewCenterChunk[1], viewRadiusChunks,
            [&](int cx, int cz) { return ColumnSettled(cx, cz) && netLevel.ColumnReady(cx, cz); });
        const bool waitingForTerrain = ready == session::SpawnTerrain::Wait;
        // Some proxies send PlayerSpawn and wait for its ACK before sending any terrain.
        if (waitingForTerrain && !session::CanAcknowledgeSpawnBeforeTerrain(
                                     initialRemoteSpawn, current.known, ChunksReceived(), viewRadiusChunks))
            return;
        // Some older proxies omit PlayerSpawn; tolerate that only after terrain actually exists.
        if (!spawnSeen && now - startGameAt <= std::chrono::seconds(8)) return;
        // The initial StartGame starts a loading screen. A subsequent
        // PlayerSpawn on the same connection does not necessarily do so.
        if (!repeatSpawn) SendLoadingScreen(false);
        const bool publisher = ready == session::SpawnTerrain::Publisher;
        // The ACK carries only the runtime ID. A publisher fallback also needs
        // authoritative placement before the collision footprint can be checked.
        spawnPlacementNeedsPose = publisher;
        spawnPlacementPending = publisher || waitingForTerrain;
        if (SendSetLocalPlayerAsInitialized()) {
            repeatSpawn = false;
            if (publisher)
                Log("bedrock", "initialization ACK at streamed publisher column ({},{}); waiting for authoritative player placement",
                    viewCenterChunk[0].load(), viewCenterChunk[1].load());
            else if (waitingForTerrain)
                Log("bedrock", "initialization ACK sent before terrain; waiting for spawn columns");
        } else {
            spawnPlacementPending = false;
        }
    }

    bool GameSession::SendClientCacheStatus() {
        return Send(proto::ClientCacheStatusPacket{.enabled = BlobCache::Instance().Usable()});
    }

    bool GameSession::SendRequestChunkRadius() {
        if (IsJava()) {
            // JavaTickStart sends C15 when the clamped view distance changes.
            grantedRadius = chunkRadius;
            return true;
        }
        proto::RequestChunkRadiusPacket p;
        const int requested = chunkRadius;
        p.chunkRadius = session::RequestedStreamingRadius(requested, net && net->IsLocalLoopback(),
                                                          initializedSent.load());
        p.maxRadius = std::max(requested, maxViewDistance);
        Log("bedrock", "RequestChunkRadius {}", p.chunkRadius);
        if (!Send(p))
            return false;
        localRadiusLimited = p.chunkRadius < requested;
        return true;
    }

    bool GameSession::SendSetLocalPlayerAsInitialized() {
        if (runtimeId == 0)
            return false;
        proto::SetLocalPlayerAsInitializedPacket p;
        p.runtimeEntityId = runtimeId;
        Log("bedrock", "SetLocalPlayerAsInitialized");
        if (!Send(p))
            return false;
        initializedSent = true;
        return true;
    }

    bool GameSession::SendLoadingScreen(bool start, std::optional<uint32_t> id) {
        proto::ServerboundLoadingScreenPacket p;
        p.type = start ? 1 : 2;
        p.loadingScreenId = id;
        return Send(p);
    }

    void GameSession::BeginTransfer() {
        transferRequested = false;
        if (Cancelled()) return;
        if (transferThread.joinable())
            transferThread.join();
        transferring = true;
        transferThreadId = std::thread::id();
        const std::string host = transferHost;
        const uint16_t port = transferPort;
        transferThread = std::thread([this, host, port] {
            transferThreadId = std::this_thread::get_id();
            Log("bedrock", "transferring to {}:{}", host, port);
            if (Cancelled()) { transferring = false; return; }
            ResetForTransfer();
            bool connected = ConnectImpl(host, port, true);
            if (!connected && !friendLease &&
                session::ShouldRetryLoginProtocol(serverProtocol.load(), protocolOverride,
                                                     !Cancelled() && loginRejectedAsOutdated)) {
                Log("bedrock", "destination rejected protocol {} as outdated; reconnecting once with {}",
                    serverProtocol.load(), kBedrockProtocol);
                // Use a fresh transport, compressor and cipher. Keep the existing
                // authenticated identity; the selected codec and both login version
                // fields are set together before RequestNetworkSettings is sent.
                ResetForTransfer();
                connected = ConnectImpl(host, port, true, true);
            }
            if (!connected)
                Log("bedrock", "transfer failed: {}", lastError);
            else
                Log("bedrock", "transfer complete");
            transferring = false;
        });
        while (transferThreadId == std::thread::id())
            std::this_thread::yield();
    }

    void GameSession::ResetForTransfer() {
        StopBatchPipeline();
        { std::lock_guard<std::mutex> lk(scriptMutex); scriptMessages.Clear(); }
        grantedRadius.store(0);
        viewRadiusChunks = 0;
        {
            std::lock_guard<std::mutex> lk(txMutex);
            if (net)
                net->Disconnect();
        }
        ResetWorldForDimension();
        entities.Clear();
        compressEnabled = false;
        cacheStatusSent = false;
        packsCompletedSent = false;
        radiusSent = false;
        startGameSeen = false;
        spawnSeen = false;
        repeatSpawn = false;
        initializedSent = false;
        gotSpawn = false;
        runtimeId = 0;
        uniqueId = 0;
        ResetPlayerState();
        pose = PlayerPose{};
        haveLastAuthPos = false;
        haveStartPos = false;
        ResetMovementProtocolState();
        dimAckPending = false;
        diagLostLogged = false;
        chunksReceived = 0;
        state = State::Connecting;
    }

    void GameSession::DropFormsForWorldChange() {
        {
            std::lock_guard<std::mutex> lk(serverUiMutex);
            pendingForms.clear();
            openBook.reset();
            javaForms.clear();
            signForms.clear();
            pendingDdui.clear();
            openDdui.clear();
            dduiState.Clear();
        }
        formClosed = true;
    }

    void GameSession::ResetWorldForDimension() {
        ClearLocalActors();
        viewRadiusChunks = 0;
        std::lock_guard commitLock(chunkCommitMutex);
        DropFormsForWorldChange();
        CancelQueuedChunkWork();
        netLevel.Clear();
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        chunkChanges.clear();
        blockEntities.Clear();
        {
            std::lock_guard<std::mutex> blk(blobMutex);
            blobWaits.clear();
            blobWaiters.clear();
        }
        std::lock_guard<std::mutex> lk(reqMutex);
        seenColumns.clear();
        requestedSlots.clear();
        colPending.clear();
        reqQueue = {};
        reqQueueFar = {};
        columns.clear();
        lodScanCentre[0] = lodScanCentre[1] = INT32_MIN;
        inflight.clear();
        retries.clear();
    }

    void GameSession::FinishDimensionChange() {
        if (!dimAckPending.exchange(false))
            return;
        Log("bedrock", "dimension {} loaded, acknowledging", dimensionId.load());
        if (PERLIN_ENV("PERLIN_BLOCK_DEBUG")) {
            const auto current = GetPose();
            const bool settled = ColumnSettled(static_cast<int>(std::floor(current.x)) >> 4,
                                               static_cast<int>(std::floor(current.z)) >> 4);
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - dimAckSince)
                                     .count();
            Log("bedrock", "dimension_ack afterAuthTick={} elapsedMs={} columnSettled={} pos=({},{},{})",
                LastAuthTick(), elapsed, settled, current.x, current.y, current.z);
        }
        SendPlayerAction(static_cast<uint32_t>(proto::Action::DimensionChangeAck), 0, 0, 0, 0);
        SendLoadingScreen(false, dimLoadingId);
    }

    void GameSession::PrewarmLogin(std::shared_ptr<xbox::Account> account, const std::string& loginKey) {
        if (!account || loginKey.empty())
            return;
        std::lock_guard lock(gLoginMutex);
        CachedLogin& c = gLogins[loginKey];
        if (Fresh(c) ||
            (c.pending.valid() && c.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
            return;
        c.pending = std::async(std::launch::async, [account, loginKey] {
                        auto identity = std::make_unique<ClientIdentity>();
                        if (!identity->Valid())
                            return false;

                        for (int attempt = 1; attempt <= 3; attempt++) {
                            xbox::Credentials creds;
                            std::string error;
                            if (account->LoginMinecraft(identity->PublicKeyB64(), kBedrockVersion, creds, error)) {
                                StoreLogin(loginKey, identity->Key(), creds);
                                Log("auth", "signed in ahead of the join");
                                return true;
                            }
                            Log("auth", "early sign-in attempt {} failed: {}", attempt, error);
                            std::this_thread::sleep_for(std::chrono::milliseconds(800 * attempt));
                        }
                        return false;
                    }).share();
    }

}
