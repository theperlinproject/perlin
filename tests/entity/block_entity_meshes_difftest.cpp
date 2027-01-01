#include "client/systems/entity/BlockEntityMeshes.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"

#include <gtest/gtest.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <random>

namespace perlin::entity::orig {
    namespace {
        struct BedCube {
            float o[3], s[3], uv[2];
        };

        struct WrappedLine {
            std::string text;
        };

        std::vector<std::string> WrapSignText(const std::string& text, float maxWidth, int maxLines) {
            ui::McFont& font = ui::McFont::Instance();
            std::vector<std::string> lines;
            for (size_t start = 0;;) {
                const size_t nl = text.find('\n', start);
                std::string row =
                    text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
                while (!row.empty() && font.Width(row) > maxWidth) {
                    size_t cut = row.size();
                    while (cut > 1 && font.Width(row.substr(0, cut)) > maxWidth)
                        cut--;
                    const size_t space = row.rfind(' ', cut);
                    size_t take = space != std::string::npos && space > 0 ? space : cut;
                    lines.push_back(row.substr(0, take));
                    row.erase(0, take);
                    while (!row.empty() && row[0] == ' ')
                        row.erase(0, 1);
                }
                lines.push_back(row);
                if (nl == std::string::npos)
                    break;
                start = nl + 1;
            }
            if (static_cast<int>(lines.size()) > maxLines)
                lines.resize(static_cast<size_t>(maxLines));
            return lines;
        }

        struct SkullPart {
            int parent;
            glm::vec3 offset, rotation;
            float scale;
        };
        struct SkullBox {
            int part;
            float x, y, z, w, h, d, u, v, grow;
            bool mirror;
        };
        struct SkullModelDef {
            const char* texture;
            float texW, texH;
            std::vector<SkullPart> parts;
            std::vector<SkullBox> boxes;
            int flagPart = -1;
            int lidPart = -1;
        };

        const SkullModelDef& SkullModelFor(int kind) {
            static const std::vector<SkullModelDef> models = [] {
                std::vector<SkullModelDef> m(7);
                const auto plain = [](const char* tex, float tw, float th, bool hat) {
                    SkullModelDef d{tex,
                                    tw,
                                    th,
                                    {{-1, glm::vec3(0.0f), glm::vec3(0.0f), 1.0f}},
                                    {{0, -4, -8, -4, 8, 8, 8, 0, 0, 0, false}}};
                    if (hat)
                        d.boxes.push_back({0, -4, -8, -4, 8, 8, 8, 32, 0, 0.25f, false});
                    return d;
                };
                m[0] = plain("textures/entity/skeleton/skeleton", 64, 32, false);
                m[1] = plain("textures/entity/skeleton/wither_skeleton", 64, 32, false);
                m[2] = plain("textures/entity/zombie/zombie", 64, 32, true);
                m[3] = plain("textures/entity/steve", 64, 64, true);
                m[4] = plain("textures/entity/creeper/creeper", 64, 32, false);
                m[5] = SkullModelDef{"textures/entity/dragon/dragon",
                                     256,
                                     256,
                                     {{-1, glm::vec3(0.0f, -7.986666f, 0.0f), glm::vec3(0.0f), 0.75f},
                                      {0, glm::vec3(0.0f, 4.0f, -8.0f), glm::vec3(0.2f, 0.0f, 0.0f), 1.0f}},
                                     {{0, -6, -1, -24, 12, 5, 16, 176, 44, 0, false},
                                      {0, -8, -8, -10, 16, 16, 16, 112, 30, 0, false},
                                      {0, -5, -12, -4, 2, 4, 6, 0, 0, 0, true},
                                      {0, -5, -3, -22, 2, 2, 4, 112, 0, 0, true},
                                      {0, 3, -12, -4, 2, 4, 6, 0, 0, 0, false},
                                      {0, 3, -3, -22, 2, 2, 4, 112, 0, 0, false},
                                      {1, -6, 0, -16, 12, 4, 16, 176, 65, 0, false}}};
                m[6] = SkullModelDef{"textures/entity/piglin/piglin",
                                     64,
                                     64,
                                     {{-1, glm::vec3(0.0f), glm::vec3(0.0f), 1.0f},
                                      {0, glm::vec3(4.5f, -6.0f, 0.0f), glm::vec3(0.0f, 0.0f, -0.7f), 1.0f},
                                      {0, glm::vec3(-4.5f, -6.0f, 0.0f), glm::vec3(0.0f, 0.0f, 0.7f), 1.0f}},
                                     {{0, -5, -8, -4, 10, 8, 8, 0, 0, 0, false},
                                      {0, -2, -4, -5, 4, 4, 1, 31, 1, 0, false},
                                      {0, 2, -2, -5, 1, 2, 1, 2, 4, 0, false},
                                      {0, -3, -2, -5, 1, 2, 1, 2, 0, 0, false},
                                      {1, 0, 0, -2, 1, 5, 4, 51, 6, 0, false},
                                      {2, -1, 0, -2, 1, 5, 4, 39, 6, 0, false}}};
                static const char* const kCopper[] = {"textures/entity/copper_golem/copper_golem",
                                                      "textures/entity/copper_golem/copper_golem_exposed",
                                                      "textures/entity/copper_golem/copper_golem_weathered",
                                                      "textures/entity/copper_golem/copper_golem_oxidized"};
                for (const char* tex : kCopper)
                    m.push_back(SkullModelDef{tex,
                                              64,
                                              64,
                                              {{-1, glm::vec3(0.0f), glm::vec3(0.0f), 1.0f},
                                               {0, glm::vec3(0.0f, -5.0f, 0.0f), glm::vec3(0.0f), 1.0f},
                                               {1, glm::vec3(0.0f, -6.0f, 0.0f), glm::vec3(0.0f), 1.0f},
                                               {1, glm::vec3(-4.0f, -6.0f, 0.0f), glm::vec3(0.0f), 1.0f},
                                               {1, glm::vec3(4.0f, -6.0f, 0.0f), glm::vec3(0.0f), 1.0f},
                                               {0, glm::vec3(0.0f, -5.0f, 0.0f), glm::vec3(0.0f), 1.0f}},
                                              {{1, -4, -6, -3, 8, 6, 6, 0, 15, 0, false},
                                               {2, -4, -5, -5, 8, 5, 10, 0, 0, 0.015f, false},
                                               {2, -1, -2, -6, 2, 3, 2, 56, 0, 0, false},
                                               {2, -1, -9, -1, 2, 4, 2, 37, 8, -0.015f, false},
                                               {2, -2, -13, -2, 4, 4, 4, 37, 0, -0.015f, false},
                                               {3, -3, -1, -2, 3, 10, 4, 36, 16, 0, false},
                                               {4, 0, -1, -2, 3, 10, 4, 50, 16, 0, false},
                                               {5, -4, 0, -2, 4, 5, 4, 0, 27, 0, false},
                                               {5, 0, 0, -2, 4, 5, 4, 16, 27, 0, false}}});
                m.push_back(SkullModelDef{"textures/blocks/conduit_base",
                                          24,
                                          12,
                                          {{-1, glm::vec3(0.0f, -8.0f, 0.0f), glm::vec3(0.0f), 1.0f}},
                                          {{0, -3, -3, -3, 6, 6, 6, 0, 0, 0, false}}});
                m.push_back(SkullModelDef{"textures/entity/banner/banner_base",
                                          64,
                                          64,
                                          {{-1, glm::vec3(0.0f), glm::vec3(0.0f), 2.0f / 3.0f},
                                           {0, glm::vec3(0.0f, -44.0f, 0.0f), glm::vec3(0.0f), 1.0f}},
                                          {{0, -1, -42, -1, 2, 42, 2, 44, 0, 0, false},
                                           {0, -10, -44, -1, 20, 2, 2, 0, 42, 0, false},
                                           {1, -10, 0, -2, 20, 40, 1, 0, 0, 0, false}},
                                          1});
                m.push_back(SkullModelDef{"textures/entity/banner/banner_base",
                                          64,
                                          64,
                                          {{-1, glm::vec3(0.0f), glm::vec3(0.0f), 2.0f / 3.0f},
                                           {0, glm::vec3(0.0f, -20.5f, 10.5f), glm::vec3(0.0f), 1.0f}},
                                          {{0, -10, -20.5f, 9.5f, 20, 2, 2, 0, 42, 0, false},
                                           {1, -10, 0, -2, 20, 40, 1, 0, 0, 0, false}},
                                          1});
                const auto chest = [](const char* tex, bool large) {
                    const float w = large ? 30.0f : 14.0f;
                    SkullModelDef d{tex,
                                    large ? 128.0f : 64.0f,
                                    64.0f,
                                    {{-1, glm::vec3(0.0f), glm::vec3(0.0f), 1.0f},
                                     {0, glm::vec3(-7.0f, -9.0f, 7.0f), glm::vec3(0.0f), 1.0f}},
                                    {{0, -7, -10, -7, w, 10, 14, 0, 19, 0, false},
                                     {1, 0, -5, -14, w, 5, 14, 0, 0, 0, false},
                                     {1, large ? 14.0f : 6.0f, -2, -15, 2, 4, 1, 0, 0, 0, false}}};
                    d.lidPart = 1;
                    return d;
                };
                for (const char* tex :
                     {"textures/entity/chest/normal", "textures/entity/chest/trapped",
                      "textures/entity/chest/ender", "textures/entity/chest/copper_default",
                      "textures/entity/chest/copper_exposed", "textures/entity/chest/copper_weathered",
                      "textures/entity/chest/copper_oxidized"})
                    m.push_back(chest(tex, false));
                for (const char* tex :
                     {"textures/entity/chest/double_normal", "textures/entity/chest/trapped_double",
                      "textures/entity/chest/copper_default_double",
                      "textures/entity/chest/copper_exposed_double",
                      "textures/entity/chest/copper_weathered_double",
                      "textures/entity/chest/copper_oxidized_double"})
                    m.push_back(chest(tex, true));
                return m;
            }();
            return models[static_cast<size_t>(std::clamp(kind, 0, static_cast<int>(models.size()) - 1))];
        }

