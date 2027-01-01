#include "client/systems/entity/BlockEntityMeshes.hpp"

#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "client/systems/gfx/FaceLight.hpp"
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/sprites/SpecialItemModels.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace perlin::entity {
    namespace {
        const char* const kDyeNames[] = {"white", "orange", "magenta", "light_blue", "yellow", "lime",
                                         "pink",  "gray",   "silver",  "cyan",       "purple", "blue",
                                         "brown", "green",  "red",     "black"};

        const char* const kShulkerBoxes[] = {
            "minecraft:white_shulker_box",      "minecraft:orange_shulker_box",
            "minecraft:magenta_shulker_box",    "minecraft:light_blue_shulker_box",
            "minecraft:yellow_shulker_box",     "minecraft:lime_shulker_box",
            "minecraft:pink_shulker_box",       "minecraft:gray_shulker_box",
            "minecraft:light_gray_shulker_box", "minecraft:cyan_shulker_box",
            "minecraft:purple_shulker_box",     "minecraft:blue_shulker_box",
            "minecraft:brown_shulker_box",      "minecraft:green_shulker_box",
            "minecraft:red_shulker_box",        "minecraft:black_shulker_box"};

        std::vector<std::string> WrapSignText(const ui::McFont& font, const std::string& text, float maxWidth,
                                              int maxLines) {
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
            bool screwLid = false;
            bool pistonRod = false;
            const char* block = "minecraft:player_head";
        };

        const SkullModelDef& SkullModelFor(BlockEntityModel model) {
            static const std::vector<SkullModelDef> models = [] {
                std::vector<SkullModelDef> m(7);
                const auto plain = [](const char* block, const char* tex, float tw, float th, bool hat) {
                    SkullModelDef d{tex,
                                    tw,
                                    th,
                                    {{-1, glm::vec3(0.0f), glm::vec3(0.0f), 1.0f}},
                                    {{0, -4, -8, -4, 8, 8, 8, 0, 0, 0, false}}};
                    d.block = block;
                    if (hat)
                        d.boxes.push_back({0, -4, -8, -4, 8, 8, 8, 32, 0, 0.25f, false});
                    return d;
                };
                m[0] = plain("minecraft:skeleton_skull", "textures/entity/skeleton/skeleton", 64, 32, false);
                m[1] = plain("minecraft:wither_skeleton_skull", "textures/entity/skeleton/wither_skeleton",
                             64, 32, false);
                m[2] = plain("minecraft:zombie_head", "textures/entity/zombie/zombie", 64, 32, true);
                m[3] = plain("minecraft:player_head", "textures/entity/steve", 64, 64, true);
                m[4] = plain("minecraft:creeper_head", "textures/entity/creeper/creeper", 64, 32, false);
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
                m[5].block = "minecraft:dragon_head";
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
                m[6].block = "minecraft:piglin_head";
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
                for (const auto banner : {BlockEntityModel::StandingBanner, BlockEntityModel::WallBanner})
                    m[static_cast<size_t>(banner)].block = "minecraft:white_banner";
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
                    d.block = "minecraft:chest";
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
                m[static_cast<size_t>(BlockEntityModel::EnderChest)].block = "minecraft:ender_chest";
                for (const auto trapped :
                     {BlockEntityModel::TrappedChest, BlockEntityModel::DoubleTrappedChest})
                    m[static_cast<size_t>(trapped)].block = "minecraft:trapped_chest";
                SkullModelDef shulker{"textures/entity/shulker/shulker_undyed",
                                      64,
                                      64,
                                      {{-1, glm::vec3(0.0f), glm::vec3(0.0f), 1.0f},
                                       {0, glm::vec3(0.0f), glm::vec3(0.0f), 1.0f}},
                                      {{0, -8, -8, -8, 16, 8, 16, 0, 28, 0, false},
                                       {1, -8, -16, -8, 16, 12, 16, 0, 0, 0, false}}};
                shulker.lidPart = 1;
                shulker.screwLid = true;
                shulker.block = "minecraft:undyed_shulker_box";
                m.push_back(std::move(shulker));
                // The plate points up. The thin rod is fixed to it, the thick one slides back into the block.
                for (const bool sticky : {false, true}) {
                    SkullModelDef arm{sticky ? "textures/entity/pistonarm/pistonArmSticky"
                                             : "textures/entity/pistonarm/pistonArm",
                                      128,
                                      32,
                                      {{-1, glm::vec3(0.0f), glm::vec3(0.0f), 1.0f},
                                       {0, glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.0f), 1.0f}},
                                      {{0, -8, -2, -8, 16, 4, 16, 0, 0, 0, false},
                                       {0, -2, 2, -2, 4, 8, 4, 64, 0, 0, false},
                                       {1, -3, 0, -3, 6, 8, 6, 64, 18, 0, false}}};
                    arm.lidPart = 1;
                    arm.pistonRod = true;
                    arm.block = sticky ? "minecraft:sticky_piston" : "minecraft:piston";
                    m.push_back(std::move(arm));
                }
                return m;
            }();
            return models[static_cast<size_t>(model)];
        }

        // How far the flag or the lid is from its rest pose.
        struct PartMotion {
            glm::vec3 shift{0.0f}, turn{0.0f};
        };

        glm::mat4 SkullPartMatrix(const SkullModelDef& def, int part, const PartMotion& motion = {}) {
            if (part < 0)
                return glm::mat4(1.0f);
            const SkullPart& p = def.parts[static_cast<size_t>(part)];
            const PartMotion own = part == def.flagPart || part == def.lidPart ? motion : PartMotion{};
            const glm::vec3 turn = p.rotation + own.turn;
            glm::mat4 m = SkullPartMatrix(def, p.parent, motion);
            m = glm::translate(m, p.offset + own.shift);
            m = glm::rotate(m, turn.z, glm::vec3(0, 0, 1));
            m = glm::rotate(m, turn.y, glm::vec3(0, 1, 0));
            m = glm::rotate(m, turn.x, glm::vec3(1, 0, 0));
            return glm::scale(m, glm::vec3(p.scale));
        }

        struct Placement {
            glm::vec3 base;
            float cs, sn;

            void Rotate(float lx, float lz, float& ox, float& oz) const {
                const float dx = lx - 0.5f, dz = lz - 0.5f;
                ox = 0.5f + dx * cs - dz * sn;
                oz = 0.5f + dx * sn + dz * cs;
            }
        };

        // The Java light of a face, or the Bedrock light for the way it points now.
        float ModelFaceLight(bool bedrock, float java, const glm::vec3& corner, const glm::vec3& right,
                             const glm::vec3& below, const glm::vec3& centre) {
            if (!bedrock)
                return java;
            glm::vec3 normal = glm::cross(right - corner, below - corner);
            const float length = glm::length(normal);
            if (length <= 0.0f)
                return 1.0f;
            if (glm::dot(normal, corner - centre) < 0.0f)
                normal = -normal;
            return FaceLight(FaceShading::Bedrock, normal / length);
        }

        void AddQuad(BlockEntityPiece& piece, const glm::vec3& tl, const glm::vec3& tr, const glm::vec3& br,
                     const glm::vec3& bl, float u0, float v0, float u1, float v1,
                     const BlockEntityPiece::Shade& shade) {
            piece.vertices.push_back({tl.x, tl.y, tl.z, 0, u0, v0});
            piece.vertices.push_back({tr.x, tr.y, tr.z, 0, u1, v0});
            piece.vertices.push_back({br.x, br.y, br.z, 0, u1, v1});
            piece.vertices.push_back({bl.x, bl.y, bl.z, 0, u0, v1});
            piece.shades.push_back(shade);
        }

        void Append(MeshBatch& batch, const BlockEntityPiece& piece, const glm::vec3& light) {
            const size_t first = batch.vertices.size(), quads = piece.shades.size();
            batch.vertices.insert(batch.vertices.end(), piece.vertices.begin(), piece.vertices.end());
            UiVertex* vertex = batch.vertices.data() + first;
            const BlockEntityPiece::Shade* last = nullptr;
            uint32_t color = 0;
            for (const BlockEntityPiece::Shade& shade : piece.shades) {
                if (!last || shade != *last)
                    color = PackColor(shade.lit ? light * shade.face * shade.tint : shade.tint);
                last = &shade;
                for (int i = 0; i < 4; ++i)
                    vertex++->abgr = color;
            }
            batch.indices.resize(batch.indices.size() + quads * kIndicesPerQuad);
            const auto firstQuad = static_cast<uint32_t>(first / kVerticesPerQuad);
            WriteQuadIndices(batch.indices.data(), firstQuad, firstQuad + static_cast<uint32_t>(quads));
        }

        void EmitBed(BlockEntityPiece& piece, const Placement& at, bool packLit, bool bedrock) {
            const glm::vec3& base = at.base;
            const auto rotate = [&](float lx, float lz, float& ox, float& oz) {
                at.Rotate(lx, lz, ox, oz);
            };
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
                        const float shade =
                            ModelFaceLight(bedrock, kShade[f.dir], tl, tr, bl,
                                           P((x0 + x1) * 0.5f, (y0 + y1) * 0.5f, (z0 + z1) * 0.5f));
                        AddQuad(piece, tl, tr, br, bl, uu0, vv0, uu1, vv1, {.face = packLit ? 1.0f : shade});
                    }
                }
            };
            emitPiece(kFoot, 3, 0.0f);
            emitPiece(kHead, 3, -1.0f);
        }

        PartMotion LidMotion(const SkullModelDef& def, const BlockEntityDraw& d) {
            if (def.pistonRod)
                return {.shift = {0.0f, 8.0f * d.lid, 0.0f}};
            if (def.screwLid)
                return {.shift = {0.0f, -8.0f * d.lid, 0.0f}, .turn = {0.0f, 270.0f * kDeg * d.lid, 0.0f}};
            return {.turn = {-d.lid * 1.5707963f, 0.0f, 0.0f}};
        }

        // Turns a block that stands on the ground so that its top points at the face.
        glm::mat4 FaceTurn(int face, glm::vec3 centre) {
            constexpr float tilt[] = {180, 0, 90, 90, 90, 90}, spin[] = {0, 0, 180, 0, 90, -90};
            // Just inside the block, so it never fights with a neighbour for the same pixels.
            constexpr float inset = 0.9995f;
            glm::mat4 m = glm::translate(glm::mat4(1.0f), centre);
            m = glm::rotate(m, tilt[face] * kDeg, glm::vec3(1, 0, 0));
            m = glm::rotate(m, spin[face] * kDeg, glm::vec3(0, 0, 1));
            m = glm::scale(m, glm::vec3(inset));
            return glm::translate(m, -centre);
        }

        glm::mat4 PistonPlacement(const BlockEntityDraw& d, const glm::vec3& base) {
            constexpr float quarter = 90 * kDeg;
            struct Turn {
                glm::vec3 first;
                float firstTurns;
                float spins;
            };
            static const Turn kTurns[6] = {{{0, 0, 1}, 0, 0}, {{0, 0, 1}, 2, 0}, {{1, 0, 0}, 3, 0},
                                           {{1, 0, 0}, 1, 2}, {{0, 0, 1}, 1, 1}, {{0, 0, 1}, 3, 3}};
            const Turn& turn = kTurns[std::clamp(d.face, 0, 5)];
            // Just inside the block, so it never fights with a neighbour for the same pixels.
            constexpr float inset = 0.0005f;
            glm::mat4 m = glm::translate(
                glm::mat4(1.0f), base + 0.5f + glm::vec3(PistonWay(d.face)) * (d.lid + 0.375f - inset));
            m = glm::rotate(m, turn.firstTurns * quarter, turn.first);
            m = glm::rotate(m, turn.spins * quarter, glm::vec3(0, 1, 0));
            return glm::scale(m, glm::vec3((1.0f - inset) / 16.0f));
        }

        glm::mat4 SkullPlacement(const BlockEntityDraw& d, glm::vec3 base) {
            if (IsPistonArm(d))
                return PistonPlacement(d, base);
            glm::mat4 place =
                glm::translate(glm::mat4(1.0f), base + glm::vec3(0.5f, d.onWall ? 0.25f : 0.0f, 0.5f));
            place = glm::rotate(place, -(d.yaw + 180.0f) * kDeg, glm::vec3(0, 1, 0));
            if (d.onWall)
                place = glm::translate(place, glm::vec3(0.0f, 0.0f, 0.25f));
            place = glm::scale(place, glm::vec3(-1.0f / 16.0f, -1.0f / 16.0f, 1.0f / 16.0f));
            return d.model == BlockEntityModel::ShulkerBox ? FaceTurn(d.face, base + 0.5f) * place : place;
        }

        // A box with the texture layout of the game, in a space where y points down.
        void EmitBox(BlockEntityPiece& piece, const glm::mat4& m, const SkullBox& b, float extraGrow,
                     const glm::vec3& tint, const glm::vec2& sheet, bool packLit, bool bedrock) {
            const float g = b.grow + extraGrow;
            float x0 = b.x - g, x1 = b.x + b.w + g;
            const float y0 = b.y - g, y1 = b.y + b.h + g, z0 = b.z - g, z1 = b.z + b.d + g;
            if (b.mirror)
                std::swap(x0, x1);
            const auto P = [&](float x, float y, float z) {
                return glm::vec3(m * glm::vec4(x, y, z, 1.0f));
            };
            const glm::vec3 centre = P((x0 + x1) * 0.5f, (y0 + y1) * 0.5f, (z0 + z1) * 0.5f);
            const float u = b.u, v = b.v, w = b.w, h = b.h, dd = b.d;
            const auto face = [&](glm::vec3 tl, glm::vec3 tr, glm::vec3 br, glm::vec3 bl, float fu, float fv,
                                  float fw, float fh, float shade) {
                shade = ModelFaceLight(bedrock, shade, tl, tr, bl, centre);
                if (bedrock) {
                    const float du = std::copysign(attachable::kBoxInset, fw),
                                dv = std::copysign(attachable::kBoxInset, fh);
                    fu += du;
                    fw -= 2 * du;
                    fv += dv;
                    fh -= 2 * dv;
                }
                const float uu0 = fu / sheet.x, vv0 = fv / sheet.y, uu1 = (fu + fw) / sheet.x,
                            vv1 = (fv + fh) / sheet.y;
                AddQuad(piece, tl, tr, br, bl, uu0, vv0, uu1, vv1,
                        {.tint = tint, .face = packLit ? 1.0f : shade});
            };
            face(P(x0, y0, z0), P(x1, y0, z0), P(x1, y1, z0), P(x0, y1, z0), u + dd, v + dd, w, h, 0.8f);
            // Both sides of a flat box show the same picture.
            if (dd == 0.0f)
                return;
            face(P(x0, y0, z1), P(x0, y0, z0), P(x0, y1, z0), P(x0, y1, z1), u, v + dd, dd, h, 0.6f);
            face(P(x1, y0, z0), P(x1, y0, z1), P(x1, y1, z1), P(x1, y1, z0), u + dd + w, v + dd, dd, h, 0.6f);
            face(P(x1, y0, z1), P(x0, y0, z1), P(x0, y1, z1), P(x1, y1, z1), u + 2 * dd + w, v + dd, w, h,
                 0.8f);
            face(P(x0, y0, z1), P(x1, y0, z1), P(x1, y0, z0), P(x0, y0, z0), u + dd, v, w, dd, 1.0f);
            face(P(x0, y1, z0), P(x1, y1, z0), P(x1, y1, z1), P(x0, y1, z1), u + dd + w, bedrock ? v + dd : v,
                 w, bedrock ? -dd : dd, 0.5f);
        }

        void EmitModel(std::vector<BlockEntityPiece>& pieces, const BlockEntityDraw& d, const Placement& at,
                       bool packLit, bool bedrock, double worldTicks) {
            const glm::vec3& base = at.base;
            const SkullModelDef& def = SkullModelFor(d.model);
            const bool banner = def.flagPart >= 0;
            const glm::mat4 place = SkullPlacement(d, base);
            PartMotion motion;
            if (banner) {
                const double t =
                    worldTicks + static_cast<double>(d.origin.x * 7.0 + d.origin.y * 9.0 + d.origin.z * 13.0);
                const float phase = static_cast<float>(t - std::floor(t / 100.0) * 100.0) / 100.0f;
                motion.turn.x = (-0.0125f + 0.01f * std::cos(6.2831853f * phase)) * 3.14159265f;
            }
            if (def.lidPart >= 0)
                motion = LidMotion(def, d);
            const auto emitBox = [&](BlockEntityPiece& piece, const SkullBox& b, float extraGrow,
                                     const glm::vec3& tint) {
                EmitBox(piece, place * SkullPartMatrix(def, b.part, motion), b, extraGrow, tint,
                        {def.texW, def.texH}, packLit, bedrock);
            };
            const auto dyeTint = [](int dye) {
                const uint32_t rgb = DyeColorRgb(dye);
                return glm::vec3(static_cast<float>((rgb >> 16) & 0xFF),
                                 static_cast<float>((rgb >> 8) & 0xFF), static_cast<float>(rgb & 0xFF)) /
                       255.0f;
            };
            const bool dyed = d.model == BlockEntityModel::ShulkerBox && d.color >= 0;
            BlockEntityPiece& body = pieces.emplace_back();
            body.texture = dyed ? std::string("textures/entity/shulker/shulker_") + kDyeNames[d.color]
                           : d.model == BlockEntityModel::PlayerHead && !d.headTexture.empty()
                               ? "profile-head:" + d.headTexture
                               : def.texture;
            body.block = dyed ? kShulkerBoxes[d.color] : def.block;
            for (const SkullBox& b : def.boxes)
                emitBox(body, b, 0.0f, banner && b.part == def.flagPart ? dyeTint(d.color) : glm::vec3(1.0f));
            if (banner) {
                int layer = 0;
                for (const auto& [texture, dye] : d.patterns) {
                    layer++;
                    BlockEntityPiece& over = pieces.emplace_back();
                    over.texture = texture;
                    over.overlay = true;
                    over.block = def.block;
                    for (const SkullBox& b : def.boxes)
                        if (b.part == def.flagPart)
                            emitBox(over, b, 0.004f * static_cast<float>(layer), dyeTint(dye));
                }
            }
        }

        void EmitDecoratedPot(std::vector<BlockEntityPiece>& pieces, const BlockEntityDraw& d,
                              const glm::vec3& base, bool packLit, bool bedrock) {
            glm::mat4 pose = glm::translate(glm::mat4(1.0f), base + 0.5f);
            pose = glm::rotate(pose, d.yaw * kDeg, glm::vec3(0, 1, 0));
            pose = glm::translate(pose, glm::vec3(-0.5f));
            pose = glm::scale(pose, glm::vec3(1.0f / 16.0f));
            std::vector<ui::special::Part> parts;
            ui::special::AddDecoratedPot(parts, pose, d.sherds);
            const FaceShading shading = bedrock ? FaceShading::Bedrock : FaceShading::Java;
            for (ui::special::Part& part : parts) {
                BlockEntityPiece& piece = pieces.emplace_back();
                piece.texture = std::move(part.texture);
                piece.block = "minecraft:decorated_pot";
                for (const attachable::Quad& q : part.quads)
                    AddQuad(piece, q.p[1], q.p[0], q.p[3], q.p[2], q.uv[1].x, q.uv[1].y, q.uv[3].x, q.uv[3].y,
                            {.face = packLit ? 1.0f : FaceLight(shading, q.n)});
            }
        }

        void EmitSignBoard(BlockEntityPiece& piece, const BlockEntityDraw& d, const Placement& at,
                           bool packLit, bool bedrock) {
            piece.texture = d.signTexture;
            piece.block = d.hanging ? "minecraft:oak_hanging_sign" : "minecraft:oak_sign";
            glm::mat4 turn(1.0f);
            turn[0] = {at.cs, 0, at.sn, 0};
            turn[2] = {-at.sn, 0, at.cs, 0};
            const glm::vec3 joint = d.hanging ? glm::vec3(0, 10, 0)
                                    : d.wall  ? glm::vec3(0, 3, -7)
                                              : glm::vec3(0, 8, 0);
            const float size = d.hanging ? 1.0f : 2.0f / 3.0f;
            glm::mat4 place = glm::translate(glm::mat4(1.0f), at.base + glm::vec3(0.5f, 0, 0.5f)) * turn;
            place = glm::scale(place, glm::vec3(1.0f / 16.0f));
            place = glm::scale(glm::translate(place, joint), glm::vec3(size, -size, -size));
            const auto box = [&](const SkullBox& b, const glm::mat4& m) {
                EmitBox(piece, m, b, 0.0f, glm::vec3(1.0f), {64, 32}, packLit, bedrock);
            };
            if (!d.hanging) {
                box({0, -12, -14, -1, 24, 12, 2, 0, 0, 0, false}, place);
                if (!d.wall)
                    box({0, -1, -2, -1, 2, 14, 2, 0, 14, 0, false}, place);
                return;
            }
            box({0, -7, 0, -1, 14, 10, 2, 0, 12, 0, false}, place);
            if (d.wall)
                box({0, -8, -6, -2, 16, 2, 4, 0, 0, 0, false}, place);
            if (d.chainsMeet) {
                box({0, -6, -6, 0, 12, 6, 0, 14, 6, 0, false}, place);
                return;
            }
            for (const float x : {-5.0f, 5.0f})
                for (const bool other : {false, true})
                    box({0, -1.5f, 0, 0, 3, 6, 0, other ? 6.0f : 0.0f, 6, 0, false},
                        glm::rotate(glm::translate(place, glm::vec3(x, -6, 0)),
                                    (other ? 45.0f : -45.0f) * kDeg, glm::vec3(0, 1, 0)));
        }

        // False when the letters change by themselves.
        bool EmitSignText(BlockEntityPiece& piece, const BlockEntityDraw& d, const Placement& at,
                          ui::McFont& font) {
            bool still = true;
            const glm::vec3& base = at.base;
            const auto rotate = [&](float lx, float lz, float& ox, float& oz) {
                at.Rotate(lx, lz, ox, oz);
            };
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
                const std::vector<std::string> lines = WrapSignText(font, body, maxWidth, 4);
                const float dir = frontSide ? 1.0f : -1.0f;
                const float rx = frontSide ? 1.0f : -1.0f;
                const float baseR = static_cast<float>(argb & 0xFF) / 255.0f,
                            baseG = static_cast<float>((argb >> 8) & 0xFF) / 255.0f,
                            baseB = static_cast<float>((argb >> 16) & 0xFF) / 255.0f;
                const glm::vec3 ink(baseB, baseG, baseR);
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
                        still &= !style.obfuscated;
                        const ui::McFont::Glyph& g = font.Get(style.obfuscated ? font.Obfuscated(cp) : cp);
                        if (g.width > 0) {
                            const BlockEntityPiece::Shade shade{.tint = g.colored ? glm::vec3(1.0f) : col,
                                                                .lit = !g.colored && !glow};
                            for (int pass = 0; pass < (bold ? 2 : 1); pass++) {
                                const float gx0 = pen + g.left + static_cast<float>(pass),
                                            gx1 = gx0 + static_cast<float>(g.width);
                                const auto corner = [&](float gx, float gy) {
                                    float ox, oz;
                                    const float lx = 0.5f + rx * gx * scale, lz = planeZ + dir * 0.0f;
                                    rotate(lx, lz, ox, oz);
                                    return base + glm::vec3(ox, centerY - gy * scale, oz);
                                };
                                const glm::vec3 p0 = corner(gx0, y0 + g.top + g.height),
                                                p1 = corner(gx1, y0 + g.top + g.height),
                                                p2 = corner(gx1, y0 + g.top), p3 = corner(gx0, y0 + g.top);
                                AddQuad(piece, p0, p1, p2, p3, g.u0, g.v1, g.u1, g.v0, shade);
                            }
                        }
                        pen += static_cast<float>(g.advance) + (bold ? 1.0f : 0.0f);
                    }
                }
            };
            emit(d.front, d.frontColor, d.frontGlow, true, frontZ);
            emit(d.back, d.backColor, d.backGlow, false, backZ);
            return still;
        }

        // Whether the pieces stay the same until the block entity or the style changes.
        bool BuildPieces(std::vector<BlockEntityPiece>& pieces, const BlockEntityDraw& d,
                         const BlockEntityScene& scene) {
            const float ryRad = d.yaw * kDeg;
            const Placement at{glm::vec3(static_cast<float>(d.origin.x), static_cast<float>(d.origin.y),
                                         static_cast<float>(d.origin.z)),
                               std::cos(ryRad), std::sin(ryRad)};
            switch (d.kind) {
            case BlockEntityDraw::Kind::Bed:
                EmitBed(pieces.emplace_back(), at, scene.packLit, scene.bedrockStyle);
                return true;
            case BlockEntityDraw::Kind::Model:
                EmitModel(pieces, d, at, scene.packLit, scene.bedrockStyle, scene.worldTicks);
                return SkullModelFor(d.model).flagPart < 0;
            case BlockEntityDraw::Kind::MovingBlock:
            case BlockEntityDraw::Kind::EndPortal:
            case BlockEntityDraw::Kind::Beacon:
                return true;
            case BlockEntityDraw::Kind::DecoratedPot:
                EmitDecoratedPot(pieces, d, at.base, scene.packLit, scene.bedrockStyle);
                return true;
            case BlockEntityDraw::Kind::Sign:
                if (!d.signTexture.empty())
                    EmitSignBoard(pieces.emplace_back(), d, at, scene.packLit, scene.bedrockStyle);
                return !scene.font || (d.front.empty() && d.back.empty()) ||
                       EmitSignText(pieces.emplace_back(), d, at, *scene.font);
            }
            return true;
        }
    }

    bool BuildChestCrackMesh(const std::vector<BlockEntityDraw>& draws, glm::ivec3 target, MeshBatch& mesh) {
        for (const auto& d : draws) {
            if (d.kind != BlockEntityDraw::Kind::Model || IsPistonArm(d) || d.origin.y != target.y)
                continue;
            const auto delta = d.origin - glm::dvec3(target);
            if (std::abs(delta.x) + std::abs(delta.z) > 1)
                continue;
            const auto& def = SkullModelFor(d.model);
            if (def.lidPart < 0)
                continue;

            // Both halves share one model. Work in block-local coordinates so the
            // small depth offset survives even far from the world origin.
            const auto place = SkullPlacement(d, glm::vec3(delta));
            const bool second = delta.x != 0 || delta.z != 0;
            if (second) {
                const glm::vec3 centre(place * glm::vec4(16, 0, 0, 1));
                if (def.boxes.front().w <= 16 || std::abs(centre.x - 0.5f) > 0.01f ||
                    std::abs(centre.z - 0.5f) > 0.01f)
                    continue;
            }
            for (const auto& box : def.boxes) {
                const auto posed = place * SkullPartMatrix(def, box.part, LidMotion(def, d));
                const auto rest = SkullPartMatrix(def, box.part);
                const auto closed = place * rest;
                glm::vec3 lo(box.x, box.y, box.z), hi = lo + glm::vec3(box.w, box.h, box.d);
                // The seam is not an exposed face. Clip the latch as well as the lid.
                const float seam = 8.0f - rest[3].x;
                const bool cutLeft = second && lo.x < seam, cutRight = !second && hi.x > seam;
                if (cutLeft)
                    lo.x = seam;
                if (cutRight)
                    hi.x = seam;
                if (hi.x <= lo.x)
                    continue;
                for (int axis = 0; axis < 3; ++axis) {
                    const int u = (axis + 1) % 3, v = (axis + 2) % 3;
                    const glm::vec3 normal = glm::abs(glm::vec3(closed[axis]));
                    const bool flat = normal.y > normal.x && normal.y > normal.z;
                    for (int side : {0, 1}) {
                        if (axis == 0 && (side ? cutRight : cutLeft))
                            continue;
                        const auto start = static_cast<uint32_t>(mesh.vertices.size());
                        for (int corner : {0, 1, 3, 2}) {
                            glm::vec3 p = lo;
                            p[axis] = side ? hi[axis] : lo[axis];
                            p[u] = (corner & 1) ? hi[u] : lo[u];
                            p[v] = (corner & 2) ? hi[v] : lo[v];
                            // Project once in the closed pose so the pattern follows the lid.
                            const glm::vec3 q(closed * glm::vec4(p, 1));
                            const float a = !flat && normal.x > normal.z ? q.z : q.x;
                            const float b = flat ? q.z : 1 - q.y;
                            constexpr float offset = 0.002f * 16; // model pixels
                            p[axis] += side ? offset : -offset;
                            const glm::vec3 pos(posed * glm::vec4(p, 1));
                            mesh.vertices.push_back({pos.x, pos.y, pos.z, 0xffffffffu, a, b});
                        }
                        for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                            mesh.indices.push_back(start + (side ? (4 - i) % 4 : i));
                    }
                }
            }
            return true;
        }
        return false;
    }

    const char* BedBlockName(int color) {
        static const char* const kBedBlocks[] = {
            "minecraft:white_bed",      "minecraft:orange_bed", "minecraft:magenta_bed",
            "minecraft:light_blue_bed", "minecraft:yellow_bed", "minecraft:lime_bed",
            "minecraft:pink_bed",       "minecraft:gray_bed",   "minecraft:light_gray_bed",
            "minecraft:cyan_bed",       "minecraft:purple_bed", "minecraft:blue_bed",
            "minecraft:brown_bed",      "minecraft:green_bed",  "minecraft:red_bed",
            "minecraft:black_bed"};
        return kBedBlocks[color];
    }

    std::string BedTextureName(int color) {
        return std::string("bed_") + kDyeNames[color] + ".png";
    }

    // The bounds come from the quads of the last time it was drawn. Before that they are the ones that
    // the frustum test uses, which hold for every kind.
    static void RecordBlockEntity(PluginCull& cull, const BlockEntityDraw& d,
                                  const std::vector<BlockEntityPiece>& pieces, bool hidden) {
        auto& record = cull.blocks.emplace_back();
        record.cell = glm::ivec3(glm::floor(d.origin));
        record.hidden = hidden;
        record.lo = d.origin + glm::dvec3(-1.0, -0.5, -1.0);
        record.hi = d.origin + glm::dvec3(2.0, 1.5, 2.0);
        bool any = false;
        for (const BlockEntityPiece& piece : pieces)
            for (const UiVertex& vertex : piece.vertices) {
                const glm::dvec3 at(vertex.x, vertex.y, vertex.z);
                record.lo = any ? glm::min(record.lo, at) : at;
                record.hi = any ? glm::max(record.hi, at) : at;
                any = true;
            }
    }

    const BlockEntityBatches& BuildBlockEntityBatches(const std::vector<BlockEntityDraw>& draws,
                                                      const BlockEntityScene& scene,
                                                      BlockEntityPieces& pieces) {
        BlockEntityBatches& out = pieces.batches;
        const auto empty = [](MeshBatch& batch) {
            batch.vertices.clear();
            batch.indices.clear();
            batch.light.clear();
        };
        empty(out.text);
        out.beds = decltype(out.beds)(); // a used map would list the colours in another order
        for (auto& [texture, batch] : out.models) {
            empty(batch);
            batch.overlay = false;
        }
        glm::ivec2 curLevels(-1, -1);
        const auto sync = [&](MeshBatch& batch) {
            if (!scene.packLit)
                return;
            while (batch.light.size() < batch.vertices.size() * 2) {
                batch.light.push_back(static_cast<int8_t>(curLevels.x));
                batch.light.push_back(static_cast<int8_t>(curLevels.y));
            }
        };
        BlockEntityPieces::Style style{.packLit = scene.packLit, .bedrock = scene.bedrockStyle};
        if (scene.font) {
            style.javaMetrics = scene.font->JavaMetrics();
            style.fontVersion = scene.font->Version();
            style.fontRevision = scene.font->Revision();
        }
        ++pieces.frame;
        size_t kept = 0;
        for (const BlockEntityDraw& d : draws) {
            if (d.kind == BlockEntityDraw::Kind::MovingBlock || d.kind == BlockEntityDraw::Kind::EndPortal ||
                d.kind == BlockEntityDraw::Kind::Beacon)
                continue;
            const bool sign = d.kind == BlockEntityDraw::Kind::Sign;
            const glm::dvec3 centre = BlockEntityCentre(d);
            const bool board = sign && !d.signTexture.empty();
            const bool text = sign && !(d.front.empty() && d.back.empty()) && scene.signTextAvailable &&
                              scene.font && BlockEntityInRange(d.kind, d.origin, scene.camera);
            if (!board && !BlockEntityInRange(d.kind, d.origin, scene.camera))
                continue;
            BlockEntityPieces::Entry& entry = pieces.entries[d.origin];
            kept += entry.frame != pieces.frame;
            entry.frame = pieces.frame;
            if (sign && !text && !board)
                continue;
            const bool hidden = scene.pluginCull && scene.pluginCull->blockEntity &&
                                scene.pluginCull->blockEntity(glm::ivec3(glm::floor(d.origin)));
            if (scene.pluginCull)
                RecordBlockEntity(*scene.pluginCull, d, entry.pieces, hidden);
            if (hidden)
                continue;
            const float above = IsPistonArm(d) ? 1.0f : 0.5f;
            if (scene.frustum &&
                !scene.frustum->Visible(
                    static_cast<float>(d.origin.x) - 1.0f, static_cast<float>(d.origin.y) - above,
                    static_cast<float>(d.origin.z) - 1.0f, static_cast<float>(d.origin.x) + 2.0f,
                    static_cast<float>(d.origin.y) + 1.0f + above, static_cast<float>(d.origin.z) + 2.0f))
                continue;
            if (scene.sectionReached && !scene.sectionReached(static_cast<int>(std::floor(d.origin.x)) >> 4,
                                                              static_cast<int>(std::floor(d.origin.y)) >> 4,
                                                              static_cast<int>(std::floor(d.origin.z)) >> 4))
                continue;
            glm::vec3 light(1.0f);
            if (scene.packLit) {
                curLevels = scene.lightLevels ? scene.lightLevels(centre) : glm::ivec2(-1, -1);
            } else if (scene.light) {
                light = scene.light(centre);
            }
            if (!entry.ready || entry.style != style || entry.draw != d) {
                entry.pieces.clear();
                entry.ready = BuildPieces(entry.pieces, d, scene);
                if (entry.ready) {
                    entry.draw = d;
                    entry.style = style;
                }
            }
            if (scene.pluginCull)
                scene.pluginCull->blocks.back().drawn = true;
            for (const BlockEntityPiece& piece : entry.pieces) {
                if (piece.texture.empty()) {
                    if (sign && !text)
                        continue;
                    MeshBatch& batch = sign ? out.text : out.beds[std::clamp(d.color, 0, 15)];
                    Append(batch, piece, light);
                    sync(batch);
                    continue;
                }
                OverlayMeshBatch& batch = out.models[piece.texture];
                batch.block = piece.block;
                batch.overlay |= piece.overlay;
                Append(batch, piece, light);
                sync(batch);
            }
        }
        if (pieces.entries.size() != kept)
            std::erase_if(pieces.entries, [&](const auto& known) {
                return known.second.frame != pieces.frame;
            });
        std::erase_if(out.models, [](const auto& model) {
            return model.second.vertices.empty();
        });
        return out;
    }
}
