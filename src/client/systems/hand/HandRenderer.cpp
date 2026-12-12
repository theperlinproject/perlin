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
            t.rotation = thirdPerson ? glm::vec3(180.f,-45.f,0.f) : glm::vec3(0.f,-180.f,0.f);
            t.translation = thirdPerson ? glm::vec3(0.f,1.f,-2.5f) : glm::vec3(0.f);
            t.scale = glm::vec3(thirdPerson ? .25f : .55f);
            return t;
        }

        float Lerp(float t, float a, float b) {
            return a + (b - a) * t;
        }

        std::string ShortName(const std::string& name) {
            return name.starts_with("minecraft:") ? name.substr(10) : name;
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

        bool SameItem(const ui::HudItem& a, const ui::HudItem& b) {
            if (a.Empty() || b.Empty())
                return a.Empty() && b.Empty();
            return a.name == b.name && (a.maxDamage > 0 || a.aux == b.aux);
        }

        uint32_t PackColor(const glm::vec3& c) {
            auto q = [](float x) { return static_cast<uint32_t>(std::clamp(x, 0.0f, 1.0f) * 255.0f + 0.5f); };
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

    HandRenderer::HandRenderer()
        : uiAssets(ui::UiAssets::Instance()), attachables([this](const std::string& path, Texture& texture) {
            return uiAssets.Image(path, texture);
        }) {}

    void HandRenderer::Initialize(RenderContext& r) {
        renderer = &r;
    }

    void HandRenderer::ClearItems() {
        if (renderer)
            for (auto& [key, model] : items) {
                if (model.texture)
                    renderer->UiDestroyTexture(model.texture);
                for (const Model& part : model.parts)
                    if (part.texture)
                        renderer->UiDestroyTexture(part.texture);
            }
        items.clear();
        ClearMeshCache();
        if (renderer)
            for (const auto& [path, id] : attachableTextures)
                if (id)
                    renderer->UiDestroyTexture(id);
        attachableTextures.clear();
        attachables.Clear();
    }

    void HandRenderer::UnloadLevelResources() {
        ClearItems();
        if (renderer) {
            if (skinFallback && skinTexture) renderer->UiDestroyTexture(skinTexture);
            if (glintTexture) renderer->UiDestroyTexture(glintTexture);
            if (scopeTexture) renderer->UiDestroyTexture(scopeTexture);
        }
        if (skinFallback) skinTexture = 0;
        glintTexture = scopeTexture = 0;
        sleeve3dSerial = ~0ull;
        sleeve3dValid = false;
        itemGeneration = uiAssets.Generation();
    }

    void HandRenderer::Shutdown() {
        if (renderer) {
            for (uint32_t mesh : pendingMeshes)
                renderer->UiDestroyMesh(mesh);
            pendingMeshes.clear();
            ClearItems();
            if (skinTexture)
                renderer->UiDestroyTexture(skinTexture);
            if (glintTexture)
                renderer->UiDestroyTexture(glintTexture);
            if (scopeTexture)
                renderer->UiDestroyTexture(scopeTexture);
        }
        scopeTexture = 0;
        skinTexture = 0;
        glintTexture = 0;
        renderer = nullptr;
    }

    float HandRenderer::Unwrap(float yaw) {
        if (!haveYaw) {
            haveYaw = true;
            yawUnwrapped = yaw;
        } else {
            float d = std::fmod(yaw - lastYawRaw, 360.0f);
            if (d > 180.0f)
                d -= 360.0f;
            if (d < -180.0f)
                d += 360.0f;
            yawUnwrapped += d;
        }
        lastYawRaw = yaw;
        return yawUnwrapped;
    }

    void HandRenderer::Swing(const HandSettings&) {
        armSwing.Start();
    }

    void HandRenderer::Attack(const HandSettings& s, bool resetsCooldown) {
        Swing(s);
        if (resetsCooldown)
            attackStrengthTicker = 0;
    }

    float HandRenderer::SwingProgress(float partial) const {
        return forcedSwing >= 0.0f ? forcedSwing : armSwing.Progress(partial);
    }

    float HandRenderer::SwingDuration() const {
        return static_cast<float>(armSwing.duration) / 20.0f;
    }

    bool HandRenderer::ModernItem(const std::string& full) {
        const std::string n = ShortName(full);
        return n == "shield" || n == "trident" || n == "crossbow" || n == "spyglass" || n == "goat_horn" ||
               n == "brush";
    }

    void HandRenderer::Tick(const TickIn& in, const HandSettings& s) {
        const int swingTicks = s.swingSpeed == 1.0f ? in.swingTicks
                                                    : static_cast<int>(std::lround(static_cast<float>(in.swingTicks) /
                                                                                   std::max(0.1f, s.swingSpeed)));
        armSwing.Tick(swingTicks);
        offSwing.Tick(swingTicks);
        showSwing = s.swing;
        attackStrengthTicker++;

        if (!in.eating)
            eatLatched = false;
        if (in.eating && !eatLatched) {
            if (++eatTicks > 32) {
                eatTicks = 0;
                eatLatched = true;
            }
        } else {
            eatTicks = 0;
        }
        {
            const auto is = [](const ui::HudItem& i, const char* n) { return i.name == n; };
            const ui::HudItem& user = in.useOff ? in.off : in.main;
            const bool sameUse = useOffhandAnim == in.useOff && usedItemName == user.name && usedItemSlot == (in.useOff ? 45 : in.slot);
            useOffhandAnim = in.useOff;
            modernJavaHands = in.java1122;
            usedItemName = user.name;
            usedItemSlot = in.useOff ? 45 : in.slot;
            const bool drawable = is(user, "minecraft:bow") || is(user, "minecraft:crossbow") ||
                                  is(user, "minecraft:trident");
            const bool shield = is(in.main, "minecraft:shield") || is(in.off, "minecraft:shield");
            useHeld = in.useHeld && drawable;
            swordBlocking = in.useHeld && !in.useOff && in.javaEdition && !in.java1122 &&
                            in.main.name.ends_with("_sword");
            usedTicks = useHeld ? (sameUse ? usedTicks + 1 : 1) : 0;
            blocking = OffhandExperiment()
                           ? shield && (in.sneaking || (in.useHeld && is(user, "minecraft:shield")))
                           : shield && (in.sneaking || (in.useHeld && (is(in.main, "minecraft:shield") || !drawable)));
            if (in.java1122)
                blocking = in.useHeld && is(user, "minecraft:shield");
            scoping = in.useHeld && is(user, "minecraft:spyglass");
            oScopeScale = scopeScale;
            scopeScale = scoping ? scopeScale + (1.125f - scopeScale) * 0.5f : 0.5f;
            if (!scoping)
                oScopeScale = 0.5f;
        }

        const float yaw = Unwrap(in.yaw);
        if (firstTick) {
            xBob = xBobO = in.pitch;
            yBob = yBobO = yaw;
        }
        xBobO = xBob;
        yBobO = yBob;
        xBob += (in.pitch - xBob) * 0.5f;
        yBob += (yaw - yBob) * 0.5f;

        oMainHandHeight = mainHandHeight;
        oOffHandHeight = offHandHeight;
        if (firstTick) {
            mainShown = in.main;
            offShown = in.off;
            mainSlot = in.slot;
            mainHandHeight = oMainHandHeight = 1.0f;
            offHandHeight = oOffHandHeight = 1.0f;
            firstTick = false;
        }
        if (!s.equipAnimation) {
            mainShown = in.main;
            offShown = in.off;
            mainSlot = in.slot;
            mainHandHeight = 1.0f;
            offHandHeight = 1.0f;
        } else {
            hand::TickEquip(mainShown, mainSlot, mainHandHeight, in.main, in.slot,
                            SameItem(mainShown, in.main));
            int offSlot = 0;
            hand::TickEquip(offShown, offSlot, offHandHeight, in.off, 0, SameItem(offShown, in.off));
        }
    }

    namespace {
        template <typename Q>
        void AddBox(std::vector<Q>& out, glm::vec3 mn, glm::vec3 mx, float u0, float v0, float w, float h,
                    float d, float texW, float texH) {
            auto uv = [&](float u, float v) { return glm::vec2(u / texW, v / texH); };
            auto push = [&](glm::vec3 a, glm::vec2 ta, glm::vec3 b, glm::vec2 tb, glm::vec3 c, glm::vec2 tc,
                            glm::vec3 e, glm::vec2 te, glm::vec3 n) {
                Q q;
                q.p[0] = a;
                q.p[1] = b;
                q.p[2] = c;
                q.p[3] = e;
                q.uv[0] = ta;
                q.uv[1] = tb;
                q.uv[2] = tc;
                q.uv[3] = te;
                q.n = n;
                out.push_back(q);
            };
            const float x0 = mn.x, x1 = mx.x, y0 = mn.y, y1 = mx.y, z0 = mn.z, z1 = mx.z;
            {
                const float U0 = u0 + d, U1 = u0 + d + w, V0 = v0 + d, V1 = v0 + d + h;
                push({x0, y0, z0}, uv(U0, V0), {x1, y0, z0}, uv(U1, V0), {x1, y1, z0}, uv(U1, V1),
                     {x0, y1, z0}, uv(U0, V1), {0, 0, -1});
            }
            {
                const float U0 = u0 + d + w + d, U1 = u0 + d + w + d + w, V0 = v0 + d, V1 = v0 + d + h;
                push({x1, y0, z1}, uv(U0, V0), {x0, y0, z1}, uv(U1, V0), {x0, y1, z1}, uv(U1, V1),
                     {x1, y1, z1}, uv(U0, V1), {0, 0, 1});
            }
            {
                const float U0 = u0, U1 = u0 + d, V0 = v0 + d, V1 = v0 + d + h;
                push({x0, y0, z1}, uv(U0, V0), {x0, y0, z0}, uv(U1, V0), {x0, y1, z0}, uv(U1, V1),
                     {x0, y1, z1}, uv(U0, V1), {-1, 0, 0});
            }
            {
                const float U0 = u0 + d + w, U1 = u0 + d + w + d, V0 = v0 + d, V1 = v0 + d + h;
                push({x1, y0, z0}, uv(U0, V0), {x1, y0, z1}, uv(U1, V0), {x1, y1, z1}, uv(U1, V1),
                     {x1, y1, z0}, uv(U0, V1), {1, 0, 0});
            }
            {
                const float U0 = u0 + d, U1 = u0 + d + w, V0 = v0, V1 = v0 + d;
                push({x0, y0, z1}, uv(U0, V0), {x1, y0, z1}, uv(U1, V0), {x1, y0, z0}, uv(U1, V1),
                     {x0, y0, z0}, uv(U0, V1), {0, -1, 0});
            }
            {
                const float U0 = u0 + d + w, U1 = u0 + d + w + w, V0 = v0, V1 = v0 + d;
                push({x0, y1, z0}, uv(U0, V0), {x1, y1, z0}, uv(U1, V0), {x1, y1, z1}, uv(U1, V1),
                     {x0, y1, z1}, uv(U0, V1), {0, 1, 0});
            }
        }
    }

    void HandRenderer::BuildArms(bool slim) {
        if (armsBuilt && (slim ? !armSlim[0].base.empty() : !armClassic[0].base.empty()))
            return;
        armsBuilt = true;
        for (int side = 0; side < 2; side++) {
            const bool right = side == 0;
            ArmModel& m = slim ? armSlim[side] : armClassic[side];
            m.base.clear();
            m.sleeve.clear();
            const float w = slim ? 3.0f : 4.0f;
            const float minX = right ? (slim ? -2.0f : -3.0f) : -1.0f;
            const glm::vec3 mn(minX, -2.0f, -2.0f), mx(minX + w, 10.0f, 2.0f);
            const float u0 = right ? 40.0f : 32.0f, v0 = right ? 16.0f : 48.0f;
            const float su = right ? 40.0f : 48.0f, sv = right ? 32.0f : 48.0f;
            AddBox(m.base, mn, mx, u0, v0, w, 12.0f, 4.0f, 64.0f, 64.0f);
            const float g = 0.25f;
            AddBox(m.sleeve, mn - glm::vec3(g), mx + glm::vec3(g), su, sv, w, 12.0f, 4.0f, 64.0f, 64.0f);
        }
    }

    void HandRenderer::EnsureSkin(const FrameIn& in) {
        if (!renderer || (skinTexture && skinSerialUploaded == in.skinSerial && uploadedSlim == in.slimArm))
            return;
        if (skinTexture)
            renderer->UiDestroyTexture(skinTexture);
        skinTexture = 0;
        skinSerialUploaded = in.skinSerial;
        uploadedSlim = in.slimArm;

        const LoadedSkin* skin = in.skin;
        bool usable = skin && skin->hasSkin() && skin->skinWidth >= 64 && skin->skinHeight >= 64 &&
            skin->skinWidth <= 128 && skin->skinHeight <= 128 &&
            skin->skinRgba.size() == static_cast<size_t>(skin->skinWidth) * skin->skinHeight * 4;
        if (usable) {
            size_t opaque = 0;
            for (size_t i = 3; i < skin->skinRgba.size(); i += 4)
                opaque += skin->skinRgba[i] > 16 ? 1 : 0;
            usable = opaque > 64;
        }
        if (usable) {
            skinTexture =
                renderer->UiCreateTexture(skin->skinWidth, skin->skinHeight, skin->skinRgba.data(), false);
            if (skinTexture) {
                skinFallback = false;
                return;
            }
        }
        {
            Texture tex;
            if (uiAssets.Image(
                    in.slimArm ? "textures/entity/alex.png" : "textures/entity/steve.png", tex) &&
                tex.width >= 64 && tex.height >= 64) {
                skinTexture = renderer->UiCreateTexture(tex.width, tex.height, tex.pixels.data(), false);
                skinFallback = true;
                if (skinTexture) return;
            }
        }
        std::vector<uint8_t> px(64 * 64 * 4);
        auto fill = [&](int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    uint8_t* p = &px[(static_cast<size_t>(y) * 64 + x) * 4];
                    p[0] = r;
                    p[1] = g;
                    p[2] = b;
                    p[3] = a;
                }
        };
        fill(0, 0, 64, 64, 0xb2, 0x84, 0x65, 255);
        fill(40, 16, 56, 24, 0x00, 0xa8, 0xa8, 255);
        fill(32, 48, 48, 56, 0x00, 0xa8, 0xa8, 255);
        fill(40, 32, 56, 48, 0, 0, 0, 0);
        fill(48, 48, 64, 64, 0, 0, 0, 0);
        skinTexture = renderer->UiCreateTexture(64, 64, px.data(), false);
        skinFallback = true;
    }

    bool HandRenderer::BuildSpecialModel(const ui::HudItem& item, const itemdisplay::Entry& display,
                                         ui::UiAssets& assets, Model& out) {
        std::vector<ui::special::Part> parts;
        if (!renderer || !ui::special::Build(display, item.name, parts))
            return false;
        Model model;
        for (ui::special::Part& part : parts) {
            Texture tex;
            if (!assets.ModelTexture(part.texture, tex) || tex.pixels.empty())
                continue;
            Model piece;
            piece.texture = renderer->UiCreateTexture(tex.width, tex.height, tex.pixels.data(), false);
            if (!piece.texture)
                continue;
            piece.quads = std::move(part.quads);
            piece.tint = part.tint;
            piece.block = piece.valid = piece.special = true;
            if (!model.valid)
                model = std::move(piece);
            else
                model.parts.push_back(std::move(piece));
        }
        if (!model.valid)
            return false;
        out = std::move(model);
        return true;
    }

    glm::mat4 HandRenderer::DisplayPose(const Model& model, const itemdisplay::Entry& display,
                                        const itemdisplay::Transform& t, bool leftHand) {
        // Special models already carry the item definition's transformation in their quads.
        return model.special ? itemdisplay::Pose(t, leftHand) : itemdisplay::ModelPose(display, t, leftHand);
    }

    void HandRenderer::DrawItemModel(const Model& model, const glm::mat4& m, const glm::vec3& light, bool glint, float whiteFlash) {
        DrawModel(model.quads, model.texture, m, light * model.tint, 0.1f, glint, 0.0f, &model, whiteFlash);
        for (const Model& part : model.parts)
            DrawModel(part.quads, part.texture, m, light * part.tint, 0.1f, glint, 0.0f, &part, whiteFlash);
    }

    const HandRenderer::Model& HandRenderer::ItemModel(const ui::HudItem& item, itemdisplay::Context context) {
        auto& assets = ui::UiAssets::Instance();
        if (assets.Generation() != itemGeneration) {
            UnloadLevelResources();
        }
        // Java picks a different model per display context for some items (the trident and spyglass are
        // flat on the ground, the raised shield is shield_blocking), so the context is part of the key.
        std::string key = item.Key();
        // Java 1.8.9 draws a bed item as its flat sprite (items/bed.png), not a 3D bed.
        const bool flatBed = javaItems && item.name.ends_with("bed");
        if (flatBed)
            key += "|j";
        if (context != itemdisplay::Context::Hand) {
            key += '|';
            key += static_cast<char>('0' + static_cast<int>(context));
        }
        auto it = items.find(key);
        if (it != items.end())
            return it->second;
        const itemdisplay::Entry& display = itemdisplay::Lookup(item.name, item.aux, context);
        Model model;
        if (context == itemdisplay::Context::Hand && item.name == "minecraft:spyglass" &&
            BuildSpyglassModel(model))
            return items.emplace(key, std::move(model)).first->second;
        if (!flatBed && display.found && display.kind == itemdisplay::Entry::Kind::Special &&
            BuildSpecialModel(item, display, assets, model))
            return items.emplace(key, std::move(model)).first->second;
        // Use the actual Java inventory mesh for block items. The legacy
        // synthetic cube/post/stair meshes below remain a fallback for packs
        // and states with no Java model, but should not override a real mesh.
        // Flat items such as doors and signs skip the block mesh.
        const std::string_view itemId = item.name;
        const bool flatBedrock = itemId.starts_with("minecraft:") && ui::FlatBlockItemTexture(itemId.substr(10));
        const bool flatKind = flatBed || flatBedrock || (display.found && display.kind == itemdisplay::Entry::Kind::Flat);
        Texture itemAtlas;
        if (!flatKind && assets.ItemMesh(item.name, model.quads, itemAtlas)) {
            model.texture = renderer->UiCreateTexture(itemAtlas.width, itemAtlas.height,
                                                      itemAtlas.pixels.data(), false);
            if (model.texture) {
                model.valid = true;
                model.block = true;
                return items.emplace(key, std::move(model)).first->second;
            }
            model.quads.clear();
        }
        const ui::ItemSprite* sprite = assets.Item(item.Key());
        ui::ItemSprite baked;
        if (!sprite || sprite->generic || sprite->fromBlock) {
            // ItemIcon gives the flat Java-style sprite for flat-kind items (lantern, chain) even when the
            // Bedrock id only resolved to a block.
            Texture icon;
            if (assets.ItemIcon(item.Key(), icon) && icon.width > 0 && !icon.pixels.empty() &&
                (flatKind || !sprite || sprite->generic || !sprite->block)) {
                baked.ok = true;
                baked.w = icon.width;
                baked.h = icon.height;
                baked.rgba = std::move(icon.pixels);
                sprite = &baked;
            }
        }
        if (sprite && sprite->ok) {
            if (sprite->block && sprite->tile > 0) {
                const int t = sprite->tile;
                std::vector<uint8_t> atlas(static_cast<size_t>(t) * 3 * t * 4, 0);
                auto blit = [&](const std::vector<uint8_t>& face, int slot) {
                    for (int y = 0; y < t; y++)
                        std::copy_n(face.data() + static_cast<size_t>(y) * t * 4, static_cast<size_t>(t) * 4,
                                    atlas.data() +
                                        (static_cast<size_t>(y) * t * 3 + static_cast<size_t>(slot) * t) * 4);
                };
                blit(sprite->top, 0);
                blit(sprite->left, 1);
                blit(sprite->right, 2);
                model.texture = renderer->UiCreateTexture(t * 3, t, atlas.data(), false);
                model.block = true;
                const float e = 0.02f / static_cast<float>(t);
                auto rect = [&](int slot, float& a, float& b, float& c, float& d) {
                    a = (static_cast<float>(slot) + e) / 3.0f;
                    c = (static_cast<float>(slot) + 1.0f - e) / 3.0f;
                    b = e;
                    d = 1.0f - e;
                };
                int clearRows = 0;
                while (clearRows < t / 2) {
                    bool empty = true;
                    for (int x = 0; x < t && empty; x++)
                        empty = sprite->left[(static_cast<size_t>(clearRows) * t + x) * 4 + 3] == 0;
                    if (!empty)
                        break;
                    clearRows++;
                }
                const float top = 1.0f - static_cast<float>(clearRows) / static_cast<float>(t);
                struct Box {
                    glm::vec3 lo, hi;
                };
                std::vector<Box> boxes;
                const std::string& nm = item.name;
                auto has = [&](const char* k) { return nm.contains(k); };
                if (has("_stairs"))
                    boxes = {{{0, 0, 0}, {1, 0.5f, 1}}, {{0, 0.5f, 0.5f}, {1, 1, 1}}};
                else if (has("_slab") && !has("double"))
                    boxes = {{{0, 0, 0}, {1, 0.5f, 1}}};
                else if (has("_fence_gate"))
                    boxes = {{{0, 5.0f / 16, 7.0f / 16}, {2.0f / 16, 1, 9.0f / 16}},
                             {{14.0f / 16, 5.0f / 16, 7.0f / 16}, {1, 1, 9.0f / 16}},
                             {{6.0f / 16, 6.0f / 16, 7.0f / 16}, {10.0f / 16, 15.0f / 16, 9.0f / 16}}};
                else if (has("_fence") || has("_wall"))
                    boxes = {{{6.0f / 16, 0, 6.0f / 16},
                              {10.0f / 16, has("_wall") ? 14.0f / 16 : 1.0f, 10.0f / 16}}};
                else if (has("_trapdoor"))
                    boxes = {{{0, 0, 0}, {1, 3.0f / 16, 1}}};
                else if (has("carpet") || has("pressure_plate"))
                    boxes = {{{0, 0, 0}, {1, has("carpet") ? 1.0f / 16 : 1.0f / 16, 1}}};
                else if (has("daylight_detector"))
                    boxes = {{{0, 0, 0}, {1, 6.0f / 16, 1}}};
                else if (has("_bed") && false)
                    boxes = {};
                else
                    boxes = {{{0, 0, 0}, {1, top, 1}}};
                auto face = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n, int slot,
                                const Box& bx) {
                    auto uvOf = [&](glm::vec3 p) -> glm::vec2 {
                        float fu, fv;
                        if (slot == 0) {
                            fu = p.x;
                            fv = p.z;
                        } else if (slot == 1) {
                            fu = (n.z > 0) ? p.x : (n.z < 0 ? 1.0f - p.x : p.x);
                            fv = 1.0f - p.y;
                        } else {
                            fu = (n.x > 0) ? 1.0f - p.z : p.z;
                            fv = 1.0f - p.y;
                        }
                        float u0, v0, u1, v1;
                        rect(slot, u0, v0, u1, v1);
                        return {u0 + (u1 - u0) * fu, v0 + (v1 - v0) * fv};
                    };
                    (void)bx;
                    Quad q;
                    q.p[0] = a;
                    q.p[1] = b;
                    q.p[2] = c;
                    q.p[3] = d;
                    q.uv[0] = uvOf(a);
                    q.uv[1] = uvOf(b);
                    q.uv[2] = uvOf(c);
                    q.uv[3] = uvOf(d);
                    q.n = n;
                    model.quads.push_back(q);
                };
                for (Box bx : boxes) {
                    const glm::vec3 l = bx.lo, h = bx.hi;
                    face({l.x, h.y, l.z}, {h.x, h.y, l.z}, {h.x, h.y, h.z}, {l.x, h.y, h.z}, {0, 1, 0}, 0,
                         bx);
                    face({l.x, l.y, h.z}, {h.x, l.y, h.z}, {h.x, l.y, l.z}, {l.x, l.y, l.z}, {0, -1, 0}, 1,
                         bx);
                    face({h.x, h.y, l.z}, {l.x, h.y, l.z}, {l.x, l.y, l.z}, {h.x, l.y, l.z}, {0, 0, -1}, 1,
                         bx);
                    face({l.x, h.y, h.z}, {h.x, h.y, h.z}, {h.x, l.y, h.z}, {l.x, l.y, h.z}, {0, 0, 1}, 1,
                         bx);
                    face({l.x, h.y, l.z}, {l.x, h.y, h.z}, {l.x, l.y, h.z}, {l.x, l.y, l.z}, {-1, 0, 0}, 2,
                         bx);
                    face({h.x, h.y, h.z}, {h.x, h.y, l.z}, {h.x, l.y, l.z}, {h.x, l.y, h.z}, {1, 0, 0}, 2,
                         bx);
                }
                model.valid = true;
            } else if (sprite->w > 0 && sprite->h > 0 && !sprite->rgba.empty()) {
                const int w = sprite->w, h = sprite->h;
                model.texture = renderer->UiCreateTexture(w, h, sprite->rgba.data(), false);
                const float sx = 16.0f / static_cast<float>(w), sy = 16.0f / static_cast<float>(h);
                auto alpha = [&](int x, int y) -> int {
                    if (x < 0 || y < 0 || x >= w || y >= h)
                        return 0;
                    const int a = sprite->rgba[(static_cast<size_t>(y) * w + x) * 4 + 3];
                    return a < 26 ? 0 : a;
                };
                const float zf = 7.5f / 16.0f, zb = 8.5f / 16.0f;
                auto P = [&](float px, float py, float z) {
                    return glm::vec3(px * sx / 16.0f, (16.0f - py * sy) / 16.0f, z);
                };
                Quad front;
                front.p[0] = P(0, 0, zb);
                front.p[1] = P(static_cast<float>(w), 0, zb);
                front.p[2] = P(static_cast<float>(w), static_cast<float>(h), zb);
                front.p[3] = P(0, static_cast<float>(h), zb);
                front.uv[0] = {0, 0};
                front.uv[1] = {1, 0};
                front.uv[2] = {1, 1};
                front.uv[3] = {0, 1};
                front.n = {0, 0, 1};
                model.quads.push_back(front);
                Quad back;
                back.p[0] = P(static_cast<float>(w), 0, zf);
                back.p[1] = P(0, 0, zf);
                back.p[2] = P(0, static_cast<float>(h), zf);
                back.p[3] = P(static_cast<float>(w), static_cast<float>(h), zf);
                back.uv[0] = {1, 0};
                back.uv[1] = {0, 0};
                back.uv[2] = {0, 1};
                back.uv[3] = {1, 1};
                back.n = {0, 0, -1};
                model.quads.push_back(back);
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) {
                        if (alpha(x, y) == 0)
                            continue;
                        const glm::vec2 c((static_cast<float>(x) + 0.5f) / static_cast<float>(w),
                                          (static_cast<float>(y) + 0.5f) / static_cast<float>(h));
                        const float fx = static_cast<float>(x), fy = static_cast<float>(y);
                        auto side = [&](glm::vec3 a, glm::vec3 b, glm::vec3 cc, glm::vec3 d, glm::vec3 n) {
                            Quad q;
                            q.p[0] = a;
                            q.p[1] = b;
                            q.p[2] = cc;
                            q.p[3] = d;
                            for (auto& t : q.uv)
                                t = c;
                            q.n = n;
                            model.quads.push_back(q);
                        };
                        if (alpha(x - 1, y) == 0)
                            side(P(fx, fy, zf), P(fx, fy, zb), P(fx, fy + 1, zb), P(fx, fy + 1, zf),
                                 {-1, 0, 0});
                        if (alpha(x + 1, y) == 0)
                            side(P(fx + 1, fy, zb), P(fx + 1, fy, zf), P(fx + 1, fy + 1, zf),
                                 P(fx + 1, fy + 1, zb), {1, 0, 0});
                        if (alpha(x, y - 1) == 0)
                            side(P(fx, fy, zb), P(fx + 1, fy, zb), P(fx + 1, fy, zf), P(fx, fy, zf),
                                 {0, 1, 0});
                        if (alpha(x, y + 1) == 0)
                            side(P(fx, fy + 1, zf), P(fx + 1, fy + 1, zf), P(fx + 1, fy + 1, zb),
                                 P(fx, fy + 1, zb), {0, -1, 0});
                    }
                model.valid = true;
            }
        }
        return items.emplace(key, std::move(model)).first->second;
    }

    bool HandRenderer::BuildSpyglassModel(Model& model) {
        std::string bytes;
        Texture tex;
        if (!resources::Read("spyglass_model.png", bytes) ||
            !LoadTextureMemory(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), tex))
            return false;
        model.texture = renderer->UiCreateTexture(tex.width, tex.height, tex.pixels.data(), false);
        if (!model.texture)
            return false;
        auto box = [&](glm::vec3 from, glm::vec3 to, bool down, glm::vec2 s0, float v0, float v1,
                       glm::vec2 up, glm::vec2 dn) {
            const glm::vec3 l = from / 16.0f, h = to / 16.0f;
            auto uv = [](float u, float v) { return glm::vec2(u / 16.0f, v / 16.0f); };
            auto face = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n, glm::vec2 lo,
                            glm::vec2 hi) {
                Quad q;
                q.p[0] = a;
                q.p[1] = b;
                q.p[2] = c;
                q.p[3] = d;
                q.uv[0] = uv(lo.x, lo.y);
                q.uv[1] = uv(hi.x, lo.y);
                q.uv[2] = uv(hi.x, hi.y);
                q.uv[3] = uv(lo.x, hi.y);
                q.n = n;
                model.quads.push_back(q);
            };
            const glm::vec2 sideLo(s0.x, v0), sideHi(s0.y, v1);
            face({l.x, h.y, l.z}, {h.x, h.y, l.z}, {h.x, h.y, h.z}, {l.x, h.y, h.z}, {0, 1, 0}, up,
                 up + glm::vec2(2, 2));
            if (down)
                face({l.x, l.y, h.z}, {h.x, l.y, h.z}, {h.x, l.y, l.z}, {l.x, l.y, l.z}, {0, -1, 0}, dn,
                     dn + glm::vec2(2, 2));
            face({h.x, h.y, l.z}, {l.x, h.y, l.z}, {l.x, l.y, l.z}, {h.x, l.y, l.z}, {0, 0, -1}, sideLo,
                 sideHi);
            face({l.x, h.y, h.z}, {h.x, h.y, h.z}, {h.x, l.y, h.z}, {l.x, l.y, h.z}, {0, 0, 1}, sideLo,
                 sideHi);
            face({l.x, h.y, l.z}, {l.x, h.y, h.z}, {l.x, l.y, h.z}, {l.x, l.y, l.z}, {-1, 0, 0}, sideLo,
                 sideHi);
            face({h.x, h.y, h.z}, {h.x, h.y, l.z}, {h.x, l.y, l.z}, {h.x, l.y, h.z}, {1, 0, 0}, sideLo,
                 sideHi);
        };
        box({7, 8.5f, 7}, {9, 13.5f, 9}, false, {0, 2}, 2, 7, {0, 0}, {0, 0});
        box({6.9f, 2.4f, 6.9f}, {9.1f, 8.6f, 9.1f}, true, {0, 2}, 7, 13, {0, 5}, {0, 13});
        model.block = true;
        model.valid = true;
        return true;
    }

    void HandRenderer::RenderScope(int width, int height, float partial) {
        if (!renderer || !scoping || width <= 0 || height <= 0)
            return;
        for (uint32_t mesh : scopeMeshes)
            renderer->UiDestroyMesh(mesh);
        scopeMeshes.clear();
        if (!scopeTexture) {
            std::string bytes;
            Texture tex;
            if (resources::Read("spyglass_scope.png", bytes) &&
                LoadTextureMemory(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), tex))
                scopeTexture = renderer->UiCreateTexture(tex.width, tex.height, tex.pixels.data(), false);
        }
        const float scale = oScopeScale + (scopeScale - oScopeScale) * partial;
        const float side = std::floor(static_cast<float>(std::min(width, height)) * scale);
        const float x0 = std::floor((static_cast<float>(width) - side) * 0.5f),
                    y0 = std::floor((static_cast<float>(height) - side) * 0.5f);
        const float x1 = x0 + side, y1 = y0 + side;
        const float W = static_cast<float>(width), H = static_cast<float>(height);
        std::vector<UiVertex> v;
        std::vector<uint32_t> idx;
        auto quad = [&](float ax, float ay, float bx, float by, uint32_t color, float u0, float v0, float u1,
                        float v1) {
            if (bx <= ax || by <= ay)
                return;
            const uint32_t base = static_cast<uint32_t>(v.size());
            v.push_back({ax, ay, 0, color, u0, v0});
            v.push_back({bx, ay, 0, color, u1, v0});
            v.push_back({bx, by, 0, color, u1, v1});
            v.push_back({ax, by, 0, color, u0, v1});
            for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                idx.push_back(base + i);
        };
        const uint32_t black = 0xff000000u, white = 0xffffffffu;
        const uint32_t mesh0 = [&] {
            quad(0, 0, W, std::max(0.0f, y0), black, 0, 0, 0, 0);
            quad(0, y1, W, H, black, 0, 0, 0, 0);
            quad(0, std::max(0.0f, y0), std::max(0.0f, x0), std::min(H, y1), black, 0, 0, 0, 0);
            quad(x1, std::max(0.0f, y0), W, std::min(H, y1), black, 0, 0, 0, 0);
            return renderer->UiCreateFrameMesh(v.data(), static_cast<uint32_t>(v.size()), idx.data(),
                                               static_cast<uint32_t>(idx.size()));
        }();
        if (mesh0) {
            scopeMeshes.push_back(mesh0);
            UiDraw d;
            d.mesh = mesh0;
            renderer->UiSubmit(UiLayer::Gui, d);
        }
        if (scopeTexture) {
            v.clear();
            idx.clear();
            quad(x0, y0, x1, y1, white, 0, 0, 1, 1);
            const uint32_t mesh1 = renderer->UiCreateFrameMesh(v.data(), static_cast<uint32_t>(v.size()),
                                                               idx.data(), static_cast<uint32_t>(idx.size()));
            if (mesh1) {
                scopeMeshes.push_back(mesh1);
                UiDraw d;
                d.mesh = mesh1;
                d.texture = scopeTexture;
                renderer->UiSubmit(UiLayer::Gui, d);
            }
        }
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
                uint64_t key = reinterpret_cast<uintptr_t>(quads.data()) * 0x9E3779B97F4A7C15ull ^ quads.size();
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
        if (uiAssets.Generation() != itemGeneration) UnloadLevelResources();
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
        const itemdisplay::Entry& groundDisplay = itemdisplay::Lookup(item.name, item.aux, itemdisplay::Context::Ground);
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
        const glm::mat4 m = T(static_cast<float>(feet.x), static_cast<float>(feet.y), static_cast<float>(feet.z)) *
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
                                      : (bowUseTicks >= 18.0f ? 2 : bowUseTicks >= 13.0f ? 1 : 0);
            renderedItem.name = "minecraft:bow_pulling_" + std::to_string(frame);
        }
        const itemdisplay::Context context = raised ? itemdisplay::Context::HandUse : itemdisplay::Context::Hand;
        const Model& model = ItemModel(renderedItem, context);
        if (!model.valid)
            return;
        if (javaEdition && LegacySkull(item) && model.special) {
            const glm::mat4 m = arm * (left ? kMirrorX : glm::mat4(1.0f)) *
                T(-0.0625f, 0.4375f, 0.0625f) * itemdisplay::Pose(LegacySkullTransform(true), false);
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
                c = c * T(0.0f, 0.1875f, 0.0f) * glm::scale(glm::mat4(1.0f), glm::vec3(0.625f, -0.625f, 0.625f)) *
                    Rx(-100.0f) * Ry(45.0f);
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
            m = m * T(-std::sin(sq * kPi) * 0.4f, std::sin(sq * kPi * 2.0f) * 0.2f, -std::sin(swing * kPi) * 0.2f);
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
                glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, 1.0f + pull * 0.2f)) * T(0.0f, -0.5f, 0.0f) *
                Ry(50.0f) * Rz(335.0f);
            shown.name = "minecraft:bow_pulling_" + std::to_string(ClassicBowFrame(static_cast<float>(usedTicks) - 1.0f));
        }
        if (RotatesAround(item.name))
            m = m * Ry(180.0f);
        const Model& model = ItemModel(shown.name == item.name ? item : shown);
        if (!model.valid)
            return;
        if (in.javaEdition && LegacySkull(item) && model.special)
            m = m * itemdisplay::Apply(LegacySkullTransform(false), false) * S(s.scale) * T(-.5f,-.5f,-.5f);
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
        const itemdisplay::Context context = ShieldRaised(item, rightArm, s) ? itemdisplay::Context::HandUse
                                                                              : itemdisplay::Context::Hand;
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
        if (id) attachableTextures[path] = id;
        return id;
    }

    bool HandRenderer::DrawGeometryItem(const ui::HudItem& item, const glm::mat4& base, bool leftHand,
                                        bool firstPerson, const glm::vec3& light) {
        currentItem = item.name;
        const itemdisplay::Entry& display = itemdisplay::Lookup(item.name, item.aux, itemdisplay::Context::Hand);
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
               !modernJavaHands && !settings.leftHanded && !anim::ClassicFirstPerson(bedrockAnimations) && mainShown.Empty();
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
        if (uiAssets.Generation() != itemGeneration) UnloadLevelResources();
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
