#include "AccountFixture.hpp"

namespace perlin::auth_test {
    std::string Jwt(const std::string& headerJson, const std::string& payloadJson) {
        return B64Url(headerJson) + "." + B64Url(payloadJson) + "." + B64Url(std::string("sig"));
    }

    namespace {
        std::string IsoTime(int64_t unix) {
            int64_t days = unix / 86400;
            const int64_t rem = unix % 86400;
            days += 719468;
            const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
            const int64_t doe = days - era * 146097;
            const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
            int64_t y = yoe + era * 400;
            const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
            const int64_t mp = (5 * doy + 2) / 153;
            const int64_t d = doy - (153 * mp + 2) / 5 + 1;
            const int64_t m = mp < 10 ? mp + 3 : mp - 9;
            if (m <= 2)
                y++;
            char buf[48];
            std::snprintf(buf, sizeof(buf), "%04lld-%02lld-%02lldT%02lld:%02lld:%02lld.0000000Z",
                          static_cast<long long>(y), static_cast<long long>(m), static_cast<long long>(d),
                          static_cast<long long>(rem / 3600), static_cast<long long>(rem % 3600 / 60),
                          static_cast<long long>(rem % 60));
            return buf;
        }

        std::string HttpDate(int64_t unix) {
            static const char* days[] = {"Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed"};
            static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
            const std::string iso = IsoTime(unix);
            int y, m, d, hh, mm, ss;
            std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &y, &m, &d, &hh, &mm, &ss);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%s, %02d %s %04d %02d:%02d:%02d GMT", days[(unix / 86400) % 7],
                          d, months[m - 1], y, hh, mm, ss);
            return buf;
        }

    }
    int Mock::Count(const std::string& path) {
        std::lock_guard<std::mutex> l(m);
        return static_cast<int>(std::count(log.begin(), log.end(), path));
    }

    int Mock::PartyCount(const std::string& party) {
        std::lock_guard<std::mutex> l(m);
        return static_cast<int>(std::count(xstsParties.begin(), xstsParties.end(), party));
    }

    std::vector<std::string> Mock::Log() {
        std::lock_guard<std::mutex> l(m);
        return log;
    }

    std::vector<std::string> Mock::Parties() {
        std::lock_guard<std::mutex> l(m);
        return xstsParties;
    }

    void Mock::Reset() {
        std::lock_guard<std::mutex> l(m);
        log.clear();
        xstsParties.clear();
    }

    std::string Mock::Token(const std::string& name, int64_t lifetime, const char* extra) {
        const int64_t t = now.load();
        const std::string notAfter = t == 0 ? "2099-01-01T00:00:00.0000000Z" : IsoTime(t + lifetime);
        return std::string("{\"IssueInstant\":\"2025-10-09T08:53:20.0000000Z\",\"NotAfter\":\"") + notAfter +
               "\",\"Token\":\"" + name + "\"" + extra + "}";
    }

    int Mock::Generation(const std::string& token) {
        const size_t h = token.find('#');
        return h == std::string::npos ? 0 : std::atoi(token.c_str() + h + 1);
    }

    void Mock::Stamp(httplib::Response& res) {
        const int64_t t = now.load();
        res.set_header("Date", HttpDate(t == 0 ? 1760000000 : t));
    }

    Mock::Mock() {
        auto note = [this](const httplib::Request& r) {
            std::lock_guard<std::mutex> l(m);
            log.push_back(r.path);
        };
        server.Post("/login.live.com/oauth20_connect.srf", [=, this](const httplib::Request& r,
                                                                     httplib::Response& res) {
            note(r);
            res.set_content("{\"user_code\":\"ABCD1234\",\"device_code\":\"dev-code\",\"verification_uri\":"
                            "\"https://www.microsoft.com/link\",\"interval\":1,\"expires_in\":900}",
                            "application/json");
        });
        server.Post("/login.live.com/oauth20_token.srf", [=, this](const httplib::Request& r,
                                                                   httplib::Response& res) {
            note(r);
            const std::string grant = r.get_param_value("grant_type");
            if (grant == "refresh_token") {
                refreshes++;
                if (refreshStatusOverride != 0) {
                    res.status = refreshStatusOverride;
                    res.set_content("{\"error\":\"temporarily_unavailable\"}", "application/json");
                    return;
                }
                const std::string given = r.get_param_value("refresh_token");
                if (given.rfind("refresh-", 0) != 0) {
                    res.status = 400;
                    res.set_content("{\"error\":\"invalid_grant\"}", "application/json");
                    return;
                }
                const std::string account = given.substr(
                    8, given.find('.') == std::string::npos ? std::string::npos : given.find('.') - 8);
                const std::string rotated =
                    refreshRotation > 0 ? "refresh-" + account + "." + std::to_string(refreshes.load())
                                        : given;
                res.set_content("{\"access_token\":\"access-" + account + "\",\"refresh_token\":\"" +
                                    rotated + "\",\"expires_in\":3600}",
                                "application/json");
                return;
            }
            if (devicePolls++ == 0) {
                res.status = 400;
                res.set_content("{\"error\":\"authorization_pending\"}", "application/json");
                return;
            }
            res.set_content(
                "{\"access_token\":\"access-1\",\"refresh_token\":\"refresh-1\",\"expires_in\":3600}",
                "application/json");
        });
        server.Get("/title.mgt.xboxlive.com/titles/default/endpoints", [=, this](const httplib::Request& r,
                                                                                 httplib::Response& res) {
            note(r);
            if (nsalFails) {
                res.status = 503;
                return;
            }
            std::string playFabParty =
                nsalWrongPlayFab ? "rp://playfabapi.com/" : "http://playfab.xboxlive.com/";
            res.set_content(
                "{\"EndPoints\":[{\"Protocol\":\"https\",\"Host\":\"*.xboxlive.com\",\"HostType\":"
                "\"wildcard\","
                "\"RelyingParty\":\"http://xboxlive.com\",\"SignaturePolicyIndex\":0},"
                "{\"Protocol\":\"https\",\"Host\":\"sisu.xboxlive.com\",\"HostType\":\"fqdn\","
                "\"RelyingParty\":\"http://xboxlive.com\",\"SignaturePolicyIndex\":1},"
                "{\"Protocol\":\"https\",\"Host\":\"*.playfabapi.com\",\"HostType\":\"wildcard\","
                "\"RelyingParty\":\"" +
                    playFabParty +
                    "\",\"SignaturePolicyIndex\":0}],"
                    "\"SignaturePolicies\":[{\"Version\":1,\"MaxBodyBytes\":8192,\"SupportedAlgorithms\":["
                    "\"ES256\"]},"
                    "{\"Version\":1,\"MaxBodyBytes\":0,\"ExtraHeaders\":[\"User-Agent\"]}]}",
                "application/json");
        });
        server.Post("/device.auth.xboxlive.com/device/authenticate",
                    [=, this](const httplib::Request& r, httplib::Response& res) {
                        note(r);
                        deviceAuths++;
                        auto doc = json::Document::Parse(r.body);
                        if (!doc || doc->root()["Properties"]["ProofKey"]["crv"].str() != "P-256" ||
                            !r.has_header("Signature") ||
                            doc->root()["Properties"]["AuthMethod"].str() != "ProofOfPossession") {
                            res.status = 400;
                            return;
                        }
                        Stamp(res);
                        res.set_content(Token("device-token", deviceLifetime,
                                              ",\"DisplayClaims\":{\"xdi\":{\"did\":\"1\"}}"),
                                        "application/json");
                    });
        server.Post("/sisu.xboxlive.com/authorize", [=, this](const httplib::Request& r,
                                                              httplib::Response& res) {
            note(r);
            sisuCalls++;
            if (sisuDelayMs > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(sisuDelayMs.load()));
            auto doc = json::Document::Parse(r.body);
            const std::string access = doc ? doc->root()["AccessToken"].str() : std::string();
            if (!doc || access.rfind("t=access-", 0) != 0 ||
                doc->root()["DeviceToken"].str().rfind("device-token", 0) != 0 ||
                !r.has_header("Signature") || doc->root()["AppId"].str() != "0000000048183522") {
                res.status = 400;
                res.set_header("X-Err", "2148916233");
                return;
            }
            const std::string account = access.substr(9);
            const std::string gen = "#" + std::to_string(sisuCalls.load());
            const std::string uhs = "uhs" + account;
            Stamp(res);
            res.set_content(
                "{\"TitleToken\":" +
                    Token("title-token" + gen, sisuLifetime, ",\"DisplayClaims\":{\"xti\":{\"tid\":\"1\"}}") +
                    ",\"UserToken\":" +
                    Token("user-token-" + account + gen, sisuLifetime,
                          (",\"DisplayClaims\":{\"xui\":[{\"uhs\":\"" + uhs + "\"}]}").c_str()) +
                    ",\"AuthorizationToken\":" +
                    Token("sisu-xsts", sisuLifetime,
                          (",\"DisplayClaims\":{\"xui\":[{\"uhs\":\"" + uhs + "\"}]}").c_str()) +
                    "}",
                "application/json");
        });
        server.Post("/xsts.auth.xboxlive.com/xsts/authorize", [=, this](const httplib::Request& r,
                                                                        httplib::Response& res) {
            note(r);
            xstsCalls++;
            if (xstsDelayMs > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(xstsDelayMs.load()));
            if (xstsStatusOverride != 0) {
                res.status = xstsStatusOverride;
                return;
            }
            auto doc = json::Document::Parse(r.body);
            const json::View props = doc ? doc->root()["Properties"] : json::View();
            const std::string title = props["TitleToken"].str();
            const std::string userToken = props["UserTokens"][0].str();
            if (!doc || props["DeviceToken"].str().rfind("device-token", 0) != 0 ||
                title.rfind("title-token", 0) != 0 || userToken.rfind("user-token-", 0) != 0 ||
                !r.has_header("Signature") || Generation(title) < minTitleGeneration) {
                res.status = 401;
                if (doc && Generation(title) >= minTitleGeneration)
                    res.set_content("{\"XErr\":2148916233}", "application/json");
                return;
            }
            const std::string rp = doc->root()["RelyingParty"].str();
            {
                std::lock_guard<std::mutex> l(m);
                xstsParties.push_back(rp);
            }
            const size_t dash = userToken.find('-', 11);
            const std::string account = userToken.substr(11, dash == std::string::npos ? 0 : dash - 11);
            const std::string uhs = "uhs" + std::string(userToken.substr(11, userToken.find('#') - 11));
            const bool xboxLive = rp == "http://xboxlive.com";
            const std::string name = rp == "http://playfab.xboxlive.com/" ? "xsts-playfab"
                                     : xboxLive                           ? "xsts-xbl"
                                                                          : "xsts-multiplayer";
            (void)account;
            Stamp(res);
            res.set_content(Token(name + "#" + std::to_string(xstsCalls.load()), xstsLifetime,
                                  xboxLive
                                      ? (",\"DisplayClaims\":{\"xui\":[{\"uhs\":\"" + uhs +
                                         "\",\"gtg\":\"MockGamer\",\"xid\":\"2535400000000001\"}]}")
                                            .c_str()
                                      : (",\"DisplayClaims\":{\"xui\":[{\"uhs\":\"" + uhs + "\"}]}").c_str()),
                            "application/json");
        });
        server.Post("/20ca2.playfabapi.com/Client/LoginWithXbox", [=, this](const httplib::Request& r,
                                                                            httplib::Response& res) {
            note(r);
            auto doc = json::Document::Parse(r.body);
            if (!doc || doc->root()["XboxToken"].str().find(";xsts-playfab") == std::string::npos ||
                !doc->root()["CreateAccount"].boolean()) {
                res.status = 400;
                res.set_content("{\"code\":400,\"errorMessage\":\"bad xbox token\"}", "application/json");
                return;
            }
            res.set_content("{\"code\":200,\"status\":\"OK\",\"data\":{\"SessionTicket\":\"ticket-1\","
                            "\"PlayFabId\":\"PF1\"}}",
                            "application/json");
        });
        server.Get(R"(/client.discovery.minecraft-services.net/api/v1.0/discovery/MinecraftPE/builds/(.*))",
                   [=, this](const httplib::Request& r, httplib::Response& res) {
                       note(r);
                       res.set_content(
                           "{\"result\":{\"serviceEnvironments\":{\"auth\":{\"prod\":{\"serviceUri\":"
                           "\"https://authorization.franchise.minecraft-services.net\",\"issuer\":\"x\","
                           "\"playFabTitleId\":\"20CA2\"}}}}}",
                           "application/json");
                   });
        server.Post("/authorization.franchise.minecraft-services.net/api/v1.0/session/start",
                    [=, this](const httplib::Request& r, httplib::Response& res) {
                        note(r);
                        auto doc = json::Document::Parse(r.body);
                        if (!doc || doc->root()["user"]["token"].str() != "ticket-1" ||
                            doc->root()["user"]["tokenType"].str() != "PlayFab" ||
                            doc->root()["device"]["playFabTitleId"].str() != "20CA2" ||
                            doc->root()["device"]["gameVersion"].str() != "1.26.52") {
                            res.status = 400;
                            return;
                        }
                        res.set_content("{\"result\":{\"authorizationHeader\":\"MCToken session.jwt.value\","
                                        "\"validUntil\":\"2099-01-01T00:00:00Z\"}}",
                                        "application/json");
                    });
        server.Post("/authorization.franchise.minecraft-services.net/api/v1.0/multiplayer/session/start",
                    [=, this](const httplib::Request& r, httplib::Response& res) {
                        note(r);
                        std::lock_guard<std::mutex> l(m);
                        lastMcAuthorization = r.get_header_value("Authorization");
                        auto doc = json::Document::Parse(r.body);
                        lastPublicKeyForToken = doc ? doc->root()["publicKey"].str() : "";
                        res.set_content("{\"result\":{\"signedToken\":\"oidc.multiplayer.token\"}}",
                                        "application/json");
                    });
        server.Post("/multiplayer.minecraft.net/authentication", [=, this](const httplib::Request& r,
                                                                           httplib::Response& res) {
            note(r);
            std::lock_guard<std::mutex> l(m);
            lastChainAuthorization = r.get_header_value("Authorization");
            auto doc = json::Document::Parse(r.body);
            chainKey = doc ? doc->root()["identityPublicKey"].str() : "";
            res.set_content(
                "{\"chain\":[\"" +
                    Jwt("{\"alg\":\"ES384\",\"x5u\":\"AAAA\"}", "{\"identityPublicKey\":\"BBBB\"}") +
                    "\",\"" +
                    Jwt("{\"alg\":\"ES384\",\"x5u\":\"BBBB\"}",
                        "{\"extraData\":{\"displayName\":\"MockGamer\",\"XUID\":\"2535400000000001\"}}") +
                    "\"]}",
                "application/json");
        });
        port = server.bind_to_any_port("127.0.0.1");
        thread = std::thread([this] {
            server.listen_after_bind();
        });
        server.wait_until_ready();
    }

    Mock::~Mock() {
        server.stop();
        thread.join();
    }

    FakeClock::FakeClock(int64_t sec) : nanos(sec * 1000000000LL) {}

    int64_t FakeClock::NowNanos() const {
        return nanos.load();
    }

    void FakeClock::Advance(int64_t sec) {
        nanos += sec * 1000000000LL;
    }

    Rig::Rig(const char* name, const std::string& seed) {
        dir = std::filesystem::temp_directory_path() / (std::string("perlin_auth_") + name);
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        path = (dir / "auth.json").string();
        if (!seed.empty()) {
            std::ofstream f(path);
            f << seed;
        }
        mock.now = kBase;
        xbox::detail::SetTestEndpoint("127.0.0.1", static_cast<uint16_t>(mock.port));
    }

    Rig::~Rig() {
        xbox::detail::SetTestEndpoint("", 0);
        std::filesystem::remove_all(dir);
    }

    void Rig::Advance(int64_t sec) {
        clock->Advance(sec);
        mock.now = clock->NowSec();
    }

    std::shared_ptr<auth::TokenStore> Rig::Launch(const std::string& p, int lockMs) {
        auth::TokenStore::Options o;
        o.clock = clock;
        o.lockTimeoutMs = lockMs;
        return std::make_shared<auth::TokenStore>(p.empty() ? path : p, o);
    }

    bool Rig::Startup(const std::shared_ptr<auth::TokenStore>& store, std::string& err) {
        xbox::Account account(store);
        if (!account.SignInSaved(err))
            return false;
        xbox::Credentials creds;
        return account.LoginMinecraft(id.PublicKeyB64(), "1.26.52", creds, err);
    }

    std::optional<json::Document> Rig::Disk(const std::string& p) {
        return json::Document::Parse(file::Read(p.empty() ? path : p));
    }

}
