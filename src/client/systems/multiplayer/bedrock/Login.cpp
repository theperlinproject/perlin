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

#include "network/bedrock/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/bedrock/LoginClaims.hpp"
#include "network/bedrock/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/bedrock/BatchCodec.hpp"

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
            skin.SkinId =
                brand::MarkSkinId(std::string("default_") + (loadedSkin.slimArms ? "CustomSlim" : "Custom"));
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

    bool GameSession::ConnectWithRetry(const std::string& host, uint16_t port, bool transfer) {
        const bool direct = !connectionState.friendLease && !bedrockSession.injectedTransport;
        const nethernet::JoinPreference preference{
            connectionState.serverProtocol.load(), connectionState.gameVersion,
            connectionState.protocolOverride, connectionState.versionOverride, transfer};
        if (ConnectImpl(host, port, preference))
            return true;
        if (!direct || Cancelled() || !bedrockSession.net)
            return false;
        auto retry =
            session::SelectLoginRetry(bedrockSession.net->Info(), connectionState.protocolOverride,
                                      connectionState.loginRejection, connectionState.joinOlderServers);
        if (!retry)
            return false;
        retry->transfer = transfer;
        Log("bedrock", "server rejected protocol {}; retrying once with {}",
            connectionState.serverProtocol.load(),
            retry->retryCurrent ? kBedrockProtocol : retry->overrideProtocol);
        ResetForTransfer();
        return ConnectImpl(host, port, *retry);
    }

    void GameSession::SetOutdated(int who) {
        const int theirs = bedrockSession.net ? bedrockSession.net->Info().advertisedProtocol : 0;
        const std::string version =
            bedrockSession.net ? bedrockSession.net->Info().advertisedVersion : std::string();
        const int attempted = connectionState.serverProtocol.load(std::memory_order_relaxed);
        const bool informative = session::IsInformativeAdvertisement(theirs, version);

        if (who == 0 && informative && theirs != attempted)
            who = theirs > attempted ? 1 : 2;
        if (who == 0)
            return;
        std::lock_guard<std::mutex> lk(connectionState.disconnectMutex);
        connectionState.disconnectInfo.happened = true;
        connectionState.disconnectInfo.outdated = who;
        connectionState.disconnectInfo.serverProtocol = informative ? theirs : 0;
        connectionState.disconnectInfo.serverVersion = informative ? version : std::string();
        connectionState.disconnectInfo.clientProtocol = attempted;
        connectionState.disconnectInfo.clientVersion = connectionState.gameVersion;
    }

    bool GameSession::FinishAuthentication() {
        if (!connectionState.authTask.valid())
            return true;
        const auto result = connectionState.authTask.get();
        if (!result.first) {
            lastError = "online login failed: " + result.second;
            state = State::Failed;
            return false;
        }
        if (connectionState.swapKey) {
            identity = std::make_unique<ClientIdentity>(connectionState.swapKey.get());
            connectionState.swapKey.reset();
        }
        identity->SetMultiplayerToken(connectionState.onlineCreds.multiplayerToken,
                                      connectionState.onlineCreds.issuer);
        if (!connectionState.onlineCreds.gamertag.empty())
            playerName = connectionState.onlineCreds.gamertag;
        return true;
    }

    bool GameSession::ConnectImpl(const std::string& host, uint16_t port,
                                  const nethernet::JoinPreference& preference) {
        const bool transfer = preference.transfer;
        if (Cancelled())
            return false;
        const bool embedded =
            bedrockSession.injectedTransport && bedrockSession.injectedTransport->IsLocalLoopback();
        const bool direct = !bedrockSession.injectedTransport && !connectionState.friendLease;
        connectionState.loginRejection = session::OutdatedSide::None;
        const int previousProtocol = connectionState.serverProtocol.load(std::memory_order_relaxed);
        const std::string previousVersion = connectionState.gameVersion;
        connectionState.lastHost = host;
        connectionState.lastPort = port;
        {
            std::lock_guard<std::mutex> lk(connectionState.disconnectMutex);
            connectionState.disconnectInfo = DisconnectInfo{};
        }
        if (!transfer)
            Disconnect();
        connectionState.shieldItemId = -1;
        // Item registries merge within a connection; start each one empty.
        ServerBlocks::Instance().ClearItems();
        ResetServerGui();
        cameraEffects.Reset();
        ResetLocalPlayer();
        ChunkCodec::ResetDimensions();
        lastError.clear();
        state = State::Connecting;
        networkStats.diagLostLogged = false;
        ResetMovementProtocolState();
        loadProgress.ResetSpawn();
        networkStats.latencyRequests = 0;
        networkStats.latencyReplies = 0;
        networkStats.latencyReplyFailures = 0;
        bedrockSession.batchPipelineAttempted = false;
        networkStats.receiveLatency = {};
        networkStats.codecLatency = {};
        networkStats.dispatchLatency = {};
        {
            std::lock_guard lock(bedrockSession.txMutex);
            networkStats.transmitLatency = {};
        }
        networkStats.transportPingMs = -1.0f;
        networkStats.nextTransportSample = {};

        {
            std::lock_guard lk(statusMutex);
            ResetSessionItemsLocked();
            ResetActiveEffectsLocked();
            inventoryState.itemCooldownDefinitions.clear();
            inventoryState.itemNames.clear();
            ResetCreativeCatalogLocked();
        }

        {
            std::lock_guard<std::mutex> lk(bedrockSession.txMutex);
            bedrockSession.cipher.reset();
            bedrockSession.net.reset();
        }
        connectionState.packs.Reset();
        connectionState.packsExpected = 0;
        if (transfer && identity && identity->Valid()) {
        } else {

            std::shared_ptr<EC_KEY> cachedKey;
            int64_t cachedMinutes = 0;

            std::shared_future<bool> pendingLogin;
            connectionState.onlineCreds = {};
            if ((account || embedded) && !connectionState.accountKey.empty()) {
                std::lock_guard lock(gLoginMutex);
                if (const auto it = gLogins.find(connectionState.accountKey); it != gLogins.end()) {
                    const CachedLogin& c = it->second;
                    if (!embedded && c.pending.valid() &&
                        c.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                        pendingLogin = c.pending;
                    else if (Fresh(c)) {
                        cachedKey = c.key;
                        connectionState.onlineCreds = c.creds;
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
            connectionState.playerUuid = RandomUuid();
            if (cachedKey) {
                Log("auth", "reusing the sign-in from earlier ({} min left)", cachedMinutes);
                connectionState.authTask = std::async(std::launch::deferred, [] {
                    return std::make_pair(true, std::string());
                });
            } else if (pendingLogin.valid()) {
                const std::string publicKey = identity->PublicKeyB64();
                ClientIdentity* identityPtr = identity.get();
                connectionState.authTask =
                    std::async(std::launch::async, [this, pendingLogin, publicKey, identityPtr] {
                        pendingLogin.wait();
                        {
                            std::lock_guard lock(gLoginMutex);
                            if (const CachedLogin& c = gLogins[connectionState.accountKey]; Fresh(c)) {
                                connectionState.onlineCreds = c.creds;
                                connectionState.swapKey = c.key;
                                return std::make_pair(true, std::string());
                            }
                        }
                        std::string authError;
                        const bool ok = account->LoginMinecraft(publicKey, kBedrockVersion,
                                                                connectionState.onlineCreds, authError);
                        if (ok)
                            StoreLogin(connectionState.accountKey, identityPtr->Key(),
                                       connectionState.onlineCreds);
                        return std::make_pair(ok, authError);
                    });
            } else if (account && !embedded) {
                constexpr const char* kServiceGameVersion = kBedrockVersion;
                ClientIdentity* identityPtr = identity.get();
                const std::string publicKey = identity->PublicKeyB64();
                connectionState.authTask =
                    std::async(std::launch::async, [this, publicKey, kServiceGameVersion, identityPtr] {
                        std::string authError;
                        const bool ok = account->LoginMinecraft(publicKey, kServiceGameVersion,
                                                                connectionState.onlineCreds, authError);
                        if (ok)
                            StoreLogin(connectionState.accountKey, identityPtr->Key(),
                                       connectionState.onlineCreds);
                        return std::make_pair(ok, authError);
                    });
            } else if (identity->BuildMultiplayerToken(playerName, connectionState.playerUuid).empty()) {
                lastError = "multiplayer token build failed";
                state = State::Failed;
                return false;
            }
        }
        Log("perlin", "connecting to {}:{} transport=nethernet", host, port);
        if (!FinishAuthentication() || Cancelled())
            return false;
        if (bedrockSession.injectedTransport) {
            bedrockSession.net = std::move(bedrockSession.injectedTransport);
        } else {
            SignalingRoute route = signalingRoute;
            if (transfer || route.port == 0) {
                route.port = port;
                if (transfer)
                    route.https = host != "localhost" && host != "127.0.0.1" && host != "::1";
                route.fallbackPort = route.https && port == 19132 ? 443 : 0;
                route.httpFallback = route.https;
            }
            auto nether = std::make_unique<NetherNet>();
            if (!(connectionState.friendLease ? nether->ConnectFriend(*connectionState.friendLease, *identity)
                                              : nether->Connect(host, route, *identity, 10, preference))) {
                lastError = "transport: NetherNet: " + nether->LastError();
                state = State::Failed;
                return false;
            }
            bedrockSession.net = std::move(nether);
        }
        if (Cancelled()) {
            bedrockSession.net->Disconnect();
            return false;
        }
        Log("perlin", "connected via NetherNet");
        connectionState.serverProtocol = bedrockSession.net->Info().protocol;
        if (connectionState.serverProtocol <= 0) {
            lastError = bedrockSession.net->LastError().empty() ? "server reported no protocol version"
                                                                : bedrockSession.net->LastError();
            state = State::Failed;
            return false;
        }

        connectionState.serverAddress = connectionState.friendLease
                                            ? connectionState.friendLease->hostNetworkId
                                            : host + ":" + std::to_string(port);
        connectionState.gameVersion = bedrockSession.net->Info().version;
        if (connectionState.gameVersion.empty())
            connectionState.gameVersion = kBedrockVersion;
        if (!direct) {
            const auto protocolSelection = session::SelectLoginProtocol(
                connectionState.serverProtocol.load(std::memory_order_relaxed),
                bedrockSession.net->Info().advertisedProtocol, previousProtocol, transfer,
                connectionState.protocolOverride, preference.retryCurrent);
            using ProtocolSource = session::LoginProtocolSelection::Source;
            if (protocolSelection.source == ProtocolSource::Override) {
                Log("bedrock", "announcing protocol {} ({}) instead of {}", connectionState.protocolOverride,
                    connectionState.versionOverride.empty() ? connectionState.gameVersion
                                                            : connectionState.versionOverride,
                    connectionState.serverProtocol.load());
                connectionState.serverProtocol = connectionState.protocolOverride;
                if (!connectionState.versionOverride.empty())
                    connectionState.gameVersion = connectionState.versionOverride;
            } else if (protocolSelection.source == ProtocolSource::CurrentRetry) {
                connectionState.serverProtocol = protocolSelection.protocol;
                connectionState.gameVersion = kBedrockVersion;
                Log("bedrock", "retrying the destination with current protocol {} ({})",
                    connectionState.serverProtocol.load(), connectionState.gameVersion);
            } else if (protocolSelection.source == ProtocolSource::Advertisement) {
                const int theirs = protocolSelection.protocol;
                Log("bedrock", "speaking the server's protocol {} ({})", theirs,
                    bedrockSession.net->Info().advertisedVersion);
                connectionState.serverProtocol = theirs;
                if (!bedrockSession.net->Info().advertisedVersion.empty())
                    connectionState.gameVersion = bedrockSession.net->Info().advertisedVersion;
            } else if (protocolSelection.source == ProtocolSource::Transfer) {
                connectionState.serverProtocol = protocolSelection.protocol;
                if (!previousVersion.empty())
                    connectionState.gameVersion = previousVersion;
                Log("bedrock", "keeping protocol {} ({}) across transfer; destination advertises {}",
                    connectionState.serverProtocol.load(), connectionState.gameVersion,
                    bedrockSession.net->Info().advertisedProtocol);
            }
        }
        // A remote server on an older version: join it with its protocol and say so, or refuse it if
        // the player turned that off. The singleplayer server is never refused.
        if (connectionState.serverProtocol < kBedrockProtocol && !bedrockSession.net->IsLocalLoopback()) {
            if (!connectionState.joinOlderServers) {
                lastError = "this server runs an older Minecraft (" + connectionState.gameVersion +
                            "); turn on Join Older Servers in the settings to join it";
                SetOutdated(2);
                state = State::Failed;
                return false;
            }
            if (!transfer || previousProtocol != connectionState.serverProtocol) {
                std::lock_guard<std::mutex> lk(serverUi.mutex);
                serverUi.toasts.push_back({"Older server", "This server runs Minecraft " +
                                                               connectionState.gameVersion +
                                                               ", older than Perlin's " + kBedrockVersion +
                                                               ". Some things may not work."});
            }
        }
        net::context::SetProtocol(connectionState.serverProtocol);
        Log("bedrock", "login profile: protocol {} version {}", connectionState.serverProtocol.load(),
            connectionState.gameVersion);
        if (!SendRequestNetworkSettings()) {
            lastError = "failed to send RequestNetworkSettings";
            state = State::Failed;
            return false;
        }
        state = State::WaitingNetworkSettings;
        if (!FinishAuthentication())
            return false;

        auto start = std::chrono::steady_clock::now();
        uint64_t seenPackets = PacketsReceived();
        while (!Cancelled() && state != State::InGame && state != State::Failed) {
            Update();
            const uint64_t received = PacketsReceived();
            if (received != seenPackets) {
                seenPackets = received;
                start = std::chrono::steady_clock::now();
            }
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(60)) {
                lastError = "handshake timed out in state " + std::to_string(static_cast<int>(state.load()));
                state = State::Failed;
            }
            if (state == State::InGame || state == State::Failed)
                break;
            if (bedrockSession.net && bedrockSession.net->SupportsReceiveWait())
                bedrockSession.net->WaitForData(std::chrono::milliseconds(10));
            else
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return !Cancelled() && state == State::InGame;
    }

    bool GameSession::SendRequestNetworkSettings() {
        proto::RequestNetworkSettingsPacket request;
        request.clientProtocol = connectionState.serverProtocol;
        return Send(request);
    }

    bool GameSession::SendLogin() {
        std::string error;
        const bool useOnlineIdentity = !connectionState.onlineCreds.multiplayerToken.empty();
        const auto login = BuildOfflineLogin(
            connectionState.serverProtocol, playerName, connectionState.gameVersion,
            connectionState.serverAddress, *identity, loadProgress.maxViewDistance, skin,
            useOnlineIdentity ? &connectionState.onlineCreds : nullptr,
            connectionState.friendLease ? connectionState.friendLease->nonce : std::string(), error);
        if (!login) {
            lastError = "login build failed: " + error;
            return false;
        }
        Log("bedrock", "sending Login (protocol {})", connectionState.serverProtocol.load());
        return Send(*login);
    }

    void GameSession::PrewarmLogin(std::shared_ptr<xbox::Account> account, const std::string& loginKey) {
        if (!account || loginKey.empty())
            return;
        std::lock_guard lock(gLoginMutex);
        CachedLogin& c = gLogins[loginKey];
        if (Fresh(c) ||
            (c.pending.valid() && c.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
            return;
        c.pending =
            std::async(std::launch::async, [account, loginKey] {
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
