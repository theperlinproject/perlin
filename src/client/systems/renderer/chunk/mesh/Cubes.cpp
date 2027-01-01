#include "client/systems/renderer/chunk/mesh/BlockMesher.hpp"
#include "client/systems/renderer/chunk/mesh/OverlayFace.hpp"
#include "client/systems/renderer/chunk/mesh/LiquidFaceClip.hpp"

namespace perlin::mesh_detail {
    uint16_t ColumnWater(const BlockCache& cache, BlockLibrary* library, int x, int y, int z) {
        static const int dirs[6][3] = {{0, 1, 0}, {0, -1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const auto& d : dirs) {
            const int nx = x + d[0], ny = y + d[1], nz = z + d[2];
            const uint16_t layer = cache.Liquid(nx, ny, nz);
            if (layer != 0 && IsLiquidId(library, layer) && SpecialKind(layer) != 4)
                return layer;
            const uint16_t block = cache.Get(nx, ny, nz);
            if (block != 0 && SpecialKind(block) != 4 && LiquidKind(library, block) == 1)
                return block;
        }
        return 0;
    }

    static int LiquidDepthAt(const BlockCache& cache, int kind, int x, int y, int z) {
        const uint8_t fluid = cache.Fluid(x, y, z);
        return FluidKind(fluid) == kind ? fluid & 15 : -1;
    }

    static float LiquidHeightAt(const BlockCache& cache, int kind, int x, int y, int z) {
        const int depth = LiquidDepthAt(cache, kind, x, y, z);
        if (depth < 0)
            return cache.Occ(x, y, z) ? -1.0f : 0.0f;
        if (LiquidDepthAt(cache, kind, x, y + 1, z) >= 0)
            return 1.0f;
        return 1.0f - static_cast<float>(depth < 8 ? depth + 1 : 1) / 9.0f;
    }

    static float LiquidCornerHeight(const BlockCache& cache, int kind, int x, int y, int z, int dx, int dz,
                                    float center) {
        if (center == 1.0f)
            return 1.0f;
        const float sideX = LiquidHeightAt(cache, kind, x + dx, y, z);
        const float sideZ = LiquidHeightAt(cache, kind, x, y, z + dz);
        if (sideX == 1.0f || sideZ == 1.0f)
            return 1.0f;
        // A diagonal can shape this corner only if liquid reaches it through an adjoining side.
        const float diagonal =
            sideX > 0.0f || sideZ > 0.0f ? LiquidHeightAt(cache, kind, x + dx, y, z + dz) : -1.0f;
        float total = 0.0f, weight = 0.0f;
        for (const float height : {diagonal, center, sideX, sideZ}) {
            if (height == 1.0f)
                return 1.0f;
            if (height >= 0.0f) {
                const float sampleWeight = height >= 0.8f ? 10.0f : 1.0f;
                total += height * sampleWeight;
                weight += sampleWeight;
            }
        }
        return weight > 0.0f ? total / weight : 1.0f;
    }

    static std::array<int, 2> LiquidFlow(const BlockCache& cache, int kind, int x, int y, int z) {
        const int depth = LiquidDepthAt(cache, kind, x, y, z);
        const int current = depth >= 8 ? 0 : depth;
        std::array<int, 2> flow{};
        static constexpr int directions[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
        for (const auto& [dx, dz] : directions) {
            const int nx = x + dx, nz = z + dz;
            int adjacent = LiquidDepthAt(cache, kind, nx, y, nz);
            int drop = 0;
            if (adjacent < 0 && !cache.Occ(nx, y, nz)) {
                adjacent = LiquidDepthAt(cache, kind, nx, y - 1, nz);
                drop = 8;
            }
            if (adjacent >= 0) {
                const int delta = (adjacent >= 8 ? 0 : adjacent) - current + drop;
                flow[0] += dx * delta;
                flow[1] += dz * delta;
            }
        }
        return flow;
    }

    // The corners of each face: +x, -x, +y, -y, +z, -z.
    static constexpr int kCubeNormals[6][3] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},
                                               {0, -1, 0}, {0, 0, 1},  {0, 0, -1}};
    static constexpr int kCubeCorners[6][4][3] = {
        {{1, 1, 0}, {1, 0, 0}, {1, 0, 1}, {1, 1, 1}}, {{0, 1, 1}, {0, 0, 1}, {0, 0, 0}, {0, 1, 0}},
        {{0, 1, 0}, {1, 1, 0}, {1, 1, 1}, {0, 1, 1}}, {{0, 0, 1}, {1, 0, 1}, {1, 0, 0}, {0, 0, 0}},
        {{0, 1, 1}, {1, 1, 1}, {1, 0, 1}, {0, 0, 1}}, {{1, 1, 0}, {0, 1, 0}, {0, 0, 0}, {1, 0, 0}}};
    enum CubeSide { kEast, kWest, kUp, kDown, kSouth, kNorth };
    static constexpr CubeSide kSubmergedOrder[] = {kUp, kEast, kWest, kSouth, kNorth, kDown};

