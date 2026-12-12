#include "util/TaskGroup.hpp"
#include "util/ThreadPool.hpp"

#include <chrono>
#include <future>
#include <semaphore>
#include <stdexcept>

int main() {
    using namespace std::chrono_literals;
    int checks = 0, failures = 0;
    const auto check = [&](bool ok, const char* what) {
        ++checks;
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAIL: %s\n", what);
        }
    };
    {
        perlin::ThreadPool pool(2, false, "test", false, 4);
        std::counting_semaphore<2> entered(0), release(0);
        for (int i = 0; i < 2; ++i)
            pool.Submit([&] {
                entered.release();
                release.acquire();
            });
        entered.acquire();
        entered.acquire();
        std::atomic<int> sum{0};
        auto caller = std::async(std::launch::async, [&] {
            pool.ParallelFor(10000, [&](size_t) {
                ++sum;
            });
        });
        // Unrelated running jobs must not hold a completed frame hostage.
        const bool ready = caller.wait_for(2s) == std::future_status::ready;
        check(ready, "caller finishes while all helpers are queued");
        if (ready)
            check(sum == 10000, "each range executes once");
        std::function<void()> extra = [&] {
            ++sum;
        };
        if (ready) {
            while (pool.Available())
                check(pool.TrySubmit(extra =
                                         [&] {
                                             ++sum;
                                         }),
                      "accept until capacity");
            check(!pool.TrySubmit(extra =
                                      [&] {
                                          ++sum;
                                      }) &&
                      bool(extra),
                  "full queue does not move rejected job");
        }
        release.release(2);
        caller.get();
        pool.WaitIdle();
        check(pool.Pending() == 0, "drain complete");
        bool thrown = false;
        try {
            pool.ParallelFor(128, [](size_t) {
                throw std::runtime_error("test");
            });
        } catch (const std::runtime_error&) {
            thrown = true;
        }
        check(thrown, "parallel exception propagates");
        pool.Stop();
        check(!pool.Submit([] {}), "stopped pool refuses submission");
    }
    {
        perlin::ThreadPool pool(0);
        int value = 0;
        check(pool.Submit([&] {
            pool.Submit([&] {
                ++value;
            });
        }),
              "zero-worker nested job");
        pool.WaitIdle();
        check(value == 1, "inline nested job executed");
    }
    {
        perlin::TaskGroup group(2);
        std::atomic<int> ran{0}, stopped{0};
        std::counting_semaphore<2> entered(0);
        for (int i = 0; i < 2; ++i)
            group.Run([&](perlin::StopToken token) {
                entered.release();
                while (!token.stop_requested())
                    std::this_thread::yield();
                ++stopped;
            });
        entered.acquire();
        entered.acquire();
        for (int i = 0; i < 100; ++i)
            check(group.Run([&ran, owned = std::make_unique<int>(1)] {
                ran += *owned;
            }),
                  "accept move-only task");
        check(group.WorkerCount() == 2 && group.Active() == 102, "bounded reusable I/O workers");
        group.Run([] {
            throw std::runtime_error("test");
        });
        group.Shutdown();
        check(ran == 100 && stopped == 2, "cancel and drain accepted I/O jobs");
        check(group.Failures() == 1, "I/O failure observed");
        check(!group.Run([] {}), "closed group rejects jobs");
    }
    std::printf("threading_selftest: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
