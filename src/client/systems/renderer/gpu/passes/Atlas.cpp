#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/gpu/terrain/CullWorkPolicy.hpp"
#include "client/systems/renderer/gpu/transfer/AtlasLayerBatch.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include <bit>

#include "client/systems/renderer/CustomSky.hpp"

#include "client/systems/gfx/MaterialDb.hpp"
#include "util/Env.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <cstdio>
#include "util/Log.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/AndroidFrameBudget.hpp"
#include "util/ThreadPool.hpp"

namespace perlin {
    namespace {
        void DownsampleAlphaAware(const uint8_t* src, const size_t idx[4], uint8_t* d) {
            unsigned sum[4] = {0, 0, 0, 0};
            unsigned n = 0, na = 0;
            for (int k = 0; k < 4; k++) {
                na += src[idx[k] + 3];
                if (src[idx[k] + 3] > 128) {
                    for (int c = 0; c < 4; c++)
                        sum[c] += src[idx[k] + c];
                    n++;
                }
            }
            if (n == 0) {
                for (int c = 0; c < 3; c++) {
                    unsigned total = 0;
                    for (int k = 0; k < 4; k++)
                        total += src[idx[k] + c];
                    d[c] = static_cast<uint8_t>((total + 2) / 4);
                }
                d[3] = static_cast<uint8_t>((na + 2) / 4);
            } else {
                for (int c = 0; c < 3; c++)
                    d[c] = static_cast<uint8_t>((sum[c] + n / 2) / n);
                d[3] = static_cast<uint8_t>((na + 2) / 4);
            }
        }

        int MipCount(int size) {
            int n = 1;
            while ((size >> n) > 0)
                n++;
            return n;
        }

