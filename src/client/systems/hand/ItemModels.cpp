#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/resources/TextureAnimation.hpp"
#include "client/systems/attachable/ModelArm.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/resources/PlayerHeadTextures.hpp"
#include "client/systems/resources/ItemVisualDefinition.hpp"
#include "client/systems/hand/SpearAnimation.hpp"

#include "client/systems/sprites/ItemDisplay.hpp"
#include "client/systems/sprites/SpecialItemModels.hpp"
#include "client/systems/sprites/UiImagePath.hpp"
#include "client/systems/resources/TextureLoader.hpp"

#include "client/systems/sprites/Glint.hpp"
#include "client/systems/sprites/UiAssets.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include "util/Resources.hpp"
#include "util/FileIo.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>

namespace perlin {
    using namespace hand;
    namespace {
        struct Box {
            glm::vec3 lo, hi;
        };

        // The shape of a block without a model of its own, empty for a cube.
        std::vector<Box> BlockBoxes(std::string_view name) {
            constexpr float px = 1.0f / 16;
            static const std::vector<std::pair<std::string_view, std::vector<Box>>> shapes{
                {"_stairs", {{{0, 0, 0}, {1, 0.5f, 1}}, {{0, 0.5f, 0.5f}, {1, 1, 1}}}},
                {"double", {}},
                {"_slab", {{{0, 0, 0}, {1, 0.5f, 1}}}},
                {"fence_gate",
                 {{{0, 5 * px, 7 * px}, {2 * px, 1, 9 * px}},
                  {{14 * px, 5 * px, 7 * px}, {1, 1, 9 * px}},
                  {{6 * px, 6 * px, 7 * px}, {10 * px, 15 * px, 9 * px}}}},
                {"_wall", {{{6 * px, 0, 6 * px}, {10 * px, 14 * px, 10 * px}}}},
                {"_fence", {{{6 * px, 0, 6 * px}, {10 * px, 1, 10 * px}}}},
                {"trapdoor", {{{0, 0, 0}, {1, 3 * px, 1}}}},
                {"carpet", {{{0, 0, 0}, {1, px, 1}}}},
                {"pressure_plate", {{{0, 0, 0}, {1, px, 1}}}},
                {"daylight_detector", {{{0, 0, 0}, {1, 6 * px, 1}}}},
            };
            for (const auto& [part, boxes] : shapes)
                if (name.contains(part))
                    return boxes;
            return {};
        }

        // The texture of an item that Bedrock draws with its own geometry.
        std::string BedrockTexture(const std::string& name) {
            static const std::unordered_map<std::string_view, std::string_view> renamed{
                {"wooden_spear", "wood_spear"}, {"golden_spear", "gold_spear"}};
            std::string_view id = name;
            if (id.starts_with("minecraft:"))
                id.remove_prefix(10);
            const auto it = renamed.find(id);
            return std::string(it != renamed.end() ? it->second : id);
        }

