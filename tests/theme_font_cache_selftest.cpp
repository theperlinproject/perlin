#include "client/systems/resources/ThemeFontCache.hpp"
#include "network/Http.hpp"
#include "util/FileIo.hpp"
#include <chrono>
#include <iostream>
#include <map>
#include <vector>

using namespace perlin;
using namespace perlin::ui;
namespace fs = std::filesystem;
namespace {
    std::map<std::string, http::Response> replies;
    std::vector<std::string> requested;
    void U16(std::string& data, size_t at, unsigned v) {
        data[at] = char(v >> 8);
        data[at + 1] = char(v);
    }
    void U32(std::string& data, size_t at, unsigned v) {
        U16(data, at, v >> 16);
        U16(data, at + 2, v);
    }
    // A synthetic sfnt directory and minimal metadata for testing transport/cache checks,
    // not a rasterizable font and not a redistributed Mojang asset.
    std::string Fixture() {
        constexpr std::array<std::string_view, 7> tags = {"cmap", "head", "hhea", "hmtx",
                                                          "maxp", "loca", "glyf"};
        constexpr std::array<size_t, 7> lengths = {16, 54, 36, 4, 6, 4, 4};
        std::string data(12 + 7 * 16, '\0');
        U32(data, 0, 0x10000);
        U16(data, 4, 7);
        for (size_t i = 0; i < tags.size(); ++i) {
            const size_t record = 12 + 16 * i, offset = data.size();
            data.replace(record, 4, tags[i]);
            U32(data, record + 8, offset);
            U32(data, record + 12, lengths[i]);
            data.resize(offset + lengths[i], '\0');
            if (i == 0) {
                U16(data, offset + 2, 1);
                U32(data, offset + 8, 12);
            }
            if (i == 1) {
                U32(data, offset + 12, 0x5f0f3cf5);
                U16(data, offset + 18, 1000);
            }
            if (i == 2)
                U16(data, offset + 34, 1);
            if (i == 4)
                U16(data, offset + 4, 1);
        }
        return data;
    }
}
namespace perlin::http {
    Response GetUrl(const std::string& url, const std::map<std::string, std::string>&, int timeout) {
        if (timeout != 10)
            std::abort();
        requested.push_back(url);
        return replies[url];
    }
}
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "failed line " << __LINE__ << ": " #x "\n";                                         \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int main() {
    CHECK(ParseFontKind("MinecraftTen") == FontKind::Ten);
    CHECK(ParseFontKind("minecraft_seven") == FontKind::Seven);
    CHECK(ParseFontKind("MinecraftFive-Regular") == FontKind::Five);
    CHECK(ParseFontKind("default") == FontKind::Bitmap);
    CHECK(ParseFontKind("MinecraftTenInvalid") == FontKind::Bitmap);
    const auto valid = Fixture();
    CHECK(themefonts::ValidTrueType(valid));
    CHECK(!themefonts::ValidTrueType("<html>error</html>"));
    CHECK(!themefonts::ValidTrueType(valid.substr(0, valid.size() - 1)));
    auto corrupt = valid;
    U32(corrupt, 12 + 8, 0xffffffff);
    CHECK(!themefonts::ValidTrueType(corrupt));
    const auto root = fs::temp_directory_path() /
                      ("perlin-font-cache-test-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup {
        fs::path p;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(p, ec);
        }
    } cleanup{root};
    const auto ten = themefonts::CachePath(root, FontKind::Ten);
    const auto seven = themefonts::CachePath(root, FontKind::Seven);
    const auto five = themefonts::CachePath(root, FontKind::Five);
    const auto url = [](FontKind kind) {
        return std::string(themefonts::kSource) + ThemeFontFile(kind);
    };
    CHECK(file::Write(ten, "partial"));
    CHECK(file::Write(seven, valid));
    CHECK(file::Write(root / "font" / "minecraft-ten.ttf", "manual override"));
    replies[url(FontKind::Ten)] = {200, valid};
    replies[url(FontKind::Five)] = {200, "not a font"};
    int changed = 0;
    themefonts::Ensure(root, [&] {
        ++changed;
    });
    CHECK(requested.size() == 2 && requested[0] == url(FontKind::Ten) && requested[1] == url(FontKind::Five));
    CHECK(changed == 1 && themefonts::Cached(ten) && themefonts::Cached(seven) && !themefonts::Cached(five));
    CHECK(!fs::exists(ten.string() + ".part") && !fs::exists(five.string() + ".part"));
    CHECK(file::Read(root / "font" / "minecraft-ten.ttf") == "manual override");
    requested.clear();
    replies[url(FontKind::Five)] = {200, valid};
    themefonts::Ensure(root, [&] {
        ++changed;
    });
    CHECK(requested.size() == 1 && requested[0] == url(FontKind::Five) && changed == 2 &&
          themefonts::Cached(five));
    requested.clear();
    themefonts::Ensure(root, [&] {
        ++changed;
    });
    CHECK(requested.empty() && changed == 2);
    std::cout << "Theme font cache, retry, validation and naming passed\n";
}
