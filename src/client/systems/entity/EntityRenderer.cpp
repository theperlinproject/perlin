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
#include "world/movement/java/1.20.1/Physics.hpp"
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

    EntityRenderer::EntityRenderer() : uiAssets(ui::UiAssets::Instance()) {}
    EntityRenderer::~EntityRenderer() = default;

    void EntityRenderer::Initialize(RenderContext& r) {
        renderer = &r;
    }

    glm::dvec3 EntityRenderer::SeatPosition(const Entity& v, bool playerRider) const {
        return SeatPosition(v, playerRider, v.pos, v.yaw);
    }

    glm::dvec3 EntityRenderer::SeatPosition(const Entity& v, bool playerRider, glm::dvec3 pos,
                                            float yaw) const {
        float sx = 0, sy = 0, sz = 0;
        if (!assets.Seat(v.type, sx, sy, sz))
            sy = -0.2f;
        const double yawRad = glm::radians(static_cast<double>(yaw));
        const glm::dvec3 forward(-std::sin(yawRad), 0.0, std::cos(yawRad)),
            side(std::cos(yawRad), 0.0, std::sin(yawRad));
        const bool rails = v.type.contains("boat") || v.type.contains("minecart");
        double lift = rails ? 0.1 : 0.0;
        if (playerRider && !rails)
            lift -= v.type == "minecraft:cushion" ? 0.35 : 0.6;
        return pos + side * static_cast<double>(sx) + forward * static_cast<double>(sz) +
               glm::dvec3(0.0, sy + lift, 0.0);
    }

    void EntityRenderer::ResolveSeats(std::vector<Entity>& entities) const {
        ridden.clear();
        for (const Entity& e : entities)
            if (e.vehicleUid != 0)
                ridden.insert(e.vehicleUid);
        // Most frames have no mounted actors. Do not allocate an index in that case.
        if (std::ranges::none_of(entities, [](const Entity& e) {
                return e.vehicleUid != 0;
            }))
            return;
        std::unordered_map<int64_t, size_t> byUid;
        byUid.reserve(entities.size());
        for (size_t i = 0; i < entities.size(); i++)
            byUid[entities[i].uniqueId] = i;
        for (Entity& e : entities) {
            if (e.vehicleUid == 0)
                continue;
            const auto it = byUid.find(e.vehicleUid);
            if (it == byUid.end())
                continue;
            const Entity& v = entities[it->second];
            const bool rails = v.type.contains("boat") || v.type.contains("minecart");

            float turn = 0;
            if (e.javaSeat && (v.type == "minecraft:boat" || v.type == "minecraft:chest_boat")) {
                const auto rider = physics::java1201::PassengerFor(e.type, e.Has(flag::Baby), e.NoBox());
                const bool chest = v.type == "minecraft:chest_boat";
                const bool bamboo = v.variant == 8;
                const auto seat = *e.javaSeat;
                const auto now =
                    physics::java1201::BoatSeat(v.yaw, chest, bamboo, seat.multiple, seat.first, rider);
                const auto before =
                    physics::java1201::BoatSeat(v.prevYaw, chest, bamboo, seat.multiple, seat.first, rider);
                if (rider.animal && (seat.multiple || chest))
                    turn = e.runtimeId % 2 == 0 ? 90.f : 270.f;

                e.pos = v.pos + glm::dvec3(now[0], now[1], now[2]);
                e.prevPos = v.prevPos + glm::dvec3(before[0], before[1], before[2]);
                e.headYaw = physics::java1201::BoatRiderYaw(e.headYaw, v.yaw) + turn;
                e.prevHeadYaw = physics::java1201::BoatRiderYaw(e.prevHeadYaw, v.prevYaw) + turn;
            } else if (e.javaSeat && v.type.ends_with("minecart")) {
                const auto rider = physics::java1201::PassengerFor(e.type, e.Has(flag::Baby), e.NoBox());
                const double height = rider.shulker && v.type == "minecraft:minecart" ? 0.1875 : rider.offset;
                e.pos = v.pos + glm::dvec3(0, height, 0);
                e.prevPos = v.prevPos + glm::dvec3(0, height, 0);
            } else {
                e.pos = SeatPosition(v, e.isPlayer, v.pos, v.yaw);
                e.prevPos = SeatPosition(v, e.isPlayer, v.prevPos, v.prevYaw);
            }

            e.flags |= flag::Riding;
            e.onGround = true;
            if (rails) {
                e.yaw = v.yaw + turn;
                e.prevYaw = v.prevYaw + turn;
            }
        }
    }

    std::pair<float, float> EntityRenderer::HitBox(const Entity& e) const {
        const float scale = e.scale > 0.0f ? e.scale : 1.0f;
        if (e.javaEdition && e.NoBox())
            return {0.f, 0.f};
        if (e.boxWidth > 0.0f && e.boxHeight > 0.0f)
            return {e.boxWidth * scale, e.boxHeight * scale};
        std::pair<float, float> box;
        if (e.isPlayer) {
            box = PlayerBox(e);
        } else if (e.isItem) {
            box = {0.25f, 0.25f};
        } else {
            float w = 0.6f, h = 1.8f;
            assets.CollisionBox(e.type, w, h);
            box = {w * scale, h * scale};
        }
        if (e.boxWidth > 0.0f)
            box.first = e.boxWidth * scale;
        if (e.boxHeight > 0.0f)
            box.second = e.boxHeight * scale;
        return box;
    }

    std::shared_ptr<EntityRenderer::SkinCache> EntityRenderer::SkinFor(const attachable::Geometry& geometry,
                                                                       bool mirror) {
        auto& slot = skinCache[mirror ? 1 : 0][&geometry];
        if (slot && (slot->bones != geometry.bones.size() || slot->textureWidth != geometry.textureWidth ||
                     slot->textureHeight != geometry.textureHeight)) {
            if (renderer && slot->gpu)
                renderer->UiDestroySkin(slot->gpu);
            slot->gpu = 0;
            slot.reset();
        }
        if (!slot) {
            slot = std::make_shared<SkinCache>();
            attachable::BuildSkin(geometry, mirror, slot->vertices, slot->boxes);
            slot->bones = geometry.bones.size();
            slot->textureWidth = geometry.textureWidth;
            slot->textureHeight = geometry.textureHeight;
        }
        return slot;
    }

    void EntityRenderer::DropSkins() {
        skinUnsupported = false;
        for (auto& map : skinCache) {
            for (auto& [geometry, skin] : map) {
                if (renderer && skin && skin->gpu)
                    renderer->UiDestroySkin(skin->gpu);
                if (skin)
                    skin->gpu = 0;
            }
            map.clear();
        }
    }

    void EntityRenderer::PrepareAssets() {
        const auto before = assets.Revision();
        assetsReady = assets.ConfigureAsync(uiAssets.VanillaRoot());
        if (assets.Revision() != before) {
            ClearCaches();
            warned.clear();
        }
    }

    void EntityRenderer::ResetReplayViews() {
        views.clear();
    }

    void EntityRenderer::ClearCaches() {
        DropSkins();
        if (renderer) {
            for (auto& [path, id] : textures)
                if (id)
                    renderer->UiDestroyTexture(id);
            for (auto& [idKey, map] : mapTextures)
                if (map.texture)
                    renderer->UiDestroyTexture(map.texture);
            for (auto& [s, id] : skinTextures)
                if (id)
                    renderer->UiDestroyTexture(id);
            for (auto& [s, id] : capeModelTextures)
                if (id)
                    renderer->UiDestroyTexture(id);
            for (auto& [s, id] : capeTextures)
                if (id)
                    renderer->UiDestroyTexture(id);
            for (auto& [tile, id] : particleTiles)
                if (id)
                    renderer->UiDestroyTexture(id);
            if (particleSheet)
                renderer->UiDestroyTexture(particleSheet);
            if (armorGlintTexture)
                renderer->UiDestroyTexture(armorGlintTexture);
            for (uint32_t m : pendingMeshes)
                renderer->UiDestroyMesh(m);
        }
        particleTiles.clear();
        particleBatchPool.Clear();
        particleIdleFrames = 0;
        particleSheet = 0;
        armorGlintTexture = 0;
        particleSheetTried = false;
        textures.clear();
        mapTextures.clear();
        skinTextures.clear();
        capeTextures.clear();
        capeModelTextures.clear();
        pendingMeshes.clear();
        views.clear();
        skinGeometry.clear();
        voxelGeometry.clear();
        skinOwners.clear();
        for (auto& geometry : orbGeometry)
            geometry.clear();
    }

    void EntityRenderer::ForgetSkinGeometry(const attachable::Geometry* geometry) {
        for (auto& map : skinCache) {
            const auto it = map.find(geometry);
            if (it == map.end())
                continue;
            if (renderer && it->second && it->second->gpu)
                renderer->UiDestroySkin(it->second->gpu);
            if (it->second)
                it->second->gpu = 0;
            map.erase(it);
        }
    }

    void EntityRenderer::PruneSkinCaches() {
        for (auto it = skinOwners.begin(); it != skinOwners.end();) {
            if (!it->second.expired()) {
                ++it;
                continue;
            }
            const uint64_t serial = it->first;
            for (auto* cache : {&skinTextures, &capeTextures, &capeModelTextures}) {
                const auto texture = cache->find(serial);
                if (texture != cache->end()) {
                    if (texture->second)
                        renderer->UiDestroyTexture(texture->second);
                    cache->erase(texture);
                }
            }
            if (const auto geometry = skinGeometry.find(serial); geometry != skinGeometry.end()) {
                if (geometry->second)
                    geometry->second->ForEach([&](const auto& g) {
                        ForgetSkinGeometry(&g);
                    });
                skinGeometry.erase(geometry);
            }
            if (const auto geometry = voxelGeometry.find(serial); geometry != voxelGeometry.end()) {
                ForgetSkinGeometry(geometry->second.get());
                voxelGeometry.erase(geometry);
            }
            it = skinOwners.erase(it);
        }
    }

    void EntityRenderer::Shutdown() {
        ClearCaches();
        renderer = nullptr;
    }

    uint32_t EntityRenderer::TextureFor(const Entity& e, const std::string& key) {
        if (e.isPlayer && e.skin) {
            const SkinData& s = *e.skin;
            skinOwners[s.serial] = e.skin;
            if (key == "default" && s.skinWidth > 0) {
                auto& id = skinTextures[s.serial];
                if (!id)
                    id = renderer->UiCreateTexture(s.skinWidth, s.skinHeight, s.skinRgba.data(), false);
                return id;
            }
            if (key == "capemodel" && s.capeWidth > 0) {
                auto& id = capeModelTextures[s.serial];
                if (!id) {
                    std::vector<uint8_t> swapped = s.capeRgba;
                    const int sc = std::max(1, s.capeWidth / 64);
                    for (int y = sc; y < 17 * sc && y < s.capeHeight; y++)
                        for (int x = 0; x < 10 * sc && 12 * sc + x < s.capeWidth; x++) {
                            const size_t a = (static_cast<size_t>(y) * static_cast<size_t>(s.capeWidth) +
                                              static_cast<size_t>(sc + x)) *
                                             4;
                            const size_t b = (static_cast<size_t>(y) * static_cast<size_t>(s.capeWidth) +
                                              static_cast<size_t>(12 * sc + x)) *
                                             4;
                            for (int c = 0; c < 4; c++)
                                std::swap(swapped[a + static_cast<size_t>(c)],
                                          swapped[b + static_cast<size_t>(c)]);
                        }
                    id = renderer->UiCreateTexture(s.capeWidth, s.capeHeight, swapped.data(), false);
                }
                return id;
            }
            if (key == "cape" && s.capeWidth > 0) {
                auto& id = capeTextures[s.serial];
                if (!id)
                    id = renderer->UiCreateTexture(s.capeWidth, s.capeHeight, s.capeRgba.data(), false);
                return id;
            }
        }
        if (e.isPlayer && key == "default") {
            const std::string path =
                e.skin && e.skin->slim ? "textures/entity/alex" : "textures/entity/steve";
            auto it = textures.find(path);
            if (it == textures.end()) {
                Texture t;
                uint32_t id = 0;
                if (uiAssets.Image(path, t) && t.width > 0)
                    id = renderer->UiCreateTexture(t.width, t.height, t.pixels.data(), false);
                it = textures.emplace(path, id).first;
            }
            return it->second;
        }
        return 0;
    }

    namespace {
        double gEntityProf[6] = {};
        int gEntityProfFrames = 0;
        bool EntityProfileEnabled() {
            static const bool enabled = diagnostics::Profile().enabled;
            return enabled;
        }
        struct EntityProfileScope {
            explicit EntityProfileScope(int index) : index(index), enabled(EntityProfileEnabled()) {
                if (enabled)
                    start = std::chrono::steady_clock::now();
            }
            ~EntityProfileScope() {
                if (enabled)
                    gEntityProf[index] +=
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                            .count();
            }
            int index;
            bool enabled;
            std::chrono::steady_clock::time_point start;
        };
    }

    bool EntityRenderer::BeginFrame() {
        if (!renderer)
            return false;
        PruneSkinCaches();
        for (uint32_t mesh : pendingMeshes)
            renderer->UiDestroyMesh(mesh);
        pendingMeshes.clear();
        const std::string& root = uiAssets.VanillaRoot();
        if (root.empty() || !assetsReady)
            return false;
        drawn = considered = unrenderable = culled = 0;
        if (itemRenderer)
            itemRenderer->BeginWorldItems();
        tags.clear();
        return true;
    }

    bool EntityRenderer::OutsideFrustum(const Entity& e, const View& v, const FrameIn& in) {
        float w = 0.5f, h = 0.5f;
        if (!e.isItem) {
            const auto hb = HitBox(e);
            w = hb.first;
            h = hb.second;
        }
        const float r = std::max(w, h) * 0.5f + 0.75f + (e.isItem ? 0.0f : 0.5f * h);
        const float x = static_cast<float>(v.pos.x), y = static_cast<float>(v.pos.y),
                    z = static_cast<float>(v.pos.z);
        if (!in.frustum->Visible(x - r, y - 0.5f, z - r, x + r, y + std::max(h, 0.5f) + r, z + r))
            return true;
        return in.sectionReached && !e.isSelf && !e.isPlayer && e.nameTag.empty() &&
               !motion::Profile(e.type, e.javaEdition) &&
               !in.sectionReached(static_cast<int>(std::floor(x)) >> 4, static_cast<int>(std::floor(y)) >> 4,
                                  static_cast<int>(std::floor(z)) >> 4);
    }

    void EntityRenderer::QueueBlobShadow(const Entity& e, const View& v, bool modelHidden,
                                         const FrameIn& in) {
        if (!in.blobShadows || modelHidden || e.spectator || e.Has(flag::Invisible) ||
            e.type == "minecraft:cushion" || e.NoBox() || (e.isSelf && in.firstPerson))
            return;
        if (e.isItem) {
            DrawShadow(v.pos, 0.15f, 0.75f, in);
        } else if (!e.dying || v.deathTime < 0.9f) {
            const float scale = e.scale > 0 ? e.scale : 1.0f;
            const auto hb = HitBox(e);
            DrawShadow(v.pos, std::min(hb.first / scale, 1.4f) * 0.8f * scale, 1.0f, in);
        }
    }

    void EntityRenderer::QueueNameTag(const Entity& e, const View& v, const FrameIn::ModStyle* style,
                                      const glm::dvec3& delta, const FrameIn& in) {
        const bool java = bool(in.javaNameTag);
        if (!in.nametags || e.isItem || e.dying || e.spectator || (!java && !e.NameAllowedByMetadata()) ||
            (e.isSelf && (in.firstPerson || !in.ownNametag)))
            return;
        const double d2 = glm::dot(delta, delta);
        const double range = java ? (e.Has(flag::Sneaking) ? 32. : 64.) : (e.isPlayer ? 64. : 16.);
        if (d2 >= range * range)
            return;
        std::optional<std::string> javaLabel;
        if (java)
            javaLabel = in.javaNameTag(e, in.javaPointedEntity == e.runtimeId, d2 < 100.,
                                       ridden.contains(e.uniqueId));
        if (java && !javaLabel)
            return;
        const std::string_view label = style && style->nameTag == 1   ? std::string_view{}
                                       : style && style->nameTag == 2 ? std::string_view(style->nameText)
                                       : java                         ? std::string_view(*javaLabel)
                                                                      : e.NameTagText();
        if (label.empty())
            return;
        if (std::getenv("PERLIN_DEBUG_NAMETAGS") != nullptr) {
            static std::unordered_set<std::string> seen;
            if (seen.size() > 20000)
                seen.clear();
            std::string key = std::to_string(e.runtimeId) + "|" + std::string(label);
            if (seen.insert(key).second) {
                std::string flat(label);
                for (char& c : flat)
                    if (c == '\n')
                        c = '|';
                Log("nametag", "draw rid={} type={}{} taglen={} text={}", e.runtimeId, e.type,
                    (e.isPlayer ? " player" : ""), e.nameTag.size(), flat);
            }
        }
        const auto hb = HitBox(e);
        Tag t;
        t.text = label;
        if (!java && !e.scoreTag.empty() && (!style || style->nameTag == 0) && t.text != e.scoreTag &&
            !t.text.ends_with("\n" + e.scoreTag) && !t.text.ends_with("\n§r" + e.scoreTag))
            t.text += "\n§r" + e.scoreTag;
        const double labelHeight =
            java && e.type == "minecraft:armor_stand" && e.boxSent ? e.boxHeight : hb.second;
        t.at = v.pos + glm::dvec3(0.0, labelHeight + 0.5, 0.0);
        t.sneaking = e.Has(flag::Sneaking);
        t.javaEdition = java;
        if (java && t.sneaking)
            t.at.y -= 0.25;
        if (in.perlinBadges && e.isPlayer && (e.isSelf || (e.skin && brand::IsPerlinSkinId(e.skin->skinId))))
            t.badgeName = e.name.empty() ? std::string(" ") : e.name;
        tags.push_back(std::move(t));
    }

    void EntityRenderer::SetPackLightAt(const glm::dvec3& at, const FrameIn& in) {
        if (renderer->JavaPackDrawing() && in.lightLevels) {
            const glm::ivec2 l = in.lightLevels(at);
            itemRenderer->SetPackLight(l.x, l.y);
        }
    }

    void EntityRenderer::DrawBlockEntity(const Entity& e, const View& v, const FrameIn& in) {
        ui::HudItem item;
        if (e.type == "minecraft:tnt") {
            item.name = "minecraft:tnt";
        } else {
            BlockPalette& palette = BlockPalette::Instance();
            const uint16_t local = palette.Intern(e.variant);
            item.name = palette.Name(local);
            item.blockRuntimeId = e.variant;
        }
        item.count = 1;
        if (item.name.empty() || item.name == "minecraft:air")
            return;
        const glm::dvec3 centre = v.pos + glm::dvec3(0.0, 0.5, 0.0);
        glm::vec3 light(1.0f);
        if (in.light)
            light = in.light(centre);
        float scale = 1.0f, whiteFlash = 0.0f;
        if (e.type == "minecraft:tnt") {
            const float left =
                std::max(0.0f, e.fuseTicks >= 0 ? static_cast<float>(e.fuseTicks) - in.partialTick
                                                : 80.0f - static_cast<float>((in.time - v.born) * 20.0));
            scale = classic::TntScale(left);
            if (anim::ClassicThirdPerson(in.bedrockAnimations))
                whiteFlash = classic::TntFlash(left);
            else if (classic::TntFlash(left) > 0.0f)
                light = glm::min(light * 1.8f + glm::vec3(0.35f), glm::vec3(2.0f));
        }
        SetPackLightAt(centre, in);
        itemRenderer->SetPackEntity(e.type.c_str());
        itemRenderer->DrawWorldBlock(item, v.pos, scale, light, whiteFlash);
        itemRenderer->SetPackEntity(nullptr);
        itemRenderer->SetPackLight(-1, -1);
        drawn++;
    }

    void EntityRenderer::DrawDroppedItem(const Entity& e, const View& v, const FrameIn& in) {
        ui::HudItem item;
        item.name = e.itemName;
        item.count = e.itemCount;
        item.aux = e.itemAux;
        item.blockRuntimeId = e.itemBlock;
        item.maxDamage = ui::MaxDurability(e.itemName);
        item.enchanted = e.itemEnchanted;
        const glm::dvec3 centre = v.pos + glm::dvec3(0.0, 0.5, 0.0);
        glm::vec3 light(1.0f);
        if (in.light)
            light = in.light(centre);
        SetPackLightAt(centre, in);
        itemRenderer->SetPackEntity("minecraft:item");
        const float age = static_cast<float>((in.time - v.born) * 20.0);
        itemRenderer->DrawWorldItem(item, v.pos, age, e.runtimeId, light, e.scale > 0.0f ? e.scale : 1.0f);
        itemRenderer->SetPackEntity(nullptr);
        itemRenderer->SetPackLight(-1, -1);
        drawn++;
    }

    void EntityRenderer::DrawExperienceOrb(const Entity& e, const View& v, const FrameIn& in) {
        const double age = (in.time - v.born) * 20.0;
        View facing = v;
        facing.yaw = 180.0f;
        Layer layer;
        layer.texture = "textures/entity/experience_orb";
        const int icon = std::clamp(e.variant, 0, 10);
        auto& geometry = orbGeometry[icon];
        if (geometry.empty()) {
            Texture atlas;
            if (uiAssets.Image(layer.texture, atlas))
                geometry = attachable::ExtrudeSprite(atlas, (icon % 4) * atlas.width / 4,
                                                     (icon / 4) * atlas.height / 4, atlas.width / 4,
                                                     atlas.height / 4, 4.8f, 4.8f, 1.2f);
        }
        layer.quads = geometry;
        facing.yaw = static_cast<float>(age * 2.0 + (e.runtimeId % 360) * 137.0);
        const float t = static_cast<float>(age) * 0.5f;
        layer.tint[0] = (std::sin(t) + 1.0f) * 0.5f;
        layer.tint[1] = 1.0f;
        layer.tint[2] = (std::sin(t + 4.1887903f) + 1.0f) * 0.1f;
        layer.tint[3] = 128.0f / 255.0f;
        layer.translucent = true;
        layer.material.blend = MaterialInfo::Blend::Alpha;
        layer.material.emissive = 2;
        layer.material.hurtTint = false;
        Draw(e, facing, std::span<const Layer>(&layer, 1), 1.0f, in);
        drawn++;
    }

    void EntityRenderer::DrawStyledLayers(const Entity& e, const View& v, const std::vector<Layer>& layers,
                                          float scale, const FrameIn::ModStyle* style, const FrameIn& in) {
        EntityProfileScope profile(1);
        Draw(e, v, layers, scale, in, style);
    }

    double EntityRenderer::LayerReuseSeconds(const Entity& e, double dist2) {
        if (e.dying || e.Has(flag::Riding))
            return 0.0;
        return dist2 > 80.0 * 80.0   ? 0.066
               : dist2 > 48.0 * 48.0 ? 0.033
               : dist2 > 24.0 * 24.0 ? 0.016
               : dist2 > 16.0 * 16.0 ? 0.008
                                     : 0.0035;
    }

    void EntityRenderer::DrawModelEntity(const Entity& e, View& v, const FrameIn::ModStyle* style,
                                         const glm::dvec3& delta, const FrameIn& in) {
        const double reuseFor = LayerReuseSeconds(e, glm::dot(delta, delta));
        const uint64_t skinSerial = e.skin ? e.skin->serial : 0;
        const bool classic = anim::ClassicThirdPerson(in.bedrockAnimations);
        if (reuseFor > 0.0 && v.cachedClassic == classic && v.cachedSkinSerial == skinSerial &&
            in.time - v.cacheTime < reuseFor && !v.cachedLayers.empty()) {
            DrawStyledLayers(e, v, v.cachedLayers, v.cachedScale, style, in);
            drawn++;
            return;
        }
        // Keep the per-entity vector capacity between pose evaluations.
        auto& layers = v.cachedLayers;
        layers.clear();
        float scale = 1.0f;
        bool built;
        {
            EntityProfileScope profile(0);
            built = Build(e, v, in, layers, scale);
        }
        if (!built) {
            layers.clear();
            v.cacheTime = 0;
            unrenderable++;
            if (assets.Current() && !warned["build:" + e.type]) {
                warned["build:" + e.type] = true;
                Log("entity", "cannot render {}{}", e.type,
                    (assets.Entity(e.type) ? " (no usable layer)" : " (no definition)"));
            }
            return;
        }
        DrawStyledLayers(e, v, layers, scale, style, in);
        v.cachedScale = scale;
        v.cachedSkinSerial = skinSerial;
        v.cachedClassic = classic;
        v.cacheTime = in.time;
        drawn++;
    }

    void EntityRenderer::RenderEntity(const Entity& e, const FrameIn& in) {
        EntityProfileScope profile(2);
        const bool shadowOnlySelf = e.isSelf && in.firstPerson;
        const bool hiddenSelf = shadowOnlySelf && (!in.selfShadow || e.spectator);
        if (!hiddenSelf) {
            shadowOnlyPass = shadowOnlySelf;
            considered++;
        }
        const bool modelHidden = e.HiddenByMetadata();
        const auto equipped = [](const auto& item) {
            return !item.empty() && item != "minecraft:air";
        };
        const bool hasEquipment = modelHidden && (equipped(e.mainHand) || equipped(e.offHand) ||
                                                  std::ranges::any_of(e.armor, equipped));
        // The layer renderer hides the body but still draws armor and held items.
        // A zero-scale hologram must never become visible through its equipment.
        const bool equipmentVisible = !e.isItem && !shadowOnlySelf &&
                                      RenderHiddenEquipment(e.flags, e.scale, hasEquipment, e.spectator);
        const bool namePossible =
            in.nametags &&
            (in.javaNameTag
                 ? (e.isPlayer || (e.type == "minecraft:armor_stand" && e.alwaysShowNameTag.value_or(false)))
                 : (e.NameAllowedByMetadata() && !e.NameTagText().empty()));
        if (modelHidden && !equipmentVisible && !namePossible)
            return;
        if (e.type == "minecraft:painting") {
            if (!modelHidden)
                DrawPainting(e, in);
            return;
        }
        if (e.type == "minecraft:item_frame" || e.type == "minecraft:glow_item_frame") {
            DrawItemFrame(e, in);
            return;
        }
        auto& slot = views[e.runtimeId];
        if (!slot)
            slot = std::make_unique<View>();
        View& v = *slot;
        v.lastSeen = in.time;
        if (shadowOnlySelf)
            v.hurtTimer = 0.0f;
        // the hidden first-person body keeps being tracked so pose transitions are current in third person
        Track(e, v, in);
        if (hiddenSelf) {
            v.hurtSerial = e.hurtSerial;
            v.hurtTimer = 0.0f;
            return;
        }
        if (v.headingPending)
            return;
        const FrameIn::ModStyle* style = in.modStyle ? in.modStyle(e) : nullptr;
        if (style && style->hidden)
            return;
        const glm::dvec3 delta = v.pos - in.camera;
        if (glm::dot(delta, delta) > static_cast<double>(in.maxDistance) * in.maxDistance)
            return;
        if (e.dying && v.deathTime >= 1.0f)
            return;
        if (in.frustum && !shadowOnlySelf && OutsideFrustum(e, v, in)) {
            culled++;
            return;
        }
        QueueBlobShadow(e, v, modelHidden, in);
        QueueNameTag(e, v, style, delta, in);
        if (modelHidden && !equipmentVisible)
            return;
        if ((e.type == "minecraft:falling_block" || e.type == "minecraft:tnt") && itemRenderer)
            DrawBlockEntity(e, v, in);
        else if (e.isItem) {
            if (itemRenderer)
                DrawDroppedItem(e, v, in);
        } else if (e.type == "minecraft:xp_orb")
            DrawExperienceOrb(e, v, in);
        else
            DrawModelEntity(e, v, style, delta, in);
    }

    void EntityRenderer::ReportProfile() {
        if (!EntityProfileEnabled() || ++gEntityProfFrames < 120)
            return;
        Log("profile",
            "entity avg ms: build={} draw={} tracking+cull+other={} particle_draw={} nametags={} extras={}",
            gEntityProf[0] / gEntityProfFrames, gEntityProf[1] / gEntityProfFrames,
            std::max(0.0, gEntityProf[2] - gEntityProf[0] - gEntityProf[1]) / gEntityProfFrames,
            gEntityProf[3] / gEntityProfFrames, gEntityProf[4] / gEntityProfFrames,
            gEntityProf[5] / gEntityProfFrames);
        std::ranges::fill(gEntityProf, 0.0);
        gEntityProfFrames = 0;
    }

    void EntityRenderer::Render(const std::vector<Entity>& entities, const FrameIn& in) {
        if (!BeginFrame())
            return;
        for (const Entity& e : entities)
            RenderEntity(e, in);
        shadowOnlyPass = false;
        {
            EntityProfileScope profile(3);
            DrawParticles(in);
        }
        {
            EntityProfileScope profile(4);
            DrawNametags(in);
        }
        {
            EntityProfileScope profile(5);
            for (auto it = views.begin(); it != views.end();)
                it = in.time - it->second->lastSeen > 5.0 ? views.erase(it) : std::next(it);
            if (in.hitboxes)
                QueueHitboxes(entities, in);
            if (in.modLines)
                for (const FrameIn::ModLine& l : *in.modLines)
                    lines.push_back({l.a, l.b, l.colour, l.width});
            DrawModMeshes(in);
            DrawAttachedMeshes(entities, in);
            if (in.chunkBorders)
                QueueChunkBorders(in);
            QueueFishingLines(entities, in);
            QueueLightning(entities, in);
            if (in.javaBorder) {
                const auto b = *in.javaBorder;
                const double radius = std::clamp<double>(in.maxDistance, 16, 128);
                // World border is rendered only near the camera. Reuse the depth-tested line pass.
                for (int side = 0; side < 4; side++) {
                    const bool fixedX = side % 2 == 0;
                    const double fixed = b[side];
                    const double here = fixedX ? in.camera.x : in.camera.z;
                    if (std::abs(fixed - here) > radius)
                        continue;
                    const double along = fixedX ? in.camera.z : in.camera.x;
                    const double low = std::max(b[fixedX ? 1 : 0], along - radius),
                                 high = std::min(b[fixedX ? 3 : 2], along + radius);
                    if (high <= low)
                        continue;
                    auto point = [&](double t, double y) {
                        return fixedX ? glm::dvec3(fixed, y, t) : glm::dvec3(t, y, fixed);
                    };
                    const double bottom = std::max(0.0, std::floor(in.camera.y - radius)),
                                 top = std::min(256.0, std::ceil(in.camera.y + radius));
                    if (top <= bottom)
                        continue;
                    for (double t = std::ceil(low); t <= high; t += 1)
                        lines.push_back({point(t, bottom), point(t, top), 0x8055aaffu, 1.5f});
                    for (double y = bottom; y <= top; y += 1)
                        lines.push_back({point(low, y), point(high, y), 0x8055aaffu, 1.5f});
                }
            }
            DrawCracks(in);
            outlineLineStart = lines.size();
            if (in.outline) {
                if (!in.outlineShape.empty())
                    AddShapeOutline(in.outlineShape, in.outlineColor);
                else
                    AddBox(in.outlineLo, in.outlineHi, in.outlineColor);
            }
            DrawLines(in);
        }
        ReportProfile();
    }

}
