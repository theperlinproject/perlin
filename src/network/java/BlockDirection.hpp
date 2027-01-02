#pragma once

namespace perlin::java::block_direction {
    // Protocol face IDs, Java horizontal metadata and blockstate property
    // indices have distinct orders. Keep conversions at the wire boundary.
    inline constexpr const char* faces[] = {"down", "up", "north", "south", "west", "east"};
    inline constexpr int horizontal[] = {3, 4, 2, 5};
    inline constexpr const char* Cardinal(int meta) {
        return faces[horizontal[meta & 3]];
    }
    constexpr int ReversedSide(int face) {
        return face >= 2 && face <= 5 ? face ^ 1 : face;
    }
}