        std::vector<std::vector<uint8_t>> BuildTileMips(int tile, const uint8_t* rgba, size_t stride) {
            const int count = MipCount(tile);
            std::vector<std::vector<uint8_t>> mips;
            mips.reserve(static_cast<size_t>(count));
            std::vector<uint8_t> level(static_cast<size_t>(tile) * tile * 4);
            bool anyClear = false;
            bool allCovered = true;
            for (int y = 0; y < tile; y++) {
                std::memcpy(level.data() + static_cast<size_t>(y) * tile * 4,
                            rgba + static_cast<size_t>(y) * stride, static_cast<size_t>(tile) * 4);
                if (!anyClear) {
                    const auto* row = level.data() + static_cast<size_t>(y) * tile * 4;
                    for (int x = 0; x < tile; ++x) {
                        const uint8_t alpha = row[x * 4 + 3];
                        allCovered &= alpha > 128;
                        if (!alpha) {
                            anyClear = true;
                            break;
                        }
                    }
                }
            }
            if (anyClear) {
                std::vector<uint8_t> bled = level;
                for (int y = 0; y < tile; y++)
                    for (int x = 0; x < tile; x++) {
                        uint8_t* px = bled.data() + (static_cast<size_t>(y) * tile + x) * 4;
                        if (level[(static_cast<size_t>(y) * tile + x) * 4 + 3] != 0)
                            continue;
                        unsigned sum[3] = {0, 0, 0}, n = 0;
                        for (int dy = -1; dy <= 1; dy++)
                            for (int dx = -1; dx <= 1; dx++) {
                                const int nx = x + dx, ny = y + dy;
                                if (nx < 0 || ny < 0 || nx >= tile || ny >= tile)
                                    continue;
                                const uint8_t* q = level.data() + (static_cast<size_t>(ny) * tile + nx) * 4;
                                if (!q[3])
                                    continue;
                                sum[0] += q[0];
                                sum[1] += q[1];
                                sum[2] += q[2];
                                n++;
                            }
                        if (n) {
                            px[0] = static_cast<uint8_t>(sum[0] / n);
                            px[1] = static_cast<uint8_t>(sum[1] / n);
                            px[2] = static_cast<uint8_t>(sum[2] / n);
                        }
                    }
                level = std::move(bled);
            }
            for (int l = 0; l < count; l++) {
                const int w = std::max(1, tile >> l);
                if (l + 1 == count) {
                    mips.push_back(std::move(level));
                    break;
                }
                const int h = std::max(1, w >> 1);
                std::vector<uint8_t> next(static_cast<size_t>(h) * h * 4);
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < h; x++) {
                        const size_t idx[4] = {
                            (static_cast<size_t>(y * 2) * w + x * 2) * 4,
                            (static_cast<size_t>(y * 2) * w + x * 2 + 1) * 4,
                            (static_cast<size_t>(y * 2 + 1) * w + x * 2) * 4,
                            (static_cast<size_t>(y * 2 + 1) * w + x * 2 + 1) * 4,
                        };
                        auto* dst = next.data() + (static_cast<size_t>(y) * h + x) * 4;
                        // Four covered samples always remain covered after rounding.
                        // Use the identical integer average for RGB and alpha at every level.
                        if (allCovered) {
                            for (int c = 0; c < 4; ++c)
                                dst[c] = static_cast<uint8_t>((level[idx[0] + c] + level[idx[1] + c] +
                                                               level[idx[2] + c] + level[idx[3] + c] + 2) /
                                                              4);
                        } else {
                            DownsampleAlphaAware(level.data(), idx, dst);
                        }
                    }
                mips.push_back(std::move(level));
                level = std::move(next);
            }
            return mips;
        }

    }

    namespace {
        // A single worker pool is shared by every bounded batch of this load.
        // Submit mip uploads on the render thread in the original tile order.
        // Do not retain the generated mip chains of the entire resource pack.
        template <class Consume>
        void BuildMipsBounded(const uint8_t* rgba, int tilePx, int first, int count, Consume&& consume) {
            if (count <= 0)
                return;
            const size_t stride = static_cast<size_t>(tilePx) * 4;
            const size_t tileBytes = static_cast<size_t>(tilePx) * tilePx * 4;
            size_t budget = 8u << 20;
            unsigned workers = std::min(8u, HardwareThreads());
#ifdef __ANDROID__
            // The render thread also builds tiles. Avoid seven extra stacks on an eight-core phone.
            if (platform::LowMemoryAndroid()) {
                workers = std::min(workers, 2u);
                budget = 2u << 20;
            }
#endif
            const size_t batch = gpu::MipBatchSize(tileBytes, static_cast<size_t>(count), budget);
            if (!batch)
                return;
            std::unique_ptr<ThreadPool> pool;
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
            if (workers > 1 && count > 64 && batch > 1)
                pool = std::make_unique<ThreadPool>(std::min<size_t>(workers - 1, batch - 1), false,
                                                    "perlin-atlas");
#else
            (void)workers;
#endif
            std::vector<gpu::TileMips> built;
            for (size_t offset = 0; offset < static_cast<size_t>(count);) {
                const size_t n = std::min(batch, static_cast<size_t>(count) - offset);
                built.resize(n);
                const auto build = [&](size_t i) {
                    built[i] = BuildTileMips(
                        tilePx, rgba + tileBytes * (static_cast<size_t>(first) + offset + i), stride);
                };
                if (pool)
                    pool->ParallelFor(n, build);
                else
                    for (size_t i = 0; i < n; ++i)
                        build(i);
                for (size_t i = 0; i < n; ++i) {
                    consume(first + static_cast<int>(offset + i), built[i]);
                    // Release each chain as soon as WriteTexture has copied it.
                    built[i].clear();
                }
                offset += n;
            }
        }

        template <class PageHandle>
        void UploadTiles(gpu::Gpu& gpu, int grid, const uint8_t* rgba, int tilePx, int first, int count,
                         PageHandle&& pageHandle) {
            gpu::AtlasLayerBatch batch(
                grid, tilePx,
                [&](int page, uint32_t layer, uint32_t mip, uint32_t x, uint32_t y, uint32_t width,
                    uint32_t height, const uint8_t* pixels, uint32_t rowBytes) {
                    gpu.WriteTexture(pageHandle(page), layer, x, y, width, height, pixels, rowBytes, mip);
                });
            BuildMipsBounded(rgba, tilePx, first, count, [&](int tile, const gpu::TileMips& mips) {
                batch.Add(tile, mips);
            });
            batch.Flush();
        }
    }

    int RenderContext_rhi::MaxAtlasTiles(int tilePx) const {
        const double perTile =
            static_cast<double>(std::max(1, tilePx)) * std::max(1, tilePx) * 4.0 * 4.0 / 3.0;
        const double budget = 1.3e9;
        return std::max(256, std::min(kAtlasPageTiles * kAtlasMaxPages, static_cast<int>(budget / perTile)));
    }

    int RenderContext_rhi::AtlasReserveFor(int tiles, int tilePx) const {
        const int want = tiles + std::max(256, tiles / 4);
        int reserve = std::min(kAtlasPageTiles, (want + 255) / 256 * 256);
        // A page that grows is built and uploaded again, so take all of it when that costs at most 3 MB.
        if (int64_t{kAtlasPageTiles - reserve} * tilePx * tilePx * 16 / 3 <= 3 << 20)
            reserve = kAtlasPageTiles;
#ifdef __ANDROID__
        if (platform::LowMemoryAndroid())
            return platform::LimitAtlasReserve(tiles, reserve, tilePx);
#endif
        return reserve;
    }

    bool RenderContext_rhi::AllocateAtlasPage(TexRec& rec, int page, int tiles, int tilePx) {
        const int perLayer = atlasGrid * atlasGrid;
        const int layers = (AtlasReserveFor(tiles, tilePx) + perLayer - 1) / perLayer;
        const auto side = static_cast<uint32_t>(tilePx * atlasGrid);
        const std::string name = "block atlas " + std::to_string(page);
        return MakeTexture(rec, side, side, static_cast<uint32_t>(layers),
                           static_cast<uint32_t>(MipCount(tilePx)), conduit::format::rgba8_unorm,
                           gpu::SamplerKind::PointMipRepeat, name.c_str(), gpu.ScatterUsage());
    }

    void RenderContext_rhi::WriteAtlasTile(const TexRec& page, int index, const gpu::TileMips& mips) {
        const AtlasCell cell = AtlasCellOf(index, atlasGrid);
        for (size_t l = 0; l < mips.size(); ++l) {
            const auto w = static_cast<uint32_t>(std::max(1, tileSize >> static_cast<int>(l)));
            gpu.WriteTexture(page.handle, cell.layer, cell.x * w, cell.y * w, w, w, mips[l].data(), 0,
                             static_cast<uint32_t>(l));
        }
    }

    bool RenderContext_rhi::GrowAtlasPage(int page, int tiles) {
        const int first = page * kAtlasPageTiles;
        const int have = std::clamp(atlasTiles - first, 0, kAtlasPageTiles);
        TexRec grown;
        if (!AllocateAtlasPage(grown, page, tiles, tileSize))
            return false;
        if (have > 0 && atlasSource.size() >= static_cast<size_t>(first + have) * tileSize * tileSize * 4) {
            BuildMipsBounded(atlasSource.data(), tileSize, first, have,
                             [&](int tile, const gpu::TileMips& mips) {
                                 WriteAtlasTile(grown, tile - first, mips);
                             });
        }
        AtlasPage(page) = std::move(grown);
        uploadedAnimationKeys.clear();
        Log("render", "atlas page {} grown to {} tiles", page, AtlasPageRoom(AtlasPage(page)));
        return true;
    }

    bool RenderContext_rhi::MakeAtlasPage(int page, int tiles, int tilePx) {
        TexRec& rec = AtlasPage(page);
        FreeTexture(rec);
        if (!AllocateAtlasPage(rec, page, tiles, tilePx)) {
            Log("render", "atlas page {} failed ({} tiles of {}px, {} per layer)", page, tiles, tilePx,
                atlasGrid * atlasGrid);
            return false;
        }
        return true;
    }

    void RenderContext_rhi::FreeAtlas() {
        uploadedAnimationKeys.clear();
        ++atlasShadowRevision;
        for (int page = 0; page < kAtlasMaxPages; page++)
            FreeTexture(AtlasPage(page));
    }

    void RenderContext_rhi::BindAtlas() {
        const auto tile = static_cast<unsigned>(std::max(1, tileSize));
        uni.Vec4("u_textureInfo", 1.0f / static_cast<float>(tile), frame.rgss ? 1.0f : 0.0f,
                 atlas.used && std::has_single_bit(tile) ? static_cast<float>(std::bit_width(tile)) : 0.0f,
                 atlas.used && std::has_single_bit(tile) ? static_cast<float>(tile) : 0.0f);
        const auto side = static_cast<float>(atlasGrid);
        // Preserve at least a 4x4 pattern when the terrain includes distant tiles.
        // Store the limit plus one so zero means the normal, unrestricted chain.
        const float mipCount =
            meshes.LodTiles() ? static_cast<float>(std::max(1, std::bit_width(tile) - 2)) : 0.0f;
        uni.Vec4("u_atlasGrid", side, 1.0f / side, side * side, mipCount);
        static constexpr const char* names[kAtlasMaxPages] = {"s_atlas", "s_atlas2", "s_atlas3", "s_atlas4"};
        for (int page = 0; page < kAtlasMaxPages; page++) {
            const TexRec& rec = AtlasPage(page);
            BindTexture(names[page], rec.used ? rec.handle : gpu.WhiteArray(),
                        gpu::SamplerKind::PointMipRepeat);
        }
    }

    void RenderContext_rhi::UploadAtlas(const uint8_t* rgba, int tilePx, int tiles) {
        UploadAtlasPrefix(rgba, tilePx, tiles, tiles);
    }

    void RenderContext_rhi::UploadAtlasPrefix(const uint8_t* rgba, int tilePx, int tiles, int total) {
        if (!initialized || !rgba || tilePx <= 0 || tiles <= 0)
            return;
        meshes.PrefetchTerrain();
        DropQueuedDraws();
        animatedTiles.clear();
        const auto layers = static_cast<int>(gpu.Caps().limits.max_texture_layers);
        atlasGrid = AtlasGrid(std::max(1, atlasLayerLimit > 0 ? std::min(atlasLayerLimit, layers) : layers));
        constexpr int capacity = kAtlasPageTiles * kAtlasMaxPages;
        const int count = std::min(tiles, capacity);
        // Reserve the final page sizes once so appending a batch never re-uploads earlier layers.
        const int reserved = std::clamp(total, count, capacity);
        const int pages = (reserved + kAtlasPageTiles - 1) / kAtlasPageTiles;
        const size_t tileBytes = static_cast<size_t>(tilePx) * tilePx * 4;
        FreeAtlas();
        tileSize = tilePx;
        atlasTiles = 0;
        for (int page = 0; page < pages; page++) {
            const int first = page * kAtlasPageTiles;
            const int end = std::min(reserved, first + kAtlasPageTiles);

            if (!MakeAtlasPage(page, end - first, tilePx))
                break;
            atlasTiles = std::min(count, end);
        }
        if (!atlas.used)
            return;
        // A full upload used to create and join a new worker pool for every page.
        // Only upload the successfully allocated prefix, in original layer order.
        UploadTiles(gpu, atlasGrid, rgba, tilePx, 0, atlasTiles, [&](int page) {
            return AtlasPage(page).handle;
        });
        const int room = (pages - 1) * kAtlasPageTiles + AtlasPageRoom(AtlasPage(pages - 1));
        atlasSource.reserve(tileBytes * static_cast<size_t>(std::max(reserved, room)));
        atlasSource.assign(rgba, rgba + tileBytes * static_cast<size_t>(atlasTiles));
        if (jpack) {
            jpack->SetAtlas(rgba, tilePx, atlasTiles);
            ++jpackStamp;
        }
    }

    bool RenderContext_rhi::AppendAtlasTiles(const uint8_t* rgba, int tilePx, int first, int tiles) {
        constexpr int capacity = kAtlasPageTiles * kAtlasMaxPages;
        if (!initialized || !atlas.used || !rgba || tilePx != tileSize || first != atlasTiles ||
            tiles <= first || tiles > capacity)
            return false;

        ++atlasShadowRevision;
        const int firstPage = first / kAtlasPageTiles, lastPage = (tiles - 1) / kAtlasPageTiles;
        for (int page = firstPage; page <= lastPage; page++) {
            const TexRec& rec = AtlasPage(page);
            const int need = std::min(tiles - page * kAtlasPageTiles, kAtlasPageTiles);
            if (rec.used && AtlasPageRoom(rec) < need && !GrowAtlasPage(page, need))
                return false;
        }
        for (int page = firstPage; page <= lastPage; page++)
            if (!AtlasPage(page).used &&
                !MakeAtlasPage(page, std::min(tiles - page * kAtlasPageTiles, kAtlasPageTiles), tilePx))
                return false;
        const size_t tileBytes = static_cast<size_t>(tilePx) * tilePx * 4;
        UploadTiles(gpu, atlasGrid, rgba, tilePx, first, tiles - first, [&](int page) {
            return AtlasPage(page).handle;
        });
        atlasSource.insert(atlasSource.end(), rgba + tileBytes * static_cast<size_t>(first),
                           rgba + tileBytes * static_cast<size_t>(tiles));
        atlasTiles = tiles;
        if (jpack && !jpack->AppendTiles(atlasSource.data(), tilePx, first, tiles)) {
            jpack->SetAtlas(atlasSource.data(), tilePx, tiles);
            ++jpackStamp;
        }
        return true;
    }

    void RenderContext_rhi::UpdateAtlasRegion(int tile, const uint8_t* rgba) {
        if (!initialized || !atlas.used || !rgba || tile < 0)
            return;
        const int pageIndex = tile / kAtlasPageTiles;
        if (pageIndex >= kAtlasMaxPages)
            return;
        const TexRec& page = AtlasPage(pageIndex);
        const int index = tile % kAtlasPageTiles;
        if (!page.used || index >= AtlasPageRoom(page))
            return;
        const AtlasCell cell = AtlasCellOf(index, atlasGrid);
        const size_t tileBytes = static_cast<size_t>(tileSize) * tileSize * 4;
        const uint64_t key = gpu::TileMipKey(rgba, tileBytes, static_cast<uint32_t>(tileSize));
        const auto& mips = animatedTiles.Get(key, [&] {
            return BuildTileMips(tileSize, rgba, static_cast<size_t>(tileSize) * 4);
        });
        if (mips.empty() || mips[0].size() != tileBytes)
            return;
        const size_t offset = static_cast<size_t>(tile) * tileBytes;
        const bool backed =
            tile < atlasTiles && offset <= atlasSource.size() && tileBytes <= atlasSource.size() - offset;
        const gpu::TileMips* previous = nullptr;
        if (backed) {
            if (const auto it = uploadedAnimationKeys.find(tile); it != uploadedAnimationKeys.end()) {
                const auto* old = animatedTiles.Find(it->second);
                if (old && !old->empty() && old->front().size() == tileBytes &&
                    std::memcmp(old->front().data(), atlasSource.data() + offset, tileBytes) == 0)
                    previous = old;
            }
        }
        // Cache eviction or a rebuilt page deliberately falls back to all uploads.
        // Compare bytes, not fingerprints, before eliding any texture writes.
        if (previous && *previous == mips)
            return;
        ++atlasShadowRevision;
        if (backed) {
            std::memcpy(atlasSource.data() + offset, mips[0].data(), tileBytes);
            uploadedAnimationKeys[tile] = key;
        }
        if (jpack)
            jpack->UpdateTile(tile, mips[0].data(), &key);
        for (size_t l = 0; l < mips.size(); l++) {
            const uint32_t w = static_cast<uint32_t>(std::max(1, tileSize >> static_cast<int>(l)));
            const gpu::MipRect rect = previous && l < previous->size()
                                          ? gpu::ChangedRgbaRect((*previous)[l], mips[l], w, w)
                                          : gpu::MipRect{0, 0, w, w};
            if (!rect)
                continue;
            const auto* pixels = mips[l].data() + (size_t{rect.y} * w + rect.x) * 4;
            // One compute dispatch per mip for all animated tiles of a tick, instead
            // of one copy per mip and layer. Falls back to a copy when unsupported.
            gpu.ScatterTexture(page.handle, cell.layer, cell.x * w + rect.x, cell.y * w + rect.y, rect.width,
                               rect.height, pixels, w * 4, static_cast<uint32_t>(l));
        }
    }

}
