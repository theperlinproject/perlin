#include "client/systems/renderer/gpu/passes/DepthClearPolicy.hpp"
#include "client/systems/renderer/gpu/passes/DynamicLightBound.hpp"
#include "client/systems/renderer/gpu/passes/UiTexturePolicy.hpp"
#include "client/systems/renderer/gpu/terrain/DirectDrawOffsets.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainIndexPattern.hpp"
#include <thread>
#include "client/systems/renderer/gpu/passes/CameraSpace.hpp"
#include "client/systems/renderer/gpu/passes/InstanceCoalescing.hpp"
#include "client/systems/renderer/gpu/passes/KeyGroups.hpp"
#include <chrono>
#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/gpu/device/QueueOverlapPolicy.hpp"
#include "client/systems/renderer/gpu/terrain/CullWorkPolicy.hpp"
#include "client/systems/renderer/gpu/device/DeviceRecovery.hpp"
#include "client/systems/renderer/gpu/passes/PostEffectPlan.hpp"
#include "util/GraphicsDebugger.hpp"

#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "client/systems/resources/BundledShaderPack.hpp"
#include "client/systems/javashaders/WebGpuTranslator.hpp"
#include "client/systems/gfx/MaterialDb.hpp"
#include "client/systems/gfx/Tessellator.hpp"
#include <conduit/render_profile.hpp>
#include <conduit/submission.hpp>
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/RenderWorkerBudget.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/Platform.hpp"
#include "util/Paths.hpp"
#include "util/Resources.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include "util/Log.hpp"
#include "util/FileIo.hpp"

namespace perlin {
    gpu::PipelineKey RenderContext_rhi::KeyFor(const ViewData& view, const DrawState& s) const {
        gpu::PipelineKey k;
        k.program = static_cast<uint16_t>(std::max(0, ProgramIndex(s.program)));
        k.layout = s.layout;
        k.cull = s.cull;
        k.front = s.front;
        k.depthTest = s.depthTest;
        k.depthWrite = s.depthWrite;
        k.depthOp = view.reversedZ ? ReverseOp(s.depthOp) : s.depthOp;
        k.blend = s.blend;
        k.srcColor = s.srcColor;
        k.dstColor = s.dstColor;
        k.srcAlpha = s.srcAlpha;
        k.dstAlpha = s.dstAlpha;
        k.mask = s.mask;
        k.alphaOp = s.alphaOp;
        k.alphaToCoverage = s.alphaToCoverage;
        k.color = view.colorFormat;
        k.depth = view.depthFormat;
        k.colorCount = static_cast<uint8_t>(view.colorCount);
        k.color1 = view.colorFormat1;
        k.color2 = view.colorFormat2;
        return k;
    }

    void RenderContext_rhi::ResetBindings() {
        bound = {};
        model = glm::mat4(1.0f);
        modelIdentity = true;
    }

    void RenderContext_rhi::SetTransform(const glm::mat4& m) {
        model = m;
        modelIdentity = false;
    }

    void RenderContext_rhi::SetMatrix(const float columnMajor[16]) {
        uni.Mat4("u_mvp", columnMajor);
    }

    void RenderContext_rhi::BindTexture(const char* name, conduit::texture_handle texture,
                                        gpu::SamplerKind sampler) {
        const conduit::texture_slot* slot = gpu.Library().find_texture(name);
        if (!slot || !texture)
            return;
        bound.texture[slot->slot] = texture;
        bound.sampler[slot->slot] = sampler;
    }

