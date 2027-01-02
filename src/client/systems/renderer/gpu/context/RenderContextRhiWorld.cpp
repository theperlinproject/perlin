#include "client/systems/renderer/gpu/device/IndirectPolicy.hpp"
#include "client/systems/renderer/gpu/terrain/ArenaMaintenancePolicy.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainIndexPattern.hpp"
#include "client/systems/renderer/gpu/pack/PackVisibilityPolicy.hpp"
#include "client/systems/renderer/gpu/passes/PostEffectPlan.hpp"
#include "client/systems/renderer/gpu/passes/DepthClearPolicy.hpp"
#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include "client/systems/renderer/SoftwareRayVolume.hpp"
#include "client/systems/blocks/RayMaterials.hpp"
#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/gpu/passes/PixelPosition.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainPlan.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include <bit>

#include "client/systems/renderer/CustomSky.hpp"

#include "client/systems/gfx/MaterialDb.hpp"
#include "util/Rgba.hpp"
#include "util/Env.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <thread>
#include <cstdio>
#include "util/Log.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/Platform.hpp"
#include "util/ThreadPool.hpp"

namespace perlin {
    void RenderContext_rhi::DropQueuedDraws() {
        terrainReplay.Invalidate();
        for (ViewData& v : views)
            v.draws.clear();
    }

    void RenderContext_rhi::FreeCustomSkyVb() {
        for (conduit::buffer_handle& b : customSkyVb)
            if (b) {
                gpu.ForgetBuffer(b);
                gpu.Dev().destroy(b);
            }
        customSkyVb.clear();
    }

    void RenderContext_rhi::UploadTileFlags(const std::vector<uint8_t>& flags) {
        if (!initialized)
            return;
        constexpr int kW = 256, kH = 64;
        tileFlagData = flags;
        std::vector<uint8_t> rgba(static_cast<size_t>(kW) * kH * 4, 0);
        for (size_t i = 0; i < flags.size() && i < static_cast<size_t>(kW) * kH; i++)
            rgba[i * 4] = flags[i];
        if (!tileFlagsTex.used)
            MakeTexture(tileFlagsTex, kW, kH, 1, 1, conduit::format::rgba8_unorm,
                        gpu::SamplerKind::PointClamp, "tile flags");
        if (tileFlagsTex.used)
            gpu.WriteTexture(tileFlagsTex.handle, 0, 0, 0, kW, kH, rgba.data());
    }

    void RenderContext_rhi::UploadCrosshair(const Texture& image) {
        if (!initialized || image.width < 1 || image.height < 1 ||
            image.pixels.size() < static_cast<size_t>(image.width) * image.height * 4)
            return;

        iconSource = image;
        if (MakeTexture(crosshair, static_cast<uint32_t>(image.width), static_cast<uint32_t>(image.height), 1,
                        1, conduit::format::rgba8_unorm, gpu::SamplerKind::PointClamp, "crosshair")) {
            std::vector<unsigned char> px(image.pixels.begin(),
                                          image.pixels.begin() +
                                              static_cast<size_t>(image.width) * image.height * 4);
            rgba::PremultiplyPixels(px.data(), px.data(), static_cast<size_t>(image.width) * image.height);
            gpu.WriteTexture(crosshair.handle, 0, 0, 0, crosshair.w, crosshair.h, px.data());
            crosshairPx = image.width;
        }
    }

    bool RenderContext_rhi::UpdateChunkMesh(int cx, int cz, const Tessellator& tess, uint64_t version) {
        return initialized && meshes.Update(false, cx, cz, 16, tess, version);
    }

    void RenderContext_rhi::RemoveChunkMesh(int cx, int cz) {
        if (initialized)
            meshes.Remove(false, cx, cz);
    }

    void RenderContext_rhi::SetRayMaterials(uint64_t library, int count, std::span<const uint8_t> bytes) {
        using namespace raymaterials;
        if (!WantsRayVolume() || (rayMaterialLibrary == library && rayMaterialCount == count &&
                                  rayMaterialTex.used == (count > 0)))
            return;
        FreeTexture(rayMaterialTex);
        rayMaterialLibrary = library;
        rayMaterialCount = count;
        post.upHistoryValid = false;
        if (count < 1 || count > kTiles)
            return;
        const int rows = kHeader + (count + kPerRow - 1) / kPerRow * kSide * 2;
        if (bytes.size() == size_t(rows) * kWidth * 4 &&
            MakeTexture(rayMaterialTex, kWidth, rows, 1, 1, conduit::format::rgba8_unorm,
                        gpu::SamplerKind::PointClamp, "ray material maps"))
            gpu.WriteTexture(rayMaterialTex.handle, 0, 0, 0, kWidth, rows, bytes.data());
    }

    void RenderContext_rhi::SetRayVolume(const std::array<int, 3>& origin, uint64_t revision,
                                         std::span<const uint8_t> pixels, const rayvolume::Changes* changes) {
        if (!WantsRayVolume() || pixels.size() != rayvolume::kBytes)
            return;
        const bool create = !rayVolumeTex.used;
        if (create &&
            !MakeTexture(rayVolumeTex, rayvolume::kTextureSize, rayvolume::kTextureHeight, 1, 1,
                         conduit::format::rgba8_unorm, gpu::SamplerKind::PointClamp, "software ray volume"))
            return;
        if (create || rayVolumeRevision != revision) {
            const auto upload = [&](rayvolume::RowRange rows) {
                if (rows.Count() > 0 && rows.first >= 0 && rows.end <= rayvolume::kTextureHeight)
                    gpu.WriteTexture(rayVolumeTex.handle, 0, 0, rows.first, rayvolume::kTextureSize,
                                     rows.Count(),
                                     pixels.data() + size_t(rows.first) * rayvolume::kTextureSize * 4);
            };
            if (create || !changes || revision != rayVolumeRevision + 1 ||
                changes->geometry.Count() + changes->materials.Count() + changes->lights.Count() ==
                    rayvolume::kTextureHeight)
                upload({0, rayvolume::kTextureHeight});
            else {
                upload(changes->geometry);
                upload(changes->materials);
                upload(changes->lights);
            }
            rayVolumeRevision = revision;
            // Existing temporal upscaler history must not mix different voxel scenes.
            post.upHistoryValid = false;
        }
        uni.Vec4("u_rayGrid", static_cast<float>(origin[0]) - frame.cameraPosition[0],
                 static_cast<float>(origin[1]) - frame.cameraPosition[1],
                 static_cast<float>(origin[2]) - frame.cameraPosition[2], rayMaterialTex.used ? 2.0f : 1.0f);
        rayVolumeReadyThisFrame = true;
        const int quality = rayQuality.Select(frame.packSettings[35], features.TakeRaySample());
        if (quality != lastRayQuality) {
            lastRayQuality = quality;
            post.upHistoryValid = false;
        }
        uni.Vec4("u_packEffects", frame.packSettings[32], frame.packSettings[33], frame.packSettings[34],
                 static_cast<float>(quality));
        // Modulo keeps the procedural sample hash precise at large coordinates.
        uni.Vec4("u_raySeed", static_cast<float>((origin[0] % 4096 + 4096) % 4096),
                 static_cast<float>((origin[1] % 4096 + 4096) % 4096),
                 static_cast<float>((origin[2] % 4096 + 4096) % 4096),
                 plan.temporal ? static_cast<float>(post.frameIndex % 16u + 1u) : 0.0f);
    }

    void RenderContext_rhi::UnloadLevelResources() {
        post.packLowValid = post.packWaiting = false;
        FreeTexture(rayMaterialTex);
        FreeTexture(rayVolumeTex);
        rayVolumeRevision = 0;
        rayQuality.Reset();
        lastRayQuality = -1;
        terrainCrossover.Reset();
        terrainTimingSample = {};
        ClearChunkMeshes();
        if (initialized) {
            DestroyStationaryTerrainTargets();
            meshes.RequestTrim();
        }
        // Most tiles of the next world are the same. Only a phone with little memory gives them back.
        if (!KeepsAtlas()) {
            FreeAtlas();
            std::vector<uint8_t>().swap(atlasSource);
            atlasTiles = 0;
        }
        uploadedAnimationKeys.clear();
        for (TexRec* texture : {&sunTex, &moonTex, &endSkyTex, &cloudMapTex, &tileFlagsTex, &crosshair})
            FreeTexture(*texture);
        animatedTiles.clear();
        std::vector<uint8_t>().swap(tileFlagData);
        sunSource = moonSource = endSkySource = cloudSource = iconSource = Texture{};
        cloudTexture = {};
        ++cloudTextureRevision;
        cloudBuilt = false;
        crosshairPx = 0;
    }

    void RenderContext_rhi::TrimChunkCaches() {
        if (!initialized)
            return;
        meshes.RequestTrim();
        terrain.RequestTrim();
        fixedCull.RequestTrim();
    }

    void RenderContext_rhi::ClearChunkMeshes() {
        if (initialized)
            meshes.Clear();
    }

    RenderContext_rhi::DrawState RenderContext_rhi::PassState(RenderLayer layer) const {
        DrawState s = Base(Program::TerrainSolid, true, true, conduit::compare_op::less);
        s.layout = terrainLayout;
        s.mask = conduit::color_mask::rgb;
        const auto blend = [&] {
            s.blend = true;
            s.srcColor = conduit::blend_factor::src_alpha;
            s.dstColor = conduit::blend_factor::inv_src_alpha;
            s.srcAlpha = conduit::blend_factor::one;
            s.dstAlpha = conduit::blend_factor::inv_src_alpha;
        };
        switch (layer) {
        case RenderLayer::Solid:
            s.mask = conduit::color_mask::all;
            s.cull = cullMode;
            break;
        case RenderLayer::Cutout:
            s.depthOp = conduit::compare_op::less_equal;
            s.mask = conduit::color_mask::all;
            break;
        case RenderLayer::CutoutCull:
            s.depthOp = conduit::compare_op::less_equal;
            s.mask = conduit::color_mask::all;
            s.cull = cullMode;
            break;
        case RenderLayer::TranslucentCull:
            s.cull = cullMode;
            s.depthWrite = false;
            blend();
            break;
        case RenderLayer::Translucent:
            blend();
            break;
        }
        return s;
    }

