#include "client/systems/renderer/gpu/pack/ProgramResources.hpp"
#include "client/systems/renderer/gpu/FeedbackPoolPlan.hpp"
#include "client/systems/renderer/gpu/PackTargetPolicy.hpp"
#include "client/systems/renderer/gpu/PackFrameWork.hpp"
#include "client/systems/renderer/gpu/PackEntityPolicy.hpp"
#include "client/systems/renderer/gpu/JavaPack.hpp"
#include "client/systems/renderer/gpu/pack/ProgramHelpers.hpp"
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

namespace perlin::gpu {
    using namespace pack_detail;
    namespace {

        conduit::format ImageFormat(const std::string& internal, bool& integer) {
            static const std::map<std::string, std::pair<conduit::format, bool>> formats = {
                {"rgba8", {conduit::format::rgba8_unorm, false}},
                {"rgba", {conduit::format::rgba8_unorm, false}},
                {"rgb8", {conduit::format::rgba8_unorm, false}},
                {"rg8", {conduit::format::rg8_unorm, false}},
                {"r8", {conduit::format::r8_unorm, false}},
                {"rgba16f", {conduit::format::rgba16_float, false}},
                {"rgb16f", {conduit::format::rgba16_float, false}},
                {"rg16f", {conduit::format::rg16_float, false}},
                {"r16f", {conduit::format::r16_float, false}},
                {"rgba32f", {conduit::format::rgba32_float, false}},
                {"rgb32f", {conduit::format::rgba32_float, false}},
                {"rg32f", {conduit::format::rg32_float, false}},
                {"r32f", {conduit::format::r32_float, false}},
                {"rgba16", {conduit::format::rgba16_unorm, false}},
                {"rg16", {conduit::format::rg16_unorm, false}},
                {"rgb10_a2", {conduit::format::rgb10a2_unorm, false}},
                {"r11f_g11f_b10f", {conduit::format::r11g11b10_float, false}},
                {"r8ui", {conduit::format::r8_uint, true}},
                {"r16ui", {conduit::format::r16_uint, true}},
                {"r32ui", {conduit::format::r32_uint, true}},
                {"rg32ui", {conduit::format::rg32_uint, true}},
                {"rgba32ui", {conduit::format::rgba32_uint, true}},
                {"r32i", {conduit::format::r32_uint, true}},
                {"rgba32i", {conduit::format::rgba32_uint, true}},
                {"rg32i", {conduit::format::rg32_uint, true}},
                {"r16i", {conduit::format::r16_uint, true}},
                {"r8i", {conduit::format::r8_uint, true}}};
            const auto it = formats.find(jshader::ImageFormatQualifier(internal));
            if (it == formats.end()) {
                integer = false;
                return conduit::format::unknown;
            }
            integer = it->second.second;
            return it->second.first;
        }

    }
    namespace pack_detail {
        std::string TextureStageOf(const std::string& program) {
            const auto starts = [&](const char* p) {
                return program.starts_with(p);
            };
            if (starts("shadowcomp"))
                return "shadowcomp";
            if (starts("gbuffers") || starts("shadow") || starts("dh_"))
                return "gbuffers";
            if (starts("deferred"))
                return "deferred";
            if (starts("composite") || starts("final"))
                return "composite";
            if (starts("prepare"))
                return "prepare";
            if (starts("begin"))
                return "begin";
            if (starts("setup"))
                return "setup";
            return "composite";
        }

    }
    void JavaPack::Pool::Start(int n) {
        for (int i = 0; i < std::max(1, n); i++)
            threads.emplace_back([this] {
                Loop();
            });
    }

    JavaPack::Pool::~Pool() {
        {
            std::lock_guard<std::mutex> lock(m);
            quit = true;
        }
        cv.notify_all();
        for (auto& t : threads)
            t.join();
    }