        glm::mat4 SkullPartMatrix(const SkullModelDef& def, int part, float flagXRot = 0.0f) {
            if (part < 0)
                return glm::mat4(1.0f);
            const SkullPart& p = def.parts[static_cast<size_t>(part)];
            glm::mat4 m = SkullPartMatrix(def, p.parent, flagXRot);
            m = glm::translate(m, p.offset);
            m = glm::rotate(m, p.rotation.z, glm::vec3(0, 0, 1));
            m = glm::rotate(m, p.rotation.y, glm::vec3(0, 1, 0));
            m = glm::rotate(m, p.rotation.x + (part == def.flagPart || part == def.lidPart ? flagXRot : 0.0f),
                            glm::vec3(1, 0, 0));
            return glm::scale(m, glm::vec3(p.scale));
        }
    }

    struct SkullBatch {
        std::vector<UiVertex> v;
        std::vector<uint32_t> i;
        bool overlay = false;
    };
    struct Result {
        std::unordered_map<int, std::pair<std::vector<UiVertex>, std::vector<uint32_t>>> beds;
        std::map<std::string, SkullBatch> skulls;
        std::pair<std::vector<UiVertex>, std::vector<uint32_t>> text;
        std::vector<int> bedOrder;
        std::unordered_map<const std::vector<UiVertex>*, std::vector<int8_t>> light;
    };

