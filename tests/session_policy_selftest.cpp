#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "network/Transport.hpp"

#include <cstdio>
#include <limits>
#include <set>
#include <string>
#include <utility>

using namespace perlin::session;

namespace {
    int failures = 0;
    void Check(bool ok, const char* what, int line) {
        if (!ok) {
            std::fprintf(stderr, "FAIL line %d: %s\n", line, what);
            failures++;
        }
    }
#define CHECK(x) Check((x), #x, __LINE__)

    struct Ref {
        enum class S { Waiting, InGame, Other, Failed };
        S state = S::Other;
        bool cacheStatusSent = false;
        bool spawnSeen = false;
        std::string lastError;
        int outdated = -1;
        int cacheSends = 0;
    };

    Ref MakeRef(Ref::S state, bool sent) {
        Ref r;
        r.state = state;
        r.cacheStatusSent = sent;
        return r;
    }

    void ReferenceHandler(Ref& r, PlayStatusKind status, int code) {
        if ((status == PlayStatusKind::FailedClient || status == PlayStatusKind::FailedSpawn) &&
            r.state != Ref::S::InGame) {
            const bool clientOld = status == PlayStatusKind::FailedClient;
            r.lastError =
                clientOld ? "Perlin is outdated for this server" : "the server is outdated for Perlin";
            r.outdated = clientOld ? 1 : 2;
            r.state = Ref::S::Failed;
            return;
        }
        if (r.state == Ref::S::Waiting) {
            if (status != PlayStatusKind::LoginSuccess) {
                r.lastError = "login rejected, PlayStatus=" + std::to_string(code);
                r.state = Ref::S::Failed;
            } else if (!r.cacheStatusSent) {
                r.cacheSends++;
                r.cacheStatusSent = true;
            }
        } else if (status == PlayStatusKind::LoginSuccess && !r.cacheStatusSent) {
            r.cacheSends++;
            r.cacheStatusSent = true;
        } else if (status == PlayStatusKind::PlayerSpawn) {
            r.spawnSeen = true;
            r.state = Ref::S::InGame;
        }
    }

    void Apply(Ref& r, const PlayStatusDecision& d) {
        using A = PlayStatusDecision::Action;
        switch (d.action) {
        case A::Fail:
            r.lastError = d.error;
            if (d.outdated != OutdatedSide::None)
                r.outdated = d.outdated == OutdatedSide::Client ? 1 : 2;
            r.state = Ref::S::Failed;
            break;
        case A::SendCacheStatus:
            r.cacheSends++;
            r.cacheStatusSent = true;
            break;
        case A::EnterGame:
            r.spawnSeen = true;
            r.state = Ref::S::InGame;
            break;
        case A::Ignore:
            break;
        }
    }

    Phase PhaseOf(Ref::S s) {
        return s == Ref::S::Waiting  ? Phase::WaitingPlayStatus
               : s == Ref::S::InGame ? Phase::InGame
                                     : Phase::Other;
    }
}

