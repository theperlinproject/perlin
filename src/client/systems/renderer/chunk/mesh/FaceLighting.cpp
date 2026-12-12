#include "client/systems/renderer/chunk/mesh/BlockMesher.hpp"

namespace perlin::mesh_detail {
    float VerticalFaceShade(TerrainLighting lighting, bool up) {
        if (lighting == TerrainLighting::BedrockNether)
            return BedrockVerticalFaceDimming(Dimension::Nether, up);
        return up ? kShadeTop : kShadeBottom;
    }
    int PickTile(const std::vector<int>& variants, int fallback, uint32_t h) {
        if (variants.empty())
            return fallback;
        return variants[h % variants.size()];
    }

    PackedLight BlendCorner(PackedLight n1, PackedLight n2, PackedLight n3, PackedLight c) {
        if (c.sky > 2 * 16 - 1 || c.block > 2 * 16 - 1) {
            for (PackedLight* n : {&n1, &n2, &n3}) {
                if (n->block == 0 && n->sky == 0)
                    *n = c;
                else if (n->sky == 0)
                    n->sky = c.sky;
            }
        }
        return PackedLight{(n1.block + n2.block + n3.block + c.block) >> 2,
                           (n1.sky + n2.sky + n3.sky + c.sky) >> 2};
    }

    void FaceAxes(const int* normal, int& axis1, int& axis2) {
        axis1 = normal[0] != 0 ? 1 : 0;
        axis2 = normal[2] != 0 ? 1 : 2;
    }

    void FirstCornerOffset(const int* normal, int (&first)[3]) {
        first[0] = first[1] = first[2] = 0;
        if (normal[1] < 0)
            first[0] = -1;
        else if (normal[1] > 0)
            first[0] = 1;
        else if (normal[2] < 0)
            first[1] = 1;
        else if (normal[2] > 0)
            first[0] = -1;
        else if (normal[0] < 0)
            first[1] = 1;
        else
            first[1] = -1;
    }

    PackedLight BlockMesher::LightAt(const int p[3]) const {
        const std::array<int, 2> l = Sample(p[0], p[1], p[2]);
        return PackedLight{l[0] * 16, l[1] * 16};
    }

    CornerShade BlockMesher::ShadeCorner(const int center[3], const int normal[3], int axis1, int axis2,
                                         int d1, int d2, const int first[3], float shadeCenter,
                                         PackedLight lightCenter) const {
        int e1[3] = {center[0], center[1], center[2]};
        int e2[3] = {center[0], center[1], center[2]};
        int corner[3] = {center[0], center[1], center[2]};
        e1[axis1] += d1;
        e2[axis2] += d2;
        corner[axis1] += d1;
        corner[axis2] += d2;
        const bool open1 = !cache.Occ(e1[0] + normal[0], e1[1] + normal[1], e1[2] + normal[2]);
        const bool open2 = !cache.Occ(e2[0] + normal[0], e2[1] + normal[1], e2[2] + normal[2]);
        const int fallback[3] = {center[0] + first[0], center[1] + first[1], center[2] + first[2]};
        const int* diagonal = (!open1 && !open2) ? fallback : corner;
        const float cornerShade = AoShade(cache, library, diagonal[0], diagonal[1], diagonal[2]);
        const PackedLight cornerLight = LightAt(diagonal);
        const float a1 = AoShade(cache, library, e1[0], e1[1], e1[2]);
        const float a2 = AoShade(cache, library, e2[0], e2[1], e2[2]);
        const PackedLight blended = BlendCorner(LightAt(e1), LightAt(e2), cornerLight, lightCenter);
        return CornerShade{(a1 + a2 + cornerShade + shadeCenter) * 0.25f,
                           static_cast<float>(blended.block) / 16.0f,
                           static_cast<float>(blended.sky) / 16.0f};
    }

    void BlockMesher::ShadeFace(const int center[3], const int normal[3], int axis1, int axis2,
                                const int first[3], float shadeCenter, PackedLight lightCenter,
                                CornerShade out[2][2]) const {
        // Every tap is within one block of the centre: when that whole 3x3x3 box is inside the cache
        // and the light grid, read them by index instead of checking each one's bounds.
        {
            const int cx = center[0], cy = center[1], cz = center[2];
            if (!tFullbright && cx >= 0 && cx <= 15 && cz >= 0 && cz <= 15 && cy - 1 >= cache.yBase &&
                cy + 1 < cache.yBase + cache.yRows && cy - 1 >= lighting.yBase &&
                cy + 1 < lighting.yBase + lighting.rows) {
                ShadeFaceInside(center, normal, axis1, axis2, first, shadeCenter, lightCenter, out);
                return;
            }
        }
        struct Tap {
            float ao;
            PackedLight light;
        };
        const auto tap = [&](const int p[3]) {
            return Tap{AoShade(cache, library, p[0], p[1], p[2]), LightAt(p)};
        };
        bool open1[2], open2[2];
        Tap t1[2], t2[2];
        for (int s = 0; s < 2; s++) {
            const int d = s ? 1 : -1;
            int e1[3] = {center[0], center[1], center[2]};
            int e2[3] = {center[0], center[1], center[2]};
            e1[axis1] += d;
            e2[axis2] += d;
            open1[s] = !cache.Occ(e1[0] + normal[0], e1[1] + normal[1], e1[2] + normal[2]);
            open2[s] = !cache.Occ(e2[0] + normal[0], e2[1] + normal[1], e2[2] + normal[2]);
            t1[s] = tap(e1);
            t2[s] = tap(e2);
        }
        bool haveFallback = false;
        Tap fallback{};
        for (int a = 0; a < 2; a++)
            for (int b = 0; b < 2; b++) {
                Tap diagonal;
                if (!open1[a] && !open2[b]) {
                    if (!haveFallback) {
                        const int f[3] = {center[0] + first[0], center[1] + first[1], center[2] + first[2]};
                        fallback = tap(f);
                        haveFallback = true;
                    }
                    diagonal = fallback;
                } else {
                    int corner[3] = {center[0], center[1], center[2]};
                    corner[axis1] += a ? 1 : -1;
                    corner[axis2] += b ? 1 : -1;
                    diagonal = tap(corner);
                }
                const PackedLight blended =
                    BlendCorner(t1[a].light, t2[b].light, diagonal.light, lightCenter);
                out[a][b] = CornerShade{(t1[a].ao + t2[b].ao + diagonal.ao + shadeCenter) * 0.25f,
                                        static_cast<float>(blended.block) / 16.0f,
                                        static_cast<float>(blended.sky) / 16.0f};
            }
    }