    void RenderContext_rhi::DrawLayer(RenderLayer layer, Program program, View view, bool late) {
        static const bool hideBlend = PERLIN_ENV("PERLIN_HIDE_TRANSLUCENT") != nullptr;
        if (hideBlend && (layer == RenderLayer::Translucent || layer == RenderLayer::TranslucentCull))
            return;
        const bool ordered = layer == RenderLayer::Translucent || layer == RenderLayer::TranslucentCull;
        const bool onGpu = gpuCullFrame && gpu::GpuTerrain::Handles(layer);
        const bool onFixed = fixedCullFrame && gpu::GpuChunkCull::Handles(layer);
        std::span<const gpu::ChunkMeshStore::Run> runs;
        if (onFixed) {
            terrainDraws.clear();
            if (late || fixedCull.Buckets(layer).empty())
                return;
        } else if (onGpu) {
            terrain.Draws(layer, late, terrainDraws);
        } else {
            terrainDraws.clear();
            if (late)
                return;
            // On mobile and Metal, filter directional groups before vertex processing.
            // Custom shaders can move vertices, so keep their original draw ranges.
            const auto api = gpu.Api();
            const bool tiled = api == conduit::api::metal || api == conduit::api::gles;
            static const bool disableFaces = PERLIN_ENV("PERLIN_NO_FACE_CULL") != nullptr;
            const bool filterFaces =
                features.On(gpu::GpuFeatures::FaceCull) ||
                (tiled && SplitSlot(layer) >= 0 && !disableFaces && !javaActive && !packActive &&
                 !PackRunning() && !softwareRayTracing && gpu::SafeModeLevel().load() == 0);
            const float* faceCamera =
                !ordered && filterFaces && gpu::GpuTerrain::Handles(layer) ? frame.cameraPosition : nullptr;
            if (layer == RenderLayer::TranslucentCull && !javaActive && !packActive && !PackRunning() &&
                !softwareRayTracing && !disableFaces && cullMode == conduit::cull_mode::back)
                faceCamera = frame.cameraPosition;
            runs = meshes.CollectRunsView(layer, ordered, runScratch, faceCamera);
        }
        const bool traceJava = javaActive && PERLIN_ENV("PERLIN_JAVA_DBG");
        if (traceJava) {
            static int m = 0;
            if (m++ < 10)
                std::fprintf(stderr, "[javadbg] runs layer=%d count=%zu\n", static_cast<int>(layer),
                             runs.size());
        }
        if (!onFixed && (onGpu ? terrainDraws.empty() : runs.empty()))
            return;
        DrawState state = PassState(layer);
        state.program = program;
        state.layout = terrainLayout;

        SetMatrix(mvp);
        if (!javaActive) {
            const ViewData& world = views[static_cast<size_t>(View::World)];
            uni.Mat4("u_terrainClipFromRelative", glm::value_ptr(world.proj));
            if (packedTerrain && frame.dynMode)
                uni.Mat4("u_terrainRelativeFromPixel",
                         glm::value_ptr(gpu::RelativeFromPixel(world.proj, world.x, world.y, world.w, world.h)));
        }
        BindAtlas();
        BindTexture("s_lightmap", lightmap.handle, gpu::SamplerKind::LinearClamp);
        if (cloudMapTex.used)
            BindTexture("s_clouds", cloudMapTex.handle, gpu::SamplerKind::PointRepeat);
        if (!tileFlagsTex.used)
            UploadTileFlags({});
        BindTexture("s_tileFlags", tileFlagsTex.handle, gpu::SamplerKind::PointClamp);
        BindShadowSampling();
        // colortex15 is unused by the bundled terrain passes; sharing its binding
        // avoids increasing the descriptor count on legacy/mobile/web devices.
        if (softwareRayTracing && !javaActive && rayVolumeTex.used) {
            BindTexture("s_colortex15", rayVolumeTex.handle, gpu::SamplerKind::PointClamp);
            if (rayMaterialTex.used)
                BindTexture("s_colortex14", rayMaterialTex.handle, gpu::SamplerKind::PointClamp);
        }
        if (javaActive)
            BindJavaExtras();
        if (javaActive && ordered && post.sceneValid) {
            BindTexture("s_gaux2", post.javaC5, gpu::SamplerKind::PointClamp);
            BindTexture("s_colortex0", post.sceneColor, gpu::SamplerKind::LinearClamp);
            BindTexture("s_sceneDepth", post.sceneDepth, gpu::SamplerKind::PointClamp);
            BindTexture("s_depth", post.sceneDepth, gpu::SamplerKind::PointClamp);
        }
        if (ordered && post.sceneValid) {
            BindTexture("s_sceneColor", post.sceneColor, gpu::SamplerKind::LinearClamp);
            BindTexture("s_sceneDepth", post.sceneDepth, gpu::SamplerKind::PointClamp);
            uni.Vec4("u_sceneInfo", 1.0f, 0.0f, 0.0f, 0.0f);
        } else {
            uni.Vec4("u_sceneInfo", 0.0f, 0.0f, 0.0f, 0.0f);
        }

        // Opaque depth prepass (selected per device by the tuner): depth-only
        // copies of the early solid draws go first, then the colour draws test
        // for equal depth without writing it, so each visible pixel is shaded
        // once. A layout whose depth pipeline is unavailable keeps the normal
        // single-pass state for its draws.
        const bool prepass = terrainPrepass && layer == RenderLayer::Solid && view == View::World && !late &&
                             ProgramIndex(Program::TerrainDepth) >= 0;
        const size_t drawsBegin = views[static_cast<size_t>(view)].draws.size();
        DrawCall templates[3], depthTemplates[3];
        bool attempted[3] = {}, valid[3] = {}, depthOk[3] = {};
        const auto templateFor = [&](uint32_t page) -> DrawCall* {
            const auto stride = meshes.VertexStride(page);
            const unsigned packed = stride == gpu::kHalfPositionVertexBytes ? 2u
                                    : stride == gpu::kHalfUvVertexBytes     ? 1u
                                                                            : 0u;
            if (!attempted[packed]) {
                attempted[packed] = true;
                state.layout = packed == 2   ? gpu::VertexLayout::TerrainCompactHalfPosition
                               : packed == 1 ? gpu::VertexLayout::TerrainCompactHalfUv
                                             : terrainLayout;
                DrawState colour = state;
                if (prepass) {
                    DrawState depthOnly = state;
                    depthOnly.program = Program::TerrainDepth;
                    depthOnly.mask = conduit::color_mask::none;
                    depthOnly.depthWrite = true;
                    const auto ready = [&](const DrawCall& t) {
                        return gpu.Dev().get_pipeline_status(t.pipeline) == conduit::pipeline_status::ready;
                    };
                    DrawState equal = colour;
                    equal.depthWrite = false;
                    equal.depthOp = conduit::compare_op::less_equal;
                    // Both pipelines must be ready: a still-compiling depth
                    // pipeline would leave the no-write colour pass without depth.
                    depthOk[packed] = Prepare(view, depthOnly, depthTemplates[packed]) &&
                                      ready(depthTemplates[packed]) &&
                                      Prepare(view, equal, templates[packed]) && ready(templates[packed]);
                    if (depthOk[packed]) {
                        valid[packed] = true;
                        return &templates[packed];
                    }
                }
                valid[packed] = Prepare(view, colour, templates[packed]);
                if (!valid[packed] && !ordered)
                    terrainReplay.Invalidate();
            }
            return valid[packed] ? &templates[packed] : nullptr;
        };
        if (traceJava) {
            static int n = 0;
            if (n++ % 300 == 0)
                std::fprintf(stderr, "[javadbg] draw layer=%d prog=%d runs=%zu pid=%d\n",
                             static_cast<int>(layer), static_cast<int>(program), runs.size(),
                             ProgramIndex(program));
        }
        const bool multi = UseMultiDraw();
        if (onGpu) {
            for (const gpu::GpuTerrain::Draw& d : terrainDraws) {
                const DrawCall* selected = templateFor(d.page);
                if (!selected)
                    continue;
                DrawCall dc = *selected;
                dc.vertices = meshes.Vertices(d.page);
                dc.vertexOffset = 0;
                dc.indices = terrain.LocalIndices() ? meshes.LocalIndices() : meshes.Indices(d.page, layer);
                dc.indexOffset = 0;
                dc.indexType = terrain.LocalIndices() ? conduit::index_type::u16 : conduit::index_type::u32;
                dc.indirect = terrain.Commands(late);
                dc.indirectOffset = d.commandOffset;
                dc.indirectDraws = d.maxDraws;
                dc.countBuffer = terrain.Counts();
                dc.countOffset = d.countOffset;
                if (terrain.SkippingHiddenFaces()) {
                    dc.indices = terrain.Faces().Indices();
                    dc.indexType = conduit::index_type::u32;
                    dc.indirect = terrain.Faces().Commands();
                    dc.countBuffer = {};
                }
                views[static_cast<size_t>(view)].draws.push_back(dc);
            }
        }
        if (onFixed) {
            for (const auto& d : fixedCull.Buckets(layer)) {
                const DrawCall* selected = templateFor(d.page);
                if (!selected)
                    continue;
                DrawCall dc = *selected;
                dc.vertices = meshes.Vertices(d.page);
                dc.indices = meshes.Indices(d.page, layer);
                dc.indexType = conduit::index_type::u32;
                dc.indirect = fixedCull.Commands();
                dc.indirectOffset = uint64_t{d.firstCommand} * sizeof(conduit::draw_indexed_indirect_command);
                dc.indirectDraws = d.commands;
                views[static_cast<size_t>(view)].draws.push_back(dc);
            }
        }
        const auto api = gpu.Api();
        const bool androidGl = platform::kOs == platform::Os::Android && api == conduit::api::gles;
        const bool canGather = !multi && runs.size() >= 3;
        const bool stock = !runs.empty() && !javaActive && !packActive && !PackRunning() &&
                           gpu::SafeModeLevel().load() == 0 && builtinPrograms[static_cast<size_t>(program)];
        bool uploadingBlend = false;
        const bool nativeBlend = api == conduit::api::vulkan || api == conduit::api::d3d12 ||
                                 api == conduit::api::d3d11 || androidGl;
        if (ordered && stock && view == View::Late && (nativeBlend || CanCacheStockTerrain())) {
            const uint64_t byteBudget = (nativeBlend ? (platform::kDesktop ? 8u : 2u) : 24u) << 20;
            const auto gatheredBlend = meshes.GatherBlendedTerrain(layer, runs, byteBudget);
            uploadingBlend = nativeBlend && gatheredBlend.uploading;
            if (gatheredBlend.vertices) {
                for (const auto& batch : gatheredBlend.batches)
                    if (const auto* selected = templateFor(batch.page)) {
                        DrawCall dc = *selected;
                        dc.vertices = gatheredBlend.vertices;
                        dc.vertexOffset = batch.vertexOffset;
                        dc.indices = meshes.Indices(batch.page, layer);
                        dc.indexType = conduit::index_type::u32;
                        dc.count = batch.indices;
                        views[static_cast<size_t>(view)].draws.push_back(dc);
                    }
                return;
            }
        }
        auto localIndices = runs.empty() ? conduit::buffer_handle{} : CpuTerrainLocalIndices();
        gpu::ChunkMeshStore::GatheredTerrain gathered{};
        if (canGather && stock && !uploadingBlend && view == (ordered ? View::Late : View::World)) {
            constexpr uint32_t bytesPerLayer = (platform::kDesktop ? 8u : 2u) << 20;
            gathered = meshes.GatherDirectTerrain(layer, runs, bytesPerLayer / sizeof(uint32_t));
        }
        const bool allowLocal = !PERLIN_ENV("PERLIN_NO_CPU_LOCAL_INDICES");
        const bool glesLocal =
            androidGl && stock && gpu::GlesBaseVertex(gpu.Caps().adapter.api_version) && allowLocal;
        bool tryLocal = glesLocal;
        // Moving views miss the persistent index cache. All three native desktop
        // backends support base vertex on direct draws, independently of MDI.
        const bool desktopGather = platform::kDesktop && nativeBlend && stock && runs.size() >= 2 &&
                                   !meshes.UnderMemoryPressure() && (!multi || allowLocal);
        const bool metalGather = platform::kDesktop && api == conduit::api::metal && canGather && stock &&
                                 allowLocal && !meshes.UnderMemoryPressure();
        const bool gatherLocal = glesLocal || metalGather || (desktopGather && allowLocal);
        const bool transientGather =
            desktopGather || (canGather && stock && (androidGl || api == conduit::api::metal));
        const bool directOffsets = (desktopGather || metalGather) && NormalizeDirectOffsets();
        const bool smallDirect = desktopGather && UseSmallDirectDraws();
        const bool pairGather = desktopGather && gatherLocal && (!multi || smallDirect);
        const bool limitedPairs = pairGather && gpu::LimitedIndirectBudget(gpu.Caps().adapter);
        const uint32_t indirectLimit = desktopGather && multi ? gpu.Caps().limits.max_indirect_draw_count : 0;
        uint32_t budgetBytes = transientGather ? (androidGl ? 32u : 128u) << 10 : 0;
        const bool rangeGather = metalGather || (glesLocal && transientGather);
        if (rangeGather)
            budgetBytes = std::min(gpu::RangeGatherBytes(runs.size()), androidGl ? 256u << 10 : UINT32_MAX);
        const auto gatherable = [&](size_t i, size_t end) {
            // Only the first three runs decide whether to stop extending a direct batch.
            const auto prefix = runs.subspan(i, std::min<size_t>(3, end - i));
            const uint32_t capacity = budgetBytes / (gatherLocal ? 2u : 4u);
            return capacity && gpu::GatherableRuns(prefix, meshes.PatternIndices(), capacity).runs >= 3;
        };
        const auto fitsLocal = [&](size_t i) {
            return gpu::CanUseLocalCpuRun(runs[i].first, runs[i].count);
        };
        const auto joins = [&](size_t i, size_t j, size_t end) {
            return runs[j].page == runs[i].page &&
                   (multi ||
                    (!tryLocal && !gatherable(j, end) && (!localIndices || fitsLocal(j) == fitsLocal(i))));
        };
        auto batches = gathered.batches;
        for (size_t i = 0; i < runs.size();) {
            const uint32_t page = runs[i].page;
            const size_t end = batches.empty() ? runs.size() : batches.front().firstRun;
            if (i == end) {
                const auto& batch = batches.front();
                if (const auto* selected = templateFor(page)) {
                    DrawCall dc = *selected;
                    dc.vertices = meshes.Vertices(page);
                    dc.indices = gathered.indices;
                    dc.indexType = conduit::index_type::u32;
                    dc.first = batch.firstIndex;
                    dc.count = batch.indexCount;
                    views[static_cast<size_t>(view)].draws.push_back(dc);
                }
                i += batch.runCount;
                batches = batches.subspan(1);
                continue;
            }
            size_t j = i + 1;
            while (j < end && joins(i, j, end))
                j++;
            const DrawCall* selected = templateFor(page);
            if (!selected) {
                i = j;
                continue;
            }
            const auto vb = meshes.Vertices(page);
            const auto ib = meshes.Indices(page, layer);
            const bool pair = pairGather && j - i == 2;
            if (budgetBytes && vb && ib && (pair || !multi || j - i >= 3)) {
                const bool indirect = gpu::PlanCpuIndirect(j - i, multi, smallDirect, indirectLimit);
                const auto remaining = runs.subspan(i, end - i);
                gpu::TransientQuadBatch batch;
                if (pair)
                    batch = gpu::PlanDirectPair(runs.subspan(i, 2), meshes.PatternIndices(), budgetBytes,
                                                limitedPairs);
                else if (indirect)
                    batch =
                        gpu::PlanIndirectQuads(runs.subspan(i, j - i), meshes.PatternIndices(), budgetBytes,
                                               sizeof(conduit::draw_indexed_indirect_command));
                else if (rangeGather)
                    batch = gpu::PlanCompactQuads(remaining, meshes.PatternIndices(), budgetBytes);
                else
                    batch =
                        gpu::PlanTransientQuads(remaining, meshes.PatternIndices(), budgetBytes, gatherLocal);
                if (batch.draw.runs >= 3 || (pair && batch.draw.runs == 2)) {
                    const auto slice = gpu.IndexRing(batch.Bytes(), 4);
                    if (slice.data) {
                        DrawCall dc = *selected;
                        dc.vertices = vb;
                        dc.indices = slice.buffer;
                        dc.indexOffset = slice.offset;
                        // Keep the index ring bound across adjacent gathered pages.
                        if (const auto first = batch.FirstIndex(slice.offset); directOffsets && first) {
                            dc.first = *first;
                            dc.indexOffset = 0;
                        }
                        const auto source = runs.subspan(i, batch.draw.runs);
                        if (batch.local) {
                            gpu::GatherLocalQuads(slice.data, source, batch.origin);
                            dc.indexType = conduit::index_type::u16;
                            dc.baseVertex = static_cast<int32_t>(gpu::LocalVertexBase(batch.origin));
                        } else {
                            gpu::GatherQuadIndices(slice.data, source);
                            dc.indexType = conduit::index_type::u32;
                        }
                        dc.count = batch.draw.indices;
                        views[static_cast<size_t>(view)].draws.push_back(dc);
                        budgetBytes -= batch.Bytes();
                        i += batch.draw.runs;
                        continue;
                    }
                    budgetBytes = 0;
                }
            }
            if (tryLocal && gpu::LocalGlesTerrainRun(gpu.Caps().adapter.api_version, j - i, runs[i].first,
                                                     runs[i].count)) {
                if (meshes.EnsureLocalPattern())
                    localIndices = meshes.LocalIndices();
                tryLocal = false;
            }
            const auto pattern = androidGl && multi && j - i > 1 ? conduit::buffer_handle{} : localIndices;
            PushTerrainRuns(view, *selected, vb, ib, pattern, runs.subspan(i, j - i), multi);
            i = j;
        }
        if (prepass) {
            auto& draws = views[static_cast<size_t>(view)].draws;
            prepassScratch.clear();
            for (size_t i = drawsBegin; i < draws.size(); i++)
                for (unsigned k = 0; k < 3; k++)
                    if (depthOk[k] && valid[k] && draws[i].pipeline == templates[k].pipeline) {
                        DrawCall d = draws[i];
                        d.pipeline = depthTemplates[k].pipeline;
                        d.uniformChunk = depthTemplates[k].uniformChunk;
                        d.uniformOffset = depthTemplates[k].uniformOffset;
                        d.textures = depthTemplates[k].textures;
                        prepassScratch.push_back(d);
                        break;
                    }
            draws.insert(draws.begin() + static_cast<std::ptrdiff_t>(drawsBegin), prepassScratch.begin(),
                         prepassScratch.end());
        }
        if (traceJava && layer == RenderLayer::Solid && !runs.empty()) {
            static int q = 0;
            if (q++ < 3) {
                std::string msg = "[javadbg] solid runs=" + std::to_string(runs.size());
                for (size_t i = 0; i < runs.size() && i < 6; i++)
                    msg += " (p" + std::to_string(runs[i].page) + " f" + std::to_string(runs[i].first) +
                           " c" + std::to_string(runs[i].count) + ")";
                std::fprintf(stderr, "%s\n", msg.c_str());
            }
        }
        static const bool envMarkers = gpu::ForceGpuCull(PERLIN_ENV("PERLIN_GPU_MARKERS"));
        const bool labels = envMarkers || diagnostics::GpuMarkers();
        if (labels) {
            static constexpr const char* earlyLabels[] = {"terrain_solid", "terrain_cutout_double_sided",
                                                          "terrain_translucent", "terrain_cutout_culled",
                                                          "terrain_translucent_culled"};
            static constexpr const char* lateLabels[] = {
                "terrain_solid_late", "terrain_cutout_double_sided_late", "terrain_translucent_late",
                "terrain_cutout_culled_late", "terrain_translucent_culled_late"};
            auto& draws = views[static_cast<size_t>(view)].draws;
            for (size_t i = drawsBegin; i < draws.size(); ++i) {
                bool depthOnly = false;
                if (prepass)
                    for (unsigned k = 0; k < 3; ++k)
                        depthOnly |= depthOk[k] && draws[i].pipeline == depthTemplates[k].pipeline;
                draws[i].debugLabel = depthOnly
                                          ? "terrain_depth_prepass"
                                          : (late ? lateLabels : earlyLabels)[static_cast<size_t>(layer)];
            }
        }
        ResetBindings();
    }