int main() {
    for (int radius : {2, 4, 8, 16, 32, 64, 96, 128}) {
        CHECK(RequestedStreamingRadius(radius, true, false) == 2);
        CHECK(RequestedStreamingRadius(radius, true, true) == radius);
        CHECK(RequestedStreamingRadius(radius, false, false) == radius);
        CHECK(RequestedStreamingRadius(radius, false, true) == radius);
    }

    for (int x : {-3, -1, 0, 3})
        for (int z : {-3, -1, 0, 3}) {
            using Column = std::pair<int, int>;
            std::set<Column> ready{{x, z}};
            const auto hasColumn = [&](int cx, int cz) {
                return ready.contains({cx, cz});
            };
            const double blockX = x * 16.0, blockZ = z * 16.0;
            CHECK(TerrainFootprintReady(blockX + 8.0, blockZ + 8.0, 0.5, hasColumn));
            CHECK(!TerrainFootprintReady(blockX, blockZ, 0.5, hasColumn));
            ready.emplace(x - 1, z);
            ready.emplace(x, z - 1);
            CHECK(!TerrainFootprintReady(blockX, blockZ, 0.5, hasColumn));
            ready.emplace(x - 1, z - 1);
            CHECK(TerrainFootprintReady(blockX, blockZ, 0.5, hasColumn));
            CHECK(!TerrainFootprintReady(blockX + 8.0, blockZ + 8.0, 16, hasColumn));
        }

    const auto anyColumn = [](int, int) {
        return true;
    };
    CHECK(!TerrainFootprintReady(std::numeric_limits<double>::quiet_NaN(), 0, 0.5, anyColumn));
    CHECK(!TerrainFootprintReady(0, std::numeric_limits<double>::infinity(), 16, anyColumn));
    CHECK(!TerrainFootprintReady(1e20, 0, 0.5, anyColumn));

    // Swim StartGame used (0.5, 0.5), while its publisher sent (46,-6).
    std::set<std::pair<int, int>> spawnColumns;
    for (int x = 45; x <= 47; ++x)
        for (int z = -7; z <= -5; ++z)
            spawnColumns.emplace(x, z);
    auto spawnReady = [&](int x, int z) {
        return spawnColumns.contains({x, z});
    };
    CHECK(SelectSpawnTerrain(0.5, 0.5, true, true, 46, -6, 8, spawnReady) == SpawnTerrain::Publisher);
    CHECK(SelectSpawnTerrain(0.5, 0.5, true, false, 46, -6, 8, spawnReady) == SpawnTerrain::Wait);
    CHECK(SelectSpawnTerrain(741.0, -95.0, true, false, 46, -6, 8, spawnReady) == SpawnTerrain::Player);
    CHECK(SelectSpawnTerrain(700.0, -95.0, true, true, 46, -6, 8, spawnReady) == SpawnTerrain::Wait);
    spawnColumns.erase({45, -7});
    CHECK(SelectSpawnTerrain(0.5, 0.5, true, true, 46, -6, 8, spawnReady) == SpawnTerrain::Wait);
    CHECK(SelectSpawnTerrain(0.5, 0.5, false, true, 46, -6, 8, spawnReady) == SpawnTerrain::Wait);

    // A remote proxy can wait for the initial ACK before it starts streaming.
    CHECK(CanAcknowledgeSpawnBeforeTerrain(true, true, 0, 0));
    CHECK(!CanAcknowledgeSpawnBeforeTerrain(false, true, 0, 0));
    CHECK(!CanAcknowledgeSpawnBeforeTerrain(true, false, 0, 0));
    CHECK(!CanAcknowledgeSpawnBeforeTerrain(true, true, 1, 0));
    CHECK(!CanAcknowledgeSpawnBeforeTerrain(true, true, 0, 8));

    using ProtocolSource = LoginProtocolSelection::Source;
    const int latest = perlin::kBedrockProtocol;
    for (const int previous : {944, 2193, latest}) {
        for (const int placeholder : {0, 121, 943, latest + 1}) {
            const auto transferred = SelectLoginProtocol(latest, placeholder, previous, true);
            CHECK(transferred.protocol == previous);
            CHECK(transferred.source == ProtocolSource::Transfer);
            const auto fresh = SelectLoginProtocol(latest, placeholder, previous, false);
            CHECK(fresh.protocol == latest);
            CHECK(fresh.source == ProtocolSource::Transport);
        }
        for (const int supported : {944, 2193}) {
            const auto selected = SelectLoginProtocol(latest, supported, previous, true);
            CHECK(selected.protocol == supported);
            CHECK(selected.source == ProtocolSource::Advertisement);
        }
        const auto explicitLatest = SelectLoginProtocol(latest, latest, previous, true);
        CHECK(explicitLatest.protocol == latest);
        CHECK(explicitLatest.source == ProtocolSource::Transport);
        const auto overridden = SelectLoginProtocol(latest, 121, previous, true, 2193);
        CHECK(overridden.protocol == 2193);
        CHECK(overridden.source == ProtocolSource::Override);
    }
    for (const int invalidPrevious : {0, 121, 943, latest + 1}) {
        const auto selected = SelectLoginProtocol(latest, 121, invalidPrevious, true);
        CHECK(selected.protocol == latest);
        CHECK(selected.source == ProtocolSource::Transport);
    }

    // The real Hive log: an older entry proxy transfers to a destination
    // advertising a placeholder and rejecting the older wire protocol.
    CHECK(SelectLoginProtocol(latest, 121, 944, true).protocol == 944);
    perlin::NetherNetServerInfo hive;
    hive.protocol = 944;
    hive.advertisedProtocol = 121;
    const auto outdated = DecidePlayStatus(PlayStatusKind::FailedClient, 1, Phase::WaitingPlayStatus, false);
    const auto current = SelectLoginRetry(hive, 0, outdated.loginRejection, true);
    CHECK(current && current->retryCurrent);
    CHECK(!SelectLoginRetry(hive, 944, OutdatedSide::Client, true));
    CHECK(!SelectLoginRetry(hive, 0, OutdatedSide::None, true));
    auto retried = SelectLoginProtocol(latest, 121, 944, true, 0, true);
    CHECK(retried.protocol == latest && retried.source == ProtocolSource::CurrentRetry);

    // Empty GET /v1/join, then PlayStatus 2 instead of NetworkSettings.
    // Registration and the protocol used by RequestNetworkSettings/Login must agree.
    using namespace perlin::nethernet;
    CHECK(!ParseJoinAdvertisement("bad json"));
    const auto versioned = ParseJoinAdvertisement(R"({"protocol":2259,"version":"1.26.70"})");
    CHECK(versioned && versioned->protocol == 2259 && versioned->version == "1.26.70");
    const auto whitespace = ParseJoinAdvertisement(" \t\r\n");
    CHECK(whitespace && whitespace->protocol == 0 && whitespace->version.empty());
    const auto probe = ParseJoinAdvertisement("");
    CHECK(probe.has_value());
    auto empty = probe.value_or(perlin::NetherNetServerInfo{});
    CHECK(ApplyJoinProfile(empty, {}));
    CHECK(empty.advertisedProtocol == 0 && empty.advertisedVersion.empty());
    CHECK(!IsInformativeAdvertisement(empty.advertisedProtocol, empty.advertisedVersion));
    CHECK(empty.protocol == latest && empty.version == perlin::kBedrockVersion);
    CHECK(JoinRegistrationPath(empty, 42) == std::string("/v1/join?version=") + perlin::kBedrockVersion +
                                                 "&protocol=" + std::to_string(latest) + "&platform=1&id=42");
    CHECK(!SelectLoginRetry(empty, 0, OutdatedSide::Client, true));
    const auto rejected =
        DecidePlayStatus(PlayStatusKind::FailedSpawn, 2, Phase::WaitingNetworkSettings, false);
    CHECK(rejected.outdated == OutdatedSide::Server);
    const auto fallback = SelectLoginRetry(empty, 0, rejected.loginRejection, true);
    CHECK(fallback.has_value());
    if (fallback) {
        perlin::NetherNetServerInfo next;
        CHECK(ApplyJoinProfile(next, *fallback));
        CHECK(next.protocol == perlin::kPreviousBedrockProtocol &&
              next.version == perlin::kPreviousBedrockVersion);
        CHECK(next.advertisedProtocol == 0 && next.advertisedVersion.empty());
        CHECK(JoinRegistrationPath(next, 42) ==
              std::string("/v1/join?version=") + perlin::kPreviousBedrockVersion +
                  "&protocol=" + std::to_string(perlin::kPreviousBedrockProtocol) + "&platform=1&id=42");
        CHECK(!SelectLoginRetry(next, 0, rejected.loginRejection, true));
    }
    CHECK(!SelectLoginRetry(empty, latest, rejected.loginRejection, true));
    CHECK(!SelectLoginRetry(empty, 0, rejected.loginRejection, false));
    CHECK(!SelectLoginRetry(empty, 0, OutdatedSide::None, true));
    for (auto phase : {Phase::WaitingPlayStatus, Phase::Other, Phase::InGame})
        CHECK(DecidePlayStatus(PlayStatusKind::FailedSpawn, 2, phase, false).loginRejection ==
              OutdatedSide::None);
    CHECK(DecidePlayStatus(PlayStatusKind::FailedSpawn, 2, Phase::WaitingNetworkSettings, true)
              .loginRejection == OutdatedSide::None);
    CHECK(DecidePlayStatus(PlayStatusKind::Other, 4, Phase::WaitingNetworkSettings, false).loginRejection ==
          OutdatedSide::None);
    empty.advertisedVersion = perlin::kBedrockVersion;
    CHECK(!SelectLoginRetry(empty, 0, rejected.loginRejection, true));
    empty.advertisedVersion.clear();
    for (int advertised : {121, 2225, latest, latest + 1}) {
        empty.advertisedProtocol = advertised;
        CHECK(!SelectLoginRetry(empty, 0, rejected.loginRejection, true));
    }

    CHECK(!IsInformativeAdvertisement(121, "1.0"));
    CHECK(IsInformativeAdvertisement(944, "1.26.14.1"));
    CHECK(IsInformativeAdvertisement(latest, "1.26.60"));

    for (const uint16_t algorithm : {0, 1}) {
        for (const size_t size : {0, 1, 255, 256, 4096})
            CHECK(static_cast<uint8_t>(SelectBatchCompression(algorithm, 0, size)) == 0xFF);
        CHECK(static_cast<uint8_t>(SelectBatchCompression(algorithm, 256, 255)) == 0xFF);
        CHECK(static_cast<uint8_t>(SelectBatchCompression(algorithm, 256, 256)) == algorithm);
        CHECK(static_cast<uint8_t>(SelectBatchCompression(algorithm, 256, 257)) == algorithm);
        CHECK(static_cast<uint8_t>(SelectBatchCompression(algorithm, 1, 1)) == algorithm);
    }
    for (const uint16_t threshold : {0, 1, 256})
        CHECK(static_cast<uint8_t>(SelectBatchCompression(0xFFFF, threshold, 4096)) == 0xFF);

    const PlayStatusKind kinds[] = {PlayStatusKind::LoginSuccess, PlayStatusKind::FailedClient,
                                    PlayStatusKind::FailedSpawn, PlayStatusKind::PlayerSpawn,
                                    PlayStatusKind::Other};
    const Ref::S states[] = {Ref::S::Waiting, Ref::S::InGame, Ref::S::Other, Ref::S::Failed};
    for (PlayStatusKind k : kinds)
        for (Ref::S st : states)
            for (bool sent : {false, true})
                for (int code : {0, 3, 7}) {
                    Ref a = MakeRef(st, sent), b = MakeRef(st, sent);
                    ReferenceHandler(a, k, code);
                    Apply(b, DecidePlayStatus(k, code, PhaseOf(st), sent));
                    CHECK(a.state == b.state);
                    CHECK(a.cacheStatusSent == b.cacheStatusSent);
                    CHECK(a.spawnSeen == b.spawnSeen);
                    CHECK(a.lastError == b.lastError);
                    CHECK(a.outdated == b.outdated);
                    CHECK(a.cacheSends == b.cacheSends);
                }

    // Initial spawn, coalesced duplicate, and a second backend/world spawn
    // over the same established transport. The pending cycle stays pending.
    CHECK(BeginsSpawnCycle(false, false));
    CHECK(!BeginsSpawnCycle(true, false));
    CHECK(BeginsSpawnCycle(true, true));
    CHECK(BeginsSpawnCycle(false, true));

    CHECK(DescribeDisconnect(0, "") == "server disconnect, reason=0");
    CHECK(DescribeDisconnect(7, "bye") == "server disconnect, reason=7 message='bye'");
    CHECK(DescribeDisconnect(44, "").ends_with("--name)"));
    CHECK(DescribeDisconnect(44, "x").starts_with(
        "server disconnect, reason=44 message='x' (ServerIdConflict"));
    CHECK(DescribeDisconnect(35, "") ==
          DescribeDisconnect(8, "").replace(DescribeDisconnect(8, "").find("reason=8"), 8, "reason=35"));
    CHECK(DescribeDisconnect(8, "").ends_with(std::string("(version mismatch with Perlin's ") +
                                              perlin::kBedrockVersion + ")"));
    CHECK(DescribeDisconnect(46, "").ends_with("(the server wants an Xbox login: use --login)"));
    CHECK(DescribeDisconnect(45, "").find('(') == std::string::npos);

    if (failures) {
        std::fprintf(stderr, "session_policy_selftest FAILED (%d)\n", failures);
        return 1;
    }
    std::puts("session_policy_selftest passed");
    return 0;
}
