#include "client/ui/draw/Color.hpp"
#include "client/ui/Scene.hpp"
#include <cstdio>
#include <cstdlib>
using namespace perlin::ui;
using namespace perlin::ui::draw;
#define CHECK(...)                                                                                           \
    do {                                                                                                     \
        if (!(__VA_ARGS__)) {                                                                                \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #__VA_ARGS__);                              \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (0)
int main() {
    Color c;
    for (unsigned a = 0; a <= 255; ++a) {
        const uint32_t packed = 0x249be100u | a;
        CHECK(ParseColor(HexRgba(packed), c));
        CHECK(c == Color{36, 155, 225, static_cast<uint8_t>(a)});
        CHECK(ParseColor("rgba(36, 155, 225," + std::to_string(a) + ")", c));
        CHECK(c == Color{36, 155, 225, static_cast<uint8_t>(a)});
    }
    CHECK(HexRgba(0xabcdef12) == "#abcdef12");
    CHECK(ParseColor("rgb(255,0,128)", c) && c == Color{255, 0, 128, 255});
    CHECK(ParseColor("#F03A", c) && c == Color{255, 0, 51, 170});
    for (auto bad : {"rgba(1,2,3)", "rgba(1,2,3,256)", "rgba(-1,2,3,4)", "rgba(1,2,3,4,5)",
                     "rgba(1,2,3,4) trailing", "rgb(1,,3)", "#z00123"})
        CHECK(!ParseColor(bad, c));
    CHECK(PackPremultiplied(Color{255, 128, 0, 128}) == 0x80004080u);
    auto runs = ParseFormatRuns("normal \xc2\xa7"
                                "c red",
                                HexRgba(0x249be180), 128.0f / 255.0f);
    CHECK(runs.size() == 2);
    CHECK(ParseColor(runs[0].color, c) && c == Color{36, 155, 225, 128});
    CHECK(ParseColor(runs[1].color, c) && c.a == 128 && c.r == 255);
    std::puts(
        "plugin color: 256 alpha round-trips, malformed input, premultiplication and formatted text passed");
}
