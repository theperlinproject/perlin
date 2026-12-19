#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include <string_view>
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/model/SpearTiming.hpp"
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
#include "util/SimClock.hpp"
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
        void BakeColorMask(Texture& t, uint32_t rgb) {
            const uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
            for (size_t i = 0; i + 3 < t.pixels.size(); i += 4) {
                uint8_t* p = &t.pixels[i];
                if (p[3] == 0)
                    continue;
                if (p[3] >= 128) {
                    p[0] = static_cast<uint8_t>(p[0] * r / 255);
                    p[1] = static_cast<uint8_t>(p[1] * g / 255);
                    p[2] = static_cast<uint8_t>(p[2] * b / 255);
                }
                p[3] = 255;
            }
        }

        void SplitEmissive(Texture& t, bool eyes) {
            for (size_t i = 3; i < t.pixels.size(); i += 4) {
                uint8_t& a = t.pixels[i];
                const bool glow = a > 0 && a < 255;
                a = glow ? 255 : eyes ? 0 : a;
            }
        }
    }
    namespace {

        bool FacesCamera(const std::string& type) {
            return type == "minecraft:snowball" || type == "minecraft:egg" ||
                   type == "minecraft:ender_pearl" || type == "minecraft:splash_potion" ||
                   type == "minecraft:lingering_potion" || type == "minecraft:xp_bottle" ||
                   type == "minecraft:fireball" || type == "minecraft:small_fireball" ||
                   type == "minecraft:dragon_fireball" || type == "minecraft:eye_of_ender_signal" ||
                   type == "minecraft:fishing_hook";
        }

    }
    void EntityRenderer::Draw(const Entity& e, const View& v, std::span<const Layer> layers, float scale,
                              const FrameIn& in, const FrameIn::ModStyle* style) {
        static const glm::vec3 l0 = glm::normalize(glm::vec3(0.2f, 1.0f, -0.7f));
        static const glm::vec3 l1 = glm::normalize(glm::vec3(-0.2f, 1.0f, 0.7f));
        const bool builtinPlayer = e.isPlayer && bedrock::UsePlayerPose(false, v.fp, in.bedrockAnimations);
        const ClientEntityDef* bd = builtinPlayer ? nullptr : assets.Entity(e.type);
        const bool billboard = bd && bd->billboard;
        const bool faceCamera = !fpModel && (billboard || FacesCamera(e.type));

        float toCameraYaw = 0.0f, toCameraPitch = 0.0f;
        if (faceCamera) {
            const glm::dvec3 d = in.camera - (v.pos + glm::dvec3(0.0, 0.15, 0.0));
            const double flat = std::sqrt(d.x * d.x + d.z * d.z);
            toCameraYaw = static_cast<float>(std::atan2(-d.x, d.z) * 180.0 / 3.14159265358979);
            toCameraPitch =
                static_cast<float>(-std::atan2(d.y, std::max(flat, 1e-6)) * 180.0 / 3.14159265358979);
        }
        const bool mirrored = !fpModel;
        const float rotation = fpModel ? 180.0f : faceCamera ? -toCameraYaw : -v.yaw;
        const glm::mat4 mirrorZ =
            mirrored ? glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) : glm::mat4(1.0f);
        const glm::mat4 tilt = faceCamera
                                   ? glm::rotate(glm::mat4(1.0f), toCameraPitch * kDeg, glm::vec3(1, 0, 0))
                                   : glm::mat4(1.0f);
        const glm::mat3 rot =
            glm::mat3(glm::rotate(glm::mat4(1.0f), rotation * kDeg, glm::vec3(0, 1, 0)) * tilt * mirrorZ);
        glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(v.pos));
        model = glm::rotate(model, rotation * kDeg, glm::vec3(0, 1, 0)) * tilt * mirrorZ;
        if (v.deathTime > 0.0f) {
            const float t = v.deathTime * 20.0f;
            const float f = std::min(std::sqrt(std::max(0.0f, (t - 1.0f) / 20.0f * 1.6f)), 1.0f);
            model = glm::translate(model, glm::vec3(0, 0.0f, 0));
            model = glm::rotate(model, f * 90.0f * kDeg, glm::vec3(0, 0, 1));
        }
        const float bodyPitch = e.isPlayer ? java::PlayerBodyPitch(e.sleeping, v.glideTime, v.pitch) : 0.0f;
        if (bodyPitch != 0.0f)
            model = glm::rotate(model, bodyPitch * kDeg, glm::vec3(1, 0, 0));
        if (e.isSelf && (in.ownPose.x != 0.0f || in.ownPose.y != 0.0f || in.ownPose.z != 0.0f)) {
            model = glm::translate(model, glm::vec3(0.0f, 0.9f, 0.0f));
            model = glm::rotate(model, in.ownPose.y * kDeg, glm::vec3(0, 1, 0));
            model = glm::rotate(model, in.ownPose.x * kDeg, glm::vec3(1, 0, 0));
            model = glm::rotate(model, in.ownPose.z * kDeg, glm::vec3(0, 0, 1));
            model = glm::translate(model, glm::vec3(0.0f, -0.9f, 0.0f));
        }
        if (e.type == "minecraft:arrow" || e.type == "minecraft:thrown_trident") {
            model = motion::OrientModel(model, e.type, v.pitch, scale, e.javaEdition);
            if (anim::ClassicThirdPerson(in.bedrockAnimations) && e.arrowShakeTicks > 0)
                model = glm::rotate(model, classic::ArrowShake(e.arrowShakeTicks - in.partialTick) * kDeg,
                                    glm::vec3(1, 0, 0));
        }
        model = glm::scale(model,
                           glm::vec3(scale / 16.0f) * (style ? style->scale : glm::vec3(1.0f)) * v.axisScale);
        glm::vec3 light(1.0f);
        if (in.light)
            light = in.light(v.pos + glm::dvec3(0.0, 1.0, 0.0));
        const bool packLit = renderer->JavaPackDrawing() && !dollModel;
        glm::ivec2 levels(-1, -1);
        if (packLit && in.lightLevels)
            levels = in.lightLevels(v.pos + glm::dvec3(0.0, 1.0, 0.0));
        if (fpModel) {
            model = *fpModel;
            if (fp)
                light = fp->light;
        }
        if (dollModel) {
            const float dollRotation = dollFacing ? *dollFacing : rotation;
            model =
                *dollModel * glm::rotate(glm::mat4(1.0f), dollRotation * kDeg, glm::vec3(0, 1, 0)) * mirrorZ;
            if (dollLayer == UiLayer::HudDoll && bodyPitch != 0.0f)
                model = glm::rotate(model, bodyPitch * kDeg, glm::vec3(1, 0, 0));
            model = glm::scale(model, glm::vec3(scale / 16.0f) * v.axisScale);
            light = glm::vec3(1.0f);
        }
        const float hurt = in.HurtTint(v.hurtTimer);

        // The common one-layer and already sorted models need no temporary
        // allocation or sort. Preserve the old stable blend order otherwise.
        const auto blendLess = [](const Layer& a, const Layer& b) {
            return static_cast<int>(a.material.blend) < static_cast<int>(b.material.blend);
        };
        std::vector<const Layer*> ordered;
        if (!std::ranges::is_sorted(layers, blendLess)) {
            ordered.reserve(layers.size());
            for (const Layer& l : layers)
                ordered.push_back(&l);
            std::ranges::stable_sort(ordered, [&](const Layer* a, const Layer* b) {
                return blendLess(*a, *b);
            });
        }
        const bool hideBody =
            e.Has(flag::Invisible) && !e.spectator && !v.fp && (!dollModel || dollLayer == UiLayer::HudDoll);
        for (size_t layerIndex = 0; layerIndex < layers.size(); ++layerIndex) {
            const Layer& layer = ordered.empty() ? layers[layerIndex] : *ordered[layerIndex];
            if (hideBody && layer.body && layer.material.emissive != 3)
                continue;
            // Mod styling only overrides texture/tint/scale. Do not deep-copy quads or bones.
            const std::string& texturePath =
                style && !style->texture.empty() && &layer == layers.data() ? style->texture : layer.texture;
            float styledTint[4];
            const float* layerTint = layer.tint;
            if (style) {
                for (int i = 0; i < 4; ++i)
                    styledTint[i] = layer.tint[i] * style->tint[i];
                layerTint = styledTint;
            }
            const bool packSplit = packLit && (layer.material.emissive == 1 || layer.material.emissive == 3);
            uint32_t texture = 0;
            uint32_t eyesTexture = 0;
            if (texturePath == "#skin")
                texture = TextureFor(e, "default");
            else if (texturePath == "#cape")
                texture = TextureFor(e, "cape");
            else if (texturePath == "#capemodel")
                texture = TextureFor(e, "capemodel");
            else {
                char maskKey[16] = "";
                if (layer.material.colorMask)
                    std::snprintf(maskKey, sizeof(maskKey), "#mask%06x", layer.maskRgb & 0xFFFFFFu);

                const auto fetch = [&](const char* split) {
                    // One key buffer for every layer: no string is built per layer per frame.
                    thread_local std::string key;
                    key.assign(texturePath).append(maskKey).append(layer.uvAnim ? "#repeat" : "").append(split);
                    if (const auto it = textures.find(key); it != textures.end())
                        return it->second;
                    auto job = decoding.find(key);
                    if (job == decoding.end()) {
                        // Decoding a texture the first time it is drawn stalled whole frames when a
                        // server spawned many new entity types at once: decode it on a worker.
                        const bool mask = layer.material.colorMask;
                        const uint32_t maskRgb = layer.maskRgb;
                        const std::string splitMode = split;
                        job = decoding
                                  .emplace(key, std::async(std::launch::async,
                                                           [this, path = texturePath, mask, maskRgb, splitMode] {
                                                               DecodedTexture d;
                                                               Texture& t = d.texture;
                                                               d.found = uiAssets.Image(path, t) && t.width > 0;
                                                               if (!d.found)
                                                                   return d;
                                                               if (mask)
                                                                   BakeColorMask(t, maskRgb);
                                                               bool glow = splitMode.empty();
                                                               for (size_t i = 3; !glow && i < t.pixels.size(); i += 4)
                                                                   glow = t.pixels[i] > 0 && t.pixels[i] < 255;
                                                               if (!splitMode.empty())
                                                                   SplitEmissive(t, splitMode[1] == 'e');
                                                               d.upload = glow || splitMode[1] != 'e';
                                                               return d;
                                                           }))
                                  .first;
                    }
                    if (job->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                        return uint32_t{0};
                    DecodedTexture d = job->second.get();
                    decoding.erase(job);
                    uint32_t id = 0;
                    if (d.found && d.upload)
                        id = renderer->UiCreateTexture(d.texture.width, d.texture.height, d.texture.pixels.data(),
                                                       false, layer.uvAnim);
                    else if (!d.found && !warned[texturePath]) {
                        warned[texturePath] = true;
                        Log("entity", "texture {} not found", texturePath);
                    }
                    textures.emplace(key, id);
                    return id;
                };
                texture = fetch(packSplit ? "#body" : "");
                if (packSplit)
                    eyesTexture = fetch("#eyes");
            }
            if (PERLIN_ENV("PERLIN_ENTITY_DEBUG") && !warned["draw:" + e.type + texturePath]) {
                warned["draw:" + e.type + texturePath] = true;
                Log("entity", "  draw {} tex {} id {} scale {} pos {},{},{} quads {}", e.type, texturePath,
                    texture, scale, v.pos.x, v.pos.y, v.pos.z, layer.quads.size());
            }
            if (packSplit && layer.material.emissive == 3) {
                texture = eyesTexture;
                eyesTexture = 0;
            }
            if (!texture)
                continue;
            static thread_local std::vector<UiVertex> vertices;
            vertices.clear();
            const float layerHurt = layer.material.hurtTint ? hurt : 0.0f;
            const bool fullbright = layer.material.emissive == 2;
            const glm::vec3 tint(layerTint[0], layerTint[1], layerTint[2]);
            const glm::vec3 layerLight = layer.ignoreLighting ? glm::vec3(layer.lightMultiplier) : light;
            const auto colorFor = [&](const glm::vec3& normal) {
                const glm::vec3 n = rot * normal;
                const float lit =
                    !layer.material.faceShading
                        ? 1.0f
                        : std::min(1.0f, (std::max(0.0f, glm::dot(n, l0)) + std::max(0.0f, glm::dot(n, l1))) *
                                                 0.6f +
                                             0.4f);
                return fullbright || packLit ? PackColor(tint, layerTint[3])
                                             : PackColor(layerLight * lit * tint, layerTint[3]);
            };
            uint32_t mesh = 0;
            if (layer.skin && !layer.bones.empty()) {
                SkinCache& skin = *layer.skin;
                if (skin.gpu && !renderer->UiSkinValid(skin.gpu))
                    skin.gpu = 0;
                const bool cpuSkin = !packLit && !skinUnsupported &&
                                     renderer->UiPreferCpuSkin(static_cast<uint32_t>(skin.vertices.size()));
                if (!packLit && !cpuSkin && !skin.gpu && !skinUnsupported)
                    skin.gpu = renderer->UiCreateSkin(skin.vertices.data(),
                                                      static_cast<uint32_t>(skin.vertices.size()));
                if (!packLit && !cpuSkin && skin.gpu) {
                    SkinDraw sd;
                    sd.bones = &layer.bones[0][0][0];
                    sd.boneCount = static_cast<uint32_t>(layer.bones.size());
                    std::memcpy(sd.rot, &rot[0][0], sizeof(sd.rot));
                    sd.light[0] = layerLight.x;
                    sd.light[1] = layerLight.y;
                    sd.light[2] = layerLight.z;
                    std::memcpy(sd.tint, layerTint, sizeof(sd.tint));
                    sd.uvScale[0] = layer.uvScale[0];
                    sd.uvScale[1] = layer.uvScale[1];
                    sd.uvOffset[0] = layer.uvOffset[0];
                    sd.uvOffset[1] = layer.uvOffset[1];
                    sd.shade = layer.material.faceShading;
                    sd.flat = fullbright || packLit;
                    if (!layer.skinBoundsReady) {
                        glm::vec3 lo(0.0f), hi(0.0f);
                        bool any = false;
                        for (size_t b = 0; b < skin.boxes.size() && b < layer.bones.size(); b++) {
                            const attachable::SkinBox& box = skin.boxes[b];
                            const glm::mat4& m = layer.bones[b];
                            if (!box.used || m[3][3] == 0.0f)
                                continue;
                            for (int c = 0; c < 8; c++) {
                                const glm::vec3 corner((c & 1) ? box.hi.x : box.lo.x,
                                                       (c & 2) ? box.hi.y : box.lo.y,
                                                       (c & 4) ? box.hi.z : box.lo.z);
                                const glm::vec3 w = glm::vec3(m * glm::vec4(corner, 1.0f));
                                lo = any ? glm::min(lo, w) : w;
                                hi = any ? glm::max(hi, w) : w;
                                any = true;
                            }
                        }
                        if (any) {
                            const glm::vec3 centre = (lo + hi) * 0.5f;
                            sd.bounds[0] = centre.x;
                            sd.bounds[1] = centre.y;
                            sd.bounds[2] = centre.z;
                            sd.bounds[3] = glm::length(hi - centre);
                        }
                        std::copy_n(sd.bounds, 4, layer.skinBounds.begin());
                        layer.skinBoundsReady = true;
                    } else {
                        std::copy_n(layer.skinBounds.begin(), 4, sd.bounds);
                    }
                    mesh = renderer->UiCreateSkinnedFrameMesh(skin.gpu, sd);
                } else if (!packLit && !cpuSkin) {
                    skinUnsupported = true;
                }
                if (!mesh) {
                    auto& cached = skin.cpu;
                    // Only cache the bounded CPU path. Compare all inputs by
                    // their representations, including the model-local pose.
                    std::array<float, 20> poseKey{};
                    const bool cacheable = cpuSkin && skin.vertices.size() <= 192 && layer.bones.size() <= 64;
                    const bool flat = fullbright || packLit;
                    if (cacheable) {
                        std::copy_n(&rot[0][0], 9, poseKey.begin());
                        std::copy_n(&layerLight[0], 3, poseKey.begin() + 9);
                        std::copy_n(layerTint, 4, poseKey.begin() + 12);
                        std::copy_n(layer.uvScale, 2, poseKey.begin() + 16);
                        std::copy_n(layer.uvOffset, 2, poseKey.begin() + 18);
                    }
                    const bool hit =
                        cacheable && cached.valid && cached.flat == flat &&
                        cached.shade == layer.material.faceShading &&
                        cached.bones.size() == layer.bones.size() &&
                        std::memcmp(cached.values.data(), poseKey.data(), sizeof(poseKey)) == 0 &&
                        std::memcmp(cached.bones.data(), layer.bones.data(),
                                    layer.bones.size() * sizeof(glm::mat4)) == 0;
                    if (hit) {
                        vertices = cached.vertices;
                    } else {
                        const auto start = cpuSkin ? std::chrono::steady_clock::now()
                                                   : std::chrono::steady_clock::time_point{};
                        const size_t quadCount = skin.vertices.size() / 4;
                        vertices.reserve(skin.vertices.size());
                        for (size_t qi = 0; qi < quadCount; qi++) {
                            const SkinVertex* sv = &skin.vertices[qi * 4];
                            if (sv->bone >= layer.bones.size())
                                continue;
                            const glm::mat4& m = layer.bones[sv->bone];
                            if (m[3][3] == 0.0f && m[0][0] == 0.0f && m[1][1] == 0.0f && m[2][2] == 0.0f)
                                continue;
                            const glm::vec3 posed = glm::mat3(m) * glm::vec3(sv->nx, sv->ny, sv->nz);
                            const float len = glm::length(posed);
                            const uint32_t color =
                                colorFor(len > 1e-6f ? posed / len : glm::vec3(0.0f, 1.0f, 0.0f));
                            for (int k = 0; k < 4; k++) {
                                const glm::vec3 p = glm::vec3(m * glm::vec4(sv[k].x, sv[k].y, sv[k].z, 1.0f));
                                vertices.push_back({p.x, p.y, p.z, color,
                                                    sv[k].u * layer.uvScale[0] + layer.uvOffset[0],
                                                    sv[k].v * layer.uvScale[1] + layer.uvOffset[1]});
                            }
                        }
                        if (cacheable) {
                            cached.values = poseKey;
                            cached.bones = layer.bones;
                            cached.vertices = vertices;
                            cached.shade = layer.material.faceShading;
                            cached.flat = flat;
                            cached.valid = true;
                        }
                        if (cpuSkin) {
                            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                std::chrono::steady_clock::now() - start)
                                                .count();
                            if (ns > 0)
                                renderer->UiReportCpuSkin(static_cast<uint32_t>(skin.vertices.size()),
                                                          static_cast<uint64_t>(ns));
                        }
                    }
                }
            } else {
                vertices.reserve(layer.quads.size() * 4);
                for (const attachable::Quad& q : layer.quads) {
                    const uint32_t color = colorFor(q.n);
                    for (int i = 0; i < 4; i++)
                        vertices.push_back({q.p[i].x, q.p[i].y, q.p[i].z, color,
                                            q.uv[i].x * layer.uvScale[0] + layer.uvOffset[0],
                                            q.uv[i].y * layer.uvScale[1] + layer.uvOffset[1]});
                }
            }
            if (!mesh && !vertices.empty())
                mesh =
                    renderer->UiCreateFrameQuadMesh(vertices.data(), static_cast<uint32_t>(vertices.size()));
            if (PERLIN_ENV("PERLIN_ENTITY_DEBUG") && !warned["mesh:" + e.type] && !vertices.empty()) {
                warned["mesh:" + e.type] = true;
                std::cout << "[entity]   mesh " << mesh << " verts " << vertices.size() << " v0 "
                          << vertices[0].x << "," << vertices[0].y << "," << vertices[0].z << " uv "
                          << vertices[0].u << "," << vertices[0].v << " color " << std::hex
                          << vertices[0].abgr << std::dec << std::endl;
            }
            if (!mesh)
                continue;
            pendingMeshes.push_back(mesh);
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = texture;
            std::copy_n(&model[0][0], 16, draw.model);
            draw.premultiplied = false;
            using Blend = MaterialInfo::Blend;
            const bool emissiveTexture = layer.material.emissive == 1 || layer.material.emissive == 3;
            draw.alphaCutoff = layer.material.blend == Blend::AlphaTest && emissiveTexture && !packSplit
                                   ? 0.5f / 255.0f
                               : layer.material.blend == Blend::AlphaTest ? 0.1f
                               : layer.material.blend == Blend::Opaque    ? 0.0f
                                                                          : 0.01f;
            if (layer.material.blend == Blend::AlphaTest || layer.material.blend == Blend::Opaque)
                draw.blend = 0;
            else
                draw.blend = layer.material.blend == Blend::Additive ? 2 : 1;
            draw.material = DrawMaterial::Entity;
            draw.player = e.isPlayer;
            draw.entityType = e.type.c_str();
            if (fullbright || layer.ignoreLighting) {
                draw.blockLight = 15;
                draw.skyLight = 15;
            } else if (levels.x >= 0) {
                draw.blockLight = static_cast<int8_t>(levels.x);
                draw.skyLight = static_cast<int8_t>(levels.y);
            }
            draw.colorMask = layer.material.colorMask;
            draw.emissive = packSplit ? (layer.material.emissive == 3 ? 3 : 0) : layer.material.emissive;

            const float* overlay = layerHurt > 0.0f && layer.hurtColor[3] > 0.0f ? layer.hurtColor
                                   : layer.hasFireColor && e.Has(flag::Onfire)   ? layer.fireColor
                                   : layer.hasOverlay && layer.overlay[3] > 0.0f ? layer.overlay
                                                                                 : nullptr;
            if (overlay)
                std::copy_n(overlay, 4, draw.overlay);
            draw.depthWrite = layer.material.depthWrite && draw.blend != 2;
            draw.depth = layer.material.depthTest;
            draw.depthFunc = layer.material.depthFunc;

            CullMode cull = layer.material.noCull ? CullMode::None : layer.material.cull;
            if (cull != CullMode::None && glm::determinant(glm::mat3(model)) < 0.0f)
                cull = cull == CullMode::Back ? CullMode::Front : CullMode::Back;
            draw.cull = cull;
            draw.colorWrite = layer.material.colorWrite;
            draw.alphaWrite = layer.material.alphaWrite;
            if (layer.material.customBlend && layer.material.blend != Blend::AlphaTest &&
                layer.material.blend != Blend::Opaque) {
                draw.customBlend = true;
                draw.blendSrc = layer.material.blendSrc;
                draw.blendDst = layer.material.blendDst;
            }
            if (fpModel && PERLIN_ENV("PERLIN_FP_DEBUG"))
                std::cout << "[fp] submit mesh=" << mesh << " tex=" << texture << " blend=" << draw.blend
                          << " cutoff=" << draw.alphaCutoff << " verts=" << vertices.size() << std::endl;
            if (dollModel && dollClip) {
                draw.scissor = true;
                std::copy_n(dollClip, 4, draw.scissorRect);
            }
            draw.shadowOnly = shadowOnlyPass;
            const UiLayer target = dollModel ? dollLayer : fpModel ? UiLayer::Hand : UiLayer::World;
            renderer->UiSubmit(target, draw);
            if (layer.glint && !shadowOnlyPass) {
                if (!armorGlintTexture)
                    armorGlintTexture = ui::CreateGlintTexture(*renderer);
                if (armorGlintTexture) {
                    UiDraw overlay = draw;
                    overlay.glintTexture = armorGlintTexture;
                    overlay.depthWrite = false;
                    overlay.depthFunc = DepthFunc::Equal;
                    renderer->UiSubmit(target, overlay);
                }
            }
            if (eyesTexture && !shadowOnlyPass) {
                UiDraw eyes = draw;
                eyes.texture = eyesTexture;
                eyes.emissive = 3;
                eyes.blend = 2;
                eyes.depthWrite = false;
                eyes.blockLight = 15;
                eyes.skyLight = 15;
                renderer->UiSubmit(target, eyes);
            }
        }
        if (itemRenderer && !e.spectator && !fpModel && (!dollModel || dollClip)) {
            const bool leftMain = e.isSelf && in.ownLeftHanded;
            const bool nativeHeldPose = builtinPlayer && !e.javaEdition;
            const auto held = [&](const std::string& name, int aux, const std::string& headTexture,
                                  const glm::mat4& arm, bool left) {
                if (name.empty())
                    return;
                ui::HudItem item;
                item.name = name;
                item.headTexture = headTexture;
                item.aux = aux;
                item.count = 1;
                item.maxDamage = ui::MaxDurability(name);
                const bool main = left == leftMain;
                item.crossbow = main ? e.mainHandCrossbow : e.offHandCrossbow;
                const float useTicks = v.nativeItemUse.TicksFor(main);
                float bowTicks = useTicks;
                const bool classic = anim::ClassicThirdPerson(in.bedrockAnimations);
                const bool spear = name.ends_with("_spear");
                if (!nativeHeldPose) {
                    const bool drawing =
                        e.AimingBow() ||
                        (!classic && v.wasUsing &&
                         (name == "minecraft:bow" || name == "minecraft:crossbow" || spear)) ||
                        (spear && e.Has(flag::UsingItem));
                    const bool active = main != (!classic && e.isSelf && in.ownUseOffhand);
                    bowTicks = active && drawing ? static_cast<float>((v.now - v.usingSince) * 20.0) : -1.0f;
                    if (active && e.isSelf && name == "minecraft:crossbow" && in.bedrockAnimations &&
                        !classic)
                        bowTicks = in.ownRangedUseTicks;
                }
                if (nativeHeldPose && name == "minecraft:bow" && (left ? v.hasItemL : v.hasItemR)) {
                    const glm::mat4& itemBone = left ? v.itemL : v.itemR;
                    if (itemRenderer->DrawBedrockRanged(
                            item, model * itemBone * bedrock::BowAttachmentTransform(left), light, useTicks,
                            true))
                        return;
                }
                // Only the hand that holds the raised shield uses shield_blocking; with a shield in
                // both hands the main hand is the one in use.
                const bool raised = v.blockingShield && name == "minecraft:shield" &&
                                    (main || e.mainHand != "minecraft:shield");
                glm::mat4 grip = model * arm;
                if (builtinPlayer && !e.javaEdition && main && name == "minecraft:heavy_core" &&
                    (left ? v.hasItemL : v.hasItemR)) {
                    // The generic block pose starts at the shoulder. Apply the heavy core's
                    // held-item animation around the wrist before drawing that same pose.
                    const glm::mat4& wrist = left ? v.itemL : v.itemR;
                    grip = model * wrist * bedrock::HeavyCoreAttachmentTransform(left) * glm::inverse(wrist) *
                           arm;
                }
                if (e.isPlayer && !e.javaEdition && in.bedrockAnimations && !classic &&
                    name == "minecraft:goat_horn" && (left ? v.hasItemL : v.hasItemR)) {
                    const glm::mat4& itemBone = left ? v.itemL : v.itemR;
                    if (itemRenderer->DrawBedrockHeld(
                            item, model * itemBone * bedrock::GoatHornAttachmentTransform(left), light, true))
                        return;
                }
                if (e.isPlayer && !e.javaEdition && in.bedrockAnimations && !classic &&
                    name == "minecraft:brush" && (left ? v.hasItemL : v.hasItemR)) {
                    const glm::mat4& itemBone = left ? v.itemL : v.itemR;
                    if (itemRenderer->DrawBedrockHeld(
                            item, model * itemBone * bedrock::BrushSpriteTransform(left), light, true))
                        return;
                }
                if (nativeHeldPose && name == "minecraft:spyglass") {
                    const bool scoped = v.hasHeadItem && useTicks >= 0.0f;
                    const glm::mat4& bone = scoped ? v.headItem : left ? v.itemL : v.itemR;
                    if ((scoped || (left ? v.hasItemL : v.hasItemR)) &&
                        itemRenderer->DrawBedrockHeld(
                            item, model * bone * bedrock::SpyglassAttachmentTransform(scoped, left), light,
                            true))
                        return;
                }
                if (e.isPlayer && !e.javaEdition && in.bedrockAnimations && !classic &&
                    name == "minecraft:shield" && (left ? v.hasItemL : v.hasItemR)) {
                    const glm::mat4& itemBone = left ? v.itemL : v.itemR;
                    if (itemRenderer->DrawBedrockHeld(
                            item, model * itemBone * bedrock::ShieldAttachmentTransform(main, left), light,
                            true))
                        return;
                }
                if (nativeHeldPose && name == "minecraft:trident" && (left ? v.hasItemL : v.hasItemR)) {
                    const glm::mat4& itemBone = left ? v.itemL : v.itemR;
                    const bool charging = useTicks >= 0.0f;
                    if (itemRenderer->DrawBedrockHeld(
                            item, model * itemBone * bedrock::TridentAttachmentTransform(charging, left),
                            light, true))
                        return;
                }
                if (nativeHeldPose && name == "minecraft:crossbow" && (left ? v.hasItemL : v.hasItemR)) {
                    const glm::mat4& itemBone = left ? v.itemL : v.itemR;
                    if (itemRenderer->DrawBedrockRanged(
                            item, model * itemBone * bedrock::CrossbowAttachmentTransform(left), light,
                            bowTicks, true))
                        return;
                }
                if (e.isPlayer && !e.javaEdition && in.bedrockAnimations && !classic &&
                    perlin::bedrock::FindSpear(name)) {
                    const auto& attachment = v.spearAttachment[left];
                    const auto& hit = main ? e.spearRecoil : e.offhandSpearRecoil;
                    const float recoil = bedrock::SpearRecoilOffset(hit.Age(SimClock::Now()));
                    if (left ? v.hasItemL : v.hasItemR) {
                        const glm::mat4& itemBone = left ? v.itemL : v.itemR;
                        const glm::mat4 placement = bedrock::SpearAttachmentTransform(
                            attachment.roll, attachment.reach + 16 * recoil, left);
                        if (itemRenderer->DrawBedrockHeld(item, model * itemBone * placement, light, true))
                            return;
                    }
                    const auto& spear = attachment.grip;
                    const glm::vec3 handAxes(1, -1, 1);
                    const glm::mat4 toHand = glm::scale(glm::mat4(1), handAxes);
                    const glm::vec3 offset =
                        (spear.position + glm::vec3(0, 0, attachment.reach)) * handAxes / 16.0f;
                    const glm::vec3 rotation = spear.rotation + glm::vec3(0, 0, attachment.roll);
                    grip = glm::translate(grip, offset + glm::vec3(0, 0.4375f, 0)) * toHand *
                           attachable::EulerZYX(rotation) * toHand *
                           glm::translate(glm::mat4(1), glm::vec3(0, -0.4375f, recoil));
                }
                itemRenderer->DrawHeldItem(item, grip, left, light, bowTicks, raised, e.javaEdition,
                                           in.bedrockAnimations, v.attackTime);
            };
            itemRenderer->SetWorldShadowOnly(shadowOnlyPass);
            itemRenderer->SetDollClip(dollModel ? dollClip : nullptr, dollLayer);
            itemRenderer->SetPackLight(levels.x, levels.y);
            itemRenderer->SetPackEntity(e.type.c_str());
            if (v.hasArmR && !v.attachedItem[0])
                held(leftMain ? e.offHand : e.mainHand, leftMain ? e.offHandAux : e.mainHandAux,
                     leftMain ? e.offHandHeadTexture : e.mainHandHeadTexture, v.armR, false);
            if (v.hasArmL && !v.attachedItem[1])
                held(leftMain ? e.mainHand : e.offHand, leftMain ? e.mainHandAux : e.offHandAux,
                     leftMain ? e.mainHandHeadTexture : e.offHandHeadTexture, v.armL, true);
            itemRenderer->SetPackLight(-1, -1);
            itemRenderer->SetPackEntity(nullptr);
            itemRenderer->SetDollClip(nullptr);
            itemRenderer->SetWorldShadowOnly(false);
        }
    }

    bool EntityRenderer::RenderFirstPerson(const Entity& e, const FrameIn& in, const FpState& state) {
        if (!renderer)
            return false;
        const std::string& root = uiAssets.VanillaRoot();
        if (root.empty())
            return false;
        if (!assetsReady)
            return false;
        auto& slot = views[e.runtimeId];
        if (!slot || slot->spawnSerial != e.spawnSerial) {
            slot = std::make_unique<View>();
            slot->spawnSerial = e.spawnSerial;
        }
        View& v = *slot;
        v.lastSeen = in.time;
        v.fp = true;
        fp = &state;
        // The world pass normally tracked the hidden local body already.
        if (!v.init || v.now != in.time)
            Track(e, v, in);
        auto& layers = previewLayers;
        layers.clear();
        float scale = 1.0f;
        const bool built = Build(e, v, in, layers, scale) && v.hasArmR;
        if (PERLIN_ENV("PERLIN_FP_DEBUG"))
            Log("fp", "built={} layers={} main='{}'", built, layers.size(), e.mainHand);
        if (built) {
            const float eyeBlocks = static_cast<float>(kPlayerEye);
            static const float eyeOverride =
                PERLIN_ENV("PERLIN_FPEYE") ? static_cast<float>(std::atof(PERLIN_ENV("PERLIN_FPEYE"))) : 0.0f;
            static const bool mirror = PERLIN_ENV("PERLIN_FPNOMIR") == nullptr;
            const float eyePx = eyeOverride > 0 ? eyeOverride : eyeBlocks * 16.0f / scale;
            const glm::mat4 flip = mirror ? glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f))
                                          : glm::rotate(glm::mat4(1.0f), 3.14159265f, glm::vec3(0, 1, 0));
            glm::mat4 m = state.viewEffect * flip * glm::scale(glm::mat4(1.0f), glm::vec3(scale / 16.0f)) *
                          glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -eyePx, 0.0f));
            if (PERLIN_ENV("PERLIN_FP_DEBUG"))
                for (const Layer& l : layers) {
                    glm::vec3 lo(1e9f), hi(-1e9f), mlo(1e9f), mhi(-1e9f);
                    for (const auto& q : l.quads)
                        for (const auto& pt : q.p) {
                            lo = glm::min(lo, pt);
                            hi = glm::max(hi, pt);
                            const glm::vec3 w = glm::vec3(m * glm::vec4(pt, 1.0f));
                            mlo = glm::min(mlo, w);
                            mhi = glm::max(mhi, w);
                        }
                    Log("fp", "layer {} quads={} model {},{},{} .. {},{},{} view {},{},{} .. {},{},{}",
                        l.texture, l.quads.size(), lo.x, lo.y, lo.z, hi.x, hi.y, hi.z, mlo.x, mlo.y, mlo.z,
                        mhi.x, mhi.y, mhi.z);
                }
            fpModel = &m;
            Draw(e, v, layers, scale, in);
            fpModel = nullptr;
        }
        layers.clear();
        v.fp = false;
        fp = nullptr;
        return built;
    }

    void EntityRenderer::RenderDoll(const Entity& e, const FrameIn& in, float cx, float feetY,
                                    float pxPerBlock, const int clip[4], std::optional<float> facing,
                                    bool hudLayer) {
        if (!renderer)
            return;
        const std::string& root = uiAssets.VanillaRoot();
        if (root.empty())
            return;
        if (!assetsReady)
            return;
        auto& slot = views[e.runtimeId];
        if (!slot)
            slot = std::make_unique<View>();
        View& v = *slot;
        v.lastSeen = in.time;
        Track(e, v, in);
        auto& layers = previewLayers;
        layers.clear();
        float scale = 1.0f;
        if (Build(e, v, in, layers, scale, hudLayer)) {
            glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(cx, feetY, 0.0f)) *
                          glm::scale(glm::mat4(1.0f), glm::vec3(pxPerBlock, -pxPerBlock, pxPerBlock));
            dollModel = &m;
            dollClip = clip;
            dollFacing = facing;
            dollLayer = hudLayer ? UiLayer::HudDoll : UiLayer::Doll;
            Draw(e, v, layers, scale, in);
            dollModel = nullptr;
            dollClip = nullptr;
            dollFacing.reset();
            dollLayer = UiLayer::Doll;
        }
        layers.clear();
    }

}
