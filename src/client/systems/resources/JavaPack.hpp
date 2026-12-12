#pragma once
#include "client/systems/resources/TextureLoader.hpp"

#include <functional>
#include <string>
#include <vector>
#include <utility>

namespace perlin::javapack {
    struct Source {
        std::string path;
        float x0 = 0, y0 = 0, x1 = 1, y1 = 1;
        bool Whole() const {
            return x0 == 0 && y0 == 0 && x1 == 1 && y1 == 1;
        }
    };

    std::vector<Source> Sources(const std::string& bedrockPath);

    struct GrassLayers {
        bool baseIsJava = false;
        Texture overlay;
    };

    // The two Java textures are independent overrides. A native side supplies
    // its own tint mask, so lower-priority Java overlays cannot replace it.
    template <class IsJava, class LoadSide, class LoadOverlay>
    GrassLayers ResolveGrassLayers(size_t count, IsJava isJava, LoadSide loadSide, LoadOverlay loadOverlay) {
        GrassLayers result;
        bool baseFound = false;
        for (size_t i = 0; i < count; ++i) {
            const bool java = isJava(i);
            if (!baseFound && loadSide(i)) {
                baseFound = true;
                result.baseIsJava = java;
                if (!java)
                    break;
            }
            if (java && result.overlay.pixels.empty()) {
                Texture overlay;
                if (loadOverlay(i, overlay))
                    result.overlay = std::move(overlay);
            }
            if (baseFound && !result.overlay.pixels.empty())
                break;
        }
        return result;
    }

    using SheetLoader = std::function<bool(const std::string& path, Texture& out)>;

    bool Compose(const std::string& bedrockPath, const SheetLoader& load, Texture& out);

    bool Crop(const Texture& sheet, const Source& source, Texture& out);
}