    Result Run(const std::vector<BlockEntityDraw>& draws, const BlockEntityScene& in, uint32_t fontTexture) {
        const bool packLit = in.packLit;
        ui::McFont& font = ui::McFont::Instance();
        Result res;
        auto& batchLight = res.light;
        glm::ivec2 curLevels(-1, -1);
        const auto syncLight = [&](const std::vector<UiVertex>& vv) {
            std::vector<int8_t>& l = batchLight[&vv];
            while (l.size() < vv.size() * 2) {
                l.push_back(static_cast<int8_t>(curLevels.x));
                l.push_back(static_cast<int8_t>(curLevels.y));
            }
        };
        auto& beds = res.beds;
        auto& skulls = res.skulls;
        auto& text = res.text;
        const double maxDist = 64.0;
        const auto syncAll = [&] {
            if (!packLit)
                return;
            for (auto& [c, b] : beds)
                syncLight(b.first);
            for (auto& [t, b] : skulls)
                syncLight(b.v);
            syncLight(text.first);
        };
        for (const BlockEntityDraw& d : draws) {
            syncAll();
            const glm::dvec3 centre = d.origin + glm::dvec3(0.5, 0.5, 0.5);
            const glm::dvec3 delta = centre - in.camera;
            const double dist2 = glm::dot(delta, delta);
            if (dist2 > maxDist * maxDist)
                continue;
            if (in.frustum &&
                !in.frustum->Visible(
                    static_cast<float>(d.origin.x) - 1.0f, static_cast<float>(d.origin.y) - 0.5f,
                    static_cast<float>(d.origin.z) - 1.0f, static_cast<float>(d.origin.x) + 2.0f,
                    static_cast<float>(d.origin.y) + 1.5f, static_cast<float>(d.origin.z) + 2.0f))
                continue;
            if (in.sectionReached && !in.sectionReached(static_cast<int>(std::floor(d.origin.x)) >> 4,
                                                        static_cast<int>(std::floor(d.origin.y)) >> 4,
                                                        static_cast<int>(std::floor(d.origin.z)) >> 4))
                continue;
            glm::vec3 light(1.0f);
            if (packLit) {
                curLevels = in.lightLevels ? in.lightLevels(centre) : glm::ivec2(-1, -1);
            } else if (in.light) {
                light = in.light(centre);
            }
            const float ryRad = d.yaw * kDeg;
            const float cs = std::cos(ryRad), sn = std::sin(ryRad);
            const auto rotate = [&](float lx, float lz, float& ox, float& oz) {
                const float dx = lx - 0.5f, dz = lz - 0.5f;
                ox = 0.5f + dx * cs - dz * sn;
                oz = 0.5f + dx * sn + dz * cs;
            };
            const glm::vec3 base(static_cast<float>(d.origin.x), static_cast<float>(d.origin.y),
                                 static_cast<float>(d.origin.z));
            if (d.kind == BlockEntityDraw::Kind::Bed) {
                auto& batch = beds[std::clamp(d.color, 0, 15)];
                struct BFace {
                    int dir;
                    float u0, v0, u1, v1;
                    int tile;
                };
                struct BBox {
                    float from[3], to[3];
                    std::vector<BFace> faces;
                };
                static const BBox kFoot[] = {
                    {{0, 3, 0},
                     {16, 9, 16},
                     {{0, 0, 0, 16, 16, 8},
                      {1, 0, 0, 16, 16, 0},
                      {3, 0, 7, 16, 13, 1},
                      {4, 0, 7, 16, 13, 3},
                      {5, 0, 7, 16, 13, 2}}},
                    {{0, 0, 13},
                     {3, 3, 16},
                     {{0, 7, 13, 10, 16, 3},
                      {2, 10, 13, 13, 16, 3},
                      {3, 0, 13, 3, 16, 1},
                      {4, 13, 13, 16, 16, 3},
                      {5, 3, 13, 6, 16, 1}}},
                    {{13, 0, 13},
                     {16, 3, 16},
                     {{0, 6, 13, 9, 16, 2},
                      {2, 3, 13, 6, 16, 2},
                      {3, 13, 13, 16, 16, 1},
                      {4, 10, 13, 13, 16, 1},
                      {5, 0, 13, 3, 16, 2}}},
                };
                static const BBox kHead[] = {
                    {{0, 3, 0},
                     {16, 9, 16},
                     {{0, 0, 0, 16, 16, 8},
                      {1, 0, 0, 16, 16, 4},
                      {2, 0, 7, 16, 13, 5},
                      {4, 0, 7, 16, 13, 7},
                      {5, 0, 7, 16, 13, 6}}},
                    {{0, 0, 0},
                     {3, 3, 3},
                     {{0, 6, 13, 9, 16, 7},
                      {2, 13, 13, 16, 16, 5},
                      {3, 3, 13, 6, 16, 7},
                      {4, 0, 13, 3, 16, 7},
                      {5, 10, 13, 13, 16, 5}}},
                    {{13, 0, 0},
                     {16, 3, 3},
                     {{0, 7, 13, 10, 16, 6},
                      {2, 0, 13, 3, 16, 5},
                      {3, 10, 13, 13, 16, 6},
                      {4, 3, 13, 6, 16, 5},
                      {5, 13, 13, 16, 16, 6}}},
                };
                const float kShade[6] = {0.5f, 1.0f, 0.8f, 0.8f, 0.6f, 0.6f};
                const auto emitPiece = [&](const BBox* boxes, int count, float zOff) {
                    for (int bi = 0; bi < count; bi++) {
                        const BBox& bx = boxes[bi];
                        const float x0 = bx.from[0], y0 = bx.from[1], z0 = bx.from[2], x1 = bx.to[0],
                                    y1 = bx.to[1], z1 = bx.to[2];
                        const auto P = [&](float x, float y, float z) {
                            float ox, oz;
                            rotate(x / 16.0f, z / 16.0f + zOff, ox, oz);
                            return base + glm::vec3(ox, y / 16.0f, oz);
                        };
                        for (const BFace& f : bx.faces) {
                            glm::vec3 tl, tr, br, bl;
                            switch (f.dir) {
                            case 0:
                                tl = P(x0, y0, z1);
                                tr = P(x1, y0, z1);
                                br = P(x1, y0, z0);
                                bl = P(x0, y0, z0);
                                break;
                            case 1:
                                tl = P(x0, y1, z0);
                                tr = P(x1, y1, z0);
                                br = P(x1, y1, z1);
                                bl = P(x0, y1, z1);
                                break;
                            case 2:
                                tl = P(x1, y1, z0);
                                tr = P(x0, y1, z0);
                                br = P(x0, y0, z0);
                                bl = P(x1, y0, z0);
                                break;
                            case 3:
                                tl = P(x0, y1, z1);
                                tr = P(x1, y1, z1);
                                br = P(x1, y0, z1);
                                bl = P(x0, y0, z1);
                                break;
                            case 4:
                                tl = P(x0, y1, z0);
                                tr = P(x0, y1, z1);
                                br = P(x0, y0, z1);
                                bl = P(x0, y0, z0);
                                break;
                            default:
                                tl = P(x1, y1, z1);
                                tr = P(x1, y1, z0);
                                br = P(x1, y0, z0);
                                bl = P(x1, y0, z1);
                                break;
                            }
                            const float tu = static_cast<float>((f.tile % 4) * 16),
                                        tv = static_cast<float>((f.tile / 4) * 16);
                            const float uu0 = (tu + f.u0) / 64.0f, vv0 = (tv + f.v0) / 48.0f,
                                        uu1 = (tu + f.u1) / 64.0f, vv1 = (tv + f.v1) / 48.0f;
                            const uint32_t color = PackColor(light * (packLit ? 1.0f : kShade[f.dir]));
                            const uint32_t i0 = static_cast<uint32_t>(batch.first.size());
                            batch.first.push_back({tl.x, tl.y, tl.z, color, uu0, vv0});
                            batch.first.push_back({tr.x, tr.y, tr.z, color, uu1, vv0});
                            batch.first.push_back({br.x, br.y, br.z, color, uu1, vv1});
                            batch.first.push_back({bl.x, bl.y, bl.z, color, uu0, vv1});
                            for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u})
                                batch.second.push_back(i0 + k);
                        }
                    }
                };
                emitPiece(kFoot, 3, 0.0f);
                emitPiece(kHead, 3, -1.0f);
                continue;
            }
            if (d.kind == BlockEntityDraw::Kind::Model) {
                const SkullModelDef& def = SkullModelFor(static_cast<int>(d.model));
                const bool banner = def.flagPart >= 0;
                glm::mat4 place =
                    glm::translate(glm::mat4(1.0f), base + glm::vec3(0.5f, d.onWall ? 0.25f : 0.0f, 0.5f));
                place = glm::rotate(place, -(d.yaw + 180.0f) * kDeg, glm::vec3(0, 1, 0));
                if (d.onWall)
                    place = glm::translate(place, glm::vec3(0.0f, 0.0f, 0.25f));
                place = glm::scale(place, glm::vec3(-1.0f / 16.0f, -1.0f / 16.0f, 1.0f / 16.0f));
                float flagXRot = 0.0f;
                if (banner) {
                    const double t = in.worldTicks + static_cast<double>(d.origin.x * 7.0 + d.origin.y * 9.0 +
                                                                         d.origin.z * 13.0);
                    const float phase = static_cast<float>(t - std::floor(t / 100.0) * 100.0) / 100.0f;
                    flagXRot = (-0.0125f + 0.01f * std::cos(6.2831853f * phase)) * 3.14159265f;
                }
                if (def.lidPart >= 0)
                    flagXRot = -d.lid * 1.5707963f;
                const auto emitBox = [&](SkullBatch& batch, const SkullBox& b, float extraGrow,
                                         const glm::vec3& tint) {
                    const glm::mat4 m = place * SkullPartMatrix(def, b.part, flagXRot);
                    const float g = b.grow + extraGrow;
                    float x0 = b.x - g, x1 = b.x + b.w + g;
                    const float y0 = b.y - g, y1 = b.y + b.h + g, z0 = b.z - g, z1 = b.z + b.d + g;
                    if (b.mirror)
                        std::swap(x0, x1);
                    const auto P = [&](float x, float y, float z) {
                        return glm::vec3(m * glm::vec4(x, y, z, 1.0f));
                    };
                    const float u = b.u, v = b.v, w = b.w, h = b.h, dd = b.d;
                    const auto face = [&](glm::vec3 tl, glm::vec3 tr, glm::vec3 br, glm::vec3 bl, float fu,
                                          float fv, float fw, float fh, float shade) {
                        const uint32_t color = PackColor(light * (packLit ? 1.0f : shade) * tint);
                        const uint32_t i0 = static_cast<uint32_t>(batch.v.size());
                        const float uu0 = fu / def.texW, vv0 = fv / def.texH, uu1 = (fu + fw) / def.texW,
                                    vv1 = (fv + fh) / def.texH;
                        batch.v.push_back({tl.x, tl.y, tl.z, color, uu0, vv0});
                        batch.v.push_back({tr.x, tr.y, tr.z, color, uu1, vv0});
                        batch.v.push_back({br.x, br.y, br.z, color, uu1, vv1});
                        batch.v.push_back({bl.x, bl.y, bl.z, color, uu0, vv1});
                        for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u})
                            batch.i.push_back(i0 + k);
                    };
                    face(P(x0, y0, z0), P(x1, y0, z0), P(x1, y1, z0), P(x0, y1, z0), u + dd, v + dd, w, h,
                         0.8f);
                    face(P(x0, y0, z1), P(x0, y0, z0), P(x0, y1, z0), P(x0, y1, z1), u, v + dd, dd, h, 0.6f);
                    face(P(x1, y0, z0), P(x1, y0, z1), P(x1, y1, z1), P(x1, y1, z0), u + dd + w, v + dd, dd,
                         h, 0.6f);
                    face(P(x1, y0, z1), P(x0, y0, z1), P(x0, y1, z1), P(x1, y1, z1), u + 2 * dd + w, v + dd,
                         w, h, 0.8f);
                    face(P(x0, y0, z1), P(x1, y0, z1), P(x1, y0, z0), P(x0, y0, z0), u + dd, v, w, dd, 1.0f);
                    face(P(x0, y1, z0), P(x1, y1, z0), P(x1, y1, z1), P(x0, y1, z1), u + dd + w, v, w, dd,
                         0.5f);
                };
                const auto dyeTint = [](int dye) {
                    const uint32_t rgb = DyeColorRgb(dye);
                    return glm::vec3(static_cast<float>((rgb >> 16) & 0xFF),
                                     static_cast<float>((rgb >> 8) & 0xFF), static_cast<float>(rgb & 0xFF)) /
                           255.0f;
                };
                SkullBatch& batch = skulls[def.texture];
                for (const SkullBox& b : def.boxes)
                    emitBox(batch, b, 0.0f,
                            banner && b.part == def.flagPart ? dyeTint(d.color) : glm::vec3(1.0f));
                if (banner) {
                    int layer = 0;
                    for (const auto& [texture, dye] : d.patterns) {
                        layer++;
                        SkullBatch& over = skulls[texture];
                        over.overlay = true;
                        for (const SkullBox& b : def.boxes)
                            if (b.part == def.flagPart)
                                emitBox(over, b, 0.004f * static_cast<float>(layer), dyeTint(dye));
                    }
                }
                continue;
            }
            const bool hasFront = !d.front.empty(), hasBack = !d.back.empty();
            if (!hasFront && !hasBack)
                continue;
            if (dist2 > 32.0 * 32.0 || !fontTexture)
                continue;
            float centerY, frontZ, backZ;
            float scale, maxWidth, lineHeight;
            if (d.hanging) {
                centerY = 4.88f / 16.0f;
                frontZ = 9.0f / 16.0f + 0.002f;
                backZ = 7.0f / 16.0f - 0.002f;
                scale = 0.0140625f;
                maxWidth = 60.0f;
                lineHeight = 9.0f;
            } else if (d.wall) {
                centerY = 8.3333f / 16.0f;
                frontZ = 1.6667f / 16.0f + 0.002f;
                backZ = -1.0f;
                scale = 0.0104167f;
                maxWidth = 90.0f;
                lineHeight = 10.0f;
            } else {
                centerY = 13.3333f / 16.0f;
                frontZ = 8.6667f / 16.0f + 0.002f;
                backZ = 7.3333f / 16.0f - 0.002f;
                scale = 0.0104167f;
                maxWidth = 90.0f;
                lineHeight = 10.0f;
            }
            const float centerZ = d.hanging ? 0.5f : d.wall ? 0.5f : 0.5f;
            (void)centerZ;
            const auto emit = [&](const std::string& body, uint32_t argb, bool glow, bool frontSide,
                                  float planeZ) {
                if (body.empty() || planeZ < -0.5f)
                    return;
                const std::vector<std::string> lines = WrapSignText(body, maxWidth, 4);
                const float dir = frontSide ? 1.0f : -1.0f;
                const float rx = frontSide ? 1.0f : -1.0f;
                const float baseR = static_cast<float>(argb & 0xFF) / 255.0f,
                            baseG = static_cast<float>((argb >> 8) & 0xFF) / 255.0f,
                            baseB = static_cast<float>((argb >> 16) & 0xFF) / 255.0f;
                const glm::vec3 ink(baseB, baseG, baseR);
                const glm::vec3 lit = glow ? glm::vec3(1.0f) : light;
                const float top = -static_cast<float>(lines.size()) * lineHeight * 0.5f;

                ui::FormatState style;
                for (size_t row = 0; row < lines.size(); row++) {
                    const std::string& line = lines[row];
                    const float width = font.Width(style.Codes() + line);
                    float pen = -width * 0.5f;
                    const float y0 = top + static_cast<float>(row) * lineHeight;
                    for (size_t i = 0; i < line.size();) {
                        uint32_t cp = 0;
                        if (!ui::McFont::Next(line, i, cp))
                            break;
                        if (cp == 0xA7) {
                            uint32_t code = 0;
                            if (ui::McFont::Next(line, i, code))
                                style.Apply(code);
                            continue;
                        }
                        if (cp < 0x20)
                            continue;
                        const glm::vec3 col = style.hasColor
                                                  ? glm::vec3(static_cast<float>((style.rgb >> 16) & 0xFF),
                                                              static_cast<float>((style.rgb >> 8) & 0xFF),
                                                              static_cast<float>(style.rgb & 0xFF)) /
                                                        255.0f
                                                  : ink;
                        const bool bold = style.bold;
                        const ui::McFont::Glyph& g = font.Get(style.obfuscated ? font.Obfuscated(cp) : cp);
                        if (g.width > 0) {
                            const uint32_t color = PackColor(g.colored ? glm::vec3(1.0f) : col * lit);
                            for (int pass = 0; pass < (bold ? 2 : 1); pass++) {
                                const float gx0 = pen + g.left + static_cast<float>(pass),
                                            gx1 = gx0 + static_cast<float>(g.width);
                                const auto corner = [&](float gx, float gy) {
                                    float ox, oz;
                                    const float lx = 0.5f + rx * gx * scale, lz = planeZ + dir * 0.0f;
                                    rotate(lx, lz, ox, oz);
                                    return base + glm::vec3(ox, centerY - gy * scale, oz);
                                };
                                const uint32_t i0 = static_cast<uint32_t>(text.first.size());
                                const glm::vec3 p0 = corner(gx0, y0 + g.top + g.height),
                                                p1 = corner(gx1, y0 + g.top + g.height),
                                                p2 = corner(gx1, y0 + g.top), p3 = corner(gx0, y0 + g.top);
                                text.first.push_back({p0.x, p0.y, p0.z, color, g.u0, g.v1});
                                text.first.push_back({p1.x, p1.y, p1.z, color, g.u1, g.v1});
                                text.first.push_back({p2.x, p2.y, p2.z, color, g.u1, g.v0});
                                text.first.push_back({p3.x, p3.y, p3.z, color, g.u0, g.v0});
                                for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u})
                                    text.second.push_back(i0 + k);
                            }
                        }
                        pen += static_cast<float>(g.advance) + (bold ? 1.0f : 0.0f);
                    }
                }
            };
            emit(d.front, d.frontColor, d.frontGlow, true, frontZ);
            emit(d.back, d.backColor, d.backGlow, false, backZ);
        }
        syncAll();
        return res;
    }
}

