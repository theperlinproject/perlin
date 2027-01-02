#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/actor/ProjectileMotion.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include <string_view>
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/entity/NametagGlyphMesh.hpp"
#include "client/systems/actor/ClassicVisuals.hpp"
#include "client/systems/text/FontTexture.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "world/level/block/Blocks.hpp"
#include "client/systems/entity/CapeGeometry.hpp"
#include "client/systems/entity/CapePhysics.hpp"

#include <cstdio>
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Paths.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/actor/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/Glint.hpp"

#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/text/TextTokens.hpp"

#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <unordered_set>
#include <deque>
#include <cmath>
#include <ranges>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/resources/Brand.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/sprites/ClientBadge.hpp"
#include "util/Strings.hpp"
#include "util/Angles.hpp"

namespace perlin::entity {
    using namespace std::string_view_literals;
    using attachable::Animation;
    using attachable::Pose;
    using molang::Value;

    const EntityRenderer::EffectMaterial& EntityRenderer::EffectMaterialOf(std::string_view name) {
        const material::Db& db = materials.Get();
        if (effectMaterialsFrom != materials.Generation()) {
            effectMaterials.clear();
            effectMaterialsFrom = materials.Generation();
        }
        const auto known = std::ranges::find(effectMaterials, name, &EffectMaterial::name);
        if (known != effectMaterials.end())
            return *known;
        EffectMaterial& added = effectMaterials.emplace_back();
        added.name = name;
        if (const material::Def* def = db.Find(added.name)) {
            added.found = true;
            added.blending = def->Blending();
            added.info = InfoFromDef(*def);
        }
        return added;
    }

    void EntityRenderer::StyleFromMaterial(UiDraw& draw, std::string_view name) {
        if (name.starts_with("particles_"))
            draw.material = DrawMaterial::Particle;
        else if (name.starts_with("name_"))
            draw.material = DrawMaterial::Nametag;
        else if (name == "cracks_overlay")
            draw.material = DrawMaterial::Cracks;
        const EffectMaterial& known = EffectMaterialOf(name);
        if (!known.found)
            return;
        const MaterialInfo& m = known.info;
        draw.depth = m.depthTest;
        draw.depthFunc = m.depthFunc;
        draw.depthWrite = m.depthWrite;
        draw.colorWrite = m.colorWrite;
        draw.alphaWrite = m.alphaWrite;
        draw.customBlend = false;
        if (!known.blending) {
            draw.blend = 0;
            return;
        }
        draw.blend = m.blend == MaterialInfo::Blend::Additive ? 2 : 1;
        if (m.customBlend) {
            draw.customBlend = true;
            draw.blendSrc = m.blendSrc;
            draw.blendDst = m.blendDst;
        }
    }

