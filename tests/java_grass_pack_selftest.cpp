#include "client/systems/resources/JavaPack.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <string_view>

using namespace perlin;

namespace {
    int failures = 0;
    void Check(bool ok, std::string_view message) {
        if (!ok) {
            std::cerr << message << '\n';
            ++failures;
        }
    }

    bool HasSource(std::string_view request, std::string_view path) {
        return std::ranges::any_of(javapack::Sources(std::string(request)), [&](const auto& source) {
            return source.path == path && source.Whole();
        });
    }

    struct Layer {
        bool java, base;
        int overlay; // -1: absent; 0: fully transparent; otherwise opaque marker
    };

    javapack::GrassLayers Resolve(std::initializer_list<Layer> layers) {
        const auto* data = layers.begin();
        return javapack::ResolveGrassLayers(
            layers.size(),
            [&](size_t i) {
                return data[i].java;
            },
            [&](size_t i) {
                return data[i].base;
            },
            [&](size_t i, Texture& out) {
                if (data[i].overlay < 0)
                    return false;
                out = {1,
                       1,
                       {static_cast<unsigned char>(data[i].overlay), 17, 29,
                        static_cast<unsigned char>(data[i].overlay ? 255 : 0)}};
                return true;
            });
    }
}

int main() {
    for (const auto& [request, legacy, modern] :
         {std::array{"textures/blocks/grass_side.png", "textures/blocks/grass_side.png",
                     "textures/block/grass_block_side.png"},
          std::array{"textures/blocks/grass_side_overlay.png", "textures/blocks/grass_side_overlay.png",
                     "textures/block/grass_block_side_overlay.png"},
          std::array{"textures/blocks/grass_block_side_overlay.png", "textures/blocks/grass_side_overlay.png",
                     "textures/block/grass_block_side_overlay.png"},
          std::array{"textures/blocks/grass_block_side.png", "textures/blocks/grass_side.png",
                     "textures/block/grass_block_side.png"}}) {
        Check(HasSource(request, legacy), "missing legacy grass texture alias");
        Check(HasSource(request, modern), "missing modern grass texture alias");
    }
    auto result = Resolve({{true, true, 63}});
    Check(result.baseIsJava && result.overlay.pixels == std::vector<unsigned char>{63, 17, 29, 255},
          "Java base and overlay were not both selected");
    result = Resolve({{true, true, -1}, {true, false, 91}});
    Check(result.baseIsJava && !result.overlay.pixels.empty() && result.overlay.pixels[0] == 91,
          "base-only pack failed to inherit a lower Java overlay");
    result = Resolve({{true, false, 55}, {true, true, 91}});
    Check(result.baseIsJava && !result.overlay.pixels.empty() && result.overlay.pixels[0] == 55,
          "overlay-only pack failed to inherit a lower Java base");
    result = Resolve({{false, true, -1}, {true, true, 91}});
    Check(!result.baseIsJava && result.overlay.pixels.empty(), "native base did not block lower Java art");
    result = Resolve({{true, false, 55}, {false, true, -1}, {true, true, 91}});
    Check(!result.baseIsJava && !result.overlay.pixels.empty() && result.overlay.pixels[0] == 55,
          "higher Java overlay failed to inherit a native base");
    result = Resolve({{true, true, 0}, {true, true, 91}});
    Check(result.baseIsJava && result.overlay.pixels == std::vector<unsigned char>{0, 17, 29, 0},
          "explicitly transparent Java overlay incorrectly inherited a lower overlay");
    result = Resolve({{true, true, -1}});
    Check(result.baseIsJava && result.overlay.pixels.empty(),
          "base-only pack did not request a vanilla fallback");
    result = Resolve({{true, false, 75}});
    Check(!result.baseIsJava && !result.overlay.pixels.empty() && result.overlay.pixels[0] == 75,
          "overlay-only pack did not request a vanilla base fallback");
    result = Resolve({{true, false, -1}, {false, false, -1}});
    Check(!result.baseIsJava && result.overlay.pixels.empty(),
          "unrelated packs changed grass side resolution");
    std::cout << "Java grass texture layer checks: " << (failures ? "FAILED" : "passed") << '\n';
    return failures ? 1 : 0;
}
