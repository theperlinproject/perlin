#include "client/systems/config/Options.hpp"

namespace perlin {
    void Options::ApplyLowMemoryAndroidDefaults() {
        // Migrate the old mobile defaults once. After saving, a user can restore
        // any of them, including the old defaults, without fighting auto-tuning.
        if (mobileTune >= 6)
            return;
        mobileTune = 6;
        if (renderDistance == 8)
            renderDistance = 4;
        if (!shaderPack.empty())
            return;
        if (renderResolution == 100 && !upscalerUserSelected)
            renderResolution = 50;
        fancyGraphics = false;
        clouds = false;
        if (shadowQuality == 1)
            shadowQuality = 0;
    }
}