    bool RenderContext_rhi::Prepare(View view, const DrawState& state, DrawCall& dc) {
        int program = ProgramIndex(state.program);
        if (!frameOpen || program < 0)
            return false;
        ViewData& vd = views[static_cast<size_t>(view)];
        gpu::PipelineKey key = KeyFor(vd, state);
        conduit::pipeline_handle pipeline;
        conduit::bind_group_handle textureGroup;
        const auto terrainProgram = static_cast<size_t>(state.program);
        const bool severalPages = atlasTiles > kAtlasPageTiles;
        const auto& variants = severalPages     ? terrainPagedLodPrograms
                               : atlasGrid == 1 ? terrainHardwareLodPrograms
                                                : terrainCellLodPrograms;
        int specialistProgram = -1;
        if (terrainProgram < variants.size() && variants[terrainProgram] >= 0 && !frame.rgss &&
            atlasTiles > 0 && !javaActive && !packActive && !PackRunning() &&
            gpu::SafeModeLevel().load() == 0 && !CanCacheStockTerrain())
            specialistProgram = variants[terrainProgram];
        else if (state.program == Program::Temporal)
            specialistProgram = temporalGatherProgram;
        // The two depth gathers require a one-to-one pixel grid. Keep the
        // individual point samples for rescaling and underwater distortion.
        else if (state.program == Program::Post && view == View::BlurOut && frame.antiAliasing > 0 &&
                 post.worldDepth && post.worldW == vd.w && post.worldH == vd.h &&
                 !(packActive && frame.cameraMedium == 1))
            specialistProgram = postGatherProgram;
        if (specialistProgram >= 0) {
            auto specialist = key;
            specialist.program = static_cast<uint16_t>(specialistProgram);
            const auto shader = gpu.Pipeline(specialist);
            if (gpu.Dev().get_pipeline_status(shader) == conduit::pipeline_status::ready) {
                pipeline = shader;
                program = specialist.program;
            }
        }
        // The sampler picks the mip level of a tile for much less than the shader does, on any page.
        const bool samplerLod = terrainProgram < terrainHardwareLodPrograms.size() && !frame.rgss &&
                                atlasGrid == 1 && atlasTiles > kAtlasPageTiles && !javaActive &&
                                !packActive && gpu::SafeModeLevel().load() == 0 && !CanCacheStockTerrain();
        for (const int variant :
             {samplerLod ? gpu.IndexedAtlasProgram(terrainHardwareLodPrograms[terrainProgram]) : -1,
              gpu.IndexedAtlasProgram(program)}) {
            if (pipeline || variant < 0 || PackRunning())
                continue;
            // The indexed shader uses one sampler for all four atlas pages.
            // Do not change sampling semantics for nonstandard bindings.
            const bool compatible = std::ranges::all_of(gpu::kAtlasSlots, [&](uint32_t slot) {
                return bound.sampler[slot] == gpu::SamplerKind::PointMipRepeat;
            });
            if (compatible) {
                auto indexedKey = key;
                indexedKey.program = static_cast<uint16_t>(variant);
                const auto candidate = gpu.Pipeline(indexedKey);
                // A native handle may still be compiling asynchronously. Keep
                // the legacy draw until the optional pipeline is really ready.
                if (gpu.Dev().get_pipeline_status(candidate) == conduit::pipeline_status::ready) {
                    gpu::TextureSet set = bound;
                    set.indexedAtlas = true;
                    textureGroup = gpu.TextureGroup(set);
                    if (textureGroup) {
                        pipeline = candidate;
                        program = variant;
                    }
                }
            }
        }
        if (!pipeline) {
            pipeline = gpu.Pipeline(key);
            textureGroup = {};
        }
        if (!pipeline)
            return false;

        if (builtinIds[0] < 0) {
            static constexpr const char* names[kBuiltinCount] = {
                "u_modelViewProj", "u_viewProj", "u_view", "u_proj", "u_model", "u_viewRect", "u_viewTexel"};
            for (int i = 0; i < kBuiltinCount; i++)
                builtinIds[i] = uni.Id(names[i]);
        }
        const conduit::program_info& info = gpu.ProgramInfo(program);
        const auto& binder = uni.For(info, program);
        const bool builtin = builtinPrograms[static_cast<size_t>(state.program)];
        const uint32_t mask = builtin ? binder.BuiltinMask(builtinIds) : 127u;
        if (mask & 3u) {
            const glm::mat4& viewProj = vd.viewProjection.Get(vd.proj, vd.view);
            if (mask & 1u) {
                const glm::mat4 mvp = modelIdentity ? viewProj : viewProj * model;
                uni.Mat4(builtinIds[0], glm::value_ptr(mvp));
            }
            if (mask & 2u)
                uni.Mat4(builtinIds[1], glm::value_ptr(viewProj));
        }
        if (mask & 4u)
            uni.Mat4(builtinIds[2], glm::value_ptr(vd.view));
        if (mask & 8u)
            uni.Mat4(builtinIds[3], glm::value_ptr(vd.proj));
        if (mask & 16u)
            uni.Mat4(builtinIds[4], glm::value_ptr(model));
        if (mask & 32u) {
            const float rect[4] = {static_cast<float>(vd.x), static_cast<float>(vd.y),
                                   static_cast<float>(vd.w), static_cast<float>(vd.h)};
            uni.Set(builtinIds[5], rect, 4);
        }
        if (mask & 64u) {
            const float texel[4] = {vd.w ? 1.0f / static_cast<float>(vd.w) : 0.0f,
                                    vd.h ? 1.0f / static_cast<float>(vd.h) : 0.0f, 0.0f, 0.0f};
            uni.Set(builtinIds[6], texel, 4);
        }

        dc = {};
        dc.pipeline = pipeline;
        dc.usesDepth = state.depthTest || state.depthWrite;
        dc.builtinInstances = builtin && state.layout == gpu::VertexLayout::UiInstanced;
        dc.builtinUiOffsets = builtin && (state.layout == gpu::VertexLayout::Ui || dc.builtinInstances);
        if (info.uniform_bytes) {
            if (uniformCache.size() <= static_cast<size_t>(program))
                uniformCache.resize(static_cast<size_t>(program) + 1);
            UniformCache& cache = uniformCache[static_cast<size_t>(program)];
            const uint64_t frameId = gpu.FrameNumber();
            const uint64_t revision = uni.Revision(binder);
            if (cache.valid && cache.frame == frameId && cache.version == revision) {
                dc.uniformChunk = cache.chunk;
                dc.uniformOffset = cache.offset;
            } else {
                const gpu::RingSlice slice = gpu.Ring(info.uniform_bytes, 256);
                if (!slice.data)
                    return false;
                uni.Write(binder, slice.data);
                dc.uniformChunk = slice.chunk;
                dc.uniformOffset = static_cast<uint32_t>(slice.offset);
                cache = {revision, slice.chunk, dc.uniformOffset, frameId, true};
            }
        } else {
            const uint64_t frameId = gpu.FrameNumber();
            if (!emptyUniform.valid || emptyUniform.frame != frameId) {
                const gpu::RingSlice slice = gpu.Ring(256, 256);
                if (!slice.data)
                    return false;
                std::memset(slice.data, 0, 256);
                emptyUniform = {0, slice.chunk, static_cast<uint32_t>(slice.offset), frameId, true};
            }
            dc.uniformChunk = emptyUniform.chunk;
            dc.uniformOffset = emptyUniform.offset;
        }
        dc.textures = textureGroup ? textureGroup : gpu.TextureGroup(bound);
        if (textureGroup)
            indexedAtlasPrepared = true;
        return bool(dc.textures);
    }

    RenderContext_rhi::DrawCall& RenderContext_rhi::Push(View view, const DrawCall& templ,
                                                         const Source& vertices, const Source* indices,
                                                         conduit::index_type indexType, uint32_t first,
                                                         uint32_t count, const conduit::rect* scissor) {
        DrawCall& dc = views[static_cast<size_t>(view)].draws.emplace_back(templ);
        dc.vertices = vertices.buffer;
        dc.vertexOffset = vertices.offset;
        if (indices) {
            dc.indices = indices->buffer;
            dc.indexOffset = indices->offset;
            dc.indexType = indexType;
        }
        dc.first = first;
        dc.count = count;
        if (scissor) {
            dc.scissor = true;
            dc.rect = *scissor;
        }
        return dc;
    }

    bool RenderContext_rhi::CountedIndirect() const {
        static const int forced =
            PERLIN_ENV("PERLIN_COUNTED_INDIRECT") ? std::atoi(PERLIN_ENV("PERLIN_COUNTED_INDIRECT")) : -1;
        if (forced >= 0)
            return forced > 0;
        const auto& caps = const_cast<gpu::Gpu&>(gpu).Caps();
        if (!caps.features.draw_indirect_count)
            return false;
        const std::string& name = caps.adapter.name;
        return name.find("llvmpipe") != std::string::npos || name.find("lavapipe") != std::string::npos;
    }

