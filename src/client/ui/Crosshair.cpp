#include "client/ui/Crosshair.hpp"

#include "client/systems/resources/TextureLoader.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace perlin::ui {
    namespace {
        // Keep the Java cursor and attack sprites together, followed by the full Bedrock tile.
        constexpr int kBedrockRow = 40;
        constexpr int kAtlasHeight = kBedrockRow + kBedrockCrosshairSize;

        bool Usable(const Texture& source) {
            return source.width > 0 && source.height > 0 &&
                   source.pixels.size() >= size_t(source.width) * source.height * 4;
        }

        void PlaceSprite(Texture& atlas, int row, int width, int height, const Texture& source,
                         const std::string_view* mask) {
            const int scale = atlas.width / kAttackSize;
            const int cols = width * scale;
            const int rows = height * scale;
            const bool supplied = Usable(source);
            for (int y = 0; y < rows; ++y) {
                for (int x = 0; x < cols; ++x) {
                    const size_t dst = (size_t(row * scale + y) * atlas.width + x) * 4;
                    if (supplied) {
                        const int sx = int((x + 0.5) * source.width / cols);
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

    CursorLayers BedrockCursorLayers(float centerX, float centerY, float unit) {
        constexpr float half = kBedrockCrosshairSize / 2.f;
        const float size = kBedrockCrosshairSize * unit;
        CursorLayers result;
        result.quads[result.count++] = {std::trunc(centerX - half) * unit,
                                        std::trunc(centerY - half) * unit,
                                        size,
                                        size,
                                        1.f,
                                        float(kBedrockRow) / kAtlasHeight,
                                        1.f};
        return result;
    }

    Texture CursorAtlas(const Texture& cursor, const Texture& track, const Texture& fill,
                        const Texture& ready, const Texture& bedrock) {
        // Java's crosshair is a 9-pixel plus on a transparent 15x15 sprite.
        static constexpr std::string_view vanilla[] = {
            "...............", "...............", "...............", ".......#.......", ".......#.......",
            ".......#.......", ".......#.......", "...#########...", ".......#.......", ".......#.......",
            ".......#.......", ".......#.......", "...............", "...............", "...............",
        };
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

        const int width = std::max({cursor.width, track.width, fill.width, ready.width, bedrock.width});
        const int scale = std::clamp(std::max((cursor.width + 14) / 15, (width + 15) / 16), 1, 64);
        Texture atlas;
        atlas.width = kAttackSize * scale;
        atlas.height = kAtlasHeight * scale;
        atlas.pixels.resize(size_t(atlas.width) * atlas.height * 4);

        PlaceSprite(atlas, 0, 15, 15, cursor, vanilla);
        PlaceSprite(atlas, 16, 16, 4, track, outline);
        PlaceSprite(atlas, 20, 16, 4, fill, progress);
        PlaceSprite(atlas, 24, 16, 16, ready, marker);
        if (Usable(bedrock))
            PlaceSprite(atlas, kBedrockRow, 16, 16, bedrock, nullptr);
        else
            PlaceSprite(atlas, kBedrockRow, 15, 15, {}, vanilla);
        return atlas;
    }

    int AttackIndicator(float strength, bool slowAttack, bool livingTarget) {
        if (strength < 1.f)
            return std::clamp(static_cast<int>(strength * 17.f), 0, 16);

        return slowAttack && livingTarget ? kAttackReady : -1;
    }

    CursorLayers BuildCursorLayers(float x, float y, float w, float h, int attack, float attackX,
                                   float attackY) {
        CursorLayers result;
        result.quads[result.count++] = {x, y, w, h, 15.f / kAttackSize, 0.f, 15.f / kAtlasHeight};
        if (attack < 0)
            return result;

        const float attackW = w * kAttackSize / kCrosshairSize;
        const float attackH = h * kAttackSize / kCrosshairSize;
        if (attack == kAttackReady) {
            result.quads[result.count++] = {
                attackX, attackY, attackW, attackH, 1.f, 24.f / kAtlasHeight, 40.f / kAtlasHeight};
        } else {
            result.quads[result.count++] = {
                attackX, attackY, attackW, attackH / 4, 1.f, 16.f / kAtlasHeight, 20.f / kAtlasHeight};
            if (attack > 0) {
                const float fraction = std::min(attack, kAttackSize) / static_cast<float>(kAttackSize);
                result.quads[result.count++] = {attackX,
                                                attackY,
                                                attackW * fraction,
                                                attackH / 4,
                                                fraction,
                                                20.f / kAtlasHeight,
                                                24.f / kAtlasHeight};
            }
        }
        return result;
    }
}
