#include "client/systems/config/Options.hpp"
#include "client/systems/config/RenderResolution.hpp"
#include "client/systems/renderer/gpu/AtlasMipCache.hpp"
#include "util/AndroidPerformance.hpp"

#include <cstdio>
#include <cstdlib>

namespace {
    void Check(bool ok, const char* reason) {
        if (!ok) {
            std::fprintf(stderr, "%s\n", reason);
            std::exit(1);
        }
    }
}

int main() {
    using namespace perlin;
    constexpr uint64_t gib = 1ull << 30;
    Check(platform::NeedsLowMemoryProfile(4 * gib, false), "4 GiB ARM64 must use conservative defaults");
    Check(platform::NeedsLowMemoryProfile(3 * gib, false), "3 GiB phones must qualify");
    Check(platform::NeedsLowMemoryProfile(8 * gib, true), "ARM32 still needs bounded memory");
    Check(!platform::NeedsLowMemoryProfile(0, false), "Unknown RAM must not downgrade ARM64");
    Check(!platform::NeedsLowMemoryProfile(4 * gib + 1, false), "Larger devices keep the old profile");

    Options phone;
    phone.mobileTune = 5;
    phone.shadowQuality = 1;
    phone.ApplyLowMemoryAndroidDefaults();
    const auto graphics = GraphicsSettings::From(phone);
    Check(phone.renderDistance == 4 && !graphics.clouds && !graphics.ambientOcclusion &&
              !graphics.cutoutLeaves && phone.shadowQuality == 0,
          "Expensive defaults survived migration");
    const auto mode = resolution::Select(phone.renderResolution, phone.upscalerUserSelected, phone.upscaler,
                                         phone.upscaleSharpness);
    Check(mode.scale == 0.5f && mode.upscaler == 4 && mode.sharpness == 0.0f,
          "Default world rendering must use one quarter of the pixels with plain bilinear sampling");
    phone.renderDistance = 8;
    phone.renderResolution = 100;
    phone.fancyGraphics = phone.clouds = true;
    phone.ApplyLowMemoryAndroidDefaults();
    Check(phone.mobileTune == 6 && phone.renderDistance == 8 && phone.renderResolution == 100 &&
              phone.fancyGraphics && phone.clouds,
          "A later user choice was reset");

    Options custom;
    custom.renderDistance = 3;
    custom.renderResolution = 35;
    custom.ApplyLowMemoryAndroidDefaults();
    Check(custom.renderDistance == 3 && custom.renderResolution == 35, "Manual settings were increased");
    Options filter;
    filter.upscalerUserSelected = true;
    filter.upscaler = "temporal";
    filter.ApplyLowMemoryAndroidDefaults();
    Check(filter.renderResolution == 100 && filter.upscaler == "temporal", "Explicit filter changed");
    Options pack;
    pack.shaderPack = "custom";
    pack.ApplyLowMemoryAndroidDefaults();
    Check(pack.renderResolution == 100 && pack.clouds && pack.fancyGraphics, "Shader pack defaults changed");

    for (unsigned cores : {1u, 4u, 8u, 16u}) {
        const auto budget = platform::AndroidRenderWorkers(cores, true);
        const auto normal = platform::AndroidRenderWorkers(cores, false);
        Check(budget.mesh >= 1 && budget.mesh <= 2 && budget.assets == 1 && budget.decode <= 1 &&
                  budget.generation <= 2 && budget.general <= 2,
              "Excessive concurrent workers");
        Check(budget.uploadBytes == 2 * 1024 * 1024 && normal.uploadBytes == 4 * 1024 * 1024,
              "Incorrect upload budget");
        Check(CanUploadMesh(0, budget.uploadBytes + 1, budget.uploadBytes, 0) &&
                  !CanUploadMesh(budget.uploadBytes, 1, budget.uploadBytes, 1),
              "Mesh upload cannot progress");
    }
    Check(gpu::MipBatchSize(256 * 256 * 4, 1024, 2u << 20) == 4 &&
              gpu::MipBatchSize(16u << 20, 8, 2u << 20) == 1,
          "HD tiles must still make progress");
}