    bool RenderContext_rhi::UseSmallDirectDraws() const {
        return gpu.Api() == conduit::api::d3d12 && !javaActive && !packActive && !PackRunning() &&
               !PERLIN_ENV("PERLIN_NO_SMALL_DIRECT_DRAWS");
    }

    bool RenderContext_rhi::NormalizeDirectOffsets() const {
        const auto api = gpu.Api();
        return api != conduit::api::gles && api != conduit::api::opengl &&
               !PERLIN_ENV("PERLIN_NO_DIRECT_DRAW_OFFSETS");
    }

    bool RenderContext_rhi::UseMultiDraw() const {
        static const bool off = PERLIN_ENV("PERLIN_NO_MDI") != nullptr;
        return !off && gpu.Caps().features.multi_draw_indirect &&
               !gpu::ConservativeD3D12(gpu.Api(), gpu::SafeModeLevel().load());
    }

    conduit::buffer_handle RenderContext_rhi::CpuTerrainLocalIndices() {
        const auto api = gpu.Api();
        // The stock vertex shaders use the effective vertex index; keep pack and Java paths unchanged.
        if (javaActive || packActive || PackRunning() || PERLIN_ENV("PERLIN_NO_CPU_LOCAL_INDICES") ||
            (api != conduit::api::d3d12 && api != conduit::api::vulkan))
            return {};
        return meshes.EnsureLocalPattern() ? meshes.LocalIndices() : conduit::buffer_handle{};
    }

    void RenderContext_rhi::PushTerrainRuns(View view, const DrawCall& templ,
                                            conduit::buffer_handle vertexBuffer,
                                            conduit::buffer_handle indexBuffer,
                                            conduit::buffer_handle localIndices,
                                            std::span<const gpu::ChunkMeshStore::Run> runs, bool multi) {
        if (runs.empty() || !vertexBuffer || !indexBuffer)
            return;
        // Never add draws just to shrink the index type. Keep the global pattern for a batch with a large run.
        const bool local = localIndices && std::ranges::all_of(runs, [](const auto& r) {
                               return gpu::CanUseLocalCpuRun(r.first, r.count);
                           });
        DrawCall dc = templ;
        dc.vertices = vertexBuffer;
        dc.vertexOffset = 0;
        dc.indices = local ? localIndices : indexBuffer;
        dc.indexOffset = 0;
        dc.indexType = local ? conduit::index_type::u16 : conduit::index_type::u32;
        auto& draws = views[static_cast<size_t>(view)].draws;
        const auto command = [&](const auto& r) {
            return conduit::draw_indexed_indirect_command{
                r.count, 1, local ? 0u : r.first,
                local ? static_cast<int32_t>(gpu::LocalVertexBase(r.first)) : 0, 0};
        };
        const auto direct = [&](const auto& r) {
            const auto c = command(r);
            dc.first = c.first_index;
            dc.count = c.index_count;
            dc.baseVertex = c.vertex_offset;
            draws.push_back(dc);
        };
        // Ordered translucent terrain can change vertex page every run.
        // A singleton fits in the draw itself, without a second run stream.
        if (runs.size() == 1) {
            direct(runs.front());
            return;
        }
        if (!multi) {
            dc.firstRun = static_cast<uint32_t>(terrainRuns.size());
            dc.runCount = static_cast<uint32_t>(runs.size());
            terrainRuns.resize(terrainRuns.size() + runs.size());
            std::ranges::transform(runs, terrainRuns.end() - dc.runCount, [&](const auto& r) {
                const auto c = command(r);
                return TerrainRun{c.first_index, c.index_count, c.vertex_offset};
            });
            draws.push_back(dc);
            return;
        }
        const bool dx12 = UseSmallDirectDraws();
        const uint32_t limit = gpu.Caps().limits.max_indirect_draw_count;
        if (gpu::PlanCpuIndirect(runs.size(), multi, dx12, limit)) {
            const gpu::RingSlice slice =
                gpu.Ring(runs.size() * sizeof(conduit::draw_indexed_indirect_command), 16);
            if (slice.data) {
                auto* cmds = reinterpret_cast<conduit::draw_indexed_indirect_command*>(slice.data);
                for (size_t i = 0; i < runs.size(); ++i)
                    cmds[i] = command(runs[i]);
                dc.indirect = slice.buffer;
                gpu::SubmitIndirectRanges(runs.size(), limit, [&](size_t first, uint32_t count) {
                    dc.indirectOffset = slice.offset + first * sizeof(*cmds);
                    dc.indirectDraws = count;
                    draws.push_back(dc);
                });
                return;
            }
        }
        for (const auto& r : runs)
            direct(r);
    }

    bool RenderContext_rhi::EnsureUiCull() {
        if (uiCull.pipeline)
            return true;
        if (uiCull.failed)
            return false;
        uiCull.failed = true;
        if (!gpu.Caps().features.compute_dispatch || gpu.Caps().limits.max_push_constant_bytes < 112)
            return false;
        const conduit::shader_library& library = gpu.Library();
        const conduit::program_info* info = library.find("ui_cull");
        if (!info)
            return false;
        const conduit::shader_target target = gpu.ShaderTarget();
        const auto code = library.code(*info, conduit::shader_stage::compute, target);
        if (code.empty())
            return false;
        conduit::device& dev = gpu.Dev();
        conduit::shader_desc sd;
        sd.stage = conduit::shader_stage::compute;
        sd.format = conduit::shader_library::format_for(target);
        sd.code = code;
        sd.entry = conduit::shader_library::entry_for(conduit::shader_stage::compute, target);
        sd.name = "ui_cull";
        uiCull.shader = dev.create_shader(sd);
        const conduit::bind_layout_entry entries[] = {
            {0, conduit::binding_type::storage_buffer, conduit::shader_stage::compute},
            {1, conduit::binding_type::storage_buffer_rw, conduit::shader_stage::compute},
        };
        conduit::bind_layout_desc bl;
        bl.entries = entries;
        bl.name = "ui cull bindings";
        uiCull.bindLayout = dev.create_bind_layout(bl);
        conduit::pipeline_layout_desc pl;
        pl.sets[0] = uiCull.bindLayout;
        pl.push_constant_bytes = 112;
        pl.push_constant_stages = conduit::shader_stage::compute;
        pl.name = "ui cull layout";
        uiCull.layout = dev.create_pipeline_layout(pl);
        conduit::compute_pipeline_desc cp;
        cp.compute = uiCull.shader;
        cp.layout = uiCull.layout;
        cp.name = "ui_cull";
        uiCull.pipeline = uiCull.shader && uiCull.bindLayout && uiCull.layout
                              ? dev.create_compute_pipeline(cp)
                              : conduit::pipeline_handle{};
        uiCull.failed = !uiCull.pipeline;
        return !uiCull.failed;
    }

