#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace perlin::gpu::ui_texture {
    constexpr uint32_t MaxMips(uint32_t w, uint32_t h) {
        return std::bit_width(std::max(w, h));
    }
    constexpr uint32_t MipExtent(uint32_t n, uint32_t level) {
        return level < 32 ? std::max(1u, n >> level) : 1;
    }
    constexpr bool ValidUpdate(uint32_t width, uint32_t height, int x, int y, int w, int h, int rowBytes) {
        if (x < 0 || y < 0 || w <= 0 || h <= 0 || rowBytes < 0)
            return false;
        const auto left = static_cast<uint32_t>(x), top = static_cast<uint32_t>(y);
        const uint64_t row = uint64_t{static_cast<uint32_t>(w)} * 4;
        return left <= width && top <= height && static_cast<uint32_t>(w) <= width - left &&
               static_cast<uint32_t>(h) <= height - top && row <= UINT32_MAX &&
               (!rowBytes || static_cast<uint64_t>(rowBytes) >= row);
    }
    constexpr bool ValidBinding(uint32_t id, bool available) {
        return id == 0 || available;
    }
    // Packed RGBA8 mip snapshots. Zero indicates an invalid or overflowing description.
    constexpr size_t PackedBytes(uint32_t w, uint32_t h, uint32_t levels) {
        if (!w || !h || !levels || levels > MaxMips(w, h))
            return 0;
        size_t total = 0;
        for (uint32_t l = 0; l < levels; ++l) {
            const uint64_t pixels = uint64_t{MipExtent(w, l)} * MipExtent(h, l);
            if (pixels > (std::numeric_limits<size_t>::max() - total) / 4)
                return 0;
            total += static_cast<size_t>(pixels) * 4;
        }
        return total;
    }
}
