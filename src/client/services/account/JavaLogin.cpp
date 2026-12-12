#include "client/services/account/JavaLogin.hpp"
#include "network/java/JavaProtocol.hpp"
#include "network/java/JavaOAuth.hpp"
#include "network/Http.hpp"
#include "network/TokenStore.hpp"
#include "util/JsonValue.hpp"
#include <chrono>
#include <thread>
#include <filesystem>
#include <cctype>

namespace {
    using perlin::json::Value;
    using perlin::http::Response;
    std::string Get(const Value& v, std::string_view k) {
        auto* p = v.Find(k);
        return p ? p->StringOr("") : "";
    }
    int Number(const Value& v, std::string_view k, int d) {
        auto* p = v.Find(k);
        if (!p || !p->IsNumber() || p->number < 0 || p->number > 86400)
            return d;
        return static_cast<int>(p->number);
    }
    bool Parse(const Response& r, Value& out) {
        std::string why;
        return Value::Parse(r.body, out, why);
    }
    Value Obj(std::initializer_list<std::pair<const char*, Value>> fields) {
        Value v = Value::MakeObject();
        for (auto& [k, x] : fields)
            v.Set(k, x);
        return v;
    }
    Response Post(const char* host, const char* path, const Value& v) {
        return perlin::http::Request(host, 443, true, "POST", path, v.Dump(), "application/json",
                                     {{"Accept", "application/json"}}, 15);
    }
    Response OAuth(const perlin::java::OAuthRequest& r) {
        return perlin::http::Request(r.host, 443, true, "POST", r.path, r.body,
                                     "application/x-www-form-urlencoded", {{"Accept", "application/json"}},
                                     15);
    }
    bool Status(const Response& r, const char* stage, std::string& e) {
        if (r.status >= 200 && r.status < 300)
            return true;
        e = std::string(stage) + " failed (HTTP " + std::to_string(r.status) + ")";
        if (r.status == 403 && std::string_view(stage) == "Minecraft login")
            e +=
                ". Microsoft rejected this application for Minecraft services. Microsoft must authorize the Java sign-in application before login can succeed.";
        return false;
    }
}
namespace perlin::java {
    bool JoinServer(const Profile& p, const std::string& hash, std::string& error) {
        if (!p.Valid() || hash.empty()) {
            error = "A verified Java account is required for online-mode servers.";
            return false;
        }
        auto r = Post("sessionserver.mojang.com", "/session/minecraft/join",
                      Obj({{"accessToken", Value(p.accessToken)},
                           {"selectedProfile", Value(p.uuid)},
                           {"serverId", Value(hash)}}));
        return Status(r, "Java multiplayer session authorization", error);
    }
}
namespace perlin::services {
    bool JavaLogin::IsPath(const std::string& path) {
        return std::filesystem::path(path).filename().string().starts_with("java-auth-");
    }
    bool JavaLogin::HasSavedLogin() const {
        const auto saved = auth::TokenStore::Open(path)->Refresh();
        return !saved->data.refreshToken.empty() && saved->data.oauthClientId == java::kJavaAppId;
    }
    bool JavaLogin::FetchGamertag(std::string& name, std::string& error) {
        std::lock_guard lock(mutex);
        if (!profile.Valid()) {
            error = "No verified Java profile";
            return false;
        }
        name = profile.name;
        return true;
    }
    bool JavaLogin::SignIn(const AccountService::Prompt& prompt, std::string& error) {
        if (HasSavedLogin()) {
            if (SignInSaved(error))
                return true;
            // Re-prompt only when the saved refresh token was invalidated.
            if (cancelled || HasSavedLogin())
                return false;
            error.clear();
        }
        return DeviceLogin(prompt, error);
    }
    bool JavaLogin::SignInSaved(std::string& error) {
        const auto saved = auth::TokenStore::Open(path)->Refresh();
        if (saved->data.refreshToken.empty() || saved->data.oauthClientId != java::kJavaAppId) {
            error = "Sign in again to update your saved Java login.";
            return false;
        }
        const auto& refresh = saved->data.refreshToken;
        auto r = OAuth(java::OAuthClient::Refresh(refresh));
        if (r.status == 400 || r.status == 401) {
            Value v;
            if (Parse(r, v) && Get(v, "error") == "invalid_grant") {
                auth::TokenStore::Open(path)->Publish([&](auth::State& state) {
                    if (state.data.oauthClientId == java::kJavaAppId && state.data.refreshToken == refresh)
                        state.data.refreshToken.clear();
                });
                error = "The saved Java login has expired. Sign in again.";
                return false;
            }
        }
        return Status(r, "Microsoft token refresh", error) && UseTokenResponse(r.body, error);
    }
    bool JavaLogin::DeviceLogin(const AccountService::Prompt& prompt, std::string& error) {
        auto r = OAuth(java::OAuthClient::DeviceCode());
        Value v;
        if (!Status(r, "Microsoft device authorization", error) || !Parse(r, v)) {
            if (error.empty())
                error = "Invalid device authorization response";
            return false;
        }
        auto code = Get(v, "device_code"), user = Get(v, "user_code"), rawUrl = Get(v, "verification_uri");
        if (rawUrl.empty())
            rawUrl = Get(v, "verification_url");
        if (rawUrl.empty())
            rawUrl = "https://www.microsoft.com/link";
        auto url = java::DeviceVerificationUrl(std::move(rawUrl));
        if (code.empty() || user.empty() || url.empty()) {
            error = "Incomplete device authorization response";
            return false;
        }
        if (cancelled) {
            error = "Cancelled";
            return false;
        }
        if (prompt)
            prompt(url, user);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(Number(v, "expires_in", 900));
        int interval = std::clamp(Number(v, "interval", 5), 1, 60);
        while (!cancelled && std::chrono::steady_clock::now() < deadline) {
            for (int i = 0; i < interval * 10 && !cancelled; i++)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (cancelled)
                break;
            if (std::chrono::steady_clock::now() >= deadline)
                break;
            auto t = OAuth(java::OAuthClient::Poll(code));
            if (t.status == 200)
                return UseTokenResponse(t.body, error);
            Value result;
            Parse(t, result);
            auto why = Get(result, "error");
            if (why == "authorization_pending" || t.status == 0)
                continue;
            if (why == "slow_down") {
                interval = std::min(interval + 5, 60);
                continue;
            }
            if (why == "expired_token")
                error = "Device code expired";
            else if (why == "authorization_declined" || why == "access_denied" ||
                     why == "bad_verification_code")
                error = "Microsoft sign-in declined";
            else
                error = "Microsoft device authorization failed (" + std::to_string(t.status) + ")";
            return false;
        }
        error = cancelled ? "Cancelled" : "Device code expired";
        return false;
    }
    bool JavaLogin::UseTokenResponse(const std::string& body, std::string& error) {
        Value v;
        std::string why;
        if (!Value::Parse(body, v, why) || Get(v, "access_token").empty()) {
            error = "Missing Microsoft access token";
            return false;
        }
        if (cancelled) {
            error = "Cancelled";
            return false;
        }
        if (!Exchange(Get(v, "access_token"), error))
            return false;
        if (cancelled) {
            error = "Cancelled";
            return false;
        }
        auto refresh = Get(v, "refresh_token");
        if (!refresh.empty())
            auth::TokenStore::Open(path)->Publish([&](auth::State& state) {
                state.data.refreshToken = refresh;
                state.data.oauthClientId = java::kJavaAppId;
            });
        return true;
    }
    bool JavaLogin::Exchange(const std::string& msa, std::string& error) {
        auto fail = [&](const char* stage) {
            error = std::string(stage) + ": invalid or incomplete response";
            return false;
        };
        auto xbl = Post("user.auth.xboxlive.com", "/user/authenticate",
                        Obj({{"Properties", Obj({{"AuthMethod", Value("RPS")},
                                                 {"SiteName", Value("user.auth.xboxlive.com")},
                                                 {"RpsTicket", Value(java::OAuthClient::RpsTicket(msa))}})},
                             {"RelyingParty", Value("http://auth.xboxlive.com")},
                             {"TokenType", Value("JWT")}}));
        Value x;
        if (!Status(xbl, "Xbox Live authentication", error))
            return false;
        if (!Parse(xbl, x) || Get(x, "Token").empty())
            return fail("Xbox Live authentication");
        if (cancelled) {
            error = "Cancelled";
            return false;
        }
        Value tokens = Value::MakeArray();
        tokens.Push(Value(Get(x, "Token")));
        auto xsts = Post("xsts.auth.xboxlive.com", "/xsts/authorize",
                         Obj({{"Properties", Obj({{"SandboxId", Value("RETAIL")}, {"UserTokens", tokens}})},
                              {"RelyingParty", Value("rp://api.minecraftservices.com/")},
                              {"TokenType", Value("JWT")}}));
        Value y;
        if (!Status(xsts, "Xbox XSTS authorization", error))
            return false;
        if (!Parse(xsts, y))
            return fail("Xbox XSTS authorization");
        auto claims = y.Find("DisplayClaims");
        auto users = claims ? claims->Find("xui") : nullptr;
        std::string uhs =
            users && users->IsArray() && !users->array.empty() ? Get(users->array[0], "uhs") : "";
        if (uhs.empty() || Get(y, "Token").empty())
            return fail("Xbox XSTS authorization");
        if (cancelled) {
            error = "Cancelled";
            return false;
        }
        auto login = Post("api.minecraftservices.com", "/authentication/login_with_xbox",
                          Obj({{"identityToken", Value("XBL3.0 x=" + uhs + ";" + Get(y, "Token"))}}));
        Value z;
        if (!Status(login, "Minecraft login", error))
            return false;
        if (!Parse(login, z) || Get(z, "access_token").empty())
            return fail("Minecraft login");
        java::Profile p;
        p.accessToken = Get(z, "access_token");
        std::map<std::string, std::string> headers{{"Authorization", "Bearer " + p.accessToken}};
        auto ent = http::Request("api.minecraftservices.com", 443, true, "GET", "/entitlements/mcstore", {},
                                 {}, headers);
        Value entitlements;
        if (!Status(ent, "Minecraft entitlements", error))
            return false;
        if (!Parse(ent, entitlements))
            return fail("Minecraft entitlements");
        auto items = entitlements.Find("items");
        bool owned = false;
        if (items && items->IsArray())
            for (auto& item : items->array) {
                auto name = Get(item, "name");
                owned |= name == "game_minecraft" || name == "product_minecraft";
            }
        if (!owned) {
            error = "No Minecraft Java Edition entitlement was returned for this account.";
            return false;
        }
        auto prof = http::Request("api.minecraftservices.com", 443, true, "GET", "/minecraft/profile", {}, {},
                                  headers);
        Value pr;
        if (!Status(prof, "Minecraft Java profile", error))
            return false;
        if (!Parse(prof, pr))
            return fail("Minecraft Java profile");
        p.name = Get(pr, "name");
        p.uuid = Get(pr, "id");
        if (!java::ValidUsername(p.name) || !p.Valid() || !std::ranges::all_of(p.uuid, [](unsigned char c) {
                return std::isxdigit(c) != 0;
            }))
            return fail("Minecraft Java profile");
        p.textures.slim = java::DefaultSlim(p.uuid);
        if (const auto* skins = pr.Find("skins"); skins && skins->IsArray())
            for (const auto& skin : skins->array) {
                if (Get(skin, "state") != "ACTIVE")
                    continue;
                p.textures.skin = java::TexturePath(Get(skin, "url"));
                if (!p.textures.skin.empty())
                    p.textures.slim = Get(skin, "variant") == "SLIM";
                break;
            }
        if (const auto* capes = pr.Find("capes"); capes && capes->IsArray())
            for (const auto& cape : capes->array) {
                if (Get(cape, "state") == "ACTIVE") {
                    p.textures.cape = java::TexturePath(Get(cape, "url"));
                    break;
                }
            }
        if (cancelled) {
            error = "Cancelled";
            return false;
        }
        std::lock_guard lock(mutex);
        profile = std::move(p);
        return true;
    }
}

