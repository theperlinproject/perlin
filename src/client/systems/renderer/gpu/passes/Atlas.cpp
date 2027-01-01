#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/gpu/terrain/CullWorkPolicy.hpp"
#include "client/systems/renderer/gpu/transfer/AtlasLayerBatch.hpp"
#include "client/systems/renderer/gpu/transfer/TextureScatter.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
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
#include <optional>
#include <span>
#include <utility>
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
    }

    namespace gpu {
        TileMips BuildTileMips(int tile, const uint8_t* rgba, TileBase base) {
            const int count = MipCount(tile);
            TileMips mips;
            mips.reserve(static_cast<size_t>(count));
            const size_t bytes = static_cast<size_t>(tile) * tile * 4;
            bool anyClear = false;
            bool allCovered = true;
            for (size_t i = 3; i < bytes; i += 4) {
                allCovered &= rgba[i] > 128;
                if (!rgba[i]) {
                    anyClear = true;
                    break;
                }
            }
            auto& first = mips.emplace_back();
            if (anyClear || base != TileBase::BorrowUnchanged)
                first.assign(rgba, rgba + bytes);
            if (anyClear && base != TileBase::Preprocessed) {
                for (int y = 0; y < tile; y++)
                    for (int x = 0; x < tile; x++) {
                        uint8_t* px = first.data() + (static_cast<size_t>(y) * tile + x) * 4;
                        if (px[3] != 0)
                            continue;
                        unsigned sum[3] = {0, 0, 0}, n = 0;
                        for (int dy = -1; dy <= 1; dy++)
                            for (int dx = -1; dx <= 1; dx++) {
                                const int nx = x + dx, ny = y + dy;
                                if (nx < 0 || ny < 0 || nx >= tile || ny >= tile)
                                    continue;
                                const uint8_t* q = rgba + (static_cast<size_t>(ny) * tile + nx) * 4;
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
            }
            const uint8_t* level = anyClear ? first.data() : rgba;
            for (int l = 0; l + 1 < count; l++) {
                const int w = std::max(1, tile >> l);
                const int h = std::max(1, w >> 1);
                auto& next = mips.emplace_back(static_cast<size_t>(h) * h * 4);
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
                            DownsampleAlphaAware(level, idx, dst);
                        }
                    }
                level = next.data();
            }
            return mips;
        }
    }

    namespace {
        gpu::TileMips CompleteTile(int side, const uint8_t* base) {
            const size_t bytes = static_cast<size_t>(side) * side * 4;
            auto chain = gpu::BuildTileMips(side / 2, base + bytes, gpu::TileBase::Preprocessed);
            chain.emplace(chain.begin(), base, base + bytes);
            return chain;
        }

        // A single worker pool is shared by every bounded batch of this load.
        // Submit mip uploads on the render thread in the original tile order.
        // Do not retain the generated mip chains of the entire resource pack.
        template <class Consume>
        void BuildMipsBounded(gpu::Gpu& renderer, const uint8_t* rgba, int tilePx, int first, int count,
                              Consume&& consume) {
            if (count <= 0)
                return;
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
                    built[i] = gpu::BuildTileMips(
                        tilePx, rgba + tileBytes * (static_cast<size_t>(first) + offset + i),
                        gpu::TileBase::Copy);
                };
                // Overlap the offscreen draw with CPU work on the rest of this batch.
                auto* secondary = n * tileBytes >= 65536 ? renderer.ProbeAdapter() : nullptr;
                auto* atlas = secondary ? secondary->Atlas() : nullptr;
                const auto* start = rgba + tileBytes * (static_cast<size_t>(first) + offset);
                unsigned split = std::min<size_t>(n / 2, gpu::SecondaryAtlas::Capacity(tilePx));
                if (!atlas || !atlas->Begin(start, split, tilePx))
                    split = 0;
                const auto host = [&](size_t i) {
                    build(i + split);
                };
                if (pool)
                    pool->ParallelFor(n - split, host);
                else
                    for (size_t i = split; i < n; ++i)
                        build(i);
                if (split) {
                    const auto* pixels = atlas->Finish();
                    // Verify the first tile on each handoff before trusting row order,
                    // rounding and channel packing from this driver.
                    build(0);
                    if (!pixels || std::memcmp(pixels, built[0][0].data(), tileBytes) ||
                        std::memcmp(pixels + tileBytes, built[0][1].data(), tileBytes / 4))
                        pixels = nullptr;
                    const auto finish = [&](size_t i) {
                        if (!i)
                            return;
                        if (!pixels) {
                            build(i);
                            return;
                        }
                        const auto* base = pixels + i * (tileBytes + tileBytes / 4);
                        built[i] = CompleteTile(tilePx, base);
                    };
                    if (pool)
                        pool->ParallelFor(split, finish);
                    else
                        for (size_t i = 1; i < split; ++i)
                            finish(i);
                }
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
            BuildMipsBounded(gpu, rgba, tilePx, first, count, [&](int tile, const gpu::TileMips& mips) {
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

    bool RenderContext_rhi::KeepsAtlas() {
#ifdef __ANDROID__
        return !platform::LowMemoryAndroid();
#else
        return true;
#endif
    }

    int RenderContext_rhi::AtlasLayersFor(int tiles, int tilePx) const {
        const int perLayer = atlasGrid * atlasGrid;
        return (AtlasReserveFor(tiles, tilePx) + perLayer - 1) / perLayer;
    }

    bool RenderContext_rhi::AllocateAtlasPage(TexRec& rec, int page, int tiles, int tilePx) {
        const frame::NoteScope note("new block texture");
        const int layers = AtlasLayersFor(tiles, tilePx);
        const auto side = static_cast<uint32_t>(tilePx * atlasGrid);
        const std::string name = "block atlas " + std::to_string(page);
        const auto& settings = gpu.Settings();
        const bool parallelCompute =
            gpu.Caps().features.independent_copy_compute || settings.asyncTerrainCompute;
        const bool copies = gpu::PreferAtlasCopies(gpu.Api() == conduit::api::d3d12,
                                                   settings.asyncLiveUploads, parallelCompute, tilePx);
        return MakeTexture(rec, side, side, static_cast<uint32_t>(layers),
                           static_cast<uint32_t>(MipCount(tilePx)), conduit::format::rgba8_unorm,
                           gpu::SamplerKind::PointMipRepeat, name.c_str(),
                           copies ? conduit::texture_usage::none : gpu.ScatterUsage());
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
            BuildMipsBounded(gpu, atlasSource.data(), tileSize, first, have,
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
        // Every join and every pack change brings new tiles of the same size, and some phones need
        // seconds for a new texture with this many layers.
        // The bigger texture of the last server serves as well, except where memory is short.
        const auto wanted = static_cast<uint32_t>(AtlasLayersFor(tiles, tilePx));
        if (rec.used && rec.w == static_cast<uint32_t>(tilePx * atlasGrid) &&
            rec.mips == static_cast<uint32_t>(MipCount(tilePx)) &&
            (rec.layers == wanted || (rec.layers > wanted && KeepsAtlas())))
            return true;
        FreeTexture(rec);
        if (!AllocateAtlasPage(rec, page, tiles, tilePx)) {
            Log("render", "atlas page {} failed ({} tiles of {}px, {} per layer)", page, tiles, tilePx,
                atlasGrid * atlasGrid);
            return false;
        }
        return true;
    }

    void RenderContext_rhi::FreeAtlas(int keptPages) {
        uploadedAnimationKeys.clear();
        ++atlasShadowRevision;
        ++atlasCoverageRevision;
        ++surfaceAtlasRevision;
        changingCutoutCount = 0;
        changingCutoutOverflow = false;
        for (int page = keptPages; page < kAtlasMaxPages; page++)
            FreeTexture(AtlasPage(page));
    }

    void RenderContext_rhi::BindAtlas() {
        const auto tile = static_cast<unsigned>(std::max(1, tileSize));
        uni.Vec4("u_textureInfo", 1.0f / static_cast<float>(tile), frame.rgss ? 1.0f : 0.0f,
                 atlas.used && std::has_single_bit(tile) ? static_cast<float>(std::bit_width(tile)) : 0.0f,
                 atlas.used && std::has_single_bit(tile) ? static_cast<float>(tile) : 0.0f);
        const auto side = static_cast<float>(atlasGrid);
        uni.Vec4("u_atlasGrid", side, 1.0f / side, side * side, 0.0f);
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
        const int grid = atlasGrid;
        atlasGrid = AtlasGrid(std::max(1, atlasLayerLimit > 0 ? std::min(atlasLayerLimit, layers) : layers));
        constexpr int capacity = kAtlasPageTiles * kAtlasMaxPages;
        const int count = std::min(tiles, capacity);
        // Reserve the final page sizes once so appending a batch never re-uploads earlier layers.
        const int reserved = std::clamp(total, count, capacity);
        const int pages = (reserved + kAtlasPageTiles - 1) / kAtlasPageTiles;
        const size_t tileBytes = static_cast<size_t>(tilePx) * tilePx * 4;
        FreeAtlas(pages);
        // The texture still holds the tiles of the last world. Most of them are the same in the next one.
        const int had =
            tilePx == tileSize && grid == atlasGrid && atlasSource.size() >= tileBytes * atlasTiles
                ? std::min(atlasTiles, count)
                : 0;
        tileSize = tilePx;
        atlasTiles = 0;
        std::array<bool, kAtlasMaxPages> kept{};
        for (int page = 0; page < pages; page++) {
            const int first = page * kAtlasPageTiles;
            const int end = std::min(reserved, first + kAtlasPageTiles);

            const TexRec& rec = AtlasPage(page);
            const bool used = rec.used;
            const auto before = rec.handle;
            if (!MakeAtlasPage(page, end - first, tilePx))
                break;
            kept[static_cast<size_t>(page)] = used && rec.handle == before;
            atlasTiles = std::min(count, end);
        }
        if (!atlas.used || !atlasTiles)
            return;
        const frame::NoteScope note("block texture tiles");
        // A full upload used to create and join a new worker pool for every page.
        // Only upload the successfully allocated prefix, in original layer order.
        const auto current = [&](int t) {
            const size_t at = static_cast<size_t>(t) * tileBytes;
            return t < had && kept[static_cast<size_t>(t / kAtlasPageTiles)] &&
                   std::memcmp(atlasSource.data() + at, rgba + at, tileBytes) == 0;
        };
        for (int first = 0; first < atlasTiles;) {
            if (current(first)) {
                first++;
                continue;
            }
            int end = first + 1;
            while (end < atlasTiles && !current(end))
                end++;
            UploadTiles(gpu, atlasGrid, rgba, tilePx, first, end - first, [&](int page) {
                return AtlasPage(page).handle;
            });
            first = end;
        }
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
        ++atlasCoverageRevision;
        ++surfaceAtlasRevision;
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

    namespace {
        struct AnimationMips {
            const gpu::TileMips& levels;
            std::span<const uint8_t> source;

            size_t size() const {
                return levels.size();
            }
            std::span<const uint8_t> operator[](size_t mip) const {
                if (mip == 0 && levels.front().empty())
                    return source;
                return levels[mip];
            }
        };

        bool SameAlphaCoverage(const AnimationMips& before, const AnimationMips& after) {
            if (before.size() != after.size())
                return false;
            bool identical = true, alwaysOpaque = true, alwaysTransparent = true;
            for (size_t mip = 0; mip < before.size(); ++mip) {
                if (before[mip].size() != after[mip].size())
                    return false;
                for (size_t at = 3; at < before[mip].size(); at += 4) {
                    const uint8_t oldAlpha = before[mip][at], newAlpha = after[mip][at];
                    identical &= oldAlpha == newAlpha;
                    alwaysOpaque &= oldAlpha >= 128 && newAlpha >= 128;
                    alwaysTransparent &= oldAlpha < 128 && newAlpha < 128;
                    if (!identical && !alwaysOpaque && !alwaysTransparent)
                        return false;
                }
            }
            return true;
        }
    }

    bool RenderContext_rhi::ValidAtlasUpdate(AtlasUpdate update) {
        if (!initialized || !atlas.used || !update.rgba || update.tile < 0 ||
            update.tile / kAtlasPageTiles >= kAtlasMaxPages)
            return false;
        const TexRec& page = AtlasPage(update.tile / kAtlasPageTiles);
        return page.used && update.tile % kAtlasPageTiles < AtlasPageRoom(page);
    }

    int RenderContext_rhi::VanillaTilePixels() const {
        // An animation step can make an OpenGL ES driver copy the whole atlas.
        return gpu.Api() == conduit::api::gles ? 16 : 32;
    }

    bool RenderContext_rhi::DrawsAtlasTile(int tile) const {
        return meshes.DrawsAtlasTile(static_cast<uint16_t>(tile)) ||
               (frame.portalOverlay > 0 && static_cast<int>(frame.portalTile) == tile);
    }

    void RenderContext_rhi::UpdateAtlasRegion(int tile, const uint8_t* rgba) {
        if (!ValidAtlasUpdate({tile, rgba}))
            return;
        const size_t tileBytes = static_cast<size_t>(tileSize) * tileSize * 4;
        const uint64_t key = gpu::TileMipKey(rgba, tileBytes, static_cast<uint32_t>(tileSize));
        ApplyAtlasUpdate({tile, rgba}, key, {});
    }

    void RenderContext_rhi::UpdateAtlasRegions(std::span<const AtlasUpdate> updates, ThreadPool& workers) {
        const size_t tileBytes = static_cast<size_t>(tileSize) * tileSize * 4;
        // Keep small ticks inline. Allow one helper per eight 64px tiles' worth of input.
        constexpr size_t bytesPerHelper = 128u << 10;
        constexpr size_t mipBudget = 2u << 20;
        const size_t batch = gpu::MipBatchSize(tileBytes, updates.size(), mipBudget);
        if (!workers.Size() || batch < 2 || batch * tileBytes < bytesPerHelper) {
            RenderContext::UpdateAtlasRegions(updates, workers);
            return;
        }
        struct Pending {
            AtlasUpdate update;
            uint64_t key = 0;
            gpu::TileMips built;
        };
        std::vector<Pending> pending;
        pending.reserve(batch);
        while (!updates.empty()) {
            const auto part = updates.first(std::min(batch, updates.size()));
            pending.clear();
            for (const auto& update : part)
                if (ValidAtlasUpdate(update))
                    pending.push_back({update, 0, {}});
            // Only read the cache until all workers have joined. The render thread
            // owns LRU eviction, revision counters, and all GPU writes.
            auto* secondary = gpu.ProbeAdapter();
            auto* atlas = secondary ? secondary->Atlas() : nullptr;
            const size_t limit = atlas ? gpu::SecondaryAtlas::Capacity(tileSize) : 0;
            const size_t helpers = pending.size() * tileBytes / bytesPerHelper;
            if (!limit || helpers == 0) {
                workers.ParallelFor(
                    pending.size(),
                    [&](size_t i) {
                        auto& job = pending[i];
                        job.key =
                            gpu::TileMipKey(job.update.rgba, tileBytes, static_cast<uint32_t>(tileSize));
                        if (!animatedTiles.Find(job.key))
                            job.built =
                                gpu::BuildTileMips(tileSize, job.update.rgba, gpu::TileBase::BorrowUnchanged);
                    },
                    helpers);
            } else {
                workers.ParallelFor(
                    pending.size(),
                    [&](size_t i) {
                        auto& job = pending[i];
                        job.key =
                            gpu::TileMipKey(job.update.rgba, tileBytes, static_cast<uint32_t>(tileSize));
                    },
                    helpers);
                std::vector<Pending*> misses;
                for (auto& job : pending)
                    if (!animatedTiles.Find(job.key))
                        misses.push_back(&job);
                size_t split = std::min(limit, misses.size() / 2);
                if (split * tileBytes < 65536)
                    split = 0;
                if (split) {
                    std::vector<uint8_t> packed(split * tileBytes);
                    for (size_t i = 0; i < split; ++i)
                        std::memcpy(packed.data() + i * tileBytes, misses[i]->update.rgba, tileBytes);
                    if (!atlas->Begin(packed.data(), static_cast<unsigned>(split), tileSize))
                        split = 0;
                }
                const auto build = [&](size_t i) {
                    auto& job = *misses[i];
                    job.built = gpu::BuildTileMips(tileSize, job.update.rgba, gpu::TileBase::BorrowUnchanged);
                };
                workers.ParallelFor(
                    misses.size() - split,
                    [&](size_t i) {
                        build(i + split);
                    },
                    helpers);
                if (split) {
                    const auto* pixels = atlas->Finish(false);
                    if (pixels) {
                        const auto test =
                            gpu::BuildTileMips(tileSize, misses[0]->update.rgba, gpu::TileBase::Copy);
                        if (std::memcmp(pixels, test[0].data(), tileBytes) ||
                            std::memcmp(pixels + tileBytes, test[1].data(), tileBytes / 4))
                            pixels = nullptr;
                    }
                    workers.ParallelFor(
                        split,
                        [&](size_t i) {
                            if (pixels)
                                misses[i]->built =
                                    CompleteTile(tileSize, pixels + i * (tileBytes + tileBytes / 4));
                            else
                                build(i);
                        },
                        helpers);
                }
            }
            for (auto& job : pending)
                ApplyAtlasUpdate(job.update, job.key, std::move(job.built));
            updates = updates.subspan(part.size());
        }
    }

    void RenderContext_rhi::ApplyAtlasUpdate(AtlasUpdate update, uint64_t key, gpu::TileMips prepared) {
        const auto [tile, rgba] = update;
        const TexRec& page = AtlasPage(tile / kAtlasPageTiles);
        const AtlasCell cell = AtlasCellOf(tile % kAtlasPageTiles, atlasGrid);
        const size_t tileBytes = static_cast<size_t>(tileSize) * tileSize * 4;
        const auto& levels = animatedTiles.Get(key, [&] {
            if (!prepared.empty())
                return std::move(prepared);
            // A hit during preparation may have been evicted by an earlier tile.
            return gpu::BuildTileMips(tileSize, rgba, gpu::TileBase::BorrowUnchanged);
        });
        const AnimationMips mips{levels, {rgba, tileBytes}};
        if (levels.empty() || mips[0].size() != tileBytes)
            return;
        const size_t offset = static_cast<size_t>(tile) * tileBytes;
        const bool backed =
            tile < atlasTiles && offset <= atlasSource.size() && tileBytes <= atlasSource.size() - offset;
        std::optional<AnimationMips> previous;
        if (backed) {
            if (const auto it = uploadedAnimationKeys.find(tile); it != uploadedAnimationKeys.end()) {
                const auto* old = animatedTiles.Find(it->second);
                const std::span<const uint8_t> uploaded{atlasSource.data() + offset, tileBytes};
                if (old && old->size() == levels.size() &&
                    (old->front().empty() || std::ranges::equal(old->front(), uploaded)))
                    previous.emplace(AnimationMips{*old, uploaded});
            }
        }
        // Cache eviction or a rebuilt page deliberately falls back to all uploads.
        // The entire chain is generated from the final (colour-bled) base bytes.
        if (previous && std::ranges::equal((*previous)[0], mips[0]))
            return;
        ++atlasShadowRevision;
        const bool trackCoverage = gpu.Api() == conduit::api::metal;
        if (trackCoverage && meshes.OpaqueUsesTexture(static_cast<uint16_t>(tile)))
            ++surfaceAtlasRevision;
        if (trackCoverage && !changingCutoutOverflow &&
            meshes.CutoutUsesTexture(static_cast<uint16_t>(tile))) {
            const auto changing = std::span(changingCutoutTextures).first(changingCutoutCount);
            if (std::ranges::find(changing, static_cast<uint16_t>(tile)) == changing.end() &&
                (!previous || !SameAlphaCoverage(*previous, mips))) {
                ++atlasCoverageRevision;
                if (changingCutoutCount < changingCutoutTextures.size()) {
                    changingCutoutTextures[changingCutoutCount++] = static_cast<uint16_t>(tile);
                } else {
                    changingCutoutOverflow = true;
                }
            }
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
        // A borrowed previous base points into atlasSource until the dirty checks finish.
        if (backed) {
            std::memcpy(atlasSource.data() + offset, mips[0].data(), tileBytes);
            uploadedAnimationKeys[tile] = key;
        }
    }

}
