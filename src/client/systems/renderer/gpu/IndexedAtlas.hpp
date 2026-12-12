#pragma once
#include <array>
#include <algorithm>
#include <string_view>
#include <conduit/texture_table.hpp>

namespace perlin::gpu {
    inline constexpr std::array<uint32_t, 4> kAtlasSlots{0, 43, 44, 45};
    inline constexpr std::array<std::string_view, 4> kAtlasNames{"s_atlas", "s_atlas2", "s_atlas3",
                                                                 "s_atlas4"};
    inline constexpr uint32_t kAtlasTableBinding = 96, kAtlasTableCount = 5;
    inline constexpr std::string_view kAtlasVariantSuffix = "_indexed_atlas";

    inline bool IsAtlasSlot(uint32_t slot) {
        return std::ranges::find(kAtlasSlots, slot) != kAtlasSlots.end();
    }

    inline bool IndexedAtlasSupported(conduit::api api, const conduit::device_caps& caps, size_t legacySlots,
                                      bool requested = true) {
        return requested && (api == conduit::api::d3d12 || api == conduit::api::vulkan) &&
               conduit::sampled_texture_table::supported(caps, kAtlasTableCount) &&
               legacySlots >= kAtlasSlots.size() && legacySlots < caps.limits.max_sampled_textures_per_stage;
    }

    // Every page uses PointMipRepeat; the indexed variant shares that sampler.
    // Keep the page -> slot mapping stable even when a page is absent.
    class IndexedAtlasTable {
    public:
        bool Init(conduit::texture_handle fallback) {
            if (!table.init(kAtlasTableCount, fallback, conduit::texture_dim::tex2d_array))
                return false;
            fallback_ = fallback;
            for (uint32_t i = 0; i < keys.size(); ++i) {
                keys[i] = table.insert(fallback);
                if (!keys[i] || keys[i].index != i + 1)
                    return false;
            }
            return true;
        }
        bool Append(conduit::device& dev, const std::array<conduit::texture_handle, 4>& pages,
                    std::vector<conduit::bind_group_entry>& entries) {
            for (uint32_t i = 0; i < pages.size(); ++i)
                if (!table.replace(keys[i], pages[i] ? pages[i] : fallback_))
                    return false;
            return table.append_entries(dev, kAtlasTableBinding, entries);
        }

    private:
        conduit::sampled_texture_table table;
        std::array<conduit::sampled_texture_table::id, 4> keys{};
        conduit::texture_handle fallback_;
    };
}