    void RenderContext_rhi::GroupOpaqueDraws(View view) {
        // Entities of different types, their armour, glint, held items and shadows
        // interleave in submission order, which leaves the multi-draw batching
        // with runs of one or two draws. The view is split into sections at hard
        // barriers (anything that is neither an opaque depth-written entity draw
        // nor another depth-tested entity draw). Within a section the opaque
        // depth-written draws are drawn first, grouped by state, then the other
        // depth-tested draws (blended layers, items, glint, eyes, blob shadows)
        // in their original order: the usual opaque-then-transparent order.
        // Depth testing makes the opaque result independent of their order, and
        // the later draws now blend over the opaque surfaces behind them.
        // Groups appear in the order their state was first seen and keep their
        // draws in submission order, so each entity's layers stay in order when
        // all entities of a type submit their layers in the same sequence.
        auto& draws = views[static_cast<size_t>(view)].draws;
        static thread_local gpu::KeyGroups<7> groups;
        static thread_local std::vector<uint32_t> group, start;
        static thread_local std::vector<DrawCall> sorted;
        size_t written = 0; // draws that already stand in sorted
        const auto keepUntil = [&](size_t end) {
            sorted.resize(draws.size());
            std::copy(draws.begin() + static_cast<ptrdiff_t>(written),
                      draws.begin() + static_cast<ptrdiff_t>(end),
                      sorted.begin() + static_cast<ptrdiff_t>(written));
            written = end;
        };
        for (size_t i = 0; i < draws.size();) {
            if (!draws[i].reorderable && !draws[i].afterOpaque) {
                ++i;
                continue;
            }
            size_t end = i, opaque = 0;
            for (; end < draws.size() && (draws[end].reorderable || draws[end].afterOpaque); ++end)
                opaque += draws[end].reorderable;
            const size_t n = end - i;
            if (opaque > 1) {
                const auto keyFor = [](const DrawCall& d) -> gpu::KeyGroups<7>::Key {
                    return {d.pipeline.value,  d.textures.value, d.vertices.value, d.indices.value,
                            d.instances.value, d.uniformChunk,   d.uniformOffset};
                };
                const auto order =
                    gpu::ClassifyOpaqueOrder(std::span<const DrawCall>(draws).subspan(i, n), opaque, keyFor);
                if (order != gpu::OpaqueOrder::Group) {
                    if (order == gpu::OpaqueOrder::Partition) {
                        keepUntil(i);
                        size_t nextOpaque = i, nextOther = i + opaque;
                        for (size_t k = i; k < end; ++k)
                            sorted[draws[k].reorderable ? nextOpaque++ : nextOther++] = draws[k];
                        written = end;
                    }
                    i = end;
                    continue;
                }
                // Group 0 holds the other depth-tested draws and is emitted last.
                group.resize(n);
                start.assign(1, 0);
                groups.Reset(opaque);
                for (size_t k = 0; k < n; ++k) {
                    const DrawCall& d = draws[i + k];
                    group[k] = d.reorderable ? 1 + groups.Of(keyFor(d)) : 0;
                    if (group[k] == start.size())
                        start.push_back(0);
                    ++start[group[k]];
                }
                // Opaque groups first, in first-seen order, then group 0.
                // Subtracting one maps group zero to UINT32_MAX.
                if (std::ranges::is_sorted(group, {}, [](uint32_t id) {
                        return id - 1u;
                    })) {
                    i = end;
                    continue;
                }
                uint32_t at = 0;
                for (size_t g = 1; g < start.size(); ++g)
                    at += std::exchange(start[g], at);
                start[0] = at;
                keepUntil(i);
                for (size_t k = 0; k < n; ++k)
                    sorted[i + start[group[k]]++] = draws[i + k];
                written = end;
            }
            i = end;
        }
        if (written) {
            keepUntil(draws.size());
            draws.swap(sorted);
        }
    }

    void RenderContext_rhi::CoalesceUiInstances(View view, bool preserveCull) {
        auto& draws = views[static_cast<size_t>(view)].draws;
        draws.resize(gpu::CoalesceBuiltinInstances(std::span(draws), sizeof(gpu::UiInstance), preserveCull));
    }

