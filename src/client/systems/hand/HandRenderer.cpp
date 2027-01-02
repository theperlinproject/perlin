#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/hand/JumpTilt.hpp"
#include "client/systems/actor/ProjectileMotion.hpp"
#include "client/systems/actor/SpearTiming.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/hand/JavaHandPose.hpp"
#include "client/systems/hand/PoseMath.hpp"

#include "client/systems/sprites/ItemDisplay.hpp"
#include "client/systems/sprites/SpecialItemModels.hpp"
#include "client/systems/sprites/UiImagePath.hpp"
#include "client/systems/resources/TextureLoader.hpp"

#include "client/systems/sprites/Glint.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/hand/ScreenAnimation.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include "util/Resources.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

namespace perlin {
    using namespace hand;
    namespace {
        using HeldPoseKind = HandSettings::HeldPose::Kind;

        glm::mat4 playerOffset(float x, float y, float z, float rx, float ry, float rz, float scale,
                               float side) {
            return T(side * x, y, z) * Rx(rx) * Ry(side * ry) * Rz(side * rz) * S(scale);
        }

        glm::mat4 bedrockArm(glm::mat4 m, const Motion& motion, bool slim, float scale) {
            return m * entity::bedrock::ArmTransform(motion.swing, motion.equip, !motion.right, slim) *
                   S(scale);
        }

        glm::mat4 bedrockItem(glm::mat4 m, const Motion& motion) {
            return m * entity::bedrock::ItemTransform(motion.swing, motion.equip, !motion.right);
        }

        int Java189BowFrame(float usedTicks) {
            const int ticks = static_cast<int>(usedTicks);
            return ticks >= 18 ? 2 : ticks > 13 ? 1 : 0;
        }