    void EntityRenderer::DrawShadow(const glm::dvec3& pos, float radius, float strength, const FrameIn& in) {
        if (!in.groundY || radius <= 0.0f)
            return;
        // The shadow fades out by 16 blocks; skip the ground lookup beyond that.
        if (glm::dot(pos - in.camera, pos - in.camera) >= 256.0)
            return;
        const double ground = in.groundY(pos.x, pos.y + 0.5, pos.z);
        if (ground < -500.0)
            return;
        const float height = static_cast<float>(pos.y - ground);
        if (height < -0.5f || height > 2.0f * radius * 2.0f + 8.0f)
            return;
        const double camDist2 = glm::dot(pos - in.camera, pos - in.camera);
        const float fade = static_cast<float>(1.0 - camDist2 / 256.0);
        if (fade <= 0.0f)
            return;
        float alpha = (strength * fade - std::max(0.0f, height) * 0.5f) * 0.5f;
        if (in.light) {
            const glm::vec3 l = in.light(pos + glm::dvec3(0.0, 0.5, 0.0));
            alpha *= std::clamp((l.x + l.y + l.z) / 3.0f, 0.0f, 1.0f);
        }
        alpha = std::clamp(alpha, 0.0f, 1.0f);
        if (alpha <= 0.004f)
            return;
        if (!shadowTexture) {
            std::vector<uint8_t> px(32 * 32 * 4, 0);
            for (int y = 0; y < 32; y++)
                for (int x = 0; x < 32; x++) {
                    const float dx = (x + 0.5f - 16.0f) / 16.0f, dy = (y + 0.5f - 16.0f) / 16.0f;
                    const float d = std::sqrt(dx * dx + dy * dy);
                    const float a = std::clamp((0.94f - d) / 0.12f, 0.0f, 1.0f);
                    px[(static_cast<size_t>(y) * 32 + x) * 4 + 3] = static_cast<uint8_t>(a * 255.0f);
                }
            shadowTexture = renderer->UiCreateTexture(32, 32, px.data(), false);
        }
        if (!shadowTexture)
            return;
        const uint32_t color = PackColor(glm::vec3(0.0f), std::min(alpha, 1.0f));
        const float r = radius;
        const UiVertex v[4] = {{-r, 0, -r, color, 0, 0},
                               {r, 0, -r, color, 1, 0},
                               {r, 0, r, color, 1, 1},
                               {-r, 0, r, color, 0, 1}};
        const uint32_t mesh = renderer->UiCreateFrameQuadMesh(v, 4);
        if (!mesh)
            return;
        pendingMeshes.push_back(mesh);
        glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(pos.x, ground + 0.015, pos.z));
        UiDraw draw;
        draw.mesh = mesh;
        draw.texture = shadowTexture;
        std::copy_n(&model[0][0], 16, draw.model);
        draw.premultiplied = false;
        draw.alphaCutoff = 0.004f;
        draw.blend = 1;
        draw.depthWrite = false;
        draw.depth = true;
        draw.emissive = 2;
        draw.shadowOnly = shadowOnlyPass;
        renderer->UiSubmit(UiLayer::World, draw);
    }

    int EntityRenderer::FlipbookFrames(const std::string& name) {
        const auto cached = flipbookFrames.find(name);
        if (cached != flipbookFrames.end())
            return cached->second;
        int frames = 0;
        Texture t;

        if (uiAssets.Image(name, t) && t.width > 0 && t.height >= t.width)
            frames = std::max(1, t.height / t.width);
        flipbookFrames.emplace(name, frames);
        return frames;
    }

    void EntityRenderer::DrawParticles(const FrameIn& in) {
        const bool haveCustom = in.dataParticles && in.dataParticles->Count() > 0;
        const bool haveFire = !shadowOnlyPass && in.fire && !in.fire->empty();
        if (!renderer || ((!in.particles || in.particles->empty()) && !haveCustom && !haveFire)) {
            if (particleIdleFrames < 120 && ++particleIdleFrames == 120) {
                particleBatchPool.Clear();
                std::vector<UiVertex>().swap(particleVertices);
                std::vector<uint32_t>().swap(particleIndices);
                std::vector<int8_t>().swap(particleLights);
            }
            return;
        }
        particleIdleFrames = 0;
        if (!particleSheet && !particleSheetTried) {
            particleSheetTried = true;
            Texture t;
            if (uiAssets.Image("textures/particle/particles", t) && t.width > 0)
                particleSheet = renderer->UiCreateTexture(t.width, t.height, t.pixels.data(), false);
        }
        const float yawR = in.cameraYaw * kDeg, pitchR = in.cameraPitch * kDeg;
        const glm::vec3 forward(-std::sin(yawR) * std::cos(pitchR), -std::sin(pitchR),
                                std::cos(yawR) * std::cos(pitchR));
        const glm::vec3 right(-std::cos(yawR), 0.0f, -std::sin(yawR));
        const glm::vec3 up = glm::cross(right, forward);
        const glm::dvec3 base(std::floor(in.camera.x), std::floor(in.camera.y), std::floor(in.camera.z));
        struct Batch {
            ParticleBatchPool& pool;
            std::vector<ParticleQuadInstance> quads;
            explicit Batch(ParticleBatchPool& p) : pool(p), quads(p.Acquire()) {}
            ~Batch() {
                pool.Release(std::move(quads));
            }
            Batch(const Batch&) = delete;
            Batch& operator=(const Batch&) = delete;
        };
        // Legacy/pack submission consumes these arrays synchronously. Reuse
        // them across batches, instead of allocating three buffers per draw.
        auto& vertices = particleVertices;
        auto& indices = particleIndices;
        auto& light = particleLights;
        const auto submit = [&](UiLayer layer, UiDraw& draw, const Batch& b) {
            if (renderer->UiSubmitParticleQuads(layer, draw, b.quads))
                return;
            vertices.clear();
            light.clear();
            vertices.reserve(b.quads.size() * 4);
            indices.reserve(b.quads.size() * 12);
            light.reserve(b.quads.size() * 8);
            for (const auto& q : b.quads) {
                const auto& g = q.geometry;
                const uint32_t first = static_cast<uint32_t>(vertices.size());
                float expanded[4][3];
                if (draw.particleBasis)
                    g.ExpandCorners(expanded, draw.particleBillboards);
                const auto* positions = draw.particleBasis ? expanded : g.positions;
                for (unsigned i = 0; i < 4; ++i) {
                    const auto& position = positions[i];
                    vertices.push_back({position[0], position[1], position[2], g.abgr,
                                        g.uv[i == 1 || i == 2 ? 2 : 0], g.uv[i < 2 ? 3 : 1]});
                    light.push_back(q.blockLight);
                    light.push_back(q.skyLight);
                }
                if (indices.size() <= static_cast<size_t>(first) * 3)
                    for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u, 0u, 2u, 1u, 0u, 3u, 2u})
                        indices.push_back(first + k);
            }
            draw.mesh =
                renderer->UiCreateFrameMesh(vertices.data(), static_cast<uint32_t>(vertices.size()),
                                            indices.data(), static_cast<uint32_t>(b.quads.size() * 12));
            if (!draw.mesh)
                return;
            pendingMeshes.push_back(draw.mesh);
            draw.vertexLight = light.data();
            renderer->UiSubmit(layer, draw);
        };
        std::unordered_map<int, Batch> batches;
        int lastTile = 0;
        Batch* lastBatch = nullptr;
        static const std::vector<particle::Quad> noQuads;
        for (const particle::Quad& q : in.particles ? *in.particles : noQuads) {
            if (!lastBatch || lastTile != q.terrainTile) {
                lastTile = q.terrainTile;
                lastBatch = &batches.try_emplace(lastTile, particleBatchPool).first->second;
            }
            Batch& b = *lastBatch;
            const glm::vec3 c = glm::vec3(q.centre - base);
            glm::vec3 r = right;
            glm::vec3 u = up;
            bool faceCamera = false;
            if (q.lookAtCamera) {
                const auto ray = glm::vec3(q.centre - in.camera);
                // At the pole the camera basis supplies a stable fallback.
                faceCamera = ray.x * ray.x + ray.z * ray.z > 1e-10f;
                if (faceCamera)
                    r = ray;
            } else if (q.shriekFace) {
                constexpr float tilt = -1.0472f;
                r = glm::vec3(q.shriekFace, 0, 0);
                u = glm::vec3(0, std::cos(tilt), std::sin(tilt));
            } else if (q.roll != 0) {
                const float sine = std::sin(q.roll);
                const float cosine = std::cos(q.roll);
                r = (right * cosine + up * sine);
                u = (up * cosine - right * sine);
            }
            // Expand the basis in the particle vertex shader. Pack and legacy
            // backends expand the identical instance through ExpandCorners.
            b.quads.push_back(
                {{{{c.x, c.y, c.z}, {r.x, r.y, r.z}, {u.x, u.y, u.z}, {0, faceCamera ? 1.0f : 0.0f, q.half}},
                  q.abgr,
                  {q.u0, q.v0, q.u1, q.v1}},
                 q.blockLight,
                 q.skyLight});
        }
        const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(base));
        if (haveCustom || haveFire) {
            struct Flame {
                std::string texture;
                std::vector<ParticleQuadInstance>* batch = nullptr;
                float v0 = 0, v1 = 1;
            };
            std::optional<Flame> flames[2][2];
            // Both the active pack definitions and these flame names outlive submission.
            // A shared key keeps fire after custom particles in the same lexical batch.
            using Key = std::pair<std::string_view, int>;
            std::map<Key, Batch> grouped;
            auto current = grouped.end();
            const auto batchFor = [&](const std::string& texture,
                                      int blend) -> std::vector<ParticleQuadInstance>& {
                const Key key{texture, blend};
                if (current == grouped.end() || current->first != key)
                    current = grouped.try_emplace(key, particleBatchPool).first;
                return current->second.quads;
            };
            particle::CameraView view;
            view.position = in.camera;
            view.frustum = in.frustum;
            view.right = right;
            view.up = up;
            view.forward = forward;
            if (haveCustom)
                in.dataParticles->CollectInstances(view, in.dataWorld, base, batchFor);
            if (haveFire) {
                const int64_t tick = static_cast<int64_t>(std::floor(std::max(in.worldTicks, 0.0)));

                const auto flameOf = [&](int layer, bool soul) -> const Flame& {
                    auto& known = flames[soul][layer % 2];
                    if (!known) {
                        const char* number = layer % 2 == 0 ? "0" : "1";
                        Flame& flame = known.emplace();
                        const auto look = [&](const char* name) {
                            flame.texture = std::string("textures/blocks/") + name + number;
                            return FlipbookFrames(flame.texture);
                        };
                        int frames = look(soul ? "soul_fire_" : "fire_");
                        if (soul && frames == 0)
                            frames = look("fire_");
                        if (frames > 0) {
                            const int frame = static_cast<int>(tick % frames);
                            flame.v0 = static_cast<float>(frame) / static_cast<float>(frames);
                            flame.v1 = static_cast<float>(frame + 1) / static_cast<float>(frames);
                            // Cut out and written to depth: water behind a blended flame would be drawn over it.
                            flame.batch = &batchFor(flame.texture, 0);
                        }
                    }
                    return *known;
                };

                const glm::vec3 flatForward =
                    glm::normalize(glm::vec3(forward.x, 0.0f, forward.z) + glm::vec3(0.0f, 0.0f, 1e-6f));
                const glm::vec3 flatRight(right.x, 0.0f, right.z);
                if (in.fire)
                    for (const FrameIn::FireSprite& burning : *in.fire) {
                        FrameIn::FireSprite sprite = burning;
                        if (const auto drawn = views.find(burning.runtimeId);
                            drawn != views.end() && drawn->second && drawn->second->init)
                            sprite.pos = drawn->second->pos;
                        const float scale = std::max(sprite.width, 0.05f) * 1.4f;
                        float remaining = sprite.height / scale;
                        const float zBase = -0.3f + static_cast<float>(static_cast<int>(remaining)) * 0.02f;
                        float half = 0.5f, lift = 0.0f, depth = 0.0f;
                        for (int layer = 0; remaining > 0.0f && layer < 24; layer++) {
                            const Flame& flame = flameOf(layer, sprite.soul);
                            if (!flame.batch)
                                break;
                            particle::CustomQuad q;
                            q.centre = sprite.pos + glm::dvec3((flatForward * ((zBase + depth) * scale)) +
                                                               glm::vec3(0.0f, (0.7f + lift) * scale, 0.0f));
                            q.right = flatRight * (half * scale);
                            q.up = glm::vec3(0.0f, 0.7f * scale, 0.0f);
                            q.v0 = flame.v0;
                            q.v1 = flame.v1;

                            const bool flipped = (layer / 2) % 2 == 0;
                            q.u0 = flipped ? 0.0f : 1.0f;
                            q.u1 = flipped ? 1.0f : 0.0f;
                            flame.batch->push_back(q.Instance(base));
                            remaining -= 0.45f;
                            lift += 0.45f;
                            half *= 0.9f;
                            depth += 0.03f;
                        }
                    }
            }
            for (auto& [keyPair, b] : grouped) {
                std::string textureName(keyPair.first);
                auto cached = particleTextures.find(textureName);
                if (cached == particleTextures.end()) {
                    uint32_t id = 0;
                    Texture t;
                    if (uiAssets.Image(textureName, t) && t.width > 0)
                        id = renderer->UiCreateTexture(t.width, t.height, t.pixels.data(), false);
                    cached = particleTextures.emplace(std::move(textureName), id).first;
                }
                if (!cached->second || b.quads.empty())
                    continue;
                UiDraw draw;
                draw.texture = cached->second;
                draw.particleBasis = true;
                std::copy_n(&model[0][0], 16, draw.model);
                draw.premultiplied = false;
                StyleFromMaterial(draw, keyPair.second == 1
                                            ? "particles_add"
                                            : (keyPair.second == 2 ? "particles_blend" : "particles_alpha"));
                draw.alphaCutoff = keyPair.second == 0 ? 0.5f : 0.02f;
                draw.emissive = 2;
                draw.shadowOnly = shadowOnlyPass;
                submit(UiLayer::World, draw, b);
            }
        }
        for (auto& [tile, b] : batches) {
            uint32_t texture = 0;
            if (tile == particle::javaParticleSheet) {
                auto [it, inserted] = particleTiles.try_emplace(tile, 0);
                if (inserted) {
                    const auto pixels = particle::JavaParticlePixels();
                    it->second = renderer->UiCreateTexture(particle::javaSheetWidth,
                                                           particle::javaSheetHeight, pixels.data(), false);
                }

                texture = it->second;
            } else if (tile < 0) {
                texture = particleSheet;
            } else {
                auto it = particleTiles.find(tile);
                if (it == particleTiles.end()) {
                    uint32_t id = 0;
                    std::vector<uint8_t> rgba;
                    if (in.tilePixels && in.tilePixels(tile, rgba) && !rgba.empty()) {
                        const int side =
                            static_cast<int>(std::lround(std::sqrt(static_cast<double>(rgba.size() / 4))));
                        id = renderer->UiCreateTexture(side, side, rgba.data(), false);
                    }
                    it = particleTiles.emplace(tile, id).first;
                }
                texture = it->second;
            }
            if (!texture || b.quads.empty())
                continue;
            UiDraw draw;
            draw.texture = texture;
            draw.particleBasis = true;
            draw.particleBillboards = true;
            std::copy_n(&model[0][0], 16, draw.model);
            draw.premultiplied = false;
            StyleFromMaterial(draw, tile < 0 ? "particles_blend" : "particles_alpha");
            draw.alphaCutoff = tile < 0 ? 0.02f : 0.5f;
            draw.emissive = 2;
            draw.shadowOnly = shadowOnlyPass;
            submit(UiLayer::World, draw, b);
        }
    }

    void EntityRenderer::DrawNametags(const FrameIn& in) {
        if (tags.empty() || !renderer)
            return;
        ui::SyncFontTexture(*renderer, font, fontSync);
        fontTexture = fontSync.handle;
        if (!fontTexture)
            return;
        if (!badgeTried) {
            badgeTried = true;
            std::vector<Texture> chain;
            for (int size = 256; size >= 1; size /= 2) {
                chain.push_back(ui::PerlinBadge(size));
                if (chain.back().width != size) {
                    chain.pop_back();
                    break;
                }
            }
            std::vector<const uint8_t*> levels;
            for (const Texture& t : chain)
                levels.push_back(t.pixels.data());
            if (!chain.empty())
                badgeTexture = renderer->UiCreateTextureMipped(256, 256, levels);
            if (!badgeTexture)
                Log("nametag", "perlin_badge.png missing from the embedded resources");
        }
        const float yawR = in.cameraYaw * kDeg, pitchR = in.cameraPitch * kDeg;
        const glm::vec3 forward(-std::sin(yawR) * std::cos(pitchR), -std::sin(pitchR),
                                std::cos(yawR) * std::cos(pitchR));
        const glm::vec3 right(-std::cos(yawR), 0.0f, -std::sin(yawR));
        const glm::vec3 up = glm::cross(right, forward);
        // Sort lightweight keys, leaving tag strings in place. Preserve insertion order on ties.
        struct TagOrder {
            double distanceSquared;
            size_t index;
        };
        static thread_local std::vector<TagOrder> order;
        order.clear();
        order.reserve(tags.size());
        for (size_t i = 0; i < tags.size(); ++i) {
            const auto delta = tags[i].at - in.camera;
            order.push_back({glm::dot(delta, delta), i});
        }
        std::sort(order.begin(), order.end(), [](const TagOrder& a, const TagOrder& b) {
            return a.distanceSquared == b.distanceSquared ? a.index < b.index
                                                          : a.distanceSquared > b.distanceSquared;
        });
        NametagLayout overflow;
        const std::string empty;
        struct TagMeshes {
            uint32_t background = 0, glyphs = 0, badge = 0;
        };
        // Frame meshes are valid only for this invocation. Keep them separate
        // from the persistent layouts, including across a device reset.
        static thread_local std::vector<TagMeshes> meshes;
        meshes.clear();
        const bool java = bool(in.javaNameTag);
        const float kScale = java ? 0.026666667f : 0.025f;
        UiDraw styles[2][2];
        StyleFromMaterial(styles[0][0], "name_tag_depth_tested");
        StyleFromMaterial(styles[0][1], "name_tag");
        StyleFromMaterial(styles[1][0], "name_text_depth_tested");
        StyleFromMaterial(styles[1][1], "name_tag_text");
        for (const auto& item : order) {
            const Tag& tag = tags[item.index];
            const ScriptShapes::Label* script = tag.script;
            const uint32_t defaultBackground = PackColor(glm::vec3(0.0f), 0.25f);
            const bool drawShadow = script ? script->shadow.value_or(in.nametagShadow) : in.nametagShadow;
            const uint32_t ink = script ? script->colour : 0xFFFFFFFFu;
            const NametagLayout::Key key{
                font.Version(),
                font.Revision(),
                font.JavaMetrics(),
                script || tag.background || in.nametagBackground,
                drawShadow,
                ((ink & 0xFFu) << 16) | (ink & 0xFF00u) | ((ink >> 16) & 0xFFu),
                (script ? script->background : tag.background).value_or(defaultBackground)};
            const auto& badgeName = badgeTexture ? tag.badgeName : empty;
            auto& layout = SelectNametagLayout(tagLayouts, overflow, key, tag.text, badgeName, frameSerial);
            auto& bgV = layout.bgV;
            auto& glyphV = layout.glyphV;
            auto& badgeV = layout.badgeV;
            const bool rebuild = !layout.Matches(key, tag.text, badgeName);
            if (rebuild) {
                bool dynamic = false;
                static thread_local std::vector<std::string_view> rows;
                rows.clear();
                const std::string_view label = tag.text;
                for (size_t start = 0;;) {
                    const size_t nl = label.find('\n', start);
                    rows.push_back(
                        label.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
                    if (nl == std::string::npos)
                        break;
                    start = nl + 1;
                }
                static thread_local std::vector<UiVertex> foreground;
                badgeV.clear();
                int badgeRow = -1;
                if (!tag.badgeName.empty() && badgeTexture) {
                    const std::string want = str::Lower(tag.badgeName);
                    for (size_t r = 0; r < rows.size() && badgeRow < 0; r++) {
                        std::string plain;
                        for (size_t i = 0; i < rows[r].size(); i++) {
                            if (rows[r][i] == '\xC2' && i + 1 < rows[r].size() && rows[r][i + 1] == '\xA7') {
                                i += 2;
                                continue;
                            }
                            if (rows[r][i] == '\xA7') {
                                i++;
                                continue;
                            }
                            plain += rows[r][i];
                        }
                        if (str::Lower(plain).contains(want))
                            badgeRow = static_cast<int>(r);
                    }
                    if (badgeRow < 0)
                        badgeRow = static_cast<int>(rows.size()) - 1;
                }
                bgV.clear();
                glyphV.clear();
                foreground.clear();
                const auto corner = [&](float x, float y) {
                    return glm::vec3(x, -y, 0.0f);
                };

                const auto quad = [&](std::vector<UiVertex>& vv, float x0, float y0, float x1, float y1,
                                      float u0, float v0, float u1, float v1, uint32_t color,
                                      float slantTop = 0.0f, float slantBottom = 0.0f) {
                    const glm::vec3 p0 = corner(x0 + slantBottom, y1), p1 = corner(x1 + slantBottom, y1),
                                    p2 = corner(x1 + slantTop, y0), p3 = corner(x0 + slantTop, y0);
                    vv.push_back({p0.x, p0.y, p0.z, color, u0, v1});
                    vv.push_back({p1.x, p1.y, p1.z, color, u1, v1});
                    vv.push_back({p2.x, p2.y, p2.z, color, u1, v0});
                    vv.push_back({p3.x, p3.y, p3.z, color, u0, v0});
                };

                ui::FormatState style;
                for (size_t row = 0; row < rows.size(); row++) {
                    const std::string_view text = rows[row];
                    const float rowY =
                        (static_cast<float>(row) - static_cast<float>(rows.size() - 1)) * 10.0f;

                    const bool badge = static_cast<int>(row) == badgeRow;
                    constexpr float kBadge = 8.0f, kBadgeGap = 1.5f;
                    const float textWidth = font.Width(text, 1.0f, style.bold);
                    const float width = textWidth + (badge ? kBadge + kBadgeGap : 0.0f);
                    const float left = -width * 0.5f;
                    if (badge)
                        quad(badgeV, left, rowY - 0.5f, left + kBadge, rowY + 7.5f, 0.0f, 0.0f, 1.0f, 1.0f,
                             0xFFFFFFFFu);

                    const bool joinsNext = row + 1 < rows.size() && !rows[row + 1].empty();
                    if (!text.empty() && key.background)
                        quad(bgV, left - 1.0f, rowY - 1.0f, left + width + 1.0f,
                             rowY + (joinsNext ? 9.0f : 8.0f), 0, 0, 0, 0, key.backgroundColour);
                    float pen = left + (badge ? kBadge + kBadgeGap : 0.0f);
                    for (size_t i = 0; i < text.size();) {
                        uint32_t cp = 0;
                        if (!ui::McFont::Next(text, i, cp))
                            break;
                        if (cp == 0xA7) {
                            uint32_t code = 0;
                            if (ui::McFont::Next(text, i, code))
                                style.Apply(code);
                            continue;
                        }
                        if (cp < 0x20)
                            continue;
                        dynamic |= style.obfuscated;
                        const ui::McFont::Glyph& g = font.Get(style.obfuscated ? font.Obfuscated(cp) : cp);
                        if (g.width > 0) {
                            const uint32_t rgb = style.hasColor ? style.rgb : key.textRgb;
                            const glm::vec3 col = glm::vec3(static_cast<float>((rgb >> 16) & 0xFF),
                                                            static_cast<float>((rgb >> 8) & 0xFF),
                                                            static_cast<float>(rgb & 0xFF)) /
                                                  255.0f;
                            const float y0 = rowY + g.top, y1 = y0 + g.height;
                            const float slantTop = style.italic ? 1.0f - 0.25f * (y0 - rowY) : 0.0f,
                                        slantBottom = style.italic ? 1.0f - 0.25f * (y1 - rowY) : 0.0f;

                            for (int pass = 0; pass < (style.bold ? 2 : 1); pass++) {
                                const float x0 = pen + g.left + static_cast<float>(pass);
                                if (drawShadow)
                                    quad(glyphV, x0 + 1.0f, y0 + 1.0f, x0 + 1.0f + g.width, y1 + 1.0f, g.u0,
                                         g.v0, g.u1, g.v1,
                                         PackColor(g.colored ? glm::vec3(0.25f) : col * 0.25f), slantTop,
                                         slantBottom);
                                quad(drawShadow ? foreground : glyphV, x0, y0, x0 + g.width, y1, g.u0, g.v0,
                                     g.u1, g.v1, PackColor(g.colored ? glm::vec3(1.0f) : col), slantTop,
                                     slantBottom);
                            }
                        }
                        pen += static_cast<float>(g.advance) + (style.bold ? 1.0f : 0.0f);
                    }
                }
                if (drawShadow)
                    FinishNametagGlyphs(glyphV, foreground);
                layout.bgSphere = layout.glyphSphere = layout.badgeSphere = {};
                layout.key = key;
                layout.badge = badgeName;
                if (dynamic)
                    layout.text.clear();
                else
                    layout.text = tag.text;
            }
            glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(tag.at.x, tag.at.y, tag.at.z));
            const float scale = kScale * (script ? script->scale : tag.scale);
            const glm::mat3 facing =
                script && script->orientation ? *script->orientation : glm::mat3(right, up, -forward);
            for (int axis = 0; axis < 3; ++axis)
                model[axis] = glm::vec4(facing[axis] * scale, 0.0f);
            const auto upload = [&](const std::vector<UiVertex>& vertices, MeshSphere& sphere) -> uint32_t {
                if (vertices.empty())
                    return 0;
                const uint32_t mesh = renderer->UiCreateFrameQuadMesh(
                    vertices.data(), static_cast<uint32_t>(vertices.size()), &sphere);
                if (mesh)
                    pendingMeshes.push_back(mesh);
                return mesh;
            };
            const auto submit = [&](uint32_t mesh, uint32_t texture, bool seeThrough) {
                if (!mesh)
                    return;
                UiDraw draw = styles[texture != 0][seeThrough];
                draw.mesh = mesh;
                draw.texture = texture;
                std::copy_n(&model[0][0], 16, draw.model);
                draw.premultiplied = false;
                draw.blend = 1;
                draw.customBlend = false;
                draw.alphaCutoff = 0.004f;
                draw.cull = CullMode::None;
                draw.depth = !seeThrough;
                draw.depthFunc = DepthFunc::LessEqual;
                draw.depthWrite = false;
                draw.emissive = 2;
                if (texture)
                    draw.nametagOpacity =
                        script ? tag.opacity : NametagLayout::TextOpacity(tag.sneaking, java, seeThrough);
                renderer->UiSubmit(UiLayer::WorldLate, draw);
            };
            // Both visibility passes use the same mesh. Only instance data changes.
            TagMeshes temporary;
            auto* shared = &temporary;
            if (&layout != &overflow && !layout.text.empty()) {
                if (meshes.empty())
                    meshes.resize(tagLayouts.size());
                shared = &meshes[static_cast<size_t>(&layout - tagLayouts.data())];
            }
            if (rebuild || !shared->background)
                shared->background = upload(bgV, layout.bgSphere);
            if (rebuild || !shared->glyphs)
                shared->glyphs = upload(glyphV, layout.glyphSphere);
            if (rebuild || !shared->badge)
                shared->badge = upload(badgeV, layout.badgeSphere);
            const auto [backgroundMesh, glyphMesh, badgeMesh] = *shared;
            if (script) {
                const bool behind = glm::dot(facing[2], glm::vec3(in.camera - tag.at)) < 0.0f;
                if (!behind || script->backBackground)
                    submit(backgroundMesh, 0, !script->depthTest);
                if (!behind || script->backText)
                    submit(glyphMesh, fontTexture, !script->depthTest);
                continue;
            }
            submit(backgroundMesh, 0, !tag.sneaking);
            if (!tag.sneaking) {
                submit(glyphMesh, fontTexture, true);
                submit(badgeMesh, badgeTexture, true);
            }
            if (java || tag.sneaking) {
                submit(glyphMesh, fontTexture, false);
                submit(badgeMesh, badgeTexture, false);
            }
            if (in.nametagDepth && backgroundMesh) {
                const uint32_t mesh = backgroundMesh;
                UiDraw draw;
                draw.mesh = mesh;
                draw.material = DrawMaterial::Nametag;
                std::copy_n(&model[0][0], 16, draw.model);
                draw.premultiplied = false;
                draw.blend = 0;
                draw.colorWrite = false;
                draw.alphaWrite = false;
                draw.depth = true;
                draw.depthWrite = true;
                draw.alphaCutoff = 0.004f;
                renderer->UiSubmit(UiLayer::WorldLate, draw);
            }
        }
        // The layouts above may have drawn glyphs for the first time.
        ui::SyncFontTexture(*renderer, font, fontSync);
        tags.clear();
    }

    void EntityRenderer::DrawCracks(const FrameIn& in, const std::vector<BlockEntityDraw>& draws) {
        if (!renderer)
            return;
        for (const auto& c : in.cracks) {
            const std::string path =
                "textures/environment/destroy_stage_" + std::to_string(std::clamp(c.stage, 0, 9));
            auto it = textures.find(path);
            if (it == textures.end()) {
                Texture t;
                uint32_t id = 0;
                if (uiAssets.Image(path, t) && t.width > 0)
                    id = renderer->UiCreateTexture(t.width, t.height, t.pixels.data(), false);
                it = textures.emplace(path, id).first;
            }
            if (!it->second)
                continue;
            const glm::dvec3 d = glm::dvec3(c.x + 0.5, c.y + 0.5, c.z + 0.5) - in.camera;
            if (glm::dot(d, d) > 48.0 * 48.0)
                continue;
            const uint32_t white = 0xFFFFFFFFu;
            MeshBatch damage;
            auto& v = damage.vertices;
            auto& idx = damage.indices;
            const auto face = [&](glm::vec3 a, glm::vec3 b, glm::vec3 cc, glm::vec3 dd) {
                const glm::vec3 n = glm::abs(glm::cross(b - a, dd - a));
                const auto uv = [&](glm::vec3 p) {
                    if (n.y >= n.x && n.y >= n.z)
                        return glm::vec2(p.x, p.z);
                    if (n.z >= n.x)
                        return glm::vec2(p.x, 1.0f - p.y);
                    return glm::vec2(p.z, 1.0f - p.y);
                };
                const uint32_t base = static_cast<uint32_t>(v.size());
                for (const glm::vec3& p : {a, b, cc, dd}) {
                    const glm::vec2 t = uv(p);
                    v.push_back({p.x, p.y, p.z, white, t.x, t.y});
                }
                for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                    idx.push_back(base + i);
            };
            if (!BuildChestCrackMesh(draws, {c.x, c.y, c.z}, damage)) {
                const std::vector<std::array<float, 6>> fullCube{{0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f}};
                for (const std::array<float, 6>& b : c.boxes.empty() ? fullCube : c.boxes) {
                    const float x0 = b[0] - 0.002f, y0 = b[1] - 0.002f, z0 = b[2] - 0.002f;
                    const float x1 = b[3] + 0.002f, y1 = b[4] + 0.002f, z1 = b[5] + 0.002f;
                    face({x0, y1, z0}, {x1, y1, z0}, {x1, y1, z1}, {x0, y1, z1});
                    face({x0, y0, z1}, {x1, y0, z1}, {x1, y0, z0}, {x0, y0, z0});
                    face({x1, y1, z0}, {x0, y1, z0}, {x0, y0, z0}, {x1, y0, z0});
                    face({x0, y1, z1}, {x1, y1, z1}, {x1, y0, z1}, {x0, y0, z1});
                    face({x0, y1, z0}, {x0, y1, z1}, {x0, y0, z1}, {x0, y0, z0});
                    face({x1, y1, z1}, {x1, y1, z0}, {x1, y0, z0}, {x1, y0, z1});
                }
            }
            const uint32_t mesh = renderer->UiCreateFrameMesh(v.data(), static_cast<uint32_t>(v.size()),
                                                              idx.data(), static_cast<uint32_t>(idx.size()));
            if (!mesh)
                continue;
            pendingMeshes.push_back(mesh);
            glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(c.x, c.y, c.z));
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = it->second;
            std::copy_n(&model[0][0], 16, draw.model);
            draw.premultiplied = false;
            StyleFromMaterial(draw, "cracks_overlay");
            draw.alphaCutoff = 0.5f;
            draw.emissive = 2;
            draw.shadowOnly = shadowOnlyPass;
            renderer->UiSubmit(UiLayer::World, draw);
        }
    }

}
