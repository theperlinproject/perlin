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
        void ToGlDepth(const float* in, float* out) {
            std::memcpy(out, in, sizeof(float) * 16);
            for (int c = 0; c < 4; c++)
                out[c * 4 + 2] = 2.0f * in[c * 4 + 2] - in[c * 4 + 3];
        }
    }

    bool JavaPack::RunPass(conduit::command_list& list, const std::string& passName, bool toBackbuffer,
                           const Output& out) {
        GpuMark(list, passName);
        Program* p = GetProgram(passName, toBackbuffer);
        if (!p)
            return false;
        const jshader::ProgramConfig* pc = config.Find(passName);
        const float scale = pc && pc->hasScale ? pc->scale : 1.0f;
        uint32_t rw = width, rh = height;
        std::vector<conduit::texture_handle> targets;
        PipeState st;
        st.scene = false;
        if (toBackbuffer) {
            rw = out.width;
            rh = out.height;
            targets.push_back(out.color);
            st.colors[0] = out.colorFormat;
            st.colorCount = 1;
        } else {
            for (int idx : p->attachments) {
                if (idx < 0 || idx >= jshader::kMaxColorTex)
                    idx = 0;
                Buffer& b = bufs[static_cast<size_t>(idx)];
                if (!b.used)
                    b.used = true;
                targets.push_back(b.tex[1 - b.cur]);
                const conduit::texture_desc* td = gpu.Dev().get_desc(b.tex[1 - b.cur]);
                st.colors[st.colorCount++] = td ? td->format : conduit::format::rgba8_unorm;
            }
            if (targets.empty())
                return true;
            const Buffer& b0 = bufs[static_cast<size_t>(
                std::max(0, std::min(p->attachments[0], jshader::kMaxColorTex - 1)))];
            rw = b0.w;
            rh = b0.h;
        }
        const uint32_t vw = std::max(1u, static_cast<uint32_t>(static_cast<float>(rw) * scale));
        const uint32_t vh = std::max(1u, static_cast<uint32_t>(static_cast<float>(rh) * scale));
        if (pc && pc->blend.set && !pc->blend.off) {
            st.blend = true;
            st.src = GlFactor(pc->blend.src);
            st.dst = GlFactor(pc->blend.dst);
            st.srcA = GlFactor(pc->blend.srcA);
            st.dstA = GlFactor(pc->blend.dstA);
        }
        const conduit::bind_group_handle textures = Textures(list, *p, targets);
        const conduit::pipeline_handle pipe = PipelineFor(*p, st);
        if (!textures || !pipe)
            return false;

        std::vector<std::array<float, 4>> clears;
        if (toBackbuffer)
            clears.push_back({0, 0, 0, 1});
        const bool overwrite = !toBackbuffer && !st.blend && !(pc && !pc->blendPerBuffer.empty()) &&
                               vw == rw && vh == rh && p->source &&
                               !p->source->fragment.text.contains("discard") &&
                               !std::getenv("PERLIN_PACK_KEEP_LOADS");
        BeginPass(list, targets, {}, vw, vh, false, toBackbuffer ? &clears : nullptr, "pack pass", overwrite);
        jshader::PackDrawState d;
        const float mv[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
        std::memcpy(d.modelView, mv, sizeof(mv));
        d.viewHeight = static_cast<int>(rh);
        if (!BindUniforms(list, *p, d)) {
            list.end_rendering();
            return false;
        }
        list.set_bind_group(1, textures);
        BindStorage(list, *p);
        list.set_pipeline(pipe);
        list.set_vertex_buffer(0, quad);
        list.draw(6, 1, 0, 0);
        list.end_rendering();
        if (p->imageMask || !config.bufferObjects.empty())
            StorageBarrier(list, *p);
        if (trace)
            std::fprintf(stderr, "[jshader] pass %s %ux%u targets %zu\n", passName.c_str(), vw, vh,
                         targets.size());
        for (int idx : p->attachments) {
            if (idx < 0 || idx >= jshader::kMaxColorTex)
                continue;
            Buffer& b = bufs[static_cast<size_t>(idx)];
            b.cur = 1 - b.cur;
        }
        return true;
    }

    void JavaPack::RunChain(conduit::command_list& list, const char* base) {
        const bool shadowChain = std::strcmp(base, "shadowcomp") == 0;
        const uint32_t res = static_cast<uint32_t>(config.shadowMapResolution);
        for (const std::string& n : instance->PassChain(base)) {
            if (!instance->ProgramEnabled(n))
                continue;

            const std::shared_ptr<jshader::ProgramSource> src = instance->Program(n);
            if (src && !src->compute.empty())
                RunCompute(list, n, shadowChain ? res : width, shadowChain ? res : height);
            if (!src || src->fragment.text.empty())
                continue;
            Output unused;
            RunPass(list, n, false, unused);
        }
    }

    void JavaPack::CopyDepth(conduit::command_list& list, conduit::texture_handle src,
                             conduit::texture_handle dst) {
        if (src == dst)
            return;
        gpu.Transition(list, src, conduit::state::copy_src);
        gpu.Transition(list, dst, conduit::state::copy_dst);
        conduit::texture_copy c;
        const conduit::texture_desc* sd = gpu.Dev().get_desc(src);
        c.width = sd ? sd->width : width;
        c.height = sd ? sd->height : height;
        list.copy_texture(dst, src, std::span<const conduit::texture_copy>(&c, 1));
        gpu.Transition(list, dst, conduit::state::shader_read);
    }

    bool JavaPack::DepthToEngine(conduit::command_list& list, const Output& out) {
        if (!out.depth || !depth[0])
            return false;
        static const jshader::ExpandedSource vs = MakeSource(kFullscreenVertex),
                                             fs = MakeSource(kReverseDepthFragment);
        Program* p = GetProgram("builtin_reverse_depth", true, &vs, &fs);
        if (!p)
            return false;
        PipeState st;
        st.scene = false;
        st.colors[0] = out.colorFormat;
        st.colorCount = 1;
        st.mask = conduit::color_mask::none;
        st.depth = conduit::format::d32_float;
        st.depthTest = true;
        st.depthWrite = true;
        st.depthOp = conduit::compare_op::always;
        const conduit::bind_group_handle textures = Textures(list, *p, {out.color, out.depth});
        const conduit::pipeline_handle pipe = PipelineFor(*p, st);
        if (!textures || !pipe)
            return false;
        BeginPass(list, {out.color}, out.depth, out.width, out.height, false, nullptr, "pack depth");
        jshader::PackDrawState d;
        const float mv[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
        std::memcpy(d.modelView, mv, sizeof(mv));
        d.viewHeight = static_cast<int>(out.height);
        const bool bound = BindUniforms(list, *p, d);
        if (bound) {
            list.set_bind_group(1, textures);
            BindStorage(list, *p);
            list.set_pipeline(pipe);
            list.set_vertex_buffer(0, quad);
            list.draw(6, 1, 0, 0);
        }
        list.end_rendering();
        return bound;
    }

    namespace {
        class CpuTimer {
        public:
            CpuTimer(double& sink, const bool& enabled)
                : sink(sink), enabled(enabled), start(std::chrono::steady_clock::now()) {}
            CpuTimer(const CpuTimer&) = delete;
            CpuTimer& operator=(const CpuTimer&) = delete;
            ~CpuTimer() {
                if (enabled)
                    sink +=
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                            .count();
            }

        private:
            double& sink;
            const bool& enabled;
            std::chrono::steady_clock::time_point start;
        };

        const char* DebugTexture() {
            static const char* const debugTex = std::getenv("PERLIN_PACK_DEBUG_TEX");
            return debugTex;
        }
    }

    bool JavaPack::PrepareFrame(const FrameParams& params, const Output& out) {
        const float scale = std::clamp(out.scale, 0.25f, 1.0f);
        const uint32_t iw = std::max(1u, static_cast<uint32_t>(static_cast<float>(out.width) * scale));
        const uint32_t ih = std::max(1u, static_cast<uint32_t>(static_cast<float>(out.height) * scale));
        if (width != iw || height != ih || !depth[0]) {
            if (gpu.Api() != conduit::api::webgpu)
                gpu.Dev().wait_idle();
            DestroyTargets();
            if (!CreateTargets(iw, ih)) {
                lastError = "could not create the shader pack's render targets";
                DestroyTargets();
                return false;
            }
        }
        frame = params;
        lightmapTex = out.lightmap;
        if (shadowSkipState < 0) {
            bool plain = config.images.empty() && config.bufferObjects.empty();
            for (const std::string& n : instance->PassChain("shadowcomp"))
                plain = plain && !instance->ProgramEnabled(n);
            shadowSkipState = plain ? 1 : 0;
        }
        ToGlDepth(params.handProjection, handProjection);
        for (int c = 0; c < 4; c++)
            handProjection[c * 4 + 2] *= 0.125f;
        frameStamp++;

        if (static const bool stats = std::getenv("JSHADER_STATS") != nullptr; stats && frameStamp % 60 == 0)
            std::fprintf(stderr, "[jshader] frame %llu: %u passes, %u feedback copies\n",
                         static_cast<unsigned long long>(frameStamp), statPasses, statCopies);
        statPasses = statCopies = 0;
        return true;
    }

    bool JavaPack::SetupProgramsCompiled() {
        bool ready = true;
        for (const std::string& n : instance->PassChain("setup")) {
            if (!instance->ProgramEnabled(n))
                continue;
            const auto program = instance->Program(n);
            const size_t kernels = program ? program->compute.size() : 0;
            for (size_t i = 0; i < kernels; i++) {
                const bool compiled = GetCompute(n, i) != nullptr;
                const bool compiling = pending.contains("cs:" + n + ":" + std::to_string(i));
                if (!compiled && compiling)
                    ready = false;
            }
        }
        return ready;
    }

    void JavaPack::RunSetupOnce(conduit::command_list& list) {
        if (setupDone || !SetupProgramsCompiled())
            return;
        for (const std::string& n : instance->PassChain("setup"))
            if (instance->ProgramEnabled(n))
                RunCompute(list, n, width, height);
        setupDone = true;
    }

    void JavaPack::RecordScene(conduit::command_list& list, const Output& out) {
        GpuMark(list, "begin");
        RunChain(list, "begin");
        GpuMark(list, "shadow");
        if (!shadowReuse) {
            DrawShadows(list);
            if (config.shadowEnabled && shadowDepth)
                RunChain(list, "shadowcomp");
        }
        GpuMark(list, "prepare");
        RunChain(list, "prepare");
        GpuMark(list, "sky");
        skySunTex = out.sun;
        skyMoonTex = out.moon;
        skyEndTex = out.endSky;
        DrawSky(list);
        GpuMark(list, "terrain");
        DrawTerrain(list);
        GpuMark(list, "entities+hand");
        using K = ExternalDraw::Kind;
        DrawExternal(list,
                     {K::Entity, K::Eyes, K::Glowing, K::Lightning, K::Glint, K::Block, K::Cracks, K::Line,
                      K::Particle},
                     false);
        if (depthTexUsed[2])
            CopyDepth(list, depth[0], depth[2]);
        DrawExternal(list, {K::Hand, K::HandGlint}, false);
        if (depthTexUsed[1])
            CopyDepth(list, depth[0], depth[1]);
        if (DebugTexture()) {
            DrawTranslucent(list);
            return;
        }
        GpuMark(list, "deferred");
        RunChain(list, "deferred");
        GpuMark(list, "translucent");
        DrawTranslucent(list);
        DrawExternal(
            list, {K::EntityTranslucent, K::BlockTranslucent, K::ParticleTranslucent, K::Clouds, K::Weather},
            false);
        DrawExternal(list, {K::HandTranslucent}, false);
        RunChain(list, "composite");
    }

    bool JavaPack::CopyColorToOutput(conduit::command_list& list, const Output& out, const char* debugTex) {
        static const jshader::ExpandedSource vs = MakeSource(kFullscreenVertex);
        static const jshader::ExpandedSource fs = [debugTex] {
            std::string copySrc = kCopyColorFragment;
            if (debugTex)
                for (size_t at = copySrc.find("colortex0"); at != std::string::npos;
                     at = copySrc.find("colortex0", at + 1))
                    copySrc.replace(at, 9, std::string("colortex") + debugTex);
            return MakeSource(copySrc.c_str());
        }();
        Program* p = GetProgram("builtin_copy_color", true, &vs, &fs);
        if (!p)
            return false;
        PipeState st;
        st.scene = false;
        st.colors[0] = out.colorFormat;
        st.colorCount = 1;
        const conduit::bind_group_handle textures = Textures(list, *p, {out.color});
        const conduit::pipeline_handle pipe = PipelineFor(*p, st);
        if (!textures || !pipe)
            return false;
        const std::vector<std::array<float, 4>> clears = {{0, 0, 0, 1}};
        BeginPass(list, {out.color}, {}, out.width, out.height, false, &clears, "pack copy");
        jshader::PackDrawState d;
        const float mv[16] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1, 0, -1, -1, 0, 1};
        std::memcpy(d.modelView, mv, sizeof(mv));
        d.viewHeight = static_cast<int>(out.height);
        const bool bound = BindUniforms(list, *p, d);
        if (bound) {
            list.set_bind_group(1, textures);
            BindStorage(list, *p);
            list.set_pipeline(pipe);
            list.set_vertex_buffer(0, quad);
            list.draw(6, 1, 0, 0);
        }
        list.end_rendering();
        return bound;
    }

    bool JavaPack::Record(conduit::command_list& list, const FrameParams& params, const Output& out) {
        engineDepthReady = false;
        if (!instance || !out.color || out.width == 0 || out.height == 0)
            return false;
        const CpuTimer cpuTimer(timing.cpuMs, timing.on);
        if (!PrepareFrame(params, out))
            return false;
        GpuTimesBegin(list);
        GpuMark(list, "uniforms");
        BuildFrame(params, out);
        // Use the current shadow matrices and skip traversal for cached frames.
        GatherShadowGeometry(params.cameraPosition[0], params.cameraPosition[2]);
        BucketPackDraws(queued, externalByKind);
        GpuMark(list, "clears");
        ClearImages(list, false);
        ClearBuffers(list, params);
        RunSetupOnce(list);
        RecordScene(list, out);

        GpuMark(list, "final");
        const char* debugTex = DebugTexture();
        const bool finished =
            !debugTex && instance->ProgramExists("final") && RunPass(list, "final", true, out);
        if (!finished && !CopyColorToOutput(list, out, debugTex))
            return false;
        GpuMark(list, "depth to engine");
        engineDepthReady = DepthToEngine(list, out);
        GpuTimesEnd(list);
        return true;
    }

    void JavaPack::GpuTimesBegin(conduit::command_list& list) {
        static const bool on = std::getenv("JSHADER_GPU_TIMES") != nullptr;
        timing.on = on && gpu.Caps().features.timestamp_queries;
        if (!timing.on)
            return;
        const uint32_t slots = std::max(1u, gpu.Frames());
        if (!timing.queries) {
            conduit::query_set_desc qd;
            qd.count = kTimerMarks * slots;
            qd.name = "pack gpu times";
            timing.queries = gpu.Dev().create_query_set(qd);
            timing.readback.assign(slots, {});
            timing.names.assign(slots, {});
            for (auto& b : timing.readback) {
                conduit::buffer_desc bd;
                bd.size = kTimerMarks * sizeof(uint64_t);
                bd.usage = conduit::buffer_usage::copy_dst;
                bd.memory = conduit::memory_class::readback;
                bd.name = "pack gpu times";
                b = gpu.Dev().create_buffer(bd);
            }
            if (!timing.queries) {
                timing.on = false;
                return;
            }
        }
        timing.slot = gpu.FrameSlot() % slots;

        std::vector<std::string>& names = timing.names[timing.slot];
        if (names.size() >= 2) {
            if (const uint8_t* data = gpu.Dev().map(timing.readback[timing.slot])) {
                const uint64_t* t = reinterpret_cast<const uint64_t*>(data);
                const double ns = gpu.Dev().timestamp_period_ns();
                for (size_t i = 0; i + 1 < names.size(); i++)
                    if (t[i + 1] >= t[i])
                        timing.sum[names[i]] += static_cast<double>(t[i + 1] - t[i]) * ns * 1e-6;
                timing.frames++;
            }
        }
        static const int every = [] {
            const char* v = std::getenv("JSHADER_GPU_TIMES");
            return v && std::atoi(v) > 1 ? std::atoi(v) : 120;
        }();
        if (timing.frames >= every) {
            std::vector<std::pair<double, std::string>> rows;
            double total = 0;
            for (const auto& [n, ms] : timing.sum) {
                rows.emplace_back(ms / timing.frames, n);
                total += ms / timing.frames;
            }
            std::sort(rows.rbegin(), rows.rend());
            std::string line = "gpu ms per frame: total " + std::to_string(total).substr(0, 5) +
                               " (cpu recording " +
                               std::to_string(timing.cpuMs / timing.frames).substr(0, 5) + " ms)";
            timing.cpuMs = 0;
            for (const auto& [ms, n] : rows)
                line += ", " + n + " " + std::to_string(ms).substr(0, 5);
            Log("jshader", "{}", line.c_str());
            std::vector<std::pair<double, std::string>> cpuRows;
            for (const auto& [n, ms] : timing.cpuSum)
                cpuRows.emplace_back(ms / timing.frames, n);
            std::sort(cpuRows.rbegin(), cpuRows.rend());
            std::string cpuLine = "cpu ms per frame:";
            for (const auto& [ms, n] : cpuRows)
                cpuLine += " " + n + " " + std::to_string(ms).substr(0, 5) + ",";
            Log("jshader", "{}", cpuLine.c_str());
            timing.cpuSum.clear();
            timing.sum.clear();
            timing.frames = 0;
        }
        names.clear();
        GpuMark(list, "start");
    }

    void JavaPack::GpuMark(conduit::command_list& list, const std::string& name) {
        if (!timing.on)
            return;
        std::vector<std::string>& names = timing.names[timing.slot];
        if (names.size() + 1 >= kTimerMarks)
            return;
        list.write_timestamp(timing.queries, timing.slot * kTimerMarks + static_cast<uint32_t>(names.size()));
        const auto now = std::chrono::steady_clock::now();
        if (!names.empty())
            timing.cpuSum[names.back()] +=
                std::chrono::duration<double, std::milli>(now - timing.cpuLast).count();
        timing.cpuLast = now;
        names.push_back(name);
    }

    void JavaPack::GpuTimesEnd(conduit::command_list& list) {
        if (!timing.on)
            return;
        GpuMark(list, "end");
        std::vector<std::string>& names = timing.names[timing.slot];
        list.resolve_queries(timing.queries, timing.slot * kTimerMarks, static_cast<uint32_t>(names.size()),
                             timing.readback[timing.slot], 0);
    }

}
