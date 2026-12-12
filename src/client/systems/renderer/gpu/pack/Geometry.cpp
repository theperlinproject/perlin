#include "client/systems/renderer/gpu/FeedbackPoolPlan.hpp"
#include "client/systems/renderer/gpu/PackTargetPolicy.hpp"
#include "client/systems/renderer/gpu/PackFrameWork.hpp"
#include "client/systems/renderer/gpu/PackEntityPolicy.hpp"
#include "client/systems/renderer/gpu/JavaPack.hpp"
#include "client/systems/javashaders/Biomes.hpp"
#include "util/Log.hpp"

#include "client/systems/javashaders/GlslangBridge.hpp"
#include "client/systems/javashaders/WebGpuTranslator.hpp"
#include "client/systems/javashaders/PackSource.hpp"
#include "client/systems/javashaders/PackTextureUtil.hpp"
#include "client/systems/javashaders/ShaderUsage.hpp"
#include "client/systems/renderer/gpu/JavaProgramCache.hpp"
#include "client/systems/javashaders/GlslTokens.hpp"
#include "client/systems/renderer/gpu/PackConvert.hpp"
#include "client/systems/renderer/gpu/PackSkyMesh.hpp"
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
        (void)out;
        const std::string dimension = instance ? std::string(instance->DimensionToken()) : std::string();
        jshader::FrameTracker::Scene scene;
        scene.nether = dimension == "world-1";
        scene.end = dimension == "world1";
        scene.noSkyLight = noSkyLight;
        scene.atlasWidth = atlasWidth;
        scene.atlasHeight = gridRows * atlasTilePx;
        scene.viewWidth = static_cast<int>(width);
        scene.viewHeight = static_cast<int>(height);
        tracker.Update(params, config, scene, frameState);
        frameState.dynamicCount = params.dynMode ? std::clamp(params.dynCount, 0, 8) : 0;
        std::memcpy(frameState.dynamicLights, params.dynLights, sizeof(frameState.dynamicLights));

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
        layerIndirect = {};
        shadowIndirect = {};
        for (auto& v : layerRuns)
            v.clear();
        for (auto& v : shadowRuns)
            v.clear();
    }

    void JavaPack::GatherGeometry(float camX, float camY, float camZ) {
        layerIndirect = {};
        // Faces turned away from the camera are left out of the main passes, as the plain renderer's culling
        // does; the shadow pass looks from the sun and gathers its own runs.
        static const bool faceCull = !std::getenv("PERLIN_PACK_NO_FACE_CULL");
        const float camera[3] = {camX, camY, camZ};
        for (int l = 0; l < kRenderLayerCount; l++) {
            const RenderLayer layer = static_cast<RenderLayer>(l);
            const bool ordered = layer == RenderLayer::Translucent || layer == RenderLayer::TranslucentCull;
            meshes.CollectRuns(layer, ordered, layerRuns[static_cast<size_t>(l)],
                               faceCull && !ordered ? camera : nullptr);
        }
    }

    void JavaPack::GatherShadowGeometry(float camX, float camZ) {
        shadowIndirect = {};
        for (auto& v : shadowRuns)
            v.clear();
        shadowCulled = shadowKeptChunks = 0;
        if (shadowReuse || !config.shadowEnabled || !config.shadowTerrain)
            return;
        const bool partial = shadowPartial && shadowCacheValid && shadowCacheDepth;
        const float reach = std::max(8.0f, config.shadowDistance) * 1.5f + 24.0f;

        bool haveShadowCull = false;
        std::array<std::array<double, 4>, 4> shadowPlanes{};
        if (config.shadowCulling != "false" && config.shadowCulling != "reversed" &&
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
        const bool viewCull = config.shadowCulling == "true" && haveViewFrustum && shadowSkipState == 1 &&
                              lightLen > 0.5f && !std::getenv("PERLIN_PACK_NO_SHADOW_CULL");
        const float sweepLen = std::clamp(config.shadowFarPlane - config.shadowNearPlane, 64.0f, 512.0f);
        const glm::vec3 sweep =
            viewCull ? -tracker.ShadowLightWorld() / lightLen * sweepLen : glm::vec3(0.0f);
        std::array<float, 6> sweptPlaneShift{};
        if (viewCull)
            for (size_t i = 0; i < sweptPlaneShift.size(); ++i) {
                const auto& p = viewFrustum.planes[i];
                sweptPlaneShift[i] = p[0] * sweep.x + p[1] * sweep.y + p[2] * sweep.z;
            }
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
        for (const auto& entry : meshes.ChunkMap()) {
            const ChunkMeshStore::Chunk& g = entry.second;
            if (g.page < 0)
                continue;
            const float dx = static_cast<float>(g.cx) * static_cast<float>(g.size) +
                             static_cast<float>(g.size) * 0.5f - camX;
            const float dz = static_cast<float>(g.cz) * static_cast<float>(g.size) +
                             static_cast<float>(g.size) * 0.5f - camZ;
            if (dx * dx + dz * dz > reach * reach)
                continue;

            if (haveShadowCull) {
                const float x0 = static_cast<float>(g.cx) * static_cast<float>(g.size),
                            z0 = static_cast<float>(g.cz) * static_cast<float>(g.size);
                const float x1 = x0 + static_cast<float>(g.size), z1 = z0 + static_cast<float>(g.size);
                const std::array<float, 3> lo{x0, g.minY, z0};
                const std::array<float, 3> hi{x1, g.maxY > g.minY ? g.maxY : g.minY + 16.0f, z1};
                if (std::ranges::any_of(shadowPlanes, [&](const auto& plane) {
                        return PackBoxOutside(plane, lo, hi);
                    }))
                    continue;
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
                if (g.layerCount[slot] && !(partial && slot == static_cast<size_t>(RenderLayer::Solid)) &&
                    (config.shadowTranslucent ||
                     (slot != static_cast<size_t>(RenderLayer::Translucent) &&
                      slot != static_cast<size_t>(RenderLayer::TranslucentCull))) &&
                    (!outOfView || (shadowCacheOn && slot == static_cast<size_t>(RenderLayer::Solid))))
                    shadowRuns[slot].push_back(
                        {static_cast<uint32_t>(g.page), g.iOff[slot], g.layerCount[slot]});
        }

        for (auto& runs : shadowRuns) {
            std::ranges::sort(runs, [](const ChunkMeshStore::Run& a, const ChunkMeshStore::Run& b) {
                return a.page != b.page ? a.page < b.page : a.first < b.first;
            });
            size_t out = 0;
            for (size_t i = 0; i < runs.size(); i++) {
                if (out > 0 && runs[out - 1].page == runs[i].page &&
                    runs[out - 1].first + runs[out - 1].count == runs[i].first)
                    runs[out - 1].count += runs[i].count;
                else
                    runs[out++] = runs[i];
            }
            runs.resize(out);
        }
    }

    conduit::texture_handle JavaPack::FeedbackCopy(conduit::command_list& list, conduit::texture_handle src) {
        const conduit::texture_desc* sd = gpu.Dev().get_desc(src);
        if (!sd)
            return {};
        const uint32_t w = sd->width, h = sd->height;
        const conduit::format format = sd->format;
        const size_t slot = FindFeedbackSlot(
            std::span<const Feedback>(feedback), passSerial,
            [&](const Feedback& f) {
                return f.width == w && f.height == h && f.format == format;
            },
            [&](const Feedback& f) {
                return f.source == src;
            });
        if (slot == feedback.size()) {
            const bool isDepth = format == conduit::format::d32_float;
            auto tex = MakeTexture(
                w, h, format,
                (isDepth ? conduit::texture_usage::depth_target : conduit::texture_usage::color_target) |
                    conduit::texture_usage::sampled | conduit::texture_usage::copy_dst,
                "pack feedback copy");
            if (!tex)
                return {};
            feedback.push_back({tex, {}, ~0ull, w, h, format});
        }
        Feedback& f = feedback[slot];
        if (f.serial != passSerial) {
            gpu.Transition(list, src, conduit::state::copy_src);
            gpu.Transition(list, f.tex, conduit::state::copy_dst);
            conduit::texture_copy c;
            c.width = w;
            c.height = h;
            list.copy_texture(f.tex, src, std::span<const conduit::texture_copy>(&c, 1));
            gpu.Transition(list, f.tex, conduit::state::shader_read);
            f.serial = passSerial;
            f.source = src;
            statCopies++;
            if (trace)
                std::fprintf(stderr, "[jshader] feedback copy %ux%u fmt %d\n", w, h,
                             static_cast<int>(format));
        }
        return f.tex;
    }

    void JavaPack::BeginPass(conduit::command_list& list, const std::vector<conduit::texture_handle>& colors,
                             conduit::texture_handle depthTex, uint32_t w, uint32_t h, bool clearDepth,
                             const std::vector<std::array<float, 4>>* clears, const char* passName,
                             bool overwrite) {
        passSerial++;
        statPasses++;
        conduit::rendering_desc rd;
        rd.color_count = static_cast<uint32_t>(colors.size());
        std::array<Gpu::TextureTransition, conduit::max_color_targets + 1> transitions{};
        size_t transitionCount = 0;
        for (size_t i = 0; i < colors.size(); i++) {
            transitions[transitionCount++] = {colors[i], conduit::state::color_target};
            rd.colors[i].texture = colors[i];
            const bool clear = clears && i < clears->size() && (*clears)[i][0] > -1e20f;
            rd.colors[i].load = clear       ? conduit::load_op::clear
                                : overwrite ? conduit::load_op::dont_care
                                            : conduit::load_op::load;
            rd.colors[i].store = conduit::store_op::store;
            if (clear)
                rd.colors[i].clear = (*clears)[i];
        }
        if (depthTex) {
            transitions[transitionCount++] = {depthTex, conduit::state::depth_write};
            rd.depth.texture = depthTex;
            rd.depth.load = clearDepth ? conduit::load_op::clear : conduit::load_op::load;
            rd.depth.store = conduit::store_op::store;
            rd.depth.clear_depth = 1.0f;
        }
        rd.name = passName;
        gpu.TransitionBatch(list, std::span(transitions.data(), transitionCount));
        list.begin_rendering(rd);
        list.set_viewport({0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f});
        list.set_scissor({0, 0, w, h});
    }

    void JavaPack::ClearBuffers(conduit::command_list& list, const FrameParams& params) {

        struct Target {
            conduit::texture_handle tex;
            std::array<float, 4> color;
            uint32_t w, h;
        };
        static thread_local std::vector<Target> targets;
        targets.clear();
        targets.reserve(jshader::kMaxColorTex * 2);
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
            for (int k = 0; k < 2; k++) {
                const conduit::texture_handle t = b.tex[k];
                if (!t)
                    continue;

                const bool clear = PackNeedsClear(cfg.clear, gpu.StateOf(t) == conduit::state::undefined);
                // A load/store-only render pass cannot change a persistent image.
                // Keep both ping-pong images intact and avoid redundant attachment transitions.
                if (clear)
                    targets.push_back({t, c, b.w, b.h});
            }
        }

        bool depthCleared = false;
        static thread_local std::vector<conduit::texture_handle> tex;
        static thread_local std::vector<std::array<float, 4>> clears;
        tex.reserve(conduit::max_color_targets);
        clears.reserve(conduit::max_color_targets);
        while (!targets.empty()) {
            const uint32_t w = targets.front().w, h = targets.front().h;
            tex.clear();
            clears.clear();
            const uint32_t batchLimit =
                gpu.Api() == conduit::api::webgpu
                    ? std::max(1u, std::min(gpu.Caps().limits.max_color_targets,
                                            gpu.Caps().limits.max_color_attachment_bytes_per_sample / 16u))
                    : conduit::max_color_targets;
            for (auto it = targets.begin(); it != targets.end() && tex.size() < batchLimit;) {
                if (it->w == w && it->h == h) {
                    tex.push_back(it->tex);
                    clears.push_back(it->color);
                    it = targets.erase(it);
                } else {
                    ++it;
                }
            }
            const bool withDepth = !depthCleared && w == width && h == height;
            depthCleared = depthCleared || withDepth;
            BeginPass(list, tex, withDepth ? depth[0] : conduit::texture_handle{}, w, h, withDepth, &clears,
                      "pack clear");
            list.end_rendering();
        }
        if (!depthCleared) {
            BeginPass(list, {}, depth[0], width, height, true, nullptr, "pack depth clear");
            list.end_rendering();
        }
    }

    bool JavaPack::DrawLayers(conduit::command_list& list, const char* programName,
                              const std::vector<RenderLayer>& layers, bool translucent, bool shadow,
                              int stage, float alphaRef) {
        bool any = false;
        if (trace)
            std::fprintf(stderr, "[jshader] draw %s shadow=%d runs: solid %zu cutout %zu translucent %zu\n",
                         programName, shadow ? 1 : 0, layerRuns[0].size(), layerRuns[1].size(),
                         layerRuns[2].size());
        for (RenderLayer layer : layers) {
            const auto& list2 =
                shadow ? shadowRuns[static_cast<size_t>(layer)] : layerRuns[static_cast<size_t>(layer)];
            any = any || !list2.empty();
        }
        if (!any)
            return true;
        Program* p = GetProgram(programName, false, nullptr, nullptr, conduit::format::unknown,
                                AlphaFor(programName, alphaRef));
        if (!p)
            return false;

        std::vector<conduit::texture_handle> colors;
        conduit::texture_handle depthTarget;
        uint32_t w = width, h = height;
        PipeState st;
        if (shadow) {
            for (auto i : shadowColor)
                if (i)
                    colors.push_back(i);
            depthTarget = shadowDepth;
            w = h = static_cast<uint32_t>(config.shadowMapResolution);
        } else {
            for (int idx : p->attachments) {
                if (idx < 0 || idx >= jshader::kMaxColorTex)
                    idx = 0;
                Buffer& b = bufs[static_cast<size_t>(idx)];
                if (!b.used)
                    b.used = true;
                colors.push_back(b.tex[b.cur] ? b.tex[b.cur] : bufs[0].tex[bufs[0].cur]);
            }
            depthTarget = depth[0];
        }
        if (colors.empty() && !shadow)
            return true;
        std::vector<conduit::texture_handle> attached = colors;
        attached.push_back(depthTarget);
        const conduit::bind_group_handle textures = Textures(list, *p, attached);
        if (!textures)
            return false;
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

        const bool prepassed = !shadow && !translucent && layers.size() == 1 &&
                               layers[0] == RenderLayer::Solid &&
                               DepthPrepass(list, *p, draw, textures, depthTarget, w, h);
        BeginPass(list, colors, depthTarget, w, h, false, nullptr, shadow ? "pack shadow" : "pack scene");
        if (!BindUniforms(list, *p, draw)) {
            list.end_rendering();
            return false;
        }
        list.set_bind_group(1, textures);
        BindStorage(list, *p);
        for (RenderLayer layer : layers) {
            const auto& runList =
                shadow ? shadowRuns[static_cast<size_t>(layer)] : layerRuns[static_cast<size_t>(layer)];
            if (runList.empty())
                continue;
            PipeState ls = st;
            ls.cull = !shadow && ((layer == RenderLayer::Solid && config.backFaceSolid) ||
                                  (layer == RenderLayer::CutoutCull && config.backFaceCutout) ||
                                  (layer == RenderLayer::TranslucentCull && config.backFaceTranslucent));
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
                Log("jshader", "{}: pipeline creation failed", programName);
                continue;
            }
            list.set_pipeline(pipe);
            DrawRunList(list, runList, layer);
        }
        list.end_rendering();
        if (p->imageMask || !config.bufferObjects.empty())
            StorageBarrier(list, *p);
        return true;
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
        if (multi && cache && runList.size() > 1 && runList.size() <= UINT32_MAX &&
            std::adjacent_find(runList.begin(), runList.end(),
                               [](const auto& a, const auto& b) {
                                   return a.page == b.page;
                               }) != runList.end() &&
            runList.size() <= gpu.Caps().limits.max_buffer_size / stride) {
            const auto frame = gpu.FrameNumber();
            if (cache->frame == frame && cache->instances == instanceCount)
                all = cache->slice;
            else {
                all = gpu.Ring(runList.size() * stride, 16);
                if (all.data) {
                    auto* cmds = reinterpret_cast<conduit::draw_indexed_indirect_command*>(all.data);
                    for (size_t k = 0; k < runList.size(); ++k)
                        cmds[k] = {runList[k].count, instanceCount, runList[k].first, 0, 0};
                    *cache = {frame, instanceCount, all};
                }
            }
        }
        // A new call may follow a different pipeline/pass, so only cache
        // buffer bindings within this invocation.
        conduit::buffer_handle boundVb{};
        conduit::buffer_handle boundIb{};
        for (size_t i = 0; i < runList.size();) {
            size_t j = i + 1;
            while (j < runList.size() && runList[j].page == runList[i].page)
                j++;
            const conduit::buffer_handle vb = meshes.Extension(runList[i].page);
            const conduit::buffer_handle ib = meshes.Indices(runList[i].page, layer);
            if (!vb || !ib) {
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
                list.draw_indexed_indirect(all.buffer, all.offset + i * stride, static_cast<uint32_t>(n),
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
        ps.colorCount = 0;
        ps.depth = conduit::format::d32_float;
        ps.depthTest = true;
        ps.depthWrite = true;
        ps.depthOp = conduit::compare_op::less_equal;
        ps.cull = true;
        ps.mask = conduit::color_mask::none;
        fragmentOverride = empty->fs;
        const conduit::pipeline_handle pipe = PipelineFor(p, ps);
        fragmentOverride = {};
        if (!pipe)
            return false;
        BeginPass(list, {}, depthTarget, w, h, false, nullptr, "pack depth prepass");
        if (!BindUniforms(list, p, draw)) {
            list.end_rendering();
            return false;
        }
        list.set_bind_group(1, textures);
        BindStorage(list, p);
        list.set_pipeline(pipe);
        DrawRunList(list, runList, RenderLayer::Solid);
        list.end_rendering();
        return true;
    }

    void JavaPack::DrawShadows(conduit::command_list& list) {
        if (!config.shadowEnabled || !shadowDepth)
            return;

        const bool partial = shadowPartial && shadowCacheValid && shadowCacheDepth;
        if (partial) {
            GpuMark(list, "shadow cached");
            CopyDepth(list, shadowCacheDepth, shadowDepth);
            for (int i = 0; i < 2; i++)
                if (shadowColor[i] && shadowCacheColor[i])
                    CopyDepth(list, shadowCacheColor[i], shadowColor[i]);
            shadowCacheAge++;
        } else {
            std::vector<conduit::texture_handle> colors;
            std::vector<std::array<float, 4>> clears;
            for (int i = 0; i < 2; i++)
                if (shadowColor[i] && (config.shadowColorClear[i] || !shadowCleared)) {
                    colors.push_back(shadowColor[i]);
                    clears.push_back({config.shadowColorClearColor[i][0], config.shadowColorClearColor[i][1],
                                      config.shadowColorClearColor[i][2],
                                      config.shadowColorClearColor[i][3]});
                }
            const uint32_t res = static_cast<uint32_t>(config.shadowMapResolution);
            BeginPass(list, colors, shadowDepth, res, res, true, &clears, "pack shadow clear");
            list.end_rendering();
            shadowCleared = true;
        }
        using K = ExternalDraw::Kind;
        if (config.shadowTerrain && !partial) {
            GpuMark(list, "shadow solid");
            DrawLayers(list, "shadow_solid", {RenderLayer::Solid}, false, true, 8, -1.0f);
        }
        if (!partial && shadowCacheOn && shadowSkipState == 1 && EnsureShadowCache()) {
            CopyDepth(list, shadowDepth, shadowCacheDepth);
            for (int i = 0; i < 2; i++)
                if (shadowColor[i] && shadowCacheColor[i])
                    CopyDepth(list, shadowColor[i], shadowCacheColor[i]);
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
        if (shadowDepthNoTranslucents)
            CopyDepth(list, shadowDepth, shadowDepthNoTranslucents);
        GpuMark(list, "shadow water");
        if (config.shadowTerrain && config.shadowTranslucent)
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
        DrawLayers(list, "gbuffers_terrain_solid", {RenderLayer::Solid}, false, false, 8, -1.0f);
        DrawLayers(list, "gbuffers_terrain_cutout", {RenderLayer::Cutout, RenderLayer::CutoutCull}, false,
                   false, 10, 0.5f);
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
        std::vector<conduit::texture_handle> colors;
        for (int idx : p->attachments) {
            if (idx < 0 || idx >= jshader::kMaxColorTex)
                idx = 0;
            Buffer& b = bufs[static_cast<size_t>(idx)];
            b.used = true;
            colors.push_back(b.tex[b.cur] ? b.tex[b.cur] : bufs[0].tex[bufs[0].cur]);
        }
        if (colors.empty())
            return;
        textureOverride = texture;
        std::vector<conduit::texture_handle> attached = colors;
        attached.push_back(depth[0]);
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
        BeginPass(list, colors, depth[0], width, height, false, nullptr, "pack sky");
        jshader::PackDrawState d = TerrainDraw();
        std::memcpy(d.modelView, modelView, sizeof(d.modelView));
        d.renderStage = stage;
        if (colorModulator)
            std::memcpy(d.colorModulator, colorModulator, sizeof(d.colorModulator));
        if (!BindUniforms(list, *p, d)) {
            list.end_rendering();
            return;
        }
        list.set_bind_group(1, textures);
        BindStorage(list, *p);
        list.set_pipeline(pipe);
        list.set_vertex_buffer(0, ring ? ring : vb,
                               ring ? ringOffset : static_cast<uint64_t>(first) * kPackVertexBytes);
        list.draw(count, 1, 0, 0);
        list.end_rendering();
    }

    void JavaPack::DrawSkyMesh(conduit::command_list& list, const PackMesh& mesh, const SkyLayer& layer) {
        if (mesh.Empty())
            return;
        const gpu::RingSlice slice = gpu.Ring(mesh.SizeBytes(), 16);
        if (!slice.data)
            return;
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

        DrawSkyMesh(list, sky::Dome(frameState.skyColor), {"gbuffers_skybasic", 1, rotation, {}});
        if (frame.sky.sunrise[3] > 0.0f)
            DrawSkyMesh(list, sky::SunriseFan(frame.sky.sunrise, static_cast<float>(angle)),
                        {"gbuffers_skybasic", 2, rotation, {}});

        const float rainAlpha = std::clamp(frame.sky.rainBrightness, 0.0f, 1.0f);
        const float celestial[4] = {1.0f, 1.0f, 1.0f, rainAlpha};
        DrawSkyObjects(list, "gbuffers_skytextured", 4, skyStatic, starVertexCount, 6, {}, 0, spun, skySunTex,
                       true, celestial);
        DrawSkyMesh(list, sky::MoonQuad(frame.sky.moonPhase),
                    {"gbuffers_skytextured", 5, spun, skyMoonTex, true, celestial});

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
        else
            DrawOverworldSky(list, rotation);
    }

}
