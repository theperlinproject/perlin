#include "client/systems/renderer/chunk/mesh/BlockMesher.hpp"

namespace perlin::mesh_detail {
    static int64_t JavaPosSeed(int x, int y, int z) {
        int64_t l = static_cast<int64_t>(static_cast<int32_t>(static_cast<uint32_t>(x) * 3129871u)) ^
                    (static_cast<int64_t>(z) * 116129781LL) ^ static_cast<int64_t>(y);
        l = static_cast<int64_t>(static_cast<uint64_t>(l) * static_cast<uint64_t>(l) * 42317861ULL +
                                 static_cast<uint64_t>(l) * 11ULL);
        return l >> 16;
    }

    struct JavaRandom {
        int64_t seed;
        explicit JavaRandom(int64_t s) : seed((s ^ 0x5DEECE66DLL) & ((1LL << 48) - 1)) {}
        int Next(int bits) {
            seed = (seed * 0x5DEECE66DLL + 0xBLL) & ((1LL << 48) - 1);
            return static_cast<int>(seed >> (48 - bits));
        }
        int NextInt(int bound) {
            int r = Next(31);
            const int m = bound - 1;
            if ((bound & m) == 0)
                return static_cast<int>((static_cast<int64_t>(bound) * static_cast<int64_t>(r)) >> 31);
            for (int u = r;
                 static_cast<int32_t>(static_cast<uint32_t>(u) - static_cast<uint32_t>(r = u % bound) +
                                      static_cast<uint32_t>(m)) < 0;
                 u = Next(31)) {}
            return r;
        }
    };

    static void ModelOffset(int x, int z, int kind, float& dx, float& dy, float& dz) {
        dx = dy = dz = 0.0f;
        const int64_t seed = JavaPosSeed(x, 0, z);
        const float maxH = kind == 3 ? 0.125f : 0.25f;
        dx = std::clamp((static_cast<float>(seed & 15) / 15.0f - 0.5f) * 0.5f, -maxH, maxH);
        dz = std::clamp((static_cast<float>((seed >> 8) & 15) / 15.0f - 0.5f) * 0.5f, -maxH, maxH);
        if (kind == 2)
            dy = (static_cast<float>((seed >> 4) & 15) / 15.0f - 1.0f) * 0.2f;
    }

