#pragma once
#include <array>
#include <cstddef>
#include <utility>
#include <vector>

namespace perlin {
    // Single-owner scratch cache. Never retains more than MaxBytes of vector
    // capacity, and never allocates while returning a buffer from a destructor.
    template <class T, size_t MaxBytes, size_t MaxVectors = 64> class BoundedVectorPool {
    public:
        std::vector<T> Acquire() noexcept {
            if (!count)
                return {};
            std::vector<T> result;
            result.swap(slots[--count]);
            retained -= result.capacity() * sizeof(T);
            return result;
        }
        void Release(std::vector<T>&& value) noexcept {
            if (value.capacity() == 0 || value.capacity() > MaxBytes / sizeof(T) || count == MaxVectors)
                return;
            const size_t bytes = value.capacity() * sizeof(T);
            if (bytes > MaxBytes - retained)
                return;
            value.clear();
            slots[count++] = std::move(value);
            retained += bytes;
        }
        void Clear() noexcept {
            while (count)
                std::vector<T>().swap(slots[--count]);
            retained = 0;
        }
        size_t RetainedBytes() const noexcept {
            return retained;
        }

    private:
        std::array<std::vector<T>, MaxVectors> slots;
        size_t count = 0, retained = 0;
    };
}
