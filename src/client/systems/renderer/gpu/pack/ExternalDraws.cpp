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
    void JavaPack::BuildVertices(const UiVertex* v, size_t vertexCount, const uint32_t* idx,
                                 size_t indexCount, const float model[16], int blockLight, int skyLight,
                                 std::vector<uint8_t>& out, const int8_t* vertexLight,
                                 const float* faceToward, bool noSkyLight) {
        const glm::mat4 m = glm::make_mat4(model);
        const glm::mat3 nm = glm::mat3(m);

        enum class NormalMode { Reversed, Winding, Centre };
        static const NormalMode normalMode = [] {
            const char* setting = std::getenv("PERLIN_PACK_NORMALS");
            if (setting && std::strcmp(setting, "centre") == 0)
                return NormalMode::Centre;
            if (setting && std::strcmp(setting, "winding") == 0)
                return NormalMode::Winding;
            return NormalMode::Reversed;
        }();
        const bool useCentre = !faceToward && normalMode == NormalMode::Centre;
        const bool reverseWinding = ReversePackWinding(glm::determinant(nm));

        static thread_local std::vector<glm::vec3> world;
        world.resize(vertexCount);
        glm::vec3 centre(0.0f);
        for (size_t i = 0; i < vertexCount; i++) {
            world[i] = glm::vec3(m * glm::vec4(v[i].x, v[i].y, v[i].z, 1.0f));
            if (useCentre)
                centre += world[i];
        }
        if (useCentre && vertexCount)
            centre /= static_cast<float>(vertexCount);
        const size_t tris = indexCount / 3;
        out.resize(tris * 3 * kPackVertexBytes);
        const float light[2] = {static_cast<float>(std::clamp(blockLight, 0, 15) * 16),
                                static_cast<float>(std::clamp(skyLight, 0, 15) * 16)};
        const float entity[2] = {-1.0f, 0.0f};
        size_t written = 0;
        for (size_t t = 0; t < tris; t++) {
            const uint32_t i0 = idx[t * 3], i1 = idx[t * 3 + 1], i2 = idx[t * 3 + 2];
            if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
                continue;
            const UiVertex* tv[3] = {&v[i0], &v[i1], &v[i2]};
            const glm::vec3 p[3] = {world[i0], world[i1], world[i2]};
            glm::vec3 n = glm::cross(p[1] - p[0], p[2] - p[0]);
            const float len = glm::length(n);
            if (len < 1e-10f)
                n = glm::normalize(nm * glm::vec3(0, 1, 0));
            else
                n /= len;
            if (faceToward) {
                if (glm::dot(n, glm::vec3(faceToward[0], faceToward[1], faceToward[2]) - p[0]) < 0.0f)
                    n = -n;
            } else if ((normalMode == NormalMode::Reversed && reverseWinding) ||
                       (useCentre && glm::dot(n, (p[0] + p[1] + p[2]) / 3.0f - centre) < 0.0f)) {
                // Clockwise local winding is inverted by a reflected model (e.g. player Z mirror).
                n = -n;
            }
            const glm::vec2 uv0(tv[0]->u, tv[0]->v), uv1(tv[1]->u, tv[1]->v), uv2(tv[2]->u, tv[2]->v);
            const glm::vec3 e1 = p[1] - p[0], e2 = p[2] - p[0];
            const glm::vec2 d1 = uv1 - uv0, d2 = uv2 - uv0;
            const float det = d1.x * d2.y - d2.x * d1.y;
            glm::vec3 tangent = std::fabs(det) > 1e-10f ? (e1 * d2.y - e2 * d1.y) / det : e1;
            // Orthogonalize the tangent and carry the UV handedness through
            // mirrored skin/armor UVs. A constant +1 breaks normal-mapped faces.
            tangent -= n * glm::dot(n, tangent);
            if (glm::dot(tangent, tangent) < 1e-12f)
                tangent = glm::cross(std::fabs(n.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), n);
            tangent = glm::normalize(tangent);
            const glm::vec3 bitangent =
                std::fabs(det) > 1e-10f ? (e2 * d1.x - e1 * d2.x) / det : glm::cross(n, tangent);
            const float handedness = PackTangentSign(glm::dot(glm::cross(n, tangent), bitangent));
            const float mid[2] = {(uv0.x + uv1.x + uv2.x) / 3.0f, (uv0.y + uv1.y + uv2.y) / 3.0f};
            const uint16_t normal[4] = {ToHalf(n.x), ToHalf(n.y), ToHalf(n.z), 0};
            const uint16_t tang[4] = {ToHalf(tangent.x), ToHalf(tangent.y), ToHalf(tangent.z),
                                      ToHalf(handedness)};
            const uint16_t midBlock[4] = {0, 0, 0, 0};
            const uint32_t tri[3] = {i0, i1, i2};
            for (int k = 0; k < 3; k++) {
                uint8_t* o = out.data() + written * kPackVertexBytes;
                const float pos[3] = {p[k].x, p[k].y, p[k].z};
                const float uv[2] = {tv[k]->u, tv[k]->v};
                std::memcpy(o + kPos, pos, 12);
                std::memcpy(o + kColor, &tv[k]->abgr, 4);
                std::memcpy(o + kUv, uv, 8);
                float vl[2] = {light[0], light[1]};
                if (vertexLight) {
                    const int8_t b = vertexLight[tri[k] * 2], s = vertexLight[tri[k] * 2 + 1];
                    if (b >= 0)
                        vl[0] = static_cast<float>(std::min<int>(b, 15) * 16);
                    if (s >= 0)
                        vl[1] = static_cast<float>(std::min<int>(s, 15) * 16);
                }
                if (noSkyLight)
                    vl[1] = 0.0f;
                std::memcpy(o + kLight, vl, 8);
                std::memcpy(o + kNormal, normal, 8);
                std::memcpy(o + kEntity, entity, 8);
                std::memcpy(o + kMid, mid, 8);
                std::memcpy(o + kMidBlock, midBlock, 8);
                std::memcpy(o + kTangent, tang, 8);
                written++;
            }
        }
        out.resize(written * kPackVertexBytes);
    }

    void JavaPack::DrawExternal(conduit::command_list& list, std::initializer_list<ExternalDraw::Kind> kinds,
                                bool shadowPass) {
        using K = ExternalDraw::Kind;
        static thread_local std::vector<const ExternalDraw*> draws;
        struct Ready {
            Program* program = nullptr;
            conduit::bind_group_handle textures;
            conduit::pipeline_handle pipe;
            gpu::RingSlice slice;
            uint32_t count = 0;
            const std::vector<std::pair<uint32_t, uint32_t>>* ranges = nullptr;
            jshader::PackDrawState state;
        };
        static thread_local std::vector<Ready> ready;
        // Only called on the owning renderer thread, never recursively. No GPU
        // resources are owned by these vectors; discard their references on exit.
        draws.clear();
        ready.clear();
        for (const K kind : kinds) {
            draws.clear();
            const auto& bucket = externalByKind[static_cast<size_t>(kind)];
            draws.reserve(bucket.size());
            for (size_t index : bucket) {
                const ExternalDraw& d = queued[index];
                if (shadowPass) {
                    if (!d.castsShadow)
                        continue;
                    if (kind == K::Block ? !config.shadowBlockEntities
                                         : !(frame.shadowEntities &&
                                             (config.shadowEntities || (d.player && config.shadowPlayer))))
                        continue;
                } else if (d.shadowOnly) {
                    continue;
                }
                draws.push_back(&d);
            }
            if (draws.empty())
                continue;
            const bool hand = kind == K::Hand || kind == K::HandTranslucent || kind == K::HandGlint;
            const char* programName = nullptr;
            if (shadowPass)
                programName = kind == K::Block       ? "shadow_block"
                              : kind == K::Lightning ? "shadow_lightning"
                                                     : "shadow_entities";
            else
                switch (kind) {
                case K::Entity:
                    programName = "gbuffers_entities";
                    break;
                case K::EntityTranslucent:
                    programName = "gbuffers_entities_translucent";
                    break;
                case K::Eyes:
                    programName = "gbuffers_spidereyes";
                    break;
                case K::Hand:
                    programName = "gbuffers_hand";
                    break;
                case K::HandTranslucent:
                    programName = "gbuffers_hand_water";
                    break;
                case K::Particle:
                    programName = "gbuffers_particles";
                    break;
                case K::ParticleTranslucent:
                    programName = "gbuffers_particles_translucent";
                    break;
                case K::Weather:
                    programName = "gbuffers_weather";
                    break;
                case K::Cracks:
                    programName = "gbuffers_damagedblock";
                    break;
                case K::Block:
                    programName = "gbuffers_block";
                    break;
                case K::BlockTranslucent:
                    programName = "gbuffers_block_translucent";
                    break;
                case K::Glint:
                case K::HandGlint:
                    programName = "gbuffers_armor_glint";
                    break;
                case K::Clouds:
                    programName = "gbuffers_clouds";
                    break;
                case K::Lightning:
                    programName = "gbuffers_lightning";
                    break;
                case K::Line:
                    programName = "gbuffers_line";
                    break;
                case K::Glowing:
                    programName = "gbuffers_entities_glowing";
                    break;
                }

            int stage = 11;
            switch (kind) {
            case K::Hand:
            case K::HandGlint:
                stage = 16;
                break;
            case K::HandTranslucent:
                stage = 23;
                break;
            case K::Particle:
            case K::ParticleTranslucent:
                stage = 19;
                break;
            case K::Weather:
                stage = 21;
                break;
            case K::Cracks:
                stage = 13;
                break;
            case K::Block:
            case K::BlockTranslucent:
                stage = 12;
                break;
            case K::Clouds:
                stage = 20;
                break;
            case K::Line:
                stage = 14;
                break;
            default:
                stage = 11;
                break;
            }

            Program* base = nullptr;
            for (const ExternalDraw* d : draws) {
                base = GetProgram(programName, false, nullptr, nullptr, conduit::format::unknown,
                                  AlphaFor(programName, shadowPass ? 0.1f : d->alphaRef));
                if (base)
                    break;
            }
            if (!base) {
                if (shadowPass && loggedMissing.insert(std::string("shadow-program:") + programName).second)
                    Log("jshader", "{}: no program for the shadow pass, {} shadow draws skipped", programName,
                        draws.size());
                continue;
            }
            std::vector<conduit::texture_handle> colors;
            conduit::texture_handle depthTarget;
            uint32_t w = width, h = height;
            if (shadowPass) {
                for (auto t : shadowColor)
                    if (t)
                        colors.push_back(t);
                depthTarget = shadowDepth;
                w = h = static_cast<uint32_t>(config.shadowMapResolution);
            } else {
                for (int idx : base->attachments) {
                    if (idx < 0 || idx >= jshader::kMaxColorTex)
                        idx = 0;
                    Buffer& b = bufs[static_cast<size_t>(idx)];
                    b.used = true;
                    colors.push_back(b.tex[b.cur] ? b.tex[b.cur] : bufs[0].tex[bufs[0].cur]);
                }
                depthTarget = depth[0];
            }
            if (!depthTarget || (colors.empty() && !shadowPass)) {
                if (shadowPass && loggedMissing.insert("shadow-target").second)
                    Log("jshader", "entity shadows: the shadow map has no depth target");
                continue;
            }
            std::vector<conduit::texture_handle> attached = colors;
            attached.push_back(depthTarget);
            const jshader::ProgramConfig* pc = BlendConfigFor(programName);

            ready.clear();
            ready.reserve(draws.size());
            using TextureKey = std::pair<const Program*, uint64_t>;
            // Sorted and reused across passes: no per-pass allocation once warm, and no
            // std::pmr, which macOS only ships from 14.0 (Perlin targets 12.0).
            static thread_local std::vector<std::pair<TextureKey, conduit::bind_group_handle>> textureGroups;
            textureGroups.clear();
            PackRecent<TextureKey, conduit::bind_group_handle> recentTextures;
            static thread_local std::vector<std::pair<float, Program*>> programByAlpha;
            programByAlpha.clear();
            jshader::PackDrawState baseState = TerrainDraw();
            if (shadowPass) {
                std::memcpy(baseState.modelView, shadowDrawView, sizeof(baseState.modelView));
                std::memcpy(baseState.projection, shadowProjection, sizeof(baseState.projection));
                for (int c = 0; c < 3; c++)
                    for (int rr = 0; rr < 3; rr++)
                        baseState.normalMatrix[c * 3 + rr] = shadowDrawView[c * 4 + rr];
            } else if (hand) {

                const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                std::memcpy(baseState.modelView, identity, sizeof(identity));
                std::memcpy(baseState.projection, handProjection, sizeof(handProjection));
                const float n3[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
                std::memcpy(baseState.normalMatrix, n3, sizeof(n3));
            }
            PipeState commonPipe;
            commonPipe.colorCount = static_cast<uint32_t>(colors.size());
            for (size_t i = 0; i < colors.size(); i++) {
                const conduit::texture_desc* td = gpu.Dev().get_desc(colors[i]);
                commonPipe.colors[i] = td ? td->format : conduit::format::rgba8_unorm;
            }
            commonPipe.depth = conduit::format::d32_float;
            for (const ExternalDraw* d : draws) {
                Ready r;
                const float alphaRef = shadowPass ? 0.1f : d->alphaRef;
                const auto known = std::ranges::find_if(programByAlpha, [&](const auto& e) {
                    return e.first == alphaRef;
                });
                if (known != programByAlpha.end()) {
                    r.program = known->second;
                } else {
                    r.program = GetProgram(programName, false, nullptr, nullptr, conduit::format::unknown,
                                           AlphaFor(programName, alphaRef));
                    programByAlpha.emplace_back(alphaRef, r.program);
                }
                if (!r.program)
                    continue;
                Program& p = *r.program;
                const conduit::texture_handle skin = d->texture ? d->texture : white;
                const auto texKey =
                    std::make_pair(static_cast<const Program*>(r.program), static_cast<uint64_t>(skin.value));
                if (!recentTextures.get(texKey, r.textures)) {
                    auto cachedGroup = std::lower_bound(textureGroups.begin(), textureGroups.end(), texKey,
                                                        [](const auto& e, const TextureKey& k) {
                                                            return e.first < k;
                                                        });
                    if (cachedGroup == textureGroups.end() || cachedGroup->first != texKey) {
                        textureOverride = skin;
                        const conduit::bind_group_handle group = Textures(list, p, attached);
                        textureOverride = {};
                        cachedGroup = textureGroups.insert(cachedGroup, {texKey, group});
                    }
                    r.textures = cachedGroup->second;
                    recentTextures.put(texKey, r.textures);
                }
                PipeState st = commonPipe;
                st.depthTest = shadowPass || d->depthTest;
                st.depthWrite = shadowPass || (d->depthTest && d->depthWrite);
                st.depthOp = shadowPass ? conduit::compare_op::less_equal : d->depthOp;
                st.mask = shadowPass ? conduit::color_mask::all : d->colorMask;
                st.blend = !shadowPass && (d->blend || d->additive || d->glintBlend);
                st.src = conduit::blend_factor::src_alpha;
                st.dst = d->additive ? conduit::blend_factor::one : conduit::blend_factor::inv_src_alpha;
                st.srcA = conduit::blend_factor::one;
                st.dstA = conduit::blend_factor::inv_src_alpha;
                if (!shadowPass && d->premultiplied)
                    st.src = conduit::blend_factor::one;
                if (!shadowPass && d->customBlend) {
                    st.src = d->blendSrc;
                    st.dst = d->blendDst;
                    st.srcA = d->blendSrc == conduit::blend_factor::src_alpha ? conduit::blend_factor::one
                                                                              : d->blendSrc;
                    st.dstA = d->blendDst;
                }
                if (!shadowPass && kind == K::Eyes) {
                    st.firstTargetOnly = true;
                    st.blend = true;
                    st.src = conduit::blend_factor::src_alpha;
                    st.dst = conduit::blend_factor::one;
                    st.srcA = conduit::blend_factor::zero;
                    st.dstA = conduit::blend_factor::one;
                }
                if (!shadowPass && kind == K::Lightning) {
                    st.blend = true;
                    st.src = conduit::blend_factor::src_alpha;
                    st.dst = conduit::blend_factor::one;
                }
                if (!shadowPass && d->glintBlend) {

                    st.src = conduit::blend_factor::src_color;
                    st.dst = conduit::blend_factor::one;
                    st.srcA = conduit::blend_factor::zero;
                    st.dstA = conduit::blend_factor::one;
                    st.depthOp = conduit::compare_op::equal;
                    st.depthWrite = false;
                    st.mask = conduit::color_mask::rgb;
                    st.glintFallback = !p.source || p.source->sourceName != "gbuffers_armor_glint";
                }
                if (!shadowPass && !st.glintFallback && pc && pc->blend.set) {
                    st.blend = !pc->blend.off;
                    if (st.blend) {
                        st.src = GlFactor(pc->blend.src);
                        st.dst = GlFactor(pc->blend.dst);
                        st.srcA = GlFactor(pc->blend.srcA);
                        st.dstA = GlFactor(pc->blend.dstA);
                    }
                }
                r.pipe = PipelineFor(p, st);
                if (!r.textures || !r.pipe) {
                    if (loggedMissing
                            .insert(std::string("draw-state:") + programName + (shadowPass ? ":s" : ":m"))
                            .second)
                        Log("jshader", "{}: {} unavailable, draws skipped", programName,
                            !r.textures ? "texture bind group" : "pipeline");
                    continue;
                }
                if (d->buffer) {
                    r.slice = {};
                    r.slice.buffer = d->buffer;
                } else {
                    const ExternalDraw& geometry =
                        d->geometrySource < queued.size() ? queued[d->geometrySource] : *d;
                    if (geometry.ringStamp != frameStamp || !geometry.ring.data) {
                        geometry.ring = gpu.Ring(geometry.vertices.size(), 16);
                        if (geometry.ring.data) {
                            std::memcpy(geometry.ring.data, geometry.vertices.data(),
                                        geometry.vertices.size());
                            geometry.ringStamp = frameStamp;
                        }
                    }
                    r.slice = geometry.ring;
                    if (!r.slice.data)
                        continue;
                }
                r.count = d->count;
                r.ranges = d->buffer && !d->ranges.empty() ? &d->ranges : nullptr;
                r.state = baseState;
                if (d->hasOffset) {
                    float* mv = r.state.modelView;
                    for (int rr = 0; rr < 3; rr++)
                        mv[12 + rr] +=
                            mv[rr] * d->offset[0] + mv[4 + rr] * d->offset[1] + mv[8 + rr] * d->offset[2];
                }
                r.state.renderStage = stage;
                r.state.overrideEntity = true;
                r.state.entityId = d->entityId;
                r.state.blockEntityId = d->blockEntityId;
                r.state.currentRenderedItemId = d->itemId;
                std::memcpy(r.state.textureMatrix0, d->textureMatrix, sizeof(d->textureMatrix));
                std::memcpy(r.state.entityColor, d->entityColor, sizeof(d->entityColor));
                if (d->glintBlend) {
                    const float strength = std::sqrt(std::max(0.0f, d->glintStrength));
                    for (int i = 0; i < 3; ++i)
                        r.state.colorModulator[i] = strength;
                }
                ready.push_back(r);
            }
            if (ready.empty())
                continue;
            if (shadowPass && loggedMissing.insert(std::string("shadow-drawn:") + programName).second)
                Log("jshader", "{}: {} draws into the {}x{} shadow map", programName, ready.size(), w, h);
            BeginPass(list, colors, depthTarget, w, h, false, nullptr,
                      shadowPass ? "pack entity shadows" : programName);
            bool anyStorage = false;
            conduit::pipeline_handle boundPipeline{};
            conduit::bind_group_handle boundTextures{};
            Program* boundStorageProgram = nullptr;
            conduit::buffer_handle boundVertex{};
            uint64_t boundOffset = 0;
            for (Ready& r : ready) {
                if (!BindUniforms(list, *r.program, r.state)) {
                    if (shadowPass &&
                        loggedMissing.insert(std::string("shadow-uniforms:") + programName).second)
                        Log("jshader", "{}: uniform binding failed in the shadow pass", programName);
                    continue;
                }
                const bool pipelineChanged = boundPipeline != r.pipe;
                if (pipelineChanged || boundTextures != r.textures) {
                    list.set_bind_group(1, r.textures);
                    boundTextures = r.textures;
                }
                if (pipelineChanged || boundStorageProgram != r.program) {
                    BindStorage(list, *r.program);
                    boundStorageProgram = r.program;
                }
                if (pipelineChanged) {
                    list.set_pipeline(r.pipe);
                    boundPipeline = r.pipe;
                }
                if (pipelineChanged || boundVertex != r.slice.buffer || boundOffset != r.slice.offset) {
                    list.set_vertex_buffer(0, r.slice.buffer, r.slice.offset);
                    boundVertex = r.slice.buffer;
                    boundOffset = r.slice.offset;
                }
                if (r.ranges) {
                    for (const auto& [first, count] : *r.ranges)
                        list.draw(count, 1, first, 0);
                } else {
                    list.draw(r.count, 1, 0, 0);
                }
                anyStorage = anyStorage || r.program->imageMask;
            }
            list.end_rendering();
            if (anyStorage || !config.bufferObjects.empty())
                StorageBarrier(list, *base);
        }
        draws.clear();
        ready.clear();
        if (draws.capacity() > 16384)
            std::vector<const ExternalDraw*>().swap(draws);
        if (ready.capacity() > 16384)
            std::vector<Ready>().swap(ready);
    }

}
