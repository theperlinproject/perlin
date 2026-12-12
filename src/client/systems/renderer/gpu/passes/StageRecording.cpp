#include "client/systems/renderer/gpu/passes/PostTargets.hpp"
#include "client/systems/renderer/gpu/DepthClearPolicy.hpp"
#include "client/systems/renderer/gpu/DrawPartition.hpp"
#include "client/systems/renderer/gpu/PassFusionSearch.hpp"
#include "client/systems/renderer/gpu/FrameGenQuality.hpp"
#include "client/systems/renderer/gpu/RenderContext_rhi.hpp"
#include "client/systems/renderer/gpu/PostEffects.hpp"
#include "client/systems/renderer/gpu/MenuBlurKernel.hpp"
#include "client/systems/renderer/gpu/SubmissionPlanning.hpp"

#include "client/systems/resources/ShaderPack.hpp"
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include "util/Log.hpp"

namespace perlin {
    using namespace post;
    void RenderContext_rhi::ReadyForSampling(conduit::command_list& list, const Target& target) {
        Stage stage;
        stage.target = target;
        static thread_local std::vector<gpu::Gpu::TextureTransition> transitions;
        CollectStageTransitions(stage, transitions);
        gpu.TransitionBatch(list, transitions);
    }

    void RenderContext_rhi::CollectStageTransitions(const Stage& stage,
                                                    std::vector<gpu::Gpu::TextureTransition>& transitions) {
        const auto& target = stage.target;
        transitions.clear();
        const auto ready = [&](conduit::texture_handle t) {
            if (!t || t == target.color || t == target.color1 || t == target.color2 || t == target.depth)
                return;
            const auto state = gpu.StateOf(t);
            if (state != conduit::state::undefined && state != conduit::state::shader_read)
                transitions.push_back({t, conduit::state::shader_read});
        };
        for (conduit::texture_handle t : postTextures)
            ready(t);
        for (const ShadowMap& m : shadow.maps) {
            ready(m.color);
            ready(m.tint);
        }
        ready(shadow.entityColor);
        transitions.push_back({target.color, conduit::state::color_target});
        transitions.push_back({target.color1, conduit::state::color_target});
        transitions.push_back({target.color2, conduit::state::color_target});
        transitions.push_back({target.depth, conduit::state::depth_write, stage.reuseDepth});
    }

    conduit::rendering_desc RenderContext_rhi::StageDesc(const Stage& stage) {
        const Target& target = stage.target;
        conduit::rendering_desc rd;
        rd.color_count = target.color2 ? 3 : target.color1 ? 2 : 1;
        rd.colors[0].texture = target.color;
        const conduit::load_op keep = stage.overwrite ? conduit::load_op::dont_care : conduit::load_op::load;
        // A requested clear must initialize the whole attachment, even if a
        // terrain or sky draw is missing, clipped or still compiling. A reused
        // swapchain image or offscreen target may contain an older frame.
        rd.colors[0].load = stage.clearColor ? conduit::load_op::clear : keep;
        rd.colors[0].store = conduit::store_op::store;
        rd.colors[0].clear = {stage.clear[0], stage.clear[1], stage.clear[2], stage.clear[3]};
        if (target.color1) {
            rd.colors[1].texture = target.color1;
            rd.colors[1].load = stage.clearColor ? conduit::load_op::clear : keep;
            rd.colors[1].store = conduit::store_op::store;
            rd.colors[1].clear = {0.0f, 0.0f, 0.0f, 1.0f};
        }
        if (target.color2) {
            rd.colors[2].texture = target.color2;
            rd.colors[2].load = stage.clearColor ? conduit::load_op::clear : keep;
            rd.colors[2].store = conduit::store_op::store;
            rd.colors[2].clear = {0.0f, 0.0f, 0.0f, 1.0f};
        }
        if (target.depth) {
            rd.depth.texture = target.depth;
            rd.depth.load = stage.clearDepth ? conduit::load_op::clear : conduit::load_op::load;
            rd.depth.store = stage.discardDepth ? conduit::store_op::dont_care : conduit::store_op::store;
            rd.depth.clear_depth = gpu::DepthClearValue(StageReversed(stage));
        }
        rd.name = "pass";
        return rd;
    }