namespace pe = perlin::entity;
namespace {
    bool Same(const std::vector<perlin::UiVertex>& a, const std::vector<perlin::UiVertex>& b) {
        return a.size() == b.size() &&
               (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(perlin::UiVertex)) == 0);
    }

    TEST(BlockEntityMeshes, ChestCracks) {
        pe::BlockEntityDraw chest;
        chest.kind = pe::BlockEntityDraw::Kind::Model;
        const glm::ivec3 pos(128, 64, -32);
        chest.origin = pos;
        chest.model = pe::BlockEntityModel::Chest;
        pe::MeshBatch closed, open, adjacent;
        ASSERT_TRUE(pe::BuildChestCrackMesh({chest}, pos, closed));
        EXPECT_EQ(closed.vertices.size(), 72) << "body, lid and latch";
        EXPECT_FALSE(pe::BuildChestCrackMesh({chest}, pos + glm::ivec3(1, 0, 0), adjacent));
        chest.lid = 1;
        ASSERT_TRUE(pe::BuildChestCrackMesh({chest}, pos, open));
        ASSERT_EQ(open.vertices.size(), closed.vertices.size());
        EXPECT_FALSE(Same(open.vertices, closed.vertices));
        for (size_t i = 0; i < open.vertices.size(); ++i) {
            EXPECT_EQ(open.vertices[i].u, closed.vertices[i].u) << "cracks move with the lid";
            EXPECT_EQ(open.vertices[i].v, closed.vertices[i].v);
        }

        chest.model = pe::BlockEntityModel::DoubleChest;
        chest.lid = 0;
        int direction = 0;
        for (glm::ivec3 step :
             {glm::ivec3(1, 0, 0), glm::ivec3(0, 0, 1), glm::ivec3(-1, 0, 0), glm::ivec3(0, 0, -1)}) {
            chest.yaw = 90.0f * direction++;
            for (const auto& target : {pos, pos + step}) {
                pe::MeshBatch half;
                SCOPED_TRACE(direction);
                EXPECT_TRUE(pe::BuildChestCrackMesh({chest}, target, half));
                EXPECT_EQ(half.vertices.size(), 60) << "a double chest has no internal seam";
                for (const auto& v : half.vertices) {
                    EXPECT_GE(v.x, -0.003f) << "cracks stay on the mined half";
                    EXPECT_LE(v.x, 1.003f);
                    EXPECT_GE(v.z, -0.003f);
                    EXPECT_LE(v.z, 1.003f);
                }
            }
        }
    }

    pe::BlockEntityBatches Build(const std::vector<pe::BlockEntityDraw>& draws,
                                 const pe::BlockEntityScene& scene) {
        pe::BlockEntityPieces pieces;
        return pe::BuildBlockEntityBatches(draws, scene, pieces);
    }

    bool obfuscated = false;
    std::string RandText(std::mt19937& g) {
        static const char* const pieces[] = {"Hello",
                                             "World",
                                             "\xc2\xa7"
                                             "cRed",
                                             "\xc2\xa7"
                                             "lBold",
                                             "a b c",
                                             "WWWWWWWWWWWWWWWWWW",
                                             "x",
                                             "",
                                             "long line of sign text that wraps",
                                             "\xc2\xa7"
                                             "r"};
        std::string s;
        const int n = static_cast<int>(g() % 5);
        for (int i = 0; i < n; i++)
            s += (obfuscated && g() % 3 == 0) ? "\xc2\xa7"
                                                "kobf"
                                              : pieces[g() % (sizeof(pieces) / sizeof(*pieces))];
        return s;
    }

    TEST(BlockEntityMeshes, BlockNames) {
        using Model = pe::BlockEntityModel;
        for (const auto& [model, name] :
             {std::pair{Model::WitherSkeletonSkull, "minecraft:wither_skeleton_skull"},
              std::pair{Model::SkeletonSkull, "minecraft:skeleton_skull"},
              std::pair{Model::ZombieHead, "minecraft:zombie_head"},
              std::pair{Model::PlayerHead, "minecraft:player_head"},
              std::pair{Model::CreeperHead, "minecraft:creeper_head"},
              std::pair{Model::DragonHead, "minecraft:dragon_head"},
              std::pair{Model::PiglinHead, "minecraft:piglin_head"},
              std::pair{Model::Conduit, "minecraft:player_head"},
              std::pair{Model::CopperGolem, "minecraft:player_head"},
              std::pair{Model::StandingBanner, "minecraft:white_banner"},
              std::pair{Model::WallBanner, "minecraft:white_banner"},
              std::pair{Model::EnderChest, "minecraft:ender_chest"},
              std::pair{Model::TrappedChest, "minecraft:trapped_chest"},
              std::pair{Model::DoubleTrappedChest, "minecraft:trapped_chest"},
              std::pair{Model::Chest, "minecraft:chest"},
              std::pair{Model::DoubleOxidizedCopperChest, "minecraft:chest"}}) {
            pe::BlockEntityDraw draw;
            draw.kind = pe::BlockEntityDraw::Kind::Model;
            draw.model = model;
            draw.patterns = {{"textures/entity/banner/banner_cross", 3}};
            const auto batches = Build({draw}, {});
            EXPECT_FALSE(batches.models.empty()) << name;
            for (const auto& [texture, batch] : batches.models)
                EXPECT_EQ(std::string_view(batch.block), name) << static_cast<int>(model);
        }
    }
}