        bool SameItem(const ui::HudItem& a, const ui::HudItem& b) {
            if (a.Empty() || b.Empty())
                return a.Empty() && b.Empty();
            return a.name == b.name && (a.maxDamage > 0 || a.aux == b.aux) && a.mapId == b.mapId;
        }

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
            if (skinFallback && skinTexture)
                renderer->UiDestroyTexture(skinTexture);
            if (glintTexture)
                renderer->UiDestroyTexture(glintTexture);
            if (scopeTexture)
                renderer->UiDestroyTexture(scopeTexture);
            if (bedrockScopeTexture)
                renderer->UiDestroyTexture(bedrockScopeTexture);
        }
        if (skinFallback)
            skinTexture = 0;
        glintTexture = scopeTexture = bedrockScopeTexture = 0;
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
            if (bedrockScopeTexture)
                renderer->UiDestroyTexture(bedrockScopeTexture);
            if (fireTexture)
                renderer->UiDestroyTexture(fireTexture);
            if (fireMesh)
                renderer->UiDestroyMesh(fireMesh);
        }
        fireTexture = fireMesh = 0;
        scopeTexture = bedrockScopeTexture = 0;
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
        if (betaSwing)
            armSwing.StartBeta();
        else
            armSwing.Start();
        bedrockSwing.Start();
    }

    void HandRenderer::SpearJab(std::string_view itemName) {
        spearJabDuration = spear::Timing(itemName).swingTicks;
        spearJabSwing.Start();
    }

    float HandRenderer::SwingProgress(float partial) const {
        return armSwing.Progress(partial);
    }

    float HandRenderer::SwingDuration() const {
        return static_cast<float>(armSwing.duration) / 20.0f;
    }

    HandRenderer::SwingState HandRenderer::BedrockSwing(float partial) const {
        return {bedrockSwing.Progress(partial), static_cast<float>(bedrockSwingTicks) / 20.0f,
                bedrockSwing.offhand};
    }

    void HandRenderer::Tick(const TickIn& in, const HandSettings& s) {
        rules = in.rules;
        TickSwings(in, s);
        TickPoses(in, s);
        if ((in.useOff ? s.offPose : s.mainPose).kind != HandSettings::HeldPose::Kind::Default) {
            // The pose of the plugin takes the place of the usual one.
            TickIn idle = in;
            idle.usePressed = false;
            idle.useTicks = -1;
            TickUse(idle);
        } else {
            TickUse(in);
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

        TickHeldItems(in, s);
    }

    void HandRenderer::TickSwings(const TickIn& in, const HandSettings& s) {
        const auto scaleTicks = [&s](int ticks) {
            return s.swingSpeed == 1.0f ? ticks
                                        : static_cast<int>(std::lround(static_cast<float>(ticks) /
                                                                       std::max(0.1f, s.swingSpeed)));
        };
        betaSwing = in.betaAnimations;
        const int swingTicks =
            scaleTicks(betaSwing ? 8 : SwingTicks(6, in.hasteAmplifier, in.fatigueAmplifier));
        armSwing.Tick(swingTicks);
        spearJabSwing.Tick(spearJabDuration);
        offSwing.Tick(swingTicks);
        const ui::HudItem& swung = bedrockSwing.offhand ? in.off : in.main;
        bedrockSwingTicks = scaleTicks(ModifiedSwingTicks(rules->swingTicks(itemLook(swung.name, swung.aux)),
                                                          in.hasteAmplifier, in.fatigueAmplifier));
        bedrockSwing.Tick(bedrockSwingTicks);
        showSwing = s.swing;
    }

    void HandRenderer::TickPoses(const TickIn& in, const HandSettings& s) {
        using Kind = HandSettings::HeldPose::Kind;
        usePressed = in.usePressed;
        const auto tick = [](ShownPose& shown, const HandSettings::HeldPose& asked, bool used) {
            const Kind kind = asked.kind != Kind::None && (asked.active || used) ? asked.kind : Kind::Default;
            shown.ticks = kind == shown.kind ? shown.ticks + 1 : 0;
            shown.kind = kind;
        };
        tick(shownPoses[0], s.mainPose, in.usePressed && !in.useOff);
        tick(shownPoses[1], s.offPose, in.usePressed && in.useOff);
    }

    void HandRenderer::TickUse(const TickIn& in) {
        const ui::HudItem& user = in.useOff ? in.off : in.main;
        const ItemLook look = itemLook(user.name, user.aux);

        // A held button starts the next item by itself: its clock restarts lower than the last one.
        const int consumed = look.kind == ItemKind::Food ? in.useTicks : -1;
        eatTicks = consumed < 0 ? 0 : consumed < consumeTicks ? 1 : eatTicks + 1;
        consumeTicks = consumed;

        const bool sameHand = useOffhandAnim == in.useOff;
        const bool sameUse = sameHand && usedItemName == user.name && (in.useOff || usedItemSlot == in.slot);
        const int drawnTicks = use.drawing && sameUse ? usedTicks : 0;
        TickIn state = in;
        state.swinging = bedrockSwing.swinging;
        const ItemUse now = rules->use(state, look, drawnTicks);
        const bool offShield = itemLook(in.off.name, in.off.aux).kind == ItemKind::Shield;
        const bool sameShield = use.shieldRaised && (sameHand || !rules->twoHands) &&
                                offShield == (offHand.look.kind == ItemKind::Shield);
        usedTicks = now.drawing ? drawnTicks + 1 : 0;
        if (usedTicks <= 1)
            usedDuringSwing = usedTicks == 1 && bedrockSwing.swinging;
        shieldBlockTicks = now.shieldRaised && sameShield ? std::min(shieldBlockTicks + 1, 2) : 0;
        oScopeScale = now.scoping ? scopeScale : 0.5f;
        scopeScale = now.scoping ? scopeScale + (1.125f - scopeScale) * 0.5f : 0.5f;
        use = now;
        useOffhandAnim = in.useOff;
        usedItemName = user.name;
        usedItemSlot = in.slot;
    }

    void HandRenderer::TickHeldItems(const TickIn& in, const HandSettings& s) {
        equippedOffhand = in.off.name;
        mainHand.oHeight = mainHand.height;
        offHand.oHeight = offHand.height;
        if (firstTick || !s.equipAnimation) {
            mainHand.item = in.main;
            offHand.item = in.off;
            mainSlot = in.slot;
            mainHand.height = offHand.height = 1.0f;
        }
        if (firstTick)
            mainHand.oHeight = offHand.oHeight = 1.0f;
        firstTick = false;
        if (s.equipAnimation) {
            if (in.betaAnimations)
                TickBetaEquip(mainHand.item, mainSlot, mainHand.height, in.main, in.slot);
            else
                TickEquip(mainHand.item, mainSlot, mainHand.height, in.main, in.slot,
                          SameItem(mainHand.item, in.main), std::clamp(in.attackStrength, 0.0f, 1.0f));
            int offSlot = 0;
            TickEquip(offHand.item, offSlot, offHand.height, in.off, 0, SameItem(offHand.item, in.off));
        }
        for (Hand* held : {&mainHand, &offHand})
            held->look = itemLook(held->item.name, held->item.aux, uiAssets.HandEquipped(held->item.name));
    }

    namespace {
        template <typename Q>
        void AddBox(std::vector<Q>& out, glm::vec3 mn, glm::vec3 mx, float u0, float v0, float w, float h,
                    float d, float texW, float texH) {
            auto uv = [&](float u, float v) {
                return glm::vec2(u / texW, v / texH);
            };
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
        if (armsBuilt && (slim ? !armSlim[0].base.quads.empty() : !armClassic[0].base.quads.empty()))
            return;
        armsBuilt = true;
        for (int side = 0; side < 2; side++) {
            const bool right = side == 0;
            ArmModel& m = slim ? armSlim[side] : armClassic[side];
            m = {};
            const auto [mn, mx] = ArmBox::For(right, slim);
            const auto size = mx - mn;
            const float u0 = right ? 40.0f : 32.0f, v0 = right ? 16.0f : 48.0f;
            const float su = right ? 40.0f : 48.0f, sv = right ? 32.0f : 48.0f;
            AddBox(m.base.quads, mn, mx, u0, v0, size.x, size.y, size.z, 64.0f, 64.0f);
            const glm::vec3 padding(ArmBox::kSleeve);
            AddBox(m.sleeve.quads, mn - padding, mx + padding, su, sv, size.x, size.y, size.z, 64.0f, 64.0f);
        }
    }

    void HandRenderer::EnsureSkin(const FrameIn& in) {
        const LoadedSkin* skin = in.skin;
        const uint64_t serial =
            skin ? std::hash<std::string>{}(skin->skinId) * 2 + (skin->slimArms ? 1 : 0) : 0;
        if (!renderer || (skinTexture && skinSerialUploaded == serial))
            return;
        if (skinTexture)
            renderer->UiDestroyTexture(skinTexture);
        skinTexture = 0;
        skinSerialUploaded = serial;
        modelArms.reset();
        if (skin && skin->hasModel()) {
            attachable::GeometryLibrary library;
            library.Load(skin->model.json);
            if (const attachable::Geometry* model = library.Find(skin->model.name)) {
                modelArms.emplace(std::array<ArmModel, 2>{});
                for (const bool right : {true, false}) {
                    attachable::ModelArm arm = attachable::ArmOfModel(*model, right);
                    ArmModel& drawn = (*modelArms)[right ? 0 : 1];
                    drawn.base.quads = std::move(arm.base);
                    drawn.sleeve.quads = std::move(arm.sleeve);
                }
            }
        }

        bool usable = skin && skin->hasSkin() && skin->skinWidth >= 64 &&
                      skin->skinHeight >= (modelArms ? 32 : 64) && skin->skinWidth <= 128 &&
                      skin->skinHeight <= 128 &&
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
            if (uiAssets.Image(in.Slim() ? "textures/entity/alex.png" : "textures/entity/steve.png", tex) &&
                tex.width >= 64 && tex.height >= 64) {
                skinTexture = renderer->UiCreateTexture(tex.width, tex.height, tex.pixels.data(), false);
                skinFallback = true;
                if (skinTexture)
                    return;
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
            const bool customHead = item.name == "minecraft:player_head" && !item.headTexture.empty() &&
                                    playerheads::Get(item.headTexture, tex);
            if ((!customHead && !assets.ModelTexture(part.texture, tex)) || tex.pixels.empty())
                continue;
            Model piece;
            piece.texture = renderer->UiCreateTexture(tex.width, tex.height, tex.pixels.data(), false);
            if (!piece.texture)
                continue;
            piece.quads = std::move(part.quads);
            piece.tint = part.tint;
            piece.shell = part.shell;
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

    void HandRenderer::DrawItemModel(const Model& model, const glm::mat4& m, const glm::vec3& light,
                                     bool glint, float whiteFlash) {
        const auto draw = [&](const Model& part) {
            glm::mat4 pose = m;
            if (part.shell) {
                using Ticks = std::chrono::duration<double, std::ratio<1, 20>>;
                // The spin repeats every 120 ticks.
                const double now = Ticks(std::chrono::steady_clock::now().time_since_epoch()).count();
                pose = m * ui::special::CrystalPose(part.shell, static_cast<float>(std::fmod(now, 120.0)));
            }
            DrawModel(part.quads, part.texture, pose, light * part.tint, 0.1f, glint, &part, whiteFlash);
        };
        draw(model);
        for (const Model& part : model.parts)
            draw(part);
    }

    const HandRenderer::Model& HandRenderer::BedrockHeldModel(const ui::HudItem& item) {
        if (uiAssets.Generation() != itemGeneration)
            UnloadLevelResources();
        modelKey.assign(item.name).append("|bedrock-held");
        auto [it, inserted] = items.try_emplace(modelKey);
        auto& model = it->second;
        if (!inserted || uiAssets.VanillaRoot().empty())
            return model;

        const bool spear = itemLook(item.name, item.aux).kind == ItemKind::Spear;
        const std::string textureName = BedrockTexture(item.name);
        const std::string meshName = spear ? "spear" : textureName;
        Texture texture;
        const std::string texturePath = "textures/entity/" + (spear ? "spear/" + textureName : textureName);
        if (!uiAssets.Image(texturePath + ".png", texture))
            return model;

        attachable::GeometryLibrary geometry;
        geometry.Load(file::Read(std::filesystem::path(uiAssets.VanillaRoot()) / "models/entity" /
                                 (meshName + ".geo.json")));
        const auto* held = geometry.Find("geometry." + meshName);
        if (!held || held->bones.empty())
            return model;

        // Anchor cuboid models at their binding pivot. Spear texture meshes use their declared width.
        const glm::mat4 bind = spear ? glm::scale(glm::mat4(1), glm::vec3(held->textureWidth / 16.0f))
                                     : glm::translate(glm::mat4(1), -held->bones.front().pivot);
        // The lens occupies the west face of the spyglass in the Bedrock box layout.
        const bool mirrorTextures = meshName == "spyglass";
        attachable::BuiltMesh mesh;
        attachable::BuildMesh(
            *held, {},
            [&](const std::string& name) -> const Texture* {
                return name == "default" ? &texture : nullptr;
            },
            mesh, {}, &bind, mirrorTextures, nullptr, attachable::BoxLayout::Bedrock);
        if (spear && mesh.extras.empty())
            return model;
        auto& quads = spear ? mesh.extras.front().quads : mesh.body;
        if (quads.empty())
            return model;
        model.texture =
            renderer->UiCreateTexture(texture.width, texture.height, texture.pixels.data(), false);
        if (model.texture) {
            model.quads = std::move(quads);
            model.valid = true;
        }
        return model;
    }

    bool HandRenderer::DrawBedrockHeld(const ui::HudItem& item, const glm::mat4& transform,
                                       const glm::vec3& light, bool thirdPerson) {
        if (!renderer)
            return false;
        const ItemKind kind = itemLook(item.name, item.aux).kind;
        const bool sprite = kind == ItemKind::Brush || kind == ItemKind::GoatHorn;
        const auto& model = sprite ? ItemModel(item) : BedrockHeldModel(item);
        if (!model.valid)
            return false;
        currentItem = item.name;
        const bool previousWorldPass = worldPass;
        worldPass = thirdPerson;
        DrawItemModel(model, transform, light, item.enchanted);
        worldPass = previousWorldPass;
        return true;
    }

    bool HandRenderer::DrawBedrockRanged(const ui::HudItem& item, const glm::mat4& transform,
                                         const glm::vec3& light, float usedTicks, bool thirdPerson) {
        if (!renderer)
            return false;
        if (uiAssets.Generation() != itemGeneration)
            UnloadLevelResources();
        const bool bow = itemLook(item.name, item.aux).kind == ItemKind::Bow;
        const int frame = bow ? entity::bedrock::BowFrame(usedTicks)
                              : std::max(0, entity::bedrock::CrossbowFrame(item.crossbow, usedTicks));
        modelKey.assign(item.name).append("|attachment-").append(std::to_string(frame));
        auto [it, inserted] = items.try_emplace(modelKey);
        auto& model = it->second;
        if (inserted) {
            static constexpr const char* bowTextures[] = {
                "textures/items/bow_standby.png",
                "textures/items/bow_pulling_0.png",
                "textures/items/bow_pulling_1.png",
                "textures/items/bow_pulling_2.png",
            };
            static constexpr const char* crossbowTextures[] = {
                "textures/items/crossbow_standby.png",   "textures/items/crossbow_pulling_0.png",
                "textures/items/crossbow_pulling_1.png", "textures/items/crossbow_pulling_2.png",
                "textures/items/crossbow_arrow.png",     "textures/items/crossbow_firework.png",
            };
            Texture texture;
            if (uiAssets.Image(bow ? bowTextures[frame] : crossbowTextures[frame], texture)) {
                attachable::TextureMesh sprite;
                if (bow) {
                    sprite.localPivot = {6, 0, 6};
                    sprite.position = {frame < 2 ? 2.0f : 2.01f, 1, frame == 0 ? -2.0f : -1.0f};
                    sprite.rotation = {0, -135, 90};
                } else {
                    sprite.position = {0, -5, -3};
                    sprite.rotation = {90, 0, -49};
                }
                attachable::Geometry geometry;
                geometry.bones.emplace_back().meshes.push_back(sprite);
                attachable::BuiltMesh mesh;
                attachable::BuildMesh(
                    geometry, {},
                    [&](const std::string&) {
                        return &texture;
                    },
                    mesh);
                if (!mesh.extras.empty() && !mesh.extras.front().quads.empty()) {
                    model.texture = renderer->UiCreateTexture(texture.width, texture.height,
                                                              texture.pixels.data(), false);
                    model.quads = std::move(mesh.extras.front().quads);
                    model.valid = model.texture != 0;
                }
            }
        }
        if (!model.valid)
            return false;
        currentItem = item.name;
        const bool previousWorldPass = worldPass;
        worldPass = thirdPerson;
        DrawItemModel(model, transform, light, item.enchanted);
        worldPass = previousWorldPass;
        return true;
    }

    void HandRenderer::PlayTexture(Model& model) {
        if (!model.frames || !model.texture)
            return;
        const uint64_t tick = TextureTick();
        if (tick == model.shownTick)
            return;
        model.shownTick = tick;
        const auto& animation = *model.frames->animation;
        if (model.frames->Write(tick, model.shown))
            renderer->UiUpdateTexture(model.texture, 0, 0, animation.width, animation.height,
                                      model.shown.data(), animation.width * 4);
    }

    const HandRenderer::Model& HandRenderer::ItemModel(const ui::HudItem& item, itemdisplay::Context context,
                                                       int crossbowFrame) {
        if (uiAssets.Generation() != itemGeneration) {
            UnloadLevelResources();
        }
        // Java picks a different model per display context for some items (the trident and spyglass are
        // flat on the ground, the raised shield is shield_blocking), so the context is part of the key.
        std::string& key = modelKey;
        key.clear();
        item.AppendKey(key);
        const bool custom = itemvisual::FromServer(item.name);
        // A sprite cached while server geometry is loading must not hide the finished mesh.
        if (custom && !uiAssets.BlocksReady(item.name))
            key += "|loading-blocks";
        if (bedrockRendering)
            key += "|bedrock-rendering";
        if (!item.headTexture.empty() && playerheads::Available(item.headTexture))
            key += "|profile-ready";
        const bool flatBed = rules->flatBeds && !bedrockRendering && item.name.ends_with("bed");
        if (flatBed)
            key += "|j";
        if (context != itemdisplay::Context::Hand) {
            key += '|';
            key += static_cast<char>('0' + static_cast<int>(context));
        }
        if (crossbowFrame >= 0)
            key += "|bedrock-crossbow-" + std::to_string(crossbowFrame);
        auto it = items.find(key);
        if (it != items.end()) {
            if (!it->second.pendingBlockTexture) {
                PlayTexture(it->second);
                return it->second;
            }
            // Block faces may arrive after the first held-item draw.
            const auto* current = uiAssets.Item(item.Key());
            if (!current || current->generic)
                return it->second;
            if (it->second.texture)
                renderer->UiDestroyTexture(it->second.texture);
            items.erase(it);
        }
        const itemdisplay::Entry& display = itemdisplay::Lookup(item.name, item.aux, context);
        Model model;
        const auto keep = [&]() -> const Model& {
            model.display = &display;
            return items.emplace(key, std::move(model)).first->second;
        };
        if (context == itemdisplay::Context::Hand && item.name == "minecraft:spyglass" &&
            BuildSpyglassModel(model))
            return keep();
        if (!flatBed && display.found && display.kind == itemdisplay::Entry::Kind::Special &&
            BuildSpecialModel(item, display, uiAssets, model))
            return keep();
        // Use the actual Java inventory mesh for block items. The legacy
        // synthetic cube/post/stair meshes below remain a fallback for packs
        // and states with no Java model, but should not override a real mesh.
        // Flat items such as doors and signs skip the block mesh.
        const std::string_view itemId = item.name;
        const bool flatBedrock =
            itemId.starts_with("minecraft:") && ui::FlatBlockItemTexture(itemId.substr(10));
        const bool flatKind =
            flatBed || flatBedrock || (display.found && display.kind == itemdisplay::Entry::Kind::Flat);
        Texture itemAtlas;
        if ((custom || !flatKind) && uiAssets.ItemMesh(item, bedrockRendering, model.quads, itemAtlas)) {
            model.texture =
                renderer->UiCreateTexture(itemAtlas.width, itemAtlas.height, itemAtlas.pixels.data(), false);
            if (model.texture) {
                model.valid = true;
                model.block = true;
                return keep();
            }
            model.quads.clear();
        }
        ui::ItemSprite baked;
        const ui::ItemSprite* sprite = nullptr;
        if (crossbowFrame > 0) {
            Texture frame;
            if (uiAssets.ItemTextureFrame("crossbow_pulling", static_cast<size_t>(crossbowFrame - 1),
                                          frame)) {
                baked.ok = true;
                baked.w = frame.width;
                baked.h = frame.height;
                baked.rgba = std::move(frame.pixels);
                sprite = &baked;
            } else {
                const std::string fallbackName =
                    crossbowFrame == 5   ? "minecraft:crossbow_firework"
                    : crossbowFrame == 4 ? "minecraft:crossbow_arrow"
                                         : "minecraft:crossbow_pulling_" + std::to_string(crossbowFrame - 1);
                const ui::ItemSprite* fallback = uiAssets.Item(fallbackName);
                if (fallback && !fallback->generic)
                    sprite = fallback;
            }
        }
        if (!bedrockRendering && !sprite && display.found && display.kind == itemdisplay::Entry::Kind::Flat &&
            !display.model.empty()) {
            Texture displayTexture;
            if (uiAssets.ModelTexture("textures/" + display.model, displayTexture) &&
                displayTexture.width > 0 && displayTexture.height > 0 && !displayTexture.pixels.empty()) {
                if (displayTexture.animation)
                    TakeFirstFrame(displayTexture);
                baked.frames = std::move(displayTexture.frames);
                baked.ok = true;
                baked.w = displayTexture.width;
                baked.h = displayTexture.height;
                baked.rgba = std::move(displayTexture.pixels);
                sprite = &baked;
            }
        }
        if (!sprite)
            sprite = uiAssets.Item(item.Key());
        model.pendingBlockTexture =
            sprite && sprite->generic && itemvisual::RetryGenericIcon(item.name, uiAssets.BlocksReady());
        if (!sprite || sprite->generic || (!bedrockRendering && sprite->fromBlock)) {
            // ItemIcon gives the flat Java-style sprite for flat-kind items (lantern, chain) even when the
            // Bedrock id only resolved to a block.
            Texture icon;
            if (uiAssets.ItemIcon(item.Key(), icon) && icon.width > 0 && !icon.pixels.empty() &&
                (flatKind || !sprite || sprite->generic || !sprite->block)) {
                baked.ok = true;
                baked.w = icon.width;
                baked.h = icon.height;
                baked.rgba = std::move(icon.pixels);
                baked.frames = std::move(icon.frames);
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
                std::vector<Box> boxes = BlockBoxes(item.name);
                if (boxes.empty())
                    boxes = {{{0, 0, 0}, {1, top, 1}}};
                auto face = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 n, int slot) {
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
                    face({l.x, h.y, l.z}, {h.x, h.y, l.z}, {h.x, h.y, h.z}, {l.x, h.y, h.z}, {0, 1, 0}, 0);
                    face({l.x, l.y, h.z}, {h.x, l.y, h.z}, {h.x, l.y, l.z}, {l.x, l.y, l.z}, {0, -1, 0}, 1);
                    face({h.x, h.y, l.z}, {l.x, h.y, l.z}, {l.x, l.y, l.z}, {h.x, l.y, l.z}, {0, 0, -1}, 1);
                    face({l.x, h.y, h.z}, {h.x, h.y, h.z}, {h.x, l.y, h.z}, {l.x, l.y, h.z}, {0, 0, 1}, 1);
                    face({l.x, h.y, l.z}, {l.x, h.y, h.z}, {l.x, l.y, h.z}, {l.x, l.y, l.z}, {-1, 0, 0}, 2);
                    face({h.x, h.y, h.z}, {h.x, h.y, l.z}, {h.x, l.y, l.z}, {h.x, l.y, h.z}, {1, 0, 0}, 2);
                }
                model.valid = true;
            } else if (sprite->w > 0 && sprite->h > 0 && !sprite->rgba.empty()) {
                const int w = sprite->w, h = sprite->h;
                model.texture = renderer->UiCreateTexture(w, h, sprite->rgba.data(), false);
                model.frames = sprite->frames;
                const float sx = 16.0f / static_cast<float>(w), sy = 16.0f / static_cast<float>(h);
                auto alpha = [&](int x, int y) -> int {
                    if (x < 0 || y < 0 || x >= w || y >= h)
                        return 0;
                    const size_t at = static_cast<size_t>(y) * w + x;
                    const int a = sprite->rgba[at * 4 + 3];
                    return a < kLeastItemAlpha ? 0 : a;
                };
                // One mesh serves every frame, so it has the edges of all of them. An edge that the
                // current frame does not have is either clear or inside of the item.
                const auto edge = [&](int x, int y, int dx, int dy) {
                    return model.frames ? model.frames->Edge(x, y, dx, dy)
                                        : alpha(x, y) != 0 && alpha(x + dx, y + dy) == 0;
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
                        if (edge(x, y, -1, 0))
                            side(P(fx, fy, zf), P(fx, fy, zb), P(fx, fy + 1, zb), P(fx, fy + 1, zf),
                                 {-1, 0, 0});
                        if (edge(x, y, 1, 0))
                            side(P(fx + 1, fy, zb), P(fx + 1, fy, zf), P(fx + 1, fy + 1, zf),
                                 P(fx + 1, fy + 1, zb), {1, 0, 0});
                        if (edge(x, y, 0, -1))
                            side(P(fx, fy, zb), P(fx + 1, fy, zb), P(fx + 1, fy, zf), P(fx, fy, zf),
                                 {0, 1, 0});
                        if (edge(x, y, 0, 1))
                            side(P(fx, fy + 1, zf), P(fx + 1, fy + 1, zf), P(fx + 1, fy + 1, zb),
                                 P(fx, fy + 1, zb), {0, -1, 0});
                    }
                model.valid = true;
            }
        }
        return keep();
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
            auto uv = [](float u, float v) {
                return glm::vec2(u / 16.0f, v / 16.0f);
            };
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

    void HandRenderer::RenderScope(int width, int height, float partial, bool bedrockAnimations) {
        if (!renderer || !use.scoping || width <= 0 || height <= 0)
            return;
        if (uiAssets.Generation() != itemGeneration)
            UnloadLevelResources();
        for (uint32_t mesh : scopeMeshes)
            renderer->UiDestroyMesh(mesh);
        scopeMeshes.clear();
        const bool bedrockStyle = chooseStyle(*rules, bedrockAnimations) == Style::Bedrock;
        uint32_t& scope = bedrockStyle ? bedrockScopeTexture : scopeTexture;
        if (!scope) {
            Texture tex;
            if (bedrockStyle) {
                uiAssets.Image("textures/ui/spyglass_scope.png", tex);
            } else {
                std::string bytes;
                if (resources::Read("spyglass_scope.png", bytes))
                    LoadTextureMemory(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(),
                                      tex);
            }
            if (tex.width > 0 && tex.height > 0)
                scope = renderer->UiCreateTexture(tex.width, tex.height, tex.pixels.data(), false);
        }
        const float scale = bedrockStyle ? entity::bedrock::kSpyglassScopeScale
                                         : oScopeScale + (scopeScale - oScopeScale) * partial;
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
        if (scope) {
            v.clear();
            idx.clear();
            quad(x0, y0, x1, y1, white, 0, 0, 1, 1);
            const uint32_t mesh1 = renderer->UiCreateFrameMesh(v.data(), static_cast<uint32_t>(v.size()),
                                                               idx.data(), static_cast<uint32_t>(idx.size()));
            if (mesh1) {
                scopeMeshes.push_back(mesh1);
                UiDraw d;
                d.mesh = mesh1;
                d.texture = scope;
                d.premultiplied = false;
                d.blend = 1;
                renderer->UiSubmit(UiLayer::Gui, d);
            }
        }
    }

}