    constexpr int kFaceNormal[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
    constexpr float kFaceShade[6] = {0.5f, 1.0f, 0.8f, 0.8f, 0.6f, 0.6f};
    constexpr int kVertexOrder[4] = {0, 3, 2, 1};

    float ModelFaceShade(const ModelQuad& q, bool flush, TerrainLighting terrainLighting) {
        if (!q.shade)
            return 1.0f;
        if (UsesJavaLighting(terrainLighting))
            return kFaceShade[q.shadeDir];

        const float axisShade =
            q.dir < 2 ? VerticalFaceShade(terrainLighting, q.dir == 1) : kFaceShade[q.dir];
        if (flush)
            return axisShade;

        glm::vec3 normal = glm::cross(glm::make_vec3(q.pos[1]) - glm::make_vec3(q.pos[0]),
                                      glm::make_vec3(q.pos[2]) - glm::make_vec3(q.pos[0]));
        const float lengthSquared = glm::dot(normal, normal);
        if (lengthSquared <= 0.0f)
            return axisShade;
        const int* axis = kFaceNormal[q.dir];
        if (glm::dot(normal, glm::vec3(axis[0], axis[1], axis[2])) < 0.0f)
            normal = -normal;
        const Dimension dimension =
            UsesNetherLighting(terrainLighting) ? Dimension::Nether : Dimension::Overworld;
        return BedrockFaceDimming(normal / std::sqrt(lengthSquared), dimension);
    }

    class BlockMesher::ModelEmitter {
    public:
        ModelEmitter(BlockMesher& mesher, BlockCtx& blk, const ModelEntry& entry)
            : m(mesher), blk(blk), entry(entry), models(mesher.library->Models()) {
            if (!entry.direct && blk.gi->plant != PlantPlacement::None &&
                UsesBedrockStyle(m.terrainLighting)) {
                // The sunflower head and stem share the light of the plant cell.
                nativePlant = true;
                const auto light = m.OwnLight(blk.x, blk.y, blk.z, blk.id);
                for (int i = 0; i < 2; ++i)
                    for (int j = 0; j < 2; ++j) {
                        corners[0].ao[i][j] = 1.0f;
                        corners[0].block[i][j] = light.block;
                        corners[0].sky[i][j] = light.sky;
                    }
                const auto delta = BedrockPlantOffset(blk.gi->plant, m.baseX + blk.x, blk.y, m.baseZ + blk.z);
                offset[0] = delta.x;
                offset[1] = delta.y;
                offset[2] = delta.z;
            } else if (entry.offset) {
                const int bamboo = BambooKind(blk.id);
                if (bamboo == 1 || bamboo == 2) {
                    const auto delta =
                        physics::BambooModelOffset({m.baseX + blk.x, blk.y, m.baseZ + blk.z}, bamboo == 2);
                    offset[0] = delta.x;
                    offset[1] = delta.y;
                    offset[2] = delta.z;
                } else if (bamboo != 3) {
                    ModelOffset(m.baseX + blk.x, m.baseZ + blk.z, entry.offset, offset[0], offset[1],
                                offset[2]);
                }
            }
        }

        void EmitAll() {
            if (entry.direct) {
                for (const ModelQuad& q : entry.quads)
                    EmitQuad(q);
                return;
            }
            JavaRandom rng(JavaPosSeed(m.baseX + blk.x, blk.y, m.baseZ + blk.z));
            for (const auto& group : entry.groups)
                if (const ModelEntry::Choice* pick = PickVariant(group, rng))
                    for (const ModelQuad& q : models.Variant(pick->variant))
                        EmitQuad(q);
        }

    private:
        struct Corners {
            float ao[2][2];
            float block[2][2];
            float sky[2][2];
        };

        struct QuadTexture {
            int tile = 0;
            int baseTile = 0;
            BlockLibrary::TileAlpha alpha;
            bool glass = false;
            float uv[4][2];
        };

        static const ModelEntry::Choice* PickVariant(const std::vector<ModelEntry::Choice>& group,
                                                     JavaRandom& rng) {
            if (group.empty())
                return nullptr;
            if (group.size() == 1)
                return &group[0];
            int total = 0;
            for (const auto& choice : group)
                total += choice.weight;
            int roll = rng.NextInt(total > 0 ? total : 1);
            for (const auto& choice : group) {
                roll -= choice.weight;
                if (roll < 0)
                    return &choice;
            }
            return &group[0];
        }

        uint16_t NeighbourId(int dx, int dy, int dz) const {
            return m.cache.Get(blk.x + dx, blk.y + dy, blk.z + dz);
        }

        bool ResolveTexture(const ModelQuad& q, QuadTexture& tex) const {
            if (!q.tile && (q.tex == 0xFFFF || q.tex >= models.tiles.size()))
                return false;
            tex.tile = q.tile ? q.tile : models.tiles[q.tex];
            if (!tex.tile)
                return false;
            if (m.cache.legacyJava && blk.gi->stoneStairs) {
                if (const auto* cobble = m.library->LookByName("minecraft:cobblestone");
                    cobble && cobble->side)
                    tex.tile = cobble->side;
            }
            tex.baseTile = tex.tile;
            tex.alpha = m.library->AlphaOf(tex.tile);
            tex.glass = m.library->IsGlassBase(tex.tile);
            for (int k = 0; k < 4; k++) {
                tex.uv[k][0] = q.uv[k][0];
                tex.uv[k][1] = q.uv[k][1];
            }
            return true;
        }

        bool GlassEdgeExposed(const ModelQuad& q, const float* from, const float* to, bool negate,
                              int baseTile) const {
            int d[3];
            for (int a = 0; a < 3; a++) {
                const float diff = to[a] - from[a];
                d[a] = std::fabs(diff) < 1e-3f ? 0 : (diff > 0 ? 1 : -1);
                if (negate)
                    d[a] = -d[a];
            }
            if (!m.SameGlass(blk.id, NeighbourId(d[0], d[1], d[2]), baseTile))
                return true;
            const int* face = kFaceNormal[q.dir];
            return m.SameGlass(blk.id, NeighbourId(d[0] + face[0], d[1] + face[1], d[2] + face[2]), baseTile);
        }

        void ConnectGlass(const ModelQuad& q, QuadTexture& tex) const {
            const int mode = m.library->GlassMode();
            if (!mode || !tex.glass)
                return;
            float umin = 1e9f, umax = -1e9f, vmin = 1e9f, vmax = -1e9f;
            for (const auto& corner : q.uv) {
                umin = std::min(umin, corner[0]);
                umax = std::max(umax, corner[0]);
                vmin = std::min(vmin, corner[1]);
                vmax = std::max(vmax, corner[1]);
            }
            int ia = -1, ib = -1, ic = -1;
            for (int k = 0; k < 4; k++) {
                const bool atU0 = std::fabs(q.uv[k][0] - umin) < 0.01f;
                const bool atU16 = std::fabs(q.uv[k][0] - umax) < 0.01f;
                const bool atV0 = std::fabs(q.uv[k][1] - vmin) < 0.01f;
                const bool atV16 = std::fabs(q.uv[k][1] - vmax) < 0.01f;
                if (atU0 && atV0)
                    ia = k;
                else if (atU16 && atV0)
                    ib = k;
                else if (atU0 && atV16)
                    ic = k;
            }
            if (ia < 0 || ib < 0 || ic < 0) {
                if (mode == 3)
                    tex.tile = m.library->GlassTile(tex.tile, mode, 0);
                return;
            }
            const bool edgeL = umin < 0.01f, edgeR = umax > 15.99f, edgeT = vmin < 0.01f,
                       edgeB = vmax > 15.99f;
            int mask = 0;
            if (edgeL && GlassEdgeExposed(q, q.pos[ia], q.pos[ib], true, tex.baseTile))
                mask |= 1;
            if (edgeR && GlassEdgeExposed(q, q.pos[ia], q.pos[ib], false, tex.baseTile))
                mask |= 2;
            if (edgeT && GlassEdgeExposed(q, q.pos[ia], q.pos[ic], true, tex.baseTile))
                mask |= 4;
            if (edgeB && GlassEdgeExposed(q, q.pos[ia], q.pos[ic], false, tex.baseTile))
                mask |= 8;
            tex.tile = m.library->GlassTile(tex.tile, mode, mask);
            if (mode != 1 && mode != 2)
                return;
            const float inset = BlockLibrary::GlassInset() * 16.0f;
            for (auto& corner : tex.uv) {
                float& u = corner[0];
                float& v = corner[1];
                if (edgeL && !(mask & 1) && std::fabs(u - umin) < 0.01f)
                    u = inset;
                else if (edgeR && !(mask & 2) && std::fabs(u - umax) < 0.01f)
                    u = 16.0f - inset;
                if (edgeT && !(mask & 4) && std::fabs(v - vmin) < 0.01f)
                    v = inset;
                else if (edgeB && !(mask & 8) && std::fabs(v - vmax) < 0.01f)
                    v = 16.0f - inset;
            }
        }

        static bool LiesOnFacePlane(const ModelQuad& q) {
            const int dir = q.dir;
            const int axis = dir < 2 ? 1 : (dir < 4 ? 2 : 0);
            const float plane = (dir & 1) ? 1.0f : 0.0f;
            for (const auto& corner : q.pos)
                if (std::fabs(corner[axis] - plane) > 1e-4f)
                    return false;
            return true;
        }

        bool Hidden(const ModelQuad& q, const QuadTexture& tex, bool flush, uint16_t neighbour) const {
            if (!tex.alpha.translucent && !tex.glass)
                return false;
            if (q.cull < 0) {
                if (!flush)
                    return false;
                const int* nrm = kFaceNormal[q.dir];
                neighbour = NeighbourId(nrm[0], nrm[1], nrm[2]);
            }
            return neighbour != 0 &&
                   (neighbour == blk.id || ((q.cull >= 0 || tex.glass) && m.library->GlassMode() &&
                                            m.library->Look(neighbour).side == tex.baseTile));
        }

        void BuildCorners(int dir, bool flush, Corners& out) const {
            const int* nrm = kFaceNormal[dir];
            int axis1, axis2, first[3];
            FaceAxes(nrm, axis1, axis2);
            FirstCornerOffset(nrm, first);
            const int center[3] = {blk.x + (flush ? nrm[0] : 0), blk.y + (flush ? nrm[1] : 0),
                                   blk.z + (flush ? nrm[2] : 0)};
            const float shadeCenter = AoShade(m.cache, m.library, center[0], center[1], center[2]);
            const PackedLight lightCenter = m.LightAt(center);
            CornerShade shades[2][2];
            m.ShadeFace(center, nrm, axis1, axis2, first, shadeCenter, lightCenter, shades);
            for (int s1 = 0; s1 < 2; s1++)
                for (int s2 = 0; s2 < 2; s2++) {
                    const CornerShade& corner = shades[s1][s2];
                    out.ao[s1][s2] = corner.ao;
                    out.block[s1][s2] = corner.block;
                    out.sky[s1][s2] = corner.sky;
                }
        }

        const Corners& CornersFor(int dir, bool flush) {
            const int key = dir * 2 + (flush ? 1 : 0);
            if (!have[key]) {
                have[key] = true;
                BuildCorners(dir, flush, corners[key]);
            }
            return corners[key];
        }

        std::array<float, 3> BaseColor(const ModelQuad& q, int tile) {
            const bool modelTexture = !q.tile && q.tex < models.Textures().size();
            const std::string& texture = modelTexture ? models.Textures()[q.tex] : m.FactsOfTile(tile).path;
            const TexFacts& facts =
                modelTexture ? m.ModelTextureFacts(models.Textures(), q.tex) : m.FactsOfTile(tile);
            constexpr std::array<float, 3> base = {1, 1, 1};
            // Java's own leaves are darker than these. Its model asks for a tint that bamboo does not have.
            if (facts.bamboo && UsesJavaLighting(m.terrainLighting))
                return {0.63f, 0.63f, 0.63f};
            if (q.tint < 0 || q.tile)
                return base;
            // A leaf cube typically repeats the same tinted texture on all six faces.
            // Keep the result local to this block, including its exact biome blend.
            if (lastTintTile != tile || lastTintTexture != q.tex || lastTintTop != (q.dir == 1)) {
                lastTintTile = tile;
                lastTintTexture = q.tex;
                lastTintTop = q.dir == 1;
                lastTint = m.BiomeTintFor(blk, texture, tile, lastTintTop, facts);
            }
            const auto& tint = lastTint;
            if (tint[3])
                return {tint[0], tint[1], tint[2]};
            const BlockAppearance* app = blk.app;
            if (app && (app->tintTop || app->tintSide || app->tintBottom))
                return {app->tintR, app->tintG, app->tintB};
            return base;
        }

        void EmitQuad(const ModelQuad& q) {
            // Most quads of a model face a full neighbour: drop those before looking at the texture.
            uint16_t neighbour = 0;
            if (q.cull >= 0) {
                const int* nb = kFaceNormal[q.cull];
                neighbour = NeighbourId(nb[0], nb[1], nb[2]);
                if (neighbour && (m.cache.Occ(blk.x + nb[0], blk.y + nb[1], blk.z + nb[2]) ||
                                  blk.block->HidesLeafFace(neighbour)))
                    return;
            }
            QuadTexture tex;
            if (!ResolveTexture(q, tex))
                return;
            ConnectGlass(q, tex);
            const bool flush = LiesOnFacePlane(q);
            if (Hidden(q, tex, flush, neighbour))
                return;
            const int dir = q.dir;
            int axis1, axis2;
            FaceAxes(kFaceNormal[dir], axis1, axis2);
            const Corners& light = nativePlant ? corners[0] : CornersFor(dir, flush);
            const std::array<float, 3> base = BaseColor(q, tex.tile);
            float u0, v0, u1, v1;
            BlockLibrary::TileUV(tex.tile, u0, v0, u1, v1);
            const float dirShade = nativePlant ? 1.0f : ModelFaceShade(q, flush, m.terrainLighting);
            float pos[4][3], col[4][3], uv[4][2], lt[4][2], vertexAo[4];
            for (int k = 0; k < 4; k++) {
                const int i = kVertexOrder[k];
                pos[k][0] = blk.bx + q.pos[i][0] + offset[0];
                pos[k][1] = blk.by + q.pos[i][1] + offset[1];
                pos[k][2] = blk.bz + q.pos[i][2] + offset[2];
                const float p1 = std::clamp(q.pos[i][axis1], 0.0f, 1.0f);
                const float p2 = std::clamp(q.pos[i][axis2], 0.0f, 1.0f);
                float ao = 0, bl = 0, sk = 0;
                if ((p1 == 0.0f || p1 == 1.0f) && (p2 == 0.0f || p2 == 1.0f)) {
                    // A corner of the block face (most model quads): that corner's values, as the
                    // weighted sum below gives them exactly.
                    const int s1 = p1 != 0.0f, s2 = p2 != 0.0f;
                    ao = light.ao[s1][s2];
                    bl = light.block[s1][s2];
                    sk = light.sky[s1][s2];
                } else {
                    for (int s1 = 0; s1 < 2; s1++)
                        for (int s2 = 0; s2 < 2; s2++) {
                            const float w = (s1 ? p1 : 1 - p1) * (s2 ? p2 : 1 - p2);
                            ao += w * light.ao[s1][s2];
                            bl += w * light.block[s1][s2];
                            sk += w * light.sky[s1][s2];
                        }
                }
                if (q.light) {
                    bl = std::max(bl, static_cast<float>(q.light));
                    sk = std::max(sk, static_cast<float>(q.light));
                }
                ao = MaterialOcclusion(ao, blk.app, m.terrainLighting, q.aoExponent);
                vertexAo[k] = ao;
                const float shade = ao * dirShade;
                col[k][0] = base[0] * shade;
                col[k][1] = base[1] * shade;
                col[k][2] = base[2] * shade;
                lt[k][0] = bl;
                lt[k][1] = sk;
                uv[k][0] = u0 + (tex.uv[i][0] / 16.0f) * (u1 - u0);
                uv[k][1] = v0 + (tex.uv[i][1] / 16.0f) * (v1 - v0);
            }
            m.tess.SetLayer(tex.alpha.translucent ? RenderLayer::TranslucentCull
                            : tex.alpha.holes     ? RenderLayer::CutoutCull
                                                  : RenderLayer::Solid);
            m.tess.AddQuad(pos, col, uv, false, lt, vertexAo, dirShade);
            if (const auto turns = blk.TextureTurns(dir); turns && !entry.direct && !tex.glass)
                m.tess.TurnLastQuad(*turns);
        }

        BlockMesher& m;
        BlockCtx& blk;
        const ModelEntry& entry;
        const BlockModels& models;
        bool nativePlant = false;
        float offset[3] = {0, 0, 0};
        bool have[12] = {};
        Corners corners[12];
        int lastTintTile = -1;
        uint16_t lastTintTexture = 0;
        bool lastTintTop = false;
        std::array<float, 4> lastTint{};
    };

    void BlockMesher::EmitModel(BlockCtx& blk) {
        ModelEmitter(*this, blk, *blk.modelEntry).EmitAll();
    }

}
