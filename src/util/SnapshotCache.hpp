#pragma once
#include <memory>
#include <utility>

namespace perlin {
    // Accessed under the owner's existing mutex. Old readers retain their
    // immutable snapshot, even if a newer packet invalidates the cache.
    template <class T> class SnapshotCache {
    public:
        template <class Build> std::shared_ptr<const T> Get(Build&& build) const {
            if (!value)
                value = std::make_shared<const T>(std::forward<Build>(build)());
            return value;
        }
        void Invalidate() {
            value.reset();
        }

    private:
        mutable std::shared_ptr<const T> value;
    };
}
