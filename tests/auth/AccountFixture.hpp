#pragma once
#include "client/systems/resources/SkinLoader.hpp"
#include "network/bedrock/ClientIdentity.hpp"
#include "network/Http.hpp"
#include "network/bedrock/LoginBuilder.hpp"
#include "network/bedrock/PacketCipher.hpp"
#include "network/TokenStore.hpp"
#include "util/FileIo.hpp"
#include "network/XboxAuth.hpp"
#include "network/XboxRelyingParties.hpp"
#include "util/Json.hpp"

#include <httplib.h>
#include <miniz.h>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace perlin::auth_test {
    extern int failures;
    std::string Jwt(const std::string& headerJson, const std::string& payloadJson);

#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);                                          \
            failures++;                                                                                      \
        }                                                                                                    \
    } while (0)

    struct Mock {
        httplib::Server server;
        std::thread thread;
        int port = 0;
        std::atomic<int> devicePolls{0};
        std::atomic<int> refreshes{0};
        std::atomic<int> deviceAuths{0};
        std::atomic<int> sisuCalls{0};
        std::atomic<int> xstsCalls{0};
        std::atomic<int64_t> now{0};
        std::atomic<int64_t> sisuLifetime{86400 * 30};
        std::atomic<int64_t> xstsLifetime{86400};
        std::atomic<int64_t> deviceLifetime{86400 * 30};
        std::atomic<int> minTitleGeneration{0};
        std::atomic<int> sisuDelayMs{0};
        std::atomic<int> xstsDelayMs{0};
        std::atomic<int> xstsStatusOverride{0};
        std::atomic<int> refreshStatusOverride{0};
        std::atomic<bool> nsalFails{false};
        std::atomic<bool> nsalWrongPlayFab{false};
        std::atomic<int> refreshRotation{0};
        std::mutex m;
        std::vector<std::string> log;
        std::vector<std::string> xstsParties;
        std::string chainKey;
        std::string lastMcAuthorization, lastChainAuthorization, lastPublicKeyForToken;

        int Count(const std::string& path);
        int PartyCount(const std::string& party);
        std::vector<std::string> Log();
        std::vector<std::string> Parties();
        void Reset();

        std::string Token(const std::string& name, int64_t lifetime, const char* extra = "");

        static int Generation(const std::string& token);

        void Stamp(httplib::Response& res);

        Mock();
        ~Mock();
    };
    constexpr int64_t kBase = 1790000000;
    constexpr const char* kPlayFabParty = "http://playfab.xboxlive.com/";
    constexpr const char* kMultiplayerParty = "https://multiplayer.minecraft.net/";
    constexpr const char* kLiveParty = "http://xboxlive.com";

    struct FakeClock final : auth::Clock {
        std::atomic<int64_t> nanos;
        explicit FakeClock(int64_t sec);
        int64_t NowNanos() const override;
        void Advance(int64_t sec);
    };

    struct Rig {
        Mock mock;
        std::shared_ptr<FakeClock> clock = std::make_shared<FakeClock>(kBase);
        std::filesystem::path dir;
        std::string path;
        ClientIdentity id;

        explicit Rig(const char* name, const std::string& seed = R"({"refreshToken":"refresh-A"})");
        ~Rig();
        void Advance(int64_t sec);
        std::shared_ptr<auth::TokenStore> Launch(const std::string& p = {}, int lockMs = 3000);
        bool Startup(const std::shared_ptr<auth::TokenStore>& store, std::string& err);
        std::optional<json::Document> Disk(const std::string& p = {});
    };
    void CheckAccountLifecycle();
}
