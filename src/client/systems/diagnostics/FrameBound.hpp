#pragma once
#include <algorithm>

namespace perlin::diagnostics {
    // Milliseconds of one frame. A part that could not be measured is negative.
    struct FrameCost {
        double frame = 0, cpu = 0, gpu = -1;
        double driver = -1;  // the thread that feeds the graphics driver, where there is one
        double shortest = 0; // what a frame limit or VSync allows, 0 without them
    };

    // What the frame rate depends on, for perlin.log.
    constexpr const char* FrameBound(const FrameCost& cost) {
        if (cost.shortest > 0 && cost.frame < cost.shortest * 1.15)
            return "fps limit";
        if (cost.gpu < 0 && cost.driver < 0)
            return "unknown";
        const double most = std::max({cost.cpu, cost.gpu, cost.driver});
        // Most of the frame is spent in nothing that was measured.
        if (cost.gpu < 0 && most < cost.frame * 0.6)
            return "unknown";
        return cost.gpu >= most * 0.9 ? "gpu" : cost.driver >= most * 0.9 ? "driver" : "cpu";
    }
}
