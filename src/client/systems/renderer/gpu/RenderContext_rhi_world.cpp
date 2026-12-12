#include "client/systems/renderer/gpu/SafeMode.hpp"
#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"
#include "client/systems/renderer/gpu/CullWorkPolicy.hpp"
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
#include <thread>
#include <cstdio>
#include "util/Log.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/ThreadPool.hpp"

namespace perlin {
    void RenderContext_rhi::DropQueuedDraws() {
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
            for (size_t i = 0; i + 3 < px.size(); i += 4) {
                if (px[i + 3] < 26) {
                    px[i] = px[i + 1] = px[i + 2] = 0;
                    px[i + 3] = 0;
                } else if (px[i + 3] < 255) {
                    for (int c = 0; c < 3; c++)
                        px[i + c] = static_cast<unsigned char>(px[i + c] * px[i + 3] / 255);
                }
            }
            gpu.WriteTexture(crosshair.handle, 0, 0, 0, crosshair.w, crosshair.h, px.data());
            crosshairPx = image.width;
        }
    }

    void RenderContext_rhi::UpdateChunkMesh(int cx, int cz, const Tessellator& tess, uint64_t version) {
        if (initialized)
            meshes.Update(false, cx, cz, 16, tess, version);
    }

    void RenderContext_rhi::RemoveChunkMesh(int cx, int cz) {
        if (initialized)
            meshes.Remove(false, cx, cz);
    }

    void RenderContext_rhi::UnloadLevelResources() {
        terrainCrossover.Reset();
        terrainTimingSample = {};
        ClearChunkMeshes();
        FreeAtlas();
        for (TexRec* texture : {&sunTex, &moonTex, &endSkyTex, &cloudMapTex, &tileFlagsTex, &crosshair})
            FreeTexture(*texture);
        animatedTiles.clear();
        std::vector<uint8_t>().swap(atlasSource);
        std::vector<uint8_t>().swap(tileFlagData);
        sunSource = moonSource = endSkySource = cloudSource = iconSource = Texture{};
        cloudTexture = {};
        cloudBuilt = false;
        atlasTiles = crosshairPx = 0;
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
            const float* faceCamera =
                !ordered && features.On(gpu::GpuFeatures::FaceCull) && gpu::GpuTerrain::Handles(layer)
                    ? frame.cameraPosition
                    : nullptr;
            runs = meshes.CollectRunsView(layer, ordered, runScratch, faceCamera);
        }
        if (javaActive && PERLIN_ENV("PERLIN_JAVA_DBG")) {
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
            const glm::mat4 relative =
                frame.hasRelativeViewProjection
                    ? ReverseDepth(glm::make_mat4(frame.relativeViewProjection))
                    : glm::translate(glm::make_mat4(mvp), glm::make_vec3(frame.cameraPosition));
            uni.Mat4("u_terrainClipFromRelative", glm::value_ptr(relative));
        }
        BindAtlas();
        BindTexture("s_lightmap", lightmap.handle, gpu::SamplerKind::LinearClamp);
        if (cloudMapTex.used)
            BindTexture("s_clouds", cloudMapTex.handle, gpu::SamplerKind::PointRepeat);
        if (!tileFlagsTex.used)
            UploadTileFlags({});
        BindTexture("s_tileFlags", tileFlagsTex.handle, gpu::SamplerKind::PointClamp);
        BindShadowSampling();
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
            }
            return valid[packed] ? &templates[packed] : nullptr;
        };
        if (javaActive && PERLIN_ENV("PERLIN_JAVA_DBG")) {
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
        for (size_t i = 0; i < runs.size();) {
            size_t j = i + 1;
            while (multi && j < runs.size() && runs[j].page == runs[i].page)
                j++;
            const uint32_t page = runs[i].page;
            const DrawCall* selected = templateFor(page);
            if (!selected) {
                i = j;
                continue;
            }
            if (!multi ||
                !PushRuns(view, *selected, meshes.Vertices(page), meshes.Indices(page, layer), runs, i, j)) {
                for (size_t k = i; k < j; k++) {
                    const Source vertices{meshes.Vertices(runs[k].page), 0};
                    const Source indices{meshes.Indices(runs[k].page, layer), 0};
                    Push(view, *selected, vertices, &indices, conduit::index_type::u32, runs[k].first,
                         runs[k].count);
                }
            }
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
        if (javaActive && PERLIN_ENV("PERLIN_JAVA_DBG") && layer == RenderLayer::Solid && !runs.empty()) {
            static int q = 0;
            if (q++ < 3) {
                std::string msg = "[javadbg] solid runs=" + std::to_string(runs.size());
                for (size_t i = 0; i < runs.size() && i < 6; i++)
                    msg += " (p" + std::to_string(runs[i].page) + " f" + std::to_string(runs[i].first) +
                           " c" + std::to_string(runs[i].count) + ")";
                std::fprintf(stderr, "%s\n", msg.c_str());
            }
        }
        ResetBindings();
    }

    void RenderContext_rhi::DrawScreenTint() {
        const float* t = frame.screenTint;
        if (t[3] <= 0.001f || !screenTri || PackRunning())
            return;
        uni.Vec4("u_modulator", t[0], t[1], t[2], t[3]);
        DrawState state = Base(Program::Screen, false, false, conduit::compare_op::less_equal);
        state.layout = gpu::VertexLayout::Position;
        state.mask = conduit::color_mask::rgb;
        state.blend = true;
        state.srcColor = conduit::blend_factor::src_alpha;
        state.dstColor = conduit::blend_factor::inv_src_alpha;
        state.srcAlpha = conduit::blend_factor::one;
        state.dstAlpha = conduit::blend_factor::inv_src_alpha;
        ViewData& vd = views[static_cast<size_t>(View::Late)];
        const glm::mat4 savedView = vd.view, savedProj = vd.proj;
        vd.view = glm::mat4(1.0f);
        vd.proj = glm::mat4(1.0f);
        Submit(View::Late, state, {screenTri, 0}, nullptr, conduit::index_type::u32, 0, 3);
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

    bool RenderContext_rhi::SplitForOcclusion() {
        for (size_t i = 0; i < stages.size(); i++) {
            Stage& stage = stages[i];
            if (stage.kind != Stage::Kind::Pass)
                continue;
            const auto at = std::ranges::find(stage.views, View::World);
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

    void RenderContext_rhi::DrawChunkMeshes(const Frustum& frustum, float camX, float camZ) {
        if (!initialized || !frameOpen)
            return;
        const bool pack = PackRunning();
        // On native reversed-Z backends, stock sky shaders pin their depth to
        // the clear value. Drawing after opaque terrain avoids shading sky
        // pixels hidden by the world. Do not defer custom/pack skies.
        uint32_t depthWidth = 0, depthHeight = 0;
        const bool skyLate = !javaActive && !pack && !packActive && frame.sky.enabled &&
                             frame.sky.customCount == 0 && !meshes.Empty() &&
                             (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan) &&
                             gpu::SafeModeLevel().load() == 0 && OcclusionTarget(depthWidth, depthHeight);
        if (!pack && !skyLate)
            DrawSky();
        meshes.ReleaseEmptyPages();
        meshes.ResortTranslucent(camX, frame.cameraPosition[1], camZ);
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
        gpu::LastFrameNote().width = static_cast<int>(post.worldW);
        gpu::LastFrameNote().height = static_cast<int>(post.worldH);
        const bool forceGpu = gpu::ForceGpuCull(PERLIN_ENV("PERLIN_GPU_CULL")) ||
                              gpu::ForceGpuCull(PERLIN_ENV("PERLIN_OCCLUSION")) ||
                              gpu::ForceGpuCull(PERLIN_ENV("PERLIN_GPU_SHADOW_CULL"));
        const auto cpuStart = std::chrono::steady_clock::now();
        const size_t cpuLimit = gpu::CpuTerrainLimit(cpuTerrainSelected);
        constexpr size_t trialLimit = gpu::TerrainCrossover::maxSections;
        size_t sections = trialLimit + 1;
        if (meshes.Chunks() + meshes.LodTiles() <= trialLimit && !forceGpu &&
            !(shadow.building && shadow.gpuCasters)) {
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
        const bool baselineCpu = gpu::PreferCpuCull(sections, cpuLimit, forceGpu);
        cpuTerrainSelected = baselineCpu;
        const bool trialEligible = !forceGpu && !pack && !packActive && !javaActive && terrain.Ready() &&
                                   UseMultiDraw() && features.On(gpu::GpuFeatures::GpuCull) &&
                                   gpu.Caps().features.timestamp_queries &&
                                   (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan) &&
                                   gpu::SafeModeLevel().load() == 0 && !diagnostics::Profile().enabled &&
                                   !PERLIN_ENV("PERLIN_NO_CULL_TUNING") && !frame.frameGenRequested &&
                                   !plan.temporal && !plan.blur && !(shadow.building && shadow.gpuCasters) &&
                                   sections >= gpu::TerrainCrossover::minSections && sections <= trialLimit;
        gpu::TerrainTimingKey key;
        if (trialEligible) {
            std::copy_n(frame.viewProjection, 16, key.projection.begin());
            std::copy_n(frame.cameraPosition, 3, key.camera.begin());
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
            key.occlusion = features.On(gpu::GpuFeatures::Occlusion) && OcclusionTarget(dw, dh);
            key.rgss = frame.rgss;
        }
        const bool cpuTerrain = terrainCrossover.Select(key, trialEligible, baselineCpu);
        terrainTimingSample = terrainCrossover.Sample();
        const bool wantGpu = !cpuTerrain && !pack && terrain.Ready() && UseMultiDraw() &&
                             features.On(gpu::GpuFeatures::GpuCull);
        const bool wantFixed = !cpuTerrain && !pack && !javaActive && !packActive &&
                               gpu::SafeModeLevel().load() == 0 && fixedCull.Ready() && UseMultiDraw();
        if (cpuTerrain && terrain.Ready())
            terrain.SkipSelection();
        else if (!wantGpu && terrain.Ready())
            terrain.ResetOcclusionTiming();
        meshes.Select(frustum, camX, frame.cameraPosition[1], camZ, chunkCullRadius, caveCulling,
                      frame.timeSeconds, wantGpu || wantFixed);
        if (pack) {

            jpack->SetViewFrustum(frustum);
            jpack->GatherGeometry(camX, frame.cameraPosition[1], camZ);
            jpackGathered = true;
            if (jpack->VanillaClouds())
                DrawClouds();
            DrawScreenTint();
            return;
        }
        gpuCullFrame = fixedCullFrame = false;
        if (wantGpu) {
            gpu::GpuTerrain::FrameInput in;
            in.frustum = frustum;
            in.clipFromWorld = ReverseDepth(glm::make_mat4(frame.viewProjection));
            in.camera[0] = frame.cameraPosition[0];
            in.camera[1] = frame.cameraPosition[1];
            in.camera[2] = frame.cameraPosition[2];
            in.cullRadius = chunkCullRadius;
            in.caveCulling = caveCulling;
            uint32_t dw = 0, dh = 0;
            in.occlusion = features.On(gpu::GpuFeatures::Occlusion) && OcclusionTarget(dw, dh);
            in.adaptiveOcclusion = (gpu.Caps().features.unified_memory ||
                                    gpu.Caps().adapter.type == conduit::adapter_type::integrated) &&
                                   !PERLIN_ENV("PERLIN_OCCLUSION");
            in.measureOcclusion = !terrainCrossover.TrialActive() && gpu.Caps().features.timestamp_queries &&
                                  (gpu.Api() == conduit::api::d3d12 || gpu.Api() == conduit::api::vulkan) &&
                                  !PERLIN_ENV("PERLIN_OCCLUSION") &&
                                  !PERLIN_ENV("PERLIN_NO_OCCLUSION_TUNING") && !frame.frameGenRequested &&
                                  !packActive && !javaActive && !plan.temporal;
            in.faceCull = features.On(gpu::GpuFeatures::FaceCull);
            in.depthWidth = dw;
            in.depthHeight = dh;
            gpuCullFrame = terrain.Prepare(in);
            if (gpuCullFrame && terrain.Occluding() && !SplitForOcclusion()) {
                in.occlusion = false;
                gpuCullFrame = terrain.Prepare(in);
            }
        }
        if (wantGpu && !gpuCullFrame && trialEligible) {
            terrainCrossover.Reset();
            terrainTimingSample = {};
        }
        if (!gpuCullFrame && wantFixed)
            fixedCullFrame = fixedCull.Prepare(meshes, frustum, camX, camZ, chunkCullRadius, caveCulling);
        if (!gpuCullFrame && !fixedCullFrame && (wantGpu || wantFixed))
            meshes.Select(frustum, camX, frame.cameraPosition[1], camZ, chunkCullRadius, caveCulling,
                          frame.timeSeconds);
        {
            ViewData& early = views[static_cast<size_t>(View::World)];
            ViewData& lateView = views[static_cast<size_t>(View::WorldLate)];
            // The late pass needs the same camera and attachments, not the early draw commands.
            lateView.CopyStateFrom(early);
            lateView.draws.clear();
        }
        RenderShadows(frame.cameraPosition[0], frame.cameraPosition[1], frame.cameraPosition[2]);
        {
            // Measure, per device, whether the opaque depth prepass pays off.
            // Default before a measurement: on for immediate-mode GPUs, off for
            // tile-based ones whose hidden-surface removal already avoids overdraw.
            const auto& adapter = gpu.Caps().adapter;
            gpu::GpuFeatures::Profile profile;
            profile.vendor = adapter.vendor_id;
            profile.api = gpu.Api();
            // Only the stock Vulkan path has a native pixel-equivalence test.
            // Keep the single-pass renderer on D3D12 and other unverified paths
            // until their depth and colour coverage has been validated on GPU.
            const bool supported = gpu.Api() == conduit::api::vulkan && !javaActive && !packActive &&
                                   !PackRunning() && ProgramIndex(Program::TerrainDepth) >= 0 &&
                                   gpu::SafeModeLevel().load() == 0;
            const bool canMeasure =
                supported && gpu.Caps().features.timestamp_queries && !terrainCrossover.TrialActive() &&
                !(gpuCullFrame && terrain.OcclusionTrialBusy()) && !frame.frameGenRequested;
            tuner.SetBucket(gpu::DeviceTuner::BucketFor(views[static_cast<size_t>(View::World)].w,
                                                        views[static_cast<size_t>(View::World)].h));
            tuner.BeginFrame(TunerSceneKey(), canMeasure);
            terrainPrepass =
                tuner.Choose(gpu::Tunable::TerrainPrepass, supported, !gpu::GpuFeatures::TileBased(profile));
            tunerSample = tuner.Sample();
        }
        DrawLayer(RenderLayer::Solid, Program::TerrainSolid, View::World);
        DrawLayer(RenderLayer::Cutout, Program::TerrainCutout, View::World);
        DrawLayer(RenderLayer::CutoutCull, Program::TerrainCutout, View::World);
        if (gpuCullFrame && terrain.Occluding()) {
            DrawLayer(RenderLayer::Solid, Program::TerrainSolid, View::WorldLate, true);
            DrawLayer(RenderLayer::Cutout, Program::TerrainCutout, View::WorldLate, true);
            DrawLayer(RenderLayer::CutoutCull, Program::TerrainCutout, View::WorldLate, true);
        }
        if (skyLate) {
            // The late occlusion pass is still opaque. Record the sky after
            // it, but always BEFORE entities and blended terrain.
            skyView = gpuCullFrame && terrain.Occluding() ? View::WorldLate : View::World;
            DrawSky(true);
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