TEST(BlockEntityMeshes, MatchTheReference) {
    perlin::ui::McFont::Instance().UseBuiltin();
    pe::BlockEntityPieces pieces;
    long nonEmptyBeds = 0, nonEmptySkulls = 0, nonEmptyText = 0;
    for (int seed = 1; seed <= 400; seed++) {
        obfuscated = seed > 300;
        std::mt19937 g(static_cast<uint32_t>(seed));
        auto rf = [&](float lo, float hi) {
            return lo + (hi - lo) * static_cast<float>(g() % 10001) / 10000.0f;
        };
        std::vector<pe::BlockEntityDraw> draws;
        const int n = static_cast<int>(g() % 40);
        for (int i = 0; i < n; i++) {
            pe::BlockEntityDraw d;
            d.kind = static_cast<pe::BlockEntityDraw::Kind>(g() % 3);
            d.origin = glm::dvec3(rf(-70, 70), rf(-20, 40), rf(-70, 70));
            d.origin = glm::floor(d.origin);
            d.yaw = static_cast<float>((g() % 16) * 22.5);
            d.color = static_cast<int>(g() % 20) - 2;
            d.model = static_cast<pe::BlockEntityModel>(g() % 27);
            d.onWall = g() & 1;
            d.lid = rf(0, 1);
            d.hanging = (g() % 4) == 0;
            d.wall = (g() % 3) == 0;
            d.front = RandText(g);
            d.back = RandText(g);
            d.frontColor = g() | 0xFF000000u;
            d.backColor = g() | 0xFF000000u;
            d.frontGlow = g() & 1;
            d.backGlow = g() & 1;
            const int pc = static_cast<int>(g() % 4);
            for (int k = 0; k < pc; k++)
                d.patterns.emplace_back(std::string("pat") + std::to_string(g() % 5),
                                        static_cast<int>(g() % 16));
            draws.push_back(std::move(d));
        }
        for (int mode = 0; mode < 4; mode++) {
            SCOPED_TRACE("seed " + std::to_string(seed) + " mode " + std::to_string(mode));
            pe::BlockEntityScene sc;
            sc.camera = glm::dvec3(rf(-30, 30), rf(0, 30), rf(-30, 30));
            perlin::Frustum fr{};
            if (mode & 1) {
                const glm::mat4 proj = glm::perspective(glm::radians(70.0f), 1.6f, 0.1f, 300.0f);
                const glm::mat4 view = glm::rotate(glm::mat4(1.0f), rf(0, 6.28f), glm::vec3(0, 1, 0)) *
                                       glm::translate(glm::mat4(1.0f), -glm::vec3(sc.camera));
                fr = perlin::Frustum::FromViewProjection(proj * view);
                sc.frustum = &fr;
            }
            const uint32_t salt = g();
            sc.sectionReached = [salt](int x, int y, int z) {
                return ((static_cast<uint32_t>(x * 73856093) ^ static_cast<uint32_t>(y * 19349663) ^
                         static_cast<uint32_t>(z * 83492791) ^ salt) %
                        5) != 0;
            };
            sc.light = [](const glm::dvec3& p) {
                return glm::vec3(0.2f + 0.05f * static_cast<float>(std::fmod(std::abs(p.x), 16.0)), 0.6f,
                                 0.9f);
            };
            sc.lightLevels = [](const glm::dvec3& p) {
                return glm::ivec2(static_cast<int>(std::abs(p.x)) % 16, static_cast<int>(std::abs(p.z)) % 16);
            };
            sc.worldTicks = rf(0, 1000);
            sc.packLit = (mode & 2) != 0;
            sc.signTextAvailable = (seed % 7) != 0;
            sc.font = &perlin::ui::McFont::Instance();
            if (seed % 5 == 0)
                sc.sectionReached = nullptr;
            if (seed % 11 == 0) {
                sc.light = nullptr;
                sc.lightLevels = nullptr;
            }
            auto want = pe::orig::Run(draws, sc, sc.signTextAvailable ? 1u : 0u);
            // The second frame comes from the pieces of the first, among those of other draws and styles.
            pe::BuildBlockEntityBatches(draws, sc, pieces);
            auto got = pe::BuildBlockEntityBatches(draws, sc, pieces);
            {
                auto wi = want.beds.begin();
                auto gi = got.beds.begin();
                EXPECT_EQ(want.beds.size(), got.beds.size());
                for (; wi != want.beds.end() && gi != got.beds.end(); ++wi, ++gi) {
                    EXPECT_EQ(wi->first, gi->first);
                    EXPECT_TRUE(Same(wi->second.first, gi->second.vertices));
                    EXPECT_EQ(wi->second.second, gi->second.indices);
                    if (sc.packLit)
                        EXPECT_TRUE(want.light[&wi->second.first] == gi->second.light);
                    else
                        EXPECT_TRUE(gi->second.light.empty());
                    nonEmptyBeds += !gi->second.vertices.empty();
                }
            }
            {
                EXPECT_EQ(want.skulls.size(), got.models.size());
                auto wi = want.skulls.begin();
                auto gi = got.models.begin();
                for (; wi != want.skulls.end() && gi != got.models.end(); ++wi, ++gi) {
                    EXPECT_EQ(wi->first, gi->first);
                    EXPECT_EQ(wi->second.overlay, gi->second.overlay);
                    EXPECT_TRUE(Same(wi->second.v, gi->second.vertices));
                    EXPECT_EQ(wi->second.i, gi->second.indices);
                    if (sc.packLit)
                        EXPECT_TRUE(want.light[&wi->second.v] == gi->second.light);
                    nonEmptySkulls += !gi->second.vertices.empty();
                }
            }
            const auto textSame = [&] {
                if (!obfuscated)
                    return Same(want.text.first, got.text.vertices);
                if (want.text.first.size() != got.text.vertices.size())
                    return false;
                for (size_t q = 0; q < want.text.first.size(); q++) {
                    perlin::UiVertex a = want.text.first[q], b = got.text.vertices[q];
                    a.u = b.u = a.v = b.v = 0;
                    if (std::memcmp(&a, &b, sizeof a) != 0)
                        return false;
                }
                return true;
            };
            EXPECT_TRUE(textSame());
            EXPECT_EQ(want.text.second, got.text.indices);
            if (sc.packLit)
                EXPECT_TRUE(want.light[&want.text.first] == got.text.light);
            nonEmptyText += !got.text.vertices.empty();
        }
    }
    EXPECT_NE(nonEmptyBeds, 0);
    EXPECT_NE(nonEmptySkulls, 0);
    EXPECT_NE(nonEmptyText, 0);
}

