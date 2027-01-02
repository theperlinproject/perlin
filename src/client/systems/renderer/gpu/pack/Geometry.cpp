#include "client/systems/renderer/gpu/pack/PackVisibilityPolicy.hpp"
#include "client/systems/renderer/gpu/pack/FeedbackPoolPlan.hpp"
#include "client/systems/renderer/gpu/pack/PackAttachmentRouting.hpp"
#include "client/systems/renderer/gpu/pack/PackTargetPolicy.hpp"
#include "client/systems/renderer/gpu/pack/PackFrameWork.hpp"
#include "client/systems/renderer/gpu/pack/PackEntityPolicy.hpp"
#include "client/systems/renderer/gpu/pack/JavaPack.hpp"
#include "client/systems/javashaders/Biomes.hpp"
#include "util/Log.hpp"

#include "client/systems/javashaders/GlslangBridge.hpp"
#include "client/systems/javashaders/WebGpuTranslator.hpp"
#include "client/systems/javashaders/PackSource.hpp"
#include "client/systems/javashaders/PackTextureUtil.hpp"
#include "client/systems/javashaders/ShaderUsage.hpp"
#include "client/systems/renderer/gpu/pack/JavaProgramCache.hpp"
#include "client/systems/javashaders/GlslTokens.hpp"
#include "client/systems/renderer/gpu/pack/PackConvert.hpp"
#include "client/systems/renderer/gpu/pack/PackSkyMesh.hpp"
#include "util/ThreadPool.hpp"
#include "util/FileIo.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>

#include "client/systems/renderer/gpu/pack/ProgramHelpers.hpp"

namespace perlin::gpu {
    using namespace pack_detail;
    namespace {
        glm::mat4 ToMat(const float* m) {
            glm::mat4 out;
            std::memcpy(&out[0][0], m, sizeof(float) * 16);
            return out;
        }
        void FromMat(const glm::mat4& m, float* out) {
            std::memcpy(out, &m[0][0], sizeof(float) * 16);
        }

    }
    void JavaPack::BuildFrame(const FrameParams& params, const Output& out) {
        if (!passPipelinesRequested)
            RequestPassPipelines(out);
        const std::string_view dimension = instance ? std::string_view(instance->DimensionToken())
                                                    : std::string_view{};
        jshader::FrameTracker::Scene scene;
        scene.nether = dimension == "world-1";
        scene.end = dimension == "world1";
        scene.noSkyLight = noSkyLight;
        scene.atlasWidth = atlasWidth;
        scene.atlasHeight = gridRows * atlasTilePx;
        scene.viewWidth = static_cast<int>(width);
        scene.viewHeight = static_cast<int>(height);
        tracker.Update(params, config, scene, frameState);
        frameState.frameCounter = static_cast<int>(completedFrames & 0x7fffffffu);
        frameState.dynamicMode = params.dynMode;
        frameState.dynamicCount = params.dynMode ? std::clamp(params.dynCount, 0, 8) : 0;
        std::memcpy(frameState.dynamicLights, params.dynLights, sizeof(frameState.dynamicLights));
        // In a Java pack the light falls by one for each block, so its level is also its reach.
        for (int i = 0; i < frameState.dynamicCount; ++i)
            if (const float slope = params.dynColors[i][3]; slope > 0)
                frameState.dynamicLights[i][3] = std::min(params.dynLights[i][3], params.dynLights[i][3] / slope);

        jshader::FrameTracker::ShadowInputs inputs;
        inputs.depthReady = shadowSkipState == 1 && static_cast<bool>(shadowDepth);
        inputs.interval = shadowInterval;
        inputs.frameStamp = static_cast<int>(frameStamp);
        inputs.cacheUsable = shadowCacheOn && shadowCacheValid;
        inputs.cacheAge = shadowCacheAge;
        inputs.cacheMatchesMeshes = meshes.Generation() == shadowCacheGeneration;
        const auto shadow = tracker.UpdateShadows(params, config, frameState, inputs);
        std::memcpy(shadowView, shadow.view, sizeof(shadowView));
        std::memcpy(shadowProjection, shadow.projection, sizeof(shadowProjection));
        std::memcpy(shadowDrawView, shadow.drawView, sizeof(shadowDrawView));
        shadowReuse = shadow.reuse;
        shadowPartial = shadow.partial;
        if (config.shadowEnabled) {
            std::memcpy(frameState.shadowModelView, shadowView, sizeof(shadowView));
            std::memcpy(frameState.shadowProjection, shadowProjection, sizeof(shadowProjection));
        }
        custom.Evaluate(frameState, table);
        BuildQueuedVertices(params.frameWorkers);
    }

    jshader::PackDrawState JavaPack::TerrainDraw() const {
        jshader::PackDrawState d;
        std::memcpy(d.modelView, frame.view, sizeof(d.modelView));
        std::memcpy(d.projection, frameState.projection, sizeof(d.projection));
        const glm::mat3 normalMat(ToMat(frame.view));
        std::memcpy(d.normalMatrix, &normalMat[0][0], sizeof(d.normalMatrix));
        const float lm[16] = {1.0f / 256.0f, 0, 0, 0, 0, 1.0f / 256.0f, 0, 0, 0, 0, 1, 0, 1.0f / 32.0f,
                              1.0f / 32.0f,  0, 1};
        std::memcpy(d.textureMatrix1, lm, sizeof(lm));
        for (int i = 0; i < 3; i++)
            d.fogColor[i] = frameState.fogColor[i];
        d.fogColor[3] = 1.0f;
        d.fogStart = frameState.fogStart;
        d.fogEnd = frameState.fogEnd;
        d.fogDensity = frameState.fogDensity;
        d.viewHeight = frameState.viewHeight;
        return d;
    }

    void JavaPack::ClearGeometry() {
        terrainCull = nullptr;
        gpuTerrain = nullptr;
        for (auto& entry : layerIndirect)
            entry.Reset();
        for (auto& entry : shadowIndirect)
            entry.Reset();
        shadowRunCache.reset();
        columnReach = -1;
        shadowColumns.clear();
        for (auto& v : layerRuns)
            v.clear();
        for (auto& v : shadowRuns)
            v.clear();
        for (auto& v : previousShadowRuns)
            v.clear();
    }

