#include "client/systems/renderer/chunk/mesh/BlockMesher.hpp"

namespace perlin::mesh_detail {
    static uint16_t EffLiquid(const BlockCache& cache, BlockLibrary* library, int x, int y, int z) {
        const uint16_t id = cache.Get(x, y, z);
        if (id != 0 && IsLiquidId(library, id))
            return id;
        const uint16_t l = cache.Liquid(x, y, z);
        return l != 0 && IsLiquidId(library, l) ? l : 0;
    }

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

    static int LiquidDepthAt(const BlockCache& cache, BlockLibrary* library, int kind, int x, int y, int z) {
        const uint16_t id = EffLiquid(cache, library, x, y, z);
        return id && LiquidKind(library, id) == kind ? std::max(GeomFor(id).liquidDepth, 0) : -1;
    }

    static float LiquidHeightAt(const BlockCache& cache, BlockLibrary* library, int kind, int x, int y,
                                int z) {
        const int depth = LiquidDepthAt(cache, library, kind, x, y, z);
        if (depth < 0)
            return cache.Occ(x, y, z) ? -1.0f : 0.0f;
        if (LiquidDepthAt(cache, library, kind, x, y + 1, z) >= 0)
            return 1.0f;
        return 1.0f - static_cast<float>(depth < 8 ? depth + 1 : 1) / 9.0f;
    }