    void RenderContext_rhi::DrawScreenTint() {
        const float* t = frame.screenTint;
        const bool portal = frame.portalOverlay > 0 && frame.portalTile >= 0 && atlas.used;
        if ((!portal && t[3] <= 0.001f) || !screenTri)
            return;
        BindAtlas();
        uni.Vec4("u_rdMaterial", frame.portalTile, portal ? frame.portalOverlay : 0.0f, 0, 0);
        uni.Vec4("u_modulator", t[0], t[1], t[2], t[3]);
        DrawState state = Base(Program::Screen, false, false, conduit::compare_op::always);
        state.cull = conduit::cull_mode::none;
        state.layout = gpu::VertexLayout::Position;
        state.mask = conduit::color_mask::rgb;
        state.blend = true;
        state.srcColor = conduit::blend_factor::src_alpha;
        state.dstColor = conduit::blend_factor::inv_src_alpha;
        state.srcAlpha = conduit::blend_factor::one;
        state.dstAlpha = conduit::blend_factor::inv_src_alpha;
        // The generated screen vertex shader uses u_mvp directly. Setting
        // view and projection alone leaves the last world transform active.
        const View target = PackRunning() ? View::Gui : View::Late;
        ViewData& vd = views[static_cast<size_t>(target)];
        const glm::mat4 savedView = vd.view, savedProj = vd.proj;
        vd.view = glm::mat4(1.0f);
        vd.proj = glm::mat4(1.0f);
        SetMatrix(glm::value_ptr(vd.proj));
        Submit(target, state, {screenTri, 0}, nullptr, conduit::index_type::u32, 0, 3);
        SetMatrix(mvp);
        vd.view = savedView;
        vd.proj = savedProj;
    }

