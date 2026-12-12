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
    void RenderContext_rhi::FullscreenPass(View view, Program program, conduit::format colorFormat,
                                           uint32_t w, uint32_t h, bool additive) {
        ViewData& vd = views[static_cast<size_t>(view)];
        vd.x = vd.y = 0;
        vd.w = w;
        vd.h = h;
        vd.colorFormat = colorFormat;
        vd.depthFormat = conduit::format::unknown;
        DrawState s = Base(program, false, false, conduit::compare_op::always);
        s.layout = gpu::VertexLayout::Position;
        s.mask = conduit::color_mask::all;
        s.cull = conduit::cull_mode::none;
        if (additive) {
            s.blend = true;
            s.srcColor = s.srcAlpha = conduit::blend_factor::one;
            s.dstColor = s.dstAlpha = conduit::blend_factor::one;
        }
        Submit(view, s, {screenTri, 0}, nullptr, conduit::index_type::u32, 0, 3);
    }

    void RenderContext_rhi::RecordBloom(float strength) {
        const float threshold = 0.82f - 0.12f * std::clamp(strength, 0.0f, 1.0f);
        const float W = static_cast<float>(std::max(1, width)), H = static_cast<float>(std::max(1, height));
        const auto pass = [&](View view, int target, conduit::texture_handle source, float sourceScale,
                              float mode, bool additive) {
            uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
            uni.Vec4("u_bloomParams", mode, threshold, 0.18f, 0.0f);
            const bool fromWorld = source == post.worldColor && plan.scaled;
            const bool exactTent = additive && mode == 2.0f && target + 1 < 4 &&
                                   static_cast<float>(post.bloomW[target + 1]) * sourceScale == W &&
                                   static_cast<float>(post.bloomH[target + 1]) * sourceScale == H;
            uni.Vec4("u_bloomTexel",
                     fromWorld ? 1.0f / static_cast<float>(std::max(1, plan.w)) : sourceScale / W,
                     fromWorld ? 1.0f / static_cast<float>(std::max(1, plan.h)) : sourceScale / H, 0.0f,
                     exactTent ? 1.0f : 0.0f);
            BindTexture("s_cur", source, gpu::SamplerKind::LinearClamp);
            FullscreenPass(view, Program::Bloom, kPostColor, post.bloomW[target], post.bloomH[target],
                           additive);
            ResetBindings();
        };
        pass(View::Bloom0, 0, post.worldColor, 1.0f, 0.0f, false);
        pass(View::Bloom1, 1, post.bloom[0], 2.0f, 1.0f, false);
        pass(View::Bloom2, 2, post.bloom[1], 4.0f, 1.0f, false);
        pass(View::Bloom3, 3, post.bloom[2], 8.0f, 1.0f, false);
        pass(View::Bloom4, 2, post.bloom[3], 16.0f, 2.0f, true);
        pass(View::Bloom5, 1, post.bloom[2], 8.0f, 2.0f, true);
        pass(View::Bloom6, 0, post.bloom[1], 4.0f, 2.0f, true);
        RecordSunRays(W, H);
    }

    void RenderContext_rhi::RecordSunRays(float W, float H) {
        const SkyFrame& sky = frame.sky;
        if (!packActive || javaActive || !sky.enabled || frame.cameraMedium != 0)
            return;
        const float sunY = std::cos(sky.sunAngle);
        if (sunY < -0.06f)
            return;
        const glm::vec4 dir(-std::sin(sky.sunAngle), sunY, 0.0f, 0.0f);
        const glm::vec4 clip =
            glm::make_mat4(frame.skyViewProjection) * glm::vec4(glm::vec3(dir) * 100.0f, 1.0f);
        if (clip.w <= 0.001f)
            return;
        float sx = clip.x / clip.w * 0.5f + 0.5f;
        float sy = clip.y / clip.w * 0.5f + 0.5f;
        if (kOrigin < 0.5f)
            sy = 1.0f - sy;
        const float off = std::max(std::max(-sx, sx - 1.0f), std::max(-sy, sy - 1.0f));
        const float onScreen = 1.0f - std::clamp(off / 0.6f, 0.0f, 1.0f);
        const float low = 1.0f - std::clamp((sunY - 0.05f) / 0.6f, 0.0f, 1.0f);
        const float rain = std::clamp((1.0f - sky.rainBrightness) * 2.0f, 0.0f, 1.0f);
        const float strength = onScreen * (0.35f + 0.65f * low) * (1.0f - rain) *
                               std::clamp((sunY + 0.06f) / 0.1f, 0.0f, 1.0f) * 0.7f * frame.packSettings[25];
        if (strength < 0.01f)
            return;
        const float warm = low;
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_bloomParams", 3.0f, 0.0f, 0.0f, 0.0f);
        uni.Vec4("u_bloomTexel", 1.0f / std::max(1.0f, W * 0.25f), 1.0f / std::max(1.0f, H * 0.25f),
                 W / std::max(1.0f, H), 0.0f);
        uni.Vec4("u_rays", sx, sy, strength, 2.2f);
        uni.Vec4("u_raysColor", 1.0f, 0.92f - 0.18f * warm, 0.82f - 0.36f * warm, 1.0f);
        BindTexture("s_cur", post.bloom[1], gpu::SamplerKind::LinearClamp);
        FullscreenPass(View::Bloom6, Program::Bloom, kPostColor, post.bloomW[0], post.bloomH[0], true);
        ResetBindings();
    }

    conduit::texture_handle RenderContext_rhi::RecordUpscale(conduit::texture_handle source, uint32_t sourceW,
                                                             uint32_t sourceH) {
        const FrameParams& params = frame;
        const float sharp = std::clamp(params.upscaleSharpness, 0.0f, 1.0f);
        const bool sharpen = sharp > 0.001f && ProgramIndex(Program::Upscale) >= 0;
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);
        const auto spatialPass = [&](View view, conduit::texture_handle from, float mode, uint32_t fromW,
                                     uint32_t fromH) {
            uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
            const bool output = plan.fusedSpatial && (view == View::Up1 || !sharpen);
            uni.Vec4("u_up", mode, sharp, 0.0f, output ? 1.0f : 0.0f);
            uni.Vec4("u_upSize", static_cast<float>(fromW), static_cast<float>(fromH), static_cast<float>(W),
                     static_cast<float>(H));
            BindTexture("s_cur", from, gpu::SamplerKind::LinearClamp);
            FullscreenPass(view, Program::Upscale, output ? gpu.TargetFormat() : kPostColor, W, H, false);
            ResetBindings();
        };
        if (!plan.temporal) {
            post.upHistoryValid = false;
            spatialPass(View::Up0, source,
                        params.upscaler == 1   ? 0.0f
                        : params.upscaler == 4 ? 3.0f
                                               : 1.0f,
                        sourceW, sourceH);
            if (!sharpen)
                return plan.fusedSpatial ? conduit::texture_handle{} : post.up[0];
            spatialPass(View::Up1, post.up[0], 2.0f, W, H);
            return plan.fusedSpatial ? conduit::texture_handle{} : post.up[1];
        }

        const int write = 1 - post.upHistory;
        const int read = post.upHistory;
        const bool useHistory = post.upHistoryValid && cam.havePrev && !cam.teleported &&
                                cam.firstPerson == cam.prevFirstPerson && cam.time >= cam.prevTime &&
                                cam.time - cam.prevTime < 0.25 &&
                                std::abs(cam.prevProj[0][0] - cam.proj[0][0]) < 0.025 &&
                                std::abs(cam.prevProj[1][1] - cam.proj[1][1]) < 0.025;
        const double ratio = static_cast<double>(sourceW) / static_cast<double>(std::max(1u, W));
        const float alpha = static_cast<float>(0.08 + (1.0 - std::min(1.0, ratio)) * 0.2);
        const float ySign = kOrigin > 0.5f ? 1.0f : -1.0f;
        const glm::dmat4 shift = glm::translate(glm::dmat4(1.0), cam.eye);
        const glm::dmat4 curVp = cam.proj * cam.view * shift;
        const glm::dmat4 prevVp = cam.prevProj * cam.prevView * shift;
        float invVp[16], prevVpF[16];
        StoreMatrix(glm::inverse(curVp), invVp);
        StoreMatrix(prevVp, prevVpF);
        uni.Vec4("u_post", 0.0f, kOrigin, 0.0f, 0.0f);
        uni.Vec4("u_taa", alpha, useHistory ? 1.0f : 0.0f, ySign, 0.0f);
        uni.Vec4("u_taaSize", static_cast<float>(sourceW), static_cast<float>(sourceH), static_cast<float>(W),
                 static_cast<float>(H));
        uni.Vec4("u_taaJit", plan.jitterUv[0], plan.jitterUv[1], 0.0f, 0.0f);
        uni.Mat4("u_taaInvVp", invVp);
        uni.Mat4("u_taaPrevVp", prevVpF);
        BindTexture("s_cur", source, gpu::SamplerKind::PointClamp);
        BindTexture("s_depth", plan.packUpscale ? post.packDepth : post.worldDepth,
                    gpu::SamplerKind::PointClamp);
        BindTexture("s_hist", post.up[read], gpu::SamplerKind::LinearClamp);
        FullscreenPass(View::Up0, Program::Temporal, kPostColor, W, H, false);
        ResetBindings();
        post.upHistory = write;
        post.upHistoryValid = true;
        if (!sharpen)
            return post.up[write];
        spatialPass(View::Up1, post.up[write], 2.0f, W, H);
        return plan.fusedSpatial ? conduit::texture_handle{} : post.up[2];
    }

    void RenderContext_rhi::RecordPost() {
        if (plan.packUpscale) {
            RecordPackUpscale();
            return;
        }
        if (!plan.active || !post.worldColor)
            return;
        if (JavaChainReady()) {
            RecordJavaChain();
            if (plan.temporal)
                RecordTemporalOutput(RecordUpscale(post.javaFinal, plan.w, plan.h));
            else if (plan.finalAA)
                RecordTemporalOutput(post.javaFinal);
            return;
        }
        const FrameParams& params = frame;
        const float intensity = std::clamp(params.motionBlur, 0.0f, 1.0f);
        const float menuPx =
            plan.blur ? std::max({0.0f, params.menuBlur, params.modPost.enabled ? params.modPost.blur : 0.0f})
                      : 0.0f;
        const uint32_t worldW = static_cast<uint32_t>(plan.w), worldH = static_cast<uint32_t>(plan.h);
        const uint32_t W = static_cast<uint32_t>(width), H = static_cast<uint32_t>(height);

        if (plan.bloom)
            RecordBloom(params.bloom);

        const float now = params.timeSeconds;
        const float dt = std::clamp(now - post.lastTime, 1.0f / 480.0f, 0.1f);
        post.lastTime = now;
        float weight = std::pow(0.95f * intensity, dt * 60.0f);
        if (!post.histValid || menuPx > 0.01f)
            weight = 0.0f;
        const int write = 1 - post.read;

        const auto blurKernel = gpu::BuildMenuBlurKernel(menuPx);
        const auto fullscreen = [&](View view, conduit::texture_handle cur, conduit::texture_handle hist,
                                    float w, float dir, uint32_t outW, uint32_t outH, conduit::format fmt,
                                    bool aligned) {
            uni.Vec4("u_post", w, kOrigin, menuPx, dir);
            const bool underwater = view == View::BlurOut && packActive && params.cameraMedium == 1;
            uni.Vec4("u_postFx", underwater ? 1.0f : 0.0f, std::fmod(params.timeSeconds, 3600.0f),
                     aligned ? static_cast<float>(blurKernel.pairs) : 0.0f,
                     view == View::BlurOut ? static_cast<float>(params.antiAliasing) : 0.0f);
            const auto* sourceDesc = gpu.Dev().get_desc(cur);
            // The world depth limits edge AA to geometry edges. Every built-in
            // world view renders into it, and the hand and HUD are drawn later.
            const bool depthAA = view == View::BlurOut && params.antiAliasing > 0 && post.worldDepth &&
                                 post.worldW > 0 && post.worldH > 0 &&
                                 builtinPrograms[static_cast<size_t>(Program::Post)];
            uni.Vec4("u_aaSize", static_cast<float>(sourceDesc ? sourceDesc->width : outW),
                     static_cast<float>(sourceDesc ? sourceDesc->height : outH),
                     depthAA ? static_cast<float>(post.worldW) : 0.0f,
                     depthAA ? static_cast<float>(post.worldH) : 0.0f);
            if (depthAA)
                BindTexture("s_depth", post.worldDepth, gpu::SamplerKind::PointClamp);
            uni.Set("u_blurOffsets", blurKernel.offsets.data(), 4);
            uni.Set("u_blurWeights", blurKernel.weights.data(), 4);
            uni.Vec4("u_bloom", plan.bloom && view == View::BlurOut ? params.bloom * 0.55f : 0.0f, 0.0f, 0.0f,
                     0.0f);
            const auto& fx = params.modPost;
            const bool effect = fx.enabled && view == View::BlurOut;
            uni.Vec4("u_modColor", effect ? fx.brightness : 0.0f, effect ? fx.contrast : 1.0f,
                     effect ? fx.saturation : 1.0f, effect ? fx.gamma : 1.0f);
            uni.Vec4("u_modTint", fx.tint[0], fx.tint[1], fx.tint[2], effect ? fx.tintStrength : 0.0f);
            uni.Vec4("u_modExtra", effect ? fx.vignette : 0.0f, fx.vignetteRadius,
                     effect ? fx.grayscale : 0.0f, effect ? fx.invert : 0.0f);
            uni.Vec4("u_modEnabled", effect ? 1.0f : 0.0f, 0, 0, 0);
            BindTexture("s_cur", cur, gpu::SamplerKind::LinearClamp);
            BindTexture("s_hist", hist, gpu::SamplerKind::LinearClamp);
            if (plan.bloom)
                BindTexture("s_bloom", post.bloom[0], gpu::SamplerKind::LinearClamp);
            FullscreenPass(view, Program::Post, fmt, outW, outH, false);
            ResetBindings();
        };

        conduit::texture_handle shown = post.worldColor;
        if (plan.blur) {
            fullscreen(View::Blur, post.worldColor, post.histValid ? post.hist[post.read] : post.worldColor,
                       weight, 0.0f, worldW, worldH, kPostColor, true);
            shown = post.hist[write];
        }
        const bool filtered = !stages.empty() && std::ranges::any_of(stages, [](const Stage& s) {
            return !s.views.empty() && s.views.front() == View::Up0;
        });
        if (filtered)
            shown = RecordUpscale(shown, worldW, worldH);

        if (!plan.fusedSpatial)
            fullscreen(View::BlurOut, shown, shown, 0.0f, 1.0f, W, H, gpu.TargetFormat(),
                       filtered || (worldW == W && worldH == H));
        if (plan.blur) {
            post.read = write;
            post.histValid = true;
        } else {
            post.histValid = false;
        }
    }

}
