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
    namespace post {
        void StoreMatrix(const glm::dmat4& m, float* out) {
            for (int c = 0; c < 4; c++)
                for (int row = 0; row < 4; row++)
                    out[c * 4 + row] = static_cast<float>(m[c][row]);
        }

        conduit::texture_handle MakeTarget(gpu::Gpu& gpu, uint32_t w, uint32_t h, conduit::format format,
                                           conduit::texture_usage usage, const char* name,
                                           bool reversedDepth) {
            conduit::texture_desc td;
            td.format = format;
            td.width = std::max(1u, w);
            td.height = std::max(1u, h);
            td.usage = usage;
            td.name = name;
            if (conduit::has(usage, conduit::texture_usage::depth_target))
                gpu::SetOptimizedDepthClear(td, reversedDepth);
            const conduit::texture_handle t = gpu.Dev().create_texture(td);
            if (t)
                gpu.SetState(t, conduit::state::undefined);
            return t;
        }

    }
    bool RenderContext_rhi::JavaChainReady() const {
        if (!javaActive)
            return false;
        for (Program p : {Program::JavaDeferred, Program::JavaComposite, Program::JavaComposite1,
                          Program::JavaComposite3, Program::JavaComposite4, Program::JavaComposite5,
                          Program::JavaComposite6, Program::JavaComposite7, Program::JavaFinal})
            if (ProgramIndex(p) < 0)
                return false;
        return true;
    }

    bool RenderContext_rhi::EnsureJavaChainTargets(uint32_t w, uint32_t h) {
        const conduit::format kPostColor =
            javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
        const bool aliasScene = post.sceneColor && post.worldW == w && post.worldH == h &&
                                !PERLIN_ENV("PERLIN_NO_BAKED_JAVA_TARGET_REUSE");
        if (aliasScene && post.javaTempC)
            ReleasePostTexture(post.javaTempC);
        if (post.javaC1 && post.javaC2 && post.javaC3 && post.javaC4 && post.javaC5 && post.javaC7 &&
            post.javaTempA && post.javaTempB && (aliasScene || post.javaTempC) && post.javaChainW == w &&
            post.javaChainH == h)
            return true;
        if (gpu.Api() != conduit::api::webgpu)
            gpu.Dev().wait_idle();
        for (conduit::texture_handle* t :
             {&post.javaC1, &post.javaC2, &post.javaC3, &post.javaC4, &post.javaC5, &post.javaC7,
              &post.javaTempA, &post.javaTempB, &post.javaTempC}) {
            ReleasePostTexture(*t);
        }
        const auto make = [&](const char* name) {
            conduit::texture_handle t = MakeTarget(gpu, w, h, kPostColor, kColorRt, name);
            if (t)
                postTextures.push_back(t);
            return t;
        };
        post.javaC1 = make("java colortex1");
        post.javaC2 = make("java colortex2");
        post.javaC3 = make("java colortex3");
        post.javaC4 = make("java colortex4");
        post.javaC5 = make("java colortex5");
        post.javaC7 = make("java colortex7");
        post.javaTempA = make("java temp a");
        post.javaTempB = make("java temp b");
        if (!aliasScene)
            post.javaTempC = make("java temp c");
        post.javaChainClear = true;
        post.javaChainW = w;
        post.javaChainH = h;
        if (!post.javaC1 || !post.javaC2 || !post.javaC3 || !post.javaC4 || !post.javaC5 || !post.javaC7 ||
            !post.javaTempA || !post.javaTempB || (!aliasScene && !post.javaTempC)) {
            Log("render", "could not create java chain targets");
            return false;
        }
        return true;
    }

    void RenderContext_rhi::BuildJavaChainStages() {
        const conduit::format kPostColor =
            javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
        const uint32_t w = static_cast<uint32_t>(plan.w), h = static_cast<uint32_t>(plan.h);
        if (post.javaChainClear) {
            for (auto texture : {post.javaC1, post.javaC2, post.javaC3, post.javaC5, post.javaC7}) {
                Stage clear;
                clear.target.color = texture;
                clear.target.w = w;
                clear.target.h = h;
                clear.target.colorFormat = kPostColor;
                clear.clearColor = true;
                stages.push_back(clear);
            }
            post.javaChainClear = false;
        }

        const auto pushCopy = [&](conduit::texture_handle src, conduit::texture_handle dst) {
            Stage c;
            c.kind = Stage::Kind::Copy;
            c.copySrc = src;
            c.copyDst = dst;
            c.copyW = w;
            c.copyH = h;
            stages.push_back(c);
        };

        {
            Target t;
            t.color = post.javaTempA;
            t.color1 = post.javaTempB;
            // Deferred never samples sceneColor. Its third attachment dies
            // before the world-color snapshot overwrites sceneColor below.
            const auto tempC = post.javaTempC ? post.javaTempC : post.sceneColor;
            t.color2 = tempC;
            t.w = w;
            t.h = h;
            t.colorFormat = kPostColor;
            Stage s;
            s.target = t;
            s.views = {View::JavaDeferred};
            s.overwrite = true;
            stages.push_back(s);
            pushCopy(post.javaTempA, post.worldColor);
            pushCopy(post.javaTempB, post.javaC5);
            pushCopy(tempC, post.javaC4);
        }
        pushCopy(post.worldColor, post.sceneColor);
        pushCopy(post.worldDepth, post.sceneDepth);
        Stage clearWater;
        clearWater.target.color = post.javaC3;
        clearWater.target.w = w;
        clearWater.target.h = h;
        clearWater.target.colorFormat = kPostColor;
        clearWater.clearColor = true;
        stages.push_back(clearWater);
        Stage water;
        water.target.color = post.worldColor;
        water.target.color1 = post.javaC3;
        water.target.depth = post.worldDepth;
        water.target.w = w;
        water.target.h = h;
        water.target.colorFormat = kPostColor;
        water.views = {View::Late};
        stages.push_back(water);
        const struct {
            Program program;
            View view;
            conduit::texture_handle d0, d1;
        } rest[] = {
            {Program::JavaComposite, View::JavaComposite, post.javaC7, post.javaC1},
            {Program::JavaComposite1, View::JavaComposite1, post.worldColor, post.javaC5},
            {Program::JavaComposite3, View::JavaComposite3, post.worldColor, {}},
            {Program::JavaComposite4, View::JavaComposite4, post.javaC3, {}},
            {Program::JavaComposite5, View::JavaComposite5, post.javaC3, {}},
            {Program::JavaComposite6, View::JavaComposite6, post.javaC3, post.javaC2},
            {Program::JavaComposite7, View::JavaComposite7, post.javaC3, {}},
        };
        for (const auto& r : rest) {
            Target t;
            // Baked composite4 only reads colortex0 and writes colortex3.
            // It is full-screen and does not discard or blend, so no feedback copy.
            const bool direct =
                r.program == Program::JavaComposite4 && !PERLIN_ENV("PERLIN_NO_BAKED_JAVA_TARGET_REUSE");
            t.color = direct ? r.d0 : post.javaTempA;
            t.w = w;
            t.h = h;
            t.colorFormat = kPostColor;
            if (r.d1)
                t.color1 = post.javaTempB;
            Stage s;
            s.target = t;
            s.views = {r.view};
            s.overwrite = true;
            stages.push_back(s);
            if (!direct)
                pushCopy(post.javaTempA, r.d0);
            if (r.d1)
                pushCopy(post.javaTempB, r.d1);
        }
        Stage out;
        out.toScreen = !(plan.temporal || plan.finalAA);
        if (plan.temporal || plan.finalAA) {
            out.target.color = post.javaFinal;
            out.target.w = w;
            out.target.h = h;
            out.target.colorFormat = conduit::format::rgba8_unorm;
        }
        out.views = {View::JavaFinal};
        out.overwrite = true;
        stages.push_back(out);
        {
            ViewData& vd = views[static_cast<size_t>(View::JavaFinal)];
            vd.colorFormat =
                (plan.temporal || plan.finalAA) ? conduit::format::rgba8_unorm : gpu.TargetFormat();
            vd.depthFormat = conduit::format::unknown;
        }
    }

    void RenderContext_rhi::ReleasePostTexture(conduit::texture_handle& texture) {
        if (!texture)
            return;
        std::erase(postTextures, texture);
        gpu.DestroyTexture(texture);
        texture = {};
    }

    void RenderContext_rhi::TrimPostTargets(bool blur, bool bloom, bool scene) {
        // Keep frequently toggled effects (especially menu blur) warm. The
        // renderer plans targets before recording this frame; native resources
        // are retired by Conduit after the queues have finished using them.
        const auto idle = [](bool used, uint32_t& age) {
            constexpr uint32_t idleLimit = 120;
            if (used) {
                age = 0;
                return false;
            }
            if (age >= idleLimit)
                return false;
            return ++age == idleLimit;
        };
        if (!blur)
            post.histValid = false;
        if (idle(blur, post.histIdle)) {
            for (auto& t : post.hist)
                ReleasePostTexture(t);
            post.read = 0;
        }
        if (idle(bloom, post.bloomIdle) && post.bloom[0])
            ReleaseBloomTargets();
        if (!scene)
            post.sceneValid = false;
        if (idle(scene, post.sceneIdle)) {
            ReleasePostTexture(post.sceneColor);
            ReleasePostTexture(post.sceneDepth);
        }
    }

    void RenderContext_rhi::DestroyPostTargets() {
        ReleasePostTexture(editorPreviewColor);
        editorPreviewW = editorPreviewH = 0;
        for (conduit::texture_handle* t :
             {&post.worldColor, &post.worldDepth, &post.hist[0],    &post.hist[1], &post.bloom[0],
              &post.bloom[1],   &post.bloom[2],   &post.bloom[3],   &post.up[0],   &post.up[1],
              &post.up[2],      &post.sceneColor, &post.sceneDepth, &post.javaAux, &post.javaC1,
              &post.javaC2,     &post.javaC3,     &post.javaC4,     &post.javaC5,  &post.javaC7,
              &post.javaTempA,  &post.javaTempB,  &post.javaTempC,  &post.packLow, &post.packDepth,
              &post.javaFinal})
            if (*t) {
                gpu.DestroyTexture(*t);
                *t = {};
            }
        post.packLowW = post.packLowH = post.javaFinalW = post.javaFinalH = 0;
        post.worldW = post.worldH = post.upW = post.upH = 0;
        post.worldFormat = conduit::format::unknown;
        post.histIdle = post.bloomIdle = post.sceneIdle = post.inactiveFrames = 0;
        post.read = post.upHistory = 0;
        post.histValid = post.upHistoryValid = post.sceneValid = false;
        postTextures.clear();
    }

    bool RenderContext_rhi::EnsureWorldTargets(uint32_t w, uint32_t h, bool, bool history) {
        const conduit::format format =
            javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
        if (!post.worldColor || !post.worldDepth || post.worldW != w || post.worldH != h ||
            post.worldFormat != format) {
            // A real size/format change may temporarily require two complete
            // sets of large targets. Keep the existing conservative resize wait
            // to avoid GPU memory spikes. Enabling blur alone does not resize.
            if ((post.worldColor || post.worldDepth) && gpu.Api() != conduit::api::webgpu)
                gpu.Dev().wait_idle();
            DestroyPostTargets();
            post.worldColor = MakeTarget(gpu, w, h, format, kColorRt, "world color");
            post.worldDepth =
                MakeTarget(gpu, w, h, kPostDepth,
                           conduit::texture_usage::depth_target | conduit::texture_usage::sampled |
                               conduit::texture_usage::copy_src,
                           "world depth", true);
            post.worldW = w;
            post.worldH = h;
            post.worldFormat = format;
            if (!post.worldColor || !post.worldDepth) {
                Log("render", "could not create the offscreen targets; post effects off");
                DestroyPostTargets();
                post.failed = true;
                return false;
            }
            postTextures = {post.worldColor, post.worldDepth};
        }
        if (history && (!post.hist[0] || !post.hist[1])) {
            // Allocate the pair lazily, without recreating unrelated render targets.
            for (auto& t : post.hist)
                ReleasePostTexture(t);
            post.histValid = false;
            post.read = 0;
            for (auto& t : post.hist) {
                t = MakeTarget(gpu, w, h, format, kColorRt, "blur history");
                if (t)
                    postTextures.push_back(t);
            }
            if (!post.hist[0] || !post.hist[1]) {
                for (auto& t : post.hist)
                    ReleasePostTexture(t);
                Log("render", "could not create the blur history; blur off for this frame");
                plan.blur = false;
            }
        }
        return true;
    }

    bool RenderContext_rhi::EnsureBloomTargets() {
        if (post.bloom[0])
            return true;
        for (int i = 0; i < 4; i++) {
            const uint32_t div = 2u << i;
            post.bloomW[i] = std::max(1u, static_cast<uint32_t>(width) / div);
            post.bloomH[i] = std::max(1u, static_cast<uint32_t>(height) / div);
            post.bloom[i] = MakeTarget(gpu, post.bloomW[i], post.bloomH[i], kPostColor, kColorRt, "bloom");
            if (!post.bloom[i]) {
                for (int j = 0; j <= i; j++)
                    ReleasePostTexture(post.bloom[j]);
                Log("bloom", "could not create the bloom targets; bloom off");
                return false;
            }
            postTextures.push_back(post.bloom[i]);
        }
        return true;
    }

    bool RenderContext_rhi::EnsureUpscaleTargets(uint32_t required) {
        if (!required || required > 3)
            return false;
        const uint32_t w = static_cast<uint32_t>(width), h = static_cast<uint32_t>(height);
        if (post.upW != w || post.upH != h) {
            if ((post.up[0] || post.up[1] || post.up[2]) && gpu.Api() != conduit::api::webgpu)
                gpu.Dev().wait_idle();
            for (auto& t : post.up) {
                if (t) {
                    std::erase(postTextures, t);
                    gpu.DestroyTexture(t);
                    t = {};
                }
            }
            post.upHistoryValid = false;
            post.upW = w;
            post.upH = h;
        }
        // Spatial scaling needs just one image; sharpening needs a second.
        // Temporal scaling needs two history images, plus optional sharpening.
        // Keep existing compatible targets warm until a resize or post reset.
        for (uint32_t i = 0; i < required; ++i) {
            if (post.up[i])
                continue;
            post.up[i] = MakeTarget(gpu, w, h, kPostColor, kColorRt, "upscaled");
            if (!post.up[i]) {
                post.upHistoryValid = false;
                Log("render", "could not create the upscaler targets; using plain bilinear");
                return false;
            }
            postTextures.push_back(post.up[i]);
        }
        return true;
    }

    bool RenderContext_rhi::EnsureSceneTargets() {
        const conduit::format kPostColor =
            javaActive ? conduit::format::rgba16_float : conduit::format::rgba8_unorm;
        if (post.sceneColor && post.sceneDepth && post.worldW)
            return true;
        ReleasePostTexture(post.sceneColor);
        ReleasePostTexture(post.sceneDepth);
        post.sceneColor =
            MakeTarget(gpu, post.worldW, post.worldH, kPostColor,
                       javaActive ? kColorRt
                                  : (conduit::texture_usage::sampled | conduit::texture_usage::copy_dst |
                                     conduit::texture_usage::copy_src),
                       "scene color");
        post.sceneDepth = MakeTarget(gpu, post.worldW, post.worldH, kPostDepth,
                                     conduit::texture_usage::depth_target | conduit::texture_usage::sampled |
                                         conduit::texture_usage::copy_dst,
                                     "scene depth");
        if (!post.sceneColor || !post.sceneDepth) {
            for (conduit::texture_handle* t : {&post.sceneColor, &post.sceneDepth})
                if (*t) {
                    gpu.DestroyTexture(*t);
                    *t = {};
                }
            return false;
        }
        postTextures.push_back(post.sceneColor);
        postTextures.push_back(post.sceneDepth);
        return true;
    }

}
