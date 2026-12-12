#include "client/application/LaunchOverrides.hpp"
#include "util/ServerAddress.hpp"

#include <cstdio>
#include <random>
#include <string>
#include <vector>

namespace {
    int failures = 0;
    void Check(bool ok, const char* what, int line) {
        if (!ok) {
            std::fprintf(stderr, "FAIL line %d: %s\n", line, what);
            failures++;
        }
    }
#define CHECK(x) Check((x), #x, __LINE__)

    struct Reference {
        std::string server, playerName;
        bool onlineLogin = false;
        bool signedOut = false;
    };

    void ReferenceApply(Reference& options, const perlin::LaunchArgs& args) {
        if (!args.server.empty())
            options.server = args.server;
        if (!args.playerName.empty())
            options.playerName = args.playerName;
        if (args.logout) {
            options.signedOut = true;
            options.onlineLogin = false;
        }
        if (args.login)
            options.onlineLogin = true;
    }

}

int main() {
    const std::vector<std::string> pool = {
        "",        "host",     "host:19132", "https://a.b", "https://a.b:8443/", "http://x/",
        "http://", "https://", "///",        "a//",         "[::1]:1",           "https://[::1]/"};
    std::mt19937 rng(11);
    for (int i = 0; i < 20000; ++i) {
        perlin::LaunchArgs args;
        args.server = pool[rng() % pool.size()];
        args.playerName = rng() % 3 ? "" : "Steve";
        args.login = rng() & 1;
        args.logout = rng() & 1;
        args.secure = rng() & 1;

        perlin::Options options;
        Reference ref;
        options.server = ref.server = pool[rng() % pool.size()];
        options.playerName = ref.playerName = rng() & 1 ? "Perlin" : "Alex";
        options.onlineLogin = ref.onlineLogin = rng() & 1;

        const perlin::LaunchEffects effects = perlin::ApplyLaunchOverrides(options, args);
        ReferenceApply(ref, args);
        CHECK(options.server == ref.server);
        CHECK(options.playerName == ref.playerName);
        CHECK(options.onlineLogin == ref.onlineLogin);
        CHECK(effects.signOut == ref.signedOut);
    }

    struct TargetCase {
        const char* text;
        bool forceHttps;
        const char* host;
        uint16_t gamePort, signalingPort, fallbackPort;
        bool https;
        bool httpFallback;
    };
    const TargetCase targets[] = {
        {"swimgg.club", false, "swimgg.club", 19132, 19132, 443, true, true},
        {" playmrg.net:19132 ", false, "playmrg.net", 19132, 19132, 443, true, true},
        {"example.org:8443", false, "example.org", 8443, 8443, 0, true, true},
        {"https://example.org/", false, "example.org", 19132, 443, 0, true, false},
        {"https://example.org:8443/", false, "example.org", 8443, 8443, 0, true, false},
        {"example.org", true, "example.org", 19132, 443, 0, true, false},
        {"http://192.168.1.2:19132", false, "192.168.1.2", 19132, 19132, 0, false, false},
        {"127.0.0.1:8000", false, "127.0.0.1", 8000, 8000, 0, false, false},
        {"[::1]:8000", false, "::1", 8000, 8000, 0, false, false},
        {"https://[::1]/", false, "::1", 19132, 443, 0, true, false},
    };
    for (const auto& test : targets) {
        const auto target = perlin::ParseServerTarget(test.text, test.forceHttps);
        CHECK(target.has_value());
        if (!target)
            continue;
        CHECK(target->host == test.host);
        CHECK(target->gamePort == test.gamePort);
        CHECK(target->signaling.port == test.signalingPort);
        CHECK(target->signaling.fallbackPort == test.fallbackPort);
        CHECK(target->signaling.https == test.https);
        // Without a scheme, plain HTTP is tried after HTTPS, as the game does.
        CHECK(target->signaling.httpFallback == test.httpFallback);
    }
    CHECK(!perlin::ParseServerTarget("https://"));
    CHECK(!perlin::ParseServerTarget("example.org:0"));
    CHECK(perlin::Options{}.transport == "nethernet");

    if (failures) {
        std::fprintf(stderr, "launch_overrides_selftest FAILED (%d)\n", failures);
        return 1;
    }
    std::puts("launch_overrides_selftest passed");
    return 0;
}
