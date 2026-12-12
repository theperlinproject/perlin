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
    void JavaPack::FillUniforms(Program& p, const jshader::PackDrawState& draw, bool perDrawOnly) {
        jshader::UniformTable::Context ctx;
        ctx.frame = &frameState;
        ctx.draw = &draw;
        float natural[96];
        for (UniformSlot& s : perDrawOnly ? p.drawSlots : p.frameSlots) {
            std::memset(natural, 0, sizeof(natural));
            int comps = 0;
            if (s.known) {
                if (!s.resolved) {
                    s.entry = table.Lookup(s.decl.name);
                    s.resolved = true;
                }
                if (s.entry)
                    comps = jshader::UniformTable::EvaluateLookup(s.entry, ctx, natural);
                else
                    table.Evaluate(s.decl.name, ctx, natural, comps);
            }
            float* dst = (perDrawOnly ? p.drawRegs : p.frameRegs).data() + s.decl.reg * 4;
            jshader::PackUniform(s.decl, natural, dst);
        }
    }

    bool JavaPack::BindUniforms(conduit::command_list& list, Program& p,
                                const jshader::PackDrawState& drawIn) {
        if (p.frameStamp != frameStamp) {
            p.frameStamp = frameStamp;
            p.haveDraw = false;
            p.uniformReady = false;
            p.uniformReuse.clear();
            FillUniforms(p, jshader::PackDrawState(), false);
            p.drawRegs = p.frameRegs;
        }
        if (p.anyPerDraw) {
            jshader::PackDrawState draw = drawIn;
            draw.alphaTestRef = p.alphaRef;
            if (!p.haveDraw || std::memcmp(&p.lastDraw, &draw, sizeof(jshader::PackDrawState)) != 0) {
                FillUniforms(p, draw, true);
                p.lastDraw = draw;
                p.haveDraw = true;
                p.uniformReady = false;
            }
        }
        if (p.uniformReady && p.uniformFrame == gpu.FrameNumber()) {
            list.set_bind_group(0, gpu.UniformGroup(p.uniformChunk),
                                std::span<const uint32_t>(&p.uniformOffset, 1));
            return true;
        }
        // Repeated material/entity states can recur in A/B/A order. Reuse exact
        // uniform bytes from this GPU frame, never a previous ring lifetime.
        const auto gpuFrame = gpu.FrameNumber();
        Program::UniformLocation cached{};
        if (p.anyPerDraw && p.uniformReuse.get(gpuFrame, p.drawRegs, cached)) {
            p.uniformFrame = gpuFrame;
            p.uniformChunk = cached.chunk;
            p.uniformOffset = cached.offset;
            p.uniformReady = true;
            list.set_bind_group(0, gpu.UniformGroup(cached.chunk),
                                std::span<const uint32_t>(&p.uniformOffset, 1));
            return true;
        }
        const uint64_t bytes = static_cast<uint64_t>(std::max(1, p.regs)) * 16;
        const RingSlice slice =
            gpu.Ring(bytes, std::max<uint32_t>(256, gpu.Caps().limits.uniform_buffer_alignment));
        if (!slice.data)
            return false;
        std::memcpy(slice.data, p.drawRegs.data(), static_cast<size_t>(bytes));
        const uint32_t offset = static_cast<uint32_t>(slice.offset);
        p.uniformFrame = gpu.FrameNumber();
        p.uniformChunk = slice.chunk;
        p.uniformOffset = offset;
        p.uniformReady = true;
        if (p.anyPerDraw)
            p.uniformReuse.put(gpuFrame, p.drawRegs, {slice.chunk, offset});
        list.set_bind_group(0, gpu.UniformGroup(slice.chunk), std::span<const uint32_t>(&offset, 1));
        return true;
    }

    conduit::bind_group_handle JavaPack::GroupFor(const PackSet& set) {
        conduit::bind_group_handle hot{};
        if (recentGroups.get(set, hot))
            return hot;
        const auto it = groups.find(set);
        if (it != groups.end()) {
            recentGroups.put(set, it->second);
            return it->second;
        }
        std::array<conduit::bind_group_entry, kTextureSlots * 2> entries{};
        for (uint32_t s = 0; s < kTextureSlots; s++) {
            auto& t = entries[s * 2];
            t.binding = s * 2;
            t.texture.texture = set.texture[s] ? set.texture[s] : gpu.White2D();
            t.texture.view_dim = set.texture[s] ? set.dim[s] : conduit::texture_dim::tex2d;
            auto& smp = entries[s * 2 + 1];
            smp.binding = s * 2 + 1;
            smp.sampler = SamplerFor(set.sampler[s]);
        }
        conduit::bind_group_desc gd;
        gd.layout = textureLayout;
        gd.entries = entries;
        gd.name = "java pack textures";
        const conduit::bind_group_handle g = gpu.Dev().create_bind_group(gd);
        if (g) {
            groups.emplace(set, g);
            recentGroups.put(set, g);
        }
        return g;
    }

    int JavaPack::ChooseSampler(const SamplerBind& s) const {
        switch (s.kind) {
        case Kind::Color:
            return config.color[static_cast<size_t>(s.index)].linear ? SLinearClamp : SPointClamp;
        case Kind::Depth:
            return SPointClamp;
        case Kind::ShadowDepth: {
            const size_t fi = s.index == 1 ? 1 : 0;
            if (s.shadow)
                return config.shadowFilterLinear[fi] ? SCompareLinear : SComparePoint;
            return config.shadowFilterLinear[fi] ? SLinearClamp : SPointClamp;
        }
        case Kind::ShadowColor:
            return config.shadowColorLinear[s.index] ? SLinearClamp : SPointClamp;
        case Kind::Noise:
            return noiseSampler;
        case Kind::Atlas:
            return textureOverride && overrideRepeat ? SPointRepeat : SAtlas;
        case Kind::Custom: {
            const auto it = customSamplers.find(s.customKey);
            return it != customSamplers.end() ? it->second : SLinearClamp;
        }
        case Kind::Image:

            return images[static_cast<size_t>(s.index)].integer ? SPointClamp : SLinearClamp;
        default:
            return SLinearClamp;
        }
    }

    std::string JavaPack::MergeHlslSamplers(const std::string& src,
                                            const std::vector<SamplerBind>& binds) const {
        return jshader::MergeHlslSamplers(src, [&](const std::string& texture, bool) -> std::string {
            for (const SamplerBind& b : binds)
                if (b.name == texture)
                    return b.kind == Kind::Atlas ? std::string("atlas") : std::to_string(ChooseSampler(b));
            return {};
        });
    }

    conduit::bind_group_handle JavaPack::Textures(conduit::command_list& list, Program& p,
                                                  const std::vector<conduit::texture_handle>& attached) {
        PackSet set;
        set.texture.fill(white);
        set.sampler.fill(SLinearClamp);
        set.dim.fill(conduit::texture_dim::tex2d);
        const auto isAttached = [&](conduit::texture_handle t) {
            return std::ranges::find(attached, t) != attached.end();
        };
        for (const SamplerBind& s : p.samplers) {
            conduit::texture_handle t = white;
            const int smp = ChooseSampler(s);
            switch (s.kind) {
            case Kind::Color: {
                const Buffer& b = bufs[static_cast<size_t>(s.index)];
                t = b.used ? b.tex[b.cur] : blackTex;
                break;
            }
            case Kind::Depth:
                t = depthTexUsed[s.index] ? depth[s.index] : depth[0];
                break;
            case Kind::ShadowDepth: {
                const conduit::texture_handle depthTex =
                    s.index == 1 && shadowDepthNoTranslucents ? shadowDepthNoTranslucents : shadowDepth;
                t = depthTex ? depthTex : (gpu.Api() == conduit::api::webgpu ? depth[0] : white);
                break;
            }
            case Kind::ShadowColor:
                t = shadowColor[s.index] ? shadowColor[s.index] : white;
                break;
            case Kind::Noise:
                t = noise;
                break;
            case Kind::Atlas:
                if (textureOverride)
                    t = textureOverride;
                else if (atlas)
                    t = atlas;
                break;
            case Kind::Lightmap:
                if (lightmapTex)
                    t = lightmapTex;
                break;
            case Kind::Normals:
                t = flatNormal;
                break;
            case Kind::Specular:
            case Kind::Overlay:
                t = blackTex;
                break;
            case Kind::Custom: {
                t = customTextures[s.customKey];
                const auto dim = customDims.find(s.customKey);
                set.dim[static_cast<size_t>(s.slot)] =
                    dim != customDims.end() ? dim->second : conduit::texture_dim::tex2d;
                break;
            }
            case Kind::Image: {
                const Image& img = images[static_cast<size_t>(s.index)];
                t = img.tex;
                set.dim[static_cast<size_t>(s.slot)] = img.dim;
                break;
            }
            case Kind::Dummy:
                break;
            }
            if (t && isAttached(t)) {

                if (trace)
                    std::fprintf(stderr, "[jshader] %s samples %s while drawing to it\n",
                                 p.source ? p.source->name.c_str() : "?", s.name.c_str());
                t = FeedbackCopy(list, t);
            }
            if (!t) {
                t = white;
                set.dim[static_cast<size_t>(s.slot)] = conduit::texture_dim::tex2d;
            }
            set.texture[static_cast<size_t>(s.slot)] = t;
            set.sampler[static_cast<size_t>(s.slot)] = static_cast<uint8_t>(smp);
        }

        const auto stored = [&](conduit::texture_handle t) {
            for (int slot : p.imageSlots)
                if (images[static_cast<size_t>(slot)].tex == t)
                    return true;
            return false;
        };
        static thread_local std::vector<Gpu::TextureTransition> transitions;
        transitions.clear();
        bool sawWhite = false;
        for (const auto texture : set.texture) {
            if (!texture)
                continue;
            if (texture == white) {
                if (sawWhite)
                    continue;
                sawWhite = true;
            }
            if (!stored(texture))
                AppendPackRead(transitions, texture, conduit::state::shader_read);
        }
        for (int slot : p.imageSlots)
            if (images[static_cast<size_t>(slot)].tex)
                transitions.push_back({images[static_cast<size_t>(slot)].tex, conduit::state::shader_write});
        gpu.TransitionBatch(list, transitions);
        return GroupFor(set);
    }

    bool JavaPack::CreateStorage() {
        conduit::device& dev = gpu.Dev();
        constexpr conduit::texture_usage kImage = conduit::texture_usage::sampled |
                                                  conduit::texture_usage::storage |
                                                  conduit::texture_usage::copy_dst;
        uint64_t zero = 256;
        for (Image& img : images) {
            if (img.colorBuffer >= 0)
                continue;
            const jshader::CustomImage& info = img.info;
            img.w = info.relative
                        ? std::max(1u, static_cast<uint32_t>(static_cast<float>(width) * info.relativeWidth))
                        : static_cast<uint32_t>(info.width);
            img.h =
                info.relative
                    ? std::max(1u, static_cast<uint32_t>(static_cast<float>(height) * info.relativeHeight))
                    : static_cast<uint32_t>(info.height);
            img.d = img.dim == conduit::texture_dim::tex3d ? static_cast<uint32_t>(info.depth) : 1u;
            conduit::texture_desc td;
            td.dim = img.dim;
            td.format = img.format;
            td.width = img.w;
            td.height = img.h;
            td.depth_or_layers = img.d;
            td.usage = kImage;
            td.name = info.name.c_str();
            img.tex = dev.create_texture(td);
            if (!img.tex) {
                Log("jshader", "image {} ({}x{}x{}) could not be created", info.name.c_str(), img.w, img.h,
                    img.d);
                continue;
            }
            gpu.SetState(img.tex, conduit::state::undefined);
            owned.push_back(img.tex);
            const uint64_t pitch =
                (static_cast<uint64_t>(img.w) * conduit::get_format_info(img.format).bytes_per_block + 255) &
                ~uint64_t(255);
            zero = std::max(zero, pitch * img.h * img.d);
        }

        conduit::texture_desc dd;
        dd.format = conduit::format::rgba8_unorm;
        dd.usage = conduit::texture_usage::storage | conduit::texture_usage::sampled;
        dd.name = "pack dummy image";
        dummyStorage = dev.create_texture(dd);
        if (dummyStorage) {
            gpu.SetState(dummyStorage, conduit::state::undefined);
            owned.push_back(dummyStorage);
        }
        conduit::buffer_desc bd;
        bd.usage = conduit::buffer_usage::storage | conduit::buffer_usage::copy_dst;
        for (const jshader::BufferObject& b : config.bufferObjects) {
            bd.size =
                b.relative
                    ? std::max<uint64_t>(16, static_cast<uint64_t>(static_cast<double>(b.size) *
                                                                   (width * b.scaleX) * (height * b.scaleY)))
                    : std::max<uint64_t>(16, b.size);
            bd.name = "pack ssbo";
            ssbo[static_cast<size_t>(b.index)] = dev.create_buffer(bd);
            zero = std::max(zero, bd.size);
        }
        bd.size = 256;
        bd.name = "pack dummy ssbo";
        dummySsbo = dev.create_buffer(bd);
        conduit::buffer_desc zd;
        zd.size = zero;
        zd.usage = conduit::buffer_usage::copy_src | conduit::buffer_usage::copy_dst;
        zd.name = "pack zeroes";
        zeroBuffer = dev.create_buffer(zd);
        zeroBytes = zero;
        storageFresh = true;
        if (!dummyStorage || !dummySsbo || !zeroBuffer)
            return false;
        std::vector<conduit::bind_group_entry> entries;
        for (uint32_t i = 0; i < kSsboSlots; i++) {
            conduit::bind_group_entry e;
            e.binding = i;
            e.buffer.buffer = ssbo[i] ? ssbo[i] : dummySsbo;
            entries.push_back(e);
        }
        conduit::bind_group_desc gd;
        gd.layout = bufferLayout;
        gd.entries = entries;
        gd.name = "java pack buffers";
        bufferGroup = dev.create_bind_group(gd);
        return static_cast<bool>(bufferGroup);
    }

    void JavaPack::ClearImages(conduit::command_list& list, bool all) {
        if (!zeroBuffer)
            return;
        if (storageFresh) {
            list.barrier(
                conduit::buffer_barrier{zeroBuffer, conduit::state::undefined, conduit::state::copy_dst});
            list.fill_buffer(zeroBuffer, 0, zeroBytes, 0);
            list.barrier(
                conduit::buffer_barrier{zeroBuffer, conduit::state::copy_dst, conduit::state::copy_src});
            for (conduit::buffer_handle b : ssbo) {
                if (!b)
                    continue;
                const conduit::buffer_desc* d = gpu.Dev().get_desc(b);
                list.barrier(conduit::buffer_barrier{b, conduit::state::undefined, conduit::state::copy_dst});
                if (d)
                    list.copy_buffer(b, 0, zeroBuffer, 0, std::min(d->size, zeroBytes));
                list.barrier(
                    conduit::buffer_barrier{b, conduit::state::copy_dst, conduit::state::shader_write});
            }
            list.barrier(
                conduit::buffer_barrier{dummySsbo, conduit::state::undefined, conduit::state::shader_write});
            gpu.Transition(list, dummyStorage, conduit::state::shader_write);
        }
        for (Image& img : images) {
            if (img.colorBuffer >= 0 || !img.tex || !(all || storageFresh || img.info.clear))
                continue;
            gpu.Transition(list, img.tex, conduit::state::copy_dst);
            conduit::buffer_texture_copy c;
            c.buffer_row_pitch = static_cast<uint32_t>(
                (static_cast<uint64_t>(img.w) * conduit::get_format_info(img.format).bytes_per_block + 255) &
                ~uint64_t(255));
            c.width = img.w;
            c.height = img.h;
            c.depth = img.d;
            list.copy_buffer_to_texture(img.tex, zeroBuffer,
                                        std::span<const conduit::buffer_texture_copy>(&c, 1));
            gpu.Transition(list, img.tex, conduit::state::shader_read);
        }
        storageFresh = false;
    }

    conduit::bind_group_handle JavaPack::ImageGroup(uint32_t mask) {
        const auto it = imageGroups.find(mask);
        if (it != imageGroups.end())
            return it->second;
        std::vector<conduit::bind_group_entry> entries;
        for (uint32_t i = 0; i < kImageSlots; i++) {
            conduit::bind_group_entry e;
            e.binding = i;
            const bool used = (mask >> i) & 1u && i < images.size() && images[i].tex;
            e.texture.texture = used ? images[i].tex : dummyStorage;
            e.texture.view_dim = used ? images[i].dim : conduit::texture_dim::tex2d;
            entries.push_back(e);
        }
        conduit::bind_group_desc gd;
        gd.layout = imageLayout;
        gd.entries = entries;
        gd.name = "java pack images";
        const conduit::bind_group_handle g = gpu.Dev().create_bind_group(gd);
        imageGroups.emplace(mask, g);
        return g;
    }

    void JavaPack::BindStorage(conduit::command_list& list, const Program& p) {
        if (gpu.Api() == conduit::api::webgpu)
            return;
        const conduit::bind_group_handle g = ImageGroup(p.imageMask);
        if (g)
            list.set_bind_group(2, g);
        if (bufferGroup)
            list.set_bind_group(3, bufferGroup);
    }

    void JavaPack::StorageBarrier(conduit::command_list& list, const Program& p) {
        for (int slot : p.imageSlots)
            if (images[static_cast<size_t>(slot)].tex)
                list.uav_barrier(images[static_cast<size_t>(slot)].tex);
        if (!config.bufferObjects.empty())
            for (conduit::buffer_handle b : ssbo)
                if (b)
                    list.uav_barrier(b);
    }

    JavaPack::Program* JavaPack::GetCompute(const std::string& progName, size_t index) {
        if (gpu.Api() == conduit::api::webgpu)
            return nullptr;
        static const char* const skip = std::getenv("JSHADER_SKIP");
        if (skip &&
            (" " + std::string(skip) + " ").contains(" " + progName + ":" + std::to_string(index) + " "))
            return nullptr;
        const std::string key = "cs:" + progName + ":" + std::to_string(index);
        const auto ready = programs.find(key);
        if (ready != programs.end())
            return ready->second->valid ? ready->second.get() : nullptr;
        auto it = pending.find(key);
        if (it == pending.end()) {
            const std::shared_ptr<jshader::ProgramSource> source = instance->Program(progName);
            if (!source || index >= source->compute.size()) {
                programs[key] = std::make_unique<Program>();
                return nullptr;
            }
            jshader::TransformOptions opts;
            opts.macros = instance->EngineMacros();
            opts.preprocess = jshader::PreprocessGlsl;
            opts.zeroToOneDepth = true;
            opts.splitSamplers = true;
            opts.explicitLod = true;
            PlaceholdersForUndeclaredImages(source->compute[index].text);
            for (const auto& [imgName, slot] : imageSlotOf) {
                opts.imageSlots[imgName] = slot;
                opts.imageFormats[imgName] =
                    jshader::ImageFormatQualifier(images[static_cast<size_t>(slot)].info.internalFormat);
            }
            const conduit::api api = gpu.Api();
            const jshader::RhiShaderKind kind = (api == conduit::api::vulkan || api == conduit::api::gles)
                                                    ? jshader::RhiShaderKind::SpirV
                                                : api == conduit::api::d3d12  ? jshader::RhiShaderKind::Dxbc
                                                : api == conduit::api::webgpu ? jshader::RhiShaderKind::Wgsl
                                                : api == conduit::api::metal  ? jshader::RhiShaderKind::Msl
                                                                              : jshader::RhiShaderKind::Hlsl;
            const jshader::DxbcCompiler dxbc = jshader::SystemDxbcCompiler();
            auto computeText = source->compute[index];
            if (shadowResPatch > 0)
                PatchShadowResolution(computeText.text, shadowResPatch);
            auto fut = pool.Submit([text = std::move(computeText), opts, kind, dxbc]() {
                auto c = std::make_shared<Converted>();
                c->isCompute = true;
                c->computeTransform = jshader::TransformCompute(text, opts);
                if (!c->computeTransform.ok()) {
                    c->error = c->computeTransform.stage.error;
                    return c;
                }
                c->computeProgram = jshader::BuildRhiCompute(c->computeTransform, kind, dxbc);
                c->ok = c->computeProgram.ok;
                if (!c->ok)
                    c->error = c->computeProgram.error;
                return c;
            });
            it = pending.emplace(key, fut).first;
        }
        if (it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return nullptr;
        const std::shared_ptr<Converted> c = it->second.get();
        pending.erase(it);
        if (!c->ok) {
            Log("jshader", "compute {} #{} failed: {}", progName, index, c->error.substr(0, 1500));
            if (lastError.empty())
                lastError = progName + ".csh: " + c->error.substr(0, 300);
            programs[key] = std::make_unique<Program>();
            return nullptr;
        }
        if (const char* dump = std::getenv("JSHADER_DUMP"))
            if (progName == dump)
                std::fprintf(stderr, "---- %s compute\n%s\n", progName.c_str(),
                             c->computeTransform.stage.glsl.c_str());
        return FinishCompute(key, progName, *c);
    }

    JavaPack::Program* JavaPack::FinishCompute(const std::string& key, const std::string& progName,
                                               const Converted& c) {
        auto p = std::make_unique<Program>();
        p->compute = true;
        p->dispatch = c.computeTransform;
        const jshader::RhiCompute& rc = c.computeProgram;
        conduit::shader_desc sd;
        sd.format = rc.kind == jshader::RhiShaderKind::Wgsl    ? conduit::shader_format::wgsl
                    : rc.kind == jshader::RhiShaderKind::SpirV ? conduit::shader_format::spirv
                    : rc.kind == jshader::RhiShaderKind::Dxbc  ? conduit::shader_format::dxbc
                    : rc.kind == jshader::RhiShaderKind::Msl   ? conduit::shader_format::msl
                                                               : conduit::shader_format::hlsl;
        sd.name = progName.c_str();
        if (sd.format == conduit::shader_format::msl)
            sd.entry = "main0";
        sd.stage = conduit::shader_stage::compute;
        std::vector<uint8_t> csCode = rc.code;
        if (sd.format == conduit::shader_format::hlsl && gpu.Api() == conduit::api::d3d11) {
            const std::string merged = MergeHlslSamplers(std::string(rc.code.begin(), rc.code.end()),
                                                         ResolveAll(progName, rc.samplers));
            csCode.assign(merged.begin(), merged.end());
        }
        sd.code = csCode;
        p->cs = gpu.Dev().create_shader(sd);
        p->valid = static_cast<bool>(p->cs);
        for (const std::string& img : rc.images)
            if (!imageSlotOf.contains(img))
                for (const jshader::SamplerDecl& s : c.computeTransform.stage.samplers)
                    if (s.image && s.name == img)
                        EnsurePlaceholderImage(img, s.type, s.imageFormat);
        FillProgramResources(*p, progName, rc.samplers, rc.images, c.computeTransform.stage.uniforms,
                             rc.uniformRegs);
        if (p->valid) {
            conduit::compute_pipeline_desc cd;
            cd.compute = p->cs;
            cd.layout = pipelineLayout;
            cd.name = progName.c_str();
            p->computePipeline = gpu.Dev().create_compute_pipeline(cd);
            p->valid = static_cast<bool>(p->computePipeline);
        }
        Program* raw = p.get();
        programs[key] = std::move(p);
        return raw;
    }

    bool JavaPack::RunCompute(conduit::command_list& list, const std::string& progName, uint32_t renderW,
                              uint32_t renderH) {
        const std::shared_ptr<jshader::ProgramSource> source = instance->Program(progName);
        if (!source)
            return true;
        bool allReady = true;
        for (size_t i = 0; i < source->compute.size(); i++) {
            const std::string key = "cs:" + progName + ":" + std::to_string(i);
            Program* p = GetCompute(progName, i);
            if (!p) {

                if (pending.contains(key))
                    allReady = false;
                continue;
            }
            const conduit::bind_group_handle textures = Textures(list, *p, {});
            if (!textures)
                continue;
            list.set_pipeline(p->computePipeline);
            jshader::PackDrawState d;
            d.viewHeight = static_cast<int>(renderH);
            if (!BindUniforms(list, *p, d))
                continue;
            list.set_bind_group(1, textures);
            BindStorage(list, *p);
            const jshader::ComputeResult& cr = p->dispatch;
            uint32_t groups[3] = {1, 1, 1};
            if (cr.fixedGroups) {
                for (int a = 0; a < 3; a++)
                    groups[a] = cr.workGroups[a];
            } else {
                const float sx = static_cast<float>(renderW) * cr.workGroupsRender[0];
                const float sy = static_cast<float>(renderH) * cr.workGroupsRender[1];
                groups[0] = std::max(1u, (static_cast<uint32_t>(std::ceil(sx)) + cr.localSize[0] - 1) /
                                             cr.localSize[0]);
                groups[1] = std::max(1u, (static_cast<uint32_t>(std::ceil(sy)) + cr.localSize[1] - 1) /
                                             cr.localSize[1]);
            }
            const uint32_t limit = 65535;
            if (groups[0] && groups[1] && groups[2] && groups[0] <= limit && groups[1] <= limit &&
                groups[2] <= limit)
                list.dispatch(groups[0], groups[1], groups[2]);
            StorageBarrier(list, *p);
            if (trace)
                std::fprintf(stderr, "[jshader] compute %s #%zu groups %ux%ux%u\n", progName.c_str(), i,
                             groups[0], groups[1], groups[2]);
        }
        return allReady;
    }

}