TEST(BlockEntityMeshes, ShapesStayWithTheirBlock) {
    std::vector<pe::BlockEntityDraw> chests(3);
    for (size_t i = 0; i < chests.size(); ++i) {
        chests[i].kind = pe::BlockEntityDraw::Kind::Model;
        chests[i].model = pe::BlockEntityModel::Chest;
        chests[i].origin = glm::dvec3(static_cast<double>(i), 0, 0);
    }
    pe::BlockEntityPieces pieces;
    pe::BuildBlockEntityBatches(chests, {}, pieces);
    ASSERT_EQ(pieces.entries.size(), 3u);
    const auto* last = pieces.entries.at(chests[2].origin).pieces.data();

    chests.erase(chests.begin());
    const auto& batches = pe::BuildBlockEntityBatches(chests, {}, pieces);
    EXPECT_EQ(pieces.entries.size(), 2u) << "a block that is gone is forgotten";
    EXPECT_EQ(pieces.entries.at(chests[1].origin).pieces.data(), last);
    ASSERT_EQ(batches.models.size(), 1u);
    EXPECT_TRUE(
        Same(batches.models.begin()->second.vertices, Build(chests, {}).models.begin()->second.vertices));

    chests[1].model = pe::BlockEntityModel::EnderChest;
    pe::BuildBlockEntityBatches({chests[1]}, {}, pieces);
    ASSERT_EQ(batches.models.size(), 1u) << "a texture that nothing uses has no batch";
    EXPECT_EQ(batches.models.begin()->first, "textures/entity/chest/ender");
}

