#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include <string_view>
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/entity/NametagGlyphMesh.hpp"
#include "client/systems/model/ClassicVisuals.hpp"
#include "client/systems/text/FontTexture.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/entity/CapeGeometry.hpp"
#include "client/systems/entity/CapePhysics.hpp"

#include <cstdio>
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Paths.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/entity/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/Glint.hpp"

#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"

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
#include "client/systems/sprites/PerlinBadge.hpp"
#include "util/Strings.hpp"
#include "util/Angles.hpp"

namespace perlin::entity {
    using namespace std::string_view_literals;
    using attachable::Animation;
    using attachable::Pose;
    using molang::Value;

    namespace {
        void StyleFromMaterial(UiDraw& draw, const char* name) {
            const std::string_view materialName(name);
            if (materialName.starts_with("particles_"))
                draw.material = DrawMaterial::Particle;
            else if (materialName.starts_with("name_"))
                draw.material = DrawMaterial::Nametag;
            else if (materialName == "cracks_overlay")
                draw.material = DrawMaterial::Cracks;
            const material::Def* def = material::Registry::Instance().Get().Find(name);
            if (!def)
                return;
            const MaterialInfo m = InfoFromDef(*def);
            draw.depth = m.depthTest;
            draw.depthFunc = m.depthFunc;
            draw.depthWrite = m.depthWrite;
            draw.colorWrite = m.colorWrite;
            draw.alphaWrite = m.alphaWrite;
            draw.customBlend = false;
            if (!def->Blending()) {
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
    }

    void EntityRenderer::DrawShadow(const glm::dvec3& pos, float radius, float strength, const FrameIn& in) {
        if (PERLIN_ENV("PERLIN_SHADOW_DEBUG"))
            Log("shadow-0", "{} r {}", (in.groundY ? 1 : 0), radius);
        if (!in.groundY || radius <= 0.0f)
            return;
        const double ground = in.groundY(pos.x, pos.y + 0.5, pos.z);
        if (PERLIN_ENV("PERLIN_SHADOW_DEBUG"))
            Log("shadow-g", "y {} ground {}", pos.y, ground);
        if (ground < -500.0)
            return;
        const float height = static_cast<float>(pos.y - ground);
        if (PERLIN_ENV("PERLIN_SHADOW_DEBUG"))
            Log("shadow-in", "y {} ground {} r {}", pos.y, ground, radius);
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
        if (PERLIN_ENV("PERLIN_SHADOW_DEBUG"))
            Log("shadow", "pos {} ground {} alpha {} r {}", pos.y, ground, alpha, radius);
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
        const bool haveFire = !shadowOnlyPass && (in.screenFire || (in.fire && !in.fire->empty()));
        if (!renderer || ((!in.particles || in.particles->empty()) && !haveCustom && !haveFire)) {
            if (particleIdleFrames < 120 && ++particleIdleFrames == 120)
                particleBatchPool.Clear();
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
        std::vector<UiVertex> vertices;
        std::vector<uint32_t> indices;
        std::vector<int8_t> light;
        const auto submit = [&](UiLayer layer, UiDraw& draw, const Batch& b) {
            if (renderer->UiSubmitParticleQuads(layer, draw, b.quads))
                return;
            vertices.clear();
            indices.clear();
            light.clear();
            vertices.reserve(b.quads.size() * 4);
            indices.reserve(b.quads.size() * 12);
            light.reserve(b.quads.size() * 8);
            for (const auto& q : b.quads) {
                const auto& g = q.geometry;
                const uint32_t first = static_cast<uint32_t>(vertices.size());
                for (unsigned i = 0; i < 4; ++i) {
                    vertices.push_back({g.positions[i][0], g.positions[i][1], g.positions[i][2], g.abgr,
                                        g.uv[i == 1 || i == 2 ? 2 : 0], g.uv[i < 2 ? 3 : 1]});
                    light.push_back(q.blockLight);
                    light.push_back(q.skyLight);
                }
                for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u, 0u, 2u, 1u, 0u, 3u, 2u})
                    indices.push_back(first + k);
            }
            draw.mesh = renderer->UiCreateFrameMesh(vertices.data(), static_cast<uint32_t>(vertices.size()),
                                                    indices.data(), static_cast<uint32_t>(indices.size()));
            if (!draw.mesh)
                return;
            pendingMeshes.push_back(draw.mesh);
            draw.vertexLight = light.data();
            renderer->UiSubmit(layer, draw);
        };
        std::unordered_map<int, Batch> batches;
        static const std::vector<particle::Quad> noQuads;
        for (const particle::Quad& q : in.particles ? *in.particles : noQuads) {
            Batch& b = batches.try_emplace(q.terrainTile, particleBatchPool).first->second;
            const glm::vec3 c = glm::vec3(q.centre - base);
            glm::vec3 r = right * q.half;
            glm::vec3 u = up * q.half;
            if (q.shriekFace) {
                constexpr float tilt = -1.0472f;
                r = glm::vec3(q.shriekFace * q.half, 0, 0);
                u = glm::vec3(0, std::cos(tilt), std::sin(tilt)) * q.half;
            } else if (q.roll != 0) {
                const float sine = std::sin(q.roll);
                const float cosine = std::cos(q.roll);
                r = (right * cosine + up * sine) * q.half;
                u = (up * cosine - right * sine) * q.half;
            }
            const glm::vec3 p0 = c - r - u, p1 = c + r - u, p2 = c + r + u, p3 = c - r + u;
            b.quads.push_back(
                {{{{p0.x, p0.y, p0.z}, {p1.x, p1.y, p1.z}, {p2.x, p2.y, p2.z}, {p3.x, p3.y, p3.z}},
                  q.abgr,
                  {q.u0, q.v0, q.u1, q.v1}},
                 q.blockLight,
                 q.skyLight});
        }
        const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(base));
        if (haveCustom || haveFire) {
            particle::CameraView view;
            view.position = in.camera;
            view.right = right;
            view.up = up;
            view.forward = forward;
            static std::vector<particle::CustomQuad> custom;
            custom.clear();
            if (haveCustom)
                in.dataParticles->Collect(view, in.dataWorld, custom);
            if (haveFire) {
                const int64_t tick = static_cast<int64_t>(std::floor(std::max(in.worldTicks, 0.0)));

                const auto frameRows = [&](int frames, float& top, float& bottom) {
                    const int frame = frames > 1 ? static_cast<int>(tick % frames) : 0;
                    top = static_cast<float>(frame) / static_cast<float>(std::max(frames, 1));
                    bottom = static_cast<float>(frame + 1) / static_cast<float>(std::max(frames, 1));
                };
                const auto flameName = [&](int layer, bool soul) {
                    std::string name = std::string("textures/blocks/") + (soul ? "soul_fire_" : "fire_") +
                                       (layer % 2 == 0 ? "0" : "1");
                    if (soul && FlipbookFrames(name) == 0)
                        name = std::string("textures/blocks/fire_") + (layer % 2 == 0 ? "0" : "1");
                    return name;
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
                            const std::string name = flameName(layer, sprite.soul);
                            const int frames = FlipbookFrames(name);
                            if (frames == 0)
                                break;
                            particle::CustomQuad q;
                            q.texture = name;
                            q.blend = 2;
                            q.centre = sprite.pos + glm::dvec3((flatForward * ((zBase + depth) * scale)) +
                                                               glm::vec3(0.0f, (0.7f + lift) * scale, 0.0f));
                            q.right = flatRight * (half * scale);
                            q.up = glm::vec3(0.0f, 0.7f * scale, 0.0f);
                            frameRows(frames, q.v0, q.v1);

                            const bool flipped = (layer / 2) % 2 == 0;
                            q.u0 = flipped ? 0.0f : 1.0f;
                            q.u1 = flipped ? 1.0f : 0.0f;
                            custom.push_back(std::move(q));
                            remaining -= 0.45f;
                            lift += 0.45f;
                            half *= 0.9f;
                            depth += 0.03f;
                        }
                    }

                if (in.screenFire) {
                    const std::string name = "textures/blocks/fire_1";
                    if (const int frames = FlipbookFrames(name); frames > 0) {
                        const auto toWorld = [&](const glm::vec3& v) {
                            return right * v.x + up * v.y + forward * -v.z;
                        };
                        for (int copy = 0; copy < 2; copy++) {
                            const float side = static_cast<float>(copy * 2 - 1);
                            const glm::mat4 place =
                                glm::translate(glm::mat4(1.0f), glm::vec3(-side * 0.24f, -0.3f, 0.0f)) *
                                glm::rotate(glm::mat4(1.0f), side * 10.0f * kDeg, glm::vec3(0, 1, 0));
                            const glm::mat3 turn(place);
                            particle::CustomQuad q;
                            q.texture = name;
                            q.blend = 3;
                            q.abgr = 0xE6FFFFFFu;
                            q.centre =
                                in.camera + glm::dvec3(toWorld(glm::vec3(place * glm::vec4(0, 0, -0.5f, 1))));
                            q.right = toWorld(turn * glm::vec3(0.5f, 0, 0));
                            q.up = toWorld(turn * glm::vec3(0, 0.5f, 0));
                            frameRows(frames, q.v0, q.v1);
                            q.u0 = 1.0f;
                            q.u1 = 0.0f;
                            custom.push_back(std::move(q));
                        }
                    }
                }
            }
            // Views refer to the completed custom vector, which is not
            // modified while grouping/submitting. Same lexical batch order.
            std::map<std::pair<std::string_view, int>, Batch> grouped;
            for (const particle::CustomQuad& q : custom) {
                Batch& b =
                    grouped
                        .try_emplace(std::make_pair(std::string_view(q.texture), q.blend), particleBatchPool)
                        .first->second;
                const glm::vec3 c = glm::vec3(q.centre - base);
                const glm::vec3 p0 = c - q.right - q.up, p1 = c + q.right - q.up, p2 = c + q.right + q.up,
                                p3 = c - q.right + q.up;
                b.quads.push_back(
                    {{{{p0.x, p0.y, p0.z}, {p1.x, p1.y, p1.z}, {p2.x, p2.y, p2.z}, {p3.x, p3.y, p3.z}},
                      q.abgr,
                      {q.u0, q.v0, q.u1, q.v1}},
                     q.blockLight,
                     q.skyLight});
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
                std::copy_n(&model[0][0], 16, draw.model);
                draw.premultiplied = false;
                StyleFromMaterial(draw, keyPair.second == 1
                                            ? "particles_add"
                                            : (keyPair.second >= 2 ? "particles_blend" : "particles_alpha"));
                draw.alphaCutoff = keyPair.second == 0 ? 0.5f : 0.02f;

                if (keyPair.second == 3)
                    draw.depth = false;
                draw.emissive = 2;
                draw.shadowOnly = shadowOnlyPass;
                submit(keyPair.second == 3 ? UiLayer::WorldLate : UiLayer::World, draw, b);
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
        ui::McFont& font = ui::McFont::Instance();
        ui::SyncFontTexture(*renderer, font, fontSync, false);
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
        std::stable_sort(tags.begin(), tags.end(), [&](const Tag& a, const Tag& b) {
            const auto da = a.at - in.camera, db = b.at - in.camera;
            return glm::dot(da, da) > glm::dot(db, db);
        });
        for (const Tag& tag : tags) {
            const float kScale = tag.javaEdition ? 0.026666667f : 0.025f;
            static thread_local std::vector<std::string_view> rows;
            rows.clear();
            const std::string_view label = tag.text;
            for (size_t start = 0;;) {
                const size_t nl = label.find('\n', start);
                rows.push_back(label.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
                if (nl == std::string::npos)
                    break;
                start = nl + 1;
            }
            static thread_local std::vector<UiVertex> bgV, glyphV, badgeV;
            static thread_local std::vector<uint32_t> bgI, textI, glyphI, badgeI;
            badgeV.clear();
            badgeI.clear();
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
            bgI.clear();
            textI.clear();
            glyphI.clear();
            const auto corner = [&](float x, float y) {
                return right * (x * kScale) + up * (-y * kScale);
            };

            const auto quad = [&](std::vector<UiVertex>& vv, std::vector<uint32_t>& ii, float x0, float y0,
                                  float x1, float y1, float u0, float v0, float u1, float v1, uint32_t color,
                                  float slantTop = 0.0f, float slantBottom = 0.0f) {
                const uint32_t base = static_cast<uint32_t>(vv.size());
                const glm::vec3 p0 = corner(x0 + slantBottom, y1), p1 = corner(x1 + slantBottom, y1),
                                p2 = corner(x1 + slantTop, y0), p3 = corner(x0 + slantTop, y0);
                vv.push_back({p0.x, p0.y, p0.z, color, u0, v1});
                vv.push_back({p1.x, p1.y, p1.z, color, u1, v1});
                vv.push_back({p2.x, p2.y, p2.z, color, u1, v0});
                vv.push_back({p3.x, p3.y, p3.z, color, u0, v0});
                for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                    ii.push_back(base + i);
            };

            ui::FormatState style;
            for (size_t row = 0; row < rows.size(); row++) {
                const std::string_view text = rows[row];
                const float rowY = (static_cast<float>(row) - static_cast<float>(rows.size() - 1)) * 10.0f;

                const bool badge = static_cast<int>(row) == badgeRow;
                constexpr float kBadge = 8.0f, kBadgeGap = 1.5f;
                const float textWidth = font.Width(text, 1.0f, style.bold);
                const float width = textWidth + (badge ? kBadge + kBadgeGap : 0.0f);
                const float left = -width * 0.5f;
                if (badge)
                    quad(badgeV, badgeI, left, rowY - 0.5f, left + kBadge, rowY + 7.5f, 0.0f, 0.0f, 1.0f,
                         1.0f, 0xFFFFFFFFu);

                const bool joinsNext = row + 1 < rows.size() && !rows[row + 1].empty();
                if (!text.empty() && in.nametagBackground)
                    quad(bgV, bgI, left - 1.0f, rowY - 1.0f, left + width + 1.0f,
                         rowY + (joinsNext ? 9.0f : 8.0f), 0, 0, 0, 0, PackColor(glm::vec3(0.0f), 0.25f));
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
                    const ui::McFont::Glyph& g = font.Get(style.obfuscated ? font.Obfuscated(cp) : cp);
                    if (g.width > 0) {
                        const uint32_t rgb = style.hasColor ? style.rgb : 0xFFFFFFu;
                        const glm::vec3 col =
                            glm::vec3(static_cast<float>((rgb >> 16) & 0xFF),
                                      static_cast<float>((rgb >> 8) & 0xFF), static_cast<float>(rgb & 0xFF)) /
                            255.0f;
                        const float y0 = rowY + g.top, y1 = y0 + g.height;
                        const float slantTop = style.italic ? 1.0f - 0.25f * (y0 - rowY) : 0.0f,
                                    slantBottom = style.italic ? 1.0f - 0.25f * (y1 - rowY) : 0.0f;

                        for (int pass = 0; pass < (style.bold ? 2 : 1); pass++) {
                            const float x0 = pen + g.left + static_cast<float>(pass);
                            if (in.nametagShadow)
                                quad(glyphV, glyphI, x0 + 1.0f, y0 + 1.0f, x0 + 1.0f + g.width, y1 + 1.0f,
                                     g.u0, g.v0, g.u1, g.v1,
                                     PackColor(g.colored ? glm::vec3(0.25f) : col * 0.25f), slantTop,
                                     slantBottom);
                            quad(glyphV, textI, x0, y0, x0 + g.width, y1, g.u0, g.v0, g.u1, g.v1,
                                 PackColor(g.colored ? glm::vec3(1.0f) : col), slantTop, slantBottom);
                        }
                    }
                    pen += static_cast<float>(g.advance) + (style.bold ? 1.0f : 0.0f);
                }
            }
            FinishNametagGlyphs(glyphI, textI);
            glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(tag.at.x, tag.at.y, tag.at.z));
            static thread_local std::vector<UiVertex> faded;
            const auto submit = [&](const std::vector<UiVertex>& vv, const std::vector<uint32_t>& ii,
                                    uint32_t texture, bool seeThrough, float alpha) -> uint32_t {
                if (vv.empty())
                    return 0;
                const UiVertex* source = vv.data();
                if (alpha != 1.0f) {
                    faded.assign(vv.begin(), vv.end());
                    for (UiVertex& v : faded) {
                        const uint32_t a = static_cast<uint32_t>(static_cast<float>(v.abgr >> 24) * alpha);
                        v.abgr = (v.abgr & 0x00FFFFFFu) | (a << 24);
                    }
                    source = faded.data();
                }
                const uint32_t mesh = renderer->UiCreateFrameMesh(
                    source, static_cast<uint32_t>(vv.size()), ii.data(), static_cast<uint32_t>(ii.size()));
                if (!mesh)
                    return 0;
                pendingMeshes.push_back(mesh);
                UiDraw draw;
                draw.mesh = mesh;
                draw.texture = texture;
                std::copy_n(&model[0][0], 16, draw.model);
                draw.premultiplied = false;
                StyleFromMaterial(draw, texture ? (seeThrough ? "name_tag_text" : "name_text_depth_tested")
                                                : (seeThrough ? "name_tag" : "name_tag_depth_tested"));
                draw.blend = 1;
                draw.customBlend = false;
                draw.alphaCutoff = 0.004f;
                draw.cull = CullMode::None;
                draw.depth = !seeThrough;
                draw.depthFunc = DepthFunc::LessEqual;
                draw.depthWrite = false;
                draw.emissive = 2;
                renderer->UiSubmit(UiLayer::WorldLate, draw);
                return mesh;
            };
            const uint32_t backgroundMesh = submit(bgV, bgI, 0, !tag.sneaking, 1.0f);
            constexpr float faint = 32.0f / 255.0f;
            if (!tag.sneaking) {
                submit(glyphV, glyphI, fontTexture, true, faint);
                submit(badgeV, badgeI, badgeTexture, true, faint);
            }
            const float opacity = tag.sneaking ? (tag.javaEdition ? faint : 0.5f) : 1.0f;
            submit(glyphV, glyphI, fontTexture, false, opacity);
            submit(badgeV, badgeI, badgeTexture, false, opacity);
            if (in.nametagDepth && !bgV.empty()) {
                // The depth-only pass uses the exact same background vertices and indices.
                const uint32_t mesh =
                    backgroundMesh
                        ? backgroundMesh
                        : renderer->UiCreateFrameMesh(bgV.data(), static_cast<uint32_t>(bgV.size()),
                                                      bgI.data(), static_cast<uint32_t>(bgI.size()));
                if (mesh) {
                    if (!backgroundMesh)
                        pendingMeshes.push_back(mesh);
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
        }
        tags.clear();
    }

    void EntityRenderer::DrawCracks(const FrameIn& in) {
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
            std::vector<UiVertex> v;
            std::vector<uint32_t> idx;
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
