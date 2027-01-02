#include "client/systems/resources/Brand.hpp"
#include "util/Paths.hpp"
#include "util/Env.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/multiplayer/bedrock/Login.hpp"
#include "client/systems/i18n/Lang.hpp"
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

#include "network/nethernet/NetherNet.hpp"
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
            es384::Key key;
            xbox::Credentials creds;
            int64_t expires = 0;
            std::shared_future<bool> pending;
        };
        std::mutex gLoginMutex;
        std::map<std::string, CachedLogin> gLogins;

        int64_t TokenExpiry(const std::string& jwt) {
            const auto payload = json::Document::Parse(es384::TokenPayload(jwt));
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

        bool Pending(const CachedLogin& entry) {
            return entry.pending.valid() &&
                   entry.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
        }

        // Only inspect or drop completed futures under gLoginMutex. The worker
        // may still need this mutex to publish its result.
        void CollectLoginsLocked() {
            for (auto it = gLogins.begin(); it != gLogins.end();) {
                auto& entry = it->second;
                if (Pending(entry)) {
                    ++it;
                    continue;
                }
                entry.pending = {};
                if (!Fresh(entry))
                    it = gLogins.erase(it);
                else
                    ++it;
            }
        }

        void StoreLogin(const std::string& loginKey, const es384::Key& key, const xbox::Credentials& creds) {
            if (loginKey.empty() || !key)
                return;
            const int64_t expiry = TokenExpiry(creds.multiplayerToken);
            if (expiry <= NowSeconds() + 300)
                return;
            std::lock_guard lock(gLoginMutex);
            CollectLoginsLocked();
            CachedLogin& c = gLogins[loginKey];
            c.key = key;
            c.creds = creds;
            c.expires = expiry;
        }
    }

    namespace bedrock {

        std::optional<proto::LoginPacket>
        BuildOfflineLogin(int protocol, const std::string& playerName, const std::string& gameVersion,
                          const std::string& serverAddress, ClientIdentity& identity, int maxViewDistance,
                          InputDevice inputDevice, const LoadedSkin& loadedSkin,
                          const xbox::Credentials* online, const std::string& nonce,
                          const std::string& playerUuid, std::string& error) {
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
                return es384::SignToken(identity.Key().get(), json::WriteLine(header),
                                        json::WriteLine(payload));
            };

            const std::string identityJson = BuildIdentityJson(
                protocol, identity, online ? &online->chainJson : nullptr, error, playerName, playerUuid);
            if (identityJson.empty())
                return std::nullopt;

            const std::string skinData =
                loadedSkin.hasSkin() ? std::string(loadedSkin.skinRgba.begin(), loadedSkin.skinRgba.end())
                                     : std::string(64 * 64 * 4, '\xFF');
            const DeviceIds ids = LoadDeviceIds(sysinfo::MachineId());
            claims::ClientData skin;
            skin.ClientRandomId = ids.clientRandom;
            skin.MaxViewDistance = maxViewDistance;
            skin.DeviceId = ids.device;
            skin.GameVersion = gameVersion;
            skin.SelfSignedId = DeriveSelfSignedId(ids.clientRandom, ids.device);
            skin.SkinId = brand::SentSkinId(loadedSkin);
            skin.ServerAddress = serverAddress;
            skin.LanguageCode = i18n::Lang::Get().Language();
            if (!nonce.empty())
                skin.Nonce = nonce;
            if (SendsPlayFabId(protocol))
                skin.PlayFabId.emplace();
            if (SendsCertificateChain(protocol))
                skin.ThirdPartyNameOnly = false;
            skin.SkinData = B64Standard(skinData);
            skin.ThirdPartyName = playerName;
            if (loadedSkin.hasSkin()) {
                skin.SkinImageWidth = loadedSkin.skinWidth;
                skin.SkinImageHeight = loadedSkin.skinHeight;
            }
            skin.SkinGeometryData = kDefaultSkinGeometryB64;
            skin.SkinGeometryDataEngineVersion = B64Standard("0.0.0");
            skin.SkinResourcePatch = B64Standard(SkinResourcePatch(loadedSkin.slimArms));
            if (loadedSkin.hasCape()) {
                skin.CapeData =
                    B64Standard(std::string(loadedSkin.capeRgba.begin(), loadedSkin.capeRgba.end()));
                skin.CapeImageWidth = loadedSkin.capeWidth;
                skin.CapeImageHeight = loadedSkin.capeHeight;
                skin.CapeId = loadedSkin.capeId;
                skin.CapeOnClassicSkin = true;
            }
            const DeviceOs os = CurrentDeviceOs();
            skin.DeviceOS = static_cast<int>(os);
            skin.DeviceModel = sysinfo::DeviceModel();
            skin.PlatformType = static_cast<int>(ClassOf(os));
            skin.CurrentInputMode = static_cast<int>(inputDevice);
            skin.DefaultInputMode = static_cast<int>(DefaultInput(ClassOf(os)));
            skin.MemoryTier = MemoryTier(sysinfo::TotalMemory());
            const claims::Header skinHeader{.x5u = cpk};
            std::string skinJwt = signJwt(skinHeader, skin);
            if (skinJwt.empty()) {
                error = "skin JWT failed";
                return std::nullopt;
            }

            if (online) {
                std::string tokenInfo = "unreadable", chainInfo = "unreadable";
                if (auto t = json::Document::Parse(es384::TokenPayload(identity.MultiplayerToken()))) {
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
                        if (auto p = json::Document::Parse(es384::TokenPayload(link.str()))) {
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
                Log("login", "certificate chain: {}",
                    SendsCertificateChain(protocol) ? chainInfo : "not sent");
                Log("login",
                    "client data: DeviceOS={} model='{}' deviceId={} selfSignedId={} "
                    "thirdPartyName={} serverAddress={} gameVersion={} inputMode={}/{} platformType={}",
                    skin.DeviceOS, skin.DeviceModel, skin.DeviceId, skin.SelfSignedId, skin.ThirdPartyName,
                    skin.ServerAddress, skin.GameVersion, skin.CurrentInputMode, skin.DefaultInputMode,
                    skin.PlatformType);
            }
            proto::LoginPacket login;
            login.protocolVersion = protocol;
            login.tokens.identity = identityJson;
            login.tokens.client = skinJwt;
            return login;
        }
    }

    bool bedrock::Session::ConnectWithRetry(const std::string& host, uint16_t port, bool transfer,
                                            bool reconnect) {
        auto& connection = game.Connection();

        const bool direct = !connection.friendLease && !injectedTransport;
        const bool realm = connection.friendLease && (connection.friendLease->realmId != 0 ||
                                                      !connection.friendLease->experienceId.empty());
        const bool embedded = injectedTransport && injectedTransport->IsLocalLoopback();
        std::string destination = host;
        uint16_t destinationPort = port;
        if (realm && (connection.friendLease->realmClaimed.exchange(true) ||
                      !connection.friendLease->signaling || !connection.friendLease->signaling->Alive())) {
            if (!RefreshRealm(destination, destinationPort))
                return false;
        }
        if (realm && connection.friendLease)
            connection.friendLease->realmClaimed = true;
        const nethernet::JoinPreference preference{connection.Protocol(),
                                                   connection.gameVersion,
                                                   connection.protocolOverride,
                                                   connection.versionOverride,
                                                   transfer,
                                                   false,
                                                   reconnect};
        if (ConnectImpl(destination, destinationPort, preference))
            return true;
        if (game.Connection().Cancelled() || embedded)
            return false;
        const auto lost = connection.report.Disconnect();
        const auto recovery =
            session::RecoverJoin(direct, realm, transfer, lost.connectionLost, lost.reason, lost.message,
                                 packsCompletedSent, game.Loading().startGameSeen);
        if (recovery != session::JoinRecovery::None) {
            const bool uncached = recovery == session::JoinRecovery::UncachedLogin;
            Log("bedrock", "{}",
                uncached ? "login failed after packs; retrying once without terrain cache"
                         : "transport failed during login; retrying once with a fresh peer");
            ResetForTransfer();
            // Let the proxy retire the previous peer. Never sleep the render thread.
            if (connection.WaitForCancel(std::chrono::milliseconds(uncached ? 1500 : 500)))
                return false;
            if (realm) {
                if (!RefreshRealm(destination, destinationPort))
                    return false;
                if (connection.friendLease)
                    connection.friendLease->realmClaimed = true;
            }
            auto retry = preference;
            retry.transfer = transfer || realm;
            // Scope the fallback to this negotiation. Do not override any
            // existing cache-stall recovery for the next connection.
            struct RestoreCache {
                bool& disabled;
                bool previous;
                ~RestoreCache() {
                    disabled = previous;
                }
            } restore{disableCacheForRetry, disableCacheForRetry};
            if (uncached)
                disableCacheForRetry = true;
            if (ConnectImpl(destination, destinationPort, retry))
                return true;
            // A fresh peer can be the first to reach PlayStatus. Give an explicit version
            // rejection the same single protocol retry as on the initial connection.
            if (uncached || connection.Cancelled())
                return false;
        }
        if (!direct || !net)
            return false;
        auto retry = session::SelectLoginRetry(net->Info(), connection.protocolOverride,
                                               connection.loginRejection, connection.joinOlderServers);
        if (!retry)
            return false;
        retry->transfer = transfer;
        retry->reuseRoute = reconnect;
        Log("bedrock", "server rejected protocol {}; retrying once with {}", connection.Protocol(),
            retry->retryCurrent ? kBedrockProtocol : retry->overrideProtocol);
        ResetForTransfer();
        return ConnectImpl(destination, destinationPort, *retry);
    }

    void bedrock::Session::SetOutdated(int who) {
        auto& connection = game.Connection();

        const int theirs = net ? net->Info().advertisedProtocol : 0;
        const std::string version = net ? net->Info().advertisedVersion : std::string();
        const int attempted = connection.Protocol();
        const bool informative = session::IsInformativeAdvertisement(theirs, version);

        if (who == 0 && informative && theirs != attempted)
            who = theirs > attempted ? 1 : 2;
        if (who == 0)
            return;
        connection.report.SetOutdated(who, informative ? version : std::string(), informative ? theirs : 0,
                                      connection.gameVersion, attempted);
    }

    bool bedrock::Session::FinishAuthentication() {
        auto& connection = game.Connection();

        if (!connection.authTask.valid())
            return true;
        const auto result = connection.authTask.get();
        if (!result.first) {
            game.Connection().Fail("online login failed: " + result.second);
            return false;
        }
        if (connection.swapKey) {
            game.identity = std::make_unique<ClientIdentity>(std::move(connection.swapKey));
            connection.swapKey.reset();
        }
        game.identity->SetMultiplayerToken(connection.onlineCreds.multiplayerToken,
                                           connection.onlineCreds.issuer);
        if (!connection.onlineCreds.gamertag.empty())
            game.Connection().playerName = connection.onlineCreds.gamertag;
        return true;
    }

    void bedrock::Session::TraceJoin(const char* stage) const {
        if (joinStarted == std::chrono::steady_clock::time_point{})
            return;
        const auto elapsed = std::chrono::steady_clock::now() - joinStarted;
        Log("startup", "Bedrock {} after {} ms", stage,
            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
    }

    bool bedrock::Session::ConnectImpl(const std::string& host, uint16_t port,
                                       const nethernet::JoinPreference& preference) {
        auto& stats = game.Stats();

        const bool transfer = preference.transfer;
        if (game.Connection().Cancelled())
            return false;
        const bool embedded = injectedTransport && injectedTransport->IsLocalLoopback();
        const bool direct = !injectedTransport && !game.Connection().friendLease;
        game.Connection().loginRejection = session::OutdatedSide::None;
        signalingUrl.clear();
        const int previousProtocol = game.Connection().Protocol();
        const std::string previousVersion = game.Connection().gameVersion;
        game.Connection().lastHost = host;
        game.Connection().lastPort = port;
        game.Connection().report.Clear();
        if (!transfer)
            game.Disconnect();
        game.ServerUi().tabPlayers.clear();
        game.ServerUi().ownSkin.reset();
        game.ServerUi().permByUid.clear();
        lastSentSkinName.clear();
        game.Connection().SetShieldItem(-1);
        // Item registries merge within a connection; start each one empty.
        ServerBlocks::Instance().ClearItems();
        game.ServerUi().Reset();
        game.Camera().Reset();
        game.Player().Reset();
        game.Movement().ResetSeat();
        ChunkCodec::ResetDimensions();
        joinStarted = std::chrono::steady_clock::now();
        firstTerrainReceived = false;
        game.Connection().stage = session::ConnectionStage::Connecting;
        stats.diagLostLogged = false;
        game.Movement().ResetProtocol();
        game.Loading().ResetPlacement();
        game.Loading().ResetSpawn();
        stats.latencyRequests = 0;
        stats.latencyReplies = 0;
        stats.latencyReplyFailures = 0;
        batchPipelineAttempted = false;
        stats.receiveLatency = {};
        stats.codecLatency = {};
        stats.dispatchLatency = {};
        stats.transportPingMs = -1.0f;
        stats.nextTransportSample = {};

        game.ResetSessionItems();
        game.Player().ResetEffects();
        game.Movement().serverMotions.clear();
        game.Cooldowns().definitions.clear();
        game.inventoryState.itemNames.clear();
        game.ResetCreativeCatalog();

        {
            std::lock_guard<std::mutex> lk(txMutex);
            stats.transmitLatency = {};
            cipher.reset();
            net.reset();
            outgoing.clear();
        }
        packs.Reset();
        game.NetLevel().SetBiomeWeather({});
        if (transfer && game.identity && game.identity->Valid()) {
        } else {

            es384::Key cachedKey;
            int64_t cachedMinutes = 0;

            std::shared_future<bool> pendingLogin;
            // A reconnect can arrive while the previous join is still signing in.
            // Retire that writer before replacing the credentials or identity.
            game.Connection().authTask = {};
            game.Connection().swapKey.reset();
            game.Connection().onlineCreds = {};
            if ((game.Connection().account || embedded) && !game.Connection().accountKey.empty()) {
                std::lock_guard lock(gLoginMutex);
                CollectLoginsLocked();
                if (const auto it = gLogins.find(game.Connection().accountKey); it != gLogins.end()) {
                    const CachedLogin& c = it->second;
                    if (!embedded && Pending(c))
                        pendingLogin = c.pending;
                    else if (Fresh(c)) {
                        cachedKey = c.key;
                        game.Connection().onlineCreds = c.creds;
                        cachedMinutes = (c.expires - NowSeconds()) / 60;
                    }
                }
            }
            game.identity =
                cachedKey ? std::make_unique<ClientIdentity>(cachedKey) : std::make_unique<ClientIdentity>();
            if (!game.identity->Valid()) {
                game.Connection().Fail("identity keygen failed");
                return false;
            }
            game.Connection().playerUuid = RandomUuid();
            if (cachedKey) {
                Log("auth", "reusing the sign-in from earlier ({} min left)", cachedMinutes);
                game.Connection().authTask = std::async(std::launch::deferred, [] {
                    return std::make_pair(true, std::string());
                });
            } else if (game.Connection().account && !embedded) {
                const auto account = game.Connection().account;
                const auto loginKey = game.Connection().accountKey;
                const auto key = game.identity->Key();
                const auto publicKey = game.identity->PublicKeyB64();
                game.Connection().authTask =
                    std::async(std::launch::async, [this, pendingLogin, account, loginKey, key, publicKey] {
                        auto& connection = game.Connection();
                        if (pendingLogin.valid()) {
                            while (pendingLogin.wait_for(std::chrono::milliseconds(25)) ==
                                   std::future_status::timeout) {
                                if (connection.Cancelled())
                                    return std::make_pair(false, std::string("cancelled"));
                            }
                            std::lock_guard lock(gLoginMutex);
                            const auto it = gLogins.find(loginKey);
                            if (it != gLogins.end() && Fresh(it->second)) {
                                connection.onlineCreds = it->second.creds;
                                connection.swapKey = it->second.key;
                                return std::make_pair(true, std::string());
                            }
                        }
                        if (connection.Cancelled())
                            return std::make_pair(false, std::string("cancelled"));
                        std::string error;
                        const bool ok = account->LoginMinecraft(publicKey, kBedrockVersion,
                                                                connection.onlineCreds, error);
                        if (ok)
                            StoreLogin(loginKey, key, connection.onlineCreds);
                        return std::make_pair(ok, error);
                    });
            } else if (game.identity
                           ->BuildMultiplayerToken(game.Connection().playerName, game.Connection().playerUuid)
                           .empty()) {
                game.Connection().Fail("multiplayer token build failed");
                return false;
            }
        }
        Log("perlin", "connecting to {}:{} transport=nethernet", host, port);
        bool authFailed = false;
        const auto resolveIdentity = [&]() -> const ClientIdentity* {
            if (!FinishAuthentication() || game.Connection().Cancelled()) {
                authFailed = true;
                return nullptr;
            }
            TraceJoin("authentication ready");
            return game.identity.get();
        };
        if ((!direct || game.Connection().Cancelled()) && !resolveIdentity())
            return false;
        if (injectedTransport) {
            net = std::move(injectedTransport);
        } else {
            SignalingRoute route = game.signalingRoute;
            if ((transfer && !preference.reuseRoute) || route.port == 0) {
                const bool loopback = host == "localhost" || host == "127.0.0.1" || host == "::1";
                const bool https = transfer ? !loopback : route.https;
                route = https ? AnyScheme(port) : SignalingRoute{port, 0, false, false};
            }
            auto nether = std::make_unique<NetherNet>();
            SignalingRoute answered = route;
            if (!(game.Connection().friendLease
                      ? nether->ConnectFriend(*game.Connection().friendLease, *game.identity)
                      : nether->Connect(host, answered, resolveIdentity, 10, preference,
                                        &game.Connection().cancelled))) {
                if (authFailed)
                    return false;
                game.Connection().Lose("transport: NetherNet: " + nether->LastError());
                return false;
            }
            if (direct) {
                game.signalingRoute = route;
                signalingUrl = SignalingUrl(host, answered);
            }
            net = std::move(nether);
        }
        if (game.Connection().Cancelled()) {
            net->Disconnect();
            return false;
        }
        Log("perlin", "connected via NetherNet");
        game.Connection().SetProtocol(net->Info().protocol);
        if (game.Connection().Protocol() <= 0) {
            game.Connection().Fail(net->LastError().empty() ? "server reported no protocol version"
                                                            : net->LastError());
            return false;
        }

        game.Connection().serverAddress = game.Connection().friendLease
                                              ? game.Connection().friendLease->hostNetworkId
                                              : host + ":" + std::to_string(port);
        game.Connection().gameVersion = net->Info().version;
        if (game.Connection().gameVersion.empty())
            game.Connection().gameVersion = kBedrockVersion;
        if (!direct) {
            const auto protocolSelection = session::SelectLoginProtocol(
                game.Connection().Protocol(), net->Info().advertisedProtocol, previousProtocol, transfer,
                game.Connection().protocolOverride, preference.retryCurrent);
            using ProtocolSource = session::LoginProtocolSelection::Source;
            if (protocolSelection.source == ProtocolSource::Override) {
                Log("bedrock", "announcing protocol {} ({}) instead of {}",
                    game.Connection().protocolOverride,
                    game.Connection().versionOverride.empty() ? game.Connection().gameVersion
                                                              : game.Connection().versionOverride,
                    game.Connection().Protocol());
                game.Connection().SetProtocol(game.Connection().protocolOverride);
                if (!game.Connection().versionOverride.empty())
                    game.Connection().gameVersion = game.Connection().versionOverride;
            } else if (protocolSelection.source == ProtocolSource::CurrentRetry) {
                game.Connection().SetProtocol(protocolSelection.protocol);
                game.Connection().gameVersion = kBedrockVersion;
                Log("bedrock", "retrying the destination with current protocol {} ({})",
                    game.Connection().Protocol(), game.Connection().gameVersion);
            } else if (protocolSelection.source == ProtocolSource::Advertisement) {
                const int theirs = protocolSelection.protocol;
                Log("bedrock", "speaking the server's protocol {} ({})", theirs,
                    net->Info().advertisedVersion);
                game.Connection().SetProtocol(theirs);
                if (!net->Info().advertisedVersion.empty())
                    game.Connection().gameVersion = net->Info().advertisedVersion;
            } else if (protocolSelection.source == ProtocolSource::Transfer) {
                game.Connection().SetProtocol(protocolSelection.protocol);
                if (!previousVersion.empty())
                    game.Connection().gameVersion = previousVersion;
                Log("bedrock", "keeping protocol {} ({}) across transfer; destination advertises {}",
                    game.Connection().Protocol(), game.Connection().gameVersion,
                    net->Info().advertisedProtocol);
            }
        }
        // A remote server on an older version: join it with its protocol and say so, or refuse it if
        // the player turned that off. The singleplayer server is never refused.
        if (game.Connection().Protocol() < kBedrockProtocol && !net->IsLocalLoopback()) {
            if (!game.Connection().joinOlderServers) {
                SetOutdated(2);
                game.Connection().Fail("this server runs an older Minecraft (" +
                                       game.Connection().gameVersion +
                                       "); turn on Join Older Servers in the settings to join it");
                return false;
            }
            if (!transfer || previousProtocol != game.Connection().Protocol()) {
                game.ServerUi().toasts.push_back(
                    {"Older server",
                     "This server runs Minecraft " + game.Connection().gameVersion +
                         ", older than Perlin's " + kBedrockVersion + ". Some things may not work.",
                     true});
            }
        }
        net::context::SetProtocol(game.Connection().Protocol());
        Log("bedrock", "login profile: protocol {} version {}", game.Connection().Protocol(),
            game.Connection().gameVersion);
        proto::RequestNetworkSettingsPacket request;
        request.clientProtocol = game.Connection().Protocol();
        if (!game.Send(request)) {
            game.Connection().Fail("failed to send RequestNetworkSettings");
            return false;
        }
        Flush();
        TraceJoin("network settings requested");
        game.Connection().stage = session::ConnectionStage::WaitingNetworkSettings;
        if (!FinishAuthentication())
            return false;

        auto start = std::chrono::steady_clock::now();
        uint64_t seenPackets = game.Stats().ReceiveTotals().packets;
        while (!game.Connection().Cancelled() && !game.Connection().InGame() && !game.Connection().Failed()) {
            game.StartRequestedTransfer();
            game.Update();
            game.FlushPackets();
            const uint64_t received = game.Stats().ReceiveTotals().packets;
            // The server has nothing to say while its packs come from the web.
            if (received != seenPackets || packs.WebPending()) {
                seenPackets = received;
                start = std::chrono::steady_clock::now();
            }
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(60)) {
                game.Connection().Lose("handshake timed out in state " +
                                       std::to_string(static_cast<int>(game.Connection().stage.load())));
            }
            if (game.Connection().InGame() || game.Connection().Failed())
                break;
            if (net && net->SupportsReceiveWait())
                net->WaitForData(std::chrono::milliseconds(10));
            else
                game.Connection().WaitForCancel(std::chrono::milliseconds(10));
        }
        return !game.Connection().Cancelled() && game.Connection().InGame();
    }

    // A server found over HTTP is named by the URL that answered, followed by the port the player dialled.
    std::string bedrock::Session::LoginServerAddress() const {
        const auto& connection = game.Connection();
        return signalingUrl.empty() ? connection.serverAddress
                                    : signalingUrl + ":" + std::to_string(connection.lastPort);
    }

    bool bedrock::Session::SendLogin() {
        auto& connection = game.Connection();

        std::string error;
        const bool useOnlineIdentity = !connection.onlineCreds.multiplayerToken.empty();
        const auto login = BuildOfflineLogin(
            connection.Protocol(), game.Connection().playerName, connection.gameVersion, LoginServerAddress(),
            *game.identity, game.Loading().maxViewDistance, connection.inputDevice, game.Connection().skin,
            useOnlineIdentity ? &connection.onlineCreds : nullptr,
            connection.friendLease ? connection.friendLease->nonce : std::string(), connection.playerUuid,
            error);
        if (!login) {
            game.Connection().Fail("login build failed: " + error);
            return false;
        }
        Log("bedrock", "sending Login (protocol {})", connection.Protocol());
        if (game.Send(*login))
            return true;
        game.Connection().Fail("failed to send Login");
        return false;
    }

    void bedrock::Session::PrewarmLogin(std::shared_ptr<xbox::Account> account, const std::string& loginKey) {
        if (!account || loginKey.empty())
            return;
        std::lock_guard lock(gLoginMutex);
        CollectLoginsLocked();
        CachedLogin& c = gLogins[loginKey];
        if (Fresh(c) || Pending(c))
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
                    if (attempt < 3)
                        std::this_thread::sleep_for(std::chrono::milliseconds(800 * attempt));
                }
                return false;
            }).share();
    }
}