    void RenderContext_rhi::BatchUiDraws(View view, bool cull) {
        std::vector<DrawCall>& draws = views[static_cast<size_t>(view)].draws;
        if (draws.empty() || (draws.size() == 1 && !cull))
            return;
        // Singletons and failed ring allocations bypass the compute shader.
        // Test those bounds here instead of submitting an invisible direct draw.
        Frustum directFrustum{};
        if (cull)
            directFrustum = Frustum::FromViewProjection(glm::make_mat4(frame.viewProjection));
        constexpr uint64_t kInst = sizeof(gpu::UiInstance);
        const auto limit = gpu.Caps().limits.max_indirect_draw_count;
        if (!limit)
            return;
        const bool allowPlain = NormalizeDirectOffsets() && !javaActive && !packActive && !PackRunning();
        const auto batchable = [&](const DrawCall& d) {
            if (d.compactParticles || !d.indices || d.indirectDraws || d.runCount || d.baseVertex ||
                !d.instanceCount || !d.count)
                return false;
            if (!d.instances && !(allowPlain && d.builtinUiOffsets && !d.builtinInstances))
                return false;
            const uint32_t stride = d.indexType == conduit::index_type::u16 ? 2u : 4u;
            return gpu::NormalizeDirectDraw(d.vertexOffset, sizeof(UiVertex), d.indexOffset, stride,
                                            d.first, d.count, d.instanceOffset, d.instances ? kInst : 0,
                                            d.instanceCount).valid;
        };
        const auto same = [](const DrawCall& a, const DrawCall& b) {
            return a.pipeline == b.pipeline && a.uniformChunk == b.uniformChunk &&
                   a.uniformOffset == b.uniformOffset && a.textures == b.textures &&
                   a.vertices == b.vertices && a.indices == b.indices && a.instances == b.instances &&
                   a.indexType == b.indexType && a.scissor == b.scissor &&
                   (!a.scissor || (a.rect.x == b.rect.x && a.rect.y == b.rect.y &&
                                   a.rect.width == b.rect.width && a.rect.height == b.rect.height));
        };
        // Read runs from left to right; output never overtakes the unread
        // input. Keep the view's allocation for subsequent frames.
        size_t written = 0;
        const auto retain = [&](size_t index) {
            const auto& draw = draws[index];
            if (cull && draw.builtinInstances && draw.cullable &&
                gpu::SphereOutside(directFrustum.planes, draw.bounds))
                return;
            if (written != index)
                draws[written] = std::move(draws[index]);
            ++written;
        };
        for (size_t i = 0; i < draws.size();) {
            size_t j = i + 1;
            if (batchable(draws[i]))
                while (j < draws.size() && j - i < limit && same(draws[i], draws[j]) && batchable(draws[j]))
                    j++;
            const size_t n = j - i;
            if (n < 2 && !(cull && batchable(draws[i]) && draws[i].cullable && draws[i].instanceCount > 1)) {
                retain(i);
                i = j;
                continue;
            }
            bool cullRun = cull && draws[i].instances;
            for (size_t k = i; k < j && cullRun; k++)
                cullRun = draws[k].cullable;
            DrawCall merged = draws[i];
            merged.vertexOffset = 0;
            merged.indexOffset = 0;
            merged.instanceOffset = 0;
            merged.first = merged.count = 0;
            merged.indirectDraws = static_cast<uint32_t>(n);
            const auto command = [&](const DrawCall& d, uint32_t* c) {
                c[0] = d.count;
                c[1] = d.instanceCount;
                const uint32_t stride = d.indexType == conduit::index_type::u16 ? 2u : 4u;
                c[2] = static_cast<uint32_t>(d.indexOffset / stride) + d.first;
                c[3] = static_cast<uint32_t>(d.vertexOffset / sizeof(UiVertex));
                c[4] = static_cast<uint32_t>(d.instanceOffset / kInst);
            };
            if (cullRun && uiCull.entries.size() + n <= uiCull.capacity) {
                merged.indirect = uiCull.output;
                merged.indirectOffset =
                    uiCull.entries.size() * sizeof(conduit::draw_indexed_indirect_command);
                for (size_t k = i; k < j; k++) {
                    UiCullEntry e{};
                    command(draws[k], e.command);
                    std::memcpy(e.bounds, draws[k].bounds, sizeof(e.bounds));
                    uiCull.entries.push_back(e);
                }
            } else {
                const gpu::RingSlice slice = gpu.Ring(n * sizeof(conduit::draw_indexed_indirect_command), 16);
                if (!slice.data) {
                    for (size_t k = i; k < j; ++k)
                        retain(k);
                    i = j;
                    continue;
                }
                auto* cmds = reinterpret_cast<uint32_t*>(slice.data);
                for (size_t k = i; k < j; k++)
                    command(draws[k], cmds + (k - i) * 5);
                merged.indirect = slice.buffer;
                merged.indirectOffset = slice.offset;
            }
            draws[written++] = std::move(merged);
            i = j;
        }
        draws.resize(written);
    }

    void RenderContext_rhi::RecordUiCull(conduit::command_list& list) {
        if (uiCull.entries.empty())
            return;
        const uint64_t align = std::max<uint64_t>(256, gpu.Caps().limits.storage_buffer_alignment);
        const uint64_t bytes = uiCull.entries.size() * sizeof(UiCullEntry);
        const gpu::RingSlice slice = gpu.Ring(bytes, align);
        // Retain the CPU commands until a dispatch has been recorded.
        if (!slice.data)
            return;
        std::memcpy(slice.data, uiCull.entries.data(), bytes);
        conduit::bind_group_entry entries[2] = {};
        entries[0].binding = 0;
        entries[0].buffer = {slice.buffer, slice.offset, bytes};
        entries[1].binding = 1;
        entries[1].buffer = {uiCull.output, 0, 0};
        conduit::bind_group_desc bg;
        bg.layout = uiCull.bindLayout;
        bg.entries = entries;
        bg.per_frame = true;
        bg.name = "ui cull group";
        const conduit::bind_group_handle group = gpu.Dev().create_bind_group(bg);
        if (group) {
            struct {
                float planes[6][4];
                uint32_t count, pad[3];
            } push{};
            const Frustum f = Frustum::FromViewProjection(glm::make_mat4(frame.viewProjection));
            std::memcpy(push.planes, f.planes, sizeof(push.planes));
            push.count = static_cast<uint32_t>(uiCull.entries.size());
            list.barrier(conduit::buffer_barrier{uiCull.output, conduit::state::indirect_argument,
                                                 conduit::state::shader_write});
            list.set_pipeline(uiCull.pipeline);
            list.set_bind_group(0, group);
            list.push_constants(&push, sizeof push);
            list.dispatch((push.count + 63) / 64, 1, 1);
            list.barrier(conduit::buffer_barrier{uiCull.output, conduit::state::shader_write,
                                                 conduit::state::indirect_argument});
            uiCull.entries.clear();
        }
    }

    void RenderContext_rhi::Submit(View view, const DrawState& state, const Source& vertices,
                                   const Source* indices, conduit::index_type indexType, uint32_t first,
                                   uint32_t count, const conduit::rect* scissor) {
        DrawCall dc;
        if (count && vertices.buffer && (!indices || indices->buffer) && Prepare(view, state, dc))
            Push(view, dc, vertices, indices, indexType, first, count, scissor);
        ResetBindings();
    }

