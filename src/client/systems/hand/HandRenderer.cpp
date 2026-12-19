#include "client/systems/hand/ItemNames.hpp"
#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/hand/JumpTilt.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/hand/SpearAnimation.hpp"
#include "client/systems/model/ClassicVisuals.hpp"
#include "util/Env.hpp"

#include "client/systems/sprites/ItemDisplay.hpp"
#include "client/systems/sprites/SpecialItemModels.hpp"
#include "client/systems/sprites/UiImagePath.hpp"
#include "client/systems/resources/TextureLoader.hpp"

#include "client/systems/sprites/Glint.hpp"
#include "client/systems/sprites/UiAssets.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include "util/Resources.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace perlin {
    using hand::ShortName;
    namespace {
        constexpr float kPi = 3.14159265358979323846f;
        constexpr float kDeg = kPi / 180.0f;

        glm::mat4 T(float x, float y, float z) {
            return glm::translate(glm::mat4(1.0f), {x, y, z});
        }
        glm::mat4 Rx(float deg) {
            return glm::rotate(glm::mat4(1.0f), deg * kDeg, {1, 0, 0});
        }
        glm::mat4 Ry(float deg) {
            return glm::rotate(glm::mat4(1.0f), deg * kDeg, {0, 1, 0});
        }
        glm::mat4 Rz(float deg) {
            return glm::rotate(glm::mat4(1.0f), deg * kDeg, {0, 0, 1});
        }
        glm::mat4 S(float s) {
            return glm::scale(glm::mat4(1.0f), {s, s, s});
        }

        glm::mat4 RotateAround(const glm::mat4& rotation, const glm::vec3& pivot) {
            return T(pivot.x, pivot.y, pivot.z) * rotation * T(-pivot.x, -pivot.y, -pivot.z);
        }

        glm::mat4 SpearFirstPersonUse(std::string_view item, float ticks, bool right) {
            const auto u = hand::spear::UseParams::Of(hand::spear::Timing(item), ticks);
            const float invert = right ? 1.0f : -1.0f;
            glm::mat4 m =
                T(invert * (u.raise * 0.15f + u.raiseEnd * -0.05f + u.sway * -0.1f + u.swaySlow * 0.005f),
                  u.raise * -0.075f + u.raiseMiddle * 0.075f + u.swayFast * 0.01f,
                  u.raiseStart * 0.05f + u.raiseEnd * -0.05f + u.swaySlow * 0.005f);
            m *= RotateAround(Rx(-65.0f * hand::spear::InOutBack(u.raise) - 35.0f * u.lower +
                                 100.0f * u.raiseBack - 0.5f * u.swayFast),
                              {0.0f, 0.1f, 0.0f});
            const float yaw = -invert * (-90.0f * hand::spear::Progress(u.raise, 0.5f, 0.55f) +
                                         90.0f * u.sway + 2.0f * u.swaySlow);
            m *= RotateAround(Ry(yaw), {invert * 0.15f, 0.0f, 0.0f});
            return m;
        }

        glm::mat4 SpearFirstPersonAttack(float attack, bool right) {
            const float invert = right ? 1.0f : -1.0f;
            const float start = hand::spear::InOutSine(hand::spear::Progress(attack, 0.0f, 0.05f));
            const float middle = hand::spear::OutBack(hand::spear::Progress(attack, 0.05f, 0.2f));
            const float end = hand::spear::InOutExpo(hand::spear::Progress(attack, 0.4f, 1.0f));
            return T(invert * 0.1f * (start - middle), -0.075f * (start - end), 0.65f * (start - middle)) *
                   Rx(-70.0f * (start - end)) * T(0.0f, 0.0f, -0.25f * (end - middle));
        }

        glm::mat4 SpearThirdPersonUse(std::string_view item, float ticks, float swing, bool right) {
            const auto timing = hand::spear::Timing(item);
            const auto params = hand::spear::UseParams::Of(timing, ticks);
            const float attack = hand::spear::InQuad(hand::spear::Progress(swing, 0.05f, 0.2f));
            const float retract = hand::spear::InOutExpo(hand::spear::Progress(swing, 0.4f, 1.0f));
            const float raiseModified = 1.0f - hand::spear::OutBack(1.0f - params.raise);
            const float invert = right ? 1.0f : -1.0f;
            glm::mat4 m = T(0.0f, 0.0f, -timing.forward * (raiseModified - params.raiseBack));
            const float pitch = 70.0f * (params.raise - params.raiseBack) - 40.0f * (attack - retract);
            m *= RotateAround(Rx(-pitch), {0.0f, -0.03125f, 0.125f});
            const float yaw = invert * 90.0f * (params.raise - params.sway + 3.0f * retract + attack);
            m *= RotateAround(Ry(yaw), {0.0f, 0.0f, 0.125f});
            return m;
        }

        glm::mat4 SpearThirdPersonAttack(std::string_view item, float swing) {
            const float attack = hand::spear::InQuad(hand::spear::Progress(swing, 0.05f, 0.2f));
            const float retract = hand::spear::InOutExpo(hand::spear::Progress(swing, 0.4f, 1.0f));
            return RotateAround(Rx(-70.0f * (attack - retract)), {0.0f, -0.125f, 0.125f}) *
                   T(0.0f, hand::spear::Timing(item).forward * (attack - retract), 0.0f);
        }

        glm::mat4 Custom(float x, float y, float z, float rx, float ry, float rz, float scale, float side) {
            return T(side * x, y, z) * Rx(rx) * Ry(side * ry) * Rz(side * rz) * S(scale);
        }

        bool LegacySkull(const ui::HudItem& item) {
            const auto& n = item.name;
            return n == "minecraft:player_head" || n == "minecraft:skeleton_skull" ||
                   n == "minecraft:wither_skeleton_skull" || n == "minecraft:zombie_head" ||
                   n == "minecraft:creeper_head" || (n == "minecraft:skull" && item.aux >= 0 && item.aux < 5);
        }

        // Model display values from the supplied 1.8.9 skull item JSON files.
        itemdisplay::Transform LegacySkullTransform(bool thirdPerson) {
            itemdisplay::Transform t;
            t.present = true;
            t.rotation = thirdPerson ? glm::vec3(180.f, -45.f, 0.f) : glm::vec3(0.f, -180.f, 0.f);
            t.translation = thirdPerson ? glm::vec3(0.f, 1.f, -2.5f) : glm::vec3(0.f);
            t.scale = glm::vec3(thirdPerson ? .25f : .55f);
            return t;
        }

        float Lerp(float t, float a, float b) {
            return a + (b - a) * t;
        }

        bool HeldUpright(const std::string& fullName) {
            const std::string n = ShortName(fullName);
            const auto ends = [&](const char* suffix) {
                const size_t l = std::char_traits<char>::length(suffix);
                return n.size() >= l && n.compare(n.size() - l, l, suffix) == 0;
            };
            return ends("_sword") || ends("_pickaxe") || ends("_axe") || ends("_shovel") || ends("_hoe") ||
                   n == "stick" || n == "blaze_rod" || n == "bone" || n == "mace" || n == "breeze_rod" ||
                   ends("_on_a_stick") || n == "fishing_rod" || n == "debug_stick";
        }

        bool RotatesAround(const std::string& fullName) {
            const std::string n = ShortName(fullName);
            return n == "fishing_rod" || n == "carrot_on_a_stick" || n == "warped_fungus_on_a_stick";
        }

        int ClassicBowFrame(float usedTicks) {
            const int ticks = static_cast<int>(usedTicks);
            return ticks >= 18 ? 2 : ticks > 13 ? 1 : 0;
        }

        const glm::mat4 kMirrorX = glm::scale(glm::mat4(1.0f), glm::vec3(-1.0f, 1.0f, 1.0f));

        uint32_t PackColor(const glm::vec3& c) {
            auto q = [](float x) {
                return static_cast<uint32_t>(std::clamp(x, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            return 0xff000000u | (q(c.b) << 16) | (q(c.g) << 8) | q(c.r);
        }
    }

    void WalkBob::Tick(double moved, double horizontalVelocity, bool onGround, bool swimming, double movedY,
                       bool sneaking) {
        bedrockDistO = bedrockDist;
        bedrockDist += entity::bedrock::WalkStep(static_cast<float>(moved), onGround, sneaking);
        bedrockBobO = bedrockBob;
        bedrockBob = entity::bedrock::CameraBobAmount(bedrockBob, static_cast<float>(horizontalVelocity),
                                                      onGround && !swimming && moved <= 8.0);
        walkDistO = walkDist;
        oBob = bob;
        oPitch = pitch;
        walkDist += static_cast<float>(moved) * 0.6f;
        const float speed = onGround && !swimming ? std::min(0.1f, static_cast<float>(moved) * 0.546f) : 0.0f;
        bob += (speed - bob) * 0.4f;
        pitch = jump_tilt::Tick(pitch, onGround, movedY);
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
        meshCandidates.clear();
    }

    void HandRenderer::DrawModel(const std::vector<Quad>& quads, uint32_t texture, const glm::mat4& model,
                                 const glm::vec3& light, float alphaCutoff, bool glint, float redTint,
                                 const Model* cacheable, float whiteFlash, bool opaqueHand) {
        if (!renderer || !texture || quads.empty())
            return;
        static const glm::vec3 l0 = glm::normalize(glm::vec3(0.2f, 1.0f, -0.7f));
        static const glm::vec3 l1 = glm::normalize(glm::vec3(-0.2f, 1.0f, 0.7f));
        const glm::mat3 normalMatrix(model);
        const bool packLit = renderer->JavaPackDrawing() && !(worldPass && dollClip);
        const auto shade = [&](const glm::vec3& qn) {
            glm::vec3 n = normalMatrix * qn;
            const float len = glm::length(n);
            if (len > 1e-6f)
                n /= len;
            const float lit = std::min(
                1.0f, (std::max(0.0f, glm::dot(n, l0)) + std::max(0.0f, glm::dot(n, l1))) * 0.6f + 0.4f);
            return packLit ? 0xFFFFFFFFu : PackColor(light * lit);
        };
        const auto buildMesh = [&](const uint32_t* groupColors) {
            std::vector<UiVertex> vertices;
            vertices.reserve(quads.size() * 4);
            for (size_t qi = 0; qi < quads.size(); qi++) {
                const Quad& q = quads[qi];
                const uint32_t color = groupColors ? groupColors[cacheable->quadGroup[qi]] : shade(q.n);
                for (int i = 0; i < 4; i++)
                    vertices.push_back({q.p[i].x, q.p[i].y, q.p[i].z, color, q.uv[i].x, q.uv[i].y});
            }
            return vertices;
        };

        uint32_t mesh = 0;
        bool shared = false;
        if (cacheable && worldPass && !dollClip && &cacheable->quads == &quads) {
            if (!cacheable->grouped) {
                cacheable->grouped = true;
                cacheable->quadGroup.reserve(quads.size());
                for (const Quad& q : quads) {
                    size_t g = 0;
                    for (; g < cacheable->groupNormals.size(); g++)
                        if (glm::dot(cacheable->groupNormals[g], q.n) > 0.9999f)
                            break;
                    if (g == cacheable->groupNormals.size()) {
                        if (g >= 16) {
                            cacheable->tooManyGroups = true;
                            break;
                        }
                        cacheable->groupNormals.push_back(q.n);
                    }
                    cacheable->quadGroup.push_back(static_cast<uint8_t>(g));
                }
            }
            if (!cacheable->tooManyGroups && cacheable->quadGroup.size() == quads.size()) {
                const auto quantise = [](uint32_t c) {
                    uint32_t out = 0;
                    for (int s = 0; s < 32; s += 8) {
                        const uint32_t b = (c >> s) & 0xFFu;
                        out |= (((b & 0xF8u) | (b >> 5)) & 0xFFu) << s;
                    }
                    return out;
                };
                uint32_t colors[16];
                uint64_t key =
                    reinterpret_cast<uintptr_t>(quads.data()) * 0x9E3779B97F4A7C15ull ^ quads.size();
                for (size_t g = 0; g < cacheable->groupNormals.size(); g++) {
                    colors[g] = quantise(shade(cacheable->groupNormals[g]));
                    key = (key ^ colors[g]) * 0x100000001B3ull;
                    key ^= key >> 31;
                }
                const auto it = meshCache.find(key);
                if (it != meshCache.end()) {
                    it->second.used = ++meshCacheTick;
                    mesh = it->second.mesh;
                    shared = true;
                } else if (!meshCandidates.erase(key)) {
                    // First sighting of this shading: a spinning dropped item changes its shading every
                    // frame, so it is drawn from the frame ring; a key that comes back is worth a buffer.
                    if (meshCandidates.size() > 1024)
                        meshCandidates.clear();
                    meshCandidates.insert(key);
                } else {
                    auto vertices = buildMesh(colors);
                    std::vector<uint32_t> indices(quads.size() * 6);
                    WriteQuadIndices(indices.data(), 0, static_cast<uint32_t>(quads.size()));
                    mesh = renderer->UiCreateMesh(vertices.data(), static_cast<uint32_t>(vertices.size()),
                                                  indices.data(), static_cast<uint32_t>(indices.size()));
                    if (mesh) {
                        shared = true;
                        meshCache[key] = {mesh, ++meshCacheTick};
                        constexpr size_t kMaxCachedMeshes = 128;
                        while (meshCache.size() > kMaxCachedMeshes) {
                            auto oldest = meshCache.begin();
                            for (auto e = meshCache.begin(); e != meshCache.end(); ++e)
                                if (e->second.used < oldest->second.used)
                                    oldest = e;
                            worldMeshes.push_back(oldest->second.mesh);
                            meshCache.erase(oldest);
                        }
                    }
                }
            }
        }
        if (!mesh) {
            auto vertices = buildMesh(nullptr);
            mesh = renderer->UiCreateFrameQuadMesh(vertices.data(), static_cast<uint32_t>(vertices.size()));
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
        } else if (redTint > 0.0f) {
            draw.overlay[0] = 1.0f;
            draw.overlay[1] = 0.0f;
            draw.overlay[2] = 0.0f;
            draw.overlay[3] = 0.3f;
        }
        draw.shadowOnly = worldPass && worldShadowOnly && !dollClip;
        draw.itemName = currentItem.empty() ? nullptr : currentItem.c_str();
        draw.blockLight = packBlockLight;
        draw.skyLight = packSkyLight;
        draw.entityType = packEntity;
        if (worldPass && dollClip) {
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
                static const float kGlintStrength =
                    PERLIN_ENV("PERLIN_GLINT_STRENGTH")
                        ? static_cast<float>(std::atof(PERLIN_ENV("PERLIN_GLINT_STRENGTH")))
                        : 1.0f;
                draw.glintStrength = kGlintStrength;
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
                                     uint64_t seed, const glm::vec3& light, float size) {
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
        const itemdisplay::Entry& groundDisplay =
            itemdisplay::Lookup(item.name, item.aux, itemdisplay::Context::Ground);
        const bool tabled = groundDisplay.found && groundDisplay.ground.present;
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
        glm::mat4 base =
            T(static_cast<float>(feet.x), static_cast<float>(feet.y), static_cast<float>(feet.z)) *
            T(0.0f, yOff + 0.25f * scale, 0.0f) * Ry(spin) * S(size);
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
        currentItem = item.name;
        if (!renderer || item.Empty())
            return;
        const Model& model = ItemModel(item);
        if (!model.valid)
            return;
        const glm::mat4 m =
            T(static_cast<float>(feet.x), static_cast<float>(feet.y), static_cast<float>(feet.z)) *
            T(0.0f, entity::motion::BlockCentreAboveFeet(scale), 0.0f) * S(scale) * T(-0.5f, -0.5f, -0.5f);
        worldPass = true;
        DrawItemModel(model, m, light, false, whiteFlash);
        worldPass = false;
    }

    void HandRenderer::DrawHeldItem(const ui::HudItem& item, const glm::mat4& arm, bool left,
                                    const glm::vec3& light, float bowUseTicks, bool raised, bool javaEdition,
                                    bool bedrockAnimations, float attackProgress) {
        currentItem = item.name;
        if (!renderer || item.Empty())
            return;
        const bool classic = anim::ClassicThirdPerson(bedrockAnimations) && !ModernItem(item.name);
        const bool nativePose =
            bedrockAnimations && !javaEdition && !anim::ClassicThirdPerson(bedrockAnimations);
        const bool bedrockCrossbow = item.name == "minecraft:crossbow" && nativePose;
        ui::HudItem renderedItem = item;
        if (!bedrockCrossbow && item.name == "minecraft:crossbow" && bowUseTicks >= 0.0f &&
            !anim::ClassicThirdPerson(bedrockAnimations)) {
            const int frame = bowUseTicks >= 25.0f ? 2 : bowUseTicks >= 14.5f ? 1 : 0;
            renderedItem.name = "minecraft:crossbow_pulling_" + std::to_string(frame);
        }
        if (item.name == "minecraft:bow" && bowUseTicks >= 0.0f) {
            const int frame = classic ? ClassicBowFrame(bowUseTicks)
                                      : (bowUseTicks >= 18.0f   ? 2
                                         : bowUseTicks >= 13.0f ? 1
                                                                : 0);
            renderedItem.name = "minecraft:bow_pulling_" + std::to_string(frame);
        }
        const itemdisplay::Context context =
            raised ? itemdisplay::Context::HandUse : itemdisplay::Context::Hand;
        const int frame = bedrockCrossbow ? entity::bedrock::CrossbowFrame(item.crossbow, bowUseTicks) : -1;
        const Model& model = ItemModel(renderedItem, context, frame);
        if (!model.valid)
            return;
        if (javaEdition && LegacySkull(item) && model.special) {
            const glm::mat4 m = arm * (left ? kMirrorX : glm::mat4(1.0f)) * T(-0.0625f, 0.4375f, 0.0625f) *
                                itemdisplay::Pose(LegacySkullTransform(true), false);
            worldPass = true;
            DrawItemModel(model, m, light, item.enchanted);
            worldPass = false;
            return;
        }
        if (classic && !LegacySkull(item)) {
            glm::mat4 c = T(-0.0625f, 0.4375f, 0.0625f);
            if (model.block) {
                c = c * T(0.0f, 0.1875f, -0.3125f) * Rx(20.0f) * Ry(45.0f) *
                    glm::scale(glm::mat4(1.0f), glm::vec3(-0.375f, -0.375f, 0.375f));
            } else if (item.name == "minecraft:bow") {
                c = c * T(0.0f, 0.125f, 0.3125f) * Ry(-20.0f) *
                    glm::scale(glm::mat4(1.0f), glm::vec3(0.625f, -0.625f, 0.625f)) * Rx(-100.0f) * Ry(45.0f);
            } else if (HeldUpright(item.name)) {
                if (RotatesAround(item.name))
                    c = c * Rz(180.0f) * T(0.0f, -0.125f, 0.0f);
                c = c * T(0.0f, 0.1875f, 0.0f) *
                    glm::scale(glm::mat4(1.0f), glm::vec3(0.625f, -0.625f, 0.625f)) * Rx(-100.0f) * Ry(45.0f);
            } else {
                c = c * T(0.25f, 0.1875f, -0.1875f) * S(0.375f) * Rz(60.0f) * Rx(-90.0f) * Rz(20.0f);
            }
            const glm::mat4 m = arm * (left ? kMirrorX : glm::mat4(1.0f)) * c * ClassicItemSpace(model);
            worldPass = true;
            DrawItemModel(model, m, light, item.enchanted);
            worldPass = false;
            return;
        }
        const float side = left ? -1.0f : 1.0f;
        std::string n = item.name.starts_with("minecraft:") ? item.name.substr(10) : item.name;
        const auto ends = [&](const char* suffix) {
            const size_t l = std::char_traits<char>::length(suffix);
            return n.size() >= l && n.compare(n.size() - l, l, suffix) == 0;
        };
        const bool handheld = ends("_sword") || ends("_pickaxe") || ends("_axe") || ends("_shovel") ||
                              ends("_hoe") || ends("_spear") || n == "stick" || n == "blaze_rod" ||
                              n == "bone" || n == "mace" || n == "breeze_rod" || ends("_on_a_stick") ||
                              n == "fishing_rod";
        const itemdisplay::Entry& display = itemdisplay::Lookup(item.name, item.aux, context);
        const itemdisplay::Transform& third = display.ThirdPerson(left);
        if (item.name == "minecraft:trident") {
            const glm::mat4 base =
                arm * Rx(-90.0f) * Ry(180.0f) * T(side / 16.0f, 2.0f / 16.0f, -10.0f / 16.0f);
            worldPass = true;
            const bool drawn = DrawGeometryItem(item, base, left, false, nativePose, light);
            worldPass = false;
            if (drawn)
                return;
        }
        if (display.found) {
            // ItemInHandLayer: translateToHand, rotate X -90 and Y 180, translate((left ? -1 : 1) / 16, 0.125,
            // -0.625), then the item's third-person ItemTransform (NO_TRANSFORM is just the -0.5 recentring).
            glm::mat4 held = arm * Rx(-90.0f) * Ry(180.0f) * T(side / 16.0f, 2.0f / 16.0f, -10.0f / 16.0f);
            if (item.name.ends_with("_spear")) {
                if (bowUseTicks > 0.0f)
                    held *= SpearThirdPersonUse(item.name, bowUseTicks, attackProgress, !left);
                else if (attackProgress > 0.0f)
                    held *= SpearThirdPersonAttack(item.name, attackProgress);
            }
            held = held * DisplayPose(model, display, third, left);
            worldPass = true;
            DrawItemModel(model, held, light, item.enchanted);
            worldPass = false;
            return;
        }
        glm::vec3 rot(0.0f), tr(0.0f);
        float scale = 1.0f;
        if (model.block) {
            rot = {75.0f, 45.0f, 0.0f};
            tr = {0.0f, 2.5f, 0.0f};
            scale = 0.375f;
        } else if (handheld) {
            rot = {0.0f, -90.0f, 55.0f};
            tr = {0.0f, 4.0f, 0.5f};
            scale = 0.85f;
        } else {
            tr = {0.0f, 3.0f, 1.0f};
            scale = 0.55f;
        }
        glm::mat4 m = arm * Rx(-90.0f) * Ry(180.0f) * T(side / 16.0f, 2.0f / 16.0f, -10.0f / 16.0f);
        m = m * T(side * tr.x / 16.0f, tr.y / 16.0f, tr.z / 16.0f) *
            (Rx(rot.x) * Ry(side * rot.y) * Rz(side * rot.z)) * S(scale) * T(-0.5f, -0.5f, -0.5f);
        worldPass = true;
        DrawItemModel(model, m, light, item.enchanted);
        worldPass = false;
    }

    void HandRenderer::RenderArm(const FrameIn& in, const HandSettings& s, bool rightArm, float swing,
                                 float equip) {
        const float f = rightArm ? 1.0f : -1.0f;
        glm::mat4 m = in.viewEffect;
        m = m * Custom(s.armX, s.armY, s.armZ, s.armRotX, s.armRotY, s.armRotZ, s.armScale, f);
        if (!anim::ClassicFirstPerson(in.bedrockAnimations)) {
            m = m * entity::bedrock::ArmTransform(swing, equip, !rightArm, in.slimArm) * S(s.scale);
        } else {
            const float f1 = std::sqrt(swing);
            const float f2 = -0.3f * std::sin(f1 * kPi);
            const float f3 = 0.4f * std::sin(f1 * kPi * 2.0f);
            const float f4 = -0.4f * std::sin(swing * kPi);
            m = m * T(f * (f2 + 0.64000005f), f3 - 0.6f + equip * -0.6f, f4 - 0.71999997f);
            m = m * Ry(f * 45.0f);
            const float f5 = std::sin(swing * swing * kPi);
            const float f6 = std::sin(f1 * kPi);
            m = m * Ry(f * f6 * 70.0f);
            m = m * Rz(f * f5 * -20.0f);
            static const float au =
                PERLIN_ENV("PERLIN_ARMU") ? static_cast<float>(std::atof(PERLIN_ENV("PERLIN_ARMU"))) : 1.0f;
            m = m * T(f * -1.0f * au, 3.6f * au, 3.5f * au);
            m = m * Rz(f * 120.0f);
            m = m * Rx(200.0f);
            m = m * Ry(f * -135.0f);
            m = m * T(f * 5.6f * au, 0.0f, 0.0f);
            const float pivotY = in.slimArm ? 2.5f : 2.0f;
            const glm::mat4 part = (rightArm ? T(-5.0f / 16.0f, pivotY / 16.0f, 0.0f) * Rz(0.1f / kDeg)
                                             : T(5.0f / 16.0f, pivotY / 16.0f, 0.0f) * Rz(-0.1f / kDeg)) *
                                   S(1.0f / 16.0f) * S(s.scale);
            m = m * part;
        }
        DrawArm(in, rightArm, m);
    }

    void HandRenderer::DrawArm(const FrameIn& in, bool rightArm, const glm::mat4& m) {
        BuildArms(in.slimArm);
        EnsureSkin(in);
        const ArmModel& arm = (in.slimArm ? armSlim : armClassic)[rightArm ? 0 : 1];
        DrawModel(arm.base, skinTexture, m, in.light, 0.1f, false, in.hurt, nullptr, 0.0f, true);
        if (rightArm ? in.rightSleeve : in.leftSleeve) {
            EnsureSleeves3d(in);
            const std::vector<Quad>& voxels = sleeve3d[rightArm ? 0 : 1];
            if (sleeve3dValid && !voxels.empty())
                DrawModel(voxels, skinTexture, m, in.light, 0.1f, false, in.hurt);
            else
                DrawModel(arm.sleeve, skinTexture, m, in.light, 0.1f, false, in.hurt);
        }
    }

    bool HandRenderer::RenderMap(const FrameIn& in, const HandSettings& settings, const ui::HudItem& item,
                                 bool rightArm, bool twoHanded, float swing, float equip) {
        const uint32_t background = AttachableTexture("textures/map/map_background");
        if (!background)
            return false;

        const auto pose =
            entity::bedrock::FirstPersonMapPose(in.pitch, swing, equip, twoHanded, !rightArm, in.slimArm);
        for (const bool right : {true, false}) {
            if (!twoHanded && right != rightArm)
                continue;
            const glm::mat4 offset =
                Custom(settings.armX, settings.armY, settings.armZ, settings.armRotX, settings.armRotY,
                       settings.armRotZ, settings.armScale, right ? 1 : -1);
            DrawArm(in, right,
                    in.viewEffect * offset * (right ? pose.rightArm : pose.leftArm) * S(settings.scale));
        }

        const auto quad = [](float edge, float z, glm::vec2 uv = {0, 0}, float span = 1.0f) {
            return Quad{{{-edge, edge, z}, {edge, edge, z}, {edge, -edge, z}, {-edge, -edge, z}},
                        {uv, uv + glm::vec2(span, 0), uv + glm::vec2(span), uv + glm::vec2(0, span)},
                        {0, 0, 1}};
        };
        const glm::mat4 offset =
            Custom(settings.itemX, settings.itemY, settings.itemZ, settings.itemRotX, settings.itemRotY,
                   settings.itemRotZ, settings.itemScale, rightArm ? 1 : -1);
        const glm::mat4 paper = in.viewEffect * offset * pose.paper * S(settings.scale);
        currentItem = item.name;
        DrawModel({quad(0.55f, 0)}, background, paper, in.light, 0.1f, false);

        if (!in.map || !item.mapId)
            return true;
        const auto map = in.map(*item.mapId);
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
        if (sleeve3dSerial == in.skinSerial && sleeve3dFlags == in.skins3d &&
            sleeve3dFallback == skinFallback)
            return;
        sleeve3dSerial = in.skinSerial;
        sleeve3dFlags = in.skins3d;
        sleeve3dFallback = skinFallback;
        sleeve3d[0].clear();
        sleeve3d[1].clear();
        sleeve3dValid = false;
        const LoadedSkin* skin = in.skin;
        if (!in.skins3d || skinFallback || !skin || !skin->hasSkin() || skin->skinWidth < 64 ||
            skin->skinHeight < 64)
            return;
        attachable::Geometry source;
        source.textureWidth = 64.0f;
        source.textureHeight = 64.0f;
        const float w = in.slimArm ? 3.0f : 4.0f;
        for (int side = 0; side < 2; side++) {
            const bool right = side == 0;
            attachable::Bone bone;
            bone.name = right ? "rightsleeve" : "leftsleeve";
            bone.inflate = 0.25f;
            attachable::Cube cube;
            cube.size = {w, 12.0f, 4.0f};
            cube.origin = {right ? (in.slimArm ? -7.0f : -8.0f) : 4.0f, 0.0f, -2.0f};
            cube.uv = right ? glm::vec2(40.0f, 32.0f) : glm::vec2(48.0f, 48.0f);
            cube.inflate = 0.25f;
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
                sleeve3d[i].push_back(q);
            }
        }
        sleeve3dValid = true;
    }

    glm::mat4 HandRenderer::ClassicItemSpace(const Model& model) const {
        if (model.block)
            return Ry(90.0f) * T(-0.5f, -0.5f, -0.5f);
        return T(0.0f, -0.3f, 0.0f) * S(1.5f) * Ry(50.0f) * Rz(335.0f) * T(-0.9375f, -0.0625f, 0.0f) *
               T(1.0f, 0.0f, 0.5f - 1.0f / 32.0f) * Ry(180.0f);
    }

    void HandRenderer::RenderClassicItem(const FrameIn& in, const HandSettings& s, const ui::HudItem& item,
                                         bool rightArm, float swing, float equip) {
        currentItem = item.name;
        const float side = rightArm ? 1.0f : -1.0f;
        glm::mat4 m = in.viewEffect;
        m = m * Custom(s.itemX, s.itemY, s.itemZ, s.itemRotX, s.itemRotY, s.itemRotZ, s.itemScale, side);
        if (!rightArm)
            m = m * kMirrorX;
        const bool isMain = (&item == &mainShown) != useOffhandAnim;
        const bool drawing = isMain && useHeld && item.name == "minecraft:bow";
        const bool eating = isMain && eatTicks > 0 && ui::IsFood(item.name);
        // ItemRenderer.renderItemInFirstPerson: an item in use is drawn without the swing.
        const bool swordBlock = isMain && swordBlocking;
        swing = drawing || eating || swordBlock ? 0.0f : std::clamp(swing, 0.0f, 1.0f);
        if (eating) {
            const auto pose = entity::classic::Eating(33.0f - static_cast<float>(eatTicks) - in.partial);
            m = m * T(0.0f, pose.bob, 0.0f) * T(pose.ease * 0.6f, -pose.ease * 0.5f, 0.0f) *
                Ry(pose.ease * 90.0f) * Rx(pose.ease * 10.0f) * Rz(pose.ease * 30.0f);
        }
        const float sq = std::sqrt(swing);
        if (!drawing && !eating)
            m = m * T(-std::sin(sq * kPi) * 0.4f, std::sin(sq * kPi * 2.0f) * 0.2f,
                      -std::sin(swing * kPi) * 0.2f);
        m = m * T(0.7f * 0.8f, -0.65f * 0.8f - equip * 0.6f, -0.9f * 0.8f);
        m = m * Ry(45.0f);
        m = m * Ry(-std::sin(swing * swing * kPi) * 20.0f) * Rz(-std::sin(sq * kPi) * 20.0f) *
            Rx(-std::sin(sq * kPi) * 80.0f);
        m = m * S(0.4f);
        if (swordBlock) // ItemRenderer.doBlockTransformations
            m = m * T(-0.5f, 0.2f, 0.0f) * Ry(30.0f) * Rx(-80.0f) * Ry(60.0f);
        ui::HudItem shown = item;
        if (drawing) {
            const float used = std::max(0.0f, static_cast<float>(usedTicks) - 1.0f + in.partial);
            m = m * Rz(-18.0f) * Ry(-12.0f) * Rx(-8.0f) * T(-0.9f, 0.2f, 0.0f);
            float pull = used / 20.0f;
            pull = std::min((pull * pull + pull * 2.0f) / 3.0f, 1.0f);
            if (pull > 0.1f)
                m = m * T(0.0f, std::sin((used - 0.1f) * 1.3f) * 0.01f * (pull - 0.1f), 0.0f);
            m = m * T(0.0f, 0.0f, pull * 0.1f) * Rz(-335.0f) * Ry(-50.0f) * T(0.0f, 0.5f, 0.0f) *
                glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, 1.0f + pull * 0.2f)) *
                T(0.0f, -0.5f, 0.0f) * Ry(50.0f) * Rz(335.0f);
            shown.name = "minecraft:bow_pulling_" +
                         std::to_string(ClassicBowFrame(static_cast<float>(usedTicks) - 1.0f));
        }
        if (RotatesAround(item.name))
            m = m * Ry(180.0f);
        const Model& model = ItemModel(shown.name == item.name ? item : shown);
        if (!model.valid)
            return;
        if (in.javaEdition && LegacySkull(item) && model.special)
            m = m * itemdisplay::Apply(LegacySkullTransform(false), false) * S(s.scale) * T(-.5f, -.5f, -.5f);
        else
            m = m * S(s.scale) * ClassicItemSpace(model);
        DrawItemModel(model, m, in.light, item.enchanted);
    }

    bool HandRenderer::ShieldRaised(const ui::HudItem& item, bool rightArm, const HandSettings& s) const {
        if (!blocking || item.name != "minecraft:shield")
            return false;
        // With a shield in both hands the main hand's is the one in use.
        const bool mainHand = rightArm == !s.leftHanded;
        if (modernJavaHands || bedrockOffhandParity)
            return mainHand != useOffhandAnim;
        return mainHand || mainShown.name != "minecraft:shield";
    }

    void HandRenderer::RenderItem(const FrameIn& in, const HandSettings& s, const ui::HudItem& item,
                                  bool rightArm, float swing, float equip) {
        currentItem = item.name;
        const float side = rightArm ? 1.0f : -1.0f;
        glm::mat4 m = in.viewEffect;
        m = m * Custom(s.itemX, s.itemY, s.itemZ, s.itemRotX, s.itemRotY, s.itemRotZ, s.itemScale, side);
        const bool mainHand = &item == &mainShown;
        const bool activeHand = mainHand != useOffhandAnim;
        const bool isBow = item.name == "minecraft:bow", isTrident = item.name == "minecraft:trident",
                   isCrossbow = item.name == "minecraft:crossbow", isSpear = item.name.ends_with("_spear");
        const bool nativePose =
            in.bedrockAnimations && !in.javaEdition && !anim::ClassicFirstPerson(in.bedrockAnimations);
        const auto* spear = nativePose ? bedrock::FindSpear(item.name) : nullptr;
        const bool bedrockCrossbow = isCrossbow && nativePose;
        const bool loaded = bedrockCrossbow && item.crossbow.projectile != CrossbowState::Projectile::None;
        const bool displayedUseItem =
            !bedrockCrossbow || (usedItemName == item.name && (useOffhandAnim || mainSlot == usedItemSlot));
        const bool useAnim = activeHand && useHeld && !blocking && !loaded && displayedUseItem &&
                             (isBow || isTrident || isCrossbow || isSpear);
        if (isBow && in.bedrockAnimations && !in.javaEdition &&
            !anim::ClassicFirstPerson(in.bedrockAnimations)) {
            const bool drawingBow =
                useAnim && usedItemName == item.name && (useOffhandAnim || mainSlot == usedItemSlot);
            const float bowTicks = drawingBow ? RangedUseTicks(in.partial) : -1.0f;
            const glm::mat4 grip = entity::bedrock::FirstPersonBowTransform(
                bowTicks, swing, equip, !rightArm, in.slimArm, in.breathingBob, in.lifeSeconds);
            if (DrawBedrockRanged(item, m * grip * S(s.scale), in.light, bowTicks, false))
                return;
        }
        const float crossbowUseTicks = bedrockCrossbow && useAnim ? RangedUseTicks(in.partial) : -1.0f;
        if (bedrockCrossbow) {
            const auto pose = entity::bedrock::FirstPersonCrossbowPose(item.crossbow, crossbowUseTicks, swing,
                                                                       equip, !rightArm, in.slimArm,
                                                                       in.breathingBob, in.lifeSeconds);
            if (DrawBedrockRanged(item, m * pose.item * S(s.scale), in.light, crossbowUseTicks, false)) {
                if (pose.supportArm) {
                    const glm::mat4 settings =
                        Custom(s.armX, s.armY, s.armZ, s.armRotX, s.armRotY, s.armRotZ, s.armScale, -side);
                    DrawArm(in, !rightArm, in.viewEffect * settings * *pose.supportArm * S(s.scale));
                }
                return;
            }
        }
        const auto applyArm = [&](glm::mat4 b) {
            return b * T(side * 0.56f, -0.52f + equip * -0.6f, -0.72f);
        };
        if (item.name == "minecraft:goat_horn" && in.bedrockAnimations && !in.javaEdition &&
            !anim::ClassicFirstPerson(in.bedrockAnimations) && activeHand && useHeld &&
            usedItemName == item.name && (useOffhandAnim || mainSlot == usedItemSlot)) {
            const glm::mat4 grip = entity::bedrock::FirstPersonGoatHornTransform(equip, !rightArm);
            const glm::mat4 scale = T(0.5f, 0.5f, 0.5f) * S(s.scale) * T(-0.5f, -0.5f, -0.5f);
            if (DrawBedrockHeld(item, m * grip * scale, in.light, false))
                return;
        }
        if (item.name == "minecraft:brush" && in.bedrockAnimations && !in.javaEdition &&
            !anim::ClassicFirstPerson(in.bedrockAnimations)) {
            const bool brushing =
                activeHand && usedItemName == item.name && (useOffhandAnim || mainSlot == usedItemSlot);
            const glm::mat4 grip = entity::bedrock::FirstPersonBrushTransform(
                brushing ? RangedUseTicks(in.partial) : -1.0f, swing, equip, !rightArm);
            const glm::mat4 scale = T(0.5f, 0.5f, 0.5f) * S(s.scale) * T(-0.5f, -0.5f, -0.5f);
            if (DrawBedrockHeld(item, m * grip * scale, in.light, false))
                return;
        }
        if (item.name == "minecraft:spyglass" && in.bedrockAnimations && !in.javaEdition &&
            !anim::ClassicFirstPerson(in.bedrockAnimations)) {
            const glm::mat4 grip = entity::bedrock::FirstPersonSpyglassTransform(swing, equip, !rightArm,
                                                                                 in.slimArm, in.breathingBob);
            if (DrawBedrockHeld(item, m * grip * S(s.scale), in.light, false))
                return;
        }
        if (item.name == "minecraft:shield" && in.bedrockAnimations && !in.javaEdition &&
            !anim::ClassicFirstPerson(in.bedrockAnimations)) {
            const bool raised =
                blocking && entity::bedrock::ShieldBlocksInHand(mainShown.name, offShown.name, mainHand,
                                                                bedrockOffhandParity && !useOffhandAnim);
            const float blockTicks = raised ? static_cast<float>(shieldBlockTicks) + in.partial : -1.0f;
            const bool drawingBow =
                useHeld && !useOffhandAnim && mainShown.name == "minecraft:bow" && mainSlot == usedItemSlot;
            const glm::mat4 grip = entity::bedrock::FirstPersonShieldTransform(
                mainHand, !rightArm, in.slimArm, swing, equip, blockTicks, drawingBow, in.breathingBob);
            if (DrawBedrockHeld(item, m * grip * S(s.scale), in.light, false))
                return;
        }
        if (isTrident && in.bedrockAnimations && !in.javaEdition &&
            !anim::ClassicFirstPerson(in.bedrockAnimations)) {
            const bool charging =
                useAnim && usedItemName == item.name && (useOffhandAnim || mainSlot == usedItemSlot);
            const float tridentTicks = charging ? RangedUseTicks(in.partial) : -1.0f;
            const glm::mat4 grip = entity::bedrock::FirstPersonTridentTransform(
                tridentTicks, swing, equip, !rightArm, in.slimArm, in.spinAttack, in.breathingBob,
                in.lifeSeconds);
            if (DrawBedrockHeld(item, m * grip * S(s.scale), in.light, false))
                return;
        }
        if (spear) {
            const bool usingSpear =
                activeHand && item.name == usedItemName && (!mainHand || mainSlot == usedItemSlot);
            const auto motion =
                entity::bedrock::SampleSpear(*spear, swing, usingSpear ? RangedUseTicks(in.partial) : -1.0f);
            const float recoil = usingSpear ? (mainHand ? in.spearRecoil : in.offhandSpearRecoil) : 0.0f;
            const glm::mat4 grip = entity::bedrock::FirstPersonSpearTransform(
                motion, equip, !rightArm, in.slimArm, recoil, in.breathingBob);
            if (DrawBedrockHeld(item, m * grip * S(s.scale), in.light, false))
                return;
            m = m * entity::bedrock::SpearItemTransform(motion, equip, !rightArm, recoil);
        } else if (useAnim) {
            m = applyArm(m);
            const float t = bedrockCrossbow ? crossbowUseTicks : static_cast<float>(usedTicks) + in.partial;
            float f9;
            if (isBow) {
                m = m * T(side * -0.2785682f, 0.18344387f, 0.15731531f) * Rx(-13.935f) * Ry(side * 35.3f) *
                    Rz(side * -9.785f);
                f9 = t / 20.0f;
                f9 = (f9 * f9 + f9 * 2.0f) / 3.0f;
            } else if (isTrident) {
                m = m * T(side * -0.5f, 0.7f, 0.1f) * Rx(-55.0f) * Ry(side * 35.3f) * Rz(side * -9.785f);
                f9 = t / 10.0f;
            } else if (isSpear) {
                f9 = t / 20.0f;
                m = m * SpearFirstPersonUse(item.name, t, rightArm);
            } else {
                m = m * T(side * -0.4785682f, -0.094387f, 0.05731531f) * Rx(-11.935f) * Ry(side * 65.3f) *
                    Rz(side * -9.785f);
                const int duration =
                    bedrockCrossbow ? entity::bedrock::CrossbowChargeTicks(item.crossbow.quickCharge) : 25;
                f9 = t / static_cast<float>(duration);
            }
            f9 = std::min(f9, 1.0f);
            if (!isSpear) {
                if (f9 > 0.1f) {
                    const float shake = std::sin((t - 0.1f) * 1.3f) * (f9 - 0.1f);
                    m = m * T(0.0f, shake * 0.004f, 0.0f);
                }
                m = m * T(0.0f, 0.0f, isTrident ? f9 * 0.2f : f9 * 0.04f) *
                    glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, 1.0f + f9 * 0.2f)) * Ry(side * -45.0f);
            }
        }
        const float jab = isSpear ? spearJabSwing.Progress(in.partial) : 0.0f;
        const bool spearJab = isSpear && jab > 0.0f && !useAnim;
        if (spearJab)
            swing = 0.0f;
        const float sq = std::sqrt(swing);
        const bool consumable = !spear && !useAnim && ui::IsFood(item.name);
        const bool nativeConsume = consumable && in.bedrockAnimations && !in.javaEdition &&
                                   !anim::ClassicFirstPerson(in.bedrockAnimations);
        const bool consuming = nativeConsume && activeHand && consumeTicks >= 0 &&
                               usedItemName == item.name && (useOffhandAnim || mainSlot == usedItemSlot);
        if (!spear && !useAnim) {
            if (consuming) {
                const float duration = static_cast<float>(blockuse::VanillaUseTicks(item.name, true));
                m = m * entity::bedrock::FirstPersonConsumeTransform(ConsumeTicks(in.partial), duration,
                                                                     equip, in.aspect, !rightArm);
            } else if (!nativeConsume && eatTicks > 0 && activeHand && consumable) {
                const float remaining = 32.0f - (static_cast<float>(eatTicks) + in.partial) + 1.0f;
                const float f0 = remaining / 32.0f;
                if (f0 < 0.8f)
                    m = m * T(0.0f, std::fabs(std::cos(remaining / 4.0f * kPi) * 0.1f), 0.0f);
                const float f3 = 1.0f - std::pow(f0, 27.0f);
                m = m * T(side * f3 * 0.6f, f3 * -0.5f, 0.0f) * Ry(side * f3 * 90.0f) * Rx(f3 * 10.0f) *
                    Rz(side * f3 * 30.0f);
                m = m * T(side * 0.56f, -0.52f + equip * -0.6f, -0.72f);
            } else if (!anim::ClassicFirstPerson(in.bedrockAnimations)) {
                m = m * entity::bedrock::ItemTransform(swing, equip, !rightArm);
                if (nativeConsume && !rightArm)
                    m = m * kMirrorX;
            } else {
                m = m * T(side * (-0.4f * std::sin(sq * kPi)), 0.2f * std::sin(sq * kPi * 2.0f),
                          -0.2f * std::sin(swing * kPi));
                m = m * T(side * 0.56f, -0.52f + equip * -0.6f, -0.72f);
                const float f = std::sin(swing * swing * kPi);
                m = m * Ry(side * (45.0f + f * -20.0f));
                const float f1 = std::sin(sq * kPi);
                m = m * Rz(side * f1 * -20.0f);
                m = m * Rx(f1 * -80.0f);
                m = m * Ry(side * -45.0f);
            }
        }
        if (spearJab)
            m = m * SpearFirstPersonAttack(jab, rightArm);
        // The shield (like every Java special item) takes the generic item path below: no Bedrock
        // attachable, and the in-use model (shield_blocking) while it is raised.
        const itemdisplay::Context context =
            ShieldRaised(item, rightArm, s) ? itemdisplay::Context::HandUse : itemdisplay::Context::Hand;
        if (item.name == "minecraft:trident" && s.attachables &&
            DrawGeometryItem(item, m, !rightArm, true, nativePose, in.light))
            return;
        ui::HudItem pulled;
        if (useAnim && (isBow || (isCrossbow && !bedrockCrossbow))) {
            const float pull = (static_cast<float>(usedTicks) + in.partial) / (isBow ? 20.0f : 25.0f);
            const int frame = isBow ? (pull >= 0.9f    ? 2
                                       : pull >= 0.65f ? 1
                                                       : 0)
                                    : (pull >= 1.0f    ? 2
                                       : pull >= 0.58f ? 1
                                                       : 0);
            pulled = item;
            pulled.name = std::string(isBow ? "minecraft:bow_pulling_" : "minecraft:crossbow_pulling_") +
                          std::to_string(frame);
        }
        const int frame = bedrockCrossbow ? entity::bedrock::CrossbowFrame(item.crossbow, crossbowUseTicks) : -1;
        const Model& model = ItemModel(pulled.name.empty() ? item : pulled, context, frame);
        if (!model.valid)
            return;
        const itemdisplay::Entry& display = itemdisplay::Lookup(item.name, item.aux, context);
        const bool leftHand = !rightArm && !nativeConsume;
        if (display.found) {
            // ItemTransform.apply for the first-person context, exactly: an item without one (NO_TRANSFORM)
            // is only recentred. The user's hand scale sits between the transform and the recentring.
            m = m * itemdisplay::Apply(display.FirstPerson(leftHand), leftHand) * S(s.scale) *
                T(-0.5f, -0.5f, -0.5f);
            if (display.hasLocal && !model.special)
                m = m * display.local;
        } else if (model.block) {
            m = m * Ry(leftHand ? -45.0f : 45.0f) * S(0.4f) * S(s.scale) * T(-0.5f, -0.5f, -0.5f);
        } else {
            m = m * T((leftHand ? -1.0f : 1.0f) * (1.13f / 16.0f), 3.2f / 16.0f, 1.13f / 16.0f) *
                (Ry(-90.0f) * Rz(25.0f)) * S(0.68f) * S(s.scale) * T(-0.5f, -0.5f, -0.5f);
        }
        DrawItemModel(model, m, in.light, item.enchanted);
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
                                        bool firstPerson, bool nativePose, const glm::vec3& light) {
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
        st.pose = nativePose ? attachable::ItemPose::Native : attachable::ItemPose::BindPose;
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
        r.armHeight = oMainHandHeight + (mainHandHeight - oMainHandHeight) * partial;
        r.offArmHeight = oOffHandHeight + (offHandHeight - oOffHandHeight) * partial;
        r.main = mainShown.Empty() ? std::string() : mainShown.name;
        r.off = offShown.Empty() ? std::string() : offShown.name;
        r.using_ = useHeld;
        r.blocking = blocking;
        r.swordBlocking = swordBlocking;
        r.usedTicks = static_cast<float>(usedTicks) + (useHeld ? partial : 0.0f);
        return r;
    }

    float HandRenderer::RangedUseTicks(float partial) const {
        return useHeld ? static_cast<float>(std::max(0, usedTicks - 1)) + partial : -1.0f;
    }

    float HandRenderer::ConsumeTicks(float partial) const {
        return consumeTicks >= 0 ? static_cast<float>(consumeTicks) + partial : -1.0f;
    }

    bool HandRenderer::WantsRig(bool bedrockAnimations, const HandSettings& settings) const {
        return !bedrockAnimations && renderer && settings.show && !firstTick && !scoping &&
               settings.bedrockRig && !modernJavaHands && !settings.leftHanded &&
               !anim::ClassicFirstPerson(bedrockAnimations) && mainShown.Empty();
    }

    bool HandRenderer::PlayerAttachable(attachable::ItemState& state,
                                        std::shared_ptr<attachable::Attachables::Instance>& instance,
                                        attachable::Frame& out) {
        if (state.identifier == "minecraft:shield")
            return false;
        attachables.Configure(uiAssets.VanillaRoot());
        if (state.using_) {
            if (state.identifier == "minecraft:bow") {
                const float pull = state.usedTicks / 20.0f;
                state.animationFrame = pull >= 0.9f ? 3 : pull >= 0.65f ? 2 : 1;
            } else if (state.identifier == "minecraft:crossbow") {
                const float charge = state.usedTicks / 25.0f;
                state.animationFrame = charge >= 1.0f ? 3 : charge >= 0.58f ? 2 : 1;
            }
        }
        out = attachables.Evaluate(state, instance);
        return out.valid && !out.parts.empty();
    }

    bool HandRenderer::ArmorAttachable(const std::string& identifier, std::string& geometry,
                                       std::string& texture, bool vanillaOnly) {
        attachables.Configure(uiAssets.VanillaRoot());
        return attachables.ArmorInfo(identifier, geometry, texture, vanillaOnly);
    }

    void HandRenderer::Render(const FrameIn& in, const HandSettings& s) {
        if (!renderer)
            return;
        for (uint32_t mesh : pendingMeshes)
            renderer->UiDestroyMesh(mesh);
        pendingMeshes.clear();
        if (uiAssets.Generation() != itemGeneration)
            UnloadLevelResources();
        if (!s.show || firstTick || scoping)
            return;

        const float yaw = Unwrap(in.yaw);
        const float xb = Lerp(in.partial, xBobO, xBob), yb = Lerp(in.partial, yBobO, yBob);
        FrameIn local = in;
        if (s.sway)
            local.viewEffect = in.viewEffect * Rx((in.pitch - xb) * 0.1f) * Ry((yaw - yb) * 0.1f);

        float swing = 0.0f, offhandSwing = 0.0f;
        if (showSwing) {
            if (in.bedrockAnimations && !anim::ClassicFirstPerson(in.bedrockAnimations)) {
                const SwingState state = BedrockSwing(in.partial);
                (state.offhand ? offhandSwing : swing) = state.progress;
            } else {
                swing = SwingProgress(in.partial);
                offhandSwing = offSwing.Progress(in.partial);
            }
        }
        glm::vec2 equip(1.0f - Lerp(in.partial, oMainHandHeight, mainHandHeight),
                        1.0f - Lerp(in.partial, oOffHandHeight, offHandHeight));
        const bool mainRight = !s.leftHanded;
        const bool classic = !modernJavaHands && anim::ClassicFirstPerson(local.bedrockAnimations);
        javaItems = local.javaEdition;
        const bool nativeBedrock = local.bedrockAnimations && !local.javaEdition && !classic;
        if (nativeBedrock)
            equip = entity::bedrock::FirstPersonSwapOffsets(equip, local.equippedOffhand, blocking);
        if (!in.mainRigRendered && nativeBedrock && mainShown.name == "minecraft:filled_map" &&
            offShown.Empty() && RenderMap(local, s, mainShown, mainRight, true, swing, equip.x))
            return;
        const auto item = [&](const ui::HudItem& held, bool right, float progress, float offset) {
            if (nativeBedrock && held.name == "minecraft:filled_map" &&
                RenderMap(local, s, held, right, false, progress, offset))
                return;
            if (classic && !ModernItem(held.name) && (local.javaEdition || !LegacySkull(held)))
                RenderClassicItem(local, s, held, right, progress, offset);
            else
                RenderItem(local, s, held, right, progress, offset);
        };
        if (!in.mainRigRendered) {
            if (mainShown.Empty())
                RenderArm(local, s, mainRight, swing, equip.x);
            else
                item(mainShown, mainRight, swing, equip.x);
        }
        const bool hideOffhandMap = nativeBedrock && offShown.name == "minecraft:filled_map" && useHeld &&
                                    !useOffhandAnim && mainShown.name == "minecraft:bow" &&
                                    usedItemName == mainShown.name && mainSlot == usedItemSlot;
        if ((modernJavaHands || s.showOffhand || bedrockOffhandParity) && !offShown.Empty() &&
            !hideOffhandMap)
            item(offShown, !mainRight, offhandSwing, equip.y);
    }
}