    void RenderContext_rhi::FuseStages(std::vector<Stage>& passes) {
        const auto eligible = [&](const Stage& s) {
            if (s.kind != Stage::Kind::Pass || s.views.empty() || s.reuseDepth)
                return false;
            // Never move draws across HUD capture, mod hooks, copies or occlusion.
            if (std::ranges::any_of(s.views, [](View v) {
                    return v == View::Hand || v == View::Gui;
                }))
                return false;
            return s.clearColor || s.clearDepth || std::ranges::any_of(s.views, [&](View v) {
                       return !views[static_cast<size_t>(v)].draws.empty();
                   });
        };
        size_t out = 0;
        for (size_t i = 0; i < passes.size(); ++i) {
            auto& next = passes[i];
            // A pass which RunStage would skip is not a real attachment or
            // synchronization boundary. Preserve HUD hooks and depth markers.
            const auto sameTarget = [](const Stage& a, const Stage& b) {
                return a.target.w == b.target.w && a.target.h == b.target.h &&
                       a.target.color == b.target.color && a.target.color1 == b.target.color1 &&
                       a.target.color2 == b.target.color2 && a.target.depth == b.target.depth &&
                       a.target.colorFormat == b.target.colorFormat && a.toScreen == b.toScreen &&
                       a.useScreenDepth == b.useScreenDepth;
            };
            if (out && eligible(passes[out - 1])) {
                const Stage& previous = passes[out - 1];
                const auto skippable = [&](const Stage& s) {
                    return s.kind == Stage::Kind::Pass && !s.clearColor && !s.clearDepth && !s.reuseDepth &&
                           !s.discardDepth && !s.overwrite && !s.views.empty() && sameTarget(previous, s) &&
                           std::ranges::all_of(s.views, [&](View v) {
                               return v != View::Hand && v != View::Gui &&
                                      views[static_cast<size_t>(v)].draws.empty();
                           });
                };
                const auto compatible = [&](const Stage& s) {
                    return eligible(s) && sameTarget(previous, s) &&
                           conduit::can_fuse_render_passes(StageDesc(previous), StageDesc(s));
                };
                const size_t following =
                    gpu::FindFusionAfterEmpty(std::span<const Stage>(passes), i, skippable, compatible);
                if (following != i) {
                    i = following - 1;
                    continue;
                }
            }
            if (out && eligible(passes[out - 1]) && eligible(next)) {
                auto& first = passes[out - 1];
                if (first.target.w == next.target.w && first.target.h == next.target.h &&
                    first.toScreen == next.toScreen && first.useScreenDepth == next.useScreenDepth &&
                    conduit::can_fuse_render_passes(StageDesc(first), StageDesc(next))) {
                    first.views.insert(first.views.end(), next.views.begin(), next.views.end());
                    first.discardDepth = next.discardDepth;
                    continue;
                }
            }
            if (out != i)
                passes[out] = std::move(next);
            ++out;
        }
        passes.resize(out);
    }

    void RenderContext_rhi::RunStage(conduit::command_list& list, const Stage& stage) {
        if (stage.kind == Stage::Kind::Copy) {
            if (!stage.copySrc || !stage.copyDst)
                return;
            gpu.Transition(list, stage.copySrc, conduit::state::copy_src);
            gpu.Transition(list, stage.copyDst, conduit::state::copy_dst);
            conduit::texture_copy c;
            c.width = stage.copyW;
            c.height = stage.copyH;
            list.copy_texture(stage.copyDst, stage.copySrc, std::span<const conduit::texture_copy>(&c, 1));
            gpu.Transition(list, stage.copyDst, conduit::state::shader_read);
            return;
        }
        size_t draws = 0;
        for (View v : stage.views)
            draws += views[static_cast<size_t>(v)].draws.size();
        if (!draws && !stage.clearColor && !stage.clearDepth)
            return;
        if (PERLIN_ENV("PERLIN_JAVA_DBG") && stage.toScreen) {
            static int s = 0;
            if (s++ % 60 == 0)
                std::fprintf(stderr, "[javadbg] screen stage draws=%zu\n", draws);
        }
        static thread_local std::vector<gpu::Gpu::TextureTransition> transitions;
        CollectStageTransitions(stage, transitions);
        gpu.TransitionBatch(list, transitions);
        RecordStageDraws(list, stage);
    }