    void RenderContext_rhi::Replay(conduit::command_list& list, std::span<const DrawCall> draws) {
        conduit::pipeline_handle pipeline;
        conduit::bind_group_handle textures;
        conduit::buffer_handle vb, ib, instB;
        uint64_t vbo = 0, ibo = 0, instO = 0;
        conduit::index_type it = conduit::index_type::u32;
        uint32_t chunk = ~0u;
        uint32_t boundOffset = ~0u;
        bool scissored = false;
        conduit::rect lastScissor{};
        const auto sameRect = [](const conduit::rect& a, const conduit::rect& b) {
            return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
        };
        const bool counted = gpu.Caps().features.draw_indirect_count && CountedIndirect();
        const uint32_t indirectLimit = gpu.Caps().limits.max_indirect_draw_count;
        // Built-in shaders do not consume draw ID. Runtime shader packs may do so.
        const bool merge = draws.size() > 1 && !javaActive && !packActive && !PackRunning() &&
                           UseMultiDraw() && !PERLIN_ENV("PERLIN_NO_INDIRECT_MERGE") &&
                           !diagnostics::Profile().views;
        static const char* skipPipe = std::getenv("PERLIN_SKIP_PIPE");
        static const bool envMarkers = gpu::ForceGpuCull(PERLIN_ENV("PERLIN_GPU_MARKERS"));
        const bool gpuMarkers = envMarkers || diagnostics::GpuMarkers();
        const bool pipeMarks = diagnostics::Profile().views;
        const char* activeMarker = nullptr;
        const bool normalizeOffsets = NormalizeDirectOffsets();
        for (size_t i = 0; i < draws.size(); ++i) {
            const DrawCall& dc = draws[i];
            if (skipPipe && std::strcmp(gpu.PipelineName(dc.pipeline), skipPipe) == 0)
                continue;
            uint32_t drawCount = dc.indirectDraws;
            if (merge && drawCount && !dc.countBuffer && dc.indices) {
                conduit::indexed_draw_range range{dc.indirect, dc.indirectOffset, drawCount};
                while (i + 1 < draws.size()) {
                    const auto& n = draws[i + 1];
                    if ((gpuMarkers && n.debugLabel != dc.debugLabel) || n.countBuffer ||
                        n.pipeline != dc.pipeline || n.uniformChunk != dc.uniformChunk ||
                        n.uniformOffset != dc.uniformOffset || n.textures != dc.textures ||
                        n.vertices != dc.vertices || n.vertexOffset != dc.vertexOffset ||
                        n.indices != dc.indices || n.indexOffset != dc.indexOffset ||
                        n.indexType != dc.indexType || n.instances != dc.instances ||
                        n.instanceOffset != dc.instanceOffset || n.scissor != dc.scissor ||
                        (n.scissor && !sameRect(n.rect, dc.rect)) ||
                        !conduit::merge_indexed_draw_ranges(
                            range, {n.indirect, n.indirectOffset, n.indirectDraws}, indirectLimit))
                        break;
                    ++i;
                }
                drawCount = range.count;
            }
            const bool normalize =
                normalizeOffsets && dc.builtinUiOffsets && dc.indices && !drawCount && !dc.compactParticles;
            const auto direct =
                normalize
                    ? gpu::NormalizeDirectDraw(dc.vertexOffset, sizeof(UiVertex), dc.indexOffset,
                                               dc.indexType == conduit::index_type::u16 ? 2u : 4u, dc.first,
                                               dc.count, dc.instances ? dc.instanceOffset : 0,
                                               dc.instances ? sizeof(gpu::UiInstance) : 0, dc.instanceCount)
                    : gpu::DirectDrawOffsets{};
            const uint64_t vertexOffset = direct.valid ? 0 : dc.vertexOffset;
            const uint64_t indexOffset = direct.valid ? 0 : dc.indexOffset;
            const uint64_t instanceOffset = direct.valid ? 0 : dc.instanceOffset;
            if (gpuMarkers) {
                const char* label = dc.debugLabel ? dc.debugLabel : gpu.PipelineName(dc.pipeline);
                if (!activeMarker || dc.pipeline != pipeline || std::strcmp(activeMarker, label) != 0) {
                    if (activeMarker)
                        list.end_debug_label();
                    list.begin_debug_label(label);
                    activeMarker = label;
                }
            }
            bool pipelineChanged = false;
            if (dc.pipeline != pipeline) {
                if (pipeMarks)
                    features.Mark(list, gpu.PipelineName(dc.pipeline));
                list.set_pipeline(dc.pipeline);
                pipeline = dc.pipeline;
                pipelineChanged = true;
            }
            if (pipelineChanged || dc.uniformChunk != chunk || dc.uniformOffset != boundOffset) {
                const uint32_t offset = dc.uniformOffset;
                list.set_bind_group(0, gpu.UniformGroup(dc.uniformChunk),
                                    std::span<const uint32_t>(&offset, 1));
                chunk = dc.uniformChunk;
                boundOffset = offset;
            }
            if (pipelineChanged || dc.textures != textures) {
                list.set_bind_group(1, dc.textures);
                textures = dc.textures;
            }
            if (dc.vertices != vb || vertexOffset != vbo) {
                list.set_vertex_buffer(0, dc.vertices, vertexOffset);
                vb = dc.vertices;
                vbo = vertexOffset;
            }
            if (dc.instances && (dc.instances != instB || instanceOffset != instO)) {
                list.set_vertex_buffer(1, dc.instances, instanceOffset);
                instB = dc.instances;
                instO = instanceOffset;
            }
            if (dc.indices) {
                if (dc.indices != ib || indexOffset != ibo || dc.indexType != it) {
                    list.set_index_buffer(dc.indices, dc.indexType, indexOffset);
                    ib = dc.indices;
                    ibo = indexOffset;
                    it = dc.indexType;
                }
            }
            if (dc.scissor) {
                if (!scissored || !sameRect(lastScissor, dc.rect))
                    list.set_scissor(dc.rect);
                lastScissor = dc.rect;
                scissored = true;
            } else if (scissored) {
                list.set_scissor({0, 0, gpu.TargetWidth(), gpu.TargetHeight()});
                scissored = false;
            }
            if (drawCount && !uiCull.entries.empty() && dc.indirect == uiCull.output) {
                gpu::ReplayUiArguments(std::span<const UiCullEntry>(uiCull.entries), dc.indirectOffset,
                                       drawCount, [&](auto... args) { list.draw_indexed(args...); });
            } else if (drawCount && dc.countBuffer)
                list.draw_indexed_indirect_count(dc.indirect, dc.indirectOffset, dc.countBuffer,
                                                 dc.countOffset, drawCount,
                                                 sizeof(conduit::draw_indexed_indirect_command));
            else if (drawCount > 1 && counted && drawCount <= indirectLimit) {
                const gpu::RingSlice slice = gpu.Ring(sizeof(uint32_t), 4);
                if (slice.data) {
                    std::memcpy(slice.data, &drawCount, sizeof(uint32_t));
                    list.draw_indexed_indirect_count(dc.indirect, dc.indirectOffset, slice.buffer,
                                                     slice.offset, drawCount,
                                                     sizeof(conduit::draw_indexed_indirect_command));
                } else {
                    list.draw_indexed_indirect(dc.indirect, dc.indirectOffset, drawCount,
                                               sizeof(conduit::draw_indexed_indirect_command));
                }
            } else if (drawCount)
                list.draw_indexed_indirect(dc.indirect, dc.indirectOffset, drawCount,
                                           sizeof(conduit::draw_indexed_indirect_command));
            else if (dc.runCount)
                for (const TerrainRun& r : std::span(terrainRuns).subspan(dc.firstRun, dc.runCount))
                    list.draw_indexed(r.indexCount, dc.instanceCount, r.firstIndex, r.baseVertex, 0);
            else if (dc.indices)
                list.draw_indexed(dc.count, dc.instanceCount, direct.valid ? direct.firstIndex : dc.first,
                                  direct.valid ? direct.baseVertex : dc.baseVertex,
                                  direct.valid ? direct.firstInstance : 0);
            else
                list.draw(dc.count, dc.instanceCount, dc.first, 0);
        }
        if (activeMarker)
            list.end_debug_label();
        (void)chunk;
    }

