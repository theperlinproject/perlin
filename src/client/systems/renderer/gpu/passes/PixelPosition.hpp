#pragma once
#include <glm/glm.hpp>
#include <cstdint>

namespace perlin::gpu {
    // Takes a pixel and its depth back to the place that `clip` put there. Divide the result by w.
    inline glm::mat4 RelativeFromPixel(const glm::mat4& clip, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
        const double sx = 2.0 / (w ? w : 1), sy = -2.0 / (h ? h : 1);
        glm::dmat4 ndcFromPixel(1.0);
        ndcFromPixel[0][0] = sx;
        ndcFromPixel[1][1] = sy;
        ndcFromPixel[3][0] = -1.0 - sx * x;
        ndcFromPixel[3][1] = 1.0 - sy * y;
        return glm::mat4(glm::inverse(glm::dmat4(clip)) * ndcFromPixel);
    }
}