    uint64_t RenderContext_rhi::CpuOpaqueIndices() {
        uint64_t total = 0;
        std::vector<gpu::ChunkMeshStore::Run> list;
        meshes.Select(Frustum::FromViewProjection(glm::make_mat4(frame.viewProjection)),
                      frame.cameraPosition[0], frame.cameraPosition[1], frame.cameraPosition[2],
                      chunkCullRadius, caveCulling, frame.timeSeconds);
        for (RenderLayer layer : gpu::GpuTerrain::kLayers) {
            meshes.CollectRuns(layer, false, list);
            for (const auto& r : list)
                total += r.count;
        }
        return total;
    }

    bool RenderContext_rhi::OcclusionTarget(uint32_t& w, uint32_t& h) const {
        for (const Stage& stage : stages) {
            if (stage.kind != Stage::Kind::Pass ||
                std::ranges::find(stage.views, View::World) == stage.views.end())
                continue;
            if (stage.toScreen) {
                if (!stage.useScreenDepth || !screenDepth)
                    return false;
                w = screenDepthW;
                h = screenDepthH;
                return true;
            }
            if (!stage.target.depth)
                return false;
            w = stage.target.w;
            h = stage.target.h;
            return w && h;
        }
        return false;
    }

    bool RenderContext_rhi::SplitForOcclusion(View early) {
        for (size_t i = 0; i < stages.size(); i++) {
            Stage& stage = stages[i];
            if (stage.kind != Stage::Kind::Pass)
                continue;
            const auto at = std::ranges::find(stage.views, early);
            if (at == stage.views.end())
                continue;
            Stage rest = stage;
            const auto worldIndex = at - stage.views.begin();
            rest.views.erase(rest.views.begin(), rest.views.begin() + worldIndex + 1);
            rest.views.insert(rest.views.begin(), View::WorldLate);
            rest.clearColor = rest.clearDepth = false;
            stage.views.resize(static_cast<size_t>(worldIndex + 1));
            Stage hook;
            hook.kind = Stage::Kind::Occlusion;
            stages.insert(stages.begin() + static_cast<std::ptrdiff_t>(i) + 1, {hook, rest});
            return true;
        }
        return false;
    }

    static bool CanAllocateTerrainImages(gpu::Gpu& device, uint64_t bytes) {
        const auto memory = device.Dev().query_memory_budget();
        const uint64_t usage = memory.device_usage + bytes;
        return usage >= memory.device_usage &&
               !gpu::TerrainMemoryPressure(false, memory.valid, memory.device_budget, usage);
    }

    bool RenderContext_rhi::QueueVisibilityProbe(uint32_t w, uint32_t h, bool includeCutout) {
        constexpr auto format = conduit::format::r32_uint;
        if (!conduit::has(gpu.Caps().format_support(format), conduit::format_use::color_target))
            return false;
        auto& dst = terrainVisibilityTarget;
        if (!dst.color || !dst.depth || dst.w != w || dst.h != h) {
            gpu.DestroyTexture(dst.color);
            gpu.DestroyTexture(dst.depth);
            dst = {};
            if (!CanAllocateTerrainImages(gpu, uint64_t{w} * h * 8))
                return false;
            conduit::texture_desc desc;
            desc.format = format;
            desc.width = w;
            desc.height = h;
            desc.usage = conduit::texture_usage::color_target | conduit::texture_usage::copy_src |
                         conduit::texture_usage::sampled;
            desc.name = "visible terrain quad IDs";
            dst.color = gpu.Dev().create_texture(desc);
            desc.format = conduit::format::d32_float;
            desc.usage = conduit::texture_usage::depth_target | conduit::texture_usage::sampled;
            desc.name = "terrain visibility depth";
            dst.depth = gpu.Dev().create_texture(desc);
            dst.w = w;
            dst.h = h;
            dst.colorFormat = format;
            if (!dst.color || !dst.depth)
                return false;
        }
        constexpr View view = View::TerrainVisibility;
        ViewData& ids = views[static_cast<size_t>(view)];
        ids.CopyStateFrom(views[static_cast<size_t>(View::World)]);
        ids.w = w;
        ids.h = h;
        ids.colorFormat = format;
        uni.Mat4("u_terrainClipFromRelative", glm::value_ptr(ids.proj));
        BindAtlas();
        if (includeCutout) {
            std::array<float, 32> changing{};
            std::copy_n(changingCutoutTextures.begin(), changingCutoutCount, changing.begin());
            uni.Set("u_dynLights", changing.data(), static_cast<uint32_t>(changing.size()));
        }
        uint32_t pages = 0, pageQuads = 0;
        const auto queueLayer = [&](RenderLayer layer) {
            DrawState state = PassState(layer);
            state.program =
                layer == RenderLayer::Solid ? Program::TerrainVisibility : Program::TerrainVisibilityCutout;
            const auto* faceCamera = layer == RenderLayer::Cutout ? nullptr : frame.cameraPosition;
            const auto runs = meshes.CollectRunsView(layer, false, runScratch, faceCamera);
            uint32_t activePage = ~0u;
            DrawCall draw;
            for (const auto& run : runs) {
                if (run.page >= (1u << gpu::StaticDepthGrid::pageBits) ||
                    (uint64_t{run.first} + run.count) / kIndicesPerQuad > gpu::StaticDepthGrid::quadMask)
                    return false;
                pages = std::max(pages, run.page + 1);
                pageQuads = std::max(pageQuads, (run.first + run.count) / kIndicesPerQuad);
                if (activePage != run.page) {
                    activePage = run.page;
                    uni.Vec4("u_chunk", 1.0f, static_cast<float>(activePage),
                             static_cast<float>(changingCutoutCount), 0.0f);
                    const auto stride = meshes.VertexStride(activePage);
                    state.layout = stride == gpu::kHalfPositionVertexBytes
                                       ? gpu::VertexLayout::TerrainCompactHalfPosition
                                   : stride == gpu::kHalfUvVertexBytes
                                       ? gpu::VertexLayout::TerrainCompactHalfUv
                                       : terrainLayout;
                    if (!Prepare(view, state, draw) ||
                        gpu.Dev().get_pipeline_status(draw.pipeline) != conduit::pipeline_status::ready)
                        return false;
                    draw.vertices = meshes.Vertices(activePage);
                    draw.indices = meshes.Indices(activePage, layer);
                    draw.indexType = conduit::index_type::u32;
                }
                draw.first = run.first;
                draw.count = run.count;
                ids.draws.push_back(draw);
            }
            return true;
        };
        const bool ready =
            queueLayer(RenderLayer::Solid) &&
            (!includeCutout || (queueLayer(RenderLayer::Cutout) && queueLayer(RenderLayer::CutoutCull)));
        uni.Vec4("u_chunk", 1.0f, 0.0f, 0.0f, 0.0f);
        if (includeCutout)
            uni.Set("u_dynLights", &frame.dynLights[0][0], 32);
        if (!ready || ids.draws.empty()) {
            ids.draws.clear();
            return false;
        }
        Stage pass;
        pass.target = dst;
        pass.views = {view};
        pass.clearColor = pass.clearDepth = true;
        Stage readback;
        readback.kind = Stage::Kind::ReadVisibility;
        readback.target = dst;
        readback.visibilityPages = pages;
        readback.visibilityPageWords = ((pageQuads + 63) / 64) * 2;
        stages.insert(stages.begin(), {pass, readback});
        return true;
    }

    void RenderContext_rhi::DestroyStationaryTerrainTargets() {
        terrainReplay.Invalidate();
        for (const auto texture : {surfaceCache.target.color, surfaceCache.target.color1,
                                   surfaceCache.target.depth, surfaceCache.bakedColor}) {
            std::erase(postTextures, texture);
            gpu.DestroyTexture(texture);
        }
        surfaceCache = {};
        gpu.DestroyTexture(terrainVisibilityTarget.color);
        gpu.DestroyTexture(terrainVisibilityTarget.depth);
        terrainVisibilityTarget = {};
        terrain.ResetDepthProbe();
    }

