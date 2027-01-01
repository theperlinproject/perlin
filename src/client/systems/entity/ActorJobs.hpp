#pragma once

#include "util/ThreadPool.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace perlin::entity {
    inline constexpr size_t kPosesPerHelper = 4;
    // Waking a helper takes a few microseconds. This much work makes it worth it.
    inline constexpr float kHelperMicroseconds = 40.0f;

    inline size_t PoseHelpers(size_t count, float microseconds) {
        if (count < 2)
            return 0;
        const size_t byCost =
            microseconds > 0.0f ? static_cast<size_t>(microseconds / kHelperMicroseconds) : 0;
        return std::min(count - 1, std::max(count / kPosesPerHelper, byCost));
    }

    // Each index owns a distinct view. Advancing it decides whether this frame needs
    // new layers. Leave draws and non-independent actors in their original order.
    // `cost` tells how many microseconds the last pose of an actor took. A mob with animations of a
    // server pack can take as long as a dozen players.
    template <class Advance, class Build, class Cost>
    void RunActorJobs(ThreadPool& workers, std::vector<size_t>& jobs, Advance advance, Build build,
                      Cost cost) {
        // Tracking a crowd (including cape physics) is itself worth sharing. Keep
        // it in the same dispatch as the poses, without a second worker barrier.
        constexpr size_t parallelTracking = 32;
        if (jobs.size() >= parallelTracking) {
            workers.ParallelFor(
                jobs.size(),
                [&](size_t i) {
                    if (advance(jobs[i]))
                        build(jobs[i]);
                },
                jobs.size() / kPosesPerHelper);
            return;
        }

        // In small scenes a handful of visible rigs can be surrounded by items,
        // cached poses or culled actors. Only wake helpers for actual builds.
        std::erase_if(jobs, [&](size_t i) {
            return !advance(i);
        });
        float microseconds = 0.0f;
        for (size_t i : jobs)
            microseconds += cost(i);
        const size_t helpers = PoseHelpers(jobs.size(), microseconds);
        if (helpers == 0) {
            for (size_t i : jobs)
                build(i);
            return;
        }
        workers.ParallelFor(
            jobs.size(),
            [&](size_t i) {
                build(jobs[i]);
            },
            helpers);
    }

    template <class Advance, class Build>
    void RunActorJobs(ThreadPool& workers, std::vector<size_t>& jobs, Advance advance, Build build) {
        RunActorJobs(workers, jobs, advance, build, [](size_t) {
            return 0.0f;
        });
    }
}
