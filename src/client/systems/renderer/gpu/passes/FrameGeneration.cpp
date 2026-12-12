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
    void RenderContext_rhi::DestroyFrameGenTargets() {
        for (conduit::texture_handle* t :
             {&fgen.final, &fgen.hudless, &fgen.depth, &fgen.previousColor, &fgen.previousDepth, &fgen.flow})
            if (*t) {
                gpu.DestroyTexture(*t);
                *t = {};
            }
        fgen.depthSource = {};
        fgen.w = fgen.h = fgen.depthW = fgen.depthH = 0;
        fgen.pendingDepthW = fgen.pendingDepthH = fgen.stableDepthAttempts = 0;
        fgen.valid = fgen.historyValid = false;
        fgen.captureTime = 0.0;
        fgen.flowW = fgen.flowH = 0;
        fgen.flowReady = false;
    }

    bool RenderContext_rhi::EnsureFrameGenTargets(uint32_t w, uint32_t h, conduit::format format) {
        if (!w || !h)
            return false;
        const uint32_t dw = plan.active && post.worldDepth ? post.worldW : w;
        const uint32_t dh = plan.active && post.worldDepth ? post.worldH : h;
        if (fgen.final && fgen.w == w && fgen.h == h && fgen.format == format) {
            if (fgen.depthW == dw && fgen.depthH == dh) {
                fgen.stableDepthAttempts = 0;
                return true;
            }
            // Dynamic resolution may change on successive frames. Wait for a
            // stable source extent instead of repeatedly stalling the GPU.
            if (fgen.pendingDepthW != dw || fgen.pendingDepthH != dh) {
                fgen.pendingDepthW = dw;
                fgen.pendingDepthH = dh;
                fgen.stableDepthAttempts = 0;
            }
            fgen.historyValid = false;
            fgen.captureTime = 0.0;
            if (++fgen.stableDepthAttempts < 4)
                return false;
        }
        if (fgen.final)
            if (gpu.Api() != conduit::api::webgpu)
                gpu.Dev().wait_idle();
        DestroyFrameGenTargets();
        const conduit::texture_usage colorUsage =
            conduit::texture_usage::sampled | conduit::texture_usage::copy_dst;
        fgen.final = MakeTarget(gpu, w, h, format, colorUsage, "framegen final");
        fgen.hudless = MakeTarget(gpu, w, h, format, colorUsage, "framegen hudless");
        fgen.previousColor = MakeTarget(gpu, w, h, format, colorUsage, "framegen previous color");
        const auto depthUsage = conduit::texture_usage::depth_target | conduit::texture_usage::sampled |
                                conduit::texture_usage::copy_dst;
        fgen.depth = MakeTarget(gpu, dw, dh, kPostDepth, depthUsage, "framegen depth");
        fgen.previousDepth = MakeTarget(gpu, dw, dh, kPostDepth, depthUsage, "framegen previous depth");
        fgen.depthW = dw;
        fgen.depthH = dh;
        fgen.w = w;
        fgen.h = h;
        fgen.format = format;
        // A small portable RGBA8 motion target avoids float-target requirements
        // and bandwidth costs on integrated/mobile graphics.
        const bool shared = gpu.Caps().features.unified_memory ||
                            gpu.Caps().adapter.type == conduit::adapter_type::integrated;
        fgen.flowTile = gpu::FrameGenFlowTile(w, h, shared);
        fgen.flowW = (w - 1) / fgen.flowTile + 1;
        fgen.flowH = (h - 1) / fgen.flowTile + 1;
        const auto support = gpu.Caps().format_support(conduit::format::rgba8_unorm);
        if (ProgramIndex(Program::FrameGenMotion) >= 0 &&
            conduit::has(support, conduit::format_use::sampled) &&
            conduit::has(support, conduit::format_use::color_target))
            fgen.flow = MakeTarget(gpu, fgen.flowW, fgen.flowH, conduit::format::rgba8_unorm,
                                   conduit::texture_usage::sampled | conduit::texture_usage::color_target,
                                   "framegen motion field");
        if (!fgen.final || !fgen.hudless || !fgen.depth || !fgen.previousColor || !fgen.previousDepth) {
            Log("render", "could not create the frame generation targets; frame generation off");
            DestroyFrameGenTargets();
            fgenBlocked = true;
            return false;
        }
        return true;
    }

    namespace {
        glm::dmat4 CameraDelta(const glm::dmat4& prevRelative, const glm::dmat4& relative,
                               const glm::dvec3& prevEye, const glm::dvec3& eye) {
            return relative * glm::translate(glm::dmat4(1.0), prevEye - eye) * glm::inverse(prevRelative);
        }
        glm::dquat DeltaRotation(const glm::dmat4& delta) {
            glm::dquat q = glm::normalize(glm::quat_cast(glm::dmat3(delta)));
            return q.w < 0.0 ? -q : q;
        }
        double ProjectionChange(const glm::dmat4& prev, const glm::dmat4& cur) {
            double change = 0.0;
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r) {
                    if (!std::isfinite(cur[c][r]) || !std::isfinite(prev[c][r]))
                        return 1.0;
                    change = std::max(change,
                                      std::abs(cur[c][r] - prev[c][r]) / std::max(1.0, std::abs(prev[c][r])));
                }
            return change;
        }
    }

    bool RenderContext_rhi::FrameGenWanted(conduit::texture_handle image) const {
        // Capture history independently of the current presentation budget.
        // Java packs use their converted engine depth and stricter color checks.
        if (!frame.frameGenRequested || !CanGenerateFrames() || !image || !cam.haveCur || !cam.havePrev ||
            !cam.relativeValid || !cam.prevRelativeValid || cam.teleported ||
            cam.firstPerson != cam.prevFirstPerson || frame.cameraMedium != 0 || frame.menuBlur > 0.0f ||
            frame.portalOverlay > 0.0f || frame.modPost.enabled)
            return false;
        const glm::dmat4 delta = CameraDelta(cam.prevRelativeView, cam.relativeView, cam.prevEye, cam.eye);
        const glm::dquat q = DeltaRotation(delta);
        const double angle = 2.0 * std::acos(std::clamp(q.w, 0.0, 1.0));
        const double blocks = glm::length(glm::dvec3(delta[3]));
        const double projection = ProjectionChange(cam.prevProj, cam.proj);
        if (!gpu::FrameGenMotionContinuous(angle, blocks, projection))
            return false;
        // Capture consecutive frames even with a stationary camera: animated
        // blocks and other scene changes need temporal history as well.
        const conduit::texture_desc* d = const_cast<gpu::Gpu&>(gpu).Dev().get_desc(image);
        if (!d)
            return false;
        const bool copyable = conduit::has(d->usage, conduit::texture_usage::copy_src) ||
                              const_cast<gpu::Gpu&>(gpu).Api() == conduit::api::d3d12;
        if (!copyable && !fgenBlocked) {
            fgenBlocked = true;
            Log("render", "frame generation needs a swapchain that can be copied from; it stays off here");
        }
        return copyable;
    }

    void RenderContext_rhi::CaptureHudless(conduit::command_list& list, const Target& screen) {
        const auto copy = [&](conduit::texture_handle src, conduit::texture_handle dst, uint32_t w,
                              uint32_t h) {
            gpu.Transition(list, src, conduit::state::copy_src);
            gpu.Transition(list, dst, conduit::state::copy_dst);
            conduit::texture_copy c;
            c.width = w;
            c.height = h;
            list.copy_texture(dst, src, std::span<const conduit::texture_copy>(&c, 1));
            gpu.Transition(list, dst, conduit::state::shader_read);
        };
        const bool packScene = PackRunning() || javaActive;
        const bool blurred = frame.motionBlur > 0.001f;
        fgen.historyValid = gpu::FrameGenConsecutive(fgen.captureTime, cam.prevTime, cam.time) &&
                            fgen.packScene == packScene && fgen.blurred == blurred;
        fgen.packScene = packScene;
        fgen.blurred = blurred;
        fgen.interval = cam.time - cam.prevTime;
        fgen.flowReady = false;
        // Ping-pong textures instead of copying the previous frame again.
        std::swap(fgen.hudless, fgen.previousColor);
        std::swap(fgen.depth, fgen.previousDepth);
        fgen.previousJitter[0] = fgen.jitterUv[0];
        fgen.previousJitter[1] = fgen.jitterUv[1];
        fgen.captureTime = 0.0;
        copy(screen.color, fgen.hudless, fgen.w, fgen.h);
        fgen.jitterUv[0] = fgen.jitterUv[1] = 0.0f;
        fgen.depthSource = {};
        if (plan.active && post.worldDepth && post.worldW == fgen.depthW && post.worldH == fgen.depthH) {
            copy(post.worldDepth, fgen.depth, fgen.depthW, fgen.depthH);
            fgen.depthSource = fgen.depth;
            if (plan.temporal) {
                fgen.jitterUv[0] = plan.jitterUv[0];
                fgen.jitterUv[1] = plan.jitterUv[1];
            }
        } else if (!plan.active && screen.depth && screenDepthW == fgen.depthW &&
                   screenDepthH == fgen.depthH) {
            copy(screen.depth, fgen.depth, fgen.depthW, fgen.depthH);
            fgen.depthSource = fgen.depth;
        }
        if (!fgen.depthSource)
            fgen.historyValid = false;
    }

    void RenderContext_rhi::CaptureFinal(conduit::command_list& list, const Target& screen) {
        if (!fgen.depthSource)
            return;
        // The HUD-less/depth pair is still useful when the budget skips a
        // synthetic present; avoid the extra final-image copy on those frames.
        if (frame.frameGen > 1) {
            gpu.Transition(list, screen.color, conduit::state::copy_src);
            gpu.Transition(list, fgen.final, conduit::state::copy_dst);
            conduit::texture_copy c;
            c.width = fgen.w;
            c.height = fgen.h;
            list.copy_texture(fgen.final, screen.color, std::span<const conduit::texture_copy>(&c, 1));
            gpu.Transition(list, fgen.final, conduit::state::shader_read);
        }
        fgen.delta = CameraDelta(cam.prevRelativeView, cam.relativeView, cam.prevEye, cam.eye);
        fgen.proj = cam.proj;
        fgen.prevToCur = cam.proj * fgen.delta * glm::inverse(cam.prevProj);
        fgen.captureTime = cam.time;
        fgen.cameraMoving = gpu::FrameGenMotionUsable(
            2.0 * std::acos(std::clamp(DeltaRotation(fgen.delta).w, 0.0, 1.0)),
            glm::length(glm::dvec3(fgen.delta[3])), ProjectionChange(cam.prevProj, cam.proj));
        fgen.valid = frame.frameGen > 1 && (fgen.cameraMoving || fgen.historyValid) &&
                     (!fgen.packScene || fgen.historyValid);
    }

    namespace {
        glm::dmat4 ExtrapolateDelta(const glm::dmat4& delta, double t) {
            const glm::dquat q = DeltaRotation(delta);
            const glm::dquat part = glm::slerp(glm::dquat(1.0, 0.0, 0.0, 0.0), q, t);
            glm::dmat4 step(glm::mat3_cast(part));
            step[3] = glm::dvec4(glm::dvec3(delta[3]) * t, 1.0);
            return step;
        }

        void DepthPlanes(const glm::dmat4& reversedProj, float& nearOut, float& farOut) {
            const glm::dmat4 inv = glm::inverse(reversedProj);
            const glm::dvec4 n = inv * glm::dvec4(0.0, 0.0, 1.0, 1.0);
            const glm::dvec4 f = inv * glm::dvec4(0.0, 0.0, 0.0, 1.0);
            double nearZ = std::fabs(n.w) > 1e-12 ? std::fabs(n.z / n.w) : 0.05;
            double farZ = std::fabs(f.w) > 1e-12 ? std::fabs(f.z / f.w) : 1.0e5;
            if (!std::isfinite(nearZ) || nearZ <= 0.0)
                nearZ = 0.05;
            if (!std::isfinite(farZ) || farZ <= nearZ)
                farZ = 1.0e5;
            nearOut = static_cast<float>(nearZ);
            farOut = static_cast<float>(std::min(farZ, 1.0e5));
        }
    }

    bool RenderContext_rhi::GeneratedFrameSlotReady() {
        if (!initialized || frameOpen || !fgen.valid)
            return false;
#if defined(__EMSCRIPTEN__)
        if (!FrameSlotReady())
            return false;
#elif defined(CONDUIT_FRAME_SLOT_READINESS_ABI)
        if (auto ready = gpu.Dev().next_frame_ready(); ready && !*ready)
            return false;
#endif
        return true;
    }

    bool RenderContext_rhi::PresentGenerated(int index, int total, double phase) {
        if (!initialized || frameOpen || offscreen || !fgen.valid || !fgen.depthSource || total < 2 ||
            index < 1 || index >= total || ProgramIndex(Program::FrameGen) < 0)
            return false;
        if (gpu.TargetWidth() != fgen.w || gpu.TargetHeight() != fgen.h || gpu.TargetFormat() != fgen.format)
            return false;
        int fw = 0, fh = 0;
        if (!surface || surface->WindowMinimized())
            return false;
        surface->GetFramebufferSize(fw, fh);
        if (fw <= 0 || fh <= 0 || !gpu.SurfaceReadyFor(static_cast<uint32_t>(fw), static_cast<uint32_t>(fh)))
            return false;
        const double t = std::isfinite(phase) && phase >= 0.0
                             ? std::min(phase, 0.75)
                             : static_cast<double>(index) / static_cast<double>(total);
        if (t < 0.01)
            return false;
        // Compose in clip space on the CPU: the shader never reconstructs
        // absolute world coordinates or divides by a near-zero world W.
        const glm::dmat4 curToNext = fgen.proj * ExtrapolateDelta(fgen.delta, t) * glm::inverse(fgen.proj);
        float nextToCur[16], forward[16], curToPrev[16], prevToCur[16], prevToNext[16], nextToPrev[16];
        StoreMatrix(glm::inverse(curToNext), nextToCur);
        StoreMatrix(curToNext, forward);
        StoreMatrix(glm::inverse(fgen.prevToCur), curToPrev);
        StoreMatrix(fgen.prevToCur, prevToCur);
        const glm::dmat4 previousToNext = curToNext * fgen.prevToCur;
        StoreMatrix(previousToNext, prevToNext);
        StoreMatrix(glm::inverse(previousToNext), nextToPrev);
        float nearZ = 0.05f, farZ = 1.0e5f;
        DepthPlanes(fgen.proj, nearZ, farZ);

        conduit::device& dev = gpu.Dev();
        if (!GeneratedFrameSlotReady())
            return false;
        gpu.BeginFrame();
        views[static_cast<size_t>(View::Up0)].draws.clear();
        views[static_cast<size_t>(View::Top)].draws.clear();
        frameOpen = true;
        ResetBindings();
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_gen", nearZ, farZ, kOrigin > 0.5f ? 1.0f : -1.0f,
                 fgen.packScene || fgen.blurred ? 1.0f : 0.0f);
        uni.Vec4("u_genSize", static_cast<float>(fgen.w), static_cast<float>(fgen.h),
                 static_cast<float>(fgen.depthW), static_cast<float>(fgen.depthH));
        uni.Vec4("u_genJitter", fgen.jitterUv[0], fgen.jitterUv[1], 0.0f, 0.0f);
        uni.Mat4("u_genNextToCur", nextToCur);
        uni.Mat4("u_genCurToNext", forward);
        uni.Vec4("u_genHistory", fgen.previousJitter[0], fgen.previousJitter[1], static_cast<float>(t),
                 fgen.historyValid ? 1.0f : 0.0f);
        uni.Mat4("u_genCurToPrev", curToPrev);
        uni.Mat4("u_genPrevToCur", prevToCur);
        uni.Mat4("u_genPrevToNext", prevToNext);
        uni.Mat4("u_genNextToPrev", nextToPrev);
        const auto bindInputs = [&](conduit::texture_handle motion) {
            BindTexture("s_hist", fgen.historyValid ? fgen.previousColor : fgen.hudless,
                        gpu::SamplerKind::PointClamp);
            BindTexture("s_sceneDepth", fgen.historyValid ? fgen.previousDepth : fgen.depth,
                        gpu::SamplerKind::PointClamp);
            BindTexture("s_depth", fgen.depthSource, gpu::SamplerKind::PointClamp);
            BindTexture("s_world", fgen.hudless, gpu::SamplerKind::PointClamp);
            BindTexture("s_final", fgen.final, gpu::SamplerKind::PointClamp);
            BindTexture("s_cur", motion, gpu::SamplerKind::PointClamp);
        };
        const float radius = gpu::FrameGenSearchRadius(fgen.interval);
        // Compute the residual motion once, on the first generated present.
        // Later generated frames reuse it. The estimation pass cannot sample
        // its own output; use the HUD-less image as a harmless dummy binding.
        if (fgen.flow && fgen.historyValid && !fgen.flowReady) {
            uni.Vec4("u_genFlow", 1.0f, 0.0f, radius, static_cast<float>(fgen.flowTile));
            bindInputs(fgen.hudless);
            FullscreenPass(View::Up0, Program::FrameGenMotion, conduit::format::rgba8_unorm, fgen.flowW,
                           fgen.flowH, false);
        }
        const bool estimate = !views[static_cast<size_t>(View::Up0)].draws.empty();
        const bool useFlow = fgen.flowReady || estimate;
        uni.Vec4("u_genFlow", 0.0f, useFlow ? 1.0f : 0.0f, radius, static_cast<float>(fgen.flowTile));
        bindInputs(useFlow ? fgen.flow : fgen.hudless);
        FullscreenPass(View::Top, Program::FrameGen, fgen.format, fgen.w, fgen.h, false);
        ResetBindings();
        frameOpen = false;

        bool shown = false;
        conduit::swapchain::image image{};
        if (!views[static_cast<size_t>(View::Top)].draws.empty() &&
            !(!offscreen && surface && surface->WindowMinimized()) && gpu.AcquireImage(image)) {
            if (conduit::command_list* list = dev.acquire_command_list(conduit::queue_type::graphics)) {
                if (!gpu::SurfaceFrameMatches({fgen.w, fgen.h}, {gpu.TargetWidth(), gpu.TargetHeight()}, true,
                                              fgen.format == gpu.TargetFormat())) {
                    PresentClearImage(*list, image);
                    gpu.EndFrame();
                    views[static_cast<size_t>(View::Top)].draws.clear();
                    views[static_cast<size_t>(View::Up0)].draws.clear();
                    fgen.valid = fgen.flowReady = false;
                    return false;
                }
                gpu.SetState(image.texture, conduit::state::undefined);
                gpu.Flush(*list);
                for (conduit::texture_handle tex : {fgen.hudless, fgen.final, fgen.depthSource})
                    gpu.Transition(*list, tex, conduit::state::shader_read);
                if (fgen.historyValid) {
                    gpu.Transition(*list, fgen.previousColor, conduit::state::shader_read);
                    gpu.Transition(*list, fgen.previousDepth, conduit::state::shader_read);
                }
                generatedFeatures.TimeEveryFrame(true, false);
                generatedFeatures.GpuBegin(dev, *list, gpu.FrameSlot(), gpu.Frames());
                if (estimate) {
                    Stage motion;
                    motion.overwrite = true;
                    motion.views = {View::Up0};
                    motion.target.color = fgen.flow;
                    motion.target.w = fgen.flowW;
                    motion.target.h = fgen.flowH;
                    motion.target.colorFormat = conduit::format::rgba8_unorm;
                    gpu.Transition(*list, fgen.flow, conduit::state::color_target);
                    RecordStageDraws(*list, motion);
                    gpu.Transition(*list, fgen.flow, conduit::state::shader_read);
                    fgen.flowReady = true;
                }
                Stage s;
                s.toScreen = true;
                s.overwrite = true;
                s.views = {View::Top};
                s.target.color = image.texture;
                s.target.w = gpu.TargetWidth();
                s.target.h = gpu.TargetHeight();
                s.target.colorFormat = gpu.TargetFormat();
                gpu.Transition(*list, image.texture, conduit::state::color_target);
                RecordStageDraws(*list, s);
                generatedFeatures.GpuEnd(*list);
                gpu.Transition(*list, image.texture, conduit::state::present);
                gpu.FlushRings();
                gpu.SubmitFrameGraphics(*list);
                gpu.PresentImage();
                shown = true;
            } else {
                gpu.InvalidateSurface();
            }
        }
        if (!shown) {
            fgen.valid = false;
            fgen.flowReady = false;
        }
        views[static_cast<size_t>(View::Up0)].draws.clear();
        gpu.EndFrame();
        views[static_cast<size_t>(View::Top)].draws.clear();
        return shown;
    }

}
