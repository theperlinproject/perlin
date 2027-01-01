#pragma once

namespace perlin::platform {
    // Leave room for appends without allocating hundreds of unused high-resolution layers.
    // 12 MiB of RGBA8 base levels plus their mip chains costs at most 16 MiB per page.
    constexpr int LimitAtlasReserve(int tiles, int layers, int tilePx) {
        if (tilePx <= 0 || layers <= tiles)
            return layers;
        const int spare = (12 << 20) / 4 / tilePx / tilePx;
        return layers - tiles > spare ? tiles + spare : layers;
    }

    constexpr double CustomBlockBudgetMs(bool loading) {
        // Leave time for sheet extraction, atlas uploads and drawing on every platform. Nobody plays behind
        // the loading screen, so there the picture may move less.
        return loading ? 40.0 : 2.0;
    }

    constexpr int AtlasBatchEnd(int uploaded, int tiles, int tilePx) {
        if (uploaded >= tiles || tilePx <= 0)
            return tiles;
        // Bound both the number of GPU writes and the input pixels per frame.
        const int bySize = 65536 / tilePx / tilePx;
        const int batch = bySize < 1 ? 1 : bySize > 64 ? 64 : bySize;
        return tiles - uploaded <= batch ? tiles : uploaded + batch;
    }

    // Limit changes to sustained load. Each transition reallocates the world targets.
    class AndroidFrameBudget {
    public:
        static constexpr bool Available(int scale, bool userUpscaler, bool shaderPack) {
            return (scale == 100 || scale == 50) && !userUpscaler && !shaderPack;
        }

        int Update(bool active, float seconds, int cap, int scale = 50, int thermal = -1, int threshold = 0,
                   int thermalFps = 30) {
            if (!active || scale != ceiling) {
                *this = {};
                ceiling = scale;
                if (!active)
                    return scale;
            }
            // RAM size says little about fill rate. Start at the configured resolution
            // and only use the sub-50% steps for the existing 50% mobile profile.
            constexpr int levels[] = {100, 85, 70, 60, 50, 40, 33};
            const int start = scale == 100 ? 0 : 4;
            const int limit = scale == 100 ? 4 : 2;
            // Ignore resume gaps and isolated loading stalls.
            if (!(seconds > 0 && seconds <= 0.25f)) {
                ResetWindow();
                return levels[start + step];
            }
            const bool hot = threshold > 0 && thermal >= threshold;
            const int request = hot && thermalFps >= 15 && thermalFps <= 120 ? thermalFps : 30;
            const int fps = cap > 0 && cap < request ? cap : request;
            if (fps != previousFps) {
                ResetWindow();
                fastWindows = 0;
                previousFps = fps;
            }
            const float target = 1.0f / fps;
            elapsed += seconds;
            ++frames;
            if (seconds > target * 1.15f)
                ++slow;
            if (seconds < target * 0.75f)
                ++fast;
            if (elapsed >= 1.5f && frames >= 8) {
                // Android reports severity, not degrees. Reduce one step at a time.
                // Temperature alone can request at most two steps. Recover through
                // the same three fast windows as an ordinary overload.
                const int heatSteps = threshold <= 0 || thermal < threshold ? 0 : thermal >= 3 ? 2 : 1;
                if (step < heatSteps || slow * 3 >= frames * 2) {
                    if (step < limit)
                        ++step;
                    fastWindows = 0;
                } else if (step > heatSteps && fast * 5 >= frames * 4) {
                    if (++fastWindows >= 3) {
                        --step;
                        fastWindows = 0;
                    }
                } else {
                    fastWindows = 0;
                }
                ResetWindow();
            }
            return levels[start + step];
        }

    private:
        void ResetWindow() {
            elapsed = 0;
            frames = slow = fast = 0;
        }
        int ceiling = 50, step = 0, previousFps = 0;
        int frames = 0, slow = 0, fast = 0, fastWindows = 0;
        float elapsed = 0;
    };
}
