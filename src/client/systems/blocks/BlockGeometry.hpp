#pragma once
#include "client/systems/blocks/BlockModels.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace perlin::json {
    class View;
}

namespace perlin {
    class ThreadPool;

    class BlockGeometry {
        friend struct MesherTestAccess;

    public:
        struct MaterialLighting {
            bool dimming = true;
            float aoExponent = -1.0f;
        };

        // The same image can have different animation sequences under different atlas names.
        struct MaterialTexture {
            std::string path, atlasTile;
        };
        using FetchFn = std::function<int(const MaterialTexture& texture, const std::string& root)>;

        void ScanPack(const std::string& packRoot, const std::string& blocksDir, const FetchFn& fetch);
        void AddCustom(const std::string& name, const std::string& definitionJson,
                       const std::vector<std::string>& packRoots, const std::string& textureRoot,
                       const FetchFn& fetch);

        void CutCustomSheets(const std::string& root, const FetchFn& fetch);
        void Clear();
        bool Empty() const {
            std::shared_lock lock(mutex);
            return blocks.empty();
        }
        bool Has(const std::string& name) const {
            std::shared_lock lock(mutex);
            return blocks.contains(name);
        }
        size_t Count() const {
            std::shared_lock lock(mutex);
            return blocks.size();
        }

        const ModelEntry* Find(uint16_t localId);
        static std::vector<ModelQuad> CarriedCube(const std::array<int, 6>& tiles);
        std::vector<ModelQuad> ItemQuads(const std::string& name, uint32_t runtimeId);

        class Models;
        // Reads every model of a pack. It needs no library, so a server's packs can be read ahead.
        static Models ReadModels(const std::string& packRoot, ThreadPool& pool);
        // The models that AddCustom takes for this pack instead of reading its files.
        void KeepModels(const std::string& packRoot, Models models);

    private:
        struct Cube {
            float origin[3] = {0, 0, 0}, size[3] = {0, 0, 0};
            float pivot[3] = {0, 0, 0}, rot[3] = {0, 0, 0};
            float inflate = 0;
            bool mirror = false, boxUv = false;
            float uvBox[2] = {0, 0};
            struct Face {
                bool has = false;
                float uv[2] = {0, 0}, size[2] = {0, 0};
                int rotation = 0;
                std::string mat;
            } faces[6];
            std::string mat;
        };
        struct Bone {
            std::string name, parent;
            float pivot[3] = {0, 0, 0}, rot[3] = {0, 0, 0};
            std::vector<Cube> cubes;

            struct Poly {
                float pos[4][3] = {};
                float uv[4][2] = {};
            };
            std::vector<Poly> polys;
            bool polyNormalized = true;
        };
        struct Geometry {
            float tw = 16, th = 16;
            std::vector<Bone> bones;
        };

    public:
        class Models {
            friend class BlockGeometry;
            std::vector<std::pair<std::string, Geometry>> list; // a later one replaces an earlier one
        };

    private:
        struct Components {
            bool hasGeometry = false;
            std::string geometry;
            bool hasMaterials = false;
            std::unordered_map<std::string, int> tiles;
            std::unordered_map<std::string, MaterialLighting> lighting;

            std::unordered_map<std::string, MaterialTexture> paths;
            std::unordered_map<std::string, int> cells;
            bool hasTransform = false;
            float rot[3] = {0, 0, 0}, trans[3] = {0, 0, 0}, scale[3] = {1, 1, 1};
        };
        struct Block {
            Components base;
            std::vector<std::pair<std::string, Components>> perms;
            bool cut = false; // every part of its sheets has a tile
            std::vector<uint16_t> baked;
        };

        static void ReadModelFile(const std::string& text,
                                  std::vector<std::pair<std::string, Geometry>>& out);
        void AddModels(Models models);
        // The states of a block that changes are baked again.
        void ForgetBaked(Block& block);
        // The corners of a face on the sheet, and its material. False when the cube has no such face.
        static bool FaceUv(const Cube& cube, int face, float (&uv)[4], std::string& mat);
        // False when a geometry or a tile is still missing.
        bool CutSheets(Block& block, const std::string& root, const FetchFn& fetch) const;
        static void ReadPolyMesh(json::View mesh, Bone& bone);
        std::vector<ModelQuad> Bake(const Geometry& g, const Components& c) const;
        const Geometry* ResolveGeometry(const std::string& identifier) const;

        std::unordered_map<std::string, Geometry> geometries;
        std::unordered_map<std::string, Models> keptModels;
        std::unordered_map<std::string, Block> blocks;

        mutable std::shared_mutex mutex;
        std::vector<std::string> loadedPacks;
        std::string terrainKey;
        std::unordered_map<std::string, std::string> customTerrain;
        std::unordered_map<uint16_t, const ModelEntry*> byId;
        std::unordered_set<uint16_t> withoutModel;
        std::deque<ModelEntry> storage;
    };

    bool EvaluateBlockCondition(const std::string& condition, uint16_t localId);
}