    void JavaPack::GatherGeometry(const GpuChunkCull* cull, GpuTerrain* culled) {
        terrainCull = cull;
        gpuTerrain = culled;
        // Respect the shader's raster culling state after its vertex/geometry
        // processing. CPU face rejection assumes undeformed vanilla geometry.
        for (int l = 0; l < kRenderLayerCount; l++) {
            const RenderLayer layer = static_cast<RenderLayer>(l);
            const bool ordered = layer == RenderLayer::Translucent || layer == RenderLayer::TranslucentCull;
            auto& runs = layerRuns[static_cast<size_t>(l)];
            auto& cache = layerIndirect[static_cast<size_t>(l)];
            if ((cull && GpuChunkCull::Handles(layer)) || (culled && GpuTerrain::Handles(layer))) {
                cache.Reset();
                runs.clear();
                continue;
            }
            cache.ResetSlice();
            const auto view = meshes.CollectRunsView(layer, ordered, runs);
            if (UpdatePackRuns(runs, view, meshes.RunRevision(layer, view), cache.runRevision))
                cache.ResetPlan();
        }
    }

    void JavaPack::GatherShadowGeometry(float camX, float camZ) {
        // Indirect ring allocations are frame-local even when the CPU ranges match.
        for (auto& entry : shadowIndirect)
            entry.ResetSlice();
        const bool partial = shadowPartial && shadowCacheValid && shadowCacheDepth;
        const bool draw = !shadowReuse && config.shadowEnabled && config.shadowTerrain;
        const auto epoch = meshes.MeshEpoch();
        // A reused map does not consume the CPU ranges. Keep them until
        // the next actual draw and validate them against the current mesh.
        if (!draw)
            return;
        const float reach = std::max(8.0f, config.shadowDistance) * 1.5f + 24.0f;

        bool haveShadowCull = false;
        std::array<std::array<double, 4>, 4> shadowPlanes{};
        // Programmable stages can emit geometry outside the light projection,
        // including into voxel storage quadrants of the shadow framebuffer.
        if (!shadowProgrammable && config.shadowCulling != "false" && config.shadowCulling != "reversed" &&
            shadowDrawView[15] != 0.0f && shadowProjection[15] != 0.0f) {
            glm::mat4 proj = ToMat(shadowProjection);
            proj[0] *= 0.9f;
            proj[1] *= 0.9f;
            const glm::mat4 clip = proj * ToMat(shadowDrawView);
            // Clip-space +/-X and +/-Y only, exactly as the old corner test.
            // Precompute the four planes once for all chunk bounding boxes.
            for (size_t c = 0; c < 4; ++c) {
                const double w = clip[c][3], x = clip[c][0], y = clip[c][1];
                shadowPlanes[0][c] = w + x;
                shadowPlanes[1][c] = w - x;
                shadowPlanes[2][c] = w + y;
                shadowPlanes[3][c] = w - y;
            }
            haveShadowCull = true;
        }
        const float lightLen = glm::length(tracker.ShadowLightWorld());
        static const bool disableShadowCull = std::getenv("PERLIN_PACK_NO_SHADOW_CULL") != nullptr;
        const bool viewCull = PackViewShadowCull(shadowProgrammable, config.shadowCulling == "true",
                                                 haveViewFrustum && shadowSkipState == 1) &&
                              lightLen > 0.5f && !disableShadowCull;
        const float sweepLen = std::clamp(config.shadowFarPlane - config.shadowNearPlane, 64.0f, 512.0f);
        const glm::vec3 sweep =
            viewCull ? -tracker.ShadowLightWorld() / lightLen * sweepLen : glm::vec3(0.0f);
        std::array<float, 6> sweptPlaneShift{};
        if (viewCull)
            for (size_t i = 0; i < sweptPlaneShift.size(); ++i) {
                const auto& p = viewFrustum.planes[i];
                sweptPlaneShift[i] = p[0] * sweep.x + p[1] * sweep.y + p[2] * sweep.z;
            }
        PackShadowSelection selection{};
        selection.epoch = epoch;
        selection.programmable = shadowProgrammable;
        selection.partial = partial;
        selection.translucent = config.shadowTranslucent;
        if (!shadowProgrammable) {
            selection.camX = camX;
            selection.camZ = camZ;
            selection.reach = reach;
            selection.lightCull = haveShadowCull;
            selection.lightPlanes = shadowPlanes;
            selection.viewCull = viewCull;
            if (viewCull) {
                selection.cacheSolid = shadowCacheOn;
                selection.shifts = sweptPlaneShift;
                std::memcpy(selection.viewPlanes, viewFrustum.planes, sizeof(selection.viewPlanes));
            }
        }
        if (shadowRunCache == selection)
            return;
        shadowCulled = shadowKeptChunks = 0;
        static thread_local decltype(shadowRuns) incoming;
        for (auto& v : incoming)
            v.clear();
        const auto castsIntoView = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
            for (size_t i = 0; i < sweptPlaneShift.size(); ++i) {
                const auto& p = viewFrustum.planes[i];
                const float maxDistance = p[0] * (p[0] >= 0 ? x1 : x0) + p[1] * (p[1] >= 0 ? y1 : y0) +
                                          p[2] * (p[2] >= 0 ? z1 : z0) + p[3];
                const float shift = sweptPlaneShift[i];
                if (maxDistance < 0.0f && maxDistance + shift < 0.0f)
                    return false;
            }
            return true;
        };
        const auto collect = [&](const auto& g, const ChunkMeshStore::Chunk& mesh) {
            if (g.page < 0)
                return;
            const float dx = static_cast<float>(g.cx) * static_cast<float>(g.size) +
                             static_cast<float>(g.size) * 0.5f - camX;
            const float dz = static_cast<float>(g.cz) * static_cast<float>(g.size) +
                             static_cast<float>(g.size) * 0.5f - camZ;
            if (!shadowProgrammable && dx * dx + dz * dz > reach * reach)
                return;

            if (haveShadowCull) {
                const float x0 = static_cast<float>(g.cx) * static_cast<float>(g.size),
                            z0 = static_cast<float>(g.cz) * static_cast<float>(g.size);
                const float x1 = x0 + static_cast<float>(g.size), z1 = z0 + static_cast<float>(g.size);
                const std::array<float, 3> lo{x0, g.minY, z0};
                const std::array<float, 3> hi{x1, g.maxY > g.minY ? g.maxY : g.minY + 16.0f, z1};
                if (std::ranges::any_of(shadowPlanes, [&](const auto& plane) {
                        return PackBoxOutside(plane, lo, hi);
                    }))
                    return;
            }
            bool outOfView = false;
            if (viewCull) {
                const float x0 = static_cast<float>(g.cx) * static_cast<float>(g.size),
                            z0 = static_cast<float>(g.cz) * static_cast<float>(g.size);
                const float top = g.maxY > g.minY ? g.maxY : g.minY + 16.0f;
                outOfView = !castsIntoView(x0, g.minY, z0, x0 + static_cast<float>(g.size), top,
                                           z0 + static_cast<float>(g.size));
            }
            if (outOfView)
                shadowCulled++;
            else
                shadowKeptChunks++;
            for (size_t slot = 0; slot < static_cast<size_t>(kRenderLayerCount); slot++)
                if (mesh.layerCount[slot] && !(partial && slot == static_cast<size_t>(RenderLayer::Solid)) &&
                    (config.shadowTranslucent ||
                     (slot != static_cast<size_t>(RenderLayer::Translucent) &&
                      slot != static_cast<size_t>(RenderLayer::TranslucentCull))) &&
                    (!outOfView || (shadowCacheOn && slot == static_cast<size_t>(RenderLayer::Solid))))
                    mesh.EachLayerRange(slot, [&](uint32_t first, uint32_t count) {
                        incoming[slot].push_back({static_cast<uint32_t>(g.page), first, count});
                    });
        };
        // Keep map iteration order, including for transparent shadow casters.
        // World-space programmable passes can write outside the light volume.
        if (shadowProgrammable || meshes.ChunkMap().size() < 1024 || !std::isfinite(reach) ||
            !(std::abs(camX) <= 33554432.f && std::abs(camZ) <= 33554432.f)) {
            for (const auto& entry : meshes.ChunkMap())
                collect(entry.second, entry.second);
        } else {
            if (epoch != columnEpoch || columnReach != reach || std::abs(camX - columnX) > 32.f ||
                std::abs(camZ - columnZ) > 32.f) {
                shadowColumns.clear();
                columnX = camX;
                columnZ = camZ;
                columnEpoch = epoch;
                columnReach = reach;
                for (const auto& entry : meshes.ChunkMap()) {
                    const auto& c = entry.second;
                    if (c.page < 0)
                        continue;
                    const float size = static_cast<float>(c.size);
                    const float x = static_cast<float>(c.cx) * size + size * .5f;
                    const float z = static_cast<float>(c.cz) * size + size * .5f;
                    // The extra 16 blocks cover coordinate rounding near world limits.
                    if (!ShadowColumnCandidate(x, z, camX, camZ, reach))
                        continue;
                    shadowColumns.push_back({c.page, c.cx, c.cz, c.size, c.minY, c.maxY, &c});
                }
            }
            for (const auto& c : shadowColumns)
                collect(c, *c.mesh);
        }

