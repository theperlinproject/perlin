#include "client/systems/entity/EntityView.hpp"
#include "client/systems/resources/PlayerHeadTextures.hpp"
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
#include "client/systems/gfx/Frustum.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/block/Blocks.hpp"
#include "client/systems/entity/CapeGeometry.hpp"
#include "client/systems/entity/CapePhysics.hpp"

#include <cstdio>
#include "util/Env.hpp"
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
#include <span>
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

    uint32_t EntityRenderer::TextureByPath(const std::string& path) {
        auto it = textures.find(path);
        if (it == textures.end()) {
            Texture t;
            uint32_t id = 0;
            const bool profile = path.starts_with("profile-head:");
            if (profile && !playerheads::Get(path.substr(13), t))
                return TextureByPath("textures/entity/steve");
            bool loaded = profile || uiAssets.Image(path, t);
            if (!loaded && path.starts_with("bed_") && !path.contains('/'))
                loaded = LoadTexture(paths::DataDir() + "/assets/" + path, t);
            if (loaded && t.width > 0)
                id = renderer->UiCreateTexture(t.width, t.height, t.pixels.data(), false);
            else if (!warned[path]) {
                warned[path] = true;
                Log("entity", "texture {} not found", path);
            }
            it = textures.emplace(path, id).first;
        }
        return it->second;
    }

    namespace {
        struct PaintingMotive {
            const char* title;
            int w, h, ox, oy;
        };

        const PaintingMotive kPaintings[] = {
            {"Kebab", 16, 16, 0, 0},
            {"Aztec", 16, 16, 16, 0},
            {"Alban", 16, 16, 32, 0},
            {"Aztec2", 16, 16, 48, 0},
            {"Bomb", 16, 16, 64, 0},
            {"Plant", 16, 16, 80, 0},
            {"Wasteland", 16, 16, 96, 0},
            {"Pool", 32, 16, 0, 32},
            {"Courbet", 32, 16, 32, 32},
            {"Sea", 32, 16, 64, 32},
            {"Sunset", 32, 16, 96, 32},
            {"Creebet", 32, 16, 128, 32},
            {"Wanderer", 16, 32, 0, 64},
            {"Graham", 16, 32, 16, 64},
            {"Match", 32, 32, 0, 128},
            {"Bust", 32, 32, 32, 128},
            {"Stage", 32, 32, 64, 128},
            {"Void", 32, 32, 96, 128},
            {"SkullAndRoses", 32, 32, 128, 128},
            {"Wither", 32, 32, 160, 128},
            {"Fighters", 64, 32, 0, 96},
            {"Pointer", 64, 64, 0, 192},
            {"Pigscene", 64, 64, 64, 192},
            {"BurningSkull", 64, 64, 128, 192},
            {"Skeleton", 64, 48, 192, 64},
            {"DonkeyKong", 64, 48, 192, 112},
            {"Earth", 32, 32, 0, 160},
            {"Wind", 32, 32, 32, 160},
            {"Fire", 32, 32, 64, 160},
            {"Water", 32, 32, 96, 160},
            {"baroque", 32, 32, -1, 0},
            {"humble", 32, 32, -1, 0},
            {"meditative", 16, 16, -1, 0},
            {"prairie_ride", 16, 32, -1, 0},
            {"unpacked", 64, 64, -1, 0},
            {"backyard", 48, 64, -1, 0},
            {"bouquet", 48, 48, -1, 0},
            {"cavebird", 48, 48, -1, 0},
            {"changing", 64, 32, -1, 0},
            {"cotan", 48, 48, -1, 0},
            {"endboss", 48, 48, -1, 0},
            {"fern", 48, 48, -1, 0},
            {"finding", 64, 32, -1, 0},
            {"lowmist", 64, 32, -1, 0},
            {"orb", 64, 64, -1, 0},
            {"owlemons", 48, 48, -1, 0},
            {"passage", 64, 32, -1, 0},
            {"pond", 48, 64, -1, 0},
            {"sunflowers", 48, 48, -1, 0},
            {"tides", 48, 48, -1, 0},
            {"dennis", 48, 48, -1, 0},
        };

        constexpr size_t kBorderQuads = 5;
        constexpr auto kBothSides = [] {
            constexpr uint32_t quad[] = {0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2};
            std::array<uint32_t, kBorderQuads * std::size(quad)> indices{};
            for (size_t i = 0; i < indices.size(); ++i)
                indices[i] = static_cast<uint32_t>(i / std::size(quad) * 4) + quad[i % std::size(quad)];
            return indices;
        }();
    }

    void EntityRenderer::HangingBounds(const Entity& e, glm::dvec3& lo, glm::dvec3& hi) {
        glm::dvec3 half(0.55);
        if (const auto title = e.propText.find("painting_motive"); title != e.propText.end()) {
            const PaintingMotive* motive = &kPaintings[0];
            for (const PaintingMotive& m : kPaintings)
                if (title->second == m.title)
                    motive = &m;
            const auto direction = e.props.find("painting_direction");
            const bool alongZ = direction != e.props.end() && (static_cast<int>(direction->second) & 1);
            half = {alongZ ? 0.1 : motive->w / 32.0, motive->h / 32.0, alongZ ? motive->w / 32.0 : 0.1};
        }
        lo = e.pos - half;
        hi = e.pos + half;
    }

    void EntityRenderer::DrawPainting(const Entity& e, const FrameIn& in) {
        const auto title = e.propText.find("painting_motive");
        const auto direction = e.props.find("painting_direction");
        if (title == e.propText.end() || direction == e.props.end() || !renderer)
            return;
        const glm::dvec3 delta = e.pos - in.camera;
        if (glm::dot(delta, delta) > 96.0 * 96.0)
            return;
        const PaintingMotive* motive = &kPaintings[0];
        for (const PaintingMotive& m : kPaintings)
            if (title->second == m.title) {
                motive = &m;
                break;
            }
        static const float kYaw[4] = {180.0f, 90.0f, 0.0f, 270.0f};
        const int dir = std::clamp(static_cast<int>(direction->second), 0, 3);
        const float yaw = kYaw[dir] * kDeg;
        const float sn = std::sin(yaw), cs = std::cos(yaw);
        const float hw = static_cast<float>(motive->w) / 32.0f, hh = static_cast<float>(motive->h) / 32.0f;
        const float depth = 1.0f / 32.0f;
        const bool atlas = motive->ox >= 0;
        const uint32_t texture =
            TextureByPath(atlas ? "textures/painting/kz" : std::string("textures/painting/") + motive->title);
        const uint32_t borderTexture = atlas ? texture : TextureByPath("textures/painting/kz");
        if (!texture)
            return;
        if (in.frustum && !renderer->PackShadowsActive()) {
            const float r = std::max(hw, hh) + 0.75f, x = static_cast<float>(e.pos.x),
                        y = static_cast<float>(e.pos.y), z = static_cast<float>(e.pos.z);
            if (!in.frustum->Visible(x - r, y - r, z - r, x + r, y + r, z + r)) {
                culled++;
                return;
            }
        }
        const glm::dvec3 base(std::floor(in.camera.x), std::floor(in.camera.y), std::floor(in.camera.z));
        const glm::vec3 centre = glm::vec3(e.pos - base);
        const auto world = [&](float x, float y, float z) {
            return centre + glm::vec3(cs * x + sn * z, y, -sn * x + cs * z);
        };
        glm::vec3 lit(1.0f);
        if (in.light) {
            const glm::vec3 front(sn * -1.0f, 0.0f, cs * -1.0f);
            lit = in.light(e.pos + glm::dvec3(front.x * 0.6, 0.0, front.z * 0.6));
        }
        const uint32_t color = PackColor(lit);
        float fu0 = 0, fv0 = 0, fu1 = 1, fv1 = 1;
        float bu0 = 192.0f / 256.0f, bv0 = 0.0f, bu1 = 208.0f / 256.0f, bv1 = 16.0f / 256.0f;
        if (atlas) {
            fu0 = static_cast<float>(motive->ox) / 256.0f;
            fv0 = static_cast<float>(motive->oy) / 256.0f;
            fu1 = static_cast<float>(motive->ox + motive->w) / 256.0f;
            fv1 = static_cast<float>(motive->oy + motive->h) / 256.0f;
        }
        std::array<UiVertex, 4> front;
        std::array<UiVertex, kBorderQuads * 4> border;
        const auto quad = [](UiVertex* out, glm::vec3 p0, glm::vec3 p1, glm::vec3 p2, glm::vec3 p3,
                             uint32_t c, float u0, float v0, float u1, float v1) {
            out[0] = {p0.x, p0.y, p0.z, c, u0, v1};
            out[1] = {p1.x, p1.y, p1.z, c, u1, v1};
            out[2] = {p2.x, p2.y, p2.z, c, u1, v0};
            out[3] = {p3.x, p3.y, p3.z, c, u0, v0};
        };
        quad(front.data(), world(hw, -hh, -depth), world(-hw, -hh, -depth), world(-hw, hh, -depth),
             world(hw, hh, -depth), color, fu0, fv0, fu1, fv1);
        quad(border.data(), world(-hw, -hh, depth), world(hw, -hh, depth), world(hw, hh, depth),
             world(-hw, hh, depth), color, bu0, bv0, bu1, bv1);
        quad(border.data() + 4, world(hw, -hh, depth), world(hw, -hh, -depth), world(hw, hh, -depth),
             world(hw, hh, depth), color, bu0, bv0, bu1, bv1);
        quad(border.data() + 8, world(-hw, -hh, -depth), world(-hw, -hh, depth), world(-hw, hh, depth),
             world(-hw, hh, -depth), color, bu0, bv0, bu1, bv1);
        quad(border.data() + 12, world(-hw, hh, depth), world(hw, hh, depth), world(hw, hh, -depth),
             world(-hw, hh, -depth), color, bu0, bv0, bu1, bv1);
        quad(border.data() + 16, world(-hw, -hh, -depth), world(hw, -hh, -depth), world(hw, -hh, depth),
             world(-hw, -hh, depth), color, bu0, bv0, bu1, bv1);
        glm::mat4 model(1.0f);
        model[3] = glm::vec4(static_cast<float>(base.x), static_cast<float>(base.y),
                             static_cast<float>(base.z), 1.0f);
        const auto submit = [&](std::span<const UiVertex> vertices, uint32_t tex) {
            if (!tex)
                return;
            const auto count = static_cast<uint32_t>(vertices.size());
            const uint32_t mesh =
                renderer->UiCreateFrameMesh(vertices.data(), count, kBothSides.data(), count * 3);
            if (!mesh)
                return;
            pendingMeshes.push_back(mesh);
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = tex;
            std::copy_n(&model[0][0], 16, draw.model);
            draw.premultiplied = false;
            draw.alphaCutoff = 0.1f;
            draw.blend = 0;
            draw.depth = true;
            draw.depthWrite = true;
            draw.emissive = 0;
            draw.shadowOnly = shadowOnlyPass;
            draw.entityType = "minecraft:painting";
            renderer->UiSubmit(UiLayer::World, draw);
        };
        submit(front, texture);
        submit(border, borderTexture);
        drawn++;
    }

    void EntityRenderer::DrawItemFrame(const Entity& e, const FrameIn& in) {
        if (!renderer)
            return;
        const glm::dvec3 delta = e.pos - in.camera;
        if (glm::dot(delta, delta) > 96.0 * 96.0)
            return;

        const glm::ivec2 light = in.lightLevels ? in.lightLevels(e.pos) : glm::ivec2(15, 15);
        float yawDeg = e.yaw + 90.0f;
        if (const auto dir = e.props.find("item_frame_direction"); dir != e.props.end()) {
            static const float kYaw[4] = {180.0f, 90.0f, 0.0f, 270.0f};
            yawDeg = kYaw[std::clamp(static_cast<int>(dir->second), 0, 3)] + 90.0f;
        }
        const float yaw = glm::radians(yawDeg);
        const glm::vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
        const glm::vec3 up{0.0f, 1.0f, 0.0f};
        const glm::vec3 forward = glm::normalize(glm::cross(right, up));
        const auto submit = [&](std::span<const UiVertex> vertices, uint32_t texture, float bias) {
            if (!texture)
                return;
            const uint32_t mesh =
                renderer->UiCreateFrameQuadMesh(vertices.data(), static_cast<uint32_t>(vertices.size()));
            if (!mesh)
                return;
            pendingMeshes.push_back(mesh);
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = texture;
            draw.premultiplied = false;
            draw.alphaCutoff = 0.1f;
            draw.blend = 0;
            draw.depth = true;
            draw.depthWrite = true;
            draw.emissive = 0;
            draw.shadowOnly = shadowOnlyPass;
            draw.entityType = "minecraft:item_frame";
            draw.blockLight = static_cast<int8_t>(std::clamp(light.x, 0, 15));
            draw.skyLight = static_cast<int8_t>(std::clamp(light.y, 0, 15));
            glm::mat4 model(1.0f);
            model[0] = glm::vec4(right, 0.0f);
            model[1] = glm::vec4(up, 0.0f);
            model[2] = glm::vec4(forward, 0.0f);
            model[3] = glm::vec4(glm::vec3(delta) + forward * bias, 1.0f);
            std::copy_n(&model[0][0], 16, draw.model);
            renderer->UiSubmit(UiLayer::World, draw);
        };

        constexpr float outer = 0.5f;
        constexpr float inner = 0.438f;
        constexpr float edge = outer - inner;
        constexpr float plankV0 = 16.0f / 64.0f;
        constexpr float plankV1 = 32.0f / 64.0f;
        const auto quad = [](UiVertex* out, float x0, float y0, float x1, float y1, float u0, float v0,
                             float u1, float v1) {
            out[0] = {x0, y0, 0.0f, 0xffffffffu, u0, v0};
            out[1] = {x1, y0, 0.0f, 0xffffffffu, u1, v0};
            out[2] = {x1, y1, 0.0f, 0xffffffffu, u1, v1};
            out[3] = {x0, y1, 0.0f, 0xffffffffu, u0, v1};
        };
        std::array<UiVertex, 16> frame;
        std::array<UiVertex, 4> front;
        quad(frame.data(), -outer, inner, outer, outer, 0.0f, plankV0, 1.0f, plankV1);
        quad(frame.data() + 4, -outer, -outer, outer, -inner, 0.0f, plankV0, 1.0f, plankV1);
        quad(frame.data() + 8, -outer, -inner, -inner, inner, 0.0f, plankV0, edge, plankV1);
        quad(frame.data() + 12, inner, -inner, outer, inner, 1.0f - edge, plankV0, 1.0f, plankV1);
        quad(front.data(), -inner, -inner, inner, inner, 0.0f, 0.0f, 1.0f, 1.0f);

        const uint32_t frameTexture = TextureByPath("textures/entity/item_frame");
        submit(frame, frameTexture, 0.0025f);

        uint32_t frontTexture = frameTexture;
        bool frontUsesMap = false;
        if (e.mainHand == "minecraft:filled_map" && in.worldMap) {
            if (auto map = in.worldMap(e.mainHandAux)) {
                const uint32_t texture =
                    MapTexture(e.mainHandAux, map->width, map->height, map->pixels, map->revision);
                if (texture) {
                    frontTexture = texture;
                    frontUsesMap = true;
                }
            }
        }

        if (!frontUsesMap) {
            for (auto& v : front) {
                v.v = plankV0 + v.v * (plankV1 - plankV0);
            }
        } else {
            const auto it = e.props.find("item_frame_rotation");
            const float turns = std::clamp(it == e.props.end() ? 0.0f : it->second, 0.0f, 7.0f);
            if (turns != 0.0f) {
                const float angle = -glm::half_pi<float>() * (turns * 0.5f);
                const float c = std::cos(angle), s = std::sin(angle);
                for (auto& v : front) {
                    const float x = v.x, y = v.y;
                    v.x = x * c - y * s;
                    v.y = x * s + y * c;
                }
            }
        }

        submit(front, frontTexture, 0.005f);
        drawn++;
    }

    uint32_t EntityRenderer::MapTexture(int64_t id, int width, int height,
                                        const std::vector<uint32_t>& pixels, uint64_t revision) {
        if (!renderer || width <= 0 || height <= 0 || static_cast<size_t>(width) * height != pixels.size())
            return 0;
        auto& cache = mapTextures[id];
        const bool sameSize = cache.width == width && cache.height == height;
        if (cache.texture && sameSize && cache.revision == revision)
            return cache.texture;
        std::vector<uint8_t> rgba(pixels.size() * 4);
        for (size_t i = 0; i < pixels.size(); ++i) {
            const uint32_t argb = pixels[i];
            rgba[i * 4 + 0] = static_cast<uint8_t>(argb >> 16);
            rgba[i * 4 + 1] = static_cast<uint8_t>(argb >> 8);
            rgba[i * 4 + 2] = static_cast<uint8_t>(argb);
            rgba[i * 4 + 3] = static_cast<uint8_t>(argb >> 24);
        }
        if (cache.texture && (!sameSize || !renderer->UiUpdateTexture(cache.texture, 0, 0, width, height,
                                                                      rgba.data(), width * 4))) {
            renderer->UiDestroyTexture(cache.texture);
            cache.texture = 0;
        }
        if (!cache.texture)
            cache.texture = renderer->UiCreateTexture(width, height, rgba.data(), false);
        cache.revision = revision;
        cache.width = width;
        cache.height = height;
        return cache.texture;
    }

    void EntityRenderer::DrawMovingBlock(const BlockEntityDraw& d, const FrameIn& in) {
        const glm::dvec3 centre = BlockEntityCentre(d);
        const glm::vec3 lo(d.origin), hi(d.origin + 1.0);
        if (!itemRenderer || (in.frustum && !in.frustum->Visible(lo.x, lo.y, lo.z, hi.x, hi.y, hi.z)))
            return;
        ui::HudItem item;
        item.name = palette.Name(d.block);
        item.blockRuntimeId = static_cast<uint32_t>(BlockPalette::Instance().RuntimeId(d.block));
        item.count = 1;
        SetPackLightAt(centre, in);
        itemRenderer->SetTerrainFaces(in.terrainFaces);
        itemRenderer->DrawWorldBlock(item, glm::translate(glm::mat4(1.0f), glm::vec3(d.origin)),
                                     in.light ? in.light(centre) : glm::vec3(1.0f));
        itemRenderer->SetTerrainFaces({});
        itemRenderer->SetPackLight(-1, -1);
    }

    // Fifteen sheets of stars lie below each other under the portal, turned and moving on their own. The
    // deeper a sheet, the darker it is and the less it moves with the camera.
    void EntityRenderer::DrawEndPortals(const std::vector<BlockEntityDraw>& draws, const FrameIn& in) {
        constexpr double kHeight = 0.75, kPeriod = 700.0;
        constexpr int kSheets = 16;
        struct Corner {
            double x, z;
        };
        constexpr Corner kCorners[4] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
        std::vector<glm::dvec3> portals;
        for (const BlockEntityDraw& d : draws) {
            const glm::vec3 lo(d.origin), hi(d.origin + 1.0);
            if (d.kind == BlockEntityDraw::Kind::EndPortal && in.camera.y > d.origin.y + kHeight &&
                (!in.frustum || in.frustum->Visible(lo.x, lo.y, lo.z, hi.x, hi.y, hi.z)))
                portals.push_back(d.origin);
        }
        if (portals.empty())
            return;
        uint32_t& sky = textures["end portal stars"];
        if (!sky) {
            Texture stars, colors;
            if (!uiAssets.Image("textures/entity/end_portal", stars) || stars.width <= 0)
                return;
            sky = renderer->UiCreateTexture(stars.width, stars.height, stars.pixels.data(), true, true);
            const bool own = uiAssets.Image("textures/environment/end_portal_colors", colors) &&
                             colors.pixels.size() >= static_cast<size_t>(kSheets) * 4;
            for (size_t i = 0; i < endPortalColors.size(); ++i)
                endPortalColors[i] = own ? glm::vec3(colors.pixels[i * 4], colors.pixels[i * 4 + 1],
                                                     colors.pixels[i * 4 + 2]) /
                                               255.0f
                                         : glm::vec3(0.35f, 0.65f, 0.75f);
        }
        if (!sky)
            return;
        const double drift = std::fmod(in.time, kPeriod) / kPeriod;
        std::vector<UiVertex> vertices;
        std::vector<uint32_t> indices;
        for (int sheet = 1; sheet < kSheets; ++sheet) {
            const double depth = kSheets - sheet, scale = sheet == 1 ? 0.5 : 0.0625;
            const double angle = glm::radians(std::fmod((sheet * sheet * 4321.0 + sheet * 9.0) * 2.0, 360.0));
            const double cosine = std::cos(angle), sine = std::sin(angle);
            const glm::vec3 tint =
                endPortalColors[static_cast<size_t>(sheet)] / static_cast<float>(depth + 1);
            const uint32_t color = PackColor(tint);
            vertices.clear();
            indices.clear();
            for (const glm::dvec3& at : portals) {
                const double plane = at.y + kHeight, above = std::max(0.05, in.camera.y - plane);
                glm::dvec2 whole(0.0);
                const auto first = static_cast<uint32_t>(vertices.size());
                for (int i = 0; i < 4; ++i) {
                    const glm::dvec2 point(at.x + kCorners[i].x, at.z + kCorners[i].z);
                    // Where the look through this corner meets the sheet.
                    const glm::dvec2 met =
                        point + (point - glm::dvec2(in.camera.x, in.camera.z)) * (depth / above) - 0.5;
                    glm::dvec2 uv =
                        (glm::dvec2(met.x * cosine - met.y * sine, met.x * sine + met.y * cosine) + 0.5) *
                            scale +
                        glm::dvec2(0.0, drift);
                    if (i == 0)
                        whole = glm::floor(uv);
                    uv -= whole;
                    vertices.push_back({static_cast<float>(point.x), static_cast<float>(plane + 0.001),
                                        static_cast<float>(point.y), color, static_cast<float>(uv.x),
                                        static_cast<float>(uv.y)});
                }
                for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                    indices.push_back(first + i);
            }
            const uint32_t mesh =
                renderer->UiCreateFrameMesh(vertices.data(), static_cast<uint32_t>(vertices.size()),
                                            indices.data(), static_cast<uint32_t>(indices.size()));
            if (!mesh)
                return;
            pendingMeshes.push_back(mesh);
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = sky;
            draw.premultiplied = false;
            draw.blend = 2;
            draw.depth = true;
            draw.depthWrite = false;
            draw.blockLight = draw.skyLight = 15;
            draw.shadowOnly = shadowOnlyPass;
            draw.blockEntity = "minecraft:end_portal";
            renderer->UiSubmit(UiLayer::World, draw);
        }
    }

    // Four sides that turn slowly while their light runs up. Far away the beam gets wider, so that it
    // stays visible.
    void EntityRenderer::DrawBeacons(const std::vector<BlockEntityDraw>& draws, const FrameIn& in) {
        constexpr double kRadius = 0.2, kWidensAfter = 96.0, kTicks = 20.0;
        constexpr double kTurn = -0.0375, kRise = 0.05;
        const double ticks = in.time * kTicks;
        const double spin = std::fmod(ticks * kTurn, glm::two_pi<double>());
        const auto rise = static_cast<float>(std::fmod(ticks * kRise, 1.0));
        std::vector<UiVertex> vertices;
        std::vector<uint32_t> indices;
        for (const BlockEntityDraw& d : draws) {
            if (d.kind != BlockEntityDraw::Kind::Beacon)
                continue;
            const glm::dvec2 middle(d.origin.x + 0.5, d.origin.z + 0.5);
            const double away = glm::distance(middle, glm::dvec2(in.camera.x, in.camera.z));
            const double radius = kRadius * std::max(1.0, away / kWidensAfter);
            glm::dvec2 corners[4];
            for (int i = 0; i < 4; ++i) {
                const double angle = spin + glm::quarter_pi<double>() * (2 * i + 1);
                corners[i] = middle + glm::dvec2(std::cos(angle), std::sin(angle)) * radius;
            }
            double bottom = d.origin.y;
            for (const BeamSegment& segment : d.beam) {
                const double top = bottom + segment.height;
                const glm::vec3 lo(middle.x - radius, bottom, middle.y - radius),
                    hi(middle.x + radius, top, middle.y + radius);
                if (!in.frustum || in.frustum->Visible(lo.x, lo.y, lo.z, hi.x, hi.y, hi.z)) {
                    const uint32_t color = PackColor({segment.color[0], segment.color[1], segment.color[2]});
                    const auto height = static_cast<float>(segment.height);
                    for (int i = 0; i < 4; ++i) {
                        const glm::dvec2 &one = corners[i], &next = corners[(i + 1) % 4];
                        const auto first = static_cast<uint32_t>(vertices.size());
                        const auto add = [&](const glm::dvec2& at, double y, float u, float v) {
                            vertices.push_back({static_cast<float>(at.x), static_cast<float>(y),
                                                static_cast<float>(at.y), color, u, v + rise});
                        };
                        add(one, bottom, 0, height);
                        add(next, bottom, 1, height);
                        add(next, top, 1, 0);
                        add(one, top, 0, 0);
                        for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
                            indices.push_back(first + index);
                    }
                }
                bottom = top;
            }
        }
        if (vertices.empty())
            return;
        uint32_t& light = textures["beacon beam"];
        if (!light) {
            Texture picture;
            if (!uiAssets.Image("textures/entity/beacon_beam", picture) || picture.width <= 0)
                return;
            light =
                renderer->UiCreateTexture(picture.width, picture.height, picture.pixels.data(), false, true);
            if (!light)
                return;
        }
        const uint32_t mesh =
            renderer->UiCreateFrameMesh(vertices.data(), static_cast<uint32_t>(vertices.size()),
                                        indices.data(), static_cast<uint32_t>(indices.size()));
        if (!mesh)
            return;
        pendingMeshes.push_back(mesh);
        UiDraw draw;
        draw.mesh = mesh;
        draw.texture = light;
        draw.premultiplied = false;
        draw.depth = true;
        draw.depthWrite = true;
        draw.blockLight = draw.skyLight = 15;
        draw.shadowOnly = shadowOnlyPass;
        draw.packKind = UiDraw::PackKind::BeaconBeam;
        draw.blockEntity = "minecraft:beacon";
        renderer->UiSubmit(UiLayer::World, draw);
    }

    void EntityRenderer::RenderBlockEntities(const std::vector<BlockEntityDraw>& draws, const FrameIn& in,
                                             const MenuScene* menu) {
        BlockEntityPieces& pieces = menu ? menuBlockEntityPieces : blockEntityPieces;
        if (in.pluginCull)
            in.pluginCull->blocks.clear();
        if (!renderer)
            return;
        if (draws.empty()) {
            pieces = {};
            return;
        }
        if (uiAssets.VanillaRoot().empty())
            return;
        ui::SyncFontTexture(*renderer, font, fontSync);
        fontTexture = fontSync.handle;
        const bool packLit = renderer->JavaPackDrawing() && !menu;
        BlockEntityScene scene;
        scene.camera = in.camera;
        scene.frustum = in.frustum;
        scene.sectionReached = in.sectionReached;
        scene.light = in.light;
        scene.lightLevels = in.lightLevels;
        scene.packLit = packLit;
        scene.bedrockStyle = in.bedrockStyle;
        scene.font = &font;
        scene.signTextAvailable = fontTexture != 0 && !(in.pluginCull && !in.pluginCull->signText);
        scene.pluginCull = in.pluginCull;
        if (!menu) {
            for (const BlockEntityDraw& d : draws)
                if (d.kind == BlockEntityDraw::Kind::MovingBlock)
                    DrawMovingBlock(d, in);
            DrawEndPortals(draws, in);
            DrawBeacons(draws, in);
        }
        const BlockEntityBatches& batches = BuildBlockEntityBatches(draws, scene, pieces);
        // Signs may have drawn glyphs for the first time.
        ui::SyncFontTexture(*renderer, font, fontSync);

        const auto submit = [&](const MeshBatch& batch, uint32_t texture, float cutoff,
                                const char* blockEntity, bool textBe = false) {
            if (batch.vertices.empty() || !texture)
                return;
            const uint32_t mesh = renderer->UiCreateFrameMesh(
                batch.vertices.data(), static_cast<uint32_t>(batch.vertices.size()), batch.indices.data(),
                static_cast<uint32_t>(batch.indices.size()));
            if (!mesh)
                return;
            pendingMeshes.push_back(mesh);
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = texture;
            draw.premultiplied = false;
            const bool overlay = cutoff < 0.0f;
            draw.alphaCutoff = overlay ? 0.004f : cutoff;
            draw.blend = overlay ? 1 : 0;
            draw.depth = true;
            draw.depthWrite = !overlay;
            draw.emissive = 0;
            draw.shadowOnly = shadowOnlyPass;
            draw.blockEntity = blockEntity;
            if (textBe)
                draw.packKind = UiDraw::PackKind::BlockText;
            if (packLit)
                draw.vertexLight = batch.light.data();
            if (menu) {
                const glm::mat4 model = glm::translate(menu->toScreen, glm::vec3(-menu->origin));
                std::copy_n(&model[0][0], 16, draw.model);
                draw.material = DrawMaterial::Entity;
                draw.scissor = true;
                std::ranges::copy(menu->clip, draw.scissorRect);
            }
            renderer->UiSubmit(menu ? menu->layer : UiLayer::World, draw);
        };
        for (const auto& [texture, batch] : batches.models)
            if (!batch.overlay)
                submit(batch, TextureByPath(texture), 0.1f, batch.block);
        for (const auto& [texture, batch] : batches.models)
            if (batch.overlay)
                submit(batch, TextureByPath(texture), -1.0f, batch.block);
        for (const auto& [color, batch] : batches.beds)
            submit(batch, TextureByPath(BedTextureName(color)), 0.0f, BedBlockName(color));
        submit(batches.text, fontTexture, 0.1f, "minecraft:oak_sign", true);
    }
}