    static float LiquidCornerHeight(const BlockCache& cache, BlockLibrary* library, int kind, int x, int y,
                                    int z, int dx, int dz, float center) {
        if (center == 1.0f)
            return 1.0f;
        const float sideX = LiquidHeightAt(cache, library, kind, x + dx, y, z);
        const float sideZ = LiquidHeightAt(cache, library, kind, x, y, z + dz);
        if (sideX == 1.0f || sideZ == 1.0f)
            return 1.0f;
        // A diagonal can shape this corner only if liquid reaches it through an adjoining side.
        const float diagonal =
            sideX > 0.0f || sideZ > 0.0f ? LiquidHeightAt(cache, library, kind, x + dx, y, z + dz) : -1.0f;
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

    static std::array<int, 2> LiquidFlow(const BlockCache& cache, BlockLibrary* library, int kind, int x,
                                         int y, int z) {
        const int depth = LiquidDepthAt(cache, library, kind, x, y, z);
        const int current = depth >= 8 ? 0 : depth;
        std::array<int, 2> flow{};
        static constexpr int directions[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
        for (const auto& [dx, dz] : directions) {
            const int nx = x + dx, nz = z + dz;
            int adjacent = LiquidDepthAt(cache, library, kind, nx, y, nz);
            int drop = 0;
            if (adjacent < 0 && !cache.Occ(nx, y, nz)) {
                adjacent = LiquidDepthAt(cache, library, kind, nx, y - 1, nz);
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

    class BlockMesher::CubeEmitter {
    public:
        CubeEmitter(BlockMesher& mesher, BlockCtx& blk)
            : m(mesher), blk(blk), x(blk.x), y(blk.y), z(blk.z),
              liquidKind(blk.app ? LiquidKind(mesher.library, blk.id) : 0), water(liquidKind != 0),
              translucent(liquidKind == 1 ||
                          (liquidKind == 0 && mesher.textured && IsTranslucentId(mesher.library, blk.id))) {}

        void Emit() {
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
            const int (*cells)[3];
            const float (*verts)[3];
        };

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

        void BuildShape() {
            const float bx = blk.bx, by = blk.by, bz = blk.bz;
            float yBot = by, yTop = by + 1.0f;
            float h[4] = {-1, -1, -1, -1};
            if (water) {
                const float center = LiquidHeightAt(cache(), library(), liquidKind, x, y, z);
                const float inset = center == 1.0f || cache().Occ(x, y + 1, z) ? 0.0f : 0.001f;
                static constexpr int corners[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
                for (int i = 0; i < 4; ++i) {
                    const auto& [dx, dz] = corners[i];
                    const float height =
                        LiquidCornerHeight(cache(), library(), liquidKind, x, y, z, dx, dz, center);
                    h[i] = by + (height - inset);
                }
                yTop = std::max(std::max(h[0], h[1]), std::max(h[2], h[3]));
            } else if (blk.gi->slab) {
                if (blk.gi->slabTop)
                    yBot = by + 0.5f;
                else
                    yTop = by + 0.5f;
            }
            const float c00 = water ? h[0] : yTop;
            const float c10 = water ? h[1] : yTop;
            const float c01 = water ? h[2] : yTop;
            const float c11 = water ? h[3] : yTop;
            const float topV[4][3] = {
                {bx, c00, bz}, {bx + 1, c10, bz}, {bx + 1, c11, bz + 1}, {bx, c01, bz + 1}};
            const float bottomV[4][3] = {
                {bx, yBot, bz + 1}, {bx + 1, yBot, bz + 1}, {bx + 1, yBot, bz}, {bx, yBot, bz}};
            const float posX[4][3] = {
                {bx + 1, c10, bz}, {bx + 1, yBot, bz}, {bx + 1, yBot, bz + 1}, {bx + 1, c11, bz + 1}};
            const float negX[4][3] = {{bx, c01, bz + 1}, {bx, yBot, bz + 1}, {bx, yBot, bz}, {bx, c00, bz}};
            const float posZ[4][3] = {
                {bx, c01, bz + 1}, {bx + 1, c11, bz + 1}, {bx + 1, yBot, bz + 1}, {bx, yBot, bz + 1}};
            const float negZ[4][3] = {{bx + 1, c10, bz}, {bx, c00, bz}, {bx, yBot, bz}, {bx + 1, yBot, bz}};
            std::memcpy(top, topV, sizeof top);
            std::memcpy(bottom, bottomV, sizeof bottom);
            std::memcpy(px, posX, sizeof px);
            std::memcpy(nx, negX, sizeof nx);
            std::memcpy(pz, posZ, sizeof pz);
            std::memcpy(nz, negZ, sizeof nz);
            const int cellTop[4][3] = {
                {x, y + 1, z}, {x + 1, y + 1, z}, {x + 1, y + 1, z + 1}, {x, y + 1, z + 1}};
            const int cellBottom[4][3] = {{x, y, z + 1}, {x + 1, y, z + 1}, {x + 1, y, z}, {x, y, z}};
            const int cellPx[4][3] = {
                {x + 1, y + 1, z}, {x + 1, y, z}, {x + 1, y, z + 1}, {x + 1, y + 1, z + 1}};
            const int cellNx[4][3] = {{x, y + 1, z + 1}, {x, y, z + 1}, {x, y, z}, {x, y + 1, z}};
            const int cellPz[4][3] = {
                {x, y + 1, z + 1}, {x + 1, y + 1, z + 1}, {x + 1, y, z + 1}, {x, y, z + 1}};
            const int cellNz[4][3] = {{x + 1, y + 1, z}, {x, y + 1, z}, {x, y, z}, {x + 1, y, z}};
            std::memcpy(cTop, cellTop, sizeof cTop);
            std::memcpy(cBottom, cellBottom, sizeof cBottom);
            std::memcpy(cPx, cellPx, sizeof cPx);
            std::memcpy(cNx, cellNx, sizeof cNx);
            std::memcpy(cPz, cellPz, sizeof cPz);
            std::memcpy(cNz, cellNz, sizeof cNz);
        }

        bool Shut(int dx, int dy, int dz) const {
            return cache().Get(x + dx, y + dy, z + dz) != 0 && cache().Occ(x + dx, y + dy, z + dz);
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
            const bool sideOpen = !Shut(1, 0, 0) || !Shut(-1, 0, 0) || !Shut(0, 0, 1) || !Shut(0, 0, -1);
            const bool needTop = !Shut(0, 1, 0) || sideOpen;
            const bool needBottom = !Shut(0, -1, 0);
            if (known) {
                static constexpr std::array<float, 4> kSkip{0, 0, 0, 0};
                ApplyBiomeTint(styleTop, needTop ? m.BiomeTintFor(blk, *topTexture, tileTop, true) : kSkip);
                // The side base is untinted; only the separate grass mask receives biome color.
                if (app && app->overlayFrac > 0 && app->overlayTile)
                    styleSide.tinted = false;
                else
                    ApplyBiomeTint(styleSide,
                                   sideOpen ? m.BiomeTintFor(blk, *sideTexture, tileSide, false) : kSkip);
                ApplyBiomeTint(styleBottom,
                               needBottom ? m.BiomeTintFor(blk, *bottomTexture, tileBottom, false) : kSkip);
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

        Face MakeFace(int fx, int fy, int fz, int tile, const Style& style, float shade,
                      const int (*cells)[3], const float (*verts)[3]) const {
            if (fy != 0)
                shade = VerticalFaceShade(m.terrainLighting, fy > 0);
            return Face{fx, fy, fz, tile, style.r, style.g, style.b, style.tinted, shade, cells, verts};
        }

        void EmitWaterFaces() {
            const auto water = [](Style s) {
                s.tinted = true;
                return s;
            };
            if (liquidKind == 1)
                alpha =
                    m.haveTints ? m.tints->WaterOpacity(*blk.biomeName) : BiomeTints::kDefaultWaterOpacity;
            EmitFace(MakeFace(0, 1, 0, tileTop, water(styleTop), kShadeTop, cTop, top));
            EmitFace(MakeFace(0, -1, 0, tileBottom ? tileBottom : tileTop, water(styleBottom), kShadeBottom,
                              cBottom, bottom));
            EmitFace(MakeFace(1, 0, 0, tileSide, water(styleSide), kShadeX, cPx, px));
            EmitFace(MakeFace(-1, 0, 0, tileSide, water(styleSide), kShadeX, cNx, nx));
            EmitFace(MakeFace(0, 0, 1, tileSide, water(styleSide), kShadeZ, cPz, pz));
            EmitFace(MakeFace(0, 0, -1, tileSide, water(styleSide), kShadeZ, cNz, nz));
        }

        void EmitSolidFaces() {
            const BlockAppearance* app = blk.app;
            EmitFace(MakeFace(0, 1, 0, tileTop, styleTop, kShadeTop, cTop, top));
            EmitFace(MakeFace(0, -1, 0, tileBottom, styleBottom, kShadeBottom, cBottom, bottom));
            if (app && app->overlayFrac > 0 && app->overlayTile && !blk.gi->slab && styleTop.tinted &&
                tileSide)
                overlay = {app->overlayTile, styleTop.r, styleTop.g, styleTop.b};
            if (library() && library()->BetterGrass() && tileTop && tileSide && styleTop.tinted &&
                (overlay.tile || (blk.gi->grass && !blk.gi->grassPlant && !blk.gi->slab))) {
                overlay.tile = 0;
                EmitFace(MakeFace(1, 0, 0, tileTop, styleTop, kShadeX, cPx, px));
                EmitFace(MakeFace(-1, 0, 0, tileTop, styleTop, kShadeX, cNx, nx));
                EmitFace(MakeFace(0, 0, 1, tileTop, styleTop, kShadeZ, cPz, pz));
                EmitFace(MakeFace(0, 0, -1, tileTop, styleTop, kShadeZ, cNz, nz));
                return;
            }
            const auto sideTile = [&](int i) {
                return app && app->sideTile[i] ? app->sideTile[i] : tileSide;
            };
            EmitFace(MakeFace(1, 0, 0, sideTile(0), styleSide, kShadeX, cPx, px));
            EmitFace(MakeFace(-1, 0, 0, sideTile(1), styleSide, kShadeX, cNx, nx));
            EmitFace(MakeFace(0, 0, 1, sideTile(2), styleSide, kShadeZ, cPz, pz));
            EmitFace(MakeFace(0, 0, -1, sideTile(3), styleSide, kShadeZ, cNz, nz));
        }

        bool FaceHidden(const Face& f) const {
            const uint16_t neighbour = cache().Get(x + f.nx, y + f.ny, z + f.nz);
            if (neighbour != 0 && cache().Occ(x + f.nx, y + f.ny, z + f.nz))
                return true;
            if (neighbour != 0 && gCullInnerLeaves.load(std::memory_order_relaxed) && IsLeafBlock(blk.id) &&
                IsLeafBlock(neighbour))
                return true;
            if (neighbour != 0 && (translucent || IsGlassTile(f.tile)) &&
                (neighbour == blk.id || (library() && library()->GlassMode() && IsGlassTile(f.tile) &&
                                         library()->Look(neighbour).side == f.tile)))
                return true;
            if (!water)
                return false;
            const uint16_t other = EffLiquid(cache(), library(), x + f.nx, y + f.ny, z + f.nz);
            return other != 0 && LiquidKind(library(), other) == liquidKind;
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
                const auto& c = f.cells[i];
                if (f.nx != 0) {
                    fu[i] = static_cast<float>(c[2] - z);
                    if (f.nx > 0)
                        fu[i] = 1.0f - fu[i];
                    fv[i] = 1.0f - static_cast<float>(c[1] - y);
                } else if (f.nz != 0) {
                    fu[i] = static_cast<float>(c[0] - x);
                    if (f.nz < 0)
                        fu[i] = 1.0f - fu[i];
                    fv[i] = 1.0f - static_cast<float>(c[1] - y);
                } else {
                    fu[i] = static_cast<float>(c[0] - x);
                    fv[i] = f.ny > 0 ? static_cast<float>(c[2] - z) : 1.0f - static_cast<float>(c[2] - z);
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

        void EmitFace(const Face& f) {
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
            float fu[4], fv[4], uv[4][2];
            FaceCoordinates(f, fu, fv);
            if (water && f.ny == 0) {
                // Bedrock uses one quadrant of a flowing frame on the side of a full block.
                // Crop within that quadrant to match each vertex's height.
                for (int i = 0; i < 4; ++i) {
                    fu[i] = 0.5f * (1.0f - fu[i]);
                    fv[i] = 0.5f * (1.0f - (f.verts[i][1] - blk.by));
                }
            } else if (water && f.ny > 0 && tileSide != 0) {
                const auto [flowX, flowZ] = LiquidFlow(cache(), library(), liquidKind, x, y, z);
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
            const int origin[3] = {x, y, z};
            CornerShade shades[2][2];
            if (!water)
                m.ShadeFace(center, normal, axis1, axis2, first, shadeCenter, lightCenter, shades);
            for (int i = 0; i < 4; i++) {
                if (water) {
                    ao[i] = 1.0f;
                    lt[i][0] = blk.cellLight.block;
                    lt[i][1] = blk.cellLight.sky;
                } else {
                    const int a = f.cells[i][axis1] - origin[axis1] > 0 ? 1 : 0;
                    const int b = f.cells[i][axis2] - origin[axis2] > 0 ? 1 : 0;
                    const CornerShade& corner = shades[a][b];
                    ao[i] = corner.ao;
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
            tess().AddQuad(f.verts, col, uv, flip, lt, ao, f.shade, alpha);
            if (water) {
                static constexpr int kBack[4] = {0, 3, 2, 1};
                float bv[4][3], bc[4][3], bu[4][2], bl[4][2], ba[4];
                for (int i = 0; i < 4; i++) {
                    const int j = kBack[i];
                    for (int k = 0; k < 3; k++) {
                        bv[i][k] = f.verts[j][k];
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
            if (overlay.tile && f.ny == 0) {
                tess().PinLastQuad();
                EmitOverlay(f, fu, fv, kv, lt, ao, flip, layer);
            }
        }

        void EmitOverlay(const Face& f, const float (&fu)[4], const float (&fv)[4], const float (&kv)[4],
                         const float (&lt)[4][2], const float (&ao)[4], bool flip, RenderLayer restore) {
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
            tess().AddQuad(f.verts, col, uv, flip, lt, ao, f.shade);
            tess().SetLayer(restore);
        }

        BlockMesher& m;
        BlockCtx& blk;
        const int x, y, z;
        const int liquidKind;
        const bool water;
        const bool translucent;
        bool known = false;
        float alpha = 1.0f;
        int tileTop = 0, tileSide = 0, tileBottom = 0;
        Style styleTop, styleSide, styleBottom;
        Overlay overlay;
        float top[4][3], bottom[4][3], px[4][3], nx[4][3], pz[4][3], nz[4][3];
        int cTop[4][3], cBottom[4][3], cPx[4][3], cNx[4][3], cPz[4][3], cNz[4][3];
    };

    void BlockMesher::EmitCubeOrLiquid(BlockCtx& blk) {
        CubeEmitter(*this, blk).Emit();
    }

}