TEST(BlockEntityMeshes, SignTextNeedsAFont) {
    std::vector<pe::BlockEntityDraw> one(1);
    one[0].kind = pe::BlockEntityDraw::Kind::Sign;
    one[0].front = "text";
    pe::BlockEntityScene sc;
    sc.signTextAvailable = true;
    const auto none = Build(one, sc);
    EXPECT_TRUE(none.text.vertices.empty());
}

TEST(BlockEntityMeshes, SignsUseThePixelsOfTheirOwnTexture) {
    struct Case {
        bool wall, hanging, chainsMeet;
        glm::vec3 lo, hi;
        size_t quads;
    };
    for (const Case& c : {Case{false, false, false, {0, 0, 7.333f}, {16, 17.333f, 8.667f}, 12},
                          Case{true, false, false, {0, 4.333f, 0.333f}, {16, 12.333f, 1.667f}, 6},
                          Case{false, true, false, {1, 0, 6.94f}, {15, 16, 9.06f}, 10},
                          Case{false, true, true, {1, 0, 7}, {15, 16, 9}, 7},
                          Case{true, true, false, {0, 0, 6}, {16, 16, 10}, 16}}) {
        SCOPED_TRACE(testing::Message() << c.wall << c.hanging << c.chainsMeet);
        std::vector<pe::BlockEntityDraw> sign(1);
        sign[0].kind = pe::BlockEntityDraw::Kind::Sign;
        sign[0].signTexture = "textures/entity/sign";
        sign[0].wall = c.wall;
        sign[0].hanging = c.hanging;
        sign[0].chainsMeet = c.chainsMeet;
        const auto batches = Build(sign, {});
        const auto mesh = batches.models.find("textures/entity/sign");
        ASSERT_NE(mesh, batches.models.end());
        const auto& v = mesh->second.vertices;
        ASSERT_EQ(v.size(), c.quads * 4);
        glm::vec3 lo(99), hi(-99);
        const float size = c.hanging ? 1.0f : 2.0f / 3.0f;
        for (size_t i = 0; i < v.size(); i += 4) {
            const auto at = [&](size_t k) {
                return glm::vec3(v[i + k].x, v[i + k].y, v[i + k].z) * 16.0f;
            };
            for (size_t k = 0; k < 4; ++k) {
                lo = glm::min(lo, at(k));
                hi = glm::max(hi, at(k));
            }
            EXPECT_NEAR(glm::length(at(1) - at(0)), std::abs(v[i + 1].u - v[i].u) * 64 * size, 1e-3f);
            EXPECT_NEAR(glm::length(at(3) - at(0)), std::abs(v[i + 3].v - v[i].v) * 32 * size, 1e-3f);
        }
        for (int axis = 0; axis < 3; ++axis) {
            EXPECT_NEAR(lo[axis], c.lo[axis], 0.01f) << axis;
            EXPECT_NEAR(hi[axis], c.hi[axis], 0.01f) << axis;
        }
    }
}

