#include "network/java/JavaOAuth.hpp"
#include "network/Http.hpp"
#include "network/TokenStore.hpp"
#include "client/services/account/JavaLogin.hpp"
#include <cstdlib>
#include <iostream>
#include <deque>

using namespace perlin;
static int checks = 0;
static void Check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        std::cerr << what << '\n';
        std::abort();
    }
}

// Isolate the actual JavaLogin implementation from the network and disk. All
// credentials below are synthetic; this executable never makes a real request.
namespace perlin::auth {
    class TokenStore::FileLock {};
    TokenStore::TokenStore(std::string p, Options o)
        : path(std::move(p)), clock(std::move(o.clock)), lockTimeoutMs(o.lockTimeoutMs),
          current(std::make_shared<State>()) {}
    TokenStore::~TokenStore() = default;
    std::shared_ptr<TokenStore> TokenStore::Open(const std::string& p) {
        static std::map<std::string, std::shared_ptr<TokenStore>> stores;
        auto& store = stores[p];
        if (!store)
            store = std::make_shared<TokenStore>(p);
        return store;
    }
    Snapshot TokenStore::Refresh() {
        return current;
    }
    void TokenStore::Publish(const Mutator& m) {
        auto next = std::make_shared<State>(*current);
        m(*next);
        current = next;
    }
}
struct RequestFixture {
    std::string host, path, method, contains, response;
    int status = 200;
};
static std::deque<RequestFixture> requests;
namespace perlin::http {
    Response Request(const std::string& host, uint16_t port, bool tls, const std::string& method,
                     const std::string& path, const std::string& body, const std::string& type,
                     const std::map<std::string, std::string>& headers, int) {
        Check(!requests.empty(), "unexpected HTTP request");
        auto expected = requests.front();
        requests.pop_front();
        Check(tls && port == 443 && host == expected.host && path == expected.path &&
                  method == expected.method,
              "expected HTTPS endpoint");
        Check(body.find(expected.contains) != std::string::npos, "expected request payload");
        if (method == "GET")
            Check(headers.contains("Authorization") &&
                      headers.at("Authorization") == "Bearer fixture-game-token",
                  "profile requests use game access token");
        if (host == "login.live.com" || host == "login.microsoftonline.com")
            Check(type == "application/x-www-form-urlencoded", "OAuth form encoding");
        return {expected.status, expected.response, {}, {}};
    }
}
static void Exchange(bool owned = true) {
    requests.push_back({"user.auth.xboxlive.com", "/user/authenticate", "POST", "t=fixture-msa",
                        R"({"Token":"fixture-xbl"})"});
    requests.push_back({"xsts.auth.xboxlive.com", "/xsts/authorize", "POST", "fixture-xbl",
                        R"({"Token":"fixture-xsts","DisplayClaims":{"xui":[{"uhs":"123"}]}})"});
    requests.push_back({"api.minecraftservices.com", "/authentication/login_with_xbox", "POST",
                        "XBL3.0 x=123;fixture-xsts", R"({"access_token":"fixture-game-token"})"});
    requests.push_back({"api.minecraftservices.com", "/entitlements/mcstore", "GET", "",
                        owned ? R"({"items":[{"name":"game_minecraft"}]})" : R"({"items":[]})"});
    if (owned)
        requests.push_back({"api.minecraftservices.com", "/minecraft/profile", "GET", "",
                            R"({"id":"0123456789abcdef0123456789abcdef","name":"FixtureUser"})"});
}
static constexpr const char* tokenResponse =
    R"({"access_token":"fixture-msa","refresh_token":"fixture-refresh"})";
