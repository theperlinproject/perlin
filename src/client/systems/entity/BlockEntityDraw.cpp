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

    uint32_t EntityRenderer::TextureByPath(const std::string& path) {
        auto it = textures.find(path);
        if (it == textures.end()) {
            Texture t;
            uint32_t id = 0;
            bool loaded = uiAssets.Image(path, t);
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
        std::vector<UiVertex> front, border;
        std::vector<uint32_t> fi, bi;
        const auto quad = [](std::vector<UiVertex>& vv, std::vector<uint32_t>& ii, glm::vec3 p0, glm::vec3 p1,
                             glm::vec3 p2, glm::vec3 p3, uint32_t c, float u0, float v0, float u1, float v1) {
            const uint32_t i0 = static_cast<uint32_t>(vv.size());
            vv.push_back({p0.x, p0.y, p0.z, c, u0, v1});
            vv.push_back({p1.x, p1.y, p1.z, c, u1, v1});
            vv.push_back({p2.x, p2.y, p2.z, c, u1, v0});
            vv.push_back({p3.x, p3.y, p3.z, c, u0, v0});
            for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u, 0u, 2u, 1u, 0u, 3u, 2u})
                ii.push_back(i0 + k);
        };
        quad(front, fi, world(hw, -hh, -depth), world(-hw, -hh, -depth), world(-hw, hh, -depth),
             world(hw, hh, -depth), color, fu0, fv0, fu1, fv1);
        quad(border, bi, world(-hw, -hh, depth), world(hw, -hh, depth), world(hw, hh, depth),
             world(-hw, hh, depth), color, bu0, bv0, bu1, bv1);
        quad(border, bi, world(hw, -hh, depth), world(hw, -hh, -depth), world(hw, hh, -depth),
             world(hw, hh, depth), color, bu0, bv0, bu1, bv1);
        quad(border, bi, world(-hw, -hh, -depth), world(-hw, -hh, depth), world(-hw, hh, depth),
             world(-hw, hh, -depth), color, bu0, bv0, bu1, bv1);
        quad(border, bi, world(-hw, hh, depth), world(hw, hh, depth), world(hw, hh, -depth),
             world(-hw, hh, -depth), color, bu0, bv0, bu1, bv1);
        quad(border, bi, world(-hw, -hh, -depth), world(hw, -hh, -depth), world(hw, -hh, depth),
             world(-hw, -hh, depth), color, bu0, bv0, bu1, bv1);
        glm::mat4 model(1.0f);
        model[3] = glm::vec4(static_cast<float>(base.x), static_cast<float>(base.y),
                             static_cast<float>(base.z), 1.0f);
        const auto submit = [&](std::vector<UiVertex>& vv, std::vector<uint32_t>& ii, uint32_t tex) {
            if (!tex || vv.empty())
                return;
            const uint32_t mesh = renderer->UiCreateFrameMesh(vv.data(), static_cast<uint32_t>(vv.size()),
                                                              ii.data(), static_cast<uint32_t>(ii.size()));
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
        submit(front, fi, texture);
        submit(border, bi, borderTexture);
        drawn++;
    }

    void EntityRenderer::DrawItemFrame(const Entity& e, const FrameIn& in) {
        if (!renderer)
            return;
        const glm::dvec3 delta = e.pos - in.camera;
        if (glm::dot(delta, delta) > 96.0 * 96.0)
            return;

        auto submit = [&](std::vector<UiVertex>& batch, uint32_t texture, float bias = 0.0f) {
            if (!texture || batch.empty())
                return;
            std::vector<uint32_t> indices(batch.size());
            for (uint32_t i = 0; i < indices.size(); ++i)
                indices[i] = i;
            const uint32_t mesh =
                renderer->UiCreateFrameMesh(batch.data(), static_cast<uint32_t>(batch.size()), indices.data(),
                                            static_cast<uint32_t>(indices.size()));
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
            const glm::ivec2 light = in.lightLevels ? in.lightLevels(e.pos) : glm::ivec2(15, 15);
            draw.blockLight = static_cast<int8_t>(std::clamp(light.x, 0, 15));
            draw.skyLight = static_cast<int8_t>(std::clamp(light.y, 0, 15));
            float yawDeg = e.yaw + 90.0f;
            if (const auto dir = e.props.find("item_frame_direction"); dir != e.props.end()) {
                static const float kYaw[4] = {180.0f, 90.0f, 0.0f, 270.0f};
                yawDeg = kYaw[std::clamp(static_cast<int>(dir->second), 0, 3)] + 90.0f;
            }
            const float yaw = glm::radians(yawDeg);
            const glm::vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
            const glm::vec3 up{0.0f, 1.0f, 0.0f};
            const glm::vec3 forward = glm::normalize(glm::cross(right, up));
            glm::mat4 model(1.0f);
            model[0] = glm::vec4(right, 0.0f);
            model[1] = glm::vec4(up, 0.0f);
            model[2] = glm::vec4(forward, 0.0f);
            model[3] = glm::vec4(glm::vec3(delta) + forward * bias, 1.0f);
            std::copy_n(&model[0][0], 16, draw.model);
            renderer->UiSubmit(UiLayer::World, draw);
        };

        auto pushQuad = [&](std::vector<UiVertex>& out, float x0, float y0, float x1, float y1, float u0,
                            float v0, float u1, float v1, uint32_t color = 0xffffffffu) {
            out.push_back({x0, y0, 0.0f, color, u0, v0});
            out.push_back({x1, y0, 0.0f, color, u1, v0});
            out.push_back({x1, y1, 0.0f, color, u1, v1});
            out.push_back({x0, y0, 0.0f, color, u0, v0});
            out.push_back({x1, y1, 0.0f, color, u1, v1});
            out.push_back({x0, y1, 0.0f, color, u0, v1});
        };

        const float outer = 0.5f;
        const float inner = 0.438f;
        const float edge = outer - inner;
        const float plankV0 = 16.0f / 64.0f;
        const float plankV1 = 32.0f / 64.0f;
        std::vector<UiVertex> frame, front;
        pushQuad(frame, -outer, inner, outer, outer, 0.0f, plankV0, 1.0f, plankV1);
        pushQuad(frame, -outer, -outer, outer, -inner, 0.0f, plankV0, 1.0f, plankV1);
        pushQuad(frame, -outer, -inner, -inner, inner, 0.0f, plankV0, edge, plankV1);
        pushQuad(frame, inner, -inner, outer, inner, 1.0f - edge, plankV0, 1.0f, plankV1);
        pushQuad(front, -inner, -inner, inner, inner, 0.0f, 0.0f, 1.0f, 1.0f);

        const uint32_t frameTexture = TextureByPath("textures/entity/item_frame");
        submit(frame, frameTexture, 0.0025f);

        uint32_t frontTexture = frameTexture;
        bool frontUsesMap = false;
        if (e.mainHand == "minecraft:filled_map" && in.worldMap) {
            if (auto map = in.worldMap(e.mainHandAux)) {
                auto& cache = mapTextures[e.mainHandAux];
                const size_t pixelCount =
                    static_cast<size_t>(std::max(0, map->width)) * std::max(0, map->height);
                if (pixelCount == map->pixels.size()) {
                    if (cache.revision != map->revision || cache.width != map->width ||
                        cache.height != map->height || !cache.texture) {
                        std::vector<uint8_t> rgba(pixelCount * 4);
                        for (size_t i = 0; i < pixelCount; ++i) {
                            const uint32_t argb = map->pixels[i];
                            rgba[i * 4 + 0] = static_cast<uint8_t>((argb >> 16) & 0xff);
                            rgba[i * 4 + 1] = static_cast<uint8_t>((argb >> 8) & 0xff);
                            rgba[i * 4 + 2] = static_cast<uint8_t>(argb & 0xff);
                            rgba[i * 4 + 3] = static_cast<uint8_t>((argb >> 24) & 0xff);
                        }
                        if (!cache.texture)
                            cache.texture =
                                renderer->UiCreateTexture(map->width, map->height, rgba.data(), false);
                        else if (!renderer->UiUpdateTexture(cache.texture, 0, 0, map->width, map->height,
                                                            rgba.data(), map->width * 4)) {
                            renderer->UiDestroyTexture(cache.texture);
                            cache.texture =
                                renderer->UiCreateTexture(map->width, map->height, rgba.data(), false);
                        }
                        cache.revision = map->revision;
                        cache.width = map->width;
                        cache.height = map->height;
                    }
                    if (cache.texture) {
                        frontTexture = cache.texture;
                        frontUsesMap = true;
                    }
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

    void EntityRenderer::RenderBlockEntities(const std::vector<BlockEntityDraw>& draws, const FrameIn& in) {
        if (!renderer || draws.empty())
            return;
        if (uiAssets.VanillaRoot().empty())
            return;
        ui::McFont& font = ui::McFont::Instance();
        ui::SyncFontTexture(*renderer, font, fontSync, false);
        fontTexture = fontSync.handle;
        const bool packLit = renderer->JavaPackDrawing();
        BlockEntityScene scene;
        scene.camera = in.camera;
        scene.frustum = in.frustum;
        scene.sectionReached = in.sectionReached;
        scene.light = in.light;
        scene.lightLevels = in.lightLevels;
        scene.packLit = packLit;
        scene.font = &font;
        scene.signTextAvailable = fontTexture != 0;
        BlockEntityBatches batches = BuildBlockEntityBatches(draws, scene);

        const auto submit = [&](MeshBatch& batch, uint32_t texture, float cutoff, const char* blockEntity,
                                bool textBe = false) {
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
            renderer->UiSubmit(UiLayer::World, draw);
        };
        for (auto& [texture, batch] : batches.skulls)
            if (!batch.overlay)
                submit(batch, TextureByPath(texture), 0.1f, SkullBlockName(texture));
        for (auto& [texture, batch] : batches.skulls)
            if (batch.overlay)
                submit(batch, TextureByPath(texture), -1.0f, SkullBlockName(texture));
        for (auto& [color, batch] : batches.beds)
            submit(batch, TextureByPath(BedTextureName(color)), 0.0f, BedBlockName(color));
        submit(batches.text, fontTexture, 0.1f, "minecraft:oak_sign", true);
    }
}
