#include "client/systems/replay/ReplayTickClock.hpp"
#include "client/systems/replay/ReplayPose.hpp"
#include "util/SimClock.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace perlin::replay;
#define CHECK(...)                                                                                           \
    do {                                                                                                     \
        if (!(__VA_ARGS__)) {                                                                                \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #__VA_ARGS__);                              \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (0)
int main() {
    auto run = [](double frameMs) {
        ReplayTickClock clock;
        clock.Reset(0);
        double now = 0;
        unsigned packetCount = 0;
        std::vector<unsigned> observed;
        const std::vector<double> packets{0, 1, 49, 50, 51, 95, 100, 149, 150, 201, 202, 499, 500, 999, 1000};
        size_t next = 0;
        auto advance = [&](double at) {
            clock.AdvanceTo(
                at,
                [&](double d) {
                    now += d;
                },
                [&] {
                    CHECK(std::abs(now - 50.0 * (observed.size() + 1)) < 1e-7);
                    observed.push_back(packetCount);
                });
        };
        for (double target = frameMs;; target += frameMs) {
            target = std::min(target, 1000.0);
            while (next < packets.size() && packets[next] <= target) {
                advance(packets[next++]);
                ++packetCount;
            }
            advance(target);
            advance(target); // paused/repeated frames
            if (target == 1000.0)
                break;
        }
        CHECK(observed.size() == 20 && packetCount == packets.size());
        CHECK(clock.Partial() == 0.0);
        return observed;
    };
    auto reference = run(1000.0 / 30);
    CHECK(reference == run(1000.0 / 60));
    CHECK(reference == run(1000.0 / 240));
    CHECK(reference == run(167));
    CHECK(reference == run(1000));
    ReplayTickClock clock;
    clock.Reset(1025);
    CHECK(clock.Partial() == 0.5);
    Pose a{0, 64, 0, 179, 10, true}, b{4, 66, 0, -179, 20, true};
    for (int i = 0; i <= 12; ++i) {
        auto p = InterpolateReplayPose(a, 0, b, 50, 50.0 * i / 12);
        CHECK(std::abs(p.x - 4.0 * i / 12) < 1e-5);
        CHECK(std::abs(p.yaw - (179.0 + 2.0 * i / 12)) < 1e-4);
    }
    CHECK(InterpolateReplayPose(a, 0, b, 601, 300).x == a.x);
    b.x = 100;
    CHECK(InterpolateReplayPose(a, 0, b, 50, 25).x == a.x);
    perlin::SimClock::EnterVirtual();
    auto start = perlin::SimClock::Now();
    perlin::SimClock::Advance(50);
    CHECK(std::chrono::duration_cast<std::chrono::milliseconds>(perlin::SimClock::Now() - start).count() ==
          50);
    perlin::SimClock::ExitVirtual();
    std::puts(
        "replay tick clock: 30/60/240 FPS, irregular frames, pause, seek phase and pose interpolation passed");
}
