#pragma once
#include "client/systems/gfx/VertexHalf.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <vector>

namespace perlin {
    enum class RenderLayer : uint8_t { Solid, Cutout, Translucent, CutoutCull, TranslucentCull };
    constexpr int kRenderLayerCount = 5;

    struct Vertex {
        float x, y, z;
        uint32_t rgba;
        float u, v;
        uint32_t light;

        uint32_t normal;
        float entity;
        float midU, midV;
        float tangent;
    };
    static_assert(sizeof(Vertex) == 48, "Vertex layout must match the GPU vertex layout");

    constexpr int kFaceGroups = 7;
    constexpr int kSplitLayers = 2;
    constexpr int SplitSlot(RenderLayer layer) {
        return layer == RenderLayer::Solid ? 0 : layer == RenderLayer::CutoutCull ? 1 : -1;
    }

    struct MeshSection {
        int sy;
        std::array<uint32_t, kRenderLayerCount> start;
        std::array<uint32_t, kRenderLayerCount> count;
        bool split = false;
        std::array<std::array<uint32_t, kFaceGroups>, kSplitLayers> faces{};
        uint64_t revision = 0;
    };

    struct SectionVis {
        int sy;
        uint16_t conn;
    };

    struct SpecialBlock {
        int x, y, z;
        uint16_t id;
    };

    inline uint32_t PackColor(float r, float g, float b, float a = 1.0f) {
        auto q = [](float c) -> uint32_t {
            c = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
            return static_cast<uint32_t>(c * 255.0f + 0.5f);
        };
        return q(r) | (q(g) << 8) | (q(b) << 16) | (q(a) << 24);
    }

    inline uint32_t PackLight(float block, float sky) {
        auto q = [](float level) -> uint32_t {
            level = level < 0.0f ? 0.0f : (level > 15.0f ? 15.0f : level);
            return static_cast<uint32_t>(level * 16.0f + 0.5f);
        };
        return q(block) | (q(sky) << 8);
    }

    struct QuadInfo {
        float bx, by, bz;
        uint16_t block;
        uint8_t layer;
    };

    class Tessellator {
    public:
        static void SetCaptureQuadInfo(bool on) {
            capture.store(on, std::memory_order_relaxed);
        }
        static bool CaptureQuadInfo() {
            return capture.load(std::memory_order_relaxed);
        }
        static void SetMergeFaces(bool on) {
            mergeFaces.store(on, std::memory_order_relaxed);
        }
        static bool MergeFaces() {
            return mergeFaces.load(std::memory_order_relaxed);
        }
        // Shader packs move the corners of water, so they need one face for each block.
        static void SetMergeWater(bool on) {
            mergeWater.store(on, std::memory_order_relaxed);
        }
        static bool MergeWater() {
            return mergeWater.load(std::memory_order_relaxed);
        }
        size_t MergedAway() const {
            return mergedAway;
        }
        // For a mesh that is read back face by face. Call it after Begin.
        void KeepFacesApart() {
            merging = false;
        }
        void PinLastQuad() {
            if (!merging || vertices.size() < 4)
                return;
            const size_t quad = vertices.size() / 4 - 1;
            if (pinned.size() <= quad)
                pinned.resize(quad + 1, 0);
            pinned[quad] = 1;
        }
        // Coordinates past this belong to merged faces: atlas_pages.slang turns the tile of each block.
        static constexpr float kTurnedFrom = 48.0f;
        // The quarter turns apply only where the last face stays out of the merge.
        void TurnLastQuad(int turns);
        void SetBlock(uint16_t id, float x, float y, float z) {
            curBlock = id;
            curX = x;
            curY = y;
            curZ = z;
        }
        const std::vector<QuadInfo>& Quads() const {
            return quads;
        }

        void Begin();
        void End(bool retainBuffers = false);
        size_t RetainedBytes() const noexcept;
        void Reserve(size_t quads);

        void SetMaterial(float opacity, bool fullbright, const std::array<float, 3>& tint = {1, 1, 1}) {
            materialOpacity = opacity;
            materialTint = tint;
            materialFullbright = fullbright;
        }
        void SetLayer(RenderLayer value) {
            layer = value;
        }
        void EnterSection(int sy);
        void AppendSection(const Tessellator& from, int sy);
        void AddVisibility(int sy, uint16_t conn) {
            visibility.push_back({sy, conn});
        }
        const std::vector<SectionVis>& Visibility() const {
            return visibility;
        }
        void AddSpecial(int x, int y, int z, uint16_t id) {
            specials.push_back({x, y, z, id});
        }
        std::vector<SpecialBlock>& Specials() {
            return specials;
        }

