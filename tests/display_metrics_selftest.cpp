#include "client/platform/sdl/DisplayMetrics.hpp"
#include <atomic>
#include <cstdio>
#include <limits>

int main() {
    using namespace perlin::display;
    int failures = 0;
    auto check = [&](bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "%s\n", message);
            ++failures;
        }
    };
    check(PixelsFromDips(1280, 720, 96) == Extent{1280, 720}, "100% DPI");
    check(PixelsFromDips(1280, 720, 120) == Extent{1600, 900}, "125% DPI");
    check(PixelsFromDips(1280, 720, 144) == Extent{1920, 1080}, "150% DPI");
    check(PixelsFromDips(1280, 720, 192) == Extent{2560, 1440}, "200% DPI");
    check(PixelsFromDips(1280, 720, 288) == Extent{3840, 2160}, "300% DPI");
    check(PixelsFromDips(1001, 667, 120) == Extent{1251, 834}, "fractional extent rounding");
    check(!PixelsFromDips(0, 720, 144).Valid(), "minimized window");
    check(!PixelsFromDips(100, 100, 0).Valid(), "zero DPI");
    check(!PixelsFromDips(100, 100, std::numeric_limits<double>::infinity()).Valid(), "invalid DPI");
    check(!PixelsFromDips(1e20, 720, 144).Valid(), "overflow");
    const Metrics m{{1001, 667}, {1251, 834}, 1.25f};
    check(m.X(1001) == 1251 && m.Y(667) == 834, "independent axis mapping");
    check(m.X(500.5f) == 625.5f && m.Y(333.5f) == 417, "pointer midpoint");
    const Metrics windows{{1920, 1080}, {1920, 1080}, 1.5f};
    check(windows.X(960) == 960 && windows.Y(540) == 540,
          "Windows physical coordinates must not scale twice");
    const Metrics retina{{1440, 900}, {2880, 1800}, 2};
    check(retina.X(720) == 1440 && retina.Y(450) == 900, "Retina mapping");
    std::atomic<uint64_t> extent{Pack({3840, 2160})};
    check(Unpack(extent.load()) == Extent{3840, 2160}, "atomic framebuffer snapshot");
    extent.store(Pack({2160, 3840}));
    check(Unpack(extent.load()) == Extent{2160, 3840}, "orientation change");
    if (!failures)
        std::puts("Display DPI, fractional scaling, coordinate and extent tests passed");
    return failures != 0;
}