    void RenderContext_rhi::RecordStageDraws(conduit::command_list& list, const Stage& stage) {
        const auto rd = StageDesc(stage);
        list.begin_rendering(rd);
        static const bool viewMarks = diagnostics::Profile().views;
        bool first = true;
        for (View v : stage.views) {
            ViewData& vd = views[static_cast<size_t>(v)];
            if (vd.draws.empty())
                continue;
            if (viewMarks && !first)
                features.Mark(list, ViewName(v));
            first = false;
            list.set_viewport({static_cast<float>(vd.x), static_cast<float>(vd.y), static_cast<float>(vd.w),
                               static_cast<float>(vd.h), 0.0f, 1.0f});
            list.set_scissor({static_cast<int32_t>(vd.x), static_cast<int32_t>(vd.y), vd.w, vd.h});
            Replay(list, vd.draws);
        }
        list.end_rendering();
    }

    bool RenderContext_rhi::RecordParallelDraws(const Stage& stage, conduit::command_list*& list,
                                                std::vector<conduit::command_list*>& ordered) {
        // DX12 tracks legacy texture states in the device. Do not let worker
        // lists record barriers or resolves; only immutable draw work belongs
        // here. Multiple lists form one ordered graphics submission.
        if (gpu.Api() != conduit::api::d3d12 || !gpu.Settings().parallelSceneRecording ||
            stage.kind != Stage::Kind::Pass || diagnostics::Profile().views || PackRunning() || javaActive ||
            packActive || CountedIndirect() || gpu.Dev().stats().pipelines_pending || stage.views.empty() ||
            PERLIN_ENV("PERLIN_SKIP_PIPE"))
            return false;
        size_t total = 0;
        for (View v : stage.views)
            total += views[static_cast<size_t>(v)].draws.size();
        std::array<gpu::DrawRange, 4> ranges{};
        const size_t count = gpu::PartitionDraws(total, ranges);
        if (!count)
            return false;
        // Avoid all HUD hooks and per-draw scissor transitions, whose state
        // across range boundaries would require additional replay metadata.
        if (std::ranges::any_of(stage.views, [&](View v) {
                return v == View::Hand || v == View::Gui ||
                       std::ranges::any_of(views[static_cast<size_t>(v)].draws, [](const DrawCall& d) {
                           return d.scissor;
                       });
            }))
            return false;
        const auto rd = StageDesc(stage);
        for (uint32_t i = 0; i < rd.color_count; ++i)
            if (rd.colors[i].resolve)
                return false;
        auto* continuation = gpu.Dev().acquire_command_list(conduit::queue_type::graphics);
        if (!continuation)
            return false;
        struct Task {
            RenderContext_rhi* self;
            const Stage* stage;
            conduit::rendering_desc pass;
            gpu::DrawRange range;
        };
        const auto record = [](conduit::command_list& cmd, void* ptr) noexcept {
            const auto& t = *static_cast<const Task*>(ptr);
            cmd.begin_rendering(t.pass);
            size_t base = 0;
            for (View v : t.stage->views) {
                const auto& vd = t.self->views[static_cast<size_t>(v)];
                const size_t end = base + vd.draws.size();
                const size_t lo = std::max(base, t.range.first), hi = std::min(end, t.range.end);
                if (lo < hi) {
                    cmd.set_viewport({static_cast<float>(vd.x), static_cast<float>(vd.y),
                                      static_cast<float>(vd.w), static_cast<float>(vd.h), 0.0f, 1.0f});
                    cmd.set_scissor({static_cast<int32_t>(vd.x), static_cast<int32_t>(vd.y), vd.w, vd.h});
                    t.self->Replay(cmd, std::span<const DrawCall>(vd.draws).subspan(lo - base, hi - lo));
                }
                base = end;
            }
            cmd.end_rendering();
        };
        std::array<Task, 4> tasks{};
        std::array<conduit::recording_job, 4> jobs{};
        for (size_t i = 0; i < count; ++i) {
            tasks[i] = {this, &stage, rd, ranges[i]};
            auto& pass = tasks[i].pass;
            // Clear exactly once. Intermediate lists preserve every attachment.
            for (uint32_t c = 0; c < pass.color_count; ++c) {
                if (i)
                    pass.colors[c].load = conduit::load_op::load;
                if (i + 1 < count)
                    pass.colors[c].store = conduit::store_op::store;
            }
            if (i)
                pass.depth.load = conduit::load_op::load;
            if (i + 1 < count)
                pass.depth.store = conduit::store_op::store;
            jobs[i] = {record, &tasks[i]};
        }
        const auto lists = gpu.RecordGraphicsJobs(std::span(jobs).first(count));
        // No shared texture state was changed by workers, so an allocation
        // failure simply uses the original serial pass, including its clear.
        if (lists.size() != count || std::ranges::any_of(lists, [](auto* p) {
                return !p;
            }))
            return false;
        static thread_local std::vector<gpu::Gpu::TextureTransition> transitions;
        CollectStageTransitions(stage, transitions);
        gpu.TransitionBatch(*list, transitions);
        ordered.push_back(list);
        ordered.insert(ordered.end(), lists.begin(), lists.end());
        list = continuation;
        ++parallelDrawPasses;
        parallelDrawCommands += total;
        return true;
    }

