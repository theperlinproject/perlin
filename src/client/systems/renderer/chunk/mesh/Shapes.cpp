#include "client/systems/renderer/chunk/mesh/BlockMesher.hpp"
#include "world/level/block/PlacementState.hpp"

#include <cmath>

namespace perlin::mesh_detail {
    static void PlantOffset(int x, int z, const std::string& tex, bool doublePlant, float& dx, float& dy,
                            float& dz) {
        dx = dy = dz = 0.0f;
        static const char* const names[] = {"grass",      "fern",      "flower",   "poppy",       "dandelion",
                                            "tulip",      "orchid",    "allium",   "azure",       "daisy",
                                            "cornflower", "lily_of",   "rose",     "peony",       "lilac",
                                            "sunflower",  "dead_bush", "deadbush", "double_plant"};
        bool offset = false;
        for (const char* name : names)
            if (tex.contains(name))
                offset = true;
        if (!offset)
            return;
        int64_t seed = static_cast<int64_t>(static_cast<int32_t>(static_cast<uint32_t>(x) * 3129871u)) ^
                       static_cast<int64_t>(z) * 116129781LL;
        seed = seed * seed * 42317861LL + seed * 11LL;
        seed >>= 16;
        dx = std::clamp((static_cast<float>(seed & 15) / 15.0f - 0.5f) * 0.5f, -0.25f, 0.25f);
        dz = std::clamp((static_cast<float>((seed >> 8) & 15) / 15.0f - 0.5f) * 0.5f, -0.25f, 0.25f);
        if (!doublePlant && (tex.contains("tallgrass") || tex.contains("fern")))
            dy = (static_cast<float>((seed >> 4) & 15) / 15.0f - 1.0f) * 0.2f;
    }