TEST(BlockEntityMeshes, DistantSignsKeepTheirBoards) {
    pe::BlockEntityDraw sign;
    sign.kind = pe::BlockEntityDraw::Kind::Sign;
    sign.origin = {96, 0, 0};
    sign.signTexture = "textures/entity/sign";
    sign.front = "Read from close up";
    const auto batches = Build({sign}, {});
    EXPECT_TRUE(batches.models.contains(sign.signTexture));
    EXPECT_TRUE(batches.text.vertices.empty());
}

TEST(BlockEntityMeshes, OpenShulkerBoxesReachTowardsTheirFace) {
    for (int face = 0; face < 6; ++face)
        for (float lid : {0.0f, 1.0f}) {
            SCOPED_TRACE(testing::Message() << "face " << face << " lid " << lid);
            std::vector<pe::BlockEntityDraw> box(1);
            box[0].kind = pe::BlockEntityDraw::Kind::Model;
            box[0].model = pe::BlockEntityModel::ShulkerBox;
            box[0].face = face;
            box[0].lid = lid;
            box[0].color = 8;
            const auto batches = Build(box, {});
            const auto mesh = batches.models.find("textures/entity/shulker/shulker_silver");
            ASSERT_NE(mesh, batches.models.end());
            glm::vec3 lo(9), hi(-9);
            for (const auto& v : mesh->second.vertices) {
                lo = glm::min(lo, glm::vec3(v.x, v.y, v.z));
                hi = glm::max(hi, glm::vec3(v.x, v.y, v.z));
            }
            constexpr glm::vec3 kOut[] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                          {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
            const glm::vec3 reach = kOut[face] * lid * 0.5f;
            const glm::vec3 wantLo = glm::min(reach, glm::vec3(0)),
                            wantHi = 1.0f + glm::max(reach, glm::vec3(0));
            for (int axis = 0; axis < 3; ++axis) {
                EXPECT_NEAR(lo[axis], wantLo[axis], 0.001f);
                EXPECT_NEAR(hi[axis], wantHi[axis], 0.001f);
            }
        }
}

TEST(BlockEntityMeshes, BedrockStyleLightsFacesByDirection) {
    pe::BlockEntityScene scene;
    scene.bedrockStyle = true;
    std::vector<pe::BlockEntityDraw> draws(2);
    draws[0].kind = pe::BlockEntityDraw::Kind::Model;
    draws[0].model = pe::BlockEntityModel::Chest;
    draws[1].kind = pe::BlockEntityDraw::Kind::Bed;
    // Light of a face towards x, z, up and down.
    constexpr float x = 0.625f, z = 0.825f, up = 1.0f, down = 0.45f;
    for (const float yaw : {0.0f, 90.0f, 180.0f, 270.0f}) {
        draws[0].yaw = draws[1].yaw = yaw;
        const auto batches = Build(draws, scene);
        ASSERT_EQ(batches.models.size(), 1u);
        for (const auto* mesh : {&static_cast<const pe::MeshBatch&>(batches.models.begin()->second),
                                 &batches.beds.begin()->second}) {
            ASSERT_FALSE(mesh->vertices.empty());
            for (size_t quad = 0; quad < mesh->vertices.size(); quad += 4) {
                const auto at = [&](size_t i) {
                    const auto& v = mesh->vertices[quad + i];
                    return glm::vec3(v.x, v.y, v.z);
                };
                const glm::vec3 side = glm::abs(glm::cross(at(1) - at(0), at(3) - at(0)));
                const float have = static_cast<float>(mesh->vertices[quad].abgr & 255) / 255;
                if (side.x > side.y && side.x > side.z)
                    EXPECT_NEAR(have, x, 0.003f);
                else if (side.z > side.y)
                    EXPECT_NEAR(have, z, 0.003f);
                else
                    EXPECT_NEAR(have, have > 0.7f ? up : down, 0.003f);
            }
        }
    }
}

TEST(BlockEntityMeshes, BedNames) {
    EXPECT_EQ(std::string(pe::BedBlockName(0)), "minecraft:white_bed");
    EXPECT_EQ(std::string(pe::BedBlockName(15)), "minecraft:black_bed");
    EXPECT_EQ(pe::BedTextureName(8), "bed_silver.png");
}
