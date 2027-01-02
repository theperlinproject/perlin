#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/HeldItemView.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/actor/ProjectileMotion.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include <span>
#include <string_view>
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/actor/SpearTiming.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/entity/NametagGlyphMesh.hpp"
#include "client/systems/actor/ClassicVisuals.hpp"
#include "client/systems/text/FontTexture.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "world/level/block/Blocks.hpp"
#include "client/systems/entity/CapeGeometry.hpp"
#include "client/systems/entity/CapePhysics.hpp"

#include <cstdio>
#include "util/SimClock.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Paths.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/actor/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/hand/HandMotion.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/Glint.hpp"
#include "client/systems/sprites/TrimTexture.hpp"

#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"

#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <unordered_map>
#include <deque>
#include <cmath>
#include <ranges>
#include <cstdlib>
#include <cstring>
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

        enum class HeldKind : uint8_t {
            Other,
            Bow,
            Crossbow,
            Spear,
            Shield,
            Trident,
            Spyglass,
            GoatHorn,
            Brush,
            HeavyCore
        };

        HeldKind HeldKindOf(std::string_view item) {
            static const std::unordered_map<std::string_view, HeldKind> kinds{
                {"minecraft:bow", HeldKind::Bow},           {"minecraft:crossbow", HeldKind::Crossbow},
                {"minecraft:shield", HeldKind::Shield},     {"minecraft:trident", HeldKind::Trident},
                {"minecraft:spyglass", HeldKind::Spyglass}, {"minecraft:goat_horn", HeldKind::GoatHorn},
                {"minecraft:brush", HeldKind::Brush},       {"minecraft:heavy_core", HeldKind::HeavyCore},
            };
            if (const auto known = kinds.find(item); known != kinds.end())
                return known->second;
            return item.ends_with("_spear") ? HeldKind::Spear : HeldKind::Other;
        }

        std::optional<glm::mat4> NativeAttachment(HeldKind kind, bool main, bool left, bool inUse,
                                                  bool scoped) {
            switch (kind) {
            case HeldKind::Bow:
                return bedrock::BowAttachmentTransform(left);
            case HeldKind::Crossbow:
                return bedrock::CrossbowAttachmentTransform(left);
            case HeldKind::Shield:
                return bedrock::ShieldAttachmentTransform(main, left);
            case HeldKind::Trident:
                return bedrock::TridentAttachmentTransform(inUse, left);
            case HeldKind::Spyglass:
                return bedrock::SpyglassAttachmentTransform(scoped, left);
            default:
                return std::nullopt;
            }
        }
    }
    void EntityRenderer::Layer::MeasureSkin() const {
        if (skinBoundsReady)
            return;
        skinBoundsReady = true;
        glm::vec3 lo(0.0f), hi(0.0f);
        bool any = false;
        for (size_t b = 0; b < skin->boxes.size() && b < bones.size(); b++) {
            const attachable::SkinBox& box = skin->boxes[b];
            const glm::mat4& m = bones[b];
            if (!box.used || m[3][3] == 0.0f)
                continue;
            // Each output axis reaches its extrema at the sum of the
            // independent column extrema, including mirrored bones.
            glm::vec3 lower(m[3]), upper(m[3]);
            for (int axis = 0; axis < 3; ++axis) {
                const glm::vec3 a = glm::vec3(m[axis]) * box.lo[axis];
                const glm::vec3 b = glm::vec3(m[axis]) * box.hi[axis];
                lower += glm::min(a, b);
                upper += glm::max(a, b);
            }
            lo = any ? glm::min(lo, lower) : lower;
            hi = any ? glm::max(hi, upper) : upper;
            any = true;
        }
        if (any) {
            const glm::vec3 centre = (lo + hi) * 0.5f;
            skinBounds = {centre.x, centre.y, centre.z, glm::length(hi - centre)};
            skinLo = lo;
            skinHi = hi;
        }
    }

    void EntityRenderer::Draw(const Entity& e, const ActorLook& look, const View& v,
                              std::span<const Layer> layers, float scale, const FrameIn& in,
                              const FrameIn::ModStyle* style, bool paperDoll) {
        const bool builtinPlayer = e.isPlayer && bedrock::UsePlayerPose(false, v.fp, in.bedrockAnimations);
        const bool nativeActions = builtinPlayer && look.nativeActions;
        const ClientEntityDef* bd = builtinPlayer ? nullptr : assets.Entity(e.type);
        const bool billboard = bd && bd->billboard;
        const bool faceCamera = !fpModel && (billboard || look.facesCamera);

        float toCameraYaw = 0.0f, toCameraPitch = 0.0f;
        if (faceCamera) {
            const glm::dvec3 d = in.camera - (v.pos + glm::dvec3(0.0, 0.15, 0.0));
            const double flat = std::sqrt(d.x * d.x + d.z * d.z);
            toCameraYaw = static_cast<float>(std::atan2(-d.x, d.z) * 180.0 / 3.14159265358979);
            toCameraPitch =
                static_cast<float>(-std::atan2(d.y, std::max(flat, 1e-6)) * 180.0 / 3.14159265358979);
        }
        const bool mirrored = !fpModel;
        const bool classicLook = anim::ClassicThirdPerson(in.bedrockAnimations);
        const float rotation = fpModel ? 180.0f : faceCamera ? -toCameraYaw : -v.yaw;
        const glm::mat4 mirrorZ =
            mirrored ? glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f)) : glm::mat4(1.0f);
        const glm::mat4 tilt = faceCamera
                                   ? glm::rotate(glm::mat4(1.0f), toCameraPitch * kDeg, glm::vec3(1, 0, 0))
                                   : glm::mat4(1.0f);
        const glm::mat4 orientation =
            glm::rotate(glm::mat4(1.0f), rotation * kDeg, glm::vec3(0, 1, 0)) * tilt * mirrorZ;
        glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(v.pos)) * orientation;
        if (v.deathTime > 0.0f && v.deathFall != 0.0f) {
            model = glm::rotate(model, java::Fallen(v.deathTime) * v.deathFall * kDeg, glm::vec3(0, 0, 1));
        }
        const bool bedrockSleep = nativeActions && !v.fp && e.sleeping && e.bedDirection >= 0;
        const bool riptide = nativeActions && !v.fp && e.Has(flag::SpinAttack);
        const bool bedrockFlight =
            nativeActions && e.Has(flag::Gliding) && !e.Has(flag::SpinAttack) && !e.sleeping;
        const auto flight = bedrockFlight ? bedrock::GlidingRotation(v.glideTime, v.pitch, v.headYaw,
                                                                     {v.glideVelocity.x, v.glideVelocity.z})
                                          : bedrock::FlightRotation{};
        const float bodyPitch = bedrockFlight ? flight.pitch
                                : e.isPlayer && !bedrockSleep
                                    ? java::PlayerBodyPitch(e.sleeping, v.glideTime, v.pitch)
                                    : 0.0f;
        glm::mat4 bodyRotation(1);
        if (riptide) {
            bodyRotation = bedrock::RiptideTransform(v.pitch, (v.now - v.born) * 20.0);
        } else {
            if (bodyPitch != 0.0f)
                bodyRotation = glm::rotate(bodyRotation, bodyPitch * kDeg, glm::vec3(1, 0, 0));
            if (flight.bank != 0.0f)
                bodyRotation = glm::rotate(bodyRotation, flight.bank * kDeg, glm::vec3(0, 1, 0));
        }
        const bool rotateBody = riptide || bodyPitch != 0.0f || flight.bank != 0.0f;
        if (rotateBody)
            model *= bodyRotation;
        glm::mat3 rot(riptide || bedrockFlight ? orientation * bodyRotation : orientation);
        if (e.isSelf && (in.ownPose.x != 0.0f || in.ownPose.y != 0.0f || in.ownPose.z != 0.0f)) {
            model = glm::translate(model, glm::vec3(0.0f, 0.9f, 0.0f));
            model = glm::rotate(model, in.ownPose.y * kDeg, glm::vec3(0, 1, 0));
            model = glm::rotate(model, in.ownPose.x * kDeg, glm::vec3(1, 0, 0));
            model = glm::rotate(model, in.ownPose.z * kDeg, glm::vec3(0, 0, 1));
            model = glm::translate(model, glm::vec3(0.0f, -0.9f, 0.0f));
        }
        // Bedrock boats rock about their base when struck; the rock grows as integrity falls.
        if (!e.javaEdition && e.hitTicks > 0 && e.hitDirection != 0 &&
            (e.type == "minecraft:boat" || e.type == "minecraft:chest_boat")) {
            const float time = static_cast<float>(e.hitTicks) - in.partialTick;
            const int lost = std::max(0, 40 - e.integrity);
            const float damage = std::max(0.0f, static_cast<float>(lost) - in.partialTick);
            const float angle = static_cast<float>(e.hitDirection) * time * std::sin(time) * damage / 10.0f;
            model = glm::rotate(model, glm::radians(angle), glm::vec3(1, 0, 0));
        }
        if (look.lodges) {
            model = motion::OrientModel(model, e.type, v.pitch, scale, e.javaEdition);
            if (classicLook && e.arrowShakeTicks > 0)
                model = glm::rotate(model, classic::ArrowShake(e.arrowShakeTicks - in.partialTick) * kDeg,
                                    glm::vec3(1, 0, 0));
        }
        model = glm::scale(model,
                           glm::vec3(scale / 16.0f) * (style ? style->scale : glm::vec3(1.0f)) * v.axisScale);
        if (!classicLook)
            model = glm::translate(model, glm::vec3(0.0f, bedrock::kModelLift, 0.0f));
        if (in.attachedMeshes && !fpModel && !dollModel && !shadowOnlyPass && !v.springBones.empty()) {
            for (const auto& a : *in.attachedMeshes) {
                if (!a.spring || (a.entity ? a.entity != e.runtimeId : !e.isSelf))
                    continue;
                for (const auto& [name, bone] : v.springBones) {
                    if (name != a.bone)
                        continue;
                    // Posed geometry is in pixels, entity meshes and offsets use blocks.
                    a.anchorModel = glm::translate(glm::scale(model * bone, glm::vec3(16)), a.offset);
                    break;
                }
            }
        }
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
            glm::mat4 stand = *dollModel;
            if (in.dollPitch != 0.0f) {
                const glm::vec3 middle(0.0f, HitBox(e).second * 0.5f, 0.0f);
                stand = glm::translate(stand, middle);
                stand = glm::rotate(stand, in.dollPitch * kDeg, glm::vec3(1, 0, 0));
                stand = glm::translate(stand, -middle);
            }
            model = stand * glm::rotate(glm::mat4(1.0f), dollRotation * kDeg, glm::vec3(0, 1, 0)) * mirrorZ;
            if (paperDoll && rotateBody)
                model *= bodyRotation;
            model = glm::scale(model, glm::vec3(scale / 16.0f) * v.axisScale);
            light = glm::vec3(1.0f);
        }

        if (style && style->emissive > 0.0f) {
            light = glm::mix(light, glm::vec3(1.0f), style->emissive);
            if (levels.x >= 0)
                levels.x = std::max(levels.x, static_cast<int>(std::lround(style->emissive * 15.0f)));
        }

        if (in.bedrockStyle) {
            rot = glm::mat3(model);
            // The screen counts downwards.
            if (dollModel)
                rot = glm::mat3(glm::scale(glm::mat4(1.0f), glm::vec3(1, -1, 1))) * rot;
        }

        // The common one-layer and already sorted models need no temporary
        // allocation or sort. Preserve the old stable blend order otherwise.
        const auto blendLess = [](const Layer& a, const Layer& b) {
            return static_cast<int>(a.material.blend) < static_cast<int>(b.material.blend);
        };
        const bool cacheBody = e.isPlayer && !packLit && v.crowdPose.CanCacheBody(e);
        std::vector<const Layer*> ordered;
        if (!std::ranges::is_sorted(layers, blendLess)) {
            ordered.reserve(layers.size());
            for (const Layer& l : layers)
                ordered.push_back(&l);
            std::ranges::stable_sort(ordered, [&](const Layer* a, const Layer* b) {
                return blendLess(*a, *b);
            });
        }
        const auto mod = in.modLook && !fpModel ? in.modLook(e) : std::nullopt;
        const bool ghost = in.spectatorView && e.isPlayer && !v.fp && (e.spectator || e.Has(flag::Invisible));
        const bool hideBody = !ghost && e.Has(flag::Invisible) && !e.spectator && !v.fp &&
                              (!dollModel || paperDoll || dollInScene);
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
            const bool translucentBody = ghost && layer.body;
            if (translucentBody) {
                if (!style)
                    std::copy_n(layerTint, 4, styledTint);
                styledTint[3] *= 38.0f / 255.0f;
                layerTint = styledTint;
            }
            const float modAlpha = (mod ? mod->alpha * (layer.armor ? mod->armorAlpha : 1.0f) : 1.0f) *
                                   (style ? style->alpha : 1.0f);
            if (modAlpha <= 0.0f)
                continue;
            if (modAlpha < 1.0f) {
                if (layerTint != styledTint)
                    std::copy_n(layerTint, 4, styledTint);
                styledTint[3] *= modAlpha;
                layerTint = styledTint;
            }
            const bool packSplit = packLit && (layer.material.emissive == 1 || layer.material.emissive == 3);
            uint32_t texture = 0;
            uint32_t eyesTexture = 0;
            if (texturePath == "#skin")
                texture = TextureFor(e, "default");
            else if (texturePath == "#persona_face")
                texture = TextureFor(e, "persona_face");
            else if (texturePath == "#cape")
                texture = TextureFor(e, "cape");
            else if (texturePath == "#capemodel")
                texture = TextureFor(e, "capemodel");
            else {
                char maskKey[16] = "";
                if (layer.material.colorMask)
                    std::snprintf(maskKey, sizeof(maskKey), "#mask%06x", layer.maskRgb & 0xFFFFFFu);

                static thread_local std::string variant, eyesKey;
                const bool trimmed = !layer.trim.empty();
                const bool decorated = layer.material.colorMask || layer.uvAnim || packSplit || trimmed;
                if (decorated) {
                    variant.assign(texturePath).append(maskKey).append(layer.uvAnim ? "#repeat" : "");
                    if (trimmed)
                        variant.append("#").append(layer.trim).append("#").append(layer.trimPalette);
                    if (packSplit) {
                        eyesKey.assign(variant).append("#eyes");
                        variant.append("#body");
                    }
                }
                const std::string& key = decorated ? variant : texturePath;
                if (const auto it = textures.find(key); it != textures.end()) {
                    texture = it->second;
                    if (packSplit) {
                        const auto eyes = textures.find(eyesKey);
                        if (eyes != textures.end())
                            eyesTexture = eyes->second;
                    }
                } else {
                    DecodedTexture decoded;
                    const bool ready = decoding.Poll(
                        key,
                        [path = texturePath, root = uiAssets.VanillaRoot(), mask = layer.material.colorMask,
                         rgb = layer.maskRgb, packSplit, trim = layer.trim, palette = layer.trimPalette] {
                            DecodedTexture result;
                            auto& t = result.body;
                            result.found = ui::UiAssets::DecodeDetached(root, path, t) && t.width > 0;
                            if (result.found) {
                                if (t.animation)
                                    TakeFirstFrame(t);
                                if (mask || packSplit || !trim.empty())
                                    t.frames.reset();
                                if (mask)
                                    BakeColorMask(t, rgb);
                                if (!trim.empty())
                                    ui::PaintTrim(t, trim, palette,
                                                  [&](const std::string& file, Texture& out) {
                                                      return ui::UiAssets::DecodeDetached(root, file, out);
                                                  });
                                if (packSplit)
                                    result.SplitEmissive();
                            }
                            return result;
                        },
                        decoded);
                    if (!ready)
                        continue;
                    const auto upload = [&](const Texture& t) {
                        return renderer->UiCreateTexture(t.width, t.height, t.pixels.data(), false,
                                                         layer.uvAnim);
                    };
                    if (decoded.found) {
                        texture = upload(decoded.body);
                        if (texture && decoded.body.frames)
                            playing.push_back({texture, std::move(decoded.body.frames)});
                        if (!decoded.eyes.pixels.empty())
                            eyesTexture = upload(decoded.eyes);
                    } else if (!warned[texturePath]) {
                        warned[texturePath] = true;
                        Log("entity", "texture {} not found", texturePath);
                    }
                    textures.emplace(key, texture);
                    if (packSplit)
                        textures.emplace(eyesKey, eyesTexture);
                }
            }
            if (packSplit && layer.material.emissive == 3) {
                texture = eyesTexture;
                eyesTexture = 0;
            }
            if (mod && mod->texture && layer.body && !layer.armor && !texturePath.starts_with("#cape"))
                texture = mod->texture;
            if (!texture)
                continue;
            if (mod && !shadowOnlyPass && (mod->wireframe || mod->outlineWidth > 0.0f))
                AddModQuads(layer, model, *mod, layerTint, in);
            if (mod && mod->wireframe && !shadowOnlyPass)
                continue;
            static thread_local std::vector<UiVertex> scratch;
            std::span<const UiVertex> vertices;
            const bool fullbright = layer.material.emissive == 2 || (mod && mod->fullbright);
            const glm::vec3 tint(layerTint[0], layerTint[1], layerTint[2]);
            const glm::vec3 layerLight = layer.ignoreLighting ? glm::vec3(layer.lightMultiplier) : light;
            const FaceShading shading = !layer.material.faceShading ? FaceShading::None
                                        : in.bedrockStyle           ? FaceShading::Bedrock
                                                                    : FaceShading::Java;
            const bool flat = fullbright || packLit;
            const uint32_t flatColor = flat ? PackColor(tint, layerTint[3]) : 0;
            const auto colorFor = [&](const glm::vec3& normal) {
                const glm::vec3 n = rot * normal;
                const float lit =
                    FaceLight(shading, in.bedrockStyle ? n / std::max(glm::length(n), 1e-20f) : n);
                return PackColor(layerLight * lit * tint, layerTint[3]);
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
                    sd.shading = shading;
                    sd.flat = flat;
                    layer.MeasureSkin();
                    std::copy_n(layer.skinBounds.begin(), 4, sd.bounds);
                    mesh = renderer->UiCreateSkinnedFrameMesh(skin.gpu, sd);
                } else if (!packLit && !cpuSkin) {
                    skinUnsupported = true;
                }
                if (!mesh) {
                    // Only sampled player bodies reuse a pose across frames. Armor,
                    // held items and fully animated actors keep the small skin cache.
                    struct PoseSlot {
                        std::weak_ptr<SkinCache> skin;
                        SkinCache::CpuPose pose;
                    };
                    PoseSlot* slot = nullptr;
                    if (cacheBody && layer.body && layer.bones.size() <= 64 && skin.vertices.size() <= 512) {
                        static thread_local std::array<PoseSlot, 256> poses;
                        slot = &poses[(e.runtimeId + 97 * layerIndex) % poses.size()];
                    }
                    auto& cached = slot ? slot->pose : skin.cpu;
                    std::array<float, 20> poseKey{};
                    const bool cacheable =
                        slot || (cpuSkin && skin.vertices.size() <= 192 && layer.bones.size() <= 64);
                    if (cacheable) {
                        std::copy_n(&rot[0][0], 9, poseKey.begin());
                        std::copy_n(&layerLight[0], 3, poseKey.begin() + 9);
                        std::copy_n(layerTint, 4, poseKey.begin() + 12);
                        std::copy_n(layer.uvScale, 2, poseKey.begin() + 16);
                        std::copy_n(layer.uvOffset, 2, poseKey.begin() + 18);
                    }
                    const bool hit =
                        cacheable && cached.valid && (!slot || slot->skin.lock() == layer.skin) &&
                        cached.flat == flat && cached.shading == shading &&
                        cached.bones.size() == layer.bones.size() &&
                        std::memcmp(cached.values.data(), poseKey.data(), sizeof(poseKey)) == 0 &&
                        std::memcmp(cached.bones.data(), layer.bones.data(),
                                    layer.bones.size() * sizeof(glm::mat4)) == 0;
                    auto& output = cacheable ? cached.vertices : scratch;
                    if (!hit) {
                        output.clear();
                        const auto start = cpuSkin ? std::chrono::steady_clock::now()
                                                   : std::chrono::steady_clock::time_point{};
                        const size_t quadCount = skin.vertices.size() / 4;
                        output.reserve(skin.vertices.size());
                        for (size_t qi = 0; qi < quadCount; qi++) {
                            const SkinVertex* sv = &skin.vertices[qi * 4];
                            if (sv->bone >= layer.bones.size())
                                continue;
                            const glm::mat4& m = layer.bones[sv->bone];
                            if (m[3][3] == 0.0f && m[0][0] == 0.0f && m[1][1] == 0.0f && m[2][2] == 0.0f)
                                continue;
                            uint32_t color = flatColor;
                            if (!flat) {
                                const glm::vec3 posed = glm::mat3(m) * glm::vec3(sv->nx, sv->ny, sv->nz);
                                const float len = glm::length(posed);
                                color = colorFor(len > 1e-6f ? posed / len : glm::vec3(0.0f, 1.0f, 0.0f));
                            }
                            for (int k = 0; k < 4; k++) {
                                const glm::vec3 p = glm::vec3(m * glm::vec4(sv[k].x, sv[k].y, sv[k].z, 1.0f));
                                output.push_back({p.x, p.y, p.z, color,
                                                  sv[k].u * layer.uvScale[0] + layer.uvOffset[0],
                                                  sv[k].v * layer.uvScale[1] + layer.uvOffset[1]});
                            }
                        }
                        if (cacheable) {
                            if (slot)
                                slot->skin = layer.skin;
                            cached.values = poseKey;
                            cached.bones = layer.bones;
                            cached.shading = shading;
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
                    vertices = output;
                }
            } else {
                scratch.clear();
                scratch.reserve(layer.quads.size() * 4);
                for (const attachable::Quad& q : layer.quads) {
                    const uint32_t color = flat ? flatColor : colorFor(q.n);
                    for (int i = 0; i < 4; i++)
                        scratch.push_back({q.p[i].x, q.p[i].y, q.p[i].z, color,
                                           q.uv[i].x * layer.uvScale[0] + layer.uvOffset[0],
                                           q.uv[i].y * layer.uvScale[1] + layer.uvOffset[1]});
                }
                vertices = scratch;
            }
            if (!mesh && !vertices.empty())
                mesh = renderer->UiCreateFrameQuadMesh(
                    vertices.data(), static_cast<uint32_t>(vertices.size()), layer.quadSphere);
            if (!mesh)
                continue;
            pendingMeshes.push_back(mesh);
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = texture;
            std::copy_n(&model[0][0], 16, draw.model);
            draw.premultiplied = false;
            using Blend = MaterialInfo::Blend;
            draw.alphaCutoff = layer.material.AlphaCutoff(e.javaEdition, packSplit, layerTint[3]);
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

            const float* hurt =
                fpModel ? (fp ? fp->armHurtColor : nullptr) : in.HurtColor(v.hurtTimer, layer.hurtColor);
            if (!fpModel && in.damageTint && v.hurtTimer > 0.0f && (layer.armor || layer.body)) {
                if (const auto& tint = layer.armor ? in.hurtTint.armor : in.hurtTint.body)
                    hurt = (*tint)[3] > 0.0f ? tint->data() : nullptr;
                if (layer.armor && in.hurtArmor)
                    hurt = !*in.hurtArmor ? nullptr : hurt ? hurt : kBedrockHurtColor;
            }
            const float* overlay = layer.material.hurtTint && hurt               ? hurt
                                   : layer.hasFireColor && e.Has(flag::Onfire)   ? layer.fireColor
                                   : layer.hasOverlay && layer.overlay[3] > 0.0f ? layer.overlay
                                                                                 : nullptr;
            if (mod && mod->overlay[3] > 0.0f && !(layer.material.hurtTint && hurt))
                std::copy_n(mod->overlay, 4, draw.overlay);
            else if (overlay) {
                std::copy_n(overlay, 4, draw.overlay);
                if (in.bedrockStyle && !fullbright && !packLit)
                    for (int i = 0; i < 3; ++i)
                        draw.overlayLight[i] = layerLight[i] * tint[i] * kOverlayLight * overlay[3];
            }
            if (translucentBody) {
                draw.alphaCutoff = 0.001f;
                draw.blend = 1;
            }
            if (modAlpha < 1.0f) {
                draw.alphaCutoff = std::min(draw.alphaCutoff, 0.1f * modAlpha);
                draw.blend = std::max<uint8_t>(draw.blend, 1);
            }
            draw.depthWrite = layer.material.depthWrite && draw.blend != 2 && !translucentBody;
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
                    overlay.armorGlint = true;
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
        const bool skinAttachables = !e.isPlayer || !e.skin || e.skin->enableAttachables;
        if (itemRenderer && !e.spectator && !fpModel && (!dollModel || dollClip)) {
            const bool leftMain = e.isSelf && in.ownLeftHanded;
            const HeldItemView items{e, leftMain};
            const glm::vec3 itemLight = mod && mod->fullbright ? glm::vec3(1.0f) : light;
            const auto held = [&](const std::string& name, int aux, const std::string& headTexture,
                                  const glm::mat4& arm, bool left) {
                if (name.empty())
                    return;
                if (!skinAttachables) {
                    std::lock_guard lock(itemMutex);
                    if (itemRenderer->HasBedrockAttachable(name))
                        return;
                }
                static thread_local ui::HudItem item;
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
                const HeldKind kind = HeldKindOf(name);
                if (!nativeActions) {
                    const bool aims =
                        kind == HeldKind::Bow || kind == HeldKind::Crossbow || kind == HeldKind::Spear;
                    const bool drawing = e.AimingBow() || (!classic && v.usingSince && aims) ||
                                         (kind == HeldKind::Spear && e.Has(flag::UsingItem));
                    const bool active = main != (!classic && e.isSelf && in.ownUseOffhand);
                    bowTicks = active && drawing ? static_cast<float>((v.now - *v.usingSince) * 20.0) : -1.0f;
                    if (active && e.isSelf && kind == HeldKind::Crossbow && in.bedrockAnimations && !classic)
                        bowTicks = in.ownRangedUseTicks;
                }
                // Only the hand that holds the raised shield uses shield_blocking; with a shield in
                // both hands the main hand is the one in use.
                const bool raised = v.blockingShield && kind == HeldKind::Shield &&
                                    (main || HeldKindOf(e.mainHand) != HeldKind::Shield);
                glm::mat4 grip = model * arm;
                const bool hasBone = left ? v.hasItemL : v.hasItemR;
                const glm::mat4& itemBone = left ? v.itemL : v.itemR;
                // The pack can move the item apart from the arm. Attachables and spears do that below.
                const bool plain =
                    kind == HeldKind::Other || kind == HeldKind::GoatHorn || kind == HeldKind::Brush;
                if (hasBone && plain && in.bedrockAnimations && !classic && look.nativeActions)
                    grip = model * bedrock::ShoulderOfItemBone(itemBone, left);
                if (nativeActions) {
                    const bool inUse = useTicks >= 0.0f;
                    const bool scoped = kind == HeldKind::Spyglass && v.hasHeadItem && inUse;
                    if (scoped || hasBone) {
                        if (const auto attachment = NativeAttachment(kind, main, left, inUse, scoped)) {
                            const glm::mat4 placement =
                                model * (scoped ? v.headItem : itemBone) * *attachment;
                            const bool ranged = kind == HeldKind::Bow || kind == HeldKind::Crossbow;
                            if (ranged ? itemRenderer->DrawBedrockRanged(item, placement, itemLight, useTicks,
                                                                         true)
                                       : itemRenderer->DrawBedrockHeld(item, placement, itemLight, true))
                                return;
                        }
                    }
                    if (main && hasBone && kind == HeldKind::HeavyCore) {
                        // The generic block pose starts at the shoulder. Apply the heavy core's
                        // held-item animation around the wrist before drawing that same pose.
                        grip = model * itemBone * bedrock::HeavyCoreAttachmentTransform(left) *
                               glm::inverse(itemBone) * arm;
                    }
                    if (kind == HeldKind::Spear && perlin::bedrock::FindSpear(name)) {
                        const auto& attachment = v.spearAttachment[left];
                        const auto& hit = main ? e.spearRecoil : e.offhandSpearRecoil;
                        const float recoil = bedrock::SpearRecoilOffset(hit.Age(SimClock::Now()));
                        if (hasBone) {
                            const glm::mat4 placement = bedrock::SpearAttachmentTransform(
                                attachment.roll, attachment.reach + 16 * recoil, left);
                            if (itemRenderer->DrawBedrockHeld(item, model * itemBone * placement, itemLight,
                                                              true))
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
                }
                itemRenderer->DrawHeldItem(item, grip, left, itemLight, bowTicks, raised, e.javaEdition,
                                           in.bedrockAnimations, v.attackTime);
            };
            itemRenderer->SetWorldShadowOnly(shadowOnlyPass);
            itemRenderer->SetDollClip(dollModel ? dollClip : nullptr, dollLayer);
            itemRenderer->SetPackLight(levels.x, levels.y);
            itemRenderer->SetPackEntity(e.type.c_str());
            if (mod)
                itemRenderer->SetWorldLook(mod->alpha, mod->overlay);
            if (v.hasArmR && !v.attachedItem[0])
                held(items.RightName(), items.RightAux(), items.RightHeadTexture(), v.armR, false);
            if (v.hasArmL && !v.attachedItem[1])
                held(items.LeftName(), items.LeftAux(), items.LeftHeadTexture(), v.armL, true);
            if (mod)
                itemRenderer->SetWorldLook();
            itemRenderer->SetPackLight(-1, -1);
            itemRenderer->SetPackEntity(nullptr);
            itemRenderer->SetDollClip(nullptr);
            itemRenderer->SetWorldShadowOnly(false);
        }
        if (mod && mod->outlineWidth > 0.0f)
            FinishModOutline(*mod, in);
    }

    bool EntityRenderer::RenderFirstPerson(const Entity& e, const FrameIn& in, const FpState& state) {
        if (!renderer)
            return false;
        const std::string& root = uiAssets.VanillaRoot();
        if (root.empty())
            return false;
        if (!assetsReady)
            return false;
        ChooseAnimations(in);
        if (in.packHandsOnly)
            animations.firstPerson = animations.thirdPerson = PlayerLook::Bedrock;
        const bool packPlayer = animations.firstPerson == PlayerLook::Bedrock && assets.PackMovesPlayer();
        packHands.reset();
        auto& slot = packPlayer ? handView : views[e.runtimeId];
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
        if (built) {
            const float eyePx = static_cast<float>(kPlayerEye) * 16.0f / scale;
            const glm::mat4 flip = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, -1.0f));
            const glm::mat4 rig = flip * glm::scale(glm::mat4(1.0f), glm::vec3(scale / 16.0f)) *
                                  glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -eyePx, 0.0f));
            glm::mat4 m = state.viewEffect * rig;
            if (v.isolatedRightArm) {
                // armR accepts blocks relative to the shoulder. The hand mesh uses skin pixels.
                const glm::mat4 arm = glm::scale(m * v.armR, glm::vec3(1.0f / 16.0f));
                m[3].y -= hand::ArmBox::For(true, e.skin && e.skin->slim).ShoulderDrop(arm);
            }
            if (packPlayer) {
                const auto armPixels = glm::scale(glm::mat4(1), glm::vec3(1, -1, 1) / 16.0f);
                packHands = attachable::RigHands{
                    .right = rig * v.itemR,
                    .left = rig * v.itemL,
                    .hasRight = v.hasItemR,
                    .hasLeft = v.hasItemL,
                    .ownerHost = &*v.scriptHost,
                    .ownerVariables = &v.scope.variables,
                    .rightShoulder = rig * v.armR * armPixels,
                    .leftShoulder = v.hasArmL ? std::optional(rig * v.armL * armPixels) : std::nullopt};
            }
            if (!in.packHandsOnly) {
                fpModel = &m;
                Draw(e, LookOf(e), v, layers, scale, in);
                fpModel = nullptr;
            }
        }
        layers.clear();
        v.fp = false;
        fp = nullptr;
        return built && !in.packHandsOnly;
    }

    void EntityRenderer::RenderDoll(const Entity& e, const FrameIn& in, float cx, float feetY,
                                    float pxPerBlock, const int clip[4], std::optional<float> facing,
                                    DollTarget target) {
        if (!renderer)
            return;
        if (uiAssets.VanillaRoot().empty() || !assetsReady)
            return;
        View& v = DollView(e, in);
        const bool paperDoll = target == DollTarget::PaperDoll;
        const bool bedrockPlayer = e.isPlayer && animations.thirdPerson == PlayerLook::Bedrock;
        // A menu turns the body itself: it must not trail behind the head.
        if (bedrockPlayer && !paperDoll) {
            v.yaw = e.yaw;
            v.gait.Face(e.yaw);
        }
        if (e.isPlayer && paperDoll && (e.flags & flag::Swimming))
            feetY -= 0.8f * pxPerBlock;
        auto& layers = previewLayers;
        layers.clear();
        float scale = 1.0f;
        if (Build(e, v, in, layers, scale, true)) {
            glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(cx, feetY, 0.0f)) *
                          glm::scale(glm::mat4(1.0f), glm::vec3(pxPerBlock, -pxPerBlock, pxPerBlock));
            dollFacing = facing;
            DrawDoll(e, v, in, scale, m, clip,
                     target == DollTarget::Overlay ? UiLayer::Doll : UiLayer::HudDoll, paperDoll);
            dollFacing.reset();
        }
        layers.clear();
    }

    EntityRenderer::View& EntityRenderer::DollView(const Entity& e, const FrameIn& in) {
        // Preview transforms and animation samples must not update the actor's world view.
        auto& slot = dollViews[e.runtimeId];
        if (!slot)
            slot = std::make_unique<View>();
        slot->lastSeen = in.time;
        ChooseAnimations(in);
        AdvanceView(e, *slot, in);
        return *slot;
    }

    void EntityRenderer::DrawDoll(const Entity& e, const View& v, const FrameIn& in, float scale,
                                  const glm::mat4& stand, const int* clip, UiLayer layer, bool paperDoll) {
        dollModel = &stand;
        dollClip = clip;
        dollLayer = layer;
        Draw(e, LookOf(e), v, previewLayers, scale, in, nullptr, paperDoll);
        dollModel = nullptr;
        dollClip = nullptr;
        dollLayer = UiLayer::Doll;
    }

    void EntityRenderer::RenderInMenu(const Entity& e, const FrameIn& in, const MenuScene& menu) {
        if (!renderer || !assetsReady || uiAssets.VanillaRoot().empty())
            return;
        if (e.isItem || LookOf(e).model != ActorModel::Rig)
            return;
        View& v = DollView(e, in);
        if (e.dying && v.deathTime >= v.deathSeconds)
            return;
        float scale = 1.0f;
        previewLayers.clear();
        if (Build(e, v, in, previewLayers, scale, true)) {
            dollInScene = true;
            DrawDoll(e, v, in, scale, glm::translate(menu.toScreen, glm::vec3(v.pos - menu.origin)),
                     menu.clip.data(), menu.layer, false);
            dollInScene = false;
        }
        previewLayers.clear();
    }

}