    bool RenderContext_rhi::RecordParallelStages(std::span<const Stage> passes, conduit::command_list*& list,
                                                 std::vector<conduit::command_list*>& ordered) {
        // Keep the graphics queue order unchanged. Only CPU recording is
        // concurrent. Never record mod hooks, occlusion, capture or shader-pack
        // callbacks on workers, and never let workers allocate uniform slices.
        if (gpu.Api() != conduit::api::vulkan || !gpu.Settings().parallelSceneRecording ||
            passes.size() < 2 || passes.size() > 16 || diagnostics::Profile().views || PackRunning() ||
            CountedIndirect() || gpu.Dev().stats().pipelines_pending)
            return false;
        struct PlannedPass {
            const Stage* stage = nullptr;
            std::vector<conduit::texture_barrier> barriers;
            size_t first = 0, end = 0;
        };
        static thread_local std::array<PlannedPass, 16> plan;
        size_t count = 0, draws = 0;
        for (const auto& pass : passes) {
            if (pass.kind != Stage::Kind::Pass || std::ranges::any_of(pass.views, [](View v) {
                    return v == View::Hand || v == View::Gui;
                }))
                return false;
            size_t n = 0;
            for (View v : pass.views)
                n += views[static_cast<size_t>(v)].draws.size();
            if (!n && !pass.clearColor && !pass.clearDepth)
                continue;
            auto& work = plan[count++];
            work.stage = &pass;
            work.first = draws;
            draws += std::max<size_t>(1, n);
            work.end = draws;
        }
        // Driver/list setup overhead outweighs parallel recording for tiny scenes.
        if (count < 2 || draws < 512)
            return false;
        auto* continuation = gpu.Dev().acquire_command_list(conduit::queue_type::graphics);
        if (!continuation)
            return false;
        // Timestamp the entire ordered parallel batch on its preceding list.
        // Do not write queries concurrently from the recording workers.
        features.Mark(*list, "parallel_scene");
        // Plan the texture state machine in original pass order on the render
        // thread, before any worker starts. Recording failure can replay these
        // same barrier lists serially without rolling the state machine back.
        static thread_local std::vector<gpu::Gpu::TextureTransition> transitions;
        for (size_t i = 0; i < count; ++i) {
            CollectStageTransitions(*plan[i].stage, transitions);
            gpu.PlanTransitions(transitions, plan[i].barriers);
        }
        struct Task {
            RenderContext_rhi* self;
            std::span<const PlannedPass> passes;
        };
        const auto record = [](conduit::command_list& cmd, void* ptr) noexcept {
            auto& task = *static_cast<Task*>(ptr);
            for (const auto& pass : task.passes) {
                cmd.barrier(pass.barriers, {});
                task.self->RecordStageDraws(cmd, *pass.stage);
            }
        };
        std::array<gpu::submission::WorkRange, 4> ranges{};
        std::array<Task, 4> tasks{};
        std::array<conduit::recording_job, 4> jobs{};
        const auto work = std::span<const PlannedPass>(plan).first(count);
        // Aim for at least 256 queued draws per recording list; the work
        // partitioner still preserves entire passes and their queue order.
        const size_t budget = std::clamp<size_t>(draws / 256, 2, ranges.size());
        const size_t jobsCount = gpu::submission::PartitionGroups(work, std::span(ranges).first(budget));
        for (size_t i = 0; i < jobsCount; ++i) {
            tasks[i] = {this, work.subspan(ranges[i].first, ranges[i].end - ranges[i].first)};
            jobs[i] = {record, &tasks[i]};
        }
        const auto lists = gpu.RecordGraphicsJobs(std::span(jobs).first(jobsCount));
        if (lists.size() != jobsCount || std::ranges::any_of(lists, [](auto* cmd) {
                return !cmd;
            })) {
            Task task{this, work};
            record(*list, &task);
            return true;
        }
        ordered.push_back(list);
        ordered.insert(ordered.end(), lists.begin(), lists.end());
        list = continuation;
        return true;
    }

}
