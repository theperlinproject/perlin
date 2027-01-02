#include "client/platform/sdl/SdlAppPlatform.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/input/Input.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <vector>

namespace {
    constexpr std::string_view kArrow[] = {"X...........", "XX..........", "XWX.........", "XWWX........",
                                           "XWWWX.......", "XWWWWX......", "XWWWWWX.....", "XWWWWWWX....",
                                           "XWWWWWWWX...", "XWWWWWWWWX..", "XWWWWWWWWWX.", "XWWWWWWXXXXX",
                                           "XWWWXWWX....", "XWWX.XWWX...", "XWX..XWWX...", "XX....XWWX..",
                                           "X.....XWWX..", ".......XWWX.", "........XX.."};
    constexpr int kArrowWidth = kArrow[0].size();
    constexpr int kArrowHeight = std::size(kArrow);
    static_assert(std::ranges::all_of(kArrow, [](auto row) {
        return row.size() == kArrowWidth;
    }));

    std::vector<uint8_t> PointerPixels() {
        constexpr int channels = 4;
        std::vector<uint8_t> pixels(kArrowWidth * kArrowHeight * channels, 0);
        for (int y = 0; y < kArrowHeight; ++y) {
            for (int x = 0; x < kArrowWidth; ++x) {
                uint8_t* pixel = &pixels[static_cast<size_t>(y * kArrowWidth + x) * channels];
                const char symbol = kArrow[y][x];
                pixel[0] = pixel[1] = pixel[2] = symbol == 'W' ? 255 : 0;
                pixel[3] = symbol == '.' ? 0 : 255;
            }
        }
        return pixels;
    }
}

void AppPlatform_SDL::DrawPointerOverlay(perlin::RenderContext& renderer) {
    if (!pointerShown || !game || !game->GetInput().TextMode() || game->GetInput().HidesPadCursor())
        return;
    if (!pointerTexture) {
        const auto pixels = PointerPixels();
        pointerTexture = renderer.UiCreateTexture(kArrowWidth, kArrowHeight, pixels.data(), false);
    }

    constexpr float referenceHeight = 360.0f;
    const float scale =
        std::max(1.0f, std::round(static_cast<float>(FramebufferExtent().height) / referenceHeight));
    const float left = pointerX, top = pointerY;
    const float right = left + kArrowWidth * scale, bottom = top + kArrowHeight * scale;
    const perlin::UiVertex vertices[] = {{left, top, 0.0f, 0xFFFFFFFFu, 0.0f, 0.0f},
                                         {right, top, 0.0f, 0xFFFFFFFFu, 1.0f, 0.0f},
                                         {right, bottom, 0.0f, 0xFFFFFFFFu, 1.0f, 1.0f},
                                         {left, bottom, 0.0f, 0xFFFFFFFFu, 0.0f, 1.0f}};
    const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    if (const uint32_t mesh =
            renderer.UiCreateFrameMesh(vertices, std::size(vertices), indices, std::size(indices))) {
        perlin::UiDraw draw;
        draw.mesh = mesh;
        draw.texture = pointerTexture;
        draw.premultiplied = true;
        draw.wholeScreen = true;
        renderer.UiSubmit(perlin::UiLayer::Top, draw);
        renderer.UiDestroyMesh(mesh);
    }
}

void AppPlatform_SDL::DrawTouchOverlay(perlin::RenderContext& renderer) {
    if ((!touchMode && !touch.Editing()) || !game)
        return;
    const auto pixels = FramebufferExtent();
    touch.SetViewport(pixels.width, pixels.height);
    touch.Draw(renderer, touch.Gameplay(game->GetInput()));
}