    std::shared_future<std::shared_ptr<JavaPack::Converted>>
    JavaPack::Pool::Submit(std::function<std::shared_ptr<Converted>()> fn) {
        auto task = std::make_shared<std::packaged_task<std::shared_ptr<Converted>()>>(std::move(fn));
        auto fut = task->get_future().share();
        {
            std::lock_guard<std::mutex> lock(m);
            jobs.emplace_back([task] {
                (*task)();
            });
        }
        cv.notify_one();
        return fut;
    }

    void JavaPack::Pool::Loop() {
        LowerThreadPriority();
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(m);
                cv.wait(lock, [this] {
                    return quit || !jobs.empty();
                });
                if (quit && jobs.empty())
                    return;
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            job();
        }
    }

    size_t JavaPack::PackSetHash::operator()(const PackSet& s) const {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < s.texture.size(); i++) {
            h = (h ^ s.texture[i].value) * 1099511628211ull;
            h = (h ^ s.sampler[i]) * 1099511628211ull;
            h = (h ^ static_cast<uint64_t>(s.dim[i])) * 1099511628211ull;
        }
        if constexpr (sizeof(size_t) == 4)
            h ^= h >> 32;
        return static_cast<size_t>(h);
    }

    JavaPack::JavaPack(Gpu& g, ChunkMeshStore& store) : gpu(g), meshes(store) {
        trace = std::getenv("JSHADER_TRACE") != nullptr;
    }

    JavaPack::~JavaPack() {
        for (auto& kv : pending)
            kv.second.wait();
        ReleaseAll();
    }

    void JavaPack::ReleaseAll() {
        conduit::device& dev = gpu.Dev();
        if (gpu.Api() != conduit::api::webgpu)
            dev.wait_idle();
        DestroyTargets();
        if (timing.queries)
            dev.destroy(timing.queries);
        for (conduit::buffer_handle b : timing.readback)
            if (b)
                dev.destroy(b);
        timing = {};
        for (auto& kv : programs) {
            if (kv.second->vs)
                dev.destroy(kv.second->vs);
            if (kv.second->fs)
                dev.destroy(kv.second->fs);
            if (kv.second->cs)
                dev.destroy(kv.second->cs);
            if (kv.second->computePipeline)
                dev.destroy(kv.second->computePipeline);
        }
        programs.clear();
        for (auto& kv : pipelines)
            if (kv.second)
                dev.destroy(kv.second);
        pipelines.clear();
        recentPipelines.clear();
        for (auto& kv : groups)
            dev.destroy(kv.second);
        groups.clear();
        recentGroups.clear();
        for (conduit::sampler_handle& s : samplers)
            if (s) {
                dev.destroy(s);
                s = {};
            }
        if (pipelineLayout)
            dev.destroy(pipelineLayout);
        if (textureLayout)
            dev.destroy(textureLayout);
        if (imageLayout)
            dev.destroy(imageLayout);
        if (bufferLayout)
            dev.destroy(bufferLayout);
        pipelineLayout = {};
        textureLayout = imageLayout = bufferLayout = {};
        if (skyStatic) {
            gpu.ForgetBuffer(skyStatic);
            dev.destroy(skyStatic);
            skyStatic = {};
        }
        if (quad) {
            gpu.ForgetBuffer(quad);
            dev.destroy(quad);
            quad = {};
        }
        for (conduit::texture_handle t : owned)
            gpu.DestroyTexture(t);
        owned.clear();
        staticTextures.clear();
        if (atlas)
            gpu.DestroyTexture(atlas);
        atlas = {};
        white = flatNormal = blackTex = noise = {};
        customTextures.clear();
        customSamplers.clear();
        customDims.clear();
        customAtlasKeys.clear();
    }

    conduit::texture_handle JavaPack::MakeTexture(uint32_t w, uint32_t h, conduit::format format,
                                                  conduit::texture_usage usage, const char* texName) {
        if (gpu.Api() == conduit::api::webgpu &&
            (w > gpu.Caps().limits.max_texture2d || h > gpu.Caps().limits.max_texture2d)) {
            lastError = "shader pack texture exceeds WebGPU dimension limit";
            return {};
        }
        conduit::texture_desc td;
        td.format = format;
        td.width = std::max(1u, w);
        td.height = std::max(1u, h);
        td.usage = usage;
        td.name = texName;
        const conduit::texture_handle t = gpu.Dev().create_texture(td);
        if (t) {
            gpu.SetState(t, conduit::state::undefined);
            owned.push_back(t);
        }
        return t;
    }

    conduit::sampler_handle JavaPack::SamplerFor(int id) {
        conduit::sampler_handle& slot = samplers[static_cast<size_t>(id)];
        if (slot)
            return slot;
        conduit::sampler_desc sd;
        sd.max_anisotropy = 1.0f;
        const auto point = [&] {
            sd.min = sd.mag = conduit::filter::nearest;
        };
        switch (id) {
        case SPointClamp:
            point();
            sd.mip = conduit::filter::nearest;
            break;
        case SLinearClamp:
            break;
        case SLinearRepeat:
            sd.u = sd.v = sd.w = conduit::address_mode::repeat;
            break;
        case SPointRepeat:
            point();
            sd.mip = conduit::filter::nearest;
            sd.u = sd.v = sd.w = conduit::address_mode::repeat;
            break;
        case SAtlas:
            point();
            sd.u = sd.v = sd.w = conduit::address_mode::repeat;
            break;
        case SCompareLinear:
            sd.compare = true;
            sd.compare_op = conduit::compare_op::less_equal;
            sd.mip = conduit::filter::nearest;
            break;
        case SComparePoint:
            point();
            sd.mip = conduit::filter::nearest;
            sd.compare = true;
            sd.compare_op = conduit::compare_op::less_equal;
            break;
        }
        slot = gpu.Dev().create_sampler(sd);
        return slot;
    }

    bool JavaPack::CreateLayouts() {
        conduit::device& dev = gpu.Dev();
        std::vector<conduit::bind_layout_entry> entries;
        for (uint32_t s = 0; s < kTextureSlots; s++) {
            entries.push_back({s * 2, conduit::binding_type::sampled_texture,
                               conduit::shader_stage::fragment | conduit::shader_stage::vertex, 1,
                               conduit::texture_dim::tex2d, true});
            entries.push_back({s * 2 + 1, conduit::binding_type::sampler,
                               conduit::shader_stage::fragment | conduit::shader_stage::vertex, 1,
                               conduit::texture_dim::tex2d, true});
        }
        for (auto& e : entries)
            e.stages = conduit::shader_stage::all;
        conduit::bind_layout_desc bl;
        bl.entries = entries;
        bl.name = "java pack textures";
        textureLayout = dev.create_bind_layout(bl);

        std::vector<conduit::bind_layout_entry> imageEntries, bufferEntries;
        for (uint32_t i = 0; i < kImageSlots; i++)
            imageEntries.push_back({i, conduit::binding_type::storage_texture_rw, conduit::shader_stage::all,
                                    1, conduit::texture_dim::tex2d, false});
        for (uint32_t i = 0; i < kSsboSlots; i++)
            bufferEntries.push_back({i, conduit::binding_type::storage_buffer_rw, conduit::shader_stage::all,
                                     1, conduit::texture_dim::tex2d, false});
        bl.entries = imageEntries;
        bl.name = "java pack images";
        imageLayout = dev.create_bind_layout(bl);
        bl.entries = bufferEntries;
        bl.name = "java pack buffers";
        bufferLayout = dev.create_bind_layout(bl);
        conduit::pipeline_layout_desc pl;
        pl.sets[0] = gpu.UniformLayout();
        pl.sets[1] = textureLayout;
        if (gpu.Api() != conduit::api::webgpu) {
            pl.sets[2] = imageLayout;
            pl.sets[3] = bufferLayout;
        }
        pl.name = "java pack";
        pipelineLayout = dev.create_pipeline_layout(pl);

        const QuadVertex verts[6] = {{0, 0, 0, 0, 0}, {1, 0, 0, 1, 0}, {1, 1, 0, 1, 1},
                                     {0, 0, 0, 0, 0}, {1, 1, 0, 1, 1}, {0, 1, 0, 0, 1}};
        quad = gpu.CreateStatic(verts, sizeof(verts), conduit::buffer_usage::vertex, "java pack quad");
        return textureLayout && imageLayout && bufferLayout && pipelineLayout && quad;
    }

    std::vector<std::string> JavaPack::ExtraFeatures() const {

        const conduit::api api = gpu.Api();
        if (api == conduit::api::vulkan || api == conduit::api::d3d12 || api == conduit::api::metal)
            return {"CUSTOM_IMAGES", "COMPUTE_SHADERS", "SSBO"};
        return {};
    }

    namespace {
        const char* VendorName(uint32_t vendorId, const std::string& adapterName) {
            switch (vendorId) {
            case 0x10DE:
                return "NVIDIA Corporation";
            case 0x1002:
                return "AMD";
            case 0x8086:
                return "Intel";
            case 0x106B:
                return "Apple";
            default:
                return adapterName.c_str();
            }
        }

        bool SupportedBackend(conduit::api api) {
            return api == conduit::api::vulkan || api == conduit::api::d3d12 || api == conduit::api::d3d11 ||
                   api == conduit::api::metal || api == conduit::api::gles ||
                   (api == conduit::api::webgpu && jshader::WebGpuTranslatorAvailable());
        }

        int WorkerCount() {
            return static_cast<int>(
                WorkerOverride(std::getenv("PERLIN_SHADER_THREADS"), DefaultRenderWorkers().assets, 1, 16));
        }

        class LoadTimer {
        public:
            void Lap(const char* what) const {
                if (!enabled)
                    return;
                const auto elapsed = std::chrono::steady_clock::now() - start;
                std::fprintf(stderr, "[jshader] load %s: %lld ms\n", what,
                             static_cast<long long>(
                                 std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
            }

        private:
            std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
            bool enabled = std::getenv("JSHADER_TRACE") != nullptr;
        };
    }

    bool JavaPack::Fail(std::string& error, std::string message) {
        error = std::move(message);
        lastError = error;
        return false;
    }

    bool JavaPack::OpenInstance(const Config& cfg, std::string& error) {
        auto source = jshader::OpenPack(cfg.path);
        if (!source)
            return Fail(error, "could not open shader pack '" + cfg.path + "'");
        path = cfg.path;
        blockName = cfg.blockName;
        blockEmission = cfg.blockEmission;
        jshader::EngineEnvironment env;
        const conduit::adapter_info& adapter = gpu.Dev().caps().adapter;
        env.renderer = adapter.name;
        env.vendor = VendorName(adapter.vendor_id, adapter.name);
        env.features = jshader::BaseFeatureFlags();
        for (const std::string& f : ExtraFeatures())
            env.features.insert(f);
        instance = std::make_shared<jshader::ShaderPackInstance>(
            std::shared_ptr<jshader::PackSource>(std::move(source)), cfg.options,
            jshader::EngineMacros(260300, false, env));
        if (!instance->MissingFeatures().empty())
            return Fail(error, instance->FirstError());
        return true;
    }

    void JavaPack::ResetShadowState(const Config& cfg) {
        shadowResPatch = 0;
        shadowInterval = std::clamp(cfg.shadowInterval, 1, 4);
        shadowSkipState = -1;
        prepassState = -1;
        tracker.ForgetShadow();
        shadowReuse = false;
        shadowCacheOn = cfg.shadowCache;
        shadowPartial = shadowCacheValid = false;
        if (cfg.shadowResolutionLimit >= 128 && config.shadowMapResolution > cfg.shadowResolutionLimit) {
            Log("jshader", "shadow map {} capped to {} for this gpu and shadow quality",
                config.shadowMapResolution, cfg.shadowResolutionLimit);
            config.shadowMapResolution = cfg.shadowResolutionLimit;
            shadowResPatch = cfg.shadowResolutionLimit;
        }
    }

    bool JavaPack::EnsurePlaceholderImage(const std::string& name, const std::string& type,
                                          const std::string& format) {
        if (imageSlotOf.contains(name))
            return true;
        if (images.size() >= 31)
            return false;
        Image img;
        img.info.name = name;
        img.info.clear = true;
        img.info.relative = false;
        img.info.dims = type.contains("3D") ? 3 : 2;
        img.info.width = img.info.height = img.info.depth = 1;
        std::string internal = format;
        if (internal.empty())
            internal = type.starts_with("uimage") ? "r32ui" : type.starts_with("iimage") ? "r32i" : "rgba16f";
        img.info.internalFormat = internal;
        img.format = ImageFormat(internal, img.integer);
        if (img.format == conduit::format::unknown)
            img.format = ImageFormat(type.starts_with("uimage")   ? "r32ui"
                                     : type.starts_with("iimage") ? "r32i"
                                                                  : "rgba16f",
                                     img.integer);
        img.dim = img.info.dims == 3 ? conduit::texture_dim::tex3d : conduit::texture_dim::tex2d;
        conduit::texture_desc td;
        td.dim = img.dim;
        td.format = img.format;
        td.width = td.height = 1;
        td.depth_or_layers = 1;
        td.usage = conduit::texture_usage::sampled | conduit::texture_usage::storage |
                   conduit::texture_usage::copy_dst;
        td.name = name.c_str();
        img.tex = gpu.Dev().create_texture(td);
        if (!img.tex)
            return false;
        gpu.SetState(img.tex, conduit::state::undefined);
        owned.push_back(img.tex);
        Log("jshader",
            "image {} is used by the pack but not declared for these settings; using a 1x1 placeholder",
            name.c_str());
        imageSlotOf[name] = static_cast<int>(images.size());
        images.push_back(std::move(img));
        return true;
    }

    void JavaPack::PlaceholdersForUndeclaredImages(const std::string& text) {
        for (const jshader::glsl::ImageDecl& decl : jshader::glsl::FindImageDeclarations(text)) {
            if (imageSlotOf.contains(decl.name))
                continue;
            std::string format = decl.layoutFirst;
            if (format == "binding" || format == "set" || format == "location")
                format.clear();
            EnsurePlaceholderImage(decl.name, decl.type, format);
        }
    }

    void JavaPack::RegisterConfiguredImages() {
        images.clear();
        imageSlotOf.clear();
        imageSamplerOf.clear();
        for (const jshader::CustomImage& info : config.images) {
            Image img;
            img.info = info;
            {
                const std::string q = jshader::ImageFormatQualifier(info.internalFormat);
                if (q == "rgba16i" || q == "rgba8i")
                    img.info.internalFormat = "rgba32i";
                else if (q == "rgba16ui" || q == "rgba8ui")
                    img.info.internalFormat = "rgba32ui";
                else if (q == "rg16i" || q == "rg8i")
                    img.info.internalFormat = "rg32i";
                else if (q == "rg16ui" || q == "rg8ui")
                    img.info.internalFormat = "rg32ui";
            }
            img.format = ImageFormat(img.info.internalFormat, img.integer);
            img.dim = info.dims == 3 ? conduit::texture_dim::tex3d : conduit::texture_dim::tex2d;
            if (img.format == conduit::format::unknown || info.dims == 1) {
                Log("jshader", "image {}: format {} / {}D is not supported", info.name.c_str(),
                    info.internalFormat.c_str(), info.dims);
                continue;
            }
            const int slot = static_cast<int>(images.size());
            imageSlotOf[info.name] = slot;
            if (!info.sampler.empty())
                imageSamplerOf[info.sampler] = slot;
            images.push_back(std::move(img));
        }
    }

    bool JavaPack::Load(const Config& cfg, std::string& error) {
        alphaCache.clear();
        const conduit::api api = gpu.Api();
        if (!SupportedBackend(api))
            return Fail(
                error,
                std::string(
                    "Java shader packs need the Vulkan, Direct3D 12, Direct3D 11, Metal, OpenGL ES or browser WebGPU (with shader translator) "
                    "renderer (this one is ") +
                    conduit::api_name(api) + ")");
        const LoadTimer timer;
        if (!OpenInstance(cfg, error))
            return false;
        timer.Lap("opened");
        instance->SetDimension(cfg.dimension);
        noSkyLight = cfg.dimension != "world0";
        name = instance->Name().empty() ? cfg.path : instance->Name();
        config = jshader::ParsePipelineConfig(*instance);
        ResetShadowState(cfg);
        timer.Lap("parsed config");

        RegisterConfiguredImages();
        setupDone = false;
        for (const std::string& problem : custom.Load(config.customUniformProps))
            Log("jshader", "custom uniform: {}", problem.c_str());
        table.SetCustom(&custom);
        if (api == conduit::api::webgpu) {
            // Keep the translator off the presentation thread, limit its memory
            // footprint and reject unsupported stages before switching renderers.
            if (!config.images.empty() || !config.bufferObjects.empty())
                return Fail(error, "WebGPU Java shaders do not support custom images or SSBOs yet");
            for (const auto& tex : config.textures)
                if (tex.sampler.starts_with("depthtex") || tex.sampler.starts_with("shadowtex") ||
                    tex.sampler == "gdepthtex" || tex.sampler == "shadow" || tex.sampler == "watershadow")
                    return Fail(
                        error, "WebGPU Java shaders cannot override depth samplers with custom textures yet");
            for (const std::string& program : UsageProgramNames()) {
                if (!instance->ProgramExists(program) || !instance->ProgramEnabled(program))
                    continue;
                const auto src = instance->Program(program);
                if (src && (!src->compute.empty() || !src->geometry.text.empty()))
                    return Fail(error,
                                program + ": WebGPU Java shaders do not support compute/geometry stages yet");
            }
            for (const std::string& program : instance->PassChain("setup"))
                if (instance->ProgramEnabled(program))
                    return Fail(error, "WebGPU Java shader setup stages are not supported yet");
        }
        pool.Start(api == conduit::api::webgpu ? std::min(2, WorkerCount()) : WorkerCount());
        if (!CreateLayouts())
            return Fail(error, "could not create the shader pack's bind layouts");
        timer.Lap("layouts");
        ScanUsage();
        if (api == conduit::api::webgpu && !images.empty())
            return Fail(error, "WebGPU Java shaders do not support storage images yet");
        timer.Lap("scanned");
        CreateStatic();
        timer.Lap("static");
        BuildBlockMap();
        timer.Lap("blocks");
        return true;
    }

    bool JavaPack::IsFullscreenPass(const std::string& progName) {
        static constexpr const char* kPassPrefixes[] = {"composite", "deferred",   "prepare", "final",
                                                        "begin",     "shadowcomp", "setup"};
        for (const char* prefix : kPassPrefixes)
            if (progName.starts_with(prefix))
                return true;
        return false;
    }

    std::string JavaPack::KeyFor(const std::string& n, bool toBackbuffer) const {
        return n + (toBackbuffer ? "#B" : "#O");
    }

    JavaPack::SamplerBind JavaPack::ResolveSampler(const jshader::RhiSampler& s) {
        SamplerBind b;
        b.slot = s.slot;
        b.shadow = s.shadow;
        b.name = s.name;
        const std::string& n = s.name;
        const auto numeric = [&](const char* prefix, int& out) {
            const size_t len = std::strlen(prefix);
            if (n.compare(0, len, prefix) != 0 || n.size() == len)
                return false;
            for (size_t i = len; i < n.size(); i++)
                if (!std::isdigit(static_cast<unsigned char>(n[i])))
                    return false;
            out = std::atoi(n.c_str() + len);
            return true;
        };
        int idx = 0;

        for (const std::string& prefix : {"@" + resolvingProgram, resolvingStage, std::string("*")})
            if (customAtlasKeys.contains(prefix + ":" + CanonicalSamplerName(n))) {
                b.kind = Kind::Atlas;
                return b;
            }
        if (const std::string key = "*:" + n; customTextures.contains(key)) {
            b.kind = Kind::Custom;
            b.customKey = key;
            return b;
        }
        if (const std::string key = "@" + resolvingProgram + ":" + CanonicalSamplerName(n);
            customTextures.contains(key)) {
            b.kind = Kind::Custom;
            b.customKey = key;
            return b;
        }
        if (const std::string key = resolvingStage + ":" + CanonicalSamplerName(n);
            customTextures.contains(key) && !(resolvingChain && CanonicalSamplerName(n) == "colortex0")) {
            b.kind = Kind::Custom;
            b.customKey = key;
            return b;
        }
        if (numeric("colortex", idx) && idx < jshader::kMaxColorTex) {
            b.kind = Kind::Color;
            b.index = idx;
        } else if (n == "gcolor") {
            b.kind = resolvingFullscreen ? Kind::Color : Kind::Atlas;
            b.index = 0;
        } else if (n == "gdepth") {
            b.kind = Kind::Color;
            b.index = 1;
        } else if (n.starts_with("gaux") && n.size() == 5 && n[4] >= '1' && n[4] <= '4') {
            b.kind = Kind::Color;
            b.index = 3 + (n[4] - '0');
        } else if (n == "depthtex0" || n == "gdepthtex") {
            b.kind = Kind::Depth;
            b.index = 0;
        } else if (n == "depthtex1") {
            b.kind = Kind::Depth;
            b.index = 1;
        } else if (n == "depthtex2") {
            b.kind = Kind::Depth;
            b.index = 2;
        } else if (n == "shadowtex0" || n == "shadowtex0HW" || n == "watershadow") {
            b.kind = Kind::ShadowDepth;
            b.index = 0;
        } else if (n == "shadowtex1" || n == "shadowtex1HW") {
            b.kind = Kind::ShadowDepth;
            b.index = 1;
        } else if (n == "shadow") {

            b.kind = Kind::ShadowDepth;
            b.index = resolvingWaterShadow ? 1 : 0;
        } else if (n == "shadowcolor0" || n == "shadowcolor") {
            b.kind = Kind::ShadowColor;
            b.index = 0;
        } else if (n == "shadowcolor1") {
            b.kind = Kind::ShadowColor;
            b.index = 1;
        } else if (n == "noisetex")
            b.kind = Kind::Noise;
        else if (n == "gtexture" || n == "tex" || n == "texture" || n == "iris_texture")
            b.kind = Kind::Atlas;
        else if (n == "lightmap" || n == "iris_lightmap")
            b.kind = Kind::Lightmap;
        else if (n == "normals")
            b.kind = Kind::Normals;
        else if (n == "specular")
            b.kind = Kind::Specular;
        else if (n == "iris_overlay")
            b.kind = Kind::Overlay;
        else if (const auto img = imageSamplerOf.find(n); img != imageSamplerOf.end()) {
            b.kind = Kind::Image;
            b.index = img->second;
        } else
            b.kind = Kind::Dummy;

        if (resolvingFullscreen && (b.kind == Kind::Atlas || b.kind == Kind::Dummy)) {
            b.kind = Kind::Color;
            b.index = 0;
        }
        return b;
    }

    std::vector<JavaPack::SamplerBind>
    JavaPack::ResolveAll(const std::string& progName, const std::vector<jshader::RhiSampler>& samplerList) {
        resolvingWaterShadow = false;
        resolvingStage = TextureStageOf(progName);
        resolvingProgram = progName;
        resolvingChain = resolvingStage == "composite" && progName != "composite";
        resolvingFullscreen = IsFullscreenPass(progName);
        for (const jshader::RhiSampler& s : samplerList)
            resolvingWaterShadow = resolvingWaterShadow || s.name == "watershadow";
        std::vector<SamplerBind> out;
        for (const jshader::RhiSampler& s : samplerList)
            out.push_back(ResolveSampler(s));
        return out;
    }

}