namespace perlin::java {
    namespace {
        std::map<std::string, std::string> Bearer(const Profile& p) {
            return {{"Authorization", "Bearer " + p.accessToken}, {"Accept", "application/json"}};
        }
        bool Ok(const perlin::http::Response& r, const char* what, std::string& error) {
            if (r.status >= 200 && r.status < 300)
                return true;
            error = std::string(what) + " failed (" + std::to_string(r.status) +
                    (r.error.empty() ? "" : ": " + r.error) + ")";
            return false;
        }
    }
    bool FetchCapes(const Profile& p, std::vector<OwnedCape>& out, std::string& error) {
        out.clear();
        auto r = perlin::http::Request("api.minecraftservices.com", 443, true, "GET", "/minecraft/profile",
                                       {}, {}, Bearer(p));
        if (!Ok(r, "Minecraft profile", error))
            return false;
        Value v;
        std::string why;
        if (!Value::Parse(r.body, v, why)) {
            error = "Minecraft profile: " + why;
            return false;
        }
        if (const auto* capes = v.Find("capes"); capes && capes->IsArray())
            for (const auto& c : capes->array) {
                OwnedCape cape;
                cape.id = Get(c, "id");
                cape.alias = Get(c, "alias");
                cape.texture = TexturePath(Get(c, "url"));
                cape.active = Get(c, "state") == "ACTIVE";
                if (!cape.id.empty())
                    out.push_back(std::move(cape));
            }
        return true;
    }
    bool UploadSkin(const Profile& p, const std::vector<uint8_t>& png, bool slim, std::string& error) {
        const std::string boundary =
            "----PerlinSkin" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        std::string body;
        body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"variant\"\r\n\r\n" +
                std::string(slim ? "slim" : "classic") + "\r\n";
        body +=
            "--" + boundary +
            "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"skin.png\"\r\nContent-Type: image/png\r\n\r\n";
        body.append(reinterpret_cast<const char*>(png.data()), png.size());
        body += "\r\n--" + boundary + "--\r\n";
        auto r =
            perlin::http::Request("api.minecraftservices.com", 443, true, "POST", "/minecraft/profile/skins",
                                  body, "multipart/form-data; boundary=" + boundary, Bearer(p), 30);
        return Ok(r, "Skin upload", error);
    }
    bool ResetSkin(const Profile& p, std::string& error) {
        auto r = perlin::http::Request("api.minecraftservices.com", 443, true, "DELETE",
                                       "/minecraft/profile/skins/active", {}, {}, Bearer(p));
        return Ok(r, "Skin reset", error);
    }
    bool SetActiveCape(const Profile& p, const std::string& capeId, std::string& error) {
        if (capeId.empty()) {
            auto r = perlin::http::Request("api.minecraftservices.com", 443, true, "DELETE",
                                           "/minecraft/profile/capes/active", {}, {}, Bearer(p));
            return Ok(r, "Hiding the cape", error);
        }
        auto r = perlin::http::Request(
            "api.minecraftservices.com", 443, true, "PUT", "/minecraft/profile/capes/active",
            Obj({{"capeId", Value(capeId)}}).Dump(), "application/json", Bearer(p));
        return Ok(r, "Changing the cape", error);
    }
    bool DownloadTexture(const std::string& texturePath, std::vector<uint8_t>& out) {
        if (texturePath.empty())
            return false;
        auto r =
            perlin::http::Request("textures.minecraft.net", 443, true, "GET", texturePath, {}, {}, {}, 20);
        if (r.status != 200 || r.body.empty())
            return false;
        out.assign(r.body.begin(), r.body.end());
        return true;
    }
}
