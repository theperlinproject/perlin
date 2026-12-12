#include "client/systems/hand/ItemNames.hpp"
#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/hand/JumpTilt.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/hand/HandRenderer.hpp"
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

    void WalkBob::Tick(double moved, bool onGround, bool swimming, double movedY, bool sneaking) {
        bedrockDistO = bedrockDist;
        bedrockDist += entity::bedrock::WalkStep(static_cast<float>(moved), onGround, sneaking);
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
                                 const Model* cacheable, float whiteFlash) {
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
                                    bool bedrockAnimations) {
        currentItem = item.name;
        if (!renderer || item.Empty())
            return;
        const bool classic = anim::ClassicThirdPerson(bedrockAnimations) && !ModernItem(item.name);
        ui::HudItem renderedItem = item;
        if (item.name == "minecraft:crossbow" && bowUseTicks >= 0.0f &&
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
        const Model& model = ItemModel(renderedItem, context);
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
                              ends("_hoe") || n == "stick" || n == "blaze_rod" || n == "bone" ||
                              n == "mace" || n == "breeze_rod" || ends("_on_a_stick") || n == "fishing_rod";
        const itemdisplay::Entry& display = itemdisplay::Lookup(item.name, item.aux, context);
        const itemdisplay::Transform& third = display.ThirdPerson(left);
        if (item.name == "minecraft:trident") {
            const glm::mat4 base =
                arm * Rx(-90.0f) * Ry(180.0f) * T(side / 16.0f, 2.0f / 16.0f, -10.0f / 16.0f);
            worldPass = true;
            const bool drawn = DrawGeometryItem(item, base, left, false, light);
            worldPass = false;
            if (drawn)
                return;
        }
        if (display.found) {
            // ItemInHandLayer: translateToHand, rotate X -90 and Y 180, translate((left ? -1 : 1) / 16, 0.125,
            // -0.625), then the item's third-person ItemTransform (NO_TRANSFORM is just the -0.5 recentring).
            glm::mat4 held = arm * Rx(-90.0f) * Ry(180.0f) * T(side / 16.0f, 2.0f / 16.0f, -10.0f / 16.0f);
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
        BuildArms(in.slimArm);
        EnsureSkin(in);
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
        const ArmModel& arm = (in.slimArm ? armSlim : armClassic)[rightArm ? 0 : 1];
        DrawModel(arm.base, skinTexture, m, in.light, 0.1f, false, in.hurt);
        if (rightArm ? in.rightSleeve : in.leftSleeve) {
            EnsureSleeves3d(in);
            const std::vector<Quad>& voxels = sleeve3d[rightArm ? 0 : 1];
            if (sleeve3dValid && !voxels.empty())
                DrawModel(voxels, skinTexture, m, in.light, 0.1f, false, in.hurt);
            else
                DrawModel(arm.sleeve, skinTexture, m, in.light, 0.1f, false, in.hurt);
        }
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
        if (modernJavaHands)
            return mainHand != useOffhandAnim;
        return mainHand || mainShown.name != "minecraft:shield";
    }

    void HandRenderer::RenderItem(const FrameIn& in, const HandSettings& s, const ui::HudItem& item,
                                  bool rightArm, float swing, float equip) {
        currentItem = item.name;
        const float side = rightArm ? 1.0f : -1.0f;
        glm::mat4 m = in.viewEffect;
        m = m * Custom(s.itemX, s.itemY, s.itemZ, s.itemRotX, s.itemRotY, s.itemRotZ, s.itemScale, side);
        const bool isMain = (&item == &mainShown) != useOffhandAnim;
        const bool isBow = item.name == "minecraft:bow", isTrident = item.name == "minecraft:trident",
                   isCrossbow = item.name == "minecraft:crossbow";
        const bool useAnim = isMain && useHeld && !blocking && (isBow || isTrident || isCrossbow);
        const auto applyArm = [&](glm::mat4 b) {
            return b * T(side * 0.56f, -0.52f + equip * -0.6f, -0.72f);
        };
        if (useAnim) {
            m = applyArm(m);
            const float t = static_cast<float>(usedTicks) + in.partial;
            float f9;
            if (isBow) {
                m = m * T(side * -0.2785682f, 0.18344387f, 0.15731531f) * Rx(-13.935f) * Ry(side * 35.3f) *
                    Rz(side * -9.785f);
                f9 = t / 20.0f;
                f9 = (f9 * f9 + f9 * 2.0f) / 3.0f;
            } else if (isTrident) {
                m = m * T(side * -0.5f, 0.7f, 0.1f) * Rx(-55.0f) * Ry(side * 35.3f) * Rz(side * -9.785f);
                f9 = t / 10.0f;
            } else {
                m = m * T(side * -0.4785682f, -0.094387f, 0.05731531f) * Rx(-11.935f) * Ry(side * 65.3f) *
                    Rz(side * -9.785f);
                f9 = t / 25.0f;
            }
            f9 = std::min(f9, 1.0f);
            if (f9 > 0.1f) {
                const float shake = std::sin((t - 0.1f) * 1.3f) * (f9 - 0.1f);
                m = m * T(0.0f, shake * 0.004f, 0.0f);
            }
            m = m * T(0.0f, 0.0f, isTrident ? f9 * 0.2f : f9 * 0.04f) *
                glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, 1.0f + f9 * 0.2f)) * Ry(side * -45.0f);
        }
        const float sq = std::sqrt(swing);
        if (!useAnim) {
            if (eatTicks > 0 && isMain && ui::IsFood(item.name)) {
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
        // The shield (like every Java special item) takes the generic item path below: no Bedrock
        // attachable, and the in-use model (shield_blocking) while it is raised.
        const itemdisplay::Context context =
            ShieldRaised(item, rightArm, s) ? itemdisplay::Context::HandUse : itemdisplay::Context::Hand;
        if (item.name == "minecraft:trident" && s.attachables &&
            DrawGeometryItem(item, m, !rightArm, true, in.light))
            return;
        ui::HudItem pulled;
        if (useAnim && (isBow || isCrossbow)) {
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
        const Model& model = ItemModel(pulled.name.empty() ? item : pulled, context);
        if (!model.valid)
            return;
        const itemdisplay::Entry& display = itemdisplay::Lookup(item.name, item.aux, context);
        if (display.found) {
            // ItemTransform.apply for the first-person context, exactly: an item without one (NO_TRANSFORM)
            // is only recentred. The user's hand scale sits between the transform and the recentring.
            const bool leftHand = !rightArm;
            m = m * itemdisplay::Apply(display.FirstPerson(leftHand), leftHand) * S(s.scale) *
                T(-0.5f, -0.5f, -0.5f);
            if (display.hasLocal && !model.special)
                m = m * display.local;
        } else if (model.block) {
            m = m * Ry(rightArm ? 45.0f : -45.0f) * S(0.4f) * S(s.scale) * T(-0.5f, -0.5f, -0.5f);
        } else {
            m = m * T(side * (1.13f / 16.0f), 3.2f / 16.0f, 1.13f / 16.0f) * (Ry(-90.0f) * Rz(25.0f)) *
                S(0.68f) * S(s.scale) * T(-0.5f, -0.5f, -0.5f);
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
                                        bool firstPerson, const glm::vec3& light) {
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
        st.bindPose = true;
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
        r.usedTicks = static_cast<float>(usedTicks) + (useHeld ? partial : 0.0f);
        return r;
    }

    bool HandRenderer::WantsRig(bool bedrockAnimations, const HandSettings& settings) const {
        return renderer && settings.show && !firstTick && !scoping && settings.bedrockRig &&
               !modernJavaHands && !settings.leftHanded && !anim::ClassicFirstPerson(bedrockAnimations) &&
               mainShown.Empty();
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
                                       std::string& texture) {
        attachables.Configure(uiAssets.VanillaRoot());
        return attachables.ArmorInfo(identifier, geometry, texture);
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

        const float swing = showSwing ? SwingProgress(in.partial) : 0.0f;
        const float mainEquip = 1.0f - Lerp(in.partial, oMainHandHeight, mainHandHeight);
        const float offEquip = 1.0f - Lerp(in.partial, oOffHandHeight, offHandHeight);
        const bool mainRight = !s.leftHanded;
        const bool classic = !modernJavaHands && anim::ClassicFirstPerson(local.bedrockAnimations);
        javaItems = local.javaEdition;
        const auto item = [&](const ui::HudItem& held, bool right, float progress, float equip) {
            if (classic && !ModernItem(held.name) && (local.javaEdition || !LegacySkull(held)))
                RenderClassicItem(local, s, held, right, progress, equip);
            else
                RenderItem(local, s, held, right, progress, equip);
        };
        if (!in.mainRigRendered) {
            if (mainShown.Empty())
                RenderArm(local, s, mainRight, swing, mainEquip);
            else
                item(mainShown, mainRight, swing, mainEquip);
        }
        if ((modernJavaHands || s.showOffhand || OffhandExperiment()) && !offShown.Empty())
            item(offShown, !mainRight, showSwing ? offSwing.Progress(in.partial) : 0.0f, offEquip);
    }
}
