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
    namespace pack_detail {
        bool IdentChar(char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
        }

        void PatchShadowResolution(std::string& text, int res) {
            static constexpr std::string_view kName = "shadowMapResolution";
            const std::string value = std::to_string(res);
            size_t at = 0;
            while ((at = text.find(kName, at)) != std::string::npos) {
                const size_t end = at + kName.size();
                if ((at > 0 && IdentChar(text[at - 1])) || (end < text.size() && IdentChar(text[end]))) {
                    at = end;
                    continue;
                }
                size_t lineStart = text.rfind('\n', at);
                lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
                const std::string_view head(text.data() + lineStart, at - lineStart);
                const size_t constAt = head.find("const");
                const size_t intAt = head.find("int");
                size_t eq = end;
                while (eq < text.size() && (text[eq] == ' ' || text[eq] == '\t'))
                    eq++;
                const size_t semi = text.find(';', eq);
                const size_t newline = text.find('\n', eq);
                if (constAt == std::string_view::npos || intAt == std::string_view::npos ||
                    eq >= text.size() || text[eq] != '=' || semi == std::string::npos ||
                    (newline != std::string::npos && newline < semi)) {
                    at = end;
                    continue;
                }
                text.replace(eq + 1, semi - eq - 1, " " + value);
                at = eq + 1 + value.size() + 1;
            }
        }

        std::string CanonicalSamplerName(const std::string& n) {
            static const std::pair<const char*, const char*> table[] = {
                {"gcolor", "colortex0"},    {"gdepth", "colortex1"}, {"gnormal", "colortex2"},
                {"composite", "colortex3"}, {"gaux1", "colortex4"},  {"gaux2", "colortex5"},
                {"gaux3", "colortex6"},     {"gaux4", "colortex7"}};
            for (const auto& e : table)
                if (n == e.first)
                    return e.second;
            return n;
        }

    }
    void JavaPack::FillProgramResources(Program& p, const std::string& progName,
                                        const std::vector<jshader::RhiSampler>& samplerList,
                                        const std::vector<std::string>& imageNames,
                                        const std::vector<jshader::UniformDecl>& uniforms, int regs) {
        p.regs = regs;
        resolvingWaterShadow = false;
        resolvingStage = TextureStageOf(progName);
        resolvingProgram = progName;
        resolvingChain = resolvingStage == "composite" && progName != "composite";
        resolvingFullscreen = IsFullscreenPass(progName);
        for (const jshader::RhiSampler& s : samplerList)
            resolvingWaterShadow = resolvingWaterShadow || s.name == "watershadow";
        for (const jshader::RhiSampler& s : samplerList) {
            if (s.slot >= static_cast<int>(kTextureSlots)) {
                Log("jshader", "{}: sampler '{}' needs slot {} (only {} exist)", progName.c_str(),
                    s.name.c_str(), s.slot, kTextureSlots);
                p.valid = false;
                continue;
            }
            p.samplers.push_back(ResolveSampler(s));
        }
        for (const std::string& img : imageNames) {
            const auto it = imageSlotOf.find(img);
            if (it == imageSlotOf.end()) {
                Log("jshader", "{}: image '{}' has no texture", progName.c_str(), img.c_str());
                p.valid = false;
                continue;
            }
            p.imageSlots.push_back(it->second);
            p.imageMask |= 1u << it->second;
        }
        if (p.regs > 256) {
            Log("jshader", "{}: {} uniform registers (limit 256)", progName.c_str(), p.regs);
            p.valid = false;
        }
        for (const jshader::UniformDecl& d : uniforms) {
            UniformSlot slot;
            slot.decl = d;
            slot.known = table.Known(d.name);
            static const std::set<std::string> perDraw = {"entityColor",      "entityId",
                                                          "blockEntityId",    "currentRenderedItemId",
                                                          "renderStage",      "alphaTestRef",
                                                          "modelViewMatrix",  "modelViewMatrixInverse",
                                                          "projectionMatrix", "projectionMatrixInverse",
                                                          "normalMatrix",     "textureMatrix"};
            slot.perDraw = d.name.starts_with("iris_") || perDraw.contains(d.name);
            if (!slot.known && loggedMissing.insert(progName + ":" + d.name).second)
                Log("jshader", "{}: unknown uniform '{}' (left at 0)", progName.c_str(), d.name.c_str());
            p.anyPerDraw = p.anyPerDraw || slot.perDraw;
            (slot.perDraw ? p.drawSlots : p.frameSlots).push_back(std::move(slot));
        }
        p.frameRegs.assign(static_cast<size_t>(std::max(1, p.regs)) * 4, 0.0f);
        p.drawRegs = p.frameRegs;
    }

    JavaPack::Program* JavaPack::Finish(const std::string& key, const std::string& progName,
                                        const Converted& c, std::shared_ptr<jshader::ProgramSource> source) {
        auto p = std::make_unique<Program>();
        p->source = std::move(source);
        const jshader::RhiProgram& rp = c.program;
        const conduit::shader_format format =
            rp.kind == jshader::RhiShaderKind::SpirV  ? conduit::shader_format::spirv
            : rp.kind == jshader::RhiShaderKind::Dxbc ? conduit::shader_format::dxbc
            : rp.kind == jshader::RhiShaderKind::Wgsl ? conduit::shader_format::wgsl
            : rp.kind == jshader::RhiShaderKind::Msl  ? conduit::shader_format::msl
                                                      : conduit::shader_format::hlsl;
        conduit::shader_desc sd;
        sd.format = format;
        sd.name = progName.c_str();
        if (format == conduit::shader_format::msl)
            sd.entry = "main0";
        std::vector<uint8_t> vsCode = rp.vertex, fsCode = rp.fragment;

        static const char* viaHlsl = std::getenv("JSHADER_VIA_HLSL");
        const bool d3d11Samplers =
            gpu.Api() == conduit::api::d3d11 || (viaHlsl && std::string(viaHlsl) == "11");
        if (format == conduit::shader_format::hlsl && d3d11Samplers) {
            const std::vector<SamplerBind> binds = ResolveAll(progName, rp.samplers);
            for (std::vector<uint8_t>* code : {&vsCode, &fsCode}) {
                const std::string merged = MergeHlslSamplers(std::string(code->begin(), code->end()), binds);
                code->assign(merged.begin(), merged.end());
            }
        }
        sd.stage = conduit::shader_stage::vertex;
        sd.code = vsCode;
        p->vs = gpu.Dev().create_shader(sd);
        sd.stage = conduit::shader_stage::fragment;
        sd.code = fsCode;
        p->fs = gpu.Dev().create_shader(sd);
        p->valid = p->vs && p->fs;
        for (const std::string& img : rp.images)
            if (!imageSlotOf.contains(img))
                for (const jshader::StageResult* stage : {&c.transform.vertex, &c.transform.fragment})
                    for (const jshader::SamplerDecl& s : stage->samplers)
                        if (s.image && s.name == img)
                            EnsurePlaceholderImage(img, s.type, s.imageFormat);
        FillProgramResources(*p, progName, rp.samplers, rp.images, c.transform.uniforms, rp.uniformRegs);
        int maxLoc = -1;
        for (int l : c.transform.fragment.drawBuffers)
            maxLoc = std::max(maxLoc, l);
        const std::vector<int> none;
        const std::vector<int>& tag = p->source ? p->source->drawBuffers : none;
        for (int l = 0; l <= maxLoc; l++)
            p->attachments.push_back(l < static_cast<int>(tag.size()) ? tag[static_cast<size_t>(l)] : l);
        for (int l : c.transform.fragment.silentOutputs)
            if (l >= 0 && l < 32)
                p->silentMask |= 1u << l;
        Program* raw = p.get();
        programs[key] = std::move(p);
        return raw;
    }

    std::string JavaPack::AlphaFor(const std::string& progName, float defaultRef) const {

        char keyBuf[16];
        std::snprintf(keyBuf, sizeof(keyBuf), "|%g", static_cast<double>(defaultRef));
        std::string cacheKey = progName + keyBuf;
        if (auto it = alphaCache.find(cacheKey); it != alphaCache.end())
            return it->second;
        std::string result = ComputeAlpha(progName, defaultRef);
        alphaCache.emplace(std::move(cacheKey), result);
        return result;
    }

    std::string JavaPack::ComputeAlpha(const std::string& progName, float defaultRef) const {

        const jshader::ProgramConfig* pc = nullptr;
        if (instance) {
            if (auto src = instance->Program(progName); src && src->found && !src->sourceName.empty())
                pc = config.Find(src->sourceName);
        }
        if (!pc)
            pc = config.Find(progName);
        if (pc && pc->alpha.set) {
            if (pc->alpha.off)
                return {};
            char ref[32];
            std::snprintf(ref, sizeof(ref), "%.9g", static_cast<double>(pc->alpha.ref));
            switch (pc->alpha.func) {
            case 0x200:
                return "< -1.0e30";
            case 0x201:
                return std::string("< ") + ref;
            case 0x202:
                return std::string("== ") + ref;
            case 0x203:
                return std::string("<= ") + ref;
            case 0x205:
                return std::string("!= ") + ref;
            case 0x206:
                return std::string(">= ") + ref;
            case 0x207:
                return {};
            default:
                return std::string("> ") + ref;
            }
        }
        if (defaultRef < 0.0f)
            return {};
        char ref[32];
        std::snprintf(ref, sizeof(ref), "%.9g", static_cast<double>(defaultRef));
        return std::string("> ") + ref;
    }

    JavaPack::Program* JavaPack::GetProgram(const std::string& progName, bool toBackbuffer,
                                            const jshader::ExpandedSource* vs,
                                            const jshader::ExpandedSource* fs, conduit::format,
                                            const std::string& alpha) {
        static const char* const skip = std::getenv("JSHADER_SKIP");
        if (skip && (" " + std::string(skip) + " ").contains(" " + progName + " "))
            return nullptr;
        const std::string key = KeyFor(progName, toBackbuffer) + (alpha.empty() ? "" : "@" + alpha);
        const auto ready = programs.find(key);
        if (ready != programs.end())
            return ready->second->valid ? ready->second.get() : nullptr;
        std::shared_ptr<jshader::ProgramSource> source;
        if (!vs) {
            source = instance->Program(progName);
            if (!source || !source->found) {
                programs[key] = std::make_unique<Program>();
                return nullptr;
            }
        }
        auto it = pending.find(key);
        if (it == pending.end()) {
            jshader::ExpandedSource vertex, fragment;
            if (vs) {
                vertex = *vs;
                fragment = *fs;
            } else {
                vertex = source->vertex;
                fragment = source->fragment;
            }
            if (shadowResPatch > 0) {
                PatchShadowResolution(vertex.text, shadowResPatch);
                PatchShadowResolution(fragment.text, shadowResPatch);
            }
            jshader::TransformOptions opts;
            opts.macros = instance->EngineMacros();
            opts.preprocess = jshader::PreprocessGlsl;

            opts.availableAttribs = IsFullscreenPass(progName)
                                        ? jshader::AttribBit(jshader::kAttribPosition) |
                                              jshader::AttribBit(jshader::kAttribTexCoord0)
                                        : AttribMask();
            opts.zeroToOneDepth = true;
            opts.splitSamplers = true;
            opts.alphaTest = alpha;
            opts.dynamicLights = progName.starts_with("gbuffers") && !progName.starts_with("gbuffers_sky") &&
                                 !progName.starts_with("gbuffers_hand");
            opts.explicitLod = !progName.starts_with("gbuffers") && !progName.starts_with("shadow") &&
                               !progName.starts_with("hand") && !progName.starts_with("entity");

            opts.flipVertexY = !toBackbuffer;
            opts.flipFragCoordY = toBackbuffer;
            PlaceholdersForUndeclaredImages(vertex.text);
            PlaceholdersForUndeclaredImages(fragment.text);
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
            const jshader::RhiShaderKind kindUsed =
                api != conduit::api::webgpu &&
                        (std::getenv("JSHADER_FORCE_HLSL") || std::getenv("JSHADER_VIA_HLSL"))
                    ? jshader::RhiShaderKind::Hlsl
                    : kind;
            const jshader::DxbcCompiler dxbc = jshader::SystemDxbcCompiler();
            const std::filesystem::path cacheFile =
                program_cache::PathFor(vertex, fragment, opts, static_cast<int>(kindUsed));

            std::map<std::string, std::string> viaKeys;
            static const char* viaHlslEnv = std::getenv("JSHADER_VIA_HLSL");
            const bool via = viaHlslEnv && gpu.Api() == conduit::api::vulkan;
            if (via && std::string(viaHlslEnv) == "11") {
                std::vector<jshader::RhiSampler> names;
                const auto add = [&](const std::string& n) {
                    for (bool sh : {false, true}) {
                        jshader::RhiSampler r;
                        r.name = n;
                        r.shadow = sh;
                        names.push_back(r);
                    }
                };
                for (int i = 0; i < 16; i++)
                    add("colortex" + std::to_string(i));
                for (const char* n :
                     {"gcolor",       "gdepth",     "gnormal",   "composite",   "gaux1",       "gaux2",
                      "gaux3",        "gaux4",      "depthtex0", "depthtex1",   "depthtex2",   "gdepthtex",
                      "shadowtex0",   "shadowtex1", "shadow",    "watershadow", "shadowcolor", "shadowcolor0",
                      "shadowcolor1", "noisetex",   "tex",       "texture",     "gtexture",    "lightmap",
                      "normals",      "specular"})
                    add(n);
                for (const auto& [k, v] : customTextures)
                    add(k.substr(k.find(':') + 1));
                const std::vector<SamplerBind> binds = ResolveAll(progName, names);
                for (const SamplerBind& b : binds)
                    viaKeys[(b.shadow ? "S:" : "P:") + b.name] =
                        b.kind == Kind::Atlas ? std::string("atlas") : std::to_string(ChooseSampler(b));
            }
            auto fut = pool.Submit([vertex = std::move(vertex), fragment = std::move(fragment), opts,
                                    kind = kindUsed, dxbc, cacheFile, via, viaKeys]() {
                auto c = std::make_shared<Converted>();
                if (auto cached = via ? std::nullopt : program_cache::Load(cacheFile)) {
                    c->transform.uniforms = std::move(cached->uniforms);
                    c->transform.fragment.drawBuffers = std::move(cached->drawBuffers);
                    c->transform.fragment.silentOutputs = std::move(cached->silentOutputs);
                    c->program.ok = true;
                    c->program.kind = kind;
                    c->program.vertex = std::move(cached->vertex);
                    c->program.fragment = std::move(cached->fragment);
                    c->program.samplers = std::move(cached->samplers);
                    c->program.images = std::move(cached->images);
                    c->transform.fragment.samplers = std::move(cached->imageDecls);
                    c->program.uniformRegs = cached->uniformRegs;
                    c->ok = true;
                    if (std::getenv("JSHADER_TRACE"))
                        std::fprintf(stderr, "[jshader] program loaded from the cache\n");
                    return c;
                }
                c->transform = jshader::TransformProgram(vertex, fragment, opts);
                if (!c->transform.ok()) {
                    c->error =
                        c->transform.vertex.ok ? c->transform.fragment.error : c->transform.vertex.error;
                    return c;
                }
                c->program = jshader::BuildRhiProgram(c->transform, kind, dxbc);
                c->ok = c->program.ok;
                if (via && c->ok) {
                    for (auto [code, stage] : {std::pair{&c->program.vertex, jshader::Stage::Vertex},
                                               std::pair{&c->program.fragment, jshader::Stage::Fragment}}) {
                        std::string text(code->begin(), code->end());
                        if (!viaKeys.empty()) {
                            const std::string plain =
                                jshader::MergeHlslSamplers(text, [&](const std::string& t, bool cmp) {
                                    const auto it = viaKeys.find((cmp ? "S:" : "P:") + t);
                                    return it != viaKeys.end() ? it->second : std::string();
                                });
                            text = plain;
                        }
                        std::vector<uint32_t> spirv;
                        std::string log;
                        if (!jshader::HlslToSpirv(text, stage, spirv, log)) {
                            c->ok = false;
                            c->error = "hlsl for vulkan: " + log.substr(0, 800);
                            break;
                        }
                        code->assign(reinterpret_cast<const uint8_t*>(spirv.data()),
                                     reinterpret_cast<const uint8_t*>(spirv.data() + spirv.size()));
                    }
                    c->program.kind = jshader::RhiShaderKind::SpirV;
                }
                if (const char* dumpName = std::getenv("JSHADER_DUMP_HLSL")) {

                    const std::string base = dumpName;
                    std::ofstream(base + std::to_string(std::hash<std::string>()(fragment.text)) + ".ps.hlsl")
                        << c->program.fragmentSource;
                    std::ofstream(base + std::to_string(std::hash<std::string>()(fragment.text)) + ".vs.hlsl")
                        << c->program.vertexSource;
                }
                if (!c->ok) {
                    c->error = c->program.error;
                } else if (!via) {
                    program_cache::Program save;
                    save.uniforms = c->transform.uniforms;
                    save.drawBuffers = c->transform.fragment.drawBuffers;
                    save.silentOutputs = c->transform.fragment.silentOutputs;
                    save.samplers = c->program.samplers;
                    save.images = c->program.images;
                    for (const jshader::StageResult* stage : {&c->transform.vertex, &c->transform.fragment})
                        for (const jshader::SamplerDecl& s : stage->samplers)
                            if (s.image)
                                save.imageDecls.push_back(s);
                    save.uniformRegs = c->program.uniformRegs;
                    save.vertex = c->program.vertex;
                    save.fragment = c->program.fragment;
                    program_cache::Store(cacheFile, save);
                }
                return c;
            });
            it = pending.emplace(key, fut).first;
        }
        if (it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return nullptr;
        std::shared_ptr<Converted> c = it->second.get();
        if (!c->ok) {
            Log("jshader", "program {} failed: {}", progName, c->error.substr(0, 1500));
            if (const char* dump = std::getenv("JSHADER_DUMP"))
                if (progName == dump)
                    std::fprintf(stderr, "---- %s vertex (failed)\n%s\n---- fragment (failed)\n%s\n",
                                 progName.c_str(), c->transform.vertex.glsl.c_str(),
                                 c->transform.fragment.glsl.c_str());
            lastError = c->error;
            programs[key] = std::make_unique<Program>();
            return nullptr;
        }
        if (const char* dump = std::getenv("JSHADER_DUMP"))
            if (progName == dump)
                std::fprintf(stderr, "---- %s vertex\n%s\n---- fragment\n%s\n", progName.c_str(),
                             c->transform.vertex.glsl.c_str(), c->transform.fragment.glsl.c_str());
        Program* p = Finish(key, progName, *c, source);

        if (const size_t sp = alpha.find(' '); sp != std::string::npos)
            p->alphaRef = static_cast<float>(std::atof(alpha.c_str() + sp + 1));
        if (!p->valid) {
            if (gpu.Api() == conduit::api::webgpu)
                lastError = progName + ": could not create WGSL shader modules";
            Log("jshader", "program {} could not be created on this device", progName.c_str());
            return nullptr;
        }
        return p;
    }

    int JavaPack::WarmUp() {

        struct Want {
            const char* name;
            float alpha;
            bool back;
        };
        std::vector<Want> wants = {
            {"gbuffers_terrain_solid", -1.0f, false},
            {"gbuffers_terrain_cutout", 0.5f, false},
            {"gbuffers_water", 0.0001f, false},
            {"gbuffers_skybasic", -1.0f, false},
            {"gbuffers_skytextured", -1.0f, false},
            {"gbuffers_entities", -1.0f, false},
            {"gbuffers_entities", 0.1f, false},
            {"gbuffers_hand", 0.1f, false},
            {"gbuffers_entities_translucent", 0.1f, false},
            {"gbuffers_hand_water", 0.1f, false},
            {"gbuffers_spidereyes", 0.0001f, false},
            {"gbuffers_particles", 0.1f, false},
            {"gbuffers_particles_translucent", 0.1f, false},
            {"gbuffers_weather", 0.1f, false},
            {"gbuffers_block", 0.1f, false},
            {"gbuffers_block_translucent", 0.1f, false},
            {"gbuffers_damagedblock", 0.1f, false},
            {"gbuffers_armor_glint", 0.0001f, false},
            {"gbuffers_clouds", 0.1f, false},
            {"gbuffers_line", -1.0f, false},
            {"gbuffers_lightning", -1.0f, false},
        };
        if (config.shadowEnabled)
            for (const Want& w : std::initializer_list<Want>{{"shadow_solid", -1.0f, false},
                                                             {"shadow_cutout", 0.5f, false},
                                                             {"shadow_water", -1.0f, false},
                                                             {"shadow_entities", 0.1f, false},
                                                             {"shadow_block", 0.1f, false}})
                wants.push_back(w);
        std::vector<std::string> passNames;
        for (const char* base : {"begin", "prepare", "deferred", "composite", "shadowcomp"})
            for (const std::string& n : instance->PassChain(base))
                if (instance->ProgramEnabled(n) &&
                    (std::string(base) != "shadowcomp" || config.shadowEnabled))
                    passNames.push_back(n);
        for (const std::string& n : passNames)
            wants.push_back({n.c_str(), -2.0f, false});
        wants.push_back({"final", -2.0f, true});

        const auto started = std::chrono::steady_clock::now();
        int remaining = 0, done = 0, total = 0;
        std::string current;
        for (const Want& w : wants) {
            if (!instance->ProgramExists(w.name) && std::strcmp(w.name, "final") != 0) {

                const auto src = instance->Program(w.name);
                if (!src || !src->found)
                    continue;
            }
            const std::string alpha = w.back || w.alpha < -1.5f ? std::string() : AlphaFor(w.name, w.alpha);
            const std::string key = KeyFor(w.name, w.back) + (alpha.empty() ? "" : "@" + alpha);
            total++;
            if (programs.contains(key)) {
                done++;
                continue;
            }
            const bool overBudget =
                std::chrono::steady_clock::now() - started > std::chrono::milliseconds(12);
            if (!pending.contains(key) && overBudget) {
                remaining++;
                if (current.empty())
                    current = w.name;
                continue;
            }
            GetProgram(w.name, w.back, nullptr, nullptr, conduit::format::unknown, alpha);
            if (programs.contains(key)) {
                done++;
            } else {
                remaining++;
                if (current.empty())
                    current = w.name;
            }
        }
        if (gpu.Api() == conduit::api::webgpu) {
            const auto vs = MakeSource(kFullscreenVertex);
            for (const auto& [name, text] : {std::pair{"builtin_reverse_depth", kReverseDepthFragment},
                                             std::pair{"builtin_copy_color", kCopyColorFragment}}) {
                ++total;
                const auto fs = MakeSource(text);
                GetProgram(name, true, &vs, &fs);
                if (programs.contains(KeyFor(name, true)))
                    ++done;
                else {
                    ++remaining;
                    if (current.empty())
                        current = name;
                }
            }
        }
        {
            std::lock_guard lock(progressMutex);
            warmProgress.done = done;
            warmProgress.total = total;
            warmProgress.current = current;
        }
        return remaining;
    }

    JavaPack::WarmProgress JavaPack::Progress() const {
        std::lock_guard lock(progressMutex);
        return warmProgress;
    }

    bool JavaPack::TerrainUsable() {
        const std::string alpha = AlphaFor("gbuffers_terrain_solid", -1.0f);
        const auto it =
            programs.find(KeyFor("gbuffers_terrain_solid", false) + (alpha.empty() ? "" : "@" + alpha));
        return it != programs.end() && it->second->valid &&
               (gpu.Api() != conduit::api::webgpu || lastError.empty());
    }

    conduit::pipeline_handle JavaPack::PipelineFor(Program& p, const PipeState& st) {

        PipeKey k{};
        k.program = &p;
        uint8_t* b = k.bytes.data();
        *b++ = st.scene ? 1 : 0;
        *b++ = static_cast<uint8_t>(st.colorCount);
        *b++ = static_cast<uint8_t>(st.depth);
        *b++ = static_cast<uint8_t>((st.depthTest ? 1 : 0) | (st.depthWrite ? 2 : 0) | (st.blend ? 4 : 0) |
                                    (st.cull ? 8 : 0) | (st.firstTargetOnly ? 16 : 0) |
                                    (st.glintFallback ? 32 : 0));
        *b++ = static_cast<uint8_t>(st.depthOp);
        *b++ = static_cast<uint8_t>(st.src);
        *b++ = static_cast<uint8_t>(st.dst);
        *b++ = static_cast<uint8_t>(st.srcA);
        *b++ = static_cast<uint8_t>(st.dstA);
        *b++ = static_cast<uint8_t>(st.mask);
        for (uint32_t i = 0; i < st.colorCount && i < 8; i++)
            *b++ = static_cast<uint8_t>(st.colors[i]);
        *b++ = fragmentOverride ? 1 : 0;
        conduit::pipeline_handle recent;
        if (recentPipelines.get(k, recent))
            return recent;
        const auto it = pipelines.find(k);
        if (it != pipelines.end()) {
            recentPipelines.put(k, it->second);
            return it->second;
        }
        conduit::graphics_pipeline_desc gd;
        gd.vertex = p.vs;
        gd.fragment = fragmentOverride ? fragmentOverride : p.fs;
        gd.layout = pipelineLayout;
        using namespace jshader;
        if (st.scene) {
            gd.streams[0] = {kPackVertexBytes, conduit::vertex_step::vertex};
            gd.stream_count = 1;
            const conduit::vertex_attribute_desc attrs[] = {
                {static_cast<uint32_t>(kAttribPosition), 0, conduit::format::rgb32_float, kPos},
                {static_cast<uint32_t>(kAttribColor0), 0, conduit::format::rgba8_unorm, kColor},
                {static_cast<uint32_t>(kAttribTexCoord0), 0, conduit::format::rg32_float, kUv},
                {static_cast<uint32_t>(kAttribTexCoord5), 0, conduit::format::rg32_float, kLight},
                {static_cast<uint32_t>(kAttribNormal), 0, conduit::format::rgba16_float, kNormal},
                {static_cast<uint32_t>(kAttribTexCoord2), 0, conduit::format::rg32_float, kEntity},
                {static_cast<uint32_t>(kAttribTexCoord3), 0, conduit::format::rg32_float, kMid},
                {static_cast<uint32_t>(kAttribTexCoord4), 0, conduit::format::rgba16_float, kMidBlock},
                {static_cast<uint32_t>(kAttribTangent), 0, conduit::format::rgba16_float, kTangent}};
            for (const conduit::vertex_attribute_desc& a : attrs)
                gd.attributes[gd.attribute_count++] = a;
        } else {
            gd.streams[0] = {sizeof(QuadVertex), conduit::vertex_step::vertex};
            gd.stream_count = 1;
            gd.attributes[0] = {static_cast<uint32_t>(kAttribPosition), 0, conduit::format::rgb32_float, 0};
            gd.attributes[1] = {static_cast<uint32_t>(kAttribTexCoord0), 0, conduit::format::rg32_float, 12};
            gd.attribute_count = 2;
        }

        gd.raster.cull = st.cull ? conduit::cull_mode::back : conduit::cull_mode::none;
        gd.raster.front_face = conduit::front_face::counter_clockwise;
        gd.depth_stencil.depth_test = st.depthTest;
        gd.depth_stencil.depth_write = st.depthWrite;
        gd.depth_stencil.depth_compare = st.depthOp;
        if (gpu.Api() == conduit::api::webgpu) {
            uint32_t bytes = 0;
            if (st.colorCount <= conduit::max_color_targets)
                for (uint32_t i = 0; i < st.colorCount; ++i)
                    bytes += std::max(
                        8u, static_cast<uint32_t>(conduit::get_format_info(st.colors[i]).bytes_per_block));
            if (st.colorCount > gpu.Caps().limits.max_color_targets ||
                st.colorCount > conduit::max_color_targets ||
                bytes > gpu.Caps().limits.max_color_attachment_bytes_per_sample) {
                lastError = "shader pack exceeds WebGPU color attachment budget";
                pipelines.emplace(k, conduit::pipeline_handle{});
                return {};
            }
        }
        for (uint32_t i = 0; i < st.colorCount; i++) {
            gd.color_formats[i] = st.colors[i];
            conduit::blend_target& bt = gd.blend.targets[i];
            bt.enable = st.blend;
            bt.src_color = st.src;
            bt.dst_color = st.dst;
            bt.src_alpha = st.srcA;
            bt.dst_alpha = st.dstA;
            const bool protectedGlintTarget =
                st.glintFallback &&
                (i >= p.attachments.size() || !PackGlintWritesAttachment(false, p.attachments[i]));
            bt.write_mask = (p.silentMask >> i) & 1u || (st.firstTargetOnly && i > 0) || protectedGlintTarget
                                ? conduit::color_mask::none
                                : st.mask;
        }

        if (p.source && !st.glintFallback) {
            const std::string& n = p.source->sourceName.empty() ? p.source->name : p.source->sourceName;
            if (const jshader::ProgramConfig* pc = config.Find(n); pc && !pc->blendPerBuffer.empty())
                for (uint32_t i = 0; i < st.colorCount && i < p.attachments.size(); i++) {
                    const auto it = pc->blendPerBuffer.find(p.attachments[i]);
                    if (it == pc->blendPerBuffer.end() || !it->second.set)
                        continue;
                    conduit::blend_target& bt = gd.blend.targets[i];
                    bt.enable = !it->second.off;
                    if (bt.enable) {
                        bt.src_color = GlFactor(it->second.src);
                        bt.dst_color = GlFactor(it->second.dst);
                        bt.src_alpha = GlFactor(it->second.srcA);
                        bt.dst_alpha = GlFactor(it->second.dstA);
                    }
                }
        }
        gd.color_count = st.colorCount;
        gd.depth_format = st.depth;
        gd.name = "java pack";
        const conduit::pipeline_handle h = gpu.Dev().create_graphics_pipeline(gd);
        if (!h && gpu.Api() == conduit::api::webgpu)
            lastError = "WebGPU shader pack pipeline could not be created";
        pipelines.emplace(k, h);
        recentPipelines.put(k, h);
        return h;
    }

}
