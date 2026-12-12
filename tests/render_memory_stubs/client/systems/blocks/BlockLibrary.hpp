#pragma once
namespace perlin {
    struct BlockLibrary {
        static constexpr int kAtlasTiles = 128;
        static int TilePx() {
            return 16;
        }
    };
}