        void AddQuad(const float v[4][3], const float c[4][3], const float uv[4][2], bool flip,
                     const float light[4][2], const float* ao = nullptr, float shade = 1.0f,
                     float alpha = 1.0f);
        void AddQuad(const float v[4][3], const float c[4][3], const float uv[4][2], bool flip, float block,
                     float sky);

        const std::vector<Vertex>& Vertices() const {
            return vertices;
        }

        // Both hold the corners of every quad in draw order, layer after layer, so
        // an upload only copies them. The worker that built the mesh fills them.
        std::vector<uint8_t> packVertices, orderedVertices;
        uint32_t orderedStride = 0;
        float boundsLo = 0.0f, boundsHi = 0.0f;
        bool boundsKnown = false;
        struct HalfLayout {
            bool known = false, uv = false, position = false;
        };
        HalfLayout PreparedHalfLayout() const noexcept {
            return halfLayout;
        }
        void ComputeBounds() {
            // Completed meshes are immutable until Begin(). Validate the exact
            // compact layouts while the worker is already walking these vertices.
            halfLayout = {};
            if (vertices.empty()) {
                boundsKnown = false;
                return;
            }
            atlasTiles = CollectAtlasTiles();
            float lo = vertices[0].y, hi = lo;
            bool uv = true, position = true;
            for (const Vertex& v : vertices) {
                lo = std::min(lo, v.y);
                hi = std::max(hi, v.y);
                if (uv) {
                    uv = mesh::ExactNormalHalf(v.u) && mesh::ExactNormalHalf(v.v);
                    if (position)
                        position = mesh::ExactNormalHalf(v.x) && mesh::ExactNormalHalf(v.y) &&
                                   mesh::ExactNormalHalf(v.z);
                }
            }
            if (!building)
                halfLayout = {true, uv, uv && position};
            boundsLo = lo;
            boundsHi = hi;
            boundsKnown = true;
        }
        // Every tile that a quad shows, once.
        std::vector<uint16_t> AtlasTiles() const {
            return boundsKnown ? atlasTiles : CollectAtlasTiles();
        }
        uint64_t packStamp = 0;
        const std::vector<uint32_t>& Indices(RenderLayer value) const {
            return indices[static_cast<size_t>(value)];
        }
        size_t QuadCount() const {
            size_t quads = 0;
            for (const auto& list : indices)
                quads += list.size() / 6;
            return quads;
        }
        const std::vector<MeshSection>& Sections() const {
            return sections;
        }
        bool Empty() const {
            for (const auto& list : indices)
                if (!list.empty())
                    return false;
            return true;
        }

    private:
        std::vector<uint16_t> CollectAtlasTiles() const {
            std::vector<uint16_t> tiles;
            std::bitset<65536> seen;
            for (const Vertex& v : vertices) {
                const auto tile = static_cast<uint16_t>(v.light >> 16);
                if (!seen[tile]) {
                    seen.set(tile);
                    tiles.push_back(tile);
                }
            }
            return tiles;
        }
        std::vector<uint16_t> atlasTiles;
        std::vector<Vertex> vertices;
        std::array<std::vector<uint32_t>, kRenderLayerCount> indices;
        std::vector<MeshSection> sections;
        std::vector<SectionVis> visibility;
        std::vector<SpecialBlock> specials;
        std::vector<QuadInfo> quads;
        std::array<std::array<std::vector<uint32_t>, kFaceGroups>, kSplitLayers> pending;
        void FlushFaces();
        void MergeGroup(std::vector<uint32_t>& group, int normalGroup, const float* level = nullptr);
        void MergeWaterSurface(size_t first);
        void TurnQuad(size_t quad, int turns);
        void Compact();
        std::vector<uint8_t> dead;
        std::vector<uint8_t> pinned;
        std::vector<uint8_t> turned;
        size_t mergedAway = 0;
        bool merging = false;
        static inline std::atomic<bool> mergeFaces{true};
        static inline std::atomic<bool> mergeWater{true};
        struct QuadEdges {
            float e0[3], e1[3];
            float d0u, d0v, d1u, d1v;
        };
        struct QuadFrame {
            float nx, ny, nz, tangent;
        };
        static QuadFrame FrameOf(const QuadEdges& edges);
        QuadEdges lastEdges{};
        QuadFrame lastFrame{};
        bool lastFrameKnown = false;
        uint16_t curBlock = 0;
        float curX = 0, curY = 0, curZ = 0;
        static inline std::atomic<bool> capture{false};
        float materialOpacity = 1.0f;
        std::array<float, 3> materialTint{1, 1, 1};
        bool materialFullbright = false;
        RenderLayer layer = RenderLayer::Solid;
        bool building = false;
        bool backSealed = false;
        HalfLayout halfLayout;
    };
}