    static void EmitBox(Tessellator& tess, const CellLight& light, TerrainLighting terrainLighting, float bx,
                        float by, float bz, float x0, float y0, float z0, float x1, float y1, float z1,
                        int tTop, int tSide, int tBottom, float inset = 0.002f, bool projectUV = false) {
        const float e = inset;
        x0 += e;
        y0 += e;
        z0 += e;
        x1 -= e;
        y1 -= e;
        z1 -= e;
        struct BF {
            int axis;
            float dir;
            int tile;
            float shade;
        };
        const BF faces[6] = {{1, 1, tTop, VerticalFaceShade(terrainLighting, true)},
                             {1, -1, tBottom, VerticalFaceShade(terrainLighting, false)},
                             {0, 1, tSide, kShadeX},
                             {0, -1, tSide, kShadeX},
                             {2, 1, tSide, kShadeZ},
                             {2, -1, tSide, kShadeZ}};
        for (auto [axis, dir, tile, shade] : faces) {
            if (!tile)
                continue;
            float u0, v0, u1, v1;
            BlockLibrary::TileUV(tile, u0, v0, u1, v1);
            float v[4][3];
            if (axis == 0) {
                float X = dir > 0 ? x1 : x0;
                v[0][0] = X;
                v[0][1] = y0;
                v[0][2] = z0;
                v[1][0] = X;
                v[1][1] = y0;
                v[1][2] = z1;
                v[2][0] = X;
                v[2][1] = y1;
                v[2][2] = z1;
                v[3][0] = X;
                v[3][1] = y1;
                v[3][2] = z0;
            } else if (axis == 1) {
                float Y = dir > 0 ? y1 : y0;
                v[0][0] = x0;
                v[0][1] = Y;
                v[0][2] = z0;
                v[1][0] = x1;
                v[1][1] = Y;
                v[1][2] = z0;
                v[2][0] = x1;
                v[2][1] = Y;
                v[2][2] = z1;
                v[3][0] = x0;
                v[3][1] = Y;
                v[3][2] = z1;
            } else {
                float Z = dir > 0 ? z1 : z0;
                v[0][0] = x0;
                v[0][1] = y0;
                v[0][2] = Z;
                v[1][0] = x1;
                v[1][1] = y0;
                v[1][2] = Z;
                v[2][0] = x1;
                v[2][1] = y1;
                v[2][2] = Z;
                v[3][0] = x0;
                v[3][1] = y1;
                v[3][2] = Z;
            }
            float uv[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
            if (projectUV) {
                // Use block-local coordinates so neighbouring pieces share a continuous tile.
                // Tessellator takes clockwise faces when viewed from outside.
                if ((axis == 2) == (dir > 0))
                    std::swap(v[1], v[3]);
                for (int i = 0; i < 4; ++i) {
                    const auto [x, y, z] = v[i];
                    const float u = axis == 0 ? (dir > 0 ? 1 - z : z) : (axis == 2 && dir < 0 ? 1 - x : x);
                    const float t = axis == 1 ? (dir > 0 ? z : 1 - z) : 1 - y;
                    uv[i][0] = u0 + u * (u1 - u0);
                    uv[i][1] = v0 + t * (v1 - v0);
                }
            }
            for (auto& i : v) {
                i[0] += bx;
                i[1] += by;
                i[2] += bz;
            }
            float col[4][3] = {
                {shade, shade, shade}, {shade, shade, shade}, {shade, shade, shade}, {shade, shade, shade}};
            tess.AddQuad(v, col, uv, false, light.block, light.sky);
        }
    }

    void BlockMesher::EmitStairLike(BlockCtx& blk) {
        const BlockAppearance* app = blk.app;
        const CellLight cellLight = OwnLight(blk.x, blk.y, blk.z, blk.id);
        const float bx = blk.bx;
        const float by = blk.by;
        const float bz = blk.bz;
        const GeomInfo& gi = *blk.gi;
        const uint32_t bhash = blk.bhash;

        int ct = PickTile(app->varTop, app->top, bhash);
        int cs = PickTile(app->varSide, app->side, bhash);
        int cb = PickTile(app->varBottom, app->bottom, bhash);
        auto rotXZ = [&](float lx, float lz, int dir, float& ox, float& oz) {
            switch (dir & 3) {
            case 0:
                ox = lx;
                oz = lz;
                break;
            case 1:
                ox = 1 - lx;
                oz = 1 - lz;
                break;
            case 2:
                ox = 1 - lz;
                oz = lx;
                break;
            default:
                ox = lz;
                oz = 1 - lx;
                break;
            }
        };
        auto emitRot = [&](float lx0, float ly0, float lz0, float lx1, float ly1, float lz1, int dir,
                           bool flipY) {
            float ax0 = lx0, az0 = lz0, ax1 = lx1, az1 = lz1;
            float ox0, oz0, ox1, oz1;
            rotXZ(ax0, az0, dir, ox0, oz0);
            rotXZ(ax1, az1, dir, ox1, oz1);
            float rx0 = ox0 < ox1 ? ox0 : ox1, rx1 = ox0 < ox1 ? ox1 : ox0;
            float rz0 = oz0 < oz1 ? oz0 : oz1, rz1 = oz0 < oz1 ? oz1 : oz0;
            float ry0 = flipY ? 1 - ly1 : ly0, ry1 = flipY ? 1 - ly0 : ly1;
            // The stair half-blocks share surfaces. Insetting each half
            // independently creates a visible crack along every step.
            EmitBox(tess, cellLight, terrainLighting, bx, by, bz, rx0, ry0, rz0, rx1, ry1, rz1, ct, cs, cb,
                    gi.stair ? 0.0f : 0.002f);
        };
        if (gi.stair) {
            float yA0 = gi.stairTop ? 0.5f : 0.0f;
            float yA1 = gi.stairTop ? 1.0f : 0.5f;
            float yB0 = gi.stairTop ? 0.0f : 0.5f;
            float yB1 = gi.stairTop ? 0.5f : 1.0f;
            emitRot(0, yA0, 0, 1, yA1, 1, gi.stairDir, false);
            switch (gi.stairCorner) {
            case 1:
                emitRot(0.5f, yB0, 0, 1, yB1, 1, gi.stairDir, false);
                emitRot(0, yB0, 0, 0.5f, yB1, 0.5f, gi.stairDir, false);
                break;
            case 2:
                emitRot(0.5f, yB0, 0, 1, yB1, 1, gi.stairDir, false);
                emitRot(0, yB0, 0.5f, 0.5f, yB1, 1, gi.stairDir, false);
                break;
            case 3:
                emitRot(0.5f, yB0, 0, 1, yB1, 0.5f, gi.stairDir, false);
                break;
            case 4:
                emitRot(0.5f, yB0, 0.5f, 1, yB1, 1, gi.stairDir, false);
                break;
            default:
                emitRot(0.5f, yB0, 0, 1, yB1, 1, gi.stairDir, false);
                break;
            }
        } else if (gi.fence) {
            EmitBox(tess, cellLight, terrainLighting, bx, by, bz, 6 / 16.0f, 0, 6 / 16.0f, 10 / 16.0f, 1,
                    10 / 16.0f, ct, cs, cb);
            const float armY0 = 11 / 16.0f, armY1 = 15 / 16.0f;
            if (gi.fenceArm[0])
                EmitBox(tess, cellLight, terrainLighting, bx, by, bz, 10 / 16.0f, armY0, 6 / 16.0f, 1, armY1,
                        10 / 16.0f, ct, cs, cb);
            if (gi.fenceArm[1])
                EmitBox(tess, cellLight, terrainLighting, bx, by, bz, 0, armY0, 6 / 16.0f, 6 / 16.0f, armY1,
                        10 / 16.0f, ct, cs, cb);
            if (gi.fenceArm[2])
                EmitBox(tess, cellLight, terrainLighting, bx, by, bz, 6 / 16.0f, armY0, 10 / 16.0f,
                        10 / 16.0f, armY1, 1, ct, cs, cb);
            if (gi.fenceArm[3])
                EmitBox(tess, cellLight, terrainLighting, bx, by, bz, 6 / 16.0f, armY0, 0, 10 / 16.0f, armY1,
                        6 / 16.0f, ct, cs, cb);
        } else if (gi.wall) {
            auto piece = [&](int x0, int z0, int x1, int z1, int height) {
                EmitBox(tess, cellLight, terrainLighting, bx, by, bz, x0 / 16.0f, 0, z0 / 16.0f, x1 / 16.0f,
                        height / 16.0f, z1 / 16.0f, ct, cs, cb, 0.0f, true);
            };
            const auto& [east, west, south, north] = gi.wallArm;
            auto height = [](int arm) {
                return arm == 2 ? 16 : 14;
            };
            if (!gi.wallPost && east && east == west && !north && !south) {
                piece(0, 5, 16, 11, height(east));
            } else if (!gi.wallPost && north && north == south && !east && !west) {
                piece(5, 0, 11, 16, height(north));
            } else {
                const bool post = gi.wallPost || !(east || west || north || south);
                const int edge = post ? 4 : 5;
                piece(edge, edge, 16 - edge, 16 - edge,
                      post ? 16 : height(std::max({east, west, south, north})));
                if (east)
                    piece(16 - edge, 5, 16, 11, height(east));
                if (west)
                    piece(0, 5, edge, 11, height(west));
                if (south)
                    piece(5, 16 - edge, 11, 16, height(south));
                if (north)
                    piece(5, 0, 11, edge, height(north));
            }
        } else {
            float x0 = (1 + 2 * gi.cakeBites) / 16.0f;
            if (x0 < 0)
                x0 = 0;
            if (x0 > 15 / 16.0f)
                x0 = 15 / 16.0f;
            EmitBox(tess, cellLight, terrainLighting, bx, by, bz, x0, 0, 1 / 16.0f, 15 / 16.0f, 8 / 16.0f,
                    15 / 16.0f, ct, cs, cb);
        }
    }

    // A core with an arm to every neighbour. A side without one has a knob of 0, 1 or 2 pixels, chosen by
    // the position.
    void BlockMesher::EmitChorusPlant(BlockCtx& blk) {
        const BlockAppearance& app = *blk.app;
        const CellLight light = OwnLight(blk.x, blk.y, blk.z, blk.id);
        const auto box = [&](const std::array<int, 3>& lo, const std::array<int, 3>& hi) {
            EmitBox(tess, light, terrainLighting, blk.bx, blk.by, blk.bz, lo[0] / 16.0f, lo[1] / 16.0f,
                    lo[2] / 16.0f, hi[0] / 16.0f, hi[1] / 16.0f, hi[2] / 16.0f, app.top, app.side, app.bottom,
                    0.0f, true);
        };
        box({4, 4, 4}, {12, 12, 12});
        static constexpr int kKnobs[4][6] = {
            {1, 1, 2, 0, 0, 1}, {2, 0, 1, 1, 1, 2}, {1, 1, 0, 2, 1, 1}, {0, 2, 1, 1, 2, 0}};
        const auto& knobs = kKnobs[std::abs(baseX + blk.x + blk.y + baseZ + blk.z) % 4];
        static constexpr int kAxis[6] = {0, 0, 2, 2, 1, 1};
        for (int side = 0; side < 6; ++side) {
            const bool arm = (*blk.gi->chorusArms)[side];
            const int length = arm ? 4 : knobs[side];
            if (length == 0)
                continue;
            const int edge = !arm && length == 2 ? 5 : 4;
            std::array<int, 3> lo{edge, edge, edge}, hi{16 - edge, 16 - edge, 16 - edge};
            const int axis = kAxis[side];
            const bool positive = side == 0 || side == 2 || side == 4;
            lo[axis] = positive ? 12 : 4 - length;
            hi[axis] = positive ? 12 + length : 4;
            box(lo, hi);
        }
    }

    void BlockMesher::EmitFlat(BlockCtx& blk) {
        const int x = blk.x;
        const int y = blk.y;
        const int z = blk.z;
        const BlockAppearance* app = blk.app;
        const CellLight cellLight = OwnLight(blk.x, blk.y, blk.z, blk.id);
        const float bx = blk.bx;
        const float by = blk.by;
        const float bz = blk.bz;
        const GeomInfo& gi = *blk.gi;
        const uint32_t bhash = blk.bhash;

        const std::vector<int>& fv = app->varTop.empty() ? app->varSide : app->varTop;
        int tile = PickTile(fv, app->top ? app->top : app->side, bhash);
        float baseRGB[3];
        bool maskGrey = !library || library->SaturationOf(tile) < 0.25f;
        if (app->hasCarriedRGB && maskGrey) {
            baseRGB[0] = app->carriedR;
            baseRGB[1] = app->carriedG;
            baseRGB[2] = app->carriedB;
        } else {
            auto tc = BiomeTintFor(blk, app->texTop.empty() ? app->texSide : app->texTop, tile, true);
            baseRGB[0] = tc[0];
            baseRGB[1] = tc[1];
            baseRGB[2] = tc[2];
            if (!tc[3]) {
                if (app->tintTop) {
                    baseRGB[0] = app->tintR;
                    baseRGB[1] = app->tintG;
                    baseRGB[2] = app->tintB;
                } else {
                    baseRGB[0] = baseRGB[1] = baseRGB[2] = 1.0f;
                }
            }
        }
        float u0, v0uv, u1, v1uv;
        BlockLibrary::TileUV(tile, u0, v0uv, u1, v1uv);
        float h = 0.0625f;
        if (gi.snowH >= 0)
            h = (gi.snowH + 1) * 2.0f / 16.0f;
        else if (app->texTop.contains("snow") || app->texSide.contains("snow"))
            h = 0.125f;
        float inset = 0;
        if (gi.growth >= 0) {
            float cov = 0.5f + 0.5f * (gi.growth + 1) / 8.0f;
            inset = (1.0f - cov) * 0.5f;
        }
        float fx0 = bx + inset, fx1 = bx + 1 - inset;
        float fz0 = bz + inset, fz1 = bz + 1 - inset;
        float top[4][3] = {{fx0, by + h, fz0}, {fx1, by + h, fz0}, {fx1, by + h, fz1}, {fx0, by + h, fz1}};
        float uv[4][2] = {{u0, v0uv}, {u1, v0uv}, {u1, v1uv}, {u0, v1uv}};
        {
            int rot = (bhash >> 2) & 3;
            float base[4][2] = {{u0, v0uv}, {u1, v0uv}, {u1, v1uv}, {u0, v1uv}};
            for (int i = 0; i < 4; i++) {
                uv[i][0] = base[(i + rot) & 3][0];
                uv[i][1] = base[(i + rot) & 3][1];
            }
        }
        const float topShade = VerticalFaceShade(terrainLighting, true);
        float col[4][3];
        for (auto& i : col) {
            i[0] = baseRGB[0] * topShade;
            i[1] = baseRGB[1] * topShade;
            i[2] = baseRGB[2] * topShade;
        }
        tess.AddQuad(top, col, uv, false, cellLight.block, cellLight.sky);
        float sideUv[4][2] = {{u0, v1uv}, {u1, v1uv}, {u1, v1uv}, {u0, v1uv}};
        (void)sideUv;
        float px[4][3] = {{fx1, by + h, fz0}, {fx1, by, fz0}, {fx1, by, fz1}, {fx1, by + h, fz1}};
        float nx[4][3] = {{fx0, by + h, fz1}, {fx0, by, fz1}, {fx0, by, fz0}, {fx0, by + h, fz0}};
        float pz[4][3] = {{fx0, by + h, fz1}, {fx0, by, fz1}, {fx1, by, fz1}, {fx1, by + h, fz1}};
        float nz[4][3] = {{fx1, by + h, fz0}, {fx1, by, fz0}, {fx0, by, fz0}, {fx0, by + h, fz0}};
        float scol[4][3];
        for (auto& i : scol) {
            i[0] = baseRGB[0] * kShadeX;
            i[1] = baseRGB[1] * kShadeX;
            i[2] = baseRGB[2] * kShadeX;
        }
        float uvS[4][2] = {{u0, v0uv}, {u0, v0uv}, {u1, v0uv}, {u1, v0uv}};
        if (cache.Get(x + 1, y, z) == 0)
            tess.AddQuad(px, scol, uvS, false, cellLight.block, cellLight.sky);
        if (cache.Get(x - 1, y, z) == 0)
            tess.AddQuad(nx, scol, uvS, false, cellLight.block, cellLight.sky);
        if (!UsesJavaLighting(terrainLighting))
            for (auto& c : scol)
                for (int channel = 0; channel < 3; ++channel)
                    c[channel] = baseRGB[channel] * kShadeZ;
        if (cache.Get(x, y, z + 1) == 0)
            tess.AddQuad(pz, scol, uvS, false, cellLight.block, cellLight.sky);
        if (cache.Get(x, y, z - 1) == 0)
            tess.AddQuad(nz, scol, uvS, false, cellLight.block, cellLight.sky);
    }

    // Dust runs to its neighbours and up the blocks beside it, straight on from a single one and to all
    // sides from none.
    void BlockMesher::EmitDust(BlockCtx& blk) {
        const auto& names = BlockRegistry::Instance();
        const int x = blk.x, y = blk.y, z = blk.z;
        const auto dustAt = [&](int px, int py, int pz) {
            const uint16_t id = cache.Get(px, py, pz);
            return id != 0 && GeomFor(id).dust;
        };
        enum { North, South, West, East };
        constexpr int kStep[4][2] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
        const bool open = !cache.Occ(x, y + 1, z);
        bool arm[4], climbs[4];
        int arms = 0, last = North;
        for (int side = North; side <= East; ++side) {
            const int nx = x + kStep[side][0], nz = z + kStep[side][1];
            const uint16_t beside = cache.Get(nx, y, nz);
            const bool solid = cache.Occ(nx, y, nz) != 0;
            const bool above = open && dustAt(nx, y + 1, nz);
            climbs[side] = above && solid;
            arm[side] = above || (beside != 0 && LeadsRedstoneWire(names, beside, side + 2)) ||
                        (!solid && dustAt(nx, y - 1, nz));
            if (arm[side]) {
                ++arms;
                last = side;
            }
        }
        for (int side = North; side <= East; ++side)
            if (arms == 0 || (arms == 1 && side == (last ^ 1)))
                arm[side] = true;

        const BlockAppearance& app = *blk.app;
        const int crossTile = app.top ? app.top : app.side, lineTile = app.side ? app.side : app.top;
        const auto tint = BiomeTintFor(blk, app.texTop.empty() ? app.texSide : app.texTop, crossTile, true);
        const CellLight light = OwnLight(x, y, z, blk.id);
        const auto emit = [&](const float (&at)[4][3], const float (&uv)[4][2], float shade) {
            float col[4][3];
            for (auto& corner : col)
                for (size_t i = 0; i < 3; ++i)
                    corner[i] = tint[i] * shade;
            tess.AddQuad(at, col, uv, false, light.block, light.sky);
        };
        constexpr float kGap = 1.0f / 64.0f;
        const float bx = blk.bx, by = blk.by, bz = blk.bz, floor = by + kGap;
        const bool alongX = arm[West] || arm[East], alongZ = arm[North] || arm[South];
        const bool line = alongX != alongZ;
        float u0, v0, u1, v1;
        BlockLibrary::TileUV(line ? lineTile : crossTile, u0, v0, u1, v1);
        // The end of an arm that is not there is cut off.
        constexpr float kArm = 5.0f / 16.0f;
        const float west = line || arm[West] ? 0 : kArm, east = line || arm[East] ? 1 : 1 - kArm;
        const float north = line || arm[North] ? 0 : kArm, south = line || arm[South] ? 1 : 1 - kArm;
        const float flat[4][3] = {{bx + west, floor, bz + north},
                                  {bx + east, floor, bz + north},
                                  {bx + east, floor, bz + south},
                                  {bx + west, floor, bz + south}};
        float uv[4][2];
        for (int i = 0; i < 4; ++i) {
            const float across = i == 1 || i == 2 ? east : west, down = i >= 2 ? south : north;
            // The picture of the line runs from left to right.
            const bool turned = line && alongZ;
            uv[i][0] = std::lerp(u0, u1, turned ? down : across);
            uv[i][1] = std::lerp(v0, v1, turned ? across : down);
        }
        emit(flat, uv, VerticalFaceShade(terrainLighting, true));

        BlockLibrary::TileUV(lineTile, u0, v0, u1, v1);
        const float wallUv[4][2] = {{u1, v0}, {u0, v0}, {u0, v1}, {u1, v1}};
        const float top = by + 1.0f + 0.35f / 16.0f;
        if (climbs[West]) {
            const float at = bx + kGap;
            const float wall[4][3] = {{at, top, bz}, {at, by, bz}, {at, by, bz + 1}, {at, top, bz + 1}};
            emit(wall, wallUv, kShadeX);
        }
        if (climbs[East]) {
            const float at = bx + 1 - kGap;
            const float wall[4][3] = {{at, top, bz + 1}, {at, by, bz + 1}, {at, by, bz}, {at, top, bz}};
            emit(wall, wallUv, kShadeX);
        }
        const float shadeZ = UsesJavaLighting(terrainLighting) ? kShadeX : kShadeZ;
        if (climbs[North]) {
            const float at = bz + kGap;
            const float wall[4][3] = {{bx, top, at}, {bx, by, at}, {bx + 1, by, at}, {bx + 1, top, at}};
            emit(wall, wallUv, shadeZ);
        }
        if (climbs[South]) {
            const float at = bz + 1 - kGap;
            const float wall[4][3] = {{bx + 1, top, at}, {bx + 1, by, at}, {bx, by, at}, {bx, top, at}};
            emit(wall, wallUv, shadeZ);
        }
    }

    void BlockMesher::EmitWall(BlockCtx& blk) {
        const int x = blk.x;
        const int y = blk.y;
        const int z = blk.z;
        const BlockAppearance* app = blk.app;
        const CellLight cellLight = OwnLight(blk.x, blk.y, blk.z, blk.id);
        const float bx = blk.bx;
        const float by = blk.by;
        const float bz = blk.bz;

        int tile = app->side ? app->side : app->top;
        const std::string& tex = app->texSide.empty() ? app->texTop : app->texSide;
        auto tc = BiomeTintFor(blk, tex, tile, false);
        float baseRGB[3] = {tc[0], tc[1], tc[2]};
        if (!tc[3]) {
            if (app->tintSide) {
                baseRGB[0] = app->tintR;
                baseRGB[1] = app->tintG;
                baseRGB[2] = app->tintB;
            } else {
                baseRGB[0] = baseRGB[1] = baseRGB[2] = 1.0f;
            }
        }
        float u0, v0uv, u1, v1uv;
        BlockLibrary::TileUV(tile, u0, v0uv, u1, v1uv);
        float uvw[4][2] = {{u0, v1uv}, {u0, v0uv}, {u1, v0uv}, {u1, v1uv}};
        float colW[4][3];
        for (auto& i : colW) {
            i[0] = baseRGB[0];
            i[1] = baseRGB[1];
            i[2] = baseRGB[2];
        }
        constexpr float kInset = 1.0f / 16.0f;
        // Vines face the sides their state names (Bedrock's vine_direction_bits); other wall-mounted blocks
        // (ladders and the like) take the solid neighbours.
        const int vine = blk.gi ? blk.gi->vineBits : -1;
        const auto side = [&](int dx, int dz, int bit) {
            return vine >= 0 ? (vine & bit) != 0 : cache.Occ(x + dx, y, z + dz);
        };
        int quads = 0;
        if (side(1, 0, 8)) {
            float q[4][3] = {{bx + 1 - kInset, by, bz},
                             {bx + 1 - kInset, by + 1, bz},
                             {bx + 1 - kInset, by + 1, bz + 1},
                             {bx + 1 - kInset, by, bz + 1}};
            float c[4][3];
            for (int i = 0; i < 4; i++) {
                c[i][0] = colW[i][0] * kShadeX;
                c[i][1] = colW[i][1] * kShadeX;
                c[i][2] = colW[i][2] * kShadeX;
            }
            tess.AddQuad(q, c, uvw, false, cellLight.block, cellLight.sky);
            quads++;
        }
        if (side(-1, 0, 2)) {
            float q[4][3] = {{bx + kInset, by, bz + 1},
                             {bx + kInset, by + 1, bz + 1},
                             {bx + kInset, by + 1, bz},
                             {bx + kInset, by, bz}};
            float c[4][3];
            for (int i = 0; i < 4; i++) {
                c[i][0] = colW[i][0] * kShadeX;
                c[i][1] = colW[i][1] * kShadeX;
                c[i][2] = colW[i][2] * kShadeX;
            }
            tess.AddQuad(q, c, uvw, false, cellLight.block, cellLight.sky);
            quads++;
        }
        if (side(0, 1, 1)) {
            float q[4][3] = {{bx + 1, by, bz + 1 - kInset},
                             {bx + 1, by + 1, bz + 1 - kInset},
                             {bx, by + 1, bz + 1 - kInset},
                             {bx, by, bz + 1 - kInset}};
            float c[4][3];
            for (int i = 0; i < 4; i++) {
                c[i][0] = colW[i][0] * kShadeZ;
                c[i][1] = colW[i][1] * kShadeZ;
                c[i][2] = colW[i][2] * kShadeZ;
            }
            tess.AddQuad(q, c, uvw, false, cellLight.block, cellLight.sky);
            quads++;
        }
        if (side(0, -1, 4)) {
            float q[4][3] = {{bx, by, bz + kInset},
                             {bx, by + 1, bz + kInset},
                             {bx + 1, by + 1, bz + kInset},
                             {bx + 1, by, bz + kInset}};
            float c[4][3];
            for (int i = 0; i < 4; i++) {
                c[i][0] = colW[i][0] * kShadeZ;
                c[i][1] = colW[i][1] * kShadeZ;
                c[i][2] = colW[i][2] * kShadeZ;
            }
            tess.AddQuad(q, c, uvw, false, cellLight.block, cellLight.sky);
            quads++;
        }
        if (vine == 0) {
            // A vine with no side set hangs from the block above: a face just under that block's bottom.
            const float top = by + 1 - kInset;
            float q[4][3] = {{bx, top, bz}, {bx + 1, top, bz}, {bx + 1, top, bz + 1}, {bx, top, bz + 1}};
            tess.AddQuad(q, colW, uvw, false, cellLight.block, cellLight.sky);
            float r[4][3] = {{bx, top, bz + 1}, {bx + 1, top, bz + 1}, {bx + 1, top, bz}, {bx, top, bz}};
            tess.AddQuad(r, colW, uvw, false, cellLight.block, cellLight.sky);
            return;
        }
        if (quads == 0) {
            float va[4][3] = {{bx, by, bz + 1}, {bx, by + 1, bz + 1}, {bx + 1, by + 1, bz}, {bx + 1, by, bz}};
            float vb[4][3] = {{bx, by, bz}, {bx, by + 1, bz}, {bx + 1, by + 1, bz + 1}, {bx + 1, by, bz + 1}};
            tess.AddQuad(va, colW, uvw, false, cellLight.block, cellLight.sky);
            tess.AddQuad(vb, colW, uvw, false, cellLight.block, cellLight.sky);
        }
    }

    void BlockMesher::EmitFire(BlockCtx& blk) {
        const int x = blk.x;
        const int y = blk.y;
        const int z = blk.z;
        const BlockAppearance* app = blk.app;
        const CellLight cellLight = OwnLight(blk.x, blk.y, blk.z, blk.id);
        const float bx = blk.bx;
        const float by = blk.by;
        const float bz = blk.bz;
        const uint32_t bhash = blk.bhash;

        const uint16_t belowId = cache.Get(x, y - 1, z);
        const bool grounded = belowId != 0 && (cache.Occ(x, y - 1, z) || GeomFor(belowId).flammable);
        const float white[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        const float fireBlock = 15.0f;
        auto tileFor = [&](int variant) {
            return variant ? (app->bottom ? app->bottom : app->top) : app->top;
        };
        if (grounded) {
            // Bedrock crosses four inner strips and leans four more in from the block edges.
            struct Strip {
                float corners[4][3];
                int variant;
                bool mirror;
            };
            constexpr float h = 1.4f;
            constexpr Strip strips[] = {
                {{{0.2f, h, 1}, {0.7f, 0, 1}, {0.7f, 0, 0}, {0.2f, h, 0}}, 0, true},
                {{{0.8f, h, 0}, {0.3f, 0, 0}, {0.3f, 0, 1}, {0.8f, h, 1}}, 0, true},
                {{{1, h, 0.8f}, {1, 0, 0.3f}, {0, 0, 0.3f}, {0, h, 0.8f}}, 1, true},
                {{{0, h, 0.2f}, {0, 0, 0.7f}, {1, 0, 0.7f}, {1, h, 0.2f}}, 1, true},
                {{{0.1f, h, 0}, {0, 0, 0}, {0, 0, 1}, {0.1f, h, 1}}, 1, false},
                {{{0.9f, h, 1}, {1, 0, 1}, {1, 0, 0}, {0.9f, h, 0}}, 1, false},
                {{{0, h, 0.9f}, {0, 0, 1}, {1, 0, 1}, {1, h, 0.9f}}, 0, false},
                {{{1, h, 0.1f}, {1, 0, 0}, {0, 0, 0}, {0, h, 0.1f}}, 0, false},
            };
            tess.SetLayer(RenderLayer::Cutout);
            for (const Strip& strip : strips) {
                float u0, v0, u1, v1;
                BlockLibrary::TileUV(tileFor(strip.variant), u0, v0, u1, v1);
                if (strip.mirror)
                    std::swap(u0, u1);
                const float uv[4][2] = {{u0, v0}, {u0, v1}, {u1, v1}, {u1, v0}};
                float vertices[4][3];
                for (int i = 0; i < 4; ++i) {
                    vertices[i][0] = bx + strip.corners[i][0];
                    vertices[i][1] = by + strip.corners[i][1];
                    vertices[i][2] = bz + strip.corners[i][2];
                }
                tess.AddQuad(vertices, white, uv, false, fireBlock, cellLight.sky);
            }
            return;
        }

        const uint16_t nIds[5] = {cache.Get(x, y, z - 1), cache.Get(x + 1, y, z), cache.Get(x, y, z + 1),
                                  cache.Get(x - 1, y, z), cache.Get(x, y + 1, z)};
        bool flag[5];
        bool any = false;
        for (int i = 0; i < 5; i++) {
            flag[i] = nIds[i] != 0 && GeomFor(nIds[i]).flammable;
            any = any || flag[i];
        }
        if (blk.gi->fireConnKnown) {
            any = false;
            for (int i = 0; i < 5; i++) {
                flag[i] = (blk.gi->fireConn >> i) & 1u;
                any = any || flag[i];
            }
        }
        auto rotate = [](float p[3], int axis, float deg, const float o[3], bool rescale) {
            const float r = deg * 3.14159265f / 180.0f, c = std::cos(r), sn = std::sin(r);
            const int a = (axis + 1) % 3, b = (axis + 2) % 3;
            const float da = p[a] - o[a], db = p[b] - o[b];
            float na = da * c - db * sn, nb = da * sn + db * c;
            if (rescale) {
                na /= std::fabs(c);
                nb /= std::fabs(c);
            }
            p[a] = o[a] + na;
            p[b] = o[b] + nb;
        };
        auto plane = [&](const float A[3], const float R[3], const float Uv[3], int axis, float deg,
                         const float origin[3], int variant, bool flipU) {
            const int tile = tileFor(variant);
            float u0, v0, u1, v1;
            BlockLibrary::TileUV(tile, u0, v0, u1, v1);
            if (flipU)
                std::swap(u0, u1);
            float pts[4][3];
            for (int k = 0; k < 3; k++) {
                pts[0][k] = A[k];
                pts[1][k] = A[k] + R[k];
                pts[2][k] = A[k] + R[k] + Uv[k];
                pts[3][k] = A[k] + Uv[k];
            }
            float out[4][3];
            for (int i = 0; i < 4; i++) {
                if (axis >= 0)
                    rotate(pts[i], axis, deg, origin, true);
                out[i][0] = bx + pts[i][0] / 16.0f;
                out[i][1] = by + pts[i][1] / 16.0f;
                out[i][2] = bz + pts[i][2] / 16.0f;
            }
            float flipped[4][3];
            for (int i = 0; i < 4; i++)
                for (int k = 0; k < 3; k++)
                    flipped[i][k] = out[(4 - i) % 4][k];
            float uv[4][2] = {{u0, v1}, {u0, v0}, {u1, v0}, {u1, v1}};
            tess.AddQuad(flipped, white, uv, false, fireBlock, cellLight.sky);
        };
        tess.SetLayer(RenderLayer::Cutout);
        const int pick0 = static_cast<int>(bhash & 1), pick1 = static_cast<int>((bhash >> 1) & 1);
        const float none[3] = {0, 0, 0}, o8[3] = {8, 8, 8};
        const float up224[3] = {0, 22.4f, 0};
        if (!any) {
            const float sA[3] = {0, 0, 8.8f}, sR[3] = {16, 0, 0};
            const float nA[3] = {16, 0, 7.2f}, nR[3] = {-16, 0, 0};
            const float wA[3] = {8.8f, 0, 0}, wR[3] = {0, 0, 16};
            const float eA[3] = {7.2f, 0, 16}, eR[3] = {0, 0, -16};
            plane(sA, sR, up224, 0, -22.5f, o8, pick0, false);
            plane(nA, nR, up224, 0, 22.5f, o8, pick1, false);
            plane(wA, wR, up224, 2, -22.5f, o8, pick1, false);
            plane(eA, eR, up224, 2, 22.5f, o8, pick0, false);
        }
        const float eps = 0.01f, farEdge = 15.99f;
        for (int d = 0; d < 4; d++) {
            if (!flag[d])
                continue;
            float A1[3], R1[3], A2[3], R2[3];
            if (d == 0) {
                A1[0] = 0;
                A1[1] = 0;
                A1[2] = eps;
                R1[0] = 16;
                R1[1] = 0;
                R1[2] = 0;
                A2[0] = 16;
                A2[1] = 0;
                A2[2] = eps;
                R2[0] = -16;
                R2[1] = 0;
                R2[2] = 0;
            } else if (d == 2) {
                A1[0] = 0;
                A1[1] = 0;
                A1[2] = farEdge;
                R1[0] = 16;
                R1[1] = 0;
                R1[2] = 0;
                A2[0] = 16;
                A2[1] = 0;
                A2[2] = farEdge;
                R2[0] = -16;
                R2[1] = 0;
                R2[2] = 0;
            } else if (d == 1) {
                A1[0] = farEdge;
                A1[1] = 0;
                A1[2] = 0;
                R1[0] = 0;
                R1[1] = 0;
                R1[2] = 16;
                A2[0] = farEdge;
                A2[1] = 0;
                A2[2] = 16;
                R2[0] = 0;
                R2[1] = 0;
                R2[2] = -16;
            } else {
                A1[0] = eps;
                A1[1] = 0;
                A1[2] = 0;
                R1[0] = 0;
                R1[1] = 0;
                R1[2] = 16;
                A2[0] = eps;
                A2[1] = 0;
                A2[2] = 16;
                R2[0] = 0;
                R2[1] = 0;
                R2[2] = -16;
            }
            const bool alt = ((bhash >> (2 + d)) & 1) != 0;
            tess.SetLayer(RenderLayer::CutoutCull);
            plane(A1, R1, up224, -1, 0, none, pick0, alt);
            plane(A2, R2, up224, -1, 0, none, pick1, alt);
            tess.SetLayer(RenderLayer::Cutout);
        }
        if (flag[4]) {
            const float uvec[3] = {0, 0, 16}, rvec[3] = {16, 0, 0};
            const float a[3] = {0, 16, 0};
            const float oA[3] = {16, 16, 8}, oB[3] = {0, 16, 8};
            plane(a, rvec, uvec, 2, 22.5f, oA, pick0, false);
            plane(a, rvec, uvec, 2, -22.5f, oB, pick1, false);
        }
        tess.SetLayer(RenderLayer::Cutout);
    }

    void BlockMesher::EmitCross(BlockCtx& blk) {
        const int x = blk.x;
        const int y = blk.y;
        const int z = blk.z;
        const BlockAppearance* app = blk.app;
        const CellLight cellLight = OwnLight(blk.x, blk.y, blk.z, blk.id);
        const float bx = blk.bx;
        const float by = blk.by;
        const float bz = blk.bz;
        const GeomInfo& gi = *blk.gi;
        const uint32_t bhash = blk.bhash;

        const std::vector<int>& cvv = app->varSide.empty() ? app->varTop : app->varSide;
        int tile = PickTile(cvv, app->side ? app->side : app->top, bhash);
        const std::string* tex = app->texSide.empty() ? &app->texTop : &app->texSide;
        if (gi.kelp && GeomFor(cache.Get(x, y + 1, z)).kelp) {
            tile = PickTile(app->varTop, app->top, static_cast<uint32_t>(y) & 3u);
            tex = &app->texTop;
        }
        if (gi.vineTextures && app->bottom &&
            IsVineTip(gi.vine, GeomFor(cache.Get(x, y + 1, z)).vine, GeomFor(cache.Get(x, y - 1, z)).vine)) {
            tile = app->bottom;
            tex = &app->texBottom;
        }
        const bool nativePlant = gi.plant != PlantPlacement::None && UsesBedrockStyle(terrainLighting);
        if (gi.dblPlant) {
            if (nativePlant && !gi.upper && app->bottom) {
                tile = PickTile(app->varBottom, app->bottom, bhash);
                tex = &app->texBottom;
            }
            if (gi.upper && app->top) {
                tile = PickTile(app->varTop, app->top, bhash);
                tex = &app->texTop;
            }
        }
        auto tc = BiomeTintFor(blk, *tex, tile, true);
        float baseRGB[3] = {tc[0], tc[1], tc[2]};
        if (!tc[3]) {
            if (app->tintTop) {
                baseRGB[0] = app->tintR;
                baseRGB[1] = app->tintG;
                baseRGB[2] = app->tintB;
            } else {
                baseRGB[0] = baseRGB[1] = baseRGB[2] = 1.0f;
            }
        }
        float u0, v0uv, u1, v1uv;
        BlockLibrary::TileUV(tile, u0, v0uv, u1, v1uv);
        if (!nativePlant && !gi.kelp && !gi.vineTextures && ((bhash >> 3) & 1)) {
            float t = u0;
            u0 = u1;
            u1 = t;
        }
        float uvc[4][2] = {{u0, v1uv}, {u0, v0uv}, {u1, v0uv}, {u1, v1uv}};
        float colC[4][3];
        for (auto& i : colC) {
            i[0] = baseRGB[0];
            i[1] = baseRGB[1];
            i[2] = baseRGB[2];
        }
        float ox, oy, oz;
        if (nativePlant) {
            const auto delta = BedrockPlantOffset(gi.plant, baseX + x, y, baseZ + z);
            ox = delta.x;
            oy = delta.y;
            oz = delta.z;
        } else {
            PlantOffset(baseX + x, baseZ + z, *tex, gi.dblPlant, ox, oy, oz);
        }
        const float lo = 0.05f, hi = 0.95f;
        const float px = bx + ox, py = by + oy, pz = bz + oz;
        float va[4][3] = {{px + lo, py, pz + hi},
                          {px + lo, py + 1, pz + hi},
                          {px + hi, py + 1, pz + lo},
                          {px + hi, py, pz + lo}};
        float vb[4][3] = {{px + lo, py, pz + lo},
                          {px + lo, py + 1, pz + lo},
                          {px + hi, py + 1, pz + hi},
                          {px + hi, py, pz + hi}};
        tess.AddQuad(va, colC, uvc, false, cellLight.block, cellLight.sky);
        tess.AddQuad(vb, colC, uvc, false, cellLight.block, cellLight.sky);
    }

}