    glm::mat4 RenderContext_rhi::ReverseDepth(const glm::mat4& m) {
        glm::mat4 r = m;
        for (int col = 0; col < 4; col++)
            r[col][2] = m[col][3] - m[col][2];
        return r;
    }

    conduit::compare_op RenderContext_rhi::ReverseOp(conduit::compare_op op) {
        switch (op) {
        case conduit::compare_op::less:
            return conduit::compare_op::greater;
        case conduit::compare_op::less_equal:
            return conduit::compare_op::greater_equal;
        case conduit::compare_op::greater:
            return conduit::compare_op::less;
        case conduit::compare_op::greater_equal:
            return conduit::compare_op::less_equal;
        default:
            return op;
        }
    }

    bool RenderContext_rhi::StageReversed(const Stage& stage) {
        for (View v : stage.views)
            if (v == View::ShadowBuild || v == View::ShadowGlass || v == View::ShadowEntity)
                return false;
        return true;
    }

    void RenderContext_rhi::ConvertDepth(const float in[16], float out[16]) const {
        const glm::mat4 r = ReverseDepth(glm::make_mat4(in));
        std::memcpy(out, glm::value_ptr(r), sizeof(float) * 16);
    }

    void RenderContext_rhi::PlanViews(const FrameParams& params) {
        terrainRuns.clear();
        for (ViewData& v : views) {
            v.draws.clear();
            v.x = v.y = 0;
            v.w = static_cast<uint32_t>(width);
            v.h = static_cast<uint32_t>(height);
            v.view = glm::mat4(1.0f);
            v.proj = glm::mat4(1.0f);
            v.reversedZ = true;
            v.colorFormat = gpu.TargetFormat();
            v.depthFormat = conduit::format::d32_float;
        }
        for (View v : {View::ShadowBuild, View::ShadowGlass, View::ShadowEntity})
            views[static_cast<size_t>(v)].reversedZ = false;
        const glm::mat4 worldProj =
            ReverseDepth(params.hasRelativeViewProjection
                             ? glm::make_mat4(params.relativeViewProjection)
                             : gpu::ClipFromCamera(params.viewProjection, params.cameraPosition));
        for (View v : {View::World, View::WorldLate, View::Entity, View::Late}) {
            views[static_cast<size_t>(v)].proj = worldProj;
        }
        views[static_cast<size_t>(View::Hand)].proj = ReverseDepth(glm::make_mat4(params.handProjection));
        const glm::mat4 ortho = ReverseDepth(glm::orthoRH_ZO(
            0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, -1000.0f, 1000.0f));
        for (View v : {View::HudDoll, View::Debug, View::Gui, View::GuiOver, View::Doll, View::Top,
                       View::TopOver, View::ExportUi})
            views[static_cast<size_t>(v)].proj = ortho;
    }