        uint32_t PackColor(const glm::vec3& c, float alpha = 1.0f) {
            auto q = [](float x) {
                return static_cast<uint32_t>(std::clamp(x, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            return (q(alpha) << 24) | (q(c.b) << 16) | (q(c.g) << 8) | q(c.r);
        }
    }

    void WalkBob::Tick(double moved, double horizontalVelocity, bool onGround, bool swimming, double movedY,
                       bool sneaking) {
        bedrockDistO = bedrockDist;
        bedrockDist += entity::bedrock::WalkStep(static_cast<float>(moved), onGround, sneaking);
        // Whole strides, so that a long walk does not lose its precision.
        constexpr float strides = 1000.0f;
        if (bedrockDistO >= strides) {
            bedrockDistO -= strides;
            bedrockDist -= strides;
        }
        const bool walking = onGround && !swimming && moved <= 8.0;
        bedrockSpeed = walking ? static_cast<float>(horizontalVelocity) : 0.0f;
        bedrockBobO = bedrockBob;
        bedrockBob = entity::bedrock::CameraBobAmount(bedrockBob, bedrockSpeed, walking);
        walkDistO = walkDist;
        oBob = bob;
        oPitch = pitch;
        walkDist += static_cast<float>(moved) * 0.6f;
        const float speed = onGround && !swimming ? std::min(0.1f, static_cast<float>(moved) * 0.546f) : 0.0f;
        bob += (speed - bob) * 0.4f;
        pitch = jump_tilt::Tick(pitch, onGround, movedY);
    }

    float WalkBob::BedrockDistance(float partial) const {
        return (bedrockDist + (bedrockDist - bedrockDistO) * partial) * entity::bedrock::kWalkDistanceScale;
    }

    glm::mat4 BobViewMatrix(const WalkBob& b, float partial, float strength) {
        const float f1 = -Lerp(partial, b.walkDistO, b.walkDist);
        const float f2 = Lerp(partial, b.oBob, b.bob) * strength;
        const float s = std::sin(f1 * kPi), c = std::cos(f1 * kPi);
        glm::mat4 m = T(s * f2 * 0.5f, -std::fabs(c * f2), 0.0f);
        m = m * Rz(s * f2 * 3.0f);
        m = m * Rx(std::fabs(std::cos(f1 * kPi - 0.2f) * f2) * 5.0f);
        return m;
    }

    glm::mat4 HandRenderer::Projection(float fovDegrees, float aspect, float farPlane) {
        return glm::perspective(glm::radians(fovDegrees), aspect, 0.05f, farPlane);
    }

    void HandRenderer::ClearMeshCache() {
        for (auto& [key, entry] : meshCache)
            if (entry.mesh)
                worldMeshes.push_back(entry.mesh);
        meshCache.clear();
        meshAge.clear();
        meshCandidates.clear();
    }

    bool HandRenderer::Model::GroupNormals() const {
        if (!grouped) {
            grouped = true;
            quadGroup.reserve(quads.size());
            for (const Quad& q : quads) {
                size_t g = 0;
                while (g < groupNormals.size() && !(glm::dot(groupNormals[g], q.n) > 0.9999f))
                    g++;
                if (g == groupNormals.size()) {
                    if (g == kMaxGroups) {
                        tooManyGroups = true;
                        break;
                    }
                    groupNormals.push_back(q.n);
                }
                exactGroups &= groupNormals[g] == q.n;
                quadGroup.push_back(static_cast<uint8_t>(g));
            }
        }
        return !tooManyGroups;
    }

    void HandRenderer::DrawModel(const std::vector<Quad>& quads, uint32_t texture, const glm::mat4& model,
                                 const glm::vec3& light, float alphaCutoff, bool glint,
                                 const Model* cacheable, float whiteFlash, bool opaqueHand,
                                 const float* armHurtColor, glm::vec4 tint) {
        if (!renderer || !texture || quads.empty())
            return;
        if (worldPass && worldAlpha < 1.0f) {
            if (worldAlpha <= 0.0f)
                return;
            tint.a *= worldAlpha;
            alphaCutoff *= worldAlpha;
        }
        const glm::mat3 normalMatrix(model);
        const bool packLit = renderer->JavaPackDrawing() && !(worldPass && dollClip);
        const auto shade = [&](const glm::vec3& qn) {
            glm::vec3 n = normalMatrix * qn;
            const float len = glm::length(n);
            if (len > 1e-6f)
                n /= len;
            // The doll is drawn on the screen, which counts downwards.
            if (bedrockRendering && worldPass && dollClip)
                n.y = -n.y;
            const float lit =
                worldPass && terrainFaces
                    ? BedrockFaceDimming(n, *terrainFaces)
                    : FaceLight(bedrockRendering ? FaceShading::Bedrock : FaceShading::Java, n);
            return PackColor(packLit ? glm::vec3(tint) : light * lit * glm::vec3(tint), tint.a);
        };
        const auto buildMesh = [&](const uint32_t* groupColors) {
            meshVertices.resize(quads.size() * 4);
            UiVertex* out = meshVertices.data();
            for (size_t qi = 0; qi < quads.size(); qi++) {
                const Quad& q = quads[qi];
                const uint32_t color = groupColors ? groupColors[cacheable->quadGroup[qi]] : shade(q.n);
                for (int i = 0; i < 4; i++)
                    *out++ = {q.p[i].x, q.p[i].y, q.p[i].z, color, q.uv[i].x, q.uv[i].y};
            }
        };

        uint32_t mesh = 0;
        bool shared = false;
        uint32_t shades[Model::kMaxGroups];
        const bool grouped = cacheable && cacheable->GroupNormals();
        if (grouped)
            std::ranges::transform(cacheable->groupNormals, shades, shade);
        if (grouped && worldPass && !dollClip) {
            const auto quantise = [](uint32_t c) {
                uint32_t out = 0;
                for (int s = 0; s < 32; s += 8) {
                    const uint32_t b = (c >> s) & 0xFFu;
                    out |= (((b & 0xF8u) | (b >> 5)) & 0xFFu) << s;
                }
                return out;
            };
            uint32_t colors[Model::kMaxGroups];
            uint64_t key = reinterpret_cast<uintptr_t>(quads.data()) * 0x9E3779B97F4A7C15ull ^ quads.size();
            for (size_t g = 0; g < cacheable->groupNormals.size(); g++) {
                colors[g] = quantise(shades[g]);
                key = (key ^ colors[g]) * 0x100000001B3ull;
                key ^= key >> 31;
            }
            const auto it = meshCache.find(key);
            if (it != meshCache.end()) {
                meshAge.splice(meshAge.end(), meshAge, it->second.age);
                mesh = it->second.mesh;
                shared = true;
            } else if (!meshCandidates.erase(key)) {
                // First sighting of this shading: a spinning dropped item changes its shading every
                // frame, so it is drawn from the frame ring; a key that comes back is worth a buffer.
                if (meshCandidates.size() > 1024)
                    meshCandidates.clear();
                meshCandidates.insert(key);
            } else {
                buildMesh(colors);
                const auto indexCount = static_cast<uint32_t>(quads.size() * kIndicesPerQuad);
                GrowQuadIndices(meshIndices, indexCount);
                mesh = renderer->UiCreateMesh(meshVertices.data(), static_cast<uint32_t>(meshVertices.size()),
                                              meshIndices.data(), indexCount);
                if (mesh) {
                    shared = true;
                    meshCache[key] = {mesh, meshAge.insert(meshAge.end(), key)};
                    constexpr size_t kMaxCachedMeshes = 128;
                    if (meshCache.size() > kMaxCachedMeshes) {
                        const auto oldest = meshCache.find(meshAge.front());
                        worldMeshes.push_back(oldest->second.mesh);
                        meshCache.erase(oldest);
                        meshAge.pop_front();
                    }
                }
            }
        }
        if (!mesh) {
            buildMesh(grouped && cacheable->exactGroups ? shades : nullptr);
            mesh = renderer->UiCreateFrameQuadMesh(meshVertices.data(),
                                                   static_cast<uint32_t>(meshVertices.size()),
                                                   cacheable ? &cacheable->sphere : nullptr);
            if (!mesh)
                return;
        }
        if (!shared)
            (worldPass ? worldMeshes : pendingMeshes).push_back(mesh);
        UiDraw draw;
        draw.mesh = mesh;
        draw.texture = texture;
        std::copy_n(&model[0][0], 16, draw.model);
        draw.premultiplied = false;
        draw.alphaCutoff = alphaCutoff;
        draw.packOpaqueHand = opaqueHand && !worldPass;
        draw.blend = 1;
        draw.depth = true;
        if (whiteFlash > 0.0f) {
            draw.overlay[0] = draw.overlay[1] = draw.overlay[2] = 1.0f;
            draw.overlay[3] = whiteFlash;
        } else if (armHurtColor) {
            std::copy_n(armHurtColor, 4, draw.overlay);
        } else if (worldPass && worldOverlay) {
            std::copy_n(worldOverlay, 4, draw.overlay);
        }
        if (bedrockRendering && !packLit)
            for (int i = 0; i < 3; ++i)
                draw.overlayLight[i] = light[i] * tint[i] * kOverlayLight * draw.overlay[3];
        draw.shadowOnly = worldPass && worldShadowOnly && !dollClip;
        draw.itemName = currentItem.empty() ? nullptr : currentItem.c_str();
        draw.blockLight = packBlockLight;
        draw.skyLight = packSkyLight;
        draw.entityType = packEntity;
        if (worldPass && dollClip) {
            // A doll inside the interface has no layer that says so.
            draw.material = DrawMaterial::Entity;
            draw.scissor = true;
            std::copy_n(dollClip, 4, draw.scissorRect);
        }
        const UiLayer layer = !worldPass ? UiLayer::Hand : dollClip ? dollLayer : UiLayer::World;
        renderer->UiSubmit(layer, draw);
        if (glint) {
            if (glintTexture == 0)
                glintTexture = ui::CreateGlintTexture(*renderer, &glintWidth);
            if (glintTexture != 0) {
                draw.glintTexture = glintTexture;
                renderer->UiSubmit(layer, draw);
            }
        }
    }

    void HandRenderer::BeginWorldItems() {
        if (!renderer)
            return;
        if (uiAssets.Generation() != itemGeneration)
            UnloadLevelResources();
        for (uint32_t mesh : worldMeshes)
            renderer->UiDestroyMesh(mesh);
        worldMeshes.clear();
    }

    void HandRenderer::DrawWorldItem(const ui::HudItem& item, const glm::dvec3& feet, float age,
                                     uint64_t seed, const glm::vec3& light, float size,
                                     const std::optional<LyingItem>& lying) {
        currentItem = item.name;
        if (!renderer || item.Empty())
            return;
        const Model& model = ItemModel(item, itemdisplay::Context::Ground);
        if (!model.valid)
            return;
        const auto hash = [&](uint64_t salt) {
            uint64_t x = (seed + salt) * 0x9E3779B97F4A7C15ull;
            x ^= x >> 29;
            x *= 0xBF58476D1CE4E5B9ull;
            x ^= x >> 32;
            return static_cast<float>(x & 0xFFFFFF) / static_cast<float>(0x1000000);
        };
        const float bobOffs = hash(1) * 2.0f * kPi;
        const itemdisplay::Entry& groundDisplay = *model.display;
        // The model of the statue is only upright with its display pose.
        const bool statue =
            model.special && groundDisplay.special == "copper_golem_statue" && groundDisplay.hasLocal;
        const bool tabled =
            (statue || !bedrockRendering) && groundDisplay.found && groundDisplay.ground.present;
        const float scale = tabled ? groundDisplay.ground.scale.y : (model.block ? 0.25f : 0.5f);
        const float display = model.block ? 3.0f / 16.0f : 2.0f / 16.0f;
        const float yOff = std::sin(age / 10.0f + bobOffs) * 0.1f + 0.1f;
        const float spin = (age / 20.0f + bobOffs) / kDeg;
        const int copies = item.count <= 1    ? 1
                           : item.count <= 16 ? 2
                           : item.count <= 32 ? 3
                           : item.count <= 48 ? 4
                                              : 5;
        worldPass = true;

        const bool solid = model.block;
        const float kz = tabled ? groundDisplay.ground.scale.z : scale;
        // A statue's feet are one model unit below its ground display pivot.
        const float lift = statue && tabled ? size * scale : 0.25f * scale;
        glm::mat4 base =
            T(static_cast<float>(feet.x), static_cast<float>(feet.y), static_cast<float>(feet.z));
        if (lying) {
            const float tilt = std::sin(age * 0.35f + bobOffs) * lying->sway;
            base = base * T(0.0f, lying->yOffset + 0.05f * scale, 0.0f) * Ry((bobOffs + lying->spin) / kDeg) *
                   Rx(90.0f + tilt) * S(size);
        } else {
            base = base * T(0.0f, yOff + lift, 0.0f) * Ry(spin) * S(size);
        }
        if (!solid)
            base = base * T(0.0f, 0.0f, -0.09375f * static_cast<float>(copies - 1) * 0.5f * kz);
        for (int i = 0; i < copies; i++) {
            glm::mat4 m = base;
            if (i > 0) {
                const float fx = (hash(10 + i) * 2.0f - 1.0f), fy = (hash(20 + i) * 2.0f - 1.0f),
                            fz = (hash(30 + i) * 2.0f - 1.0f);
                m = solid ? m * T(fx * 0.15f, fy * 0.15f, fz * 0.15f) : m * T(fx * 0.075f, fy * 0.075f, 0.0f);
            }
            if (tabled)
                m = m * DisplayPose(model, groundDisplay, groundDisplay.ground, false);
            else
                m = m * T(0.0f, display, 0.0f) * S(scale) * T(-0.5f, -0.5f, -0.5f);
            DrawItemModel(model, m, light, false);
            if (!solid)
                base = base * T(0.0f, 0.0f, 0.09375f * kz);
        }
        worldPass = false;
    }

    void HandRenderer::DrawWorldBlock(const ui::HudItem& item, const glm::dvec3& feet, float scale,
                                      const glm::vec3& light, float whiteFlash) {
        DrawWorldBlock(item,
                       T(static_cast<float>(feet.x), static_cast<float>(feet.y), static_cast<float>(feet.z)) *
                           T(0.0f, entity::motion::BlockCentreAboveFeet(scale), 0.0f) * S(scale) *
                           T(-0.5f, -0.5f, -0.5f),
                       light, whiteFlash);
    }

    void HandRenderer::DrawWorldBlock(const ui::HudItem& item, const glm::mat4& cell, const glm::vec3& light,
                                      float whiteFlash) {
        currentItem = item.name;
        if (!renderer || item.Empty())
            return;
        const Model& model = ItemModel(item);
        if (!model.valid)
            return;
        worldPass = true;
        DrawItemModel(model, cell, light, false, whiteFlash);
        worldPass = false;
    }

    HandRenderer::WorldLook HandRenderer::WorldModel(const ui::HudItem& item) {
        if (!renderer || item.Empty())
            return {};
        const Model& model = ItemModel(item);
        return model.valid ? WorldLook{model.quads, model.texture} : WorldLook{};
    }

    void HandRenderer::DrawActivatedItem(const ui::HudItem& item, const glm::mat4& pose) {
        if (!renderer)
            return;
        const Model& model = ItemModel(item);
        if (!model.valid)
            return;
        const glm::mat4 m = pose * DisplayPose(model, *model.display, model.display->fixed, false);
        const glm::mat3 turn(m);
        // The hand left its depth behind and the screen has little of its own, so the item is kept thin.
        constexpr float depth = 0.01f;
        const auto draw = [&](const Model& part) {
            if (part.quads.empty())
                return;
            meshVertices.clear();
            for (const Quad& q : part.quads) {
                const float lit = ui::JavaActivationLight(glm::normalize(turn * q.n));
                const uint32_t color = PackColor(lit * part.tint);
                for (int i = 0; i < 4; i++) {
                    const glm::vec3 p(m * glm::vec4(q.p[i], 1.0f));
                    meshVertices.push_back({p.x, p.y, p.z * depth, color, q.uv[i].x, q.uv[i].y});
                }
            }
            UiDraw out;
            out.mesh = renderer->UiCreateFrameQuadMesh(meshVertices.data(),
                                                       static_cast<uint32_t>(meshVertices.size()), nullptr);
            if (!out.mesh)
                return;
            out.texture = part.texture;
            out.premultiplied = false;
            out.alphaCutoff = 0.1f;
            out.blend = 1;
            out.depth = true;
            renderer->UiSubmit(UiLayer::Gui, out);
            if (item.enchanted) {
                if (glintTexture == 0)
                    glintTexture = ui::CreateGlintTexture(*renderer, &glintWidth);
                out.glintTexture = glintTexture;
                if (glintTexture != 0)
                    renderer->UiSubmit(UiLayer::Gui, out);
            }
            renderer->UiDestroyMesh(out.mesh);
        };
        draw(model);
        for (const Model& part : model.parts)
            draw(part);
    }

    void HandRenderer::DrawHeld189(const ui::HudItem& item, const ItemLook& look, const Model& model,
                                   const glm::mat4& arm, bool left, const glm::vec3& light) {
        const glm::mat4 m = arm * (left ? kMirrorX : glm::mat4(1.0f)) *
                            java189ThirdPerson(look, model.block) * java189ItemSpace(model.block);
        worldPass = true;
        DrawItemModel(model, m, light, item.enchanted);
        worldPass = false;
    }

    void HandRenderer::DrawHeldItem(const ui::HudItem& item, const glm::mat4& arm, bool left,
                                    const glm::vec3& light, float bowUseTicks, bool raised, bool javaEdition,
                                    bool bedrockAnimations, float attackProgress) {
        currentItem = item.name;
        if (!renderer || item.Empty())
            return;
        const ItemLook look = itemLook(item.name, item.aux, uiAssets.HandEquipped(item.name));
        const bool java189 = anim::ClassicThirdPerson(bedrockAnimations);
        const bool nativePose = bedrockAnimations && !javaEdition && !java189;
        std::optional<ui::HudItem> drawn;
        const auto drawAs = [&](std::string name) {
            drawn = item;
            drawn->name = std::move(name);
        };
        int crossbowFrame = -1;
        if (look.kind == ItemKind::Crossbow && nativePose) {
            crossbowFrame = entity::bedrock::CrossbowFrame(item.crossbow, bowUseTicks);
        } else if (look.kind == ItemKind::Crossbow && bowUseTicks >= 0.0f && !java189) {
            const int frame = bowUseTicks >= 25.0f ? 2 : bowUseTicks >= 14.5f ? 1 : 0;
            drawAs("minecraft:crossbow_pulling_" + std::to_string(frame));
        } else if (look.kind == ItemKind::Bow && bowUseTicks >= 0.0f) {
            const int frame = java189                ? Java189BowFrame(bowUseTicks)
                              : nativePose           ? entity::bedrock::BowFrame(bowUseTicks) - 1
                              : bowUseTicks >= 18.0f ? 2
                              : bowUseTicks >= 13.0f ? 1
                                                     : 0;
            drawAs("minecraft:bow_pulling_" + std::to_string(frame));
        }
        const itemdisplay::Context context =
            raised ? itemdisplay::Context::HandUse : itemdisplay::Context::Hand;
        const Model& model = ItemModel(drawn ? *drawn : item, context, crossbowFrame);
        if (!model.valid)
            return;
        if (javaEdition && look.kind == ItemKind::Skull && model.special) {
            const glm::mat4 m = arm * (left ? kMirrorX : glm::mat4(1.0f)) * T(-0.0625f, 0.4375f, 0.0625f) *
                                java189ThirdPersonSkull();
            worldPass = true;
            DrawItemModel(model, m, light, item.enchanted);
            worldPass = false;
            return;
        }
        if (java189 && !look.afterJava189() && look.kind != ItemKind::Skull) {
            DrawHeld189(item, look, model, arm, left, light);
            return;
        }
        const itemdisplay::Entry& display =
            drawn ? itemdisplay::Lookup(item.name, item.aux, context) : *model.display;
        // Attachables and the models of a pack bring their own place.
        const bool placed = look.kind == ItemKind::Plain || look.kind == ItemKind::Food ||
                            look.kind == ItemKind::Map || look.kind == ItemKind::GoatHorn ||
                            look.kind == ItemKind::Brush;
        if (nativePose && placed && !model.special && (!model.block || display.found)) {
            const glm::mat4 hand = model.block ? entity::bedrock::HeldBlockTransform(look.low)
                                               : entity::bedrock::HeldSpriteTransform(look.grip, left);
            const bool shaped = model.block && display.hasLocal;
            worldPass = true;
            DrawItemModel(model, arm * (shaped ? hand * display.local : hand), light, item.enchanted);
            worldPass = false;
            return;
        }
        const float side = left ? -1.0f : 1.0f;
        const glm::mat4 grip = arm * Rx(-90.0f) * Ry(180.0f) * T(side / 16.0f, 2.0f / 16.0f, -10.0f / 16.0f);
        worldPass = true;
        if (look.kind == ItemKind::Trident &&
            DrawGeometryItem(item, grip, left, false,
                             nativePose ? attachable::ItemPose::Native : attachable::ItemPose::BindPose,
                             light)) {
            worldPass = false;
            return;
        }
        glm::mat4 m = grip;
        if (display.found) {
            if (look.kind == ItemKind::Spear) {
                if (bowUseTicks > 0.0f)
                    m *= javaSpearThirdPersonUse(item.name, bowUseTicks, attackProgress, !left);
                else if (attackProgress > 0.0f)
                    m *= javaSpearThirdPersonAttack(attackProgress);
            }
            m = m * DisplayPose(model, display, display.ThirdPerson(left), left);
        } else {
            glm::vec3 rot(0.0f), tr(0.0f, 3.0f, 1.0f);
            float scale = 0.55f;
            if (model.block) {
                rot = {75.0f, 45.0f, 0.0f};
                tr = {0.0f, 2.5f, 0.0f};
                scale = 0.375f;
            } else if (look.tool || look.kind == ItemKind::Spear) {
                rot = {0.0f, -90.0f, 55.0f};
                tr = {0.0f, 4.0f, 0.5f};
                scale = 0.85f;
            }
            m = m * T(side * tr.x / 16.0f, tr.y / 16.0f, tr.z / 16.0f) *
                (Rx(rot.x) * Ry(side * rot.y) * Rz(side * rot.z)) * S(scale) * T(-0.5f, -0.5f, -0.5f);
        }
        DrawItemModel(model, m, light, item.enchanted);
        worldPass = false;
    }

    void HandRenderer::DrawArm(const FrameIn& in, bool rightArm, const glm::mat4& m) {
        BuildArms(in.Slim());
        EnsureSkin(in);
        const size_t side = rightArm ? 0 : 1;
        const ArmModel& arm = modelArms && !skinFallback ? (*modelArms)[side]
                              : in.Slim()                ? armSlim[side]
                                                         : armClassic[side];
        const auto drawArmPart = [&](const Model& part, bool opaque) {
            DrawModel(part.quads, skinTexture, m, in.light, 0.1f, false, &part, 0.0f, opaque,
                      in.armHurtColor);
        };
        drawArmPart(arm.base, true);
        if (rightArm ? in.rightSleeve : in.leftSleeve) {
            EnsureSleeves3d(in);
            const Model& voxels = sleeve3d[side];
            if (sleeve3dValid && !voxels.quads.empty())
                drawArmPart(voxels, false);
            else
                drawArmPart(arm.sleeve, false);
        }
    }

    bool HandRenderer::DrawMap(const Pass& pass, const Held& held, bool twoHanded) {
        const FrameIn& in = pass.in;
        const HandSettings& settings = pass.settings;
        const uint32_t background = AttachableTexture("textures/map/map_background");
        if (!background)
            return false;

        const bool rightArm = held.motion.right;
        const auto pose = entity::bedrock::FirstPersonMapPose(in.pitch, held.motion.swing, held.motion.equip,
                                                              twoHanded, !rightArm, in.Slim());
        for (const bool right : {true, false}) {
            if (twoHanded || right == rightArm)
                DrawArm(in, right,
                        pass.ArmSpace(right) * (right ? pose.rightArm : pose.leftArm) * S(settings.scale));
        }

        const auto quad = [](float edge, float z, glm::vec2 uv = {0, 0}, float span = 1.0f) {
            return Quad{{{-edge, edge, z}, {edge, edge, z}, {edge, -edge, z}, {-edge, -edge, z}},
                        {uv, uv + glm::vec2(span, 0), uv + glm::vec2(span), uv + glm::vec2(0, span)},
                        {0, 0, 1}};
        };
        const glm::mat4 paper = pass.ItemSpace(rightArm) * pose.paper * S(settings.scale);
        currentItem = held.item.name;
        DrawModel({quad(0.55f, 0)}, background, paper, in.light, 0.1f, false);

        if (!in.map || !held.item.mapId)
            return true;
        const auto map = in.map(*held.item.mapId);
        if (map.texture)
            DrawModel({quad(0.5f, 0.002f)}, map.texture, paper, in.light, 0.1f, false);
        if (map.markers.empty())
            return true;
        static constexpr const char* places[] = {
            "textures/map/village_desert", "textures/map/village_plains", "textures/map/village_savanna",
            "textures/map/village_snowy",  "textures/map/village_taiga",  "textures/map/jungle_temple",
            "textures/map/swamp_hut"};
        const uint32_t icons = AttachableTexture("textures/map/map_icons");
        for (const auto& marker : map.markers) {
            const unsigned icon = marker.icon % 24;
            if (marker.icon >= 48 || icon == 16)
                continue;
            const uint32_t texture = icon < 16 ? icons : AttachableTexture(places[icon - 17]);
            const glm::vec2 uv = icon < 16 ? glm::vec2(icon % 4, icon / 4) * 0.25f : glm::vec2(0);
            const glm::mat4 m = paper * T(marker.x / 256.0f, -marker.y / 256.0f, 0.004f) *
                                Rz(-22.5f * (marker.rotation & 15));
            const uint32_t color = marker.colorAbgr;
            const glm::vec3 tint(color & 0xFFu, (color >> 8) & 0xFFu, (color >> 16) & 0xFFu);
            DrawModel({quad(0.03125f, 0, uv, icon < 16 ? 0.25f : 1.0f)}, texture, m, in.light * tint / 255.0f,
                      0.1f, false);
        }
        return true;
    }

    void HandRenderer::EnsureSleeves3d(const FrameIn& in) {
        if (sleeve3dSerial == skinSerialUploaded && sleeve3dFlags == in.skins3d &&
            sleeve3dFallback == skinFallback)
            return;
        sleeve3dSerial = skinSerialUploaded;
        sleeve3dFlags = in.skins3d;
        sleeve3dFallback = skinFallback;
        sleeve3d[0] = {};
        sleeve3d[1] = {};
        sleeve3dValid = false;
        const LoadedSkin* skin = in.skin;
        if (!in.skins3d || skinFallback || modelArms || !skin || !skin->hasSkin() || skin->skinWidth < 64 ||
            skin->skinHeight < 64)
            return;
        attachable::Geometry source;
        source.textureWidth = 64.0f;
        source.textureHeight = 64.0f;
        for (int side = 0; side < 2; side++) {
            const bool right = side == 0;
            const auto box = ArmBox::For(right, in.Slim());
            attachable::Bone bone;
            bone.name = right ? "rightsleeve" : "leftsleeve";
            bone.inflate = ArmBox::kSleeve;
            attachable::Cube cube;
            cube.size = box.hi - box.lo;
            cube.origin = {box.lo.x + (right ? -5.0f : 5.0f), 0.0f, box.lo.z};
            cube.uv = right ? glm::vec2(40.0f, 32.0f) : glm::vec2(48.0f, 48.0f);
            cube.inflate = ArmBox::kSleeve;
            cube.boxUv = true;
            cube.mirror = false;
            bone.cubes.push_back(cube);
            source.bones.push_back(std::move(bone));
        }
        const attachable::Geometry voxel =
            attachable::VoxelizeSkinLayers(source, skin->skinRgba.data(), skin->skinWidth, skin->skinHeight);
        for (size_t i = 0; i < voxel.bones.size() && i < 2; i++) {
            const float dx = i == 0 ? 5.0f : -5.0f;
            for (Quad q : voxel.bones[i].voxels) {
                for (glm::vec3& p : q.p) {
                    p.x += dx;
                    p.y = 10.0f - p.y;
                }
                q.n.y = -q.n.y;
                if (glm::dot(glm::cross(q.p[1] - q.p[0], q.p[2] - q.p[0]), q.n) > 0.0f)
                    std::swap(q.p[1], q.p[3]);
                sleeve3d[i].quads.push_back(q);
            }
        }
        sleeve3dValid = true;
    }

    glm::mat4 HandRenderer::Pass::ArmSpace(bool right) const {
        const HandSettings& s = settings;
        const float side = right ? 1.0f : -1.0f;
        return armView *
               playerOffset(s.armX, s.armY, s.armZ, s.armRotX, s.armRotY, s.armRotZ, s.armScale, side);
    }

    glm::mat4 HandRenderer::Pass::ItemOffset(bool right) const {
        const HandSettings& s = settings;
        return playerOffset(s.itemX, s.itemY, s.itemZ, s.itemRotX, s.itemRotY, s.itemRotZ, s.itemScale,
                            right ? 1.0f : -1.0f);
    }

    glm::mat4 HandRenderer::Pass::ItemSpace(bool right) const {
        return view * ItemOffset(right);
    }

    glm::mat4 HandRenderer::Pass::ItemSize(bool main) const {
        const auto& axes = main ? settings.mainAxes : settings.offAxes;
        return glm::scale(glm::mat4(1.0f), settings.scale * glm::vec3(axes[0], axes[1], axes[2]));
    }

    HandRenderer::Pass HandRenderer::Swung(const Pass& pass, const Held& held) {
        Motion rest = held.motion;
        rest.swing = 0.0f;
        const auto place = [&](const Motion& motion) {
            return held.item.Empty()
                       ? pass.steps.arm(glm::mat4(1.0f), motion, pass.in.Slim(), pass.settings.scale)
                       : pass.steps.itemSwing(glm::mat4(1.0f), motion);
        };
        const glm::mat4 still = place(rest), moved = place(held.motion);
        const glm::mat4 way = moved * glm::inverse(still);
        const float amount = pass.settings.swingAngle;
        // Around the point where the hand rests, so that a long way does not throw it out of the picture.
        const glm::vec3 pivot(still[3]);
        const glm::vec3 shift = glm::vec3(way * glm::vec4(pivot, 1.0f)) - pivot;
        const glm::quat turn = glm::normalize(glm::quat_cast(glm::mat3(way)));
        const float angle = glm::angle(turn);
        const float shortest = angle > glm::pi<float>() ? angle - glm::two_pi<float>() : angle;
        const glm::mat4 longer = glm::translate(glm::mat4(1.0f), pivot + shift * amount) *
                                 glm::mat4_cast(glm::angleAxis(shortest * amount, glm::axis(turn))) *
                                 glm::translate(glm::mat4(1.0f), -pivot) * glm::inverse(way);
        Pass out = pass;
        out.view = pass.view * longer;
        out.armView = pass.armView * longer;
        return out;
    }

    glm::mat4 HandRenderer::Pass::AttachmentSpace(bool right) const {
        return armView * ItemOffset(right);
    }

    bool HandRenderer::InUse(const Held& held) const {
        return held.main != useOffhandAnim;
    }

    bool HandRenderer::ShownInUse(const Held& held) const {
        return InUse(held) && usedItemName == held.item.name && (useOffhandAnim || mainSlot == usedItemSlot);
    }

    float HandRenderer::ShownUseTicks(const Held& held, float partial) const {
        return ShownInUse(held) ? RangedUseTicks(partial) : -1.0f;
    }

    bool HandRenderer::ShieldRaised(const Held& held) const {
        if (!use.shieldRaised || held.look.kind != ItemKind::Shield)
            return false;
        // With a shield in both hands the main hand's is the one in use.
        return rules->twoHands ? InUse(held) : held.main || mainHand.look.kind != ItemKind::Shield;
    }

    bool HandRenderer::SwordRaised(const Held& held) const {
        return use.swordRaised && held.look.sword && ShownInUse(held);
    }

    void HandRenderer::DrawJava189Item(const Pass& pass, const Held& held) {
        const auto& [item, look, main, motion] = held;
        const float partial = pass.in.partial, scale = pass.settings.scale;
        currentItem = item.name;
        glm::mat4 m = pass.ItemSpace(motion.right);
        if (!motion.right)
            m = m * kMirrorX;
        Java189Use pose{
            .swordRaised = !pass.in.betaAnimations && SwordRaised(held),
            .swingWhileBlocking = !pass.in.Classic(),
        };
        std::optional<ui::HudItem> drawnItem;
        if (const ShownPose& shown = shownPoses[main ? 0 : 1]; shown.kind != HeldPoseKind::Default) {
            const float ticks = static_cast<float>(shown.ticks) + partial;
            constexpr float kEatTicks = 32.0f;
            pose.swordRaised = shown.kind == HeldPoseKind::SwordBlock;
            if (shown.kind == HeldPoseKind::Eat)
                pose.eatRemaining = kEatTicks - std::fmod(ticks, kEatTicks);
            if (shown.kind == HeldPoseKind::Bow)
                pose.bowTicks = ticks;
        } else if (!pass.in.betaAnimations && InUse(held)) {
            if (use.drawing && look.kind == ItemKind::Bow) {
                const float drawn = static_cast<float>(usedTicks) - 1.0f;
                pose.bowTicks = std::max(0.0f, drawn + partial);
                drawnItem = item;
                drawnItem->name = "minecraft:bow_pulling_" + std::to_string(Java189BowFrame(drawn));
            }
            if (eatTicks > 0 && look.kind == ItemKind::Food)
                pose.eatRemaining = 33.0f - static_cast<float>(eatTicks) - partial;
        }
        m = java189Item(m, motion, pose);
        if (look.rod)
            m = m * Ry(180.0f);
        const Model& model = ItemModel(drawnItem ? *drawnItem : item);
        if (!model.valid)
            return;
        if (look.kind == ItemKind::Skull && model.special)
            m = java189Skull(m, scale);
        else
            m = m * pass.ItemSize(main) * java189ItemSpace(model.block);
        DrawItemModel(model, m, pass.in.light, item.enchanted);
    }

    bool HandRenderer::DrawPackItem(const Pass& pass, const Held& held) {
        const auto& [item, look, main, motion] = held;
        const FrameIn& in = pass.in;
        if (!pass.settings.attachables)
            return false;
        attachables.Configure(uiAssets.VanillaRoot());
        if (!attachables.HasHeldModel(item.name))
            return false;

        attachable::ItemState state;
        state.identifier = item.name;
        state.owner = in.owner;
        state.resources = in.resources;
        state.mainHand = main;
        state.mainHandItem = mainHand.item.name;
        state.offHandItem = offHand.item.name;
        state.enchanted = item.enchanted;
        state.lifeSeconds = in.lifeSeconds;
        state.partial = in.partial;
        state.using_ = use.drawing && InUse(held) && usedItemName == item.name;
        state.usedTicks = state.using_ ? RangedUseTicks(in.partial) : 0;
        state.blocking = use.shieldRaised || SwordRaised(held);
        const bool eats = look.kind == ItemKind::Food && eatTicks > 0 && InUse(held);
        if (eats) {
            state.using_ = true;
            state.usedTicks = ConsumeTicks(in.partial);
            state.maxUseTicks = static_cast<float>(items::find(item.name).useTicks);
        }
        const bool rigged = in.packHands && (motion.right ? in.packHands->hasRight : in.packHands->hasLeft);
        if (in.packHands) {
            state.ownerHost = in.packHands->ownerHost;
            state.ownerVariables = in.packHands->ownerVariables;
        } else {
            static const molang::Symbol kAttackTime = molang::Intern("attack_time"),
                                        kFirstPerson = molang::Intern("is_first_person"),
                                        kArmHeight = molang::Intern("player_arm_height");
            ownerVariables.SetNumber(kAttackTime, motion.swing);
            ownerVariables.SetNumber(kFirstPerson, 1);
            ownerVariables.SetNumber(kArmHeight, 1 - motion.equip);
            state.ownerVariables = &ownerVariables;
        }
        const float drawnTicks = state.using_ ? state.usedTicks : -1.0f;
        if (look.kind == ItemKind::Bow)
            state.animationFrame = entity::bedrock::BowFrame(drawnTicks);
        else if (look.kind == ItemKind::Crossbow)
            state.animationFrame = std::max(0, entity::bedrock::CrossbowFrame(item.crossbow, drawnTicks));
        const auto frame = attachables.Evaluate(state, main ? 0 : 1);
        if (!frame.valid)
            return false;

        currentItem = item.name;
        const float bob = main ? in.breathingBob : 0.0f;
        const auto wrist =
            entity::bedrock::FirstPersonWrist(motion.swing, motion.equip, !motion.right, in.Slim(), bob);
        const auto scale = pass.ItemSize(main);
        const auto model =
            (rigged ? pass.ItemSpace(motion.right) * (motion.right ? in.packHands->right : in.packHands->left)
                    : pass.AttachmentSpace(motion.right) * wrist) *
            scale;
        for (const auto& part : frame.parts) {
            const uint32_t texture = AttachableTexture(part.texture);
            if (!texture)
                continue;
            auto placement = part.bound ? model * T(0, -24, 0) : model;
            if (part.legacyArmPivot) {
                const auto shoulder =
                    in.packHands ? (motion.right ? in.packHands->rightShoulder : in.packHands->leftShoulder)
                                 : std::nullopt;
                const auto arm =
                    shoulder ? pass.ItemSpace(motion.right) * *shoulder
                             : pass.AttachmentSpace(motion.right) *
                                   entity::bedrock::FirstPersonArmJoint(motion.swing, motion.equip,
                                                                        !motion.right, in.Slim(), bob);
                placement = glm::translate(arm * scale, -*part.legacyArmPivot);
            }
            DrawModel(part.quads, texture, placement, in.light, 0.1f, frame.glint, nullptr, 0.0f, false,
                      nullptr, part.tint);
        }
        return true;
    }

    // Java has its own way to hold what the game knows, so only a pack's own model replaces it.
    bool HandRenderer::DrawPackModel(const Pass& pass, const Held& held) {
        attachables.Configure(uiAssets.VanillaRoot());
        return attachables.HasOwnModel(held.item.name) && DrawPackItem(pass, held);
    }

    void HandRenderer::DrawPackOrJavaItem(const Pass& pass, const Held& held) {
        if (!DrawPackModel(pass, held))
            DrawJavaItem(pass, held);
    }

    void HandRenderer::DrawPackOrJava189Item(const Pass& pass, const Held& held) {
        if (DrawPackModel(pass, held))
            return;
        if (held.look.afterJava189() || held.look.kind == ItemKind::Skull)
            DrawJavaItem(pass, held);
        else
            DrawJava189Item(pass, held);
    }

    void HandRenderer::DrawBedrockItem(const Pass& pass, const Held& held) {
        const auto& [item, look, main, motion] = held;
        if (look.kind == ItemKind::Map && DrawMap(pass, held, false))
            return;
        if (DrawPackItem(pass, held))
            return;

        const FrameIn& in = pass.in;
        const auto [swing, equip, right, pointsAhead] = motion;
        const bool left = !right, slim = in.Slim();
        const float bob = main ? in.breathingBob : 0.0f, partial = in.partial;
        const glm::mat4 space = pass.AttachmentSpace(right), view = pass.ItemSpace(right);
        const glm::mat4 scale = pass.ItemSize(main);
        const glm::mat4 spriteScale = T(0.5f, 0.5f, 0.5f) * scale * T(-0.5f, -0.5f, -0.5f);
        const float useTicks = ShownUseTicks(held, partial);
        const float drawnTicks = use.shieldRaised ? -1.0f : useTicks;
        const auto draw = [&](const glm::mat4& grip) {
            return DrawBedrockHeld(item, grip, in.light, false);
        };
        switch (look.kind) {
        case ItemKind::Bow: {
            const glm::mat4 grip = entity::bedrock::FirstPersonBowTransform(drawnTicks, swing, equip, left,
                                                                            slim, bob, in.lifeSeconds);
            if (DrawBedrockRanged(item, space * grip * scale, in.light, drawnTicks, false))
                return;
            break;
        }
        case ItemKind::Crossbow: {
            const bool loaded = item.crossbow.projectile != CrossbowState::Projectile::None;
            const float ticks = loaded ? -1.0f : drawnTicks;
            const auto pose = entity::bedrock::FirstPersonCrossbowPose(item.crossbow, ticks, swing, equip,
                                                                       left, slim, bob, in.lifeSeconds);
            if (!DrawBedrockRanged(item, space * pose.item * scale, in.light, ticks, false))
                break;
            if (pose.supportArm && !rules->twoHands)
                DrawArm(in, left, pass.ArmSpace(left) * *pose.supportArm * scale);
            return;
        }
        case ItemKind::GoatHorn:
            if (useTicks >= 0.0f &&
                draw(view * entity::bedrock::FirstPersonGoatHornTransform(equip, left) * spriteScale))
                return;
            break;
        case ItemKind::Brush:
            if (draw(view * entity::bedrock::FirstPersonBrushTransform(useTicks, swing, equip, left) *
                     spriteScale))
                return;
            break;
        case ItemKind::Spyglass:
            if (draw(space * entity::bedrock::FirstPersonSpyglassTransform(swing, equip, left, slim, bob) *
                     scale))
                return;
            break;
        case ItemKind::Shield: {
            const bool raised = use.shieldRaised &&
                                entity::bedrock::ShieldBlocksInHand(mainHand.item.name, offHand.item.name,
                                                                    main, rules->twoHands && !useOffhandAnim);
            const float raisedTicks = raised ? static_cast<float>(shieldBlockTicks) + partial : -1.0f;
            const glm::mat4 grip = entity::bedrock::FirstPersonShieldTransform(
                main, left, slim, swing, equip, raisedTicks, MainDrawsBow(), bob);
            if (draw(space * grip * scale))
                return;
            break;
        }
        case ItemKind::Trident:
            if (draw(space *
                     entity::bedrock::FirstPersonTridentTransform(drawnTicks, swing, equip, left, slim,
                                                                  in.spinAttack, bob, in.lifeSeconds) *
                     scale))
                return;
            break;
        case ItemKind::Spear: {
            if (!look.spear)
                break;
            const float recoil = !ShownInUse(held) ? 0.0f : main ? in.spearRecoil : in.offhandSpearRecoil;
            const auto spear =
                entity::bedrock::FirstPersonSpearMotion(*look.spear, swing, useTicks, usedDuringSwing);
            if (draw(space *
                     entity::bedrock::FirstPersonSpearTransform(spear, equip, left, slim, recoil, bob) *
                     scale))
                return;
            break;
        }
        case ItemKind::Food: {
            if (consumeTicks < 0 || !ShownInUse(held))
                break;
            const float duration = static_cast<float>(items::find(item.name).useTicks);
            const glm::mat4 m = view * entity::bedrock::FirstPersonConsumeTransform(
                                           ConsumeTicks(partial), duration, equip, in.aspect, left);
            if (!DrawBedrockSprite(pass, held, m * entity::bedrock::SpriteGrip(false)))
                DrawDisplayed(pass, held, m, false);
            return;
        }
        default:
            break;
        }
        // A sprite in the off hand has its own place, from which it does not sink when it changes.
        const glm::mat4 sprite = left && !main
                                     ? bedrockItem(view, {.swing = swing, .right = false}) *
                                           entity::bedrock::OffhandSpriteGrip(look.tool)
                                     : bedrockItem(view, motion) * (left ? kMirrorX : glm::mat4(1)) *
                                           entity::bedrock::SpriteGrip(look.rod);
        if (look.kind != ItemKind::Spear && DrawBedrockSprite(pass, held, sprite))
            return;
        DrawJavaItem(pass, held);
    }

    bool HandRenderer::DrawBedrockSprite(const Pass& pass, const Held& held, const glm::mat4& grip) {
        const Model& model = ItemModel(held.item);
        if (!model.valid || model.block || model.special)
            return false;
        currentItem = held.item.name;
        const glm::mat4 scaled = T(0.5f, 0.5f, 0.5f) * pass.ItemSize(held.main) * T(-0.5f, -0.5f, -0.5f);
        DrawItemModel(model, grip * scaled, pass.in.light, held.item.enchanted);
        return true;
    }

    void HandRenderer::DrawJavaItem(const Pass& pass, const Held& held) {
        const auto& [item, look, main, motion] = held;
        const FrameIn& in = pass.in;
        glm::mat4 m = pass.ItemSpace(motion.right);
        const bool ready = InUse(held) && use.drawing && !use.shieldRaised;
        const float ticks = static_cast<float>(usedTicks) + in.partial;
        std::string_view sprite;
        const auto move = [&](const Motion& arm) {
            return pass.steps.itemSwing(m, arm);
        };
        switch (look.kind) {
        case ItemKind::Bow:
            m = ready ? javaDrawing(m, motion, look.kind, ticks, 20.0f) : move(motion);
            if (ready)
                sprite = ticks / 20.0f >= 0.9f    ? "minecraft:bow_pulling_2"
                         : ticks / 20.0f >= 0.65f ? "minecraft:bow_pulling_1"
                                                  : "minecraft:bow_pulling_0";
            break;
        case ItemKind::Trident:
            m = ready ? javaDrawing(m, motion, look.kind, ticks, 10.0f) : move(motion);
            break;
        case ItemKind::Crossbow: {
            const bool draws = ready && item.crossbow.projectile == CrossbowState::Projectile::None;
            const float drawn = draws ? RangedUseTicks(in.partial) : -1.0f;
            const int charge = entity::bedrock::CrossbowChargeTicks(item.crossbow.quickCharge);
            m = draws ? javaDrawing(m, motion, look.kind, drawn, static_cast<float>(charge)) : move(motion);
            sprite = entity::bedrock::JavaCrossbowItem(item.crossbow, drawn);
            break;
        }
        case ItemKind::Spear: {
            const float jab = spearJabSwing.Progress(in.partial);
            if (ready)
                m = javaSpearUse(m, motion, item.name, ticks);
            else if (jab > 0.0f)
                m = javaSpearAttack(move({.equip = motion.equip, .right = motion.right}), motion.right, jab);
            else
                m = move(motion);
            break;
        }
        case ItemKind::Food:
            m = eatTicks > 0 && InUse(held) ? javaEating(m, motion, static_cast<float>(eatTicks) + in.partial)
                                            : move(motion);
            break;
        default:
            m = move(motion);
            break;
        }
        if (look.kind == ItemKind::Trident && pass.settings.attachables &&
            DrawGeometryItem(item, m, !motion.right, true, attachable::ItemPose::BindPose, in.light))
            return;
        DrawDisplayed(pass, held, m, !motion.right, sprite);
    }

    void HandRenderer::DrawDisplayed(const Pass& pass, const Held& held, glm::mat4 m, bool leftHand,
                                     std::string_view sprite) {
        const ui::HudItem& item = held.item;
        const glm::mat4 size = pass.ItemSize(held.main);
        currentItem = item.name;
        const itemdisplay::Context context =
            ShieldRaised(held) ? itemdisplay::Context::HandUse : itemdisplay::Context::Hand;
        std::optional<ui::HudItem> drawn;
        if (!sprite.empty() && sprite != item.name) {
            drawn = item;
            drawn->name = sprite;
        }
        const Model& model = ItemModel(drawn ? *drawn : item, context);
        if (!model.valid)
            return;
        const itemdisplay::Entry& display = itemdisplay::Lookup(item.name, item.aux, context);
        if (display.found) {
            // The player's hand scale sits between the item's transform and its recentring.
            m = m * itemdisplay::Apply(display.FirstPerson(leftHand), leftHand) * size *
                T(-0.5f, -0.5f, -0.5f);
            if (display.hasLocal && !model.special)
                m = m * display.local;
        } else if (model.block) {
            m = m * Ry(leftHand ? -45.0f : 45.0f) * S(0.4f) * size * T(-0.5f, -0.5f, -0.5f);
        } else {
            m = m * T((leftHand ? -1.0f : 1.0f) * (1.13f / 16.0f), 3.2f / 16.0f, 1.13f / 16.0f) *
                (Ry(-90.0f) * Rz(25.0f)) * S(0.68f) * size * T(-0.5f, -0.5f, -0.5f);
        }
        DrawItemModel(model, m, pass.in.light, item.enchanted);
    }

    uint32_t HandRenderer::AttachableTexture(const std::string& path) {
        const auto it = attachableTextures.find(path);
        if (it != attachableTextures.end())
            return it->second;
        Texture t;
        uint32_t id = 0;
        if (uiAssets.Image(path, t) && t.width > 0)
            id = renderer->UiCreateTexture(t.width, t.height, t.pixels.data(), false);
        if (id)
            attachableTextures[path] = id;
        return id;
    }

    bool HandRenderer::DrawGeometryItem(const ui::HudItem& item, const glm::mat4& base, bool leftHand,
                                        bool firstPerson, attachable::ItemPose pose, const glm::vec3& light) {
        currentItem = item.name;
        const itemdisplay::Entry& display =
            itemdisplay::Lookup(item.name, item.aux, itemdisplay::Context::Hand);
        const itemdisplay::Transform& t = firstPerson ? (leftHand ? display.firstLeft : display.firstRight)
                                                      : (leftHand ? display.thirdLeft : display.thirdRight);
        if (!display.found || !t.present)
            return false;
        attachables.Configure(uiAssets.VanillaRoot());
        if (!attachables.Has(item.name))
            return false;
        attachable::ItemState st;
        st.identifier = item.name;
        st.mainHand = true;
        st.firstPerson = firstPerson;
        st.enchanted = item.enchanted;
        st.pose = pose;
        const attachable::Frame frame = attachables.Evaluate(st, firstPerson ? 2 : 3);
        if (!frame.valid || frame.parts.empty())
            return false;
        const glm::mat4 m = base * itemdisplay::Apply(t, leftHand) * T(-0.5f, -0.5f, -0.5f) *
                            S(1.0f / 16.0f) * T(0.0f, -24.0f, 0.0f);
        for (const attachable::Part& part : frame.parts) {
            const uint32_t texture = AttachableTexture(part.texture);
            if (texture)
                DrawModel(part.quads, texture, m, light, 0.1f, frame.glint || item.enchanted);
        }
        return true;
    }

    HandRenderer::RigState HandRenderer::Rig(float partial) const {
        RigState r;
        r.attackTime = showSwing ? SwingProgress(partial) : 0.0f;
        r.armHeight = Lerp(partial, mainHand.oHeight, mainHand.height);
        r.offArmHeight = Lerp(partial, offHand.oHeight, offHand.height);
        r.main = mainHand.item.Empty() ? std::string() : mainHand.item.name;
        r.off = offHand.item.Empty() ? std::string() : offHand.item.name;
        r.using_ = use.drawing;
        r.blocking = use.shieldRaised;
        r.swordBlocking = use.swordRaised;
        r.usedTicks = static_cast<float>(usedTicks) + (use.drawing ? partial : 0.0f);
        if (eatTicks > 0) {
            r.using_ = true;
            r.usedTicks = ConsumeTicks(partial);
        }
        return r;
    }

    float HandRenderer::RangedUseTicks(float partial) const {
        return use.drawing ? static_cast<float>(std::max(0, usedTicks - 1)) + partial : -1.0f;
    }

    float HandRenderer::ConsumeTicks(float partial) const {
        return eatTicks > 0 ? static_cast<float>(eatTicks - 1) + partial : -1.0f;
    }

    bool HandRenderer::HasOwnModel(const Hand& hand) {
        if (hand.item.Empty())
            return false;
        attachables.Configure(uiAssets.VanillaRoot());
        return attachables.HasOwnModel(hand.item.name);
    }

    bool HandRenderer::HasBedrockAttachable(const std::string& item) {
        attachables.Configure(uiAssets.VanillaRoot());
        return attachables.Has(item) || bedrock::FindSpear(item) != nullptr;
    }

    bool HandRenderer::WantsRig(bool bedrockAnimations, const HandSettings& settings, bool pack,
                                bool packSwings) {
        if (!renderer || !settings.show || firstTick || use.scoping || !settings.bedrockRig ||
            settings.leftHanded)
            return false;
        const Style style = chooseStyle(*rules, bedrockAnimations);
        // The game holds a map with its own arms.
        const bool map = mainHand.look.kind == ItemKind::Map || offHand.look.kind == ItemKind::Map;
        if (pack && style == Style::Bedrock)
            return !map;
        if (pack && style == Style::Java189WithNewItems)
            return !map &&
                   (packSwings || (settings.attachables && (HasOwnModel(mainHand) || HasOwnModel(offHand))));
        return style == Style::BedrockModdedArm && mainHand.item.Empty();
    }

    bool HandRenderer::PlayerAttachable(attachable::ItemState& state,
                                        std::shared_ptr<attachable::Attachables::Instance>& instance,
                                        attachable::Frame& out, bool packPose, bool bedrockFrames,
                                        const CrossbowState* crossbow) {
        const ItemKind kind = itemLook(state.identifier, 0).kind;
        attachables.Configure(uiAssets.VanillaRoot());
        const bool ownPose = packPose && attachables.HasMounted(state.identifier);
        if ((kind == ItemKind::Shield && !ownPose) || attachables.IsWorn(state.identifier))
            return false;
        if (bedrockFrames) {
            const float drawnTicks = state.using_ ? state.usedTicks : -1.0f;
            if (kind == ItemKind::Bow)
                state.animationFrame = entity::bedrock::BowFrame(drawnTicks);
            else if (kind == ItemKind::Crossbow)
                state.animationFrame = std::max(
                    0, entity::bedrock::CrossbowFrame(crossbow ? *crossbow : CrossbowState{}, drawnTicks));
        } else if (state.using_ && kind == ItemKind::Bow) {
            const float pull = state.usedTicks / 20.0f;
            state.animationFrame = pull >= 0.9f ? 3 : pull >= 0.65f ? 2 : 1;
        } else if (state.using_ && kind == ItemKind::Crossbow) {
            const float charge = state.usedTicks / 25.0f;
            state.animationFrame = charge >= 1.0f ? 3 : charge >= 0.58f ? 2 : 1;
        }
        out = attachables.Evaluate(state, instance);
        return out.valid;
    }

    bool HandRenderer::ArmorAttachable(const std::string& identifier, std::string& geometry,
                                       std::string& texture, entity::ExprPtr& parentSetup, bool vanillaOnly) {
        attachables.Configure(uiAssets.VanillaRoot());
        return attachables.ArmorInfo(identifier, geometry, texture, parentSetup, vanillaOnly);
    }

    // In the order of hand::Style.
    const HandRenderer::Steps HandRenderer::steps[] = {
        {&HandRenderer::SharedSwing, bedrockArm, bedrockItem, &HandRenderer::DrawBedrockItem,
         &HandRenderer::DrawBedrockHands},
        {&HandRenderer::SwingPerHand, javaArm, javaItem, &HandRenderer::DrawJava189Item,
         &HandRenderer::DrawJavaHands},
        {&HandRenderer::SwingPerHand, javaArm, javaItem, &HandRenderer::DrawPackOrJava189Item,
         &HandRenderer::DrawJavaHands},
        {&HandRenderer::SwingPerHand, javaArm, javaItem, &HandRenderer::DrawJavaItem,
         &HandRenderer::DrawJavaHands},
        {&HandRenderer::SharedSwing, bedrockArm, bedrockItem, &HandRenderer::DrawJavaItem,
         &HandRenderer::DrawJavaHands},
        {&HandRenderer::SwingPerHand, bedrockArm, bedrockItem, &HandRenderer::DrawJavaItem,
         &HandRenderer::DrawJavaHands},
        {&HandRenderer::SwingPerHand, bedrockArm, bedrockItem, &HandRenderer::DrawPackOrJavaItem,
         &HandRenderer::DrawJavaHands},
    };

    HandRenderer::Swings HandRenderer::SwingPerHand(float partial) const {
        return {SwingProgress(partial), offSwing.Progress(partial)};
    }

    HandRenderer::Swings HandRenderer::SharedSwing(float partial) const {
        const SwingState state = BedrockSwing(partial);
        return state.offhand ? Swings{.off = state.progress} : Swings{.main = state.progress};
    }

    HandRenderer::Held HandRenderer::MainHeld(const Pass& pass, float swing, float equip) const {
        const ui::HudItem& item = mainHand.item;
        const bool loaded = mainHand.look.kind == ItemKind::Crossbow &&
                            item.crossbow.projectile != CrossbowState::Projectile::None;
        return {item, mainHand.look, true, {swing, equip, !pass.settings.leftHanded, loaded}};
    }

    HandRenderer::Held HandRenderer::OffHeld(const Pass& pass, float swing, float equip) const {
        return {offHand.item, offHand.look, false, {swing, equip, pass.settings.leftHanded}};
    }

    void HandRenderer::DrawHand(const Pass& usual, const Held& held) {
        const bool swung = usual.settings.swingAngle != 1.0f && held.motion.swing > 0.0f;
        const Pass pass = swung ? Swung(usual, held) : usual;
        const FrameIn& in = pass.in;
        if (!held.item.Empty()) {
            const bool posed = shownPoses[held.main ? 0 : 1].kind != HeldPoseKind::Default;
            if (posed) {
                DrawJava189Item(pass, held);
            } else if (SwordRaised(held) && pass.steps.item != &HandRenderer::DrawJava189Item) {
                if (!DrawPackModel(pass, held))
                    DrawJava189Item(pass, held);
            } else {
                (this->*pass.steps.item)(pass, held);
            }
        } else if (held.main && !(pass.in.packHands && pass.in.mainRigRendered)) {
            const bool right = held.motion.right;
            auto arm = pass.steps.arm(pass.ArmSpace(right), held.motion, in.Slim(), pass.settings.scale);
            arm[3].y -= ArmBox::For(right, in.Slim()).ShoulderDrop(arm);
            DrawArm(in, right, arm);
        }
    }

    void HandRenderer::DrawJavaHands(const Pass& pass, Swings swings, glm::vec2 equip) {
        const attachable::RigHands* pack = pass.in.packSwings ? pass.in.packHands : nullptr;
        if (!pack || !pack->hasRight)
            restingPackHand.reset();
        else if (swings.main <= 0.0f)
            restingPackHand = pack->right;
        if (!pass.in.mainRigRendered) {
            if (pack && restingPackHand && swings.main > 0.0f && !HasOwnModel(mainHand)) {
                // Java holds the item, and the pack moves it as far as its own hand moves.
                Pass swung = pass;
                swung.view = swung.view * pack->right * glm::inverse(*restingPackHand);
                swung.armView = swung.view;
                DrawHand(swung, MainHeld(swung, 0.0f, equip.x));
            } else {
                DrawHand(pass, MainHeld(pass, swings.main, equip.x));
            }
        }
        if (!pass.in.betaAnimations && (rules->twoHands || pass.settings.showOffhand))
            DrawHand(pass, OffHeld(pass, swings.off, equip.y));
    }

    bool HandRenderer::MainDrawsBow() const {
        return use.drawing && !useOffhandAnim && mainHand.look.kind == ItemKind::Bow &&
               usedItemName == mainHand.item.name && mainSlot == usedItemSlot;
    }

    bool HandRenderer::HangsOnArm(const Hand& hand, const HandSettings& settings) {
        switch (hand.look.kind) {
        case ItemKind::Bow:
        case ItemKind::Crossbow:
        case ItemKind::Trident:
        case ItemKind::Spear:
        case ItemKind::Shield:
        case ItemKind::Map:
        case ItemKind::Spyglass:
            return true;
        default:
            return hand.item.Empty() || (settings.attachables && attachables.HasHeldModel(hand.item.name));
        }
    }

    void HandRenderer::DrawBedrockHands(const Pass& pass, Swings swings, glm::vec2 equip) {
        const glm::vec2 arms = entity::bedrock::FirstPersonSwapOffsets(
            equip, mainHand.item.name, equippedOffhand, use.shieldRaised, rules->twoHands);
        if (HangsOnArm(mainHand, pass.settings))
            equip.x = arms.x;
        if (HangsOnArm(offHand, pass.settings))
            equip.y = arms.y;
        const Held main = MainHeld(pass, swings.main, equip.x);
        if (main.look.kind == ItemKind::Map && offHand.item.Empty() && DrawMap(pass, main, true))
            return;
        DrawHand(pass, main);
        const bool behindBow = offHand.look.kind == ItemKind::Map && MainDrawsBow();
        if ((rules->twoHands || pass.settings.showOffhand) && !behindBow)
            DrawHand(pass, OffHeld(pass, swings.off, equip.y));
    }

    void HandRenderer::Move(FrameIn& in, const HandSettings& s) {
        const float seconds = static_cast<float>(in.lifeSeconds - movedAt);
        movedAt = in.lifeSeconds;
        stepStrength.follow(in.walkSpeed, seconds);
        turnSway.turn({in.pitch, in.yaw}, seconds);
        const float yaw = Unwrap(in.yaw);
        if (!s.sway || in.betaAnimations)
            return;
        if (!in.Classic()) {
            in.viewEffect = in.viewEffect * turnSway.view(s.swayStrength);
            return;
        }
        const float xb = Lerp(in.partial, xBobO, xBob), yb = Lerp(in.partial, yBobO, yBob);
        in.viewEffect = in.viewEffect * Rx((in.pitch - xb) * 0.1f * s.swayStrength) *
                        Ry((yaw - yb) * 0.1f * s.swayStrength);
    }

    void HandRenderer::Render(const FrameIn& in, const HandSettings& s) {
        if (!renderer)
            return;
        for (uint32_t mesh : pendingMeshes)
            renderer->UiDestroyMesh(mesh);
        pendingMeshes.clear();
        if (uiAssets.Generation() != itemGeneration)
            UnloadLevelResources();
        if (!s.show || firstTick || use.scoping)
            return;

        const Style style = in.betaAnimations ? Style::Java189 : chooseStyle(*rules, in.bedrockAnimations);
        Pass pass{in, s, steps[static_cast<size_t>(style)], in.viewEffect, in.viewEffect};
        if (s.viewBobbing && s.bobHand && !in.betaAnimations && !in.Classic())
            pass.armView = glm::translate(
                pass.view, entity::bedrock::ArmWalk(
                               in.walkDistance, stepStrength.value() * s.bobStrength * s.handBob, in.Slim()));
        const Swings swings = showSwing ? (this->*pass.steps.swings)(in.partial) : Swings{};
        const glm::vec2 equip(1.0f - Lerp(in.partial, mainHand.oHeight, mainHand.height),
                              1.0f - Lerp(in.partial, offHand.oHeight, offHand.height));
        (this->*pass.steps.hands)(pass, swings, equip);
    }

    void HandRenderer::RenderFire(const hand::ScreenFire& fire, int side, const std::vector<uint8_t>& frame) {
        if (!renderer)
            return;
        if (!fireTexture || frame != fireFrame) {
            const bool sameSize = fireTexture && frame.size() == fireFrame.size();
            if (!sameSize ||
                !renderer->UiUpdateTexture(fireTexture, 0, 0, side, side, frame.data(), side * 4)) {
                if (fireTexture)
                    renderer->UiDestroyTexture(fireTexture);
                fireTexture = renderer->UiCreateTexture(side, side, frame.data(), false);
            }
            fireFrame = frame;
        }
        if (fireMesh)
            renderer->UiDestroyMesh(fireMesh);
        fireMesh = renderer->UiCreateFrameQuadMesh(fire.vertices.data(),
                                                   static_cast<uint32_t>(fire.vertices.size()));
        if (!fireTexture || !fireMesh)
            return;
        UiDraw draw;
        draw.material = DrawMaterial::Particle;
        draw.mesh = fireMesh;
        draw.texture = fireTexture;
        std::copy_n(&fire.model[0][0], 16, draw.model);
        draw.premultiplied = false;
        draw.blend = 1;
        draw.alphaCutoff = fire.alphaCutoff;
        draw.depthWrite = false;
        draw.depthFunc = DepthFunc::Always;
        draw.blockLight = 15;
        renderer->UiSubmit(UiLayer::Hand, draw);
    }
}
