#include "client/systems/player/HeldDestroy.hpp"

#include <cstdio>
#include <vector>

int main() {
    using perlin::helddestroy::HeldDestroy;
    using perlin::helddestroy::Target;
    int failures = 0;
    const auto check = [&](bool passed, const char* message) {
        if (!passed) {
            std::fprintf(stderr, "%s\n", message);
            ++failures;
        }
    };
    const auto target = [](int x, int face = 1) {
        return Target{{x, 64, 0}, face};
    };
    std::vector<int> destroyed;
    const auto breakBlock = [&](Target block) {
        destroyed.push_back(block.cell.x);
        return true;
    };

    HeldDestroy hold;
    hold.BrokeOnPress(10, 0.0);
    hold.Sample(target(1), 0.0, false);
    for (uint64_t tick = 11; tick < 15; ++tick)
        check(!hold.Tick(tick, breakBlock), "stationary repeat must wait five ticks");
    check(hold.Tick(15, breakBlock) && destroyed == std::vector{1},
          "stationary repeat breaks after 250 ms, even without another aim sample");
    check(!hold.Tick(20, breakBlock), "consumed aim must not be used again");

    hold.Reset();
    destroyed.clear();
    hold.BrokeOnPress(20, 2.0);
    hold.Sample(target(2), 2.75, true);
    check(!hold.Tick(30, breakBlock), "the timer cannot grant an early repeat during movement");
    hold.Sample(target(2), 3.25, true);
    hold.Sample(target(2, 4), 3.5, true);
    hold.Sample(target(3), 4.25, true);
    check(hold.Tick(31, breakBlock) && destroyed == std::vector{2, 3},
          "a tick consumes distinct render targets and carries fractional distance");
    hold.Sample(target(4), 5.0, true);
    check(hold.Tick(32, breakBlock) && destroyed == std::vector{2, 3, 4},
          "moving repeats can break on the next tick at exactly one block");

    hold.Sample(target(5), 6.0, true);
    hold.Sample(std::nullopt, 6.25, true);
    check(hold.Tick(33, breakBlock) && destroyed.back() == 5,
          "aiming into air does not discard an earlier hit in the same tick");
    hold.Sample(target(6), 7.0, true);
    hold.Reset();
    check(!hold.Tick(34, breakBlock), "reset discards buffered hits and the previous hold");
    hold.Sample(target(7), 7.25, true);
    check(hold.Tick(35, breakBlock) && destroyed.back() == 7,
          "a new hold that started in air can break its first acquired target");

    hold.Sample(target(8), 8.25, true);
    hold.Sample(target(9), 8.5, true);
    const auto rejectFirst = [&](Target block) {
        return block.cell.x != 8 && breakBlock(block);
    };
    check(hold.Tick(36, rejectFirst) && destroyed.back() == 9,
          "a stale or vetoed hit does not consume movement credit");
    hold.Sample(target(10), 8.5, false);
    check(!hold.Tick(40, breakBlock) && hold.Tick(41, breakBlock) && destroyed.back() == 10,
          "stopping after a moving break returns to the five-tick delay");

    hold.Sample(target(11), 10.5, true);
    hold.Sample(target(11, 4), 11.5, true);
    int attempts = 0;
    check(hold.Tick(42,
                    [&](Target block) {
                        ++attempts;
                        return block.face == 4;
                    }) &&
              attempts == 1,
          "the latest face is used when render hits on the same block are merged");

    return failures != 0;
}