    void BlockMesher::ShadeFaceInside(const int center[3], const int normal[3], int axis1, int axis2,
                                      const int first[3], float shadeCenter, PackedLight lightCenter,
                                      CornerShade out[2][2]) const {
        constexpr ptrdiff_t kStride[3] = {1, 18 * 18, 18};
        const ptrdiff_t s1 = kStride[axis1], s2 = kStride[axis2];
        const ptrdiff_t sn = normal[0] * kStride[0] + normal[1] * kStride[1] + normal[2] * kStride[2];
        const ptrdiff_t ci = static_cast<ptrdiff_t>(cache.Idx(center[0], center[1], center[2]));
        const ptrdiff_t li =
            (static_cast<ptrdiff_t>(center[1] - lighting.yBase) * 18 + (center[2] + 1)) * 18 +
            (center[0] + 1);
        const uint8_t* solid = cache.solid.data();
        const uint8_t* light = lighting.packed.data();
        uint8_t* aoCell = cache.aoCell.data();
        struct Tap {
            float ao;
            PackedLight light;
        };
        // d: offset from the centre, in cells; (x, y, z) only for the rare first look at a cell's AO.
        const auto tap = [&](ptrdiff_t d, int dx, int dy, int dz) {
            uint8_t& known = aoCell[ci + d];
            if (known == 0xFF)
                known =
                    AoShadeUncached(cache, library, center[0] + dx, center[1] + dy, center[2] + dz) == 1.0f
                        ? 0
                        : 1;
            const uint8_t packed = light[li + d];
            return Tap{known ? 0.2f : 1.0f, PackedLight{ChunkLighting::Result::Block(packed) * 16,
                                                        ChunkLighting::Result::Sky(packed) * 16}};
        };
        const auto offset = [&](int axis, int d, int (&v)[3]) {
            v[0] = v[1] = v[2] = 0;
            v[axis] = d;
        };
        bool open1[2], open2[2];
        Tap t1[2], t2[2];
        for (int s = 0; s < 2; s++) {
            const int d = s ? 1 : -1;
            open1[s] = !solid[ci + d * s1 + sn];
            open2[s] = !solid[ci + d * s2 + sn];
            int v1[3], v2[3];
            offset(axis1, d, v1);
            offset(axis2, d, v2);
            t1[s] = tap(d * s1, v1[0], v1[1], v1[2]);
            t2[s] = tap(d * s2, v2[0], v2[1], v2[2]);
        }
        bool haveFallback = false;
        Tap fallback{};
        for (int a = 0; a < 2; a++)
            for (int b = 0; b < 2; b++) {
                Tap diagonal;
                if (!open1[a] && !open2[b]) {
                    if (!haveFallback) {
                        fallback = tap(first[0] * kStride[0] + first[1] * kStride[1] + first[2] * kStride[2],
                                       first[0], first[1], first[2]);
                        haveFallback = true;
                    }
                    diagonal = fallback;
                } else {
                    const int da = a ? 1 : -1, db = b ? 1 : -1;
                    int v[3] = {0, 0, 0};
                    v[axis1] += da;
                    v[axis2] += db;
                    diagonal = tap(da * s1 + db * s2, v[0], v[1], v[2]);
                }
                const PackedLight blended =
                    BlendCorner(t1[a].light, t2[b].light, diagonal.light, lightCenter);
                out[a][b] = CornerShade{(t1[a].ao + t2[b].ao + diagonal.ao + shadeCenter) * 0.25f,
                                        static_cast<float>(blended.block) / 16.0f,
                                        static_cast<float>(blended.sky) / 16.0f};
            }
    }

    bool BlockMesher::SameGlass(uint16_t id, uint16_t neighbour, int baseTile) const {
        return neighbour != 0 && (neighbour == id || library->Look(neighbour).side == baseTile);
    }

}