int main() {
    using namespace perlin::java;
    Check(kJavaAppId == "00000000402b5328", "fixed Live client ID");
    auto d = OAuthClient::DeviceCode(), p = OAuthClient::Poll("a+b&c"), r = OAuthClient::Refresh("a+b&c");
    Check(
        d.host == "login.live.com" && d.path == "/oauth20_connect.srf" &&
            d.body ==
                "client_id=00000000402b5328&scope=service%3A%3Auser.auth.xboxlive.com%3A%3AMBI_SSL&response_type=device_code",
        "Live device code request");
    Check(p.path == "/oauth20_token.srf" && p.body.find("device_code=a%2Bb%26c") != std::string::npos,
          "Live poll form");
    Check(r.path == p.path && r.body.find("refresh_token=a%2Bb%26c") != std::string::npos,
          "Live refresh form");
    Check(DeviceVerificationUrl("http://www.microsoft.com/link") == "https://www.microsoft.com/link",
          "legacy link upgrades HTTPS");
    Check(DeviceVerificationUrl("https://www.microsoft.com.evil.test/link").empty() &&
              DeviceVerificationUrl("https://login.live.com@evil.test/").empty(),
          "reject untrusted verification URLs");
    auto store = auth::TokenStore::Open("java-auth-fixture");
    services::JavaLogin login("java-auth-fixture");
    std::string error;
    int prompts = 0;
    auto prompt = [&](const std::string& url, const std::string& code) {
        ++prompts;
        Check(url == "https://www.microsoft.com/link" && code == "FIXTURE",
              "device prompt uses expected URL and code");
    };
    requests.push_back(
        {d.host, d.path, "POST", d.body,
         R"({"device_code":"fixture-code","user_code":"FIXTURE","verification_uri":"http://www.microsoft.com/link","interval":1,"expires_in":60})"});
    requests.push_back({p.host, p.path, "POST", "device_code=fixture-code", tokenResponse});
    Exchange();
    Check(login.SignIn(prompt, error) && login.Profile().Valid() && prompts == 1,
          "Live device login reaches verified Java profile");
    Check(requests.empty() && login.HasSavedLogin() && store->Refresh()->data.oauthClientId == kJavaAppId,
          "refresh token bound to Live client");
    requests.push_back(
        {"sessionserver.mojang.com", "/session/minecraft/join", "POST", "fixture-hash", "", 204});
    Check(JoinServer(login.Profile(), "fixture-hash", error) && requests.empty(),
          "online session authorization remains intact");
    requests.push_back({r.host, r.path, "POST", "refresh_token=fixture-refresh", tokenResponse});
    Exchange();
    Check(login.SignIn(prompt, error) && prompts == 1 && requests.empty(),
          "saved Live login refreshes without device prompt");
    requests.push_back(
        {r.host, r.path, "POST", "refresh_token=fixture-refresh", R"({"error":"invalid_grant"})", 400});
    requests.push_back(
        {d.host, d.path, "POST", d.body,
         R"({"device_code":"fixture-code","user_code":"FIXTURE","interval":1,"expires_in":60})"});
    requests.push_back({p.host, p.path, "POST", "device_code=fixture-code", tokenResponse});
    Exchange();
    Check(login.SignIn(prompt, error) && prompts == 2 && requests.empty(),
          "expired saved login requests new device authorization");
    store->Publish([&](auth::State& s) {
        s.data.oauthClientId = "12345678-abcd-1234-1234-0123456789ab";
        s.data.refreshToken = "old-application-token";
    });
    Check(!login.HasSavedLogin(), "old application refresh token cannot be reused");
    Check(!login.SignInSaved(error) && requests.empty(), "old application token is never transmitted");
    requests.push_back(
        {d.host, d.path, "POST", d.body,
         R"({"device_code":"fixture-code","user_code":"FIXTURE","interval":1,"expires_in":60})"});
    requests.push_back({p.host, p.path, "POST", "device_code=fixture-code", tokenResponse});
    Exchange();
    Check(login.SignIn(prompt, error) && prompts == 3 && login.HasSavedLogin() && requests.empty(),
          "old login migrates by fresh device authorization");
    requests.push_back({r.host, r.path, "POST", "refresh_token=fixture-refresh", tokenResponse});
    Exchange(false);
    services::JavaLogin unowned("java-auth-fixture");
    Check(!unowned.SignIn(prompt, error) && !unowned.Profile().Valid() &&
              error.find("entitlement") != std::string::npos && requests.empty(),
          "ownership enforced before creating profile");
    std::cout << checks << " Java OAuth fixture checks passed (no live network)\n";
}
