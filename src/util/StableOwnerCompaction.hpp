#pragma once
#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

namespace perlin {
    // Owners are stored densely; particle indices remain valid on append.
    // Repair indices only when owners actually disappear, preserving owner
    // and particle order. No hash table construction on the steady-state path.
    template <class Owner, class Particle, class Remove>
    void CompactParticleOwners(std::vector<Owner>& owners, std::vector<Particle>& particles,
                               std::vector<size_t>& remap, Remove remove) {
        const auto first = std::find_if(owners.begin(), owners.end(), remove);
        if (first == owners.end())
            return;
        const size_t start = static_cast<size_t>(first - owners.begin());
        const size_t missing = std::numeric_limits<size_t>::max();
        remap.resize(owners.size());
        size_t write = start;
        for (size_t i = start; i < owners.size(); ++i) {
            if (remove(owners[i])) {
                remap[i] = missing;
                continue;
            }
            remap[i] = write;
            if (write != i)
                owners[write] = std::move(owners[i]);
            ++write;
        }
        for (auto& p : particles) {
            if (p.emitter >= start)
                p.emitter = p.emitter < remap.size() ? remap[p.emitter] : missing;
        }
        owners.resize(write);
    }
}