    // Keeps a liquid from sharing a plane with the block beside it.
    static constexpr float kLiquidInset = 0.001f;

    class BlockMesher::CubeEmitter {
    public:
        CubeEmitter(BlockMesher& mesher, BlockCtx& blk)
            : m(mesher), blk(blk), x(blk.x), y(blk.y), z(blk.z), liquidKind(KindOf(mesher, *blk.block)),
              water(liquidKind != 0), native(water && UsesBedrockStyle(mesher.terrainLighting)),
              nativeLight(native && !UsesJavaLighting(mesher.terrainLighting)),
              translucent(liquidKind == 1 || (liquidKind == 0 && IsTranslucent(mesher, *blk.block))) {}

        void Emit() {
            if (water && Submerged())
                return;
            shut = ShutSides();
            if (water)
                ownLight = m.OwnLight(x, y, z, blk.id);
            BuildShape();
            ChooseSurfaces();
            tess().SetLayer(translucent ? RenderLayer::TranslucentCull : RenderLayer::Solid);
            if (water)
                EmitWaterFaces();
            else
                EmitSolidFaces();
        }

    private:
        struct Face {
            int nx, ny, nz;
            int tile;
            float r, g, b;
            bool tinted;
            float shade;
            const int (&corners)[4][3];
        };

        static int KindOf(BlockMesher& mesher, KnownBlock& block) {
            if (block.liquid < 0)
                block.liquid = static_cast<int8_t>(block.app ? LiquidKind(mesher.library, block.id) : 0);
            return block.liquid;
        }
        static bool IsTranslucent(BlockMesher& mesher, KnownBlock& block) {
            if (block.translucent < 0)
                block.translucent = mesher.textured && IsTranslucentId(mesher.library, block.id);
            return block.translucent == 1;
        }

        struct Style {
            bool tinted = false;
            float r = 1, g = 1, b = 1;
        };

        struct Overlay {
            int tile = 0;
            float r = 1, g = 1, b = 1;
        };

        Tessellator& tess() const {
            return m.tess;
        }
        const BlockCache& cache() const {
            return m.cache;
        }
        BlockLibrary* library() const {
            return m.library;
        }

        bool IsGlassTile(int tile) const {
            return library() && library()->IsGlassBase(tile);
        }

        // Whether the same liquid is on all sides, so that no face shows.
        bool Submerged() const {
            return std::ranges::all_of(kSubmergedOrder, [&](CubeSide side) {
                const auto& [nx, ny, nz] = kCubeNormals[side];
                return FluidKind(cache().Fluid(x + nx, y + ny, z + nz)) == liquidKind;
            });
        }