    bool RenderContext_rhi::PrepareBakedTerrainSurface(const ViewData& world, bool sourceFresh,
                                                       DrawCall& resolve) {
        auto& cache = surfaceCache;
        const std::array<float, 3> fog{frame.fogColor[0], frame.fogColor[1], frame.fogColor[2]};
        const bool eightBit = world.colorFormat == conduit::format::bgra8_unorm ||
                              world.colorFormat == conduit::format::rgba8_unorm;
        const auto close = [=](float previous, float current) {
            // In an eight-bit target the intermediate fog color can vary by
            // at most a quarter of one code value before another bake.
            return eightBit ? std::abs(previous - current) <= 0.25f / 255.0f : previous == current;
        };
        if (sourceFresh || cache.bakeLightmap != lightmapRevision ||
            !std::ranges::equal(cache.bakeFog, fog, close)) {
            cache.bakeLightmap = lightmapRevision;
            cache.bakeFog = fog;
            cache.bakeFrames = 0;
            cache.baked = false;
        }
        // Several stable frames amortize the extra bake pass without keeping
        // the lightmap lookups active through most of a game tick.
        constexpr uint32_t bakeWarmup = 4;
        if (cache.bakeFrames < bakeWarmup) {
            ++cache.bakeFrames;
            return false;
        }
        const auto bakeFormat = world.colorFormat;
        if (cache.bakedColor && cache.bakeFormat != bakeFormat) {
            std::erase(postTextures, cache.bakedColor);
            gpu.DestroyTexture(cache.bakedColor);
            cache.bakedColor = {};
            cache.baked = false;
        }
        if (!cache.bakedColor) {
            const auto flags = gpu.Caps().format_support(bakeFormat);
            if (!conduit::has(flags, conduit::format_use::sampled) ||
                !conduit::has(flags, conduit::format_use::color_target))
                return false;
            if (!CanAllocateTerrainImages(gpu, uint64_t{world.w} * world.h *
                                                   conduit::get_format_info(bakeFormat).bytes_per_block))
                return false;
            conduit::texture_desc image;
            image.width = world.w;
            image.height = world.h;
            image.format = bakeFormat;
            image.usage = conduit::texture_usage::color_target | conduit::texture_usage::sampled;
            image.name = "cached lit terrain color";
            cache.bakedColor = gpu.Dev().create_texture(image);
            if (!cache.bakedColor)
                return false;
            cache.bakeFormat = bakeFormat;
        }
        const auto configure = [&](View view, DrawState state, DrawCall& draw) {
            state.layout = gpu::VertexLayout::Position;
            state.mask = conduit::color_mask::all;
            const bool ready = Prepare(view, state, draw) && gpu.Dev().get_pipeline_status(draw.pipeline) ==
                                                                 conduit::pipeline_status::ready;
            ResetBindings();
            return ready;
        };
        BindTexture("s_sceneColor", cache.bakedColor, gpu::SamplerKind::PointClamp);
        BindTexture("s_sceneDepth", cache.target.depth, gpu::SamplerKind::PointClamp);
        DrawCall replay;
        if (!configure(View::World, Base(Program::TerrainSurfaceCopy, true, true, conduit::compare_op::less),
                       replay))
            return false;
        if (!cache.baked) {
            constexpr View view = View::TerrainSurfaceBake;
            auto& capture = views[static_cast<size_t>(view)];
            capture.CopyStateFrom(world);
            capture.depthFormat = conduit::format::unknown;
            capture.colorFormat = bakeFormat;
            BindTexture("s_sceneColor", cache.target.color, gpu::SamplerKind::PointClamp);
            BindTexture("s_colortex1", cache.target.color1, gpu::SamplerKind::PointClamp);
            BindTexture("s_lightmap", lightmap.handle, gpu::SamplerKind::LinearClamp);
            DrawCall bake;
            if (!configure(view, Base(Program::TerrainSurfaceBake, false, false, conduit::compare_op::always),
                           bake))
                return false;
            Push(view, bake, {screenTri, 0}, nullptr, conduit::index_type::u32, 0, 3);
            Stage stage;
            stage.target.color = cache.bakedColor;
            stage.target.colorFormat = bakeFormat;
            stage.target.w = world.w;
            stage.target.h = world.h;
            stage.views = {view};
            stage.overwrite = true;
            stages.insert(stages.begin(), stage);
            cache.baked = true;
        }
        if (std::ranges::find(postTextures, cache.bakedColor) == postTextures.end())
            postTextures.push_back(cache.bakedColor);
        resolve = replay;
        return true;
    }

    bool RenderContext_rhi::CanCacheStockTerrain() const {
        return !meshes.UnderMemoryPressure() && meshes.Chunks() >= gpu::TerrainReplay::metalProbeChunks &&
               gpu.Api() == conduit::api::metal;
    }

    bool RenderContext_rhi::PrepareReplayTarget(const ViewData& world) {
        auto& dst = surfaceCache.target;
        if (dst.color && !dst.color1 && dst.depth && dst.w == world.w && dst.h == world.h &&
            dst.colorFormat == world.colorFormat)
            return true;
        // A resize or format change invalidates both attachments. Never
        // sample a new, empty allocation as though it were the old image.
        if (dst.color || dst.depth) {
            DestroyStationaryTerrainTargets();
            return false;
        }
        const auto color = gpu.Caps().format_support(world.colorFormat);
        const auto depth = gpu.Caps().format_support(world.depthFormat);
        // The copy shader reads the R32_FLOAT view with Texture2D.Load.
        // D3D12 requires that operation even on translation layers which
        // advertise SHADER_LOAD but omit SHADER_SAMPLE for this view.
        const bool depthLoad =
            gpu.Api() == conduit::api::d3d12 && world.depthFormat == conduit::format::d32_float;
        if (!conduit::has(color, conduit::format_use::color_target) ||
            !conduit::has(color, conduit::format_use::sampled) ||
            !conduit::has(depth, conduit::format_use::depth_target) ||
            (!depthLoad && !conduit::has(depth, conduit::format_use::sampled)) ||
            !CanAllocateTerrainImages(gpu, uint64_t{world.w} * world.h * 8))
            return false;
        conduit::texture_desc image;
        image.width = dst.w = world.w;
        image.height = dst.h = world.h;
        image.format = dst.colorFormat = world.colorFormat;
        image.usage = conduit::texture_usage::color_target | conduit::texture_usage::sampled;
        image.name = "opaque terrain color";
        dst.color = gpu.Dev().create_texture(image);
        image.format = world.depthFormat;
        image.usage = conduit::texture_usage::depth_target | conduit::texture_usage::sampled;
        image.name = "opaque terrain depth";
        gpu::SetOptimizedDepthClear(image, true);
        dst.depth = gpu.Dev().create_texture(image);
        if (!dst.color || !dst.depth) {
            DestroyStationaryTerrainTargets();
            return false;
        }
        return true;
    }

    static bool TraceTerrainReplay(const gpu::Gpu& device) {
        return diagnostics::Profile().views && device.FrameNumber() % 256 < 2;
    }

    gpu::TerrainReplay::Action RenderContext_rhi::SelectTerrainReplay(const Frustum& frustum) {
        using Replay = gpu::TerrainReplay;
        const auto& world = views[static_cast<size_t>(View::World)];
        const auto api = gpu.Api();
        const auto chunks = meshes.Chunks();
        const uint64_t pixels = uint64_t{world.w} * world.h;
        const bool timed = gpu.Caps().features.timestamp_queries && api != conduit::api::d3d11;
        const bool desktop =
            api == conduit::api::d3d11 || api == conduit::api::d3d12 || api == conduit::api::vulkan;
        const bool candidate = api == conduit::api::metal
                                   ? Replay::CanTimeMetal(chunks, pixels, timed && !offscreen)
                                   : desktop && chunks >= (timed ? 128u : 512u) && pixels <= chunks * 8192ull;
        // A full-resolution depth and color read is only useful for substantial
        // geometry. Leave small views, moving lights and custom materials alone.
        static const bool disabled = PERLIN_ENV("PERLIN_NO_TERRAIN_REPLAY") != nullptr;
        // Stock bloom and spatial AA read the completed world. Replay just
        // the opaque draws into that same target before entities and effects.
        // A jittered projection, scaled surface or history pass cannot share it.
        const bool compatiblePost = desktop && !plan.temporal && !plan.scaled && !plan.blur &&
                                    !plan.sceneCopy && !frame.modPost.enabled && !JavaChainReady() &&
                                    post.worldColor && post.worldDepth && post.worldW == world.w &&
                                    post.worldH == world.h && post.worldFormat == world.colorFormat;
        if (!platform::kDesktop || !candidate || disabled || meshes.UnderMemoryPressure() || javaActive ||
            packActive || softwareRayTracing || spectatorCullGrace || (plan.active && !compatiblePost) ||
            gpu::SafeModeLevel().load() != 0 || frame.frameGenRequested || frame.holdPicture || frame.rgss ||
            (frame.dynCount && frame.dynMode) || shaderHold.requested || shaderHold.active ||
            shadow.building || terrainCrossover.TrialActive() || !screenDepth || !screenTri ||
            !world.reversedZ || world.colorCount != 1 || world.depthFormat != conduit::format::d32_float ||
            (world.colorFormat != conduit::format::bgra8_unorm &&
             world.colorFormat != conduit::format::rgba8_unorm) ||
            world.w != screenDepthW || world.h != screenDepthH || world.x || world.y || world.w > 4096 ||
            world.h > 4096 || ProgramIndex(Program::TerrainSurfaceCopy) < 0 ||
            ProgramIndex(Program::TerrainCutout) < 0) {
            if (TraceTerrainReplay(gpu))
                Log("profile",
                    "terrain replay rejected: candidate={} pressure={} post={} effects={} "
                    "dynamic={} trial={} screen={} size={}x{} shaders={} hold={} pack={} depth={} color={} "
                    "target={}x{} spectator={} shadow={}",
                    candidate, meshes.UnderMemoryPressure(), plan.active && !compatiblePost,
                    frame.frameGenRequested || frame.holdPicture || frame.rgss,
                    frame.dynCount && frame.dynMode, terrainCrossover.TrialActive(), screenDepth && screenTri,
                    world.w, world.h,
                    ProgramIndex(Program::TerrainSurfaceCopy) >= 0 &&
                        ProgramIndex(Program::TerrainCutout) >= 0,
                    shaderHold.requested || shaderHold.active, javaActive || packActive || softwareRayTracing,
                    world.reversedZ && world.depthFormat == conduit::format::d32_float,
                    static_cast<int>(world.colorFormat), screenDepthW, screenDepthH, spectatorCullGrace,
                    shadow.building);
            terrainReplay.Invalidate();
            return Replay::Action::Draw;
        }
        Replay::Scene scene;
        std::copy_n(glm::value_ptr(world.proj), 16, scene.projection.begin());
        std::copy_n(frame.cameraPosition, 3, scene.camera.begin());
        std::copy_n(frame.cameraRest, 3, scene.cameraRest.begin());
        std::memcpy(scene.planes.data(), frustum.planes, sizeof(frustum.planes));
        scene.mesh = meshes.MeshEpoch();
        scene.cave = meshes.CaveEpoch();
        scene.radius = chunkCullRadius;
        scene.cavesEnabled = caveCulling;
        const Replay::Lighting lighting{atlasShadowRevision,
                                        lightmapRevision,
                                        {frame.fogColor[0], frame.fogColor[1], frame.fogColor[2],
                                         frame.fogColor[3], frame.environmentalFogStart,
                                         frame.environmentalFogEnd, frame.renderDistanceFogStart,
                                         frame.renderDistanceFogEnd}};
        if (TraceTerrainReplay(gpu))
            Log("profile", "terrain replay change={} stable={} atlas={} lightmap={} mesh={} cave={}",
                terrainReplay.Change(scene, lighting), terrainReplay.Stable(), lighting.atlas,
                lighting.lightmap, scene.mesh, scene.cave);
        return terrainReplay.Select(scene, lighting);
    }

