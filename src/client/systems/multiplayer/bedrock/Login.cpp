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

    bool bedrock::Session::ConnectWithRetry(const std::string& host, uint16_t port, bool transfer) {
        auto& connection = game.connectionState;

        const bool direct = !connection.friendLease && !injectedTransport;
        const nethernet::JoinPreference preference{connection.serverProtocol.load(), connection.gameVersion,
                                                   connection.protocolOverride, connection.versionOverride,
                                                   transfer};
        if (ConnectImpl(host, port, preference))
            return true;
        if (!direct || game.Cancelled() || !net)
            return false;
        auto retry = session::SelectLoginRetry(net->Info(), connection.protocolOverride,
                                               connection.loginRejection, connection.joinOlderServers);
        if (!retry)
            return false;
        retry->transfer = transfer;
        Log("bedrock", "server rejected protocol {}; retrying once with {}", connection.serverProtocol.load(),
            retry->retryCurrent ? kBedrockProtocol : retry->overrideProtocol);
        ResetForTransfer();
        return ConnectImpl(host, port, *retry);
    }

    void bedrock::Session::SetOutdated(int who) {
        auto& connection = game.connectionState;

        const int theirs = net ? net->Info().advertisedProtocol : 0;
        const std::string version = net ? net->Info().advertisedVersion : std::string();
        const int attempted = connection.serverProtocol.load(std::memory_order_relaxed);
        const bool informative = session::IsInformativeAdvertisement(theirs, version);

        if (who == 0 && informative && theirs != attempted)
            who = theirs > attempted ? 1 : 2;
        if (who == 0)
            return;
        std::lock_guard<std::mutex> lk(connection.disconnectMutex);
        connection.disconnectInfo.happened = true;
        connection.disconnectInfo.outdated = who;
        connection.disconnectInfo.serverProtocol = informative ? theirs : 0;
        connection.disconnectInfo.serverVersion = informative ? version : std::string();
        connection.disconnectInfo.clientProtocol = attempted;
        connection.disconnectInfo.clientVersion = connection.gameVersion;
    }

    bool bedrock::Session::FinishAuthentication() {
        auto& connection = game.connectionState;

        if (!connection.authTask.valid())
            return true;
        const auto result = connection.authTask.get();
        if (!result.first) {
            game.lastError = "online login failed: " + result.second;
            game.state = GameSession::State::Failed;
            return false;
        }
        if (connection.swapKey) {
            game.identity = std::make_unique<ClientIdentity>(connection.swapKey.get());
            connection.swapKey.reset();
        }
        game.identity->SetMultiplayerToken(connection.onlineCreds.multiplayerToken,
                                           connection.onlineCreds.issuer);
        if (!connection.onlineCreds.gamertag.empty())
            game.playerName = connection.onlineCreds.gamertag;
        return true;
    }

    bool bedrock::Session::ConnectImpl(const std::string& host, uint16_t port,
                                       const nethernet::JoinPreference& preference) {
        auto& stats = game.networkStats;

        const bool transfer = preference.transfer;
        if (game.Cancelled())
            return false;
        const bool embedded = injectedTransport && injectedTransport->IsLocalLoopback();
        const bool direct = !injectedTransport && !game.connectionState.friendLease;
        game.connectionState.loginRejection = session::OutdatedSide::None;
        const int previousProtocol = game.connectionState.serverProtocol.load(std::memory_order_relaxed);
        const std::string previousVersion = game.connectionState.gameVersion;
        game.connectionState.lastHost = host;
        game.connectionState.lastPort = port;
        {
            std::lock_guard<std::mutex> lk(game.connectionState.disconnectMutex);
            game.connectionState.disconnectInfo = session::DisconnectInfo{};
        }
        if (!transfer)
            game.Disconnect();
        game.connectionState.shieldItemId = -1;
        // Item registries merge within a connection; start each one empty.
        ServerBlocks::Instance().ClearItems();
        game.ResetServerGui();
        game.cameraEffects.Reset();
        game.ResetLocalPlayer();
        ChunkCodec::ResetDimensions();
        game.lastError.clear();
        game.state = GameSession::State::Connecting;
        stats.diagLostLogged = false;
        game.ResetMovementProtocolState();
        game.loadProgress.ResetSpawn();
        stats.latencyRequests = 0;
        stats.latencyReplies = 0;
        stats.latencyReplyFailures = 0;
        batchPipelineAttempted = false;
        stats.receiveLatency = {};
        stats.codecLatency = {};
        stats.dispatchLatency = {};
        {
            std::lock_guard lock(txMutex);
            stats.transmitLatency = {};
        }
        stats.transportPingMs = -1.0f;
        stats.nextTransportSample = {};

        {
            std::lock_guard lk(game.statusMutex);
            game.ResetSessionItemsLocked();
            game.ResetActiveEffectsLocked();
            game.inventoryState.itemCooldownDefinitions.clear();
            game.inventoryState.itemNames.clear();
            game.ResetCreativeCatalogLocked();
        }

        {
            std::lock_guard<std::mutex> lk(txMutex);
            cipher.reset();
            net.reset();
        }
        packs.Reset();
        if (transfer && game.identity && game.identity->Valid()) {
        } else {

            std::shared_ptr<EC_KEY> cachedKey;
            int64_t cachedMinutes = 0;

            std::shared_future<bool> pendingLogin;
            game.connectionState.onlineCreds = {};
            if ((game.account || embedded) && !game.connectionState.accountKey.empty()) {
                std::lock_guard lock(gLoginMutex);
                if (const auto it = gLogins.find(game.connectionState.accountKey); it != gLogins.end()) {
                    const CachedLogin& c = it->second;
                    if (!embedded && c.pending.valid() &&
                        c.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                        pendingLogin = c.pending;
                    else if (Fresh(c)) {
                        cachedKey = c.key;
                        game.connectionState.onlineCreds = c.creds;
                        cachedMinutes = (c.expires - NowSeconds()) / 60;
                    }
                }
            }
            game.identity = cachedKey ? std::make_unique<ClientIdentity>(cachedKey.get())
                                      : std::make_unique<ClientIdentity>();
            if (!game.identity->Valid()) {
                game.lastError = "identity keygen failed";
                game.state = GameSession::State::Failed;
                return false;
            }
            game.connectionState.playerUuid = RandomUuid();
            if (cachedKey) {
                Log("auth", "reusing the sign-in from earlier ({} min left)", cachedMinutes);
                game.connectionState.authTask = std::async(std::launch::deferred, [] {
                    return std::make_pair(true, std::string());
                });
            } else if (pendingLogin.valid()) {
                const std::string publicKey = game.identity->PublicKeyB64();
                ClientIdentity* identityPtr = game.identity.get();
                game.connectionState.authTask =
                    std::async(std::launch::async, [this, pendingLogin, publicKey, identityPtr] {
                        auto& connection = game.connectionState;

                        pendingLogin.wait();
                        {
                            std::lock_guard lock(gLoginMutex);
                            if (const CachedLogin& c = gLogins[connection.accountKey]; Fresh(c)) {
                                connection.onlineCreds = c.creds;
                                connection.swapKey = c.key;
                                return std::make_pair(true, std::string());
                            }
                        }
                        std::string authError;
                        const bool ok = game.account->LoginMinecraft(publicKey, kBedrockVersion,
                                                                     connection.onlineCreds, authError);
                        if (ok)
                            StoreLogin(connection.accountKey, identityPtr->Key(), connection.onlineCreds);
                        return std::make_pair(ok, authError);
                    });
            } else if (game.account && !embedded) {
                constexpr const char* kServiceGameVersion = kBedrockVersion;
                ClientIdentity* identityPtr = game.identity.get();
                const std::string publicKey = game.identity->PublicKeyB64();
                game.connectionState.authTask =
                    std::async(std::launch::async, [this, publicKey, kServiceGameVersion, identityPtr] {
                        auto& connection = game.connectionState;

                        std::string authError;
                        const bool ok = game.account->LoginMinecraft(publicKey, kServiceGameVersion,
                                                                     connection.onlineCreds, authError);
                        if (ok)
                            StoreLogin(connection.accountKey, identityPtr->Key(), connection.onlineCreds);
                        return std::make_pair(ok, authError);
                    });
            } else if (game.identity->BuildMultiplayerToken(game.playerName, game.connectionState.playerUuid)
                           .empty()) {
                game.lastError = "multiplayer token build failed";
                game.state = GameSession::State::Failed;
                return false;
            }
        }
        Log("perlin", "connecting to {}:{} transport=nethernet", host, port);
        if (!FinishAuthentication() || game.Cancelled())
            return false;
        if (injectedTransport) {
            net = std::move(injectedTransport);
        } else {
            SignalingRoute route = game.signalingRoute;
            if (transfer || route.port == 0) {
                route.port = port;
                if (transfer)
                    route.https = host != "localhost" && host != "127.0.0.1" && host != "::1";
                route.fallbackPort = route.https && port == 19132 ? 443 : 0;
                route.httpFallback = route.https;
            }
            auto nether = std::make_unique<NetherNet>();
            if (!(game.connectionState.friendLease
                      ? nether->ConnectFriend(*game.connectionState.friendLease, *game.identity)
                      : nether->Connect(host, route, *game.identity, 10, preference))) {
                game.lastError = "transport: NetherNet: " + nether->LastError();
                game.state = GameSession::State::Failed;
                return false;
            }
            net = std::move(nether);
        }
        if (game.Cancelled()) {
            net->Disconnect();
            return false;
        }
        Log("perlin", "connected via NetherNet");
        game.connectionState.serverProtocol = net->Info().protocol;
        if (game.connectionState.serverProtocol <= 0) {
            game.lastError =
                net->LastError().empty() ? "server reported no protocol version" : net->LastError();
            game.state = GameSession::State::Failed;
            return false;
        }

        game.connectionState.serverAddress = game.connectionState.friendLease
                                                 ? game.connectionState.friendLease->hostNetworkId
                                                 : host + ":" + std::to_string(port);
        game.connectionState.gameVersion = net->Info().version;
        if (game.connectionState.gameVersion.empty())
            game.connectionState.gameVersion = kBedrockVersion;
        if (!direct) {
            const auto protocolSelection = session::SelectLoginProtocol(
                game.connectionState.serverProtocol.load(std::memory_order_relaxed),
                net->Info().advertisedProtocol, previousProtocol, transfer,
                game.connectionState.protocolOverride, preference.retryCurrent);
            using ProtocolSource = session::LoginProtocolSelection::Source;
            if (protocolSelection.source == ProtocolSource::Override) {
                Log("bedrock", "announcing protocol {} ({}) instead of {}",
                    game.connectionState.protocolOverride,
                    game.connectionState.versionOverride.empty() ? game.connectionState.gameVersion
                                                                 : game.connectionState.versionOverride,
                    game.connectionState.serverProtocol.load());
                game.connectionState.serverProtocol = game.connectionState.protocolOverride;
                if (!game.connectionState.versionOverride.empty())
                    game.connectionState.gameVersion = game.connectionState.versionOverride;
            } else if (protocolSelection.source == ProtocolSource::CurrentRetry) {
                game.connectionState.serverProtocol = protocolSelection.protocol;
                game.connectionState.gameVersion = kBedrockVersion;
                Log("bedrock", "retrying the destination with current protocol {} ({})",
                    game.connectionState.serverProtocol.load(), game.connectionState.gameVersion);
            } else if (protocolSelection.source == ProtocolSource::Advertisement) {
                const int theirs = protocolSelection.protocol;
                Log("bedrock", "speaking the server's protocol {} ({})", theirs,
                    net->Info().advertisedVersion);
                game.connectionState.serverProtocol = theirs;
                if (!net->Info().advertisedVersion.empty())
                    game.connectionState.gameVersion = net->Info().advertisedVersion;
            } else if (protocolSelection.source == ProtocolSource::Transfer) {
                game.connectionState.serverProtocol = protocolSelection.protocol;
                if (!previousVersion.empty())
                    game.connectionState.gameVersion = previousVersion;
                Log("bedrock", "keeping protocol {} ({}) across transfer; destination advertises {}",
                    game.connectionState.serverProtocol.load(), game.connectionState.gameVersion,
                    net->Info().advertisedProtocol);
            }
        }
        // A remote server on an older version: join it with its protocol and say so, or refuse it if
        // the player turned that off. The singleplayer server is never refused.
        if (game.connectionState.serverProtocol < kBedrockProtocol && !net->IsLocalLoopback()) {
            if (!game.connectionState.joinOlderServers) {
                game.lastError = "this server runs an older Minecraft (" + game.connectionState.gameVersion +
                                 "); turn on Join Older Servers in the settings to join it";
                SetOutdated(2);
                game.state = GameSession::State::Failed;
                return false;
            }
            if (!transfer || previousProtocol != game.connectionState.serverProtocol) {
                std::lock_guard<std::mutex> lk(game.serverUi.mutex);
                game.serverUi.toasts.push_back(
                    {"Older server", "This server runs Minecraft " + game.connectionState.gameVersion +
                                         ", older than Perlin's " + kBedrockVersion +
                                         ". Some things may not work."});
            }
        }
        net::context::SetProtocol(game.connectionState.serverProtocol);
        Log("bedrock", "login profile: protocol {} version {}", game.connectionState.serverProtocol.load(),
            game.connectionState.gameVersion);
        proto::RequestNetworkSettingsPacket request;
        request.clientProtocol = game.connectionState.serverProtocol;
        if (!game.Send(request)) {
            game.lastError = "failed to send RequestNetworkSettings";
            game.state = GameSession::State::Failed;
            return false;
        }
        game.state = GameSession::State::WaitingNetworkSettings;
        if (!FinishAuthentication())
            return false;

        auto start = std::chrono::steady_clock::now();
        uint64_t seenPackets = game.PacketsReceived();
        while (!game.Cancelled() && game.state != GameSession::State::InGame &&
               game.state != GameSession::State::Failed) {
            game.Update();
            const uint64_t received = game.PacketsReceived();
            if (received != seenPackets) {
                seenPackets = received;
                start = std::chrono::steady_clock::now();
            }
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(60)) {
                game.lastError =
                    "handshake timed out in state " + std::to_string(static_cast<int>(game.state.load()));
                game.state = GameSession::State::Failed;
            }
            if (game.state == GameSession::State::InGame || game.state == GameSession::State::Failed)
                break;
            if (net && net->SupportsReceiveWait())
                net->WaitForData(std::chrono::milliseconds(10));
            else
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return !game.Cancelled() && game.state == GameSession::State::InGame;
    }

    bool bedrock::Session::SendLogin() {
        auto& connection = game.connectionState;

        std::string error;
        const bool useOnlineIdentity = !connection.onlineCreds.multiplayerToken.empty();
        const auto login =
            BuildOfflineLogin(connection.serverProtocol, game.playerName, connection.gameVersion,
                              connection.serverAddress, *game.identity, game.loadProgress.maxViewDistance,
                              game.skin, useOnlineIdentity ? &connection.onlineCreds : nullptr,
                              connection.friendLease ? connection.friendLease->nonce : std::string(), error);
        if (!login) {
            game.lastError = "login build failed: " + error;
            return false;
        }
        Log("bedrock", "sending Login (protocol {})", connection.serverProtocol.load());
        return game.Send(*login);
    }

    void bedrock::Session::PrewarmLogin(std::shared_ptr<xbox::Account> account, const std::string& loginKey) {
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
