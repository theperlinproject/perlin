#include "client/ui/Crosshair.hpp"

#include "client/systems/resources/TextureLoader.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace perlin::ui {
    namespace {
        // Store the cursor, track, fill and ready marker in consecutive strips.
        constexpr int kAtlasHeight = 40;

        bool Usable(const Texture& source) {
            return source.width > 0 && source.height > 0 &&
                   source.pixels.size() >= size_t(source.width) * source.height * 4;
        }

        void PlaceSprite(Texture& atlas, int row, int height, const Texture& source,
                         const std::string_view* mask) {
            const int scale = atlas.width / kCrosshairSize;
            const int rows = height * scale;
            const bool supplied = Usable(source);
            for (int y = 0; y < rows; ++y) {
                for (int x = 0; x < atlas.width; ++x) {
                    const size_t dst = (size_t(row * scale + y) * atlas.width + x) * 4;
                    if (supplied) {
                        const int sx = int((x + 0.5) * source.width / atlas.width);
                        const int sy = int((y + 0.5) * source.height / rows);
                        const size_t src = (size_t(sy) * source.width + sx) * 4;
                        std::copy_n(source.pixels.data() + src, 4, atlas.pixels.data() + dst);
                    } else if (mask && mask[y / scale][x / scale] == '#') {
                        std::fill_n(atlas.pixels.data() + dst, 4, 255);
                    }
                }
            }
        }
    }

    Texture CursorAtlas(const Texture& cursor, const Texture& track, const Texture& fill,
                        const Texture& ready) {
        static constexpr std::string_view outline[] = {
            "...#............",
            ".##############.",
            "#..#...........#",
            ".##############.",
        };
        static constexpr std::string_view progress[] = {
            "................",
            "................",
            ".##.###########.",
            "................",
        };
        static constexpr std::string_view marker[] = {
            "................", ".............##.", "............###.", "...........###..",
            "..........###...", ".........###....", "........###.....", "...#...###......",
            "....#.###.......", ".....###........", ".....###........", "....##..#.......",
            "..###....#......", "..##............", "................", "................",
        };

        const int width = std::max({cursor.width, track.width, fill.width, ready.width});
        const int scale = std::clamp((width + 15) / 16, 1, 64);
        Texture atlas;
        atlas.width = kCrosshairSize * scale;
        atlas.height = kAtlasHeight * scale;
        atlas.pixels.resize(size_t(atlas.width) * atlas.height * 4);

        PlaceSprite(atlas, 0, 16, cursor, nullptr);
        PlaceSprite(atlas, 16, 4, track, outline);
        PlaceSprite(atlas, 20, 4, fill, progress);
        PlaceSprite(atlas, 24, 16, ready, marker);
        return atlas;
    }

    int AttackIndicator(float strength, bool slowAttack, bool livingTarget) {
        if (strength < 1.f)
            return std::clamp(static_cast<int>(strength * 17.f), 0, 16);

        return slowAttack && livingTarget ? kAttackReady : -1;
    }

    CursorLayers BuildCursorLayers(float x, float y, float w, float h, int attack) {
        CursorLayers result;
        result.quads[result.count++] = {x, y, w, h, 1.f, 16.f / kAtlasHeight, 0.f};
        if (attack < 0)
            return result;

        const float top = y + h * (17.f / 16.f);
        if (attack == kAttackReady) {
            result.quads[result.count++] = {x, top, w, h, 1.f, 24.f / kAtlasHeight, 1.f};
        } else {
            result.quads[result.count++] = {x, top, w, h / 4, 1.f, 16.f / kAtlasHeight, 20.f / kAtlasHeight};
            if (attack > 0) {
                const float fraction = std::min(attack, 16) / 16.f;
                result.quads[result.count++] = {
                    x, top, w * fraction, h / 4, fraction, 20.f / kAtlasHeight, 24.f / kAtlasHeight};
            }
        }
        return result;
    }
}