    bool RenderContext_rhi::PrepareReplayDraw(DrawCall& resolve) {
        if (!PrepareReplayTarget(views[static_cast<size_t>(View::World)]))
            return false;
        const auto& dst = surfaceCache.target;
        BindTexture("s_sceneColor", dst.color, gpu::SamplerKind::PointClamp);
        BindTexture("s_sceneDepth", dst.depth, gpu::SamplerKind::PointClamp);
        DrawState copy = Base(Program::TerrainSurfaceCopy, true, true, conduit::compare_op::less);
        copy.layout = gpu::VertexLayout::Position;
        copy.mask = conduit::color_mask::all;
        const bool ready = Prepare(View::World, copy, resolve) &&
                           gpu.Dev().get_pipeline_status(resolve.pipeline) == conduit::pipeline_status::ready;
        ResetBindings();
        if (!ready)
            return false;
        for (auto texture : {dst.color, dst.depth})
            if (std::ranges::find(postTextures, texture) == postTextures.end())
                postTextures.push_back(texture);
        return true;
    }

    bool RenderContext_rhi::CaptureTerrain(size_t first, const DrawCall& resolve) {
        auto& world = views[static_cast<size_t>(View::World)];
        auto& draws = world.draws;
        const auto opaque = std::span(draws).subspan(first);
        const auto ready = [&](const DrawCall& draw) {
            return gpu.Dev().get_pipeline_status(draw.pipeline) == conduit::pipeline_status::ready;
        };
        const auto& late = views[static_cast<size_t>(View::WorldLate)].draws;
        if (opaque.empty() || !terrainReplay.CanCapture() || !std::ranges::all_of(opaque, ready) ||
            !std::ranges::all_of(late, ready)) {
            terrainReplay.Invalidate();
            return false;
        }
        // Move only the opaque range to a matching attachment. This preserves
        // the stock pipelines, hardware mip selection, rasterization and order.
        auto& capture = views[static_cast<size_t>(View::TerrainSurface)];
        capture.CopyStateFrom(world);
        capture.draws.assign(opaque.begin(), opaque.end());
        draws.resize(first);
        Stage stage;
        stage.target = surfaceCache.target;
        stage.views = {View::TerrainSurface};
        stage.clearColor = stage.clearDepth = true;
        stages.insert(stages.begin(), std::move(stage));
        Push(View::World, resolve, {screenTri, 0}, nullptr, conduit::index_type::u32, 0, 3);
        terrainReplay.Captured();
        return true;
    }

    bool RenderContext_rhi::DrawCachedTerrainSurface() {
        const auto& world = views[static_cast<size_t>(View::World)];
        const auto canCache = [&](conduit::format candidate) {
            const auto supported = gpu.Caps().format_support(candidate);
            return conduit::has(supported, conduit::format_use::color_target) &&
                   conduit::has(supported, conduit::format_use::sampled);
        };
        const bool compact =
            canCache(conduit::format::rgba8_unorm) && canCache(conduit::format::rgb10a2_unorm);
        const auto format = compact ? conduit::format::rgba8_unorm : conduit::format::rgba16_float;
        const auto parameterFormat = compact ? conduit::format::rgb10a2_unorm : conduit::format::rgba16_float;
        if (gpu.Api() != conduit::api::metal || plan.active || offscreen || frame.frameGenRequested ||
            frame.holdPicture || frame.rgss || (frame.dynCount && frame.dynMode) || shaderHold.requested ||
            shaderHold.active || gpu.Caps().limits.max_color_targets < 2 || !canCache(format) ||
            !canCache(parameterFormat) || !screenDepth || (compact && frame.fogColor[3] > 1.0f) ||
            world.w != screenDepthW || world.h != screenDepthH || world.x || world.y || world.w > 4096 ||
            world.h > 4096) {
            surfaceCache.saved = false;
            surfaceCache.stableFrames = 0;
            return false;
        }
        const SurfaceCache::Key key{
            world.proj,
            glm::make_vec3(frame.cameraPosition),
            {frame.fogColor[3], frame.environmentalFogStart, frame.environmentalFogEnd,
             frame.renderDistanceFogStart, frame.renderDistanceFogEnd},
            meshes.VisibleSurfaceEpoch(),
            chunkCullRadius,
            caveCulling,
        };
        if (key != surfaceCache.key) {
            surfaceCache.key = key;
            surfaceCache.saved = false;
            surfaceCache.stableFrames = 0;
        }
        if (surfaceCache.stableFrames < 16) {
            ++surfaceCache.stableFrames;
            return false;
        }
        auto& target = surfaceCache.target;
        if (!target.color || !target.color1 || !target.depth) {
            gpu.DestroyTexture(target.color);
            gpu.DestroyTexture(target.color1);
            gpu.DestroyTexture(target.depth);
            target = {};
            const uint64_t pixelBytes = conduit::get_format_info(format).bytes_per_block +
                                        conduit::get_format_info(parameterFormat).bytes_per_block +
                                        sizeof(float);
            if (!CanAllocateTerrainImages(gpu, uint64_t{world.w} * world.h * pixelBytes))
                return false;
            conduit::texture_desc image;
            image.width = world.w;
            image.height = world.h;
            image.format = format;
            image.usage = conduit::texture_usage::color_target | conduit::texture_usage::sampled;
            image.name = "cached terrain texture color";
            target.color = gpu.Dev().create_texture(image);
            image.format = parameterFormat;
            image.name = "cached terrain lighting coordinates";
            target.color1 = gpu.Dev().create_texture(image);
            image.format = conduit::format::d32_float;
            image.usage = conduit::texture_usage::depth_target | conduit::texture_usage::sampled;
            image.name = "cached terrain surface depth";
            target.depth = gpu.Dev().create_texture(image);
            target.w = world.w;
            target.h = world.h;
            target.colorFormat = format;
            surfaceCache.parameterFormat = parameterFormat;
            if (!target.color || !target.color1 || !target.depth)
                return false;
        }
        BindTexture("s_sceneColor", target.color, gpu::SamplerKind::PointClamp);
        BindTexture("s_colortex1", target.color1, gpu::SamplerKind::PointClamp);
        BindTexture("s_sceneDepth", target.depth, gpu::SamplerKind::PointClamp);
        BindTexture("s_lightmap", lightmap.handle, gpu::SamplerKind::LinearClamp);
        DrawState shade = Base(Program::TerrainSurfaceShade, true, true, conduit::compare_op::less);
        shade.layout = gpu::VertexLayout::Position;
        shade.mask = conduit::color_mask::all;
        DrawCall resolve;
        const bool canShade =
            Prepare(View::World, shade, resolve) &&
            gpu.Dev().get_pipeline_status(resolve.pipeline) == conduit::pipeline_status::ready;
        ResetBindings();
        if (!canShade)
            return false;

        const bool sourceFresh = !surfaceCache.saved || surfaceCache.atlas != surfaceAtlasRevision;
        if (sourceFresh) {
            ViewData& capture = views[static_cast<size_t>(View::TerrainSurface)];
            capture.CopyStateFrom(world);
            capture.colorCount = 2;
            capture.colorFormat = format;
            capture.colorFormat1 = surfaceCache.parameterFormat;
            DrawLayer(RenderLayer::Solid, Program::TerrainSurface, View::TerrainSurface);
            DrawLayer(RenderLayer::Cutout, Program::TerrainSurfaceCutout, View::TerrainSurface);
            DrawLayer(RenderLayer::CutoutCull, Program::TerrainSurfaceCutout, View::TerrainSurface);
            if (capture.draws.empty() || !std::ranges::all_of(capture.draws, [&](const DrawCall& draw) {
                    return gpu.Dev().get_pipeline_status(draw.pipeline) == conduit::pipeline_status::ready;
                })) {
                capture.draws.clear();
                return false;
            }
            Stage stage;
            stage.target = target;
            stage.views = {View::TerrainSurface};
            stage.clearColor = stage.clearDepth = true;
            stages.insert(stages.begin(), stage);
            surfaceCache.atlas = surfaceAtlasRevision;
            surfaceCache.saved = true;
        }
        for (const auto texture : {target.color, target.color1, target.depth})
            if (std::ranges::find(postTextures, texture) == postTextures.end())
                postTextures.push_back(texture);
        PrepareBakedTerrainSurface(world, sourceFresh, resolve);
        Push(View::World, resolve, {screenTri, 0}, nullptr, conduit::index_type::u32, 0, 3);
        return true;
    }

    gpu::GpuTerrain::FrameInput RenderContext_rhi::PackCullInput(const Frustum& frustum, bool caves) const {
        gpu::GpuTerrain::FrameInput in;
        in.frustum = frustum;
        in.clipFromWorld = ReverseDepth(glm::make_mat4(frame.viewProjection));
        const auto geometry = jpack->Geometry();
        // Packs draw into images whose first row is at the bottom.
        if (geometry == gpu::PackGeometry::Flipped)
            for (int col = 0; col < 4; ++col)
                in.clipFromWorld[col][1] = -in.clipFromWorld[col][1];
        std::copy_n(frame.cameraPosition, 3, in.camera);
        in.cullRadius = chunkCullRadius;
        in.caveCulling = caves;
        in.faceCull = features.On(gpu::GpuFeatures::FaceCull) && jpack->FaceCulling();
        in.forwardDepth = true;
        in.depthWidth = jpack->DepthWidth();
        in.depthHeight = jpack->DepthHeight();
        in.occlusion = !spectatorCullGrace && features.On(gpu::GpuFeatures::Occlusion) &&
                       (geometry == gpu::PackGeometry::Upright || geometry == gpu::PackGeometry::Flipped);
        return in;
    }