        for (size_t slot = 0; slot < incoming.size(); ++slot)
            if (UpdateShadowRuns(incoming[slot], previousShadowRuns[slot], shadowRuns[slot]))
                shadowIndirect[slot].ResetPlan();
        shadowRunCache = selection;
    }

    conduit::texture_handle JavaPack::FeedbackCopy(conduit::command_list& list, conduit::texture_handle src) {
        const conduit::texture_desc* sd = gpu.Dev().get_desc(src);
        if (!sd)
            return {};
        const uint32_t w = sd->width, h = sd->height, mips = sd->mips;
        const conduit::format format = sd->format;
        const size_t slot = FindFeedbackSlot(
            std::span<const Feedback>(feedback), passSerial,
            [&](const Feedback& f) {
                return f.width == w && f.height == h && f.format == format && f.mips == mips;
            },
            [&](const Feedback& f) {
                return f.source == src;
            });
        if (slot == feedback.size()) {
            const bool isDepth = format == conduit::format::d32_float;
            using conduit::texture_usage;
            const auto usage = texture_usage::sampled | texture_usage::copy_dst | texture_usage::copy_src |
                               (isDepth    ? texture_usage::depth_target
                                : mips > 1 ? texture_usage::color_target
                                           : texture_usage::none);
            const bool direct = PackDirectSampling(gpu.Api());
            const bool requestTarget = direct && !isDepth && mips == 1 &&
                                       conduit::has(sd->usage, texture_usage::color_target) &&
                                       pendingClears.contains(src);
            conduit::texture_handle tex{};
            if (requestTarget)
                tex = MakeTexture(w, h, format, usage | texture_usage::color_target, "pack feedback copy",
                                  mips);
            const bool canClear = direct && (isDepth || mips > 1 || tex);
            if (!tex)
                tex = MakeTexture(w, h, format, usage, "pack feedback copy", mips);
            if (!tex)
                return {};
            feedback.push_back({tex, {}, ~0ull, w, h, format, mips, canClear});
        }
        Feedback& f = feedback[slot];
        if (f.serial != passSerial) {
            const auto clear = f.canClear ? pendingClears.snapshot(src, f.tex) : std::nullopt;
            if (clear) {
                ClearNow(list, std::span(&*clear, 1));
            } else {
                CopyAttachment(list, src, f.tex);
                statCopies++;
                if (trace)
                    std::fprintf(stderr, "[jshader] feedback copy %ux%u fmt %d\n", w, h,
                                 static_cast<int>(format));
            }
            f.serial = passSerial;
            f.source = src;
        }
        return f.tex;
    }

    bool JavaPack::SceneAttachments(const Program& program, bool shadow,
                                    std::vector<conduit::texture_handle>& colors, const char* name) {
        const bool ok = ResolvePackAttachments(
            program.attachments, shadow ? 2u : jshader::kMaxColorTex, conduit::max_color_targets,
            [&](int index) -> conduit::texture_handle {
                if (shadow)
                    return shadowColor[index];
                return ColorTexture(static_cast<size_t>(index));
            },
            colors);
        if (!ok) {
            frameIncomplete = true;
            lastError = std::string(name) + ": missing, invalid or aliased scene color attachment";
        }
        return ok;
    }

    void JavaPack::BeginPass(conduit::command_list& list, const std::vector<conduit::texture_handle>& colors,
                             conduit::texture_handle depthTex, uint32_t w, uint32_t h, const char* passName,
                             uint32_t discardMask, DepthAccess access) {
        passSerial++;
        conduit::rendering_desc rd;
        rd.color_count = static_cast<uint32_t>(colors.size());
        std::array<Gpu::TextureTransition, conduit::max_color_targets + 1> transitions{};
        size_t transitionCount = 0;
        for (size_t i = 0; i < colors.size(); i++) {
            mipValidity.written(colors[i]);
            transitions[transitionCount++] = {colors[i], conduit::state::color_target};
            rd.colors[i].texture = colors[i];
            const auto clear = pendingClears.take(colors[i]);
            const bool discard = (discardMask & (1u << i)) != 0;
            rd.colors[i].load = discard ? conduit::load_op::dont_care
                                : clear ? conduit::load_op::clear
                                        : conduit::load_op::load;
            rd.colors[i].store = conduit::store_op::store;
            if (clear)
                rd.colors[i].clear = clear->color;
        }
        if (depthTex) {
            rd.depth.read_only = access == DepthAccess::ReadOnly;
            if (rd.depth.read_only)
                SettleClear(list, depthTex);
            else
                mipValidity.written(depthTex);
            transitions[transitionCount++] = {depthTex, rd.depth.read_only
                                                            ? conduit::state::depth_read_sampled
                                                            : conduit::state::depth_write};
            const auto clear = rd.depth.read_only ? std::optional<PackClear>() : pendingClears.take(depthTex);
            rd.depth.texture = depthTex;
            rd.depth.load = access == DepthAccess::Overwrite ? conduit::load_op::dont_care
                            : clear                          ? conduit::load_op::clear
                                                             : conduit::load_op::load;
            rd.depth.store = conduit::store_op::store;
            rd.depth.clear_depth = 1.0f;
        }
        rd.name = passName;
        if (!openPass || !PackContinuesPass(*openPass, rd)) {
            FinishPass(list);
            statPasses++;
            gpu.TransitionBatch(list, std::span(transitions.data(), transitionCount));
            list.begin_rendering(rd);
            openPass = rd;
        }
        list.set_viewport({0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f});
        list.set_scissor({0, 0, w, h});
    }

    void JavaPack::DeferClear(const PackClear& clear) {
        pendingClears.add(clear);
        if (pendingClears.contains(clear.texture))
            mipValidity.written(clear.texture);
    }

    void JavaPack::SettleClear(conduit::command_list& list, conduit::texture_handle texture) {
        if (const auto clear = pendingClears.settle(texture))
            ClearNow(list, std::span(&*clear, 1));
    }

    void JavaPack::FinishPass(conduit::command_list& list) {
        if (!openPass)
            return;
        list.end_rendering();
        openPass.reset();
    }

    void JavaPack::ClearBuffers(conduit::command_list& list, const FrameParams& params) {
        // Storage bindings cannot clear on load, so their textures are cleared here.
        static thread_local std::vector<PackClear> storageClears;
        storageClears.clear();
        for (int i = 0; i < jshader::kMaxColorTex; i++) {
            Buffer& b = bufs[static_cast<size_t>(i)];
            if (!b.used)
                continue;
            const jshader::BufferSetup& cfg = config.color[static_cast<size_t>(i)];
            std::array<float, 4> c = {cfg.clearColor[0], cfg.clearColor[1], cfg.clearColor[2],
                                      cfg.clearColor[3]};
            if (i == 0 && instance->GetDirectives().Text("colortex0ClearColor").empty() &&
                instance->GetDirectives().Text("gcolorClearColor").empty())
                c = {params.fogColor[0], params.fogColor[1], params.fogColor[2], 1.0f};
            if (i == 1 && instance->GetDirectives().Text("colortex1ClearColor").empty() &&
                instance->GetDirectives().Text("gdepthClearColor").empty())
                c = {1.0f, 1.0f, 1.0f, 1.0f};
            b.clearColor = c;
            for (int k = 0; k < 2; k++) {
                const conduit::texture_handle t = b.tex[k];
                // Image aliases have one physical texture, not two color attachments.
                if (!t || (k == 1 && t == b.tex[0]))
                    continue;
                // A clear that is still pending from an earlier frame keeps the color of that frame.
                const bool undefined =
                    gpu.StateOf(t) == conduit::state::undefined && !pendingClears.contains(t);
                if (!cfg.clear && !PackNeedsClear(resetPackHistory, undefined))
                    continue;
                if (b.asImage)
                    storageClears.push_back({t, c, b.w, b.h});
                else
                    DeferClear({t, c, b.w, b.h});
            }
        }
        for (const Image& image : images)
            if (image.clearAsTarget && image.tex && image.colorBuffer < 0)
                storageClears.push_back({image.tex, {}, image.w, image.h});
        ClearNow(list, storageClears);
        DeferClear({depth[0], {}, width, height, true});
    }

    void JavaPack::ClearNow(conduit::command_list& list, std::span<const PackClear> clears) {
        uint32_t limit = std::clamp(gpu.Caps().limits.max_color_targets, 1u, conduit::max_color_targets);
        if (gpu.Api() == conduit::api::webgpu)
            limit =
                std::max(1u, std::min(limit, gpu.Caps().limits.max_color_attachment_bytes_per_sample / 16u));
        static thread_local std::vector<PackClear> remaining;
        remaining.assign(clears.begin(), clears.end());
        while (!remaining.empty()) {
            const PackClear first = remaining.front();
            conduit::rendering_desc rd;
            rd.name = "pack clear";
            std::array<Gpu::TextureTransition, conduit::max_color_targets + 1> transitions{};
            size_t count = 0;
            std::erase_if(remaining, [&](const PackClear& clear) {
                if (clear.width != first.width || clear.height != first.height ||
                    (clear.depth ? static_cast<bool>(rd.depth.texture) : rd.color_count == limit))
                    return false;
                if (clear.depth) {
                    rd.depth.texture = clear.texture;
                    rd.depth.load = conduit::load_op::clear;
                    rd.depth.store = conduit::store_op::store;
                    rd.depth.clear_depth = 1.0f;
                } else {
                    auto& target = rd.colors[rd.color_count++];
                    target.texture = clear.texture;
                    target.load = conduit::load_op::clear;
                    target.store = conduit::store_op::store;
                    target.clear = clear.color;
                }
                mipValidity.written(clear.texture);
                transitions[count++] = {clear.texture, clear.depth ? conduit::state::depth_write
                                                                   : conduit::state::color_target};
                return true;
            });
            FinishPass(list);
            statPasses++;
            gpu.TransitionBatch(list, std::span(transitions.data(), count));
            list.begin_rendering(rd);
            list.end_rendering();
        }
    }

    bool JavaPack::DrawLayers(conduit::command_list& list, const char* programName,
                              std::initializer_list<RenderLayer> layers, bool translucent, bool shadow,
                              int stage, float alphaRef) {
        if (trace)
            std::fprintf(stderr, "[jshader] draw %s shadow=%d runs: solid %zu cutout %zu translucent %zu\n",
                         programName, shadow ? 1 : 0, layerRuns[0].size(), layerRuns[1].size(),
                         layerRuns[2].size());
        // Prepare the first live layer once. Its draw list stays valid until
        // the next layer, including when the first few pages are invisible.
        auto first = layers.begin();
        bool firstGpu = false;
        for (; first != layers.end(); ++first) {
            const auto slot = static_cast<size_t>(*first);
            firstGpu = !shadow && PrepareGpuRuns(*first);
            if (firstGpu || !(shadow ? shadowRuns[slot] : layerRuns[slot]).empty())
                break;
        }
        if (first == layers.end())
            return true;
        Program* p = GetProgram(programName, false, nullptr, nullptr, conduit::format::unknown,
                                AlphaFor(programName, alphaRef));
        if (!p) {
            if (const auto source = instance->Program(programName); source && source->found) {
                frameIncomplete = true;
                if (!pipelinePending && lastError.empty())
                    lastError = std::string(programName) + ": terrain program unavailable";
            }
            return false;
        }

        static thread_local std::vector<conduit::texture_handle> colors;
        colors.clear();
        conduit::texture_handle depthTarget;
        uint32_t w = width, h = height;
        PipeState st;
        st.compactLight = meshes.ExtensionBytes() == kCompactPackBytes;
        if (!SceneAttachments(*p, shadow, colors, programName))
            return false;
        depthTarget = shadow ? shadowDepth : depth[0];
        if (shadow)
            w = h = static_cast<uint32_t>(config.shadowMapResolution);
        if (!depthTarget) {
            frameIncomplete = true;
            lastError = std::string(programName) + ": missing scene depth attachment";
            return false;
        }
        static thread_local std::vector<conduit::texture_handle> attached;
        attached = colors;
        attached.push_back(depthTarget);
        const conduit::bind_group_handle textures = Textures(list, *p, attached);
        if (!textures) {
            frameIncomplete = true;
            if (lastError.empty())
                lastError = std::string(programName) + ": terrain textures unavailable";
            return false;
        }
        st.colorCount = static_cast<uint32_t>(colors.size());
        for (size_t i = 0; i < colors.size(); i++) {
            const conduit::texture_desc* td = gpu.Dev().get_desc(colors[i]);
            st.colors[i] = td ? td->format : conduit::format::rgba8_unorm;
        }
        st.depth = conduit::format::d32_float;
        st.depthTest = true;
        st.depthWrite = true;
        st.depthOp = conduit::compare_op::less_equal;
        const jshader::ProgramConfig* pc = BlendConfigFor(programName);

        jshader::PackDrawState draw = TerrainDraw();
        draw.chunked = true;
        std::memcpy(draw.chunkBase, shadow ? frameState.shadowModelView : frameState.modelView,
                    sizeof(draw.chunkBase));
        if (shadow) {
            std::memcpy(draw.modelView, shadowDrawView, sizeof(draw.modelView));
            std::memcpy(draw.projection, shadowProjection, sizeof(draw.projection));
            for (int c = 0; c < 3; c++)
                for (int r = 0; r < 3; r++)
                    draw.normalMatrix[c * 3 + r] = shadowDrawView[c * 4 + r];
        }
        draw.renderStage = stage;

        if (!shadow && !translucent)
            ProbeGeometry(list, *p, draw, textures);
        const bool prepassed = !shadow && !translucent && layers.size() == 1 &&
                               *layers.begin() == RenderLayer::Solid &&
                               DepthPrepass(list, *p, draw, textures, depthTarget, w, h);
        BeginPass(list, colors, depthTarget, w, h, shadow ? "pack shadow" : "pack scene");
        if (!BindUniforms(list, *p, draw)) {
            frameIncomplete = true;
            return false;
        }
        list.set_bind_group(1, textures);
        BindStorage(list, *p);
        for (auto it = first; it != layers.end(); ++it) {
            const RenderLayer layer = *it;
            const auto& runList =
                shadow ? shadowRuns[static_cast<size_t>(layer)] : layerRuns[static_cast<size_t>(layer)];
            const bool gpuRuns = it == first ? firstGpu : !shadow && PrepareGpuRuns(layer);
            if (runList.empty() && !gpuRuns)
                continue;
            PipeState ls = st;
            const bool cullsBack =
                !shadow && ((layer == RenderLayer::Solid && config.backFaceSolid) ||
                            (layer == RenderLayer::CutoutCull && config.backFaceCutout) ||
                            (layer == RenderLayer::TranslucentCull && config.backFaceTranslucent));
            ls.cull = cullsBack ? conduit::cull_mode::back : conduit::cull_mode::none;
            const bool blendLayer = !shadow && translucent;
            ls.blend = blendLayer;
            ls.depthWrite = !prepassed;
            if (blendLayer) {
                ls.src = conduit::blend_factor::src_alpha;
                ls.dst = conduit::blend_factor::inv_src_alpha;
                ls.srcA = conduit::blend_factor::one;
                ls.dstA = conduit::blend_factor::inv_src_alpha;
            }
            if (!shadow && pc && pc->blend.set) {
                ls.blend = !pc->blend.off;
                if (ls.blend) {
                    ls.src = GlFactor(pc->blend.src);
                    ls.dst = GlFactor(pc->blend.dst);
                    ls.srcA = GlFactor(pc->blend.srcA);
                    ls.dstA = GlFactor(pc->blend.dstA);
                }
            }
            const conduit::pipeline_handle pipe = PipelineFor(*p, ls);
            if (!pipe) {
                frameIncomplete = true;
                if (!pipelinePending && lastError.empty())
                    lastError = std::string(programName) + ": terrain pipeline unavailable";
                break;
            }
            list.set_pipeline(pipe);
            if (gpuRuns)
                DrawGpuRuns(list, layer);
            else
                DrawRunList(list, runList, layer);
        }
        if (p->imageMask || !config.bufferObjects.empty())
            StorageBarrier(list, *p);
        return !frameIncomplete;
    }

    bool JavaPack::PrepareGpuRuns(RenderLayer layer) {
        if (gpuTerrain && GpuTerrain::Handles(layer)) {
            gpuTerrain->Draws(layer, lateTerrain, gpuDraws);
            return !gpuDraws.empty();
        }
        return terrainCull && terrainCull->ReadyForDraw() && !terrainCull->Buckets(layer).empty();
    }

    void JavaPack::DrawGpuRuns(conduit::command_list& list, RenderLayer layer) {
        constexpr uint32_t stride = sizeof(conduit::draw_indexed_indirect_command);
        if (gpuTerrain) {
            const bool local = gpuTerrain->LocalIndices();
            for (const auto& d : gpuDraws) {
                const auto vb = meshes.Extension(d.page);
                const auto ib = local ? meshes.LocalIndices() : meshes.Indices(d.page, layer);
                if (!vb || !ib) {
                    frameIncomplete = true;
                    continue;
                }
                list.set_vertex_buffer(0, vb);
                list.set_index_buffer(ib, local ? conduit::index_type::u16 : conduit::index_type::u32);
                list.draw_indexed_indirect_count(gpuTerrain->Commands(lateTerrain), d.commandOffset,
                                                 gpuTerrain->Counts(), d.countOffset, d.maxDraws, stride);
            }
            return;
        }
        for (const auto& bucket : terrainCull->Buckets(layer)) {
            const auto vb = meshes.Extension(bucket.page);
            const auto ib = meshes.Indices(bucket.page, layer);
            if (!vb || !ib) {
                frameIncomplete = true;
                continue;
            }
            list.set_vertex_buffer(0, vb);
            list.set_index_buffer(ib, conduit::index_type::u32);
            list.draw_indexed_indirect(terrainCull->Commands(), uint64_t(bucket.firstCommand) * stride,
                                       bucket.commands, stride);
        }
    }

    void JavaPack::DrawRunList(conduit::command_list& list, const std::vector<ChunkMeshStore::Run>& runList,
                               RenderLayer layer) {
        static const bool noMulti = std::getenv("PERLIN_NO_MDI") != nullptr;
        const bool multi = !noMulti && gpu.Caps().features.multi_draw_indirect;
        const uint32_t instanceCount = static_cast<uint32_t>(
            std::clamp(static_cast<int>(instance->GetDirectives().Number("countInstances", 1)), 1, 64));
        const size_t layerIndex = static_cast<size_t>(layer);
        auto* cache = &runList == &layerRuns[layerIndex]    ? &layerIndirect[layerIndex]
                      : &runList == &shadowRuns[layerIndex] ? &shadowIndirect[layerIndex]
                                                            : nullptr;
        // The vectors remain immutable until GatherGeometry/ClearGeometry. Keep
        // the exact original per-page draw-ID boundaries, even for shader packs.
        RingSlice all;
        constexpr uint64_t stride = sizeof(conduit::draw_indexed_indirect_command);
        const bool planned = multi && cache && runList.size() > 1 && runList.size() <= UINT32_MAX;
        if (planned) {
            if (cache->spans.empty())
                cache->commandCount = PackIndirectSpans(runList, cache->spans);
            const auto frame = gpu.FrameNumber();
            if (cache->frame == frame && cache->instances == instanceCount)
                all = cache->slice;
            else if (cache->commandCount &&
                     cache->commandCount <= gpu.Caps().limits.max_buffer_size / stride) {
                all = gpu.Ring(cache->commandCount * stride, 16);
                if (all.data) {
                    auto* cmds = reinterpret_cast<conduit::draw_indexed_indirect_command*>(all.data);
                    size_t first = 0;
                    for (const auto& span : cache->spans) {
                        if (span.end - first > 1)
                            for (size_t k = first; k < span.end; ++k)
                                cmds[span.command + (k - first)] = {runList[k].count, instanceCount,
                                                                    runList[k].first, 0, 0};
                        first = span.end;
                    }
                    cache->frame = frame;
                    cache->instances = instanceCount;
                    cache->slice = all;
                }
            }
        }
        // A new call may follow a different pipeline/pass, so only cache
        // buffer bindings within this invocation.
        conduit::buffer_handle boundVb{};
        conduit::buffer_handle boundIb{};
        size_t pageIndex = 0;
        for (size_t i = 0; i < runList.size();) {
            size_t j = i + 1, command = i;
            if (planned) {
                const auto& page = cache->spans[pageIndex++];
                j = page.end;
                command = page.command;
            } else {
                while (j < runList.size() && runList[j].page == runList[i].page)
                    ++j;
            }
            const conduit::buffer_handle vb = meshes.Extension(runList[i].page);
            const conduit::buffer_handle ib = meshes.Indices(runList[i].page, layer);
            if (!vb || !ib) {
                frameIncomplete = true;
                i = j;
                continue;
            }
            if (vb != boundVb) {
                list.set_vertex_buffer(0, vb);
                boundVb = vb;
            }
            if (ib != boundIb) {
                list.set_index_buffer(ib, conduit::index_type::u32);
                boundIb = ib;
            }
            const size_t n = j - i;
            if (all.data && n > 1) {
                list.draw_indexed_indirect(all.buffer, all.offset + command * stride,
                                           static_cast<uint32_t>(n),
                                           sizeof(conduit::draw_indexed_indirect_command));
                i = j;
                continue;
            }
            RingSlice slice;
            if (multi && n > 1)
                slice = gpu.Ring(n * sizeof(conduit::draw_indexed_indirect_command), 16);
            if (slice.data) {
                auto* cmds = reinterpret_cast<conduit::draw_indexed_indirect_command*>(slice.data);
                for (size_t k = 0; k < n; k++)
                    cmds[k] = {runList[i + k].count, instanceCount, runList[i + k].first, 0, 0};
                list.draw_indexed_indirect(slice.buffer, slice.offset, static_cast<uint32_t>(n),
                                           sizeof(conduit::draw_indexed_indirect_command));
            } else {
                for (size_t k = i; k < j; k++)
                    list.draw_indexed(runList[k].count, instanceCount, runList[k].first, 0, 0);
            }
            i = j;
        }
    }

    bool JavaPack::EnsureShadowCache() {
        if (shadowCacheDepth)
            return true;
        const conduit::texture_desc* dd = gpu.Dev().get_desc(shadowDepth);
        if (!dd)
            return false;
        constexpr conduit::texture_usage kCopy = conduit::texture_usage::copy_src |
                                                 conduit::texture_usage::copy_dst |
                                                 conduit::texture_usage::sampled;
        shadowCacheDepth = MakeTexture(dd->width, dd->height, dd->format,
                                       kCopy | conduit::texture_usage::depth_target, "pack shadow cache");
        for (int i = 0; i < 2; i++)
            if (shadowColor[i])
                if (const conduit::texture_desc* cd = gpu.Dev().get_desc(shadowColor[i]))
                    shadowCacheColor[i] =
                        MakeTexture(cd->width, cd->height, cd->format,
                                    kCopy | conduit::texture_usage::color_target, "pack shadow cache");
        if (!shadowCacheDepth || (shadowColor[0] && !shadowCacheColor[0]) ||
            (shadowColor[1] && !shadowCacheColor[1])) {
            shadowCacheOn = false;
            return false;
        }
        return true;
    }

    bool JavaPack::DepthPrepass(conduit::command_list& list, Program& p, const jshader::PackDrawState& draw,
                                conduit::bind_group_handle textures, conduit::texture_handle depthTarget,
                                uint32_t w, uint32_t h) {
        // The legacy depth-only fragment override is not linked to the evaluation stage.
        if (p.patchControlPoints || p.gs)
            return false;
        if (prepassState < 0) {
            prepassState = 0;
            if (std::getenv("PERLIN_PACK_PREPASS") && !p.imageMask && config.bufferObjects.empty() &&
                p.source && !p.source->fragment.text.contains("gl_FragDepth") &&
                !p.source->vertex.text.contains("imageStore"))
                prepassState = 1;
        }
        if (prepassState != 1)
            return false;
        static const jshader::ExpandedSource vs = MakeSource(kFullscreenVertex),
                                             fs = MakeSource(kEmptyFragment);
        Program* empty = GetProgram("builtin_depth_only", false, &vs, &fs);
        if (!empty || !empty->fs)
            return false;
        const auto& runList = layerRuns[static_cast<size_t>(RenderLayer::Solid)];
        if (runList.empty())
            return false;
        PipeState ps;
        ps.compactLight = meshes.ExtensionBytes() == kCompactPackBytes;
        ps.colorCount = 0;
        ps.depth = conduit::format::d32_float;
        ps.depthTest = true;
        ps.depthWrite = true;
        ps.depthOp = conduit::compare_op::less_equal;
        ps.cull = conduit::cull_mode::back;
        ps.mask = conduit::color_mask::none;
        fragmentOverride = empty->fs;
        const conduit::pipeline_handle pipe = PipelineFor(p, ps);
        fragmentOverride = {};
        if (!pipe)
            return false;
        BeginPass(list, {}, depthTarget, w, h, "pack depth prepass");
        if (!BindUniforms(list, p, draw))
            return false;
        list.set_bind_group(1, textures);
        BindStorage(list, p);
        list.set_pipeline(pipe);
        DrawRunList(list, runList, RenderLayer::Solid);
        return true;
    }

    void JavaPack::DrawShadows(conduit::command_list& list) {
        if (!config.shadowEnabled || !shadowDepth)
            return;

        const bool partial = shadowPartial && shadowCacheValid && shadowCacheDepth;
        if (partial) {
            GpuMark(list, "shadow cached");
            const AttachmentCopy copies[] = {{shadowCacheDepth, shadowDepth},
                                             {shadowCacheColor[0], shadowColor[0]},
                                             {shadowCacheColor[1], shadowColor[1]}};
            CopyAttachments(list, copies);
            shadowCacheAge++;
        } else {
            const uint32_t res = static_cast<uint32_t>(config.shadowMapResolution);
            for (int i = 0; i < 2; ++i) {
                for (auto tex : {shadowColor[i], shadowColorAlt[i]}) {
                    if (!tex || (!config.shadowColorClear[i] && shadowCleared &&
                                 gpu.StateOf(tex) != conduit::state::undefined))
                        continue;
                    const auto* c = config.shadowColorClearColor[i];
                    DeferClear({tex, {c[0], c[1], c[2], c[3]}, res, res});
                }
            }
            DeferClear({shadowDepth, {}, res, res, true});
            shadowCleared = true;
        }
        using K = ExternalDraw::Kind;
        if (config.shadowTerrain && !partial) {
            GpuMark(list, "shadow solid");
            DrawLayers(list, "shadow_solid", {RenderLayer::Solid}, false, true, 8, -1.0f);
        }
        if (!partial && shadowCacheOn && shadowSkipState == 1 && EnsureShadowCache()) {
            const AttachmentCopy copies[] = {{shadowDepth, shadowCacheDepth},
                                             {shadowColor[0], shadowCacheColor[0]},
                                             {shadowColor[1], shadowCacheColor[1]}};
            CopyAttachments(list, copies);
            shadowCacheValid = true;
            shadowCacheGeneration = meshes.Generation();
            shadowCacheAge = 0;
        }
        if (config.shadowTerrain) {
            GpuMark(list, "shadow cutout");
            DrawLayers(list, "shadow_cutout", {RenderLayer::Cutout, RenderLayer::CutoutCull}, false, true, 10,
                       0.5f);
        }
        GpuMark(list, "shadow entities");
        DrawExternal(list, {K::Entity, K::EntityTranslucent, K::Lightning}, true);
        DrawExternal(list, {K::Block}, true);
        GpuMark(list, "shadow copy");
        const bool waterDraw = config.shadowTerrain && config.shadowTranslucent &&
                               (!shadowRuns[static_cast<size_t>(RenderLayer::Translucent)].empty() ||
                                !shadowRuns[static_cast<size_t>(RenderLayer::TranslucentCull)].empty());
        sharedShadowSnapshot =
            PackShareShadowDepth(shadowTex1Used, shadowReadsHistory, waterDraw, config.shadowMipmap[0],
                                 config.shadowMipmap[1]);
        if (shadowDepthNoTranslucents && !sharedShadowSnapshot)
            CopyAttachment(list, shadowDepth, shadowDepthNoTranslucents);
        GpuMark(list, "shadow water");
        if (waterDraw)
            DrawLayers(list, "shadow_water", {RenderLayer::Translucent, RenderLayer::TranslucentCull}, false,
                       true, 17, -1.0f);
    }

    const jshader::ProgramConfig* JavaPack::BlendConfigFor(const std::string& progName) const {

        if (instance)
            if (auto src = instance->Program(progName); src && src->found && !src->sourceName.empty())
                if (const jshader::ProgramConfig* pc = config.Find(src->sourceName))
                    return pc;
        return config.Find(progName);
    }

    void JavaPack::DrawTerrain(conduit::command_list& list) {
        const auto draw = [&] {
            DrawLayers(list, "gbuffers_terrain_solid", {RenderLayer::Solid}, false, false, 8, -1.0f);
            DrawLayers(list, "gbuffers_terrain_cutout", {RenderLayer::Cutout, RenderLayer::CutoutCull}, false,
                       false, 10, 0.5f);
        };
        draw();
        if (!gpuTerrain || !gpuTerrain->Occluding() || frameIncomplete)
            return;
        // The sections seen last frame are drawn. Test the others against their depth.
        GpuMark(list, "terrain occlusion");
        SettleClear(list, depth[0]);
        FinishPass(list);
        // After a resize the test does not fit the depth. Every section is then drawn.
        const bool fits = gpuTerrain->DepthSize() == std::pair(width, height);
        gpuTerrain->RecordLate(list, fits ? depth[0] : conduit::texture_handle{});
        GpuMark(list, "terrain late");
        lateTerrain = true;
        draw();
        lateTerrain = false;
    }

    void JavaPack::DrawTranslucent(conduit::command_list& list) {
        DrawLayers(list, "gbuffers_water", {RenderLayer::Translucent, RenderLayer::TranslucentCull}, true,
                   false, 17, 0.0001f);
    }

    void JavaPack::DrawSkyObjects(conduit::command_list& list, const char* programName, int stage,
                                  conduit::buffer_handle vb, uint32_t first, uint32_t count,
                                  conduit::buffer_handle ring, uint64_t ringOffset, const float* modelView,
                                  conduit::texture_handle texture, bool additive,
                                  const float* colorModulator) {
        Program* p = GetProgram(programName, false, nullptr, nullptr, conduit::format::unknown,
                                AlphaFor(programName, -1.0f));
        if (!p || count == 0)
            return;
        static thread_local std::vector<conduit::texture_handle> colors;
        colors.clear();
        if (!SceneAttachments(*p, false, colors, programName) || colors.empty())
            return;
        textureOverride = texture;
        static thread_local std::vector<conduit::texture_handle> attached;
        attached = colors;
        // When sky shaders sample the scene depth, binding that same
        // image for writing would force a full-size feedback copy.
        const bool attachDepth = PackAttachDepth(false, !colors.empty(), p->mayWriteDepth);
        const auto skyDepth = attachDepth ? depth[0] : conduit::texture_handle{};
        if (skyDepth)
            attached.push_back(skyDepth);
        const conduit::bind_group_handle textures = Textures(list, *p, attached);
        textureOverride = {};
        if (!textures)
            return;
        PipeState st;
        st.colorCount = static_cast<uint32_t>(colors.size());
        for (size_t i = 0; i < colors.size(); i++) {
            const conduit::texture_desc* td = gpu.Dev().get_desc(colors[i]);
            st.colors[i] = td ? td->format : conduit::format::rgba8_unorm;
        }
        if (skyDepth)
            st.depth = conduit::format::d32_float;
        st.depthTest = false;
        st.depthWrite = false;
        const jshader::ProgramConfig* pc = config.Find(programName);
        st.blend = additive || stage == 5;
        st.src = conduit::blend_factor::src_alpha;
        st.dst = additive ? conduit::blend_factor::one : conduit::blend_factor::inv_src_alpha;
        st.srcA = conduit::blend_factor::one;
        st.dstA = conduit::blend_factor::inv_src_alpha;
        if (pc && pc->blend.set) {
            st.blend = !pc->blend.off;
            if (st.blend) {
                st.src = GlFactor(pc->blend.src);
                st.dst = GlFactor(pc->blend.dst);
                st.srcA = GlFactor(pc->blend.srcA);
                st.dstA = GlFactor(pc->blend.dstA);
            }
        }
        const conduit::pipeline_handle pipe = PipelineFor(*p, st);
        if (!pipe)
            return;
        BeginPass(list, colors, skyDepth, width, height, "pack sky");
        jshader::PackDrawState d = TerrainDraw();
        std::memcpy(d.modelView, modelView, sizeof(d.modelView));
        d.renderStage = stage;
        if (colorModulator)
            std::memcpy(d.colorModulator, colorModulator, sizeof(d.colorModulator));
        if (!BindUniforms(list, *p, d))
            return;
        list.set_bind_group(1, textures);
        BindStorage(list, *p);
        list.set_pipeline(pipe);
        list.set_vertex_buffer(0, ring ? ring : vb,
                               ring ? ringOffset : static_cast<uint64_t>(first) * kPackVertexBytes);
        list.draw(count, 1, 0, 0);
        StorageBarrier(list, *p);
    }

    void JavaPack::DrawSkyMesh(conduit::command_list& list, const PackMesh& mesh, const SkyLayer& layer) {
        if (mesh.Empty())
            return;
        const gpu::RingSlice slice = gpu.Ring(mesh.SizeBytes(), 16);
        if (!slice.data) {
            frameIncomplete = true;
            return;
        }
        std::memcpy(slice.data, mesh.bytes.data(), mesh.SizeBytes());
        DrawSkyObjects(list, layer.program, layer.stage, {}, 0, mesh.count, slice.buffer, slice.offset,
                       layer.modelView, layer.texture, layer.additive, layer.colorModulator);
    }

    void JavaPack::EnsureStarBuffer() {
        if (skyStatic)
            return;
        const sky::StarField stars = sky::Stars();
        starVertexCount = stars.starVertices;
        skyStatic = gpu.CreateStatic(stars.mesh.bytes.data(), stars.mesh.SizeBytes(),
                                     conduit::buffer_usage::vertex, "java pack sky");
    }

    void JavaPack::DrawEndSky(conduit::command_list& list, const float* rotation) {
        if (!skyEndTex)
            return;
        overrideRepeat = true;
        DrawSkyMesh(list, sky::EndBox(), {"gbuffers_skytextured", 3, rotation, skyEndTex});
        overrideRepeat = false;
    }

    void JavaPack::DrawOverworldSky(conduit::command_list& list, const float* rotation) {
        const double angle = frame.sky.sunAngle;
        const glm::mat4 spin =
            glm::rotate(glm::mat4(1.0f), -glm::radians(config.sunPathRotation), glm::vec3(1, 0, 0)) *
            glm::rotate(glm::mat4(1.0f), static_cast<float>(angle), glm::vec3(0, 0, 1));
        float spun[16];
        FromMat(ToMat(rotation) * spin, spun);

        EnsureStarBuffer();
        if (!skyStatic)
            return;

        sky::Dome(skyDome, frameState.skyColor);
        DrawSkyMesh(list, skyDome, {"gbuffers_skybasic", 1, rotation, {}});
        if (frame.sky.sunrise[3] > 0.0f)
            DrawSkyMesh(list, sky::SunriseFan(frame.sky.sunrise, static_cast<float>(angle)),
                        {"gbuffers_skybasic", 2, rotation, {}});

        const float rainAlpha = std::clamp(frame.sky.rainBrightness, 0.0f, 1.0f);
        const auto sized = [&](float size, float (&out)[16]) {
            FromMat(ToMat(spun) * glm::scale(glm::mat4(1.0f), glm::vec3(size, 1.0f, size)), out);
        };
        float sunPose[16], moonPose[16];
        sized(frame.sky.sunScale, sunPose);
        sized(frame.sky.moonScale, moonPose);
        const float *sun = frame.sky.sunTint, *moon = frame.sky.moonTint;
        const float sunColor[4] = {sun[0], sun[1], sun[2], rainAlpha};
        const float moonColor[4] = {moon[0], moon[1], moon[2], rainAlpha};
        DrawSkyObjects(list, "gbuffers_skytextured", 4, skyStatic, starVertexCount, 6, {}, 0, sunPose,
                       skySunTex, true, sunColor);
        DrawSkyMesh(list, sky::MoonQuad(frame.sky.moonPhase),
                    {"gbuffers_skytextured", 5, moonPose, skyMoonTex, true, moonColor});

        const float stars = std::clamp(frame.sky.starBrightness * rainAlpha, 0.0f, 1.0f);
        if (stars > 0.0f) {
            const float starColor[4] = {stars, stars, stars, stars};
            DrawSkyObjects(list, "gbuffers_skybasic", 6, skyStatic, 0, starVertexCount, {}, 0, spun, {},
                           false, starColor);
        }
        if (frame.sky.darkDisc)
            DrawSkyMesh(list, sky::DarkDisc(), {"gbuffers_skybasic", 7, rotation, {}});
    }

    void JavaPack::DrawSky(conduit::command_list& list) {
        if (!instance)
            return;
        float rotation[16] = {};
        std::memcpy(rotation, frameState.modelView, sizeof(float) * 12);
        rotation[15] = 1.0f;
        const std::string_view dimension = instance->DimensionToken();
        if (dimension == "world-1")
            return;
        if (dimension == "world1")
            DrawEndSky(list, rotation);
        else if (frame.sky.enabled)
            DrawOverworldSky(list, rotation);
    }

}
