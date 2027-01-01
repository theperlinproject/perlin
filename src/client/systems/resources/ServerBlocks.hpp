#pragma once
#include "client/systems/resources/BlockTransform.hpp"
#include "world/item/ItemDefinition.hpp"
#include "world/movement/BlockOffset.hpp"
#include <array>
#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace perlin {
    using CollisionBox = std::array<float, 6>;

    struct CollisionSet {
        bool defined = false;
        std::vector<CollisionBox> boxes;
    };

    struct CustomBlockCollision {
        CollisionSet base;
        std::vector<std::pair<std::string, CollisionSet>> permutations;
        CollisionSet selection;
        std::vector<std::pair<std::string, CollisionSet>> selectionPermutations;
        std::optional<BlockTransform> transform;
        std::vector<std::pair<std::string, BlockTransform>> transformPermutations;
        float friction = -1.0f;
        std::optional<physics::bds::BlockRandomOffset> randomOffset;
        std::vector<std::pair<std::string, physics::bds::BlockRandomOffset>> randomOffsetPermutations;
    };

    struct CustomBlockDef {
        std::string name;
        std::map<std::string, std::string> faceTexture;
        bool cutout = false;
        std::string json;
        std::string geometry;
        float miningHardness = 0.0f;

        bool operator==(const CustomBlockDef&) const = default;
    };

    struct CustomItemDef : items::ItemDefinition {
        std::string name;
        std::string icon;
        std::string blockIcon;
        std::string displayName;
        std::vector<std::string> tags;
        bool throwSwingsArm = false;
    };

    class ServerBlocks {
    public:
        static ServerBlocks& Instance();

        using Collisions = std::unordered_map<std::string, CustomBlockCollision>;
        // The blocks of the server. What was built stays when a server defines the same ones again.
        void Replace(std::vector<CustomBlockDef> defs, Collisions collisions);
        std::optional<float> MiningHardness(const std::string& name) const;

        void Want(const std::string& name, int chunkX, int chunkZ);
        static constexpr int kNoChunk = 0x7fffffff;
        std::vector<CustomBlockDef> Take();

        void Return(std::vector<CustomBlockDef> rest);
        void MarkBuilt(const std::string& name);

        std::vector<std::pair<int, int>> TakeWaitingChunks();
        bool Pending() const;
        // The names of the textures that the blocks of the server use, each one once.
        std::vector<std::string> TextureNames() const;
        bool HasWaiting() const;

        void Requeue();
        void Reset();

        void SetCollision(const std::string& name, CustomBlockCollision collision);
        bool Collision(const std::string& name, CustomBlockCollision& out) const;
        uint64_t CollisionRevision() const {
            return collisionRevision.load(std::memory_order_acquire);
        }

        void SetItem(CustomItemDef item);
        bool Item(const std::string& name, CustomItemDef& out) const;
        items::ItemDefinition ItemRules(const std::string& name) const;
        bool ItemHasTag(const std::string& name, const std::string& tag) const;
        void ClearItems();

    private:
        mutable std::mutex mutex;
        std::vector<CustomBlockDef> pending;
        std::vector<CustomBlockDef> all;
        std::unordered_map<std::string, size_t> index;
        std::unordered_set<std::string> wanted, built;
        std::unordered_set<int64_t> waitingSet;
        std::vector<std::pair<int, int>> waiting;
        Collisions collisions;
        std::atomic<uint64_t> collisionRevision{0};
        std::unordered_map<std::string, CustomItemDef> items;
    };
}