    void RenderContext_rhi::DrawChunkMeshes(const Frustum& frustum, float camX, float camZ) {
        if (!initialized || !frameOpen)
            return;
        // The visibility probe uses a second color attachment. Retire a
        // smaller direct cache before recording any probe commands.
        const bool switchToProbe =
            surfaceCache.target.color && !surfaceCache.target.color1 && CanCacheStockTerrain();
        if (switchToProbe || (meshes.UnderMemoryPressure() &&
                              (terrainVisibilityTarget.color || terrainVisibilityTarget.depth ||
                               surfaceCache.target.color || surfaceCache.target.depth)))
            DestroyStationaryTerrainTargets();
        const bool pack = PackRunning();
        // On native reversed-Z backends, stock sky shaders pin their depth to
        // the clear value. Drawing after opaque terrain avoids shading sky
        // pixels hidden by the world. Do not defer custom/pack skies.
        uint32_t depthWidth = 0, depthHeight = 0;
        const bool skyLate = !javaActive && !pack && !packActive && frame.sky.enabled &&
                             frame.sky.customCount == 0 && !meshes.Empty() &&
                             (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan) &&
                             gpu::SafeModeLevel().load() == 0 && OcclusionTarget(depthWidth, depthHeight);
        const auto projection = glm::make_mat4(frame.projection);
        constexpr float depthSkyExtent = 540.0f;
        const bool coversSky = -projection[3][2] >= depthSkyExtent * (-projection[2][2] - 1.0f);
        const bool depthSky = gpu.Api() == conduit::api::metal && !javaActive && !pack && !packActive &&
                              !plan.active && frame.sky.enabled && frame.sky.customCount == 0 &&
                              !meshes.Empty() && !CanCacheStockTerrain() && coversSky &&
                              gpu::SafeModeLevel().load() == 0 && OcclusionTarget(depthWidth, depthHeight) &&
                              DrawDepthSkyBackground();
        if (!pack && !skyLate && !depthSky)
            DrawSky();
        {
            frame::ProfileScope profile(frame::Profiler::TranslucentSort);
            meshes.ResortTranslucent(camX, frame.cameraPosition[1], camZ);
        }
        if (meshes.Empty()) {
            if (pack) {
                jpack->ClearGeometry();
                jpackGathered = true;
            }
            if (skyLate)
                DrawSky();
            DrawClouds();
            DrawScreenTint();
            return;
        }
        if (javaActive && PERLIN_ENV("PERLIN_JAVA_DBG")) {
            static int c = 0;
            if (c++ % 300 == 0) {
                size_t solidChunks = 0, total = 0;
                for (const auto& [key, g] : meshes.ChunkMap()) {
                    total++;
                    if (g.page >= 0 && g.layerCount[0])
                        solidChunks++;
                }
                std::fprintf(stderr, "[javadbg] census chunks=%zu solid=%zu\n", total, solidChunks);
            }
        }
        gpu::LastFrameNote().chunks.store(meshes.Chunks(), std::memory_order_relaxed);
        gpu::LastFrameNote().pages.store(meshes.Pages(), std::memory_order_relaxed);
        const bool forceGpu = gpu::ForceGpuCull(PERLIN_ENV("PERLIN_GPU_CULL")) ||
                              gpu::ForceGpuCull(PERLIN_ENV("PERLIN_OCCLUSION")) ||
                              gpu::ForceGpuCull(PERLIN_ENV("PERLIN_GPU_SHADOW_CULL"));
        const auto cpuStart = std::chrono::steady_clock::now();
        const bool shadowCasters = shadow.building && shadow.gpuCasters;
        constexpr size_t trialLimit = gpu::TerrainCrossover::maxSections;
        size_t sections = trialLimit + 1;
        if (meshes.Chunks() + meshes.LodTiles() <= trialLimit && !forceGpu && !shadowCasters) {
            sections = terrainSectionCount.Get(meshes.MeshEpoch(), [&] {
                // Count enough sections to compare both modes near the default
                // crossover; reuse the count until the mesh generation changes.
                constexpr size_t limit = gpu::TerrainCrossover::maxSections;
                size_t count = 0;
                for (const auto* map : {&meshes.ChunkMap(), &meshes.LodMap()}) {
                    for (const auto& entry : *map) {
                        count += entry.second.sections.size();
                        if (count > limit)
                            return limit + 1;
                    }
                }
                return count;
            });
        }
        const bool multiDraw = UseMultiDraw();
        const bool safeMode = gpu::SafeModeLevel().load() != 0;
        const bool hasQueries = gpu.Caps().features.timestamp_queries &&
                                (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan);
        const bool canTime = hasQueries && features.TimingAvailable();
        const gpu::TerrainPaths paths{
            .compact = !pack && multiDraw && terrain.Ready() && features.On(gpu::GpuFeatures::GpuCull),
            .fixed = !pack && multiDraw && !javaActive && !packActive && !safeMode && fixedCull.Ready(),
        };
        const auto terrainPlan = gpu::planTerrain(
            paths, {
                       .sections = sections,
                       .forceGpu = forceGpu,
                       .previousCpu = cpuTerrainSelected,
                       .canTime = canTime,
                       .comparable = !packActive && !javaActive && !safeMode && !frame.frameGenRequested &&
                                     !plan.temporal && !plan.blur && !diagnostics::Profile().enabled &&
                                     !PERLIN_ENV("PERLIN_NO_CULL_TUNING"),
                       .shadowCasters = shadowCasters,
                       .cpuLimit = gpu::IndirectPolicy(gpu.Caps().adapter).terrain_cpu,
                   });
        cpuTerrainSelected = terrainPlan.baselineCpu;
        const bool trialEligible = terrainPlan.measure;
        gpu::TerrainTimingKey key;
        if (trialEligible) {
            std::copy_n(frame.viewProjection, 16, key.projection.begin());
            std::copy_n(frame.cameraPosition, 3, key.camera.begin());
            key.path = terrainPlan.preferred;
            key.meshEpoch = meshes.MeshEpoch();
            key.caveEpoch = meshes.CaveEpoch();
            key.sections = static_cast<uint32_t>(sections);
            key.width = post.worldW ? post.worldW : gpu.TargetWidth();
            key.height = post.worldH ? post.worldH : gpu.TargetHeight();
            key.radius = chunkCullRadius;
            key.shadowQuality = frame.shadowQuality;
            key.shadowDistance = frame.shadowDistance;
            key.faces = features.On(gpu::GpuFeatures::FaceCull);
            key.cave = caveCulling;
            uint32_t dw = 0, dh = 0;
            key.occlusion =
                paths.compact && features.On(gpu::GpuFeatures::Occlusion) && OcclusionTarget(dw, dh);
            key.rgss = frame.rgss;
        }
        const auto selectTerrain = [&](const auto&... args) {
            if (!frame.measureFrameStages) {
                meshes.Select(args...);
                return;
            }
            const auto start = std::chrono::steady_clock::now();
            meshes.Select(args...);
            selectionMs +=
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        };
        const bool cpuTerrain = terrainCrossover.Select(key, trialEligible, terrainPlan.baselineCpu);
        terrainTimingSample = terrainCrossover.Sample();
        const bool wantGpu = !cpuTerrain && terrainPlan.preferred == gpu::TerrainPath::CompactCount;
        const bool wantFixed = !cpuTerrain && paths.fixed;
        if (cpuTerrain && terrain.Ready())
            terrain.SkipSelection();
        else if (!wantGpu && terrain.Ready())
            terrain.ResetOcclusionTiming();
        const Frustum terrainFrustum =
            pack ? gpu::PackTerrainFrustum(frustum, jpack->FrustumCulling()) : frustum;
        sectionView = {terrainFrustum, camX, camZ, chunkCullRadius, caveCulling && !pack};
        if (pack) {
            // The commands index the same expanded vertices as the pack's CPU path.
            // Translucent draws keep their order on the CPU.
            const bool packCaves = caveCulling && jpack->CaveCulling();
            if (packCaves && meshes.Chunks())
                meshes.UpdateCave(camX, frame.cameraPosition[1], camZ, frame.timeSeconds);
            if (!cpuTerrain && jpack->GpuTerrainEligible() && multiDraw &&
                !PERLIN_ENV("PERLIN_NO_GPU_CULL") && gpu::SafeModeLevel().load() == 0 &&
                meshes.Chunks() >= 64 && gpu.Caps().adapter.type != conduit::adapter_type::cpu) {
                if (terrain.Ready() && features.On(gpu::GpuFeatures::GpuCull) &&
                    !PERLIN_ENV("PERLIN_NO_PACK_CULL"))
                    gpuCullFrame = terrain.Prepare(PackCullInput(terrainFrustum, packCaves));
                if (!gpuCullFrame && !fixedCull.Ready() && !packFixedCullAttempted) {
                    packFixedCullAttempted = true;
                    if (!fixedCull.Init(gpu))
                        fixedCull.Shutdown();
                }
                if (!gpuCullFrame && fixedCull.PipelineReady())
                    fixedCullFrame =
                        fixedCull.Prepare(meshes, terrainFrustum, camX, camZ, chunkCullRadius, packCaves);
            }
            // The compute pass handles opaque visibility. Only sort transparent geometry on the CPU.
            selectTerrain(terrainFrustum, camX, frame.cameraPosition[1], camZ, chunkCullRadius, packCaves,
                          frame.timeSeconds, gpuCullFrame || fixedCullFrame);
            jpack->SetViewFrustum(terrainFrustum, chunkCullRadius);
            jpack->GatherGeometry(fixedCullFrame ? &fixedCull : nullptr, gpuCullFrame ? &terrain : nullptr);
            jpackGathered = true;
            if (jpack->VanillaClouds())
                DrawClouds();
            DrawScreenTint();
            return;
        }
        const gpu::StaticDepthGrid* depthGrid = nullptr;
        const bool stationaryTerrain = CanCacheStockTerrain() && !wantGpu && !wantFixed && !safeMode &&
                                       !javaActive && !packActive && !plan.temporal &&
                                       !frame.frameGenRequested && !shadowCasters;
        uint32_t probeWidth = 0, probeHeight = 0;
        const bool probeTarget =
            !spectatorCullGrace && stationaryTerrain && OcclusionTarget(probeWidth, probeHeight);
        const bool captureCutout =
            probeTarget && !frame.rgss && !changingCutoutOverflow && meshes.KnowsCutoutTextures();
        if (probeTarget) {
            const uint64_t sceneEpoch =
                meshes.ProbeSceneEpoch(terrainFrustum, camX, frame.cameraPosition[1], camZ, chunkCullRadius,
                                       caveCulling, frame.timeSeconds);
            depthGrid = terrain.PrepareDepthProbe(
                gpu, views[static_cast<size_t>(View::World)].proj, glm::make_vec3(frame.cameraPosition),
                probeWidth, probeHeight, sceneEpoch, captureCutout ? atlasCoverageRevision : 0, captureCutout,
                std::span(changingCutoutTextures).first(changingCutoutCount));
        } else {
            terrain.ResetDepthProbe();
        }
        selectTerrain(terrainFrustum, camX, frame.cameraPosition[1], camZ, chunkCullRadius, caveCulling,
                      frame.timeSeconds, wantGpu || wantFixed, depthGrid);
        if (probeTarget && terrain.WantsDepthProbe() &&
            !QueueVisibilityProbe(probeWidth, probeHeight, captureCutout))
            terrain.ResetDepthProbe();
        gpuCullFrame = fixedCullFrame = false;
        DrawCall replayDraw;
        // Both reuse and measure a view that stands still. The comparison is short and its result lasts.
        const bool measuringOcclusion = features.MeasuresOcclusion() && terrain.OcclusionUndecided();
        if (measuringOcclusion)
            terrainReplay.Invalidate();
        const auto replay =
            measuringOcclusion ? gpu::TerrainReplay::Action::Draw : SelectTerrainReplay(terrainFrustum);
        // Measure the entire trade-off, including recaptures after lighting
        // and animation ticks. Do not mix it with prepass or culling trials.
        const bool tuneReplay = replay != gpu::TerrainReplay::Action::Draw;
        bool useReplay = false;
        if (tuneReplay) {
            const auto& world = views[static_cast<size_t>(View::World)];
            tuner.SetBucket(gpu::DeviceTuner::BucketFor(world.w, world.h));
            const bool metal = gpu.Api() == conduit::api::metal;
            const bool measure = (canTime || metal) && !offscreen && !terrain.OcclusionTrialBusy();
            worldTuningFrame = true;
            tuner.BeginFrame(measure ? TunerSceneKey() : 0, measure);
            // Tile-based GPUs may be quicker redrawing than reading two
            // full-resolution images. Start with drawing and time both paths.
            useReplay = tuner.Choose(gpu::Tunable::TerrainReplay, true, !metal);
            if (metal && !useReplay && surfaceCache.target.color && !surfaceCache.target.color1 &&
                !tuner.TrialActive() && tuner.Decided(gpu::Tunable::TerrainReplay))
                DestroyStationaryTerrainTargets();
            if (useReplay && !PrepareReplayDraw(replayDraw)) {
                terrainReplay.Invalidate();
                tuner.Choose(gpu::Tunable::TerrainReplay, false, false);
                useReplay = false;
            }
            if (useReplay) {
                tuner.Choose(gpu::Tunable::TerrainPrepass, false, false);
                terrainPrepass = false;
                tunerSample = tuner.Sample();
            }
        }
        const bool reuse = useReplay && replay == gpu::TerrainReplay::Action::Replay;
        const bool capture = useReplay && replay == gpu::TerrainReplay::Action::Capture;
        if (tuneReplay && TraceTerrainReplay(gpu))
            Log("profile", "terrain replay choice={} target={} capture={} reuse={}",
                tuner.Value(gpu::Tunable::TerrainReplay), static_cast<bool>(surfaceCache.target.color),
                capture, reuse);
        // A short burst of edits can invalidate consecutive captures. Use the
        // same selector for each redraw until the view is reusable again.
        const bool cpuRefresh = !reuse && wantGpu && !forceGpu && gpu.Api() == conduit::api::d3d12 &&
                                !features.TimingAvailable() && terrainReplay.PreferCpuRefresh();
        if (cpuRefresh)
            terrain.SkipSelection();
        if (wantGpu && !reuse && !cpuRefresh) {
            gpu::GpuTerrain::FrameInput in;
            in.frustum = frustum;
            in.clipFromWorld = ReverseDepth(glm::make_mat4(frame.viewProjection));
            in.camera[0] = frame.cameraPosition[0];
            in.camera[1] = frame.cameraPosition[1];
            in.camera[2] = frame.cameraPosition[2];
            in.cullRadius = chunkCullRadius;
            in.caveCulling = caveCulling;
            uint32_t dw = 0, dh = 0;
            // Inside terrain, cave connectivity and cached pixels cannot be
            // trusted. The stock two-pass path retests every candidate against
            // this frame's depth, including newly exposed sections.
            const bool dx12 = gpu.Api() == conduit::api::d3d12;
            const bool currentDepth = dx12 && !pack && !packActive && !javaActive && !softwareRayTracing;
            in.unprovenOcclusion = features.MeasuresOcclusion();
            in.occlusion = (!capture || dx12) && (!spectatorCullGrace || currentDepth) &&
                           (features.On(gpu::GpuFeatures::Occlusion) || in.unprovenOcclusion) &&
                           OcclusionTarget(dw, dh);
            in.adaptiveOcclusion = (gpu.Caps().features.unified_memory ||
                                    gpu.Caps().adapter.type == conduit::adapter_type::integrated) &&
                                   !PERLIN_ENV("PERLIN_OCCLUSION");
            in.probeOcclusion = !tuneReplay && !terrainCrossover.TrialActive() && hasQueries &&
                                !PERLIN_ENV("PERLIN_OCCLUSION") &&
                                !PERLIN_ENV("PERLIN_NO_OCCLUSION_TUNING") && !frame.frameGenRequested &&
                                !packActive && !javaActive && !plan.temporal;
            in.measureOcclusion = in.probeOcclusion && canTime;
            in.faceCull = features.On(gpu::GpuFeatures::FaceCull);
            in.depthWidth = dw;
            in.depthHeight = dh;
            static const bool skipHiddenFaces = PERLIN_ENV("PERLIN_SKIP_HIDDEN_FACES") != nullptr;
            const ViewData& world = views[static_cast<size_t>(View::World)];
            in.skipHiddenFaces = skipHiddenFaces && !capture && !pack && !packActive && !javaActive &&
                                 !softwareRayTracing && !world.x && !world.y && world.w == dw && world.h == dh;
            gpuCullFrame = terrain.Prepare(in);
            if (gpuCullFrame && terrain.Occluding() && !capture && !SplitForOcclusion(View::World)) {
                in.occlusion = false;
                gpuCullFrame = terrain.Prepare(in);
            }
        }
        if (!reuse && !gpuCullFrame && !cpuRefresh && wantFixed) {
            fixedCullFrame = fixedCull.Prepare(meshes, frustum, camX, camZ, chunkCullRadius, caveCulling);
        }
        if (!reuse && trialEligible && !cpuTerrain && !(wantGpu ? gpuCullFrame : fixedCullFrame)) {
            terrainCrossover.Reset();
            terrainTimingSample = {};
        }
        if (!reuse && !gpuCullFrame && !fixedCullFrame && (wantGpu || wantFixed))
            selectTerrain(frustum, camX, frame.cameraPosition[1], camZ, chunkCullRadius, caveCulling,
                          frame.timeSeconds);
        {
            ViewData& early = views[static_cast<size_t>(View::World)];
            ViewData& lateView = views[static_cast<size_t>(View::WorldLate)];
            // The late pass needs the same camera and attachments, not the early draw commands.
            lateView.CopyStateFrom(early);
            lateView.draws.clear();
        }
        RenderShadows(frame.cameraPosition[0], frame.cameraPosition[1], frame.cameraPosition[2]);
        if (!useReplay) {
            // Measure, per device, whether the opaque depth prepass pays off.
            // Default before a measurement: on for immediate-mode GPUs, off for
            // tile-based ones whose hidden-surface removal already avoids overdraw.
            const auto& adapter = gpu.Caps().adapter;
            gpu::GpuFeatures::Profile profile;
            profile.vendor = adapter.vendor_id;
            profile.api = gpu.Api();
            // PT and terrain_depth share the same precise clip expression.
            // Keep their measurements separate from the much cheaper stock shader.
            const bool nativeRay =
                softwareRayTracing && (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan);
            // Stock D3D12 shares the precise clip transform with terrain_depth.
            // Start single-pass and only switch after measured wins on this device.
            const bool stockD3D = gpu.Api() == conduit::api::d3d12 && !nativeRay && !packActive &&
                                  !features.On(gpu::GpuFeatures::Occlusion) &&
                                  gpu.Caps().features.timestamp_queries && features.TimingAvailable() &&
                                  !frame.frameGenRequested;
            const bool supported =
                !PERLIN_ENV("PERLIN_NO_TERRAIN_PREPASS") &&
                (nativeRay || stockD3D || (gpu.Api() == conduit::api::vulkan && !packActive)) &&
                !javaActive && !PackRunning() && ProgramIndex(Program::TerrainDepth) >= 0 &&
                gpu::SafeModeLevel().load() == 0;
            const bool canMeasure = supported && gpu.Caps().features.timestamp_queries &&
                                    features.TimingAvailable() && !terrainCrossover.TrialActive() &&
                                    !(gpuCullFrame && terrain.OcclusionTrialBusy()) &&
                                    !frame.frameGenRequested;
            if (!tuneReplay) {
                tuner.SetBucket((nativeRay ? 64u : 0u) |
                                gpu::DeviceTuner::BucketFor(views[static_cast<size_t>(View::World)].w,
                                                            views[static_cast<size_t>(View::World)].h));
                worldTuningFrame = true;
                tuner.BeginFrame(canMeasure ? TunerSceneKey() : 0, canMeasure);
                tuner.Choose(gpu::Tunable::TerrainReplay, false, false);
            }
            // CPU Vulkan has to transform and rasterize every solid twice
            // with a prepass. Prefer one pass until timing proves otherwise.
            const bool softwareRaster = adapter.type == conduit::adapter_type::cpu;
            terrainPrepass =
                tuner.Choose(gpu::Tunable::TerrainPrepass, supported,
                             !stockD3D && !softwareRaster && !gpu::GpuFeatures::TileBased(profile));
            tunerSample = tuner.Sample();
        }

        const bool late = gpuCullFrame && terrain.Occluding();
        bool captured = false;
        if (reuse) {
            Push(View::World, replayDraw, {screenTri, 0}, nullptr, conduit::index_type::u32, 0, 3);
            replayedTerrain = true;
        } else if (!probeTarget || !DrawCachedTerrainSurface()) {
            const auto first = views[static_cast<size_t>(View::World)].draws.size();
            DrawLayer(RenderLayer::Solid, Program::TerrainSolid, View::World);
            DrawLayer(RenderLayer::Cutout, Program::TerrainCutout, View::World);
            DrawLayer(RenderLayer::CutoutCull, Program::TerrainCutout, View::World);
            if (late) {
                DrawLayer(RenderLayer::Solid, Program::TerrainSolid, View::WorldLate, true);
                DrawLayer(RenderLayer::Cutout, Program::TerrainCutout, View::WorldLate, true);
                DrawLayer(RenderLayer::CutoutCull, Program::TerrainCutout, View::WorldLate, true);
            }
            if (capture) {
                captured = CaptureTerrain(first, replayDraw);
                // Build Hi-Z from the attachment that received the early
                // terrain and finish the late draws there before resolving.
                // If capture failed, OcclusionTarget already found World.
                if (late)
                    SplitForOcclusion(captured ? View::TerrainSurface : View::World);
            }
        }
        if (skyLate || depthSky) {
            // The late occlusion pass is still opaque. Record the sky after
            // it, but always BEFORE entities and blended terrain.
            skyView = late && !captured ? View::WorldLate : View::World;
            DrawSky(true, !depthSky);
            lateSkyFrame = true;
            skyView = View::World;
        }
        DrawClouds();
        DrawLayer(RenderLayer::Translucent, Program::TerrainTranslucent, View::Late);
        DrawLayer(RenderLayer::TranslucentCull, Program::TerrainTranslucent, View::Late);
        DrawScreenTint();
        if (terrainTimingSample)
            terrainPreparationMs =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpuStart)
                    .count();
    }

}