        void BuildShape() {
            const float by = blk.by;
            bottom = by;
            float yTop = by + 1.0f;
            if (water) {
                const float center = LiquidHeightAt(cache(), liquidKind, x, y, z);
                const bool covered = !native && cache().Occ(x, y + 1, z);
                const float inset = center == 1.0f || covered ? 0.0f : kLiquidInset;
                static constexpr int corners[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
                brimful = true;
                for (int i = 0; i < 4; ++i) {
                    const auto& [dx, dz] = corners[i];
                    const float height = LiquidCornerHeight(cache(), liquidKind, x, y, z, dx, dz, center);
                    brimful &= height == 1.0f;
                    tops[i] = by + (height - inset);
                }
                return;
            }
            if (blk.gi->slab) {
                if (blk.gi->slabTop)
                    bottom = by + 0.5f;
                else
                    yTop = by + 0.5f;
            }
            std::ranges::fill(tops, yTop);
        }

        void Corners(const Face& f, float (&out)[4][3]) const {
            const float inset = native ? kLiquidInset : 0.0f;
            const float shiftX = static_cast<float>(f.nx) * inset, shiftZ = static_cast<float>(f.nz) * inset;
            for (int i = 0; i < 4; ++i) {
                const auto& [cx, cy, cz] = f.corners[i];
                out[i][0] = (cx ? blk.bx + 1 : blk.bx) - shiftX;
                out[i][1] = cy ? tops[cz * 2 + cx] : bottom;
                out[i][2] = (cz ? blk.bz + 1 : blk.bz) - shiftZ;
            }
        }

        // A bit for each side with a full cube on it.
        unsigned ShutSides() const {
            const uint8_t* own = &cache().solid[cache().Idx(x, y, z)];
            unsigned sides = 0;
            const auto check = [&](CubeSide side, bool inside, ptrdiff_t offset) {
                if (inside && own[offset])
                    sides |= 1u << side;
            };
            check(kEast, true, 1);
            check(kWest, true, -1);
            check(kUp, y + 1 < cache().yBase + cache().yRows, 18 * 18);
            check(kDown, y > cache().yBase, -18 * 18);
            check(kSouth, true, 18);
            check(kNorth, true, -18);
            return sides;
        }
        bool Open(CubeSide side) const {
            return !(shut & (1u << side));
        }

        void ChooseSurfaces() {
            const BlockAppearance* app = blk.app;
            Style base;
            static const std::string kNoTexture;
            const std::string* topTexture = &kNoTexture;
            const std::string* sideTexture = &kNoTexture;
            const std::string* bottomTexture = &kNoTexture;
            if (app) {
                tileTop = PickTile(app->varTop, app->top, blk.bhash);
                tileSide = PickTile(app->varSide, app->side, blk.bhash);
                tileBottom = PickTile(app->varBottom, app->bottom, blk.bhash);
                base = {app->tintTop, app->tintR, app->tintG, app->tintB};
                known = (tileTop | tileSide | tileBottom) != 0;
                topTexture = &app->texTop;
                sideTexture = &app->texSide;
                bottomTexture = &app->texBottom;
            }
            styleTop = styleSide = styleBottom = base;
            if (app) {
                styleSide.tinted = app->tintSide;
                styleBottom.tinted = app->tintBottom;
            }
            const bool sideOpen = Open(kEast) || Open(kWest) || Open(kSouth) || Open(kNorth);
            const bool needTop = Open(kUp) || sideOpen;
            const bool needBottom = Open(kDown);
            if (known) {
                static constexpr std::array<float, 4> kSkip{0, 0, 0, 0};
                const auto tint = [&](bool needed, size_t side, const std::string& texture, int tile) {
                    if (!needed)
                        return kSkip;
                    auto& facts = blk.block->facts[side];
                    if (!facts)
                        facts = &m.NameFacts(texture);
                    return m.BiomeTintFor(blk, texture, tile, side == 0, *facts);
                };
                ApplyBiomeTint(styleTop, tint(needTop, 0, *topTexture, tileTop));
                // The side base is untinted; only the separate grass mask receives biome color.
                if (app && app->overlayFrac > 0 && app->overlayTile)
                    styleSide.tinted = false;
                else
                    ApplyBiomeTint(styleSide, tint(sideOpen, 1, *sideTexture, tileSide));
                ApplyBiomeTint(styleBottom, tint(needBottom, 2, *bottomTexture, tileBottom));
            }
        }

        static void ApplyBiomeTint(Style& style, const std::array<float, 4>& tint) {
            if (!tint[3])
                return;
            style.r = tint[0];
            style.g = tint[1];
            style.b = tint[2];
            style.tinted = true;
        }

        Face MakeFace(CubeSide side, int tile, const Style& style) const {
            const auto& [fx, fy, fz] = kCubeNormals[side];
            const float shade = nativeLight ? LiquidShade(fy)
                                : fy        ? VerticalFaceShade(m.terrainLighting, fy > 0)
                                : fx        ? kShadeX
                                            : kShadeZ;
            return Face{fx, fy, fz, tile, style.r, style.g, style.b, style.tinted, shade, kCubeCorners[side]};
        }

        // All four sides are equally dark, and a liquid that glows is dimmed less.
        float LiquidShade(int fy) const {
            const bool glows = m.registry.Resolve(blk.id).emission > 0;
            if (fy > 0)
                return kShadeTop;
            if (fy < 0)
                return glows ? 0.875f : kShadeBottom;
            return glows ? 0.9f : kShadeX;
        }

        // The corners of a surface blend the light above it. The other faces have the light in front of them.
        void LiquidLight(const Face& f, float (&out)[4][2]) const {
            const auto cellLight = [&](int cx, int cy, int cz) {
                return cache().Occ(cx, cy, cz) ? ownLight : m.OwnLight(cx, cy, cz, cache().Get(cx, cy, cz));
            };
            if (f.ny <= 0) {
                const CellLight light = cellLight(x + f.nx, y + f.ny, z + f.nz);
                for (auto& corner : out) {
                    corner[0] = light.block;
                    corner[1] = light.sky;
                }
                return;
            }
            for (int i = 0; i < 4; ++i) {
                const int cx = x + f.corners[i][0], cz = z + f.corners[i][2];
                float block = 0.0f, sky = 0.0f;
                for (const int dx : {-1, 0})
                    for (const int dz : {-1, 0}) {
                        const CellLight light = cellLight(cx + dx, y + 1, cz + dz);
                        block += light.block;
                        sky += light.sky;
                    }
                out[i][0] = std::round(block * 0.25f);
                out[i][1] = std::round(sky * 0.25f);
            }
        }

        void EmitWaterFaces() {
            const bool chosen = liquidKind == 1 && m.colors && m.colors->water;
            const bool biomeWater =
                chosen || (liquidKind == 1 && m.haveTints && UsesBedrockStyle(m.terrainLighting));
            const auto color = chosen       ? *m.colors->water
                               : biomeWater ? m.tints->Water(*blk.biomeName)
                                            : std::array<float, 3>{};
            const auto water = [&](Style s) {
                if (biomeWater) {
                    s.r = color[0];
                    s.g = color[1];
                    s.b = color[2];
                }
                s.tinted = true;
                return s;
            };
            if (liquidKind == 1)
                alpha =
                    m.haveTints ? m.tints->WaterOpacity(*blk.biomeName) : BiomeTints::kDefaultWaterOpacity;
            EmitFace(MakeFace(kUp, tileTop, water(styleTop)));
            EmitFace(MakeFace(kDown, tileBottom ? tileBottom : tileTop, water(styleBottom)));
            EmitFace(MakeFace(kEast, tileSide, water(styleSide)));
            EmitFace(MakeFace(kWest, tileSide, water(styleSide)));
            EmitFace(MakeFace(kSouth, tileSide, water(styleSide)));
            EmitFace(MakeFace(kNorth, tileSide, water(styleSide)));
        }

        void EmitSolidFace(CubeSide side, int tile, const Style& style) {
            // CubeSide orders the axes differently from the pack and model faces.
            static constexpr int modelFace[] = {5, 4, 1, 0, 3, 2};
            if (Open(side))
                EmitFace(MakeFace(side, tile, style), blk.TextureTurns(modelFace[side]));
        }

        void EmitSolidFaces() {
            const BlockAppearance* app = blk.app;
            EmitSolidFace(kUp, tileTop, styleTop);
            EmitSolidFace(kDown, tileBottom, styleBottom);
            if (app && app->overlayFrac > 0 && app->overlayTile && !blk.gi->slab && styleTop.tinted &&
                tileSide)
                overlay = {app->overlayTile, styleTop.r, styleTop.g, styleTop.b};
            if (library() && library()->BetterGrass() && tileTop && tileSide && styleTop.tinted &&
                (overlay.tile || (blk.gi->grass && !blk.gi->grassPlant && !blk.gi->slab))) {
                overlay.tile = 0;
                EmitSolidFace(kEast, tileTop, styleTop);
                EmitSolidFace(kWest, tileTop, styleTop);
                EmitSolidFace(kSouth, tileTop, styleTop);
                EmitSolidFace(kNorth, tileTop, styleTop);
                return;
            }
            const auto sideTile = [&](int i) {
                return app && app->sideTile[i] ? app->sideTile[i] : tileSide;
            };
            EmitSolidFace(kEast, sideTile(0), styleSide);
            EmitSolidFace(kWest, sideTile(1), styleSide);
            EmitSolidFace(kSouth, sideTile(2), styleSide);
            EmitSolidFace(kNorth, sideTile(3), styleSide);
        }

        static liquidclip::Mask PartialMask(uint16_t id) {
            if (!id)
                return 0;
            const auto& shape = GeomFor(id);
            if (shape.stair)
                return liquidclip::Stair(shape.stairDir, shape.stairTop, shape.stairCorner);
            return shape.slab ? liquidclip::Slab(shape.slabTop) : 0;
        }

        // Whether nothing can look under the block that covers a surface.
        bool SurfaceBuried() const {
            if (brimful)
                return true;
            for (const int dx : {-1, 0, 1})
                for (const int dz : {-1, 0, 1}) {
                    const int cx = x + dx, cz = z + dz;
                    const int depth = LiquidDepthAt(cache(), liquidKind, cx, y, cz);
                    if (depth > 0 && depth < 8)
                        return false;
                    const bool closed = cache().Occ(cx, y + 1, cz) ||
                                        (depth < 0 ? cache().Occ(cx, y, cz) != 0
                                                   : LiquidDepthAt(cache(), liquidKind, cx, y + 1, cz) >= 0);
                    if (!closed)
                        return false;
                }
            return true;
        }

        // A liquid shows its still texture behind glass and other blocks with the shape of a cube.
        bool BesideCube(const Face& f) const {
            const uint16_t id = cache().Get(x + f.nx, y + f.ny, z + f.nz);
            if (id == 0 || !m.textured || SpecialKind(id) != 0 || IsLiquidId(library(), id))
                return false;
            const GeomInfo& shape = GeomFor(id);
            if (shape.slab || shape.stair || shape.fence || shape.chorusArms || shape.wall ||
                shape.cakeBites >= 0)
                return false;
            if (const ModelEntry* model = ModelFor(library(), id))
                return model->cube;
            const BlockAppearance& look = *LookupApp(library(), id);
            return look.shape == BlockAppearance::Shape::Cube && (look.top | look.side | look.bottom) != 0;
        }

        bool FaceHidden(const Face& f) const {
            const uint16_t neighbour = cache().Get(x + f.nx, y + f.ny, z + f.nz);
            if (neighbour != 0 && cache().Occ(x + f.nx, y + f.ny, z + f.nz) &&
                !(water && PartialMask(neighbour)) && !(native && f.ny > 0 && !SurfaceBuried()))
                return true;
            if (neighbour != 0 && blk.block->HidesLeafFace(neighbour))
                return true;
            if (neighbour != 0 && (translucent || IsGlassTile(f.tile)) &&
                (neighbour == blk.id || (library() && library()->GlassMode() && IsGlassTile(f.tile) &&
                                         library()->Look(neighbour).side == f.tile)))
                return true;
            return water && FluidKind(cache().Fluid(x + f.nx, y + f.ny, z + f.nz)) == liquidKind;
        }

        bool GlassNeighbourConnected(const Face& f, int sx, int sy, int sz, int baseTile) const {
            return m.SameGlass(blk.id, cache().Get(x + sx, y + sy, z + sz), baseTile) &&
                   !m.SameGlass(blk.id, cache().Get(x + sx + f.nx, y + sy + f.ny, z + sz + f.nz), baseTile);
        }

        int GlassMask(const Face& f, int baseTile) const {
            int du[3] = {0, 0, 0}, dv[3] = {0, 0, 0};
            if (f.nx != 0) {
                du[2] = f.nx > 0 ? -1 : 1;
                dv[1] = -1;
            } else if (f.nz != 0) {
                du[0] = f.nz < 0 ? -1 : 1;
                dv[1] = -1;
            } else {
                du[0] = 1;
                dv[2] = f.ny > 0 ? 1 : -1;
            }
            int mask = 0;
            if (!GlassNeighbourConnected(f, -du[0], -du[1], -du[2], baseTile))
                mask |= 1;
            if (!GlassNeighbourConnected(f, du[0], du[1], du[2], baseTile))
                mask |= 2;
            if (!GlassNeighbourConnected(f, -dv[0], -dv[1], -dv[2], baseTile))
                mask |= 4;
            if (!GlassNeighbourConnected(f, dv[0], dv[1], dv[2], baseTile))
                mask |= 8;
            return mask;
        }

        void FaceCoordinates(const Face& f, float (&fu)[4], float (&fv)[4]) const {
            for (int i = 0; i < 4; i++) {
                const auto& c = f.corners[i];
                if (f.nx != 0) {
                    fu[i] = static_cast<float>(c[2]);
                    if (f.nx > 0)
                        fu[i] = 1.0f - fu[i];
                    fv[i] = 1.0f - static_cast<float>(c[1]);
                } else if (f.nz != 0) {
                    fu[i] = static_cast<float>(c[0]);
                    if (f.nz < 0)
                        fu[i] = 1.0f - fu[i];
                    fv[i] = 1.0f - static_cast<float>(c[1]);
                } else {
                    fu[i] = static_cast<float>(c[0]);
                    fv[i] = f.ny > 0 ? static_cast<float>(c[2]) : 1.0f - static_cast<float>(c[2]);
                }
            }
        }

        static void InsetGlassUv(float& fu, float& fv, int mask) {
            const float k = BlockLibrary::GlassInset();
            if (!(mask & 1) && fu < 0.001f)
                fu = k;
            else if (!(mask & 2) && fu > 0.999f)
                fu = 1.0f - k;
            if (!(mask & 4) && fv < 0.001f)
                fv = k;
            else if (!(mask & 8) && fv > 0.999f)
                fv = 1.0f - k;
        }

        bool EmitClippedLiquid(const Face& f, const float verts[4][3], const float uv[4][2],
                               const float col[4][3], const float lt[4][2], const float ao[4], bool flip) {
            using namespace liquidclip;
            // Leave ordinary open water on the original single-quad fast path.
            const auto ownId = cache().Get(x, y, z);
            const auto own = ownId == blk.id ? 0 : PartialMask(ownId);
            const auto adjacent = PartialMask(cache().Get(x + f.nx, y + f.ny, z + f.nz));
            if (!(own | adjacent))
                return false;
            // The pieces have other corners than the face.
            float even[4][2];
            for (auto& corner : even)
                for (int k = 0; k < 2; ++k)
                    corner[k] = (lt[0][k] + lt[1][k] + lt[2][k] + lt[3][k]) * 0.25f;
            const float origin[3] = {blk.bx, blk.by, blk.bz};
            std::array<liquidclip::Vertex, 4> source;
            for (int i = 0; i < 4; ++i) {
                for (int k = 0; k < 3; ++k)
                    source[i].position[k] = verts[i][k] - origin[k];
                source[i].uv = {uv[i][0], uv[i][1]};
            }
            const auto triangle = [&](const liquidclip::Vertex& a, const liquidclip::Vertex& b,
                                      const liquidclip::Vertex& c) {
                if (!HasArea(a, b, c))
                    return;
                // Tessellator's quad ABI accepts a triangle with a repeated final vertex.
                // Keep the same opposite-winding water backface as the original path.
                for (bool back : {false, true}) {
                    const liquidclip::Vertex* order[] = {&a, back ? &c : &b, back ? &b : &c, back ? &b : &c};
                    float pos[4][3], coords[4][2];
                    for (int i = 0; i < 4; ++i) {
                        for (int j = 0; j < 3; ++j)
                            pos[i][j] = origin[j] + order[i]->position[j];
                        for (int j = 0; j < 2; ++j)
                            coords[i][j] = order[i]->uv[j];
                    }
                    tess().AddQuad(pos, col, coords, false, even, ao, f.shade, alpha);
                }
            };
            // Clip the two original triangles independently to preserve the
            // diagonal and slope chosen for flowing water.
            const int start = flip ? 1 : 0;
            for (int a = 0; a < 2; ++a)
                for (int b = 0; b < 2; ++b) {
                    const Bounds bounds = FaceBounds(own, adjacent, f.nx, f.ny, f.nz, a, b);
                    if (!bounds.visible)
                        continue;
                    for (int t = 0; t < 2; ++t) {
                        Polygon polygon;
                        polygon.count = 3;
                        polygon.v[0] = source[start];
                        polygon.v[1] = source[(start + 1 + t) & 3];
                        polygon.v[2] = source[(start + 2 + t) & 3];
                        for (int axis = 0; axis < 3 && polygon.count >= 3; ++axis) {
                            polygon = Clip(polygon, axis, bounds.lo[axis], true);
                            polygon = Clip(polygon, axis, bounds.hi[axis], false);
                        }
                        for (int i = 1; i + 1 < polygon.count; ++i)
                            triangle(polygon.v[0], polygon.v[i], polygon.v[i + 1]);
                    }
                }
            return true;
        }

        void EmitFace(const Face& f, std::optional<int> turns = {}) {
            if (FaceHidden(f))
                return;
            int tile = f.tile;
            int glassMode = 0;
            int glassMask = 15;
            if (const int mode = library() ? library()->GlassMode() : 0; mode && IsGlassTile(tile)) {
                glassMode = mode;
                glassMask = GlassMask(f, tile);
                tile = library()->GlassTile(tile, mode, glassMask);
            }
            float verts[4][3], fu[4], fv[4], uv[4][2];
            Corners(f, verts);
            FaceCoordinates(f, fu, fv);
            if (water && f.ny == 0) {
                // Bedrock uses one quadrant of a flowing frame on the side of a full block.
                // Crop within that quadrant to match each vertex's height.
                float span = 0.5f;
                if (native && tileBottom != 0 && BesideCube(f)) {
                    span = 1.0f;
                    tile = tileBottom;
                }
                for (int i = 0; i < 4; ++i) {
                    fu[i] = span * (1.0f - fu[i]);
                    fv[i] = span * (1.0f - (verts[i][1] - blk.by));
                }
            } else if (water && f.ny > 0 && tileSide != 0) {
                const auto [flowX, flowZ] = LiquidFlow(cache(), liquidKind, x, y, z);
                if (flowX != 0 || flowZ != 0) {
                    tile = tileSide;
                    // Rotate a half-width square around the center of the flowing frame.
                    const float scale = 0.5f / std::sqrt(static_cast<float>(flowX * flowX + flowZ * flowZ));
                    const float sinAngle = -scale * flowX;
                    const float cosAngle = scale * flowZ;
                    for (int i = 0; i < 4; ++i) {
                        const float dx = fu[i] - 0.5f, dz = fv[i] - 0.5f;
                        fu[i] = 0.5f + cosAngle * dx + sinAngle * dz;
                        fv[i] = 0.5f - sinAngle * dx + cosAngle * dz;
                    }
                }
            }
            float u0, v0, u1, v1;
            BlockLibrary::TileUV(tile, u0, v0, u1, v1);
            for (int i = 0; i < 4; i++) {
                float du = fu[i], dv = fv[i];
                if (glassMode == 1 || glassMode == 2)
                    InsetGlassUv(du, dv, glassMask);
                uv[i][0] = u0 + du * (u1 - u0);
                uv[i][1] = v0 + dv * (v1 - v0);
            }
            float base[3];
            if (!m.textured || !known)
                base[0] = base[1] = base[2] = 0.6f;
            else if (f.tinted) {
                base[0] = f.r;
                base[1] = f.g;
                base[2] = f.b;
            } else
                base[0] = base[1] = base[2] = 1.0f;

            float col[4][3], lt[4][2], kv[4], ao[4];
            const int center[3] = {x + f.nx, y + f.ny, z + f.nz};
            const int normal[3] = {f.nx, f.ny, f.nz};
            int axis1, axis2, first[3];
            FaceAxes(normal, axis1, axis2);
            FirstCornerOffset(normal, first);
            const float shadeCenter = AoShade(cache(), library(), center[0], center[1], center[2]);
            const PackedLight lightCenter = m.LightAt(center);
            CornerShade shades[2][2];
            if (!water)
                m.ShadeFace(center, normal, axis1, axis2, first, shadeCenter, lightCenter, shades);
            else if (nativeLight)
                LiquidLight(f, lt);
            for (int i = 0; i < 4; i++) {
                if (water) {
                    ao[i] = 1.0f;
                    if (!nativeLight) {
                        lt[i][0] = ownLight.block;
                        lt[i][1] = ownLight.sky;
                    }
                } else {
                    const CornerShade& corner = shades[f.corners[i][axis1]][f.corners[i][axis2]];
                    ao[i] = MaterialOcclusion(corner.ao, blk.app, m.terrainLighting);
                    lt[i][0] = corner.block;
                    lt[i][1] = corner.sky;
                }
                kv[i] = ao[i] * f.shade;
                col[i][0] = base[0] * kv[i];
                col[i][1] = base[1] * kv[i];
                col[i][2] = base[2] * kv[i];
            }
            const bool flip = f.nx != 0;
            const bool holes = library() && library()->AlphaOf(tile).holes;
            const RenderLayer layer = translucent ? RenderLayer::TranslucentCull
                                      : holes     ? RenderLayer::CutoutCull
                                                  : RenderLayer::Solid;
            tess().SetLayer(layer);
            if (water && EmitClippedLiquid(f, verts, uv, col, lt, ao, flip))
                return;
            tess().AddQuad(verts, col, uv, flip, lt, ao, f.shade, alpha);
            if (water) {
                static constexpr int kBack[4] = {0, 3, 2, 1};
                float bv[4][3], bc[4][3], bu[4][2], bl[4][2], ba[4];
                for (int i = 0; i < 4; i++) {
                    const int j = kBack[i];
                    for (int k = 0; k < 3; k++) {
                        bv[i][k] = verts[j][k];
                        bc[i][k] = col[j][k];
                    }
                    bu[i][0] = uv[j][0];
                    bu[i][1] = uv[j][1];
                    bl[i][0] = lt[j][0];
                    bl[i][1] = lt[j][1];
                    ba[i] = ao[j];
                }
                tess().AddQuad(bv, bc, bu, flip, bl, ba, f.shade, alpha);
            }
            const bool covered = overlay.tile && f.ny == 0;
            if (covered)
                tess().PinLastQuad();
            if (turns && !glassMode)
                tess().TurnLastQuad(*turns);
            if (covered)
                EmitOverlay(f, verts, fu, fv, kv, lt, ao, flip, layer);
        }

        void EmitOverlay(const Face& f, const float (&verts)[4][3], const float (&fu)[4],
                         const float (&fv)[4], const float (&kv)[4], const float (&lt)[4][2],
                         const float (&ao)[4], bool flip, RenderLayer restore) {
            float u0, v0, u1, v1;
            BlockLibrary::TileUV(overlay.tile, u0, v0, u1, v1);
            const float inset = 0.02f / 16.0f;
            float uv[4][2], col[4][3];
            for (int i = 0; i < 4; i++) {
                const float du = inset + fu[i] * (1.0f - 2 * inset);
                const float dv = inset + fv[i] * (1.0f - 2 * inset);
                uv[i][0] = u0 + du * (u1 - u0);
                uv[i][1] = v0 + dv * (v1 - v0);
                col[i][0] = overlay.r * kv[i];
                col[i][1] = overlay.g * kv[i];
                col[i][2] = overlay.b * kv[i];
            }
            tess().SetLayer(RenderLayer::Cutout);
            float overlayVerts[4][3];
            const int normal[3] = {f.nx, f.ny, f.nz};
            OffsetOverlayFace(verts, normal, overlayVerts);
            tess().AddQuad(overlayVerts, col, uv, flip, lt, ao, f.shade);
            tess().SetLayer(restore);
        }

        BlockMesher& m;
        BlockCtx& blk;
        const int x, y, z;
        const int liquidKind;
        const bool water;
        // Liquids follow the original in the Bedrock look, and their light unless Java's is chosen.
        const bool native, nativeLight;
        const bool translucent;
        bool brimful = false;
        bool known = false;
        unsigned shut = 0;
        CellLight ownLight;
        float alpha = 1.0f;
        int tileTop = 0, tileSide = 0, tileBottom = 0;
        Style styleTop, styleSide, styleBottom;
        Overlay overlay;
        // The top is given at its corners: x first, then z.
        float bottom = 0.0f, tops[4];
    };

