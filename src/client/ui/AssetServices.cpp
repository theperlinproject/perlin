#include "client/ui/AssetServices.hpp"

#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/TenFont.hpp"
#include "util/Paths.hpp"

namespace perlin::ui {
    void BindAssetServices(UiServices& services) {
        services.textWidth = [](const std::string& text, float s, FontKind font) {
            return font != FontKind::Bitmap ? TenFont::Instance(font).Width(text, s)
                                            : McFont::Instance().Width(text, s);
        };
        services.lineHeight = [](float s, FontKind font) {
            return font != FontKind::Bitmap ? TenFont::Instance(font).LineHeight(s)
                                            : static_cast<float>(McFont::kLineHeight) * s;
        };
        services.textureSize = [](const std::string& tex, int& w, int& h) {
            return UiAssets::Instance().ImageSize(tex, w, h);
        };
        services.textureAnimation = [](const std::string& texture) {
            return UiAssets::Instance().Sidecar(texture).animation;
        };
        services.textureBaseSize = [](const std::string& tex, int& w, int& h) {
            const auto sidecar = UiAssets::Instance().Sidecar(tex);
            w = sidecar.baseW;
            h = sidecar.baseH;
            return w > 0 && h > 0;
        };
        services.localize = [](const std::string& key) {
            return UiAssets::Instance().Localize(key);
        };
    }

    std::string WarmKey(const std::vector<std::string>& packDirs) {
        std::string wanted;
        for (const std::string& d : packDirs)
            wanted += d + "|";
        wanted += paths::DataDir() + "|" + UiAssets::Instance().VanillaRoot() + "|" +
                  std::to_string(TexturePack::Instance().Generation()) + "|" +
                  std::to_string(ServerPacks::Instance().Generation());
        return wanted;
    }
}