    void RenderContext_rhi::SetFrameUniforms(const FrameParams& params) {
        uni.Set("u_fogColor", params.fogColor, 4);
        const float env[4] = {params.environmentalFogStart, params.environmentalFogEnd,
                              params.renderDistanceFogStart, params.renderDistanceFogEnd};
        uni.Set("u_fogEnv", env, 4);
        const auto invFog = [](float start, float end) {
            const float span = end - start;
            return span >= 0.00001f && std::isfinite(span) ? 1.0f / span : 0.0f;
        };
        const float fogSky[4] = {params.skyFogEnd, params.cloudFogEnd, invFog(env[0], env[1]),
                                 invFog(env[2], env[3])};
        uni.Set("u_fogSky", fogSky, 4);
        const auto tile = static_cast<unsigned>(std::max(1, tileSize));
        // Only power-of-two mip grids are nested. Zero is the conservative
        // fallback for NPOT tiles or older render/shader combinations.
        const float texInfo[4] = {1.0f / static_cast<float>(tile), params.rgss ? 1.0f : 0.0f,
                                  std::has_single_bit(tile) ? static_cast<float>(std::bit_width(tile)) : 0.0f,
                                  std::has_single_bit(tile) ? static_cast<float>(tile) : 0.0f};
        uni.Set("u_textureInfo", texInfo, 4);
        const float sunY = std::cos(params.sky.sunAngle);
        const float sun[4] = {-std::sin(params.sky.sunAngle), sunY, 0.0f,
                              std::clamp((sunY + 0.1f) / 0.35f, 0.0f, 1.0f)};
        uni.Set("u_sunDir", sun, 4);
        const float time[4] = {params.timeSeconds, params.sky.rainBrightness, params.sky.starBrightness,
                               0.0f};
        uni.Set("u_time", time, 4);
        const float skyParams[4] = {params.cloud.height, std::floor(static_cast<float>(params.sky.moonPhase)),
                                    params.sky.enabled ? 1.0f : 0.0f,
                                    static_cast<float>(params.cameraMedium)};
        uni.Set("u_skyParams", skyParams, 4);
        const float held[4] = {params.heldLight, 0.0f, 0.0f, 0.0f};
        uni.Set("u_heldLight", held, 4);
        const int dynCount = params.dynMode ? std::clamp(params.dynCount, 0, 8) : 0;
        const float camera[4] = {
            params.cameraPosition[0], params.cameraPosition[1], params.cameraPosition[2],
            gpu::DynamicLightRadiusSquared(params.dynLights, dynCount, params.dynColors)};
        uni.Set("u_camera", camera, 4);
        uni.Vec4("u_cameraRest", params.cameraRest[0], params.cameraRest[1], params.cameraRest[2], 0.0f);
        // A half on top of the count says that the lights have colours. Everything else cuts it off.
        const float colored = dynCount && params.dynColored ? 0.5f : 0.0f;
        const float dyn[4] = {static_cast<float>(params.dynMode), static_cast<float>(dynCount) + colored,
                              params.waterSurfaceAbove,
                              gpu::DynamicLightUpperBytes(params.dynLights, dynCount)};
        uni.Set("u_dynParams", dyn, 4);
        uni.Set("u_dynLights", &params.dynLights[0][0], 32);
        uni.Set("u_dynColors", &params.dynColors[0][0], 32);
        // Respect the engine's cloud toggle in the shader sky and reflections.
        float packSettings[32];
        std::copy_n(params.packSettings, 32, packSettings);
        if (!params.cloud.enabled)
            packSettings[9] = 0.0f;
        uni.Set("u_packSettings", packSettings, 32);
        uni.Set("u_packEffects", &params.packSettings[32], 4);
        {
            const auto smooth = [](float e0, float e1, float x) {
                const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            };
            const auto mixf = [](float a, float b, float t) {
                return a + (b - a) * t;
            };
            const float h = sunY;
            const float sSun = params.packSettings[3], sAmbient = params.packSettings[4],
                        sNight = params.packSettings[27];
            const float rain = std::clamp((1.0f - params.sky.rainBrightness) * 2.0f, 0.0f, 1.0f);
            float mainLight[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            if (h >= 0.0f) {
                const float airmass = 1.0f / (std::max(h, 0.0f) + 0.075f);
                const float k = 1.95f * smooth(-0.04f, 0.10f, h) * sSun;
                const float ext[3] = {0.19f, 0.46f, 1.05f};
                const float warm[3] = {1.0f, 0.97f, 0.91f};
                for (int i = 0; i < 3; i++)
                    mainLight[i] = std::exp(-ext[i] * airmass * 0.17f) * k * warm[i];
            } else {
                const float moon[3] = {0.42f, 0.55f, 0.95f};
                const float k = 0.80f * smooth(-0.02f, 0.12f, -h) * sSun * sNight;
                for (int i = 0; i < 3; i++)
                    mainLight[i] = moon[i] * k;
            }
            for (int i = 0; i < 3; i++)
                mainLight[i] *= mixf(1.0f, 0.18f, rain);
            if (softwareRayTracing && h >= 0.0f) {
                const float k = 2.45f * smooth(-0.04f, 0.10f, h) * sSun * mixf(1.0f, 0.18f, rain);
                const float warm = smooth(0.02f, 0.55f, h);
                mainLight[0] = k;
                mainLight[1] = k * mixf(0.68f, 0.95f, warm);
                mainLight[2] = k * mixf(0.38f, 0.86f, warm);
            }
            uni.Set("u_lightMain", mainLight, 4);
            const float day = smooth(-0.18f, 0.12f, h);
            const float twilight = smooth(-0.24f, 0.0f, h) * (1.0f - smooth(0.02f, 0.40f, h));
            const float noon[3] = {0.50f * 1.45f, 0.61f * 1.45f, 0.80f * 1.45f};
            const float dusk[3] = {0.66f * 0.72f, 0.48f * 0.72f, 0.58f * 0.72f};
            const float night[3] = {0.135f * sNight, 0.170f * sNight, 0.265f * sNight};
            float sky[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int i = 0; i < 3; i++)
                sky[i] = mixf(mixf(night[i], noon[i], day), dusk[i], twilight * 0.75f);
            const float luma = sky[0] * 0.2126f + sky[1] * 0.7152f + sky[2] * 0.0722f;
            const float grey[3] = {luma * 0.88f * 0.8f, luma * 0.92f * 0.8f, luma * 1.0f * 0.8f};
            for (int i = 0; i < 3; i++)
                sky[i] = mixf(sky[i], grey[i], rain) * sAmbient;
            if (softwareRayTracing) {
                const float neutral[3] = {0.62f, 0.70f, 0.83f};
                for (int i = 0; i < 3; ++i)
                    sky[i] = mixf(night[i], neutral[i], day) * sAmbient * mixf(1.0f, 0.65f, rain);
            }
            uni.Set("u_lightSky", sky, 4);
        }
        const float tiles[4] = {params.waterTile, params.lavaTile, params.waterFlowTile, params.lavaFlowTile};
        uni.Set("u_tiles", tiles, 4);
        uni.Vec4("u_chunk", 1.0f, 0.0f, 0.0f, 0.0f);
        if (javaActive)
            FeedJavaUniforms(params);
    }

}