    void BlockMesher::EmitPortal(BlockCtx& blk) {
        const Portal kind = blk.gi->portal;
        const bool nether = kind != Portal::End && kind != Portal::Gateway;
        const auto* appearance =
            kind == Portal::Gateway ? library->LookByName("minecraft:end_portal") : blk.app;
        const int tile = appearance && appearance->top ? appearance->top : blk.app->side;
        if (!tile)
            return;
        float u0, v0, u1, v1;
        BlockLibrary::TileUV(tile, u0, v0, u1, v1);
        // Bedrock's End portal item icon has three transparent rows of rounded corners at
        // either end. Sample its solid centre so neighbouring surfaces meet without holes.
        if (!nether && library->AlphaOf(tile).holes) {
            const float du = (u1 - u0) * (3.0f / 16.0f);
            const float dv = (v1 - v0) * (3.0f / 17.0f);
            u0 += du;
            u1 -= du;
            v0 += dv;
            v1 -= dv;
        }
        float color[4][3];
        // The stars of an End portal are drawn over it, in front of nothing.
        for (auto& channel : color)
            std::ranges::fill(channel, kind == Portal::End ? 0.03f : 1.0f);
        tess.SetLayer(nether ? RenderLayer::TranslucentCull : RenderLayer::Solid);
        // Older servers can omit the axis. In that case the neighbouring portal blocks
        // determine the span, including across chunk boundaries.
        const bool spansZ = kind == Portal::NetherZ ||
                            (kind == Portal::NetherUnknown && (cache.Get(blk.x, blk.y, blk.z - 1) == blk.id ||
                                                               cache.Get(blk.x, blk.y, blk.z + 1) == blk.id));
        for (int side = 0; side < 6; ++side) {
            const auto& [nx, ny, nz] = kCubeNormals[side];
            if (nether && !(spansZ ? nx : nz))
                continue;
            if (kind == Portal::End && side != kUp)
                continue;
            if (kind == Portal::Gateway && cache.Occ(blk.x + nx, blk.y + ny, blk.z + nz))
                continue;
            float pos[4][3], uv[4][2];
            for (int i = 0; i < 4; ++i) {
                const auto& corner = kCubeCorners[side][i];
                pos[i][0] = blk.bx + (nether && nx ? 0.5f + nx * 0.125f : static_cast<float>(corner[0]));
                pos[i][1] = blk.by + (kind == Portal::End ? 0.75f : static_cast<float>(corner[1]));
                pos[i][2] = blk.bz + (nether && nz ? 0.5f + nz * 0.125f : static_cast<float>(corner[2]));
                uv[i][0] = (nx ? i >= 2 : i == 1 || i == 2) ? u1 : u0;
                uv[i][1] = (ny ? i >= 2 : !corner[1]) ? v1 : v0;
            }
            tess.AddQuad(pos, color, uv, false, 15, 15);
        }
    }

    void BlockMesher::EmitCubeOrLiquid(BlockCtx& blk) {
        CubeEmitter(*this, blk).Emit();
    }

}
