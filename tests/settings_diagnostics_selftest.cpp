#include "client/systems/config/RenderResolution.hpp"
#include "client/systems/diagnostics/LogSnapshot.hpp"
#include "client/systems/hand/JumpTilt.hpp"
#include "client/platform/sdl/CursorCapturePolicy.hpp"
#include "client/systems/renderer/gpu/UiTexturePolicy.hpp"
#include "util/AndroidDataPath.hpp"
#include "client/ui/Scrollbar.hpp"
#include <chrono>
#include <climits>
#include <cstdio>
#include <limits>

int main() {
    using namespace perlin;
    int checks = 0, failures = 0;
#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        ++checks;                                                                                            \
        if (!(expr)) {                                                                                       \
            ++failures;                                                                                      \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr);                                          \
        }                                                                                                    \
    } while (false)
    for (int i = 25; i <= 100; ++i) {
        CHECK(resolution::FromSlider(resolution::ToSlider(i)) == i);
        const auto mode = resolution::Select(i, false, "off", 100);
        CHECK(mode.scale == i / 100.0f && mode.upscaler == (i < 100 ? 4 : 0) && mode.sharpness == 0);
        for (auto method : {"bilinear", "bicubic", "fsr1", "temporal"}) {
            auto dyn = resolution::Select(i, true, method, 40, .5f);
            CHECK(dyn.scale == std::min(i / 100.0f, .5f) && dyn.sharpness == .4f && dyn.upscaler > 0);
            auto ex = resolution::Select(i, true, method, 40, .5f, true);
            CHECK(ex.scale == 1 && ex.upscaler == 0 && ex.sharpness == 0);
        }
    }
    CHECK(resolution::FromStored(-1, 70, true) == 70);
    CHECK(resolution::FromStored(-1, 70, false) == 100);
    CHECK(resolution::FromStored(60, 70, false) == 60);
    CHECK(resolution::FromSlider(-1) == 25 && resolution::FromSlider(2) == 100);
    CHECK(resolution::FromSlider(std::numeric_limits<float>::quiet_NaN()) == 100);
    const auto up = jump_tilt::Tick(0, false, .42), down = jump_tilt::Tick(0, false, -.4);
    CHECK(up < 0 && down > 0);
    CHECK(jump_tilt::Angle(false, up, down, .5f) == 0);
    CHECK(jump_tilt::Angle(true, up, down, 0) == up);
    CHECK(std::abs(jump_tilt::Angle(true, up, down, 1) - down) < .00001f);
    float landed = down;
    for (int i = 0; i < 20; ++i)
        landed = jump_tilt::Tick(landed, true, 0);
    CHECK(std::abs(landed) < .00001f);
    for (int bits = 0; bits < 16; ++bits) {
        bool requested = bits & 1, focus = bits & 2, touch = bits & 4, free = bits & 8;
        CHECK(platform::RestoreAfterText(requested, focus, touch, free) == (bits == 3));
    }
    for (int bits = 0; bits < 128; ++bits) {
        CHECK(platform::WantsNativeCapture(bits & 1, bits & 2, bits & 4, bits & 8, bits & 16, bits & 32,
                                           bits & 64) == (bits == 3));
    }
    namespace tex = gpu::ui_texture;
    CHECK(tex::ValidBinding(0, false) && !tex::ValidBinding(7, false) && tex::ValidBinding(7, true));
    CHECK(tex::ValidUpdate(16, 16, 0, 0, 16, 16, 0));
    CHECK(tex::ValidUpdate(16, 16, 15, 15, 1, 1, 4));
    CHECK(!tex::ValidUpdate(16, 16, 15, 15, 2, 1, 8));
    CHECK(!tex::ValidUpdate(UINT32_MAX, 16, INT_MAX, 0, INT_MAX, 1, 0));
    CHECK(!tex::ValidUpdate(16, 16, 0, 0, 4, 4, 15));
    CHECK(!tex::ValidUpdate(16, 16, 0, 0, 4, 4, -1));
    CHECK(!tex::ValidUpdate(16, 16, -1, 0, 1, 1, 4));
    CHECK(tex::MaxMips(256, 256) == 9 && tex::PackedBytes(4, 4, 3) == 84);
    CHECK(tex::PackedBytes(3, 5, 3) == 72 && tex::PackedBytes(3, 5, 4) == 0);
    CHECK(tex::PackedBytes(UINT32_MAX, UINT32_MAX, 1) == 0);
    for (uint32_t w = 1; w <= 64; ++w)
        for (uint32_t h = 1; h <= 64; ++h) {
            size_t expected = 0;
            uint32_t x = w, y = h;
            for (uint32_t l = 1; l <= tex::MaxMips(w, h); ++l) {
                expected += size_t(x) * y * 4;
                CHECK(tex::PackedBytes(w, h, l) == expected);
                x = std::max(1u, x / 2);
                y = std::max(1u, y / 2);
            }
        }
    const auto tmp = std::filesystem::temp_directory_path() /
                     ("perlin-settings-test-" +
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(tmp / "skins");
    const auto path = tmp / "perlin.log";
    CHECK(!diagnostics::ReadLogSnapshot(path).available);
    const auto put = [&](std::string_view text) {
        std::ofstream out(path, std::ios::binary);
        out.write(text.data(), text.size());
    };
    put("");
    CHECK(diagnostics::ReadLogSnapshot(path).available && diagnostics::ReadLogSnapshot(path).text.empty());
    put("old\nhello\nnew\n");
    auto tail = diagnostics::ReadLogSnapshot(path, 10);
    CHECK(tail.available && tail.truncated && tail.text == "hello\nnew\n");
    CHECK(diagnostics::ReadLogSnapshot(path, 8).text == "new\n");
    put(std::string(300000, 'x'));
    tail = diagnostics::ReadLogSnapshot(path);
    CHECK(tail.truncated && tail.text.size() == diagnostics::kLogSnapshotBytes);
    put(std::string_view("a\0b", 3));
    CHECK(diagnostics::ReadLogSnapshot(path).text == "a?b");
    auto lines = diagnostics::WrapLog("ab\r\n\xc3\xa9"
                                      "cd\n",
                                      2.0f, [](uint32_t) {
                                          return 1.0f;
                                      });
    CHECK(lines.size() == 4 && lines[0] == "ab" &&
          lines[1] == "\xc3\xa9"
                      "c" &&
          lines[2] == "d" && lines[3].empty());
    auto layout = diagnostics::LayoutLog(320, 180, 1000);
    CHECK(layout.maxScroll > 0 && layout.copyX < layout.doneX && layout.buttonY + 20 <= 180);
    auto scrollbar = ui::MakeScrollbar(layout.x + layout.width - 8, layout.top, layout.bottom - layout.top,
                                       1000 * layout.lineHeight + 8, 0, layout.maxScroll);
    ui::ScrollbarDrag drag;
    float scroll = 0;
    CHECK(drag.Update(scrollbar, scrollbar.x + 1, scrollbar.top + 1, true, true, scroll));
    CHECK(drag.Update(scrollbar, scrollbar.x + 1, scrollbar.top + scrollbar.h, false, true, scroll) &&
          scroll == layout.maxScroll);
    CHECK(drag.Update(scrollbar, 0, 0, false, false, scroll) && !drag.active);
    {
        std::ofstream file(tmp / "skins/test.png");
        file << "skin";
    }
    for (const auto old : {"/storage/emulated/0/games/Perlin/skins/test.png",
                           "/storage/emulated/0/Android/data/io.perlin.client/files/Perlin/skins/test.png"})
        CHECK(paths::RelocateAndroidDataPath(old, tmp.string()) == (tmp / "skins/test.png").generic_string());
    CHECK(paths::RelocateAndroidDataPath("/storage/emulated/0/Pictures/test.png", tmp.string()) ==
          "/storage/emulated/0/Pictures/test.png");
    CHECK(paths::RelocateAndroidDataPath("/storage/emulated/0/games/Perlin/skins/../skins/test.png",
                                         tmp.string()) ==
          "/storage/emulated/0/games/Perlin/skins/../skins/test.png");
    std::filesystem::remove_all(tmp);
    std::printf("settings_diagnostics_selftest: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
