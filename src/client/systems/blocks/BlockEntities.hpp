#pragma once
#include "util/JsonValue.hpp"
#include "world/level/chunk/ChunkSection.hpp"
#include "world/movement/ShulkerLid.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace perlin {
    struct SignFace {
        std::string text;
        uint32_t color = 0xFF000000u;
        bool glow = false;
    };

    struct BlockEntity {
        std::string id;
        std::string customName;
        int color = -1;
        SignFace front, back;
        bool waxed = false;
        float rotation = 0.0f;
        int base = -1, bannerType = 0;
        std::vector<std::pair<std::string, int>> patterns;
        bool paired = false;
        int pairX = 0, pairZ = 0;
        std::string nbt;
        std::vector<uint8_t> bytes; // the same in network NBT, when it is kept
        std::string headTexture;
        int skullType = -1;
        int facing = -1;
        std::array<int, 2> beaconEffects{}; // what was paid for, 0 for none
        // A block that a piston is moving: what it is, and where the piston stands.
        struct Moving {
            std::string name;
            std::vector<std::pair<std::string, std::string>> states;
            std::array<int, 3> piston{};
            bool pushed = false; // away from the piston, not back to it
        };
        std::optional<Moving> moving;
        // The items that a decorated pot shows on its west, south, north and east side before it is turned.
        std::array<std::string, 4> sherds;
    };

    inline constexpr std::string_view kShulkerBoxSuffix = "_shulker_box";
    inline bool IsShulkerBox(std::string_view name) {
        return name.ends_with(kShulkerBoxSuffix);
    }

    class BlockEntityStore {
    public:
        // The bytes that the server wrote are only kept for plugins.
        static std::atomic<bool>& KeepBytes() {
            static std::atomic<bool> keep{false};
            return keep;
        }
        void Set(int x, int y, int z, const json::Value& nbt, std::span<const uint8_t> bytes = {});
        bool Get(int x, int y, int z, BlockEntity& out) const;
        bool ReadChangedNbt(int x, int y, int z, std::string& snapshot) const;
        void Remove(int x, int y, int z);
        void RemoveChunk(int cx, int cz);
        void Clear();
        void TakeFrom(BlockEntityStore& other);
        size_t Size() const;
        void SetLidOpen(int x, int y, int z, bool open);
        // The blocks whose lid is not closed, and where their data says that they face.
        struct LidPlace {
            std::array<int, 3> cell;
            int facing = -1;
        };
        std::vector<LidPlace> OpenLids() const;
        // Moves one lid by one tick. A closed one is forgotten.
        physics::Lid TickLid(const std::array<int, 3>& cell, float step);
        void ForgetLid(const std::array<int, 3>& cell);
        float LidProgress(int x, int y, int z, float partialTick) const;
        // How far the arm of a piston is out, from 0 to 1. Nothing when the server did not say.
        std::optional<float> PistonArm(int x, int y, int z, float partialTick) const;
        void TickPistons();

    private:
        static std::array<int, 3> Cell(uint64_t key) {
            return {static_cast<int32_t>(static_cast<uint32_t>(key >> 38) << 6) >> 6,
                    static_cast<int>(key & 0xFFFu) - 2048,
                    static_cast<int32_t>(static_cast<uint32_t>(key >> 12) << 6) >> 6};
        }
        static uint64_t Key(int x, int y, int z) {
            return (static_cast<uint64_t>(static_cast<uint32_t>(x) & 0x3FFFFFFu) << 38) |
                   (static_cast<uint64_t>(static_cast<uint32_t>(z) & 0x3FFFFFFu) << 12) |
                   (static_cast<uint64_t>(y + 2048) & 0xFFFu);
        }
        static ChunkPos ChunkOf(uint64_t key) {
            const auto [x, y, z] = Cell(key);
            return {x >> 4, z >> 4};
        }
        const BlockEntity* Find(uint64_t key) const;

        mutable std::mutex mutex;
        std::unordered_map<ChunkPos, std::unordered_map<uint64_t, BlockEntity>, ChunkPosHash> chunks;
        std::unordered_map<uint64_t, physics::Lid> lids;
        // The arm moves like a lid that opens in two ticks.
        std::unordered_map<uint64_t, physics::Lid> pistons;
    };
}
