#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "network/java/JavaChunks.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "network/java/JavaPlayState.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace perlin {
    using java_session_detail::SaneColumn;

    uint16_t GameSession::JavaBlock(uint16_t value) {
        if (value == 0)
            return 0;
        if (value >= javaPlay.blocks.size())
            return JavaBlock(16);
        if (javaPlay.blocksKnown[value])
            return javaPlay.blocks[value];
        auto& palette = blockPalette;
        const auto name = IsJava1122() ? java::v1122::BlockName(value) : java::LegacyBlock(value);
        int32_t hash = palette.FindHashMatching(name, IsJava1122() ? java::v1122::BlockProperties(value)
                                                                   : java::LegacyProperties(value));
        if (!hash && (value >> 4) == 30)
            hash = palette.FindHash("minecraft:cobweb", "", "");
        if (!hash && (value >> 4) == 165)
            hash = palette.FindHash("minecraft:slime_block", "", "");
        if (!hash && name == "minecraft:grass_block")
            hash = palette.FindHash("minecraft:grass", "", "");
        if (!hash && name == "minecraft:short_grass")
            hash = palette.FindHash("minecraft:tallgrass", "", "");
        if (!hash && name != "minecraft:air")
            hash = palette.FindHash("minecraft:stone", "", "");
        uint16_t local = name == "minecraft:air" ? 0 : palette.Intern(hash);
        javaPlay.blocks[value] = local;
        javaPlay.blocksKnown[value] = true;
        return local;
    }
    void GameSession::RefreshJavaAppearance(int x, int y, int z, JavaBlockSnapshotReader& reader) {
        const auto raw = reader.Get(x, y, z);
        if (!raw || !java::ContextualBlock(*raw))
            return;
        const auto key = java::LegacyAppearanceKey(*raw, [&](int dx, int dy, int dz) {
            return reader.Get(x + dx, y + dy, z + dz).value_or(0);
        });
        auto found = javaPlay.appearanceCache.find(key);
        uint16_t mapped;
        if (found != javaPlay.appearanceCache.end())
            mapped = found->second;
        else {
            const auto appearance = java::LegacyAppearance(key);
            auto& palette = blockPalette;
            auto hash = palette.FindHashMatching(appearance.first, appearance.second);
            mapped = hash ? palette.Intern(hash) : JavaBlock(*raw);
            if (javaPlay.appearanceCache.size() < 16384)
                javaPlay.appearanceCache.emplace(key, mapped);
        }
        netLevel.SetJavaAppearance(x, y, z, mapped);
    }
    void GameSession::RefreshJavaColumnBorder(int cx, int cz) {
        JavaBlockSnapshotReader reader(netLevel);
        // Also refresh already-loaded columns when an adjacent column arrives or unloads.
        for (const auto& side : std::array<std::array<int, 4>, 4>{
                 {{-1, 0, 15, -1}, {1, 0, 0, -1}, {0, -1, -1, 15}, {0, 1, -1, 0}}}) {
            const int nx = cx + side[0], nz = cz + side[1];
            auto states = netLevel.JavaStatesSnapshot(nx, nz);
            if (!states)
                continue;
            for (int sy = 0; sy < 16; ++sy)
                if (const auto& section = states->sections[sy]) {
                    for (int ly = 0; ly < 16; ++ly)
                        for (int i = 0; i < 16; ++i) {
                            const int lx = side[2] < 0 ? i : side[2], lz = side[3] < 0 ? i : side[3];
                            if (java::ContextualBlock((*section)[(ly * 16 + lz) * 16 + lx]))
                                RefreshJavaAppearance(nx * 16 + lx, sy * 16 + ly, nz * 16 + lz, reader);
                        }
                }
        }
    }
    void GameSession::PredictJavaBreak(int x, int y, int z) {
        PredictJavaPlace(x, y, z, 0);
    }

    void GameSession::PredictJavaPlace(int x, int y, int z, uint16_t state) {
        if (!javaPlay.modern) {
            SetJavaWorldBlock(x, y, z, state);
            return;
        }

        const uint16_t wireState = state == 0 ? 0 : UINT16_MAX;
        PredictJava1201(x, y, z, {JavaBlock(state), state, wireState});
    }

    bool GameSession::PredictJavaBlockState(int x, int y, int z, uint16_t wireState) {
        if (!javaPlay.modern || java::v763::BlockName(wireState).empty())
            return false;

        const auto [local, raw] = Java1201Block(wireState);
        return PredictJava1201(x, y, z, {local, raw, wireState});
    }

    bool GameSession::PredictJava1201(int x, int y, int z, java::v763::VerifiedBlock block) {
        const auto states = netLevel.JavaStatesSnapshot(x >> 4, z >> 4);
        const auto dimension = JavaDimension();
        const int section = (y >> 4) - dimension.bottom;
        if (!states || !javaPlay.sequence || section < 0 || section >= dimension.sections)
            return false;

        const java::v763::VerifiedBlock original{netLevel.GetBlock(x, y, z), states->Get(x, y, z),
                                                 states->WireState(x, y, z)};
        javaPlay.predictions.Predict({x, y, z}, javaPlay.sequence, original, javaPlay.position);
        netLevel.SetJavaBlock(x, y, z, block.local, block.raw, block.wireState);
        return true;
    }

    void GameSession::SetJavaWorldBlock(int x, int y, int z, uint16_t state) {
        const int bottom = javaPlay.modern ? javaPlay.dimension.bottom * 16 : 0;
        const int top = javaPlay.modern ? bottom + javaPlay.dimension.sections * 16 : 256;
        if (y < bottom || y >= top)
            return;

        auto previous = netLevel.GetJavaBlock(x, y, z);
        if (previous && (*previous >> 4) != (state >> 4))
            blockEntities.Remove(x, y, z);
        netLevel.SetJavaBlock(x, y, z, JavaBlock(state), state);

        if (javaPlay.modern)
            return;

        JavaBlockSnapshotReader reader(netLevel);
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx)
                RefreshJavaAppearance(x + dx, y, z + dz, reader);
        RefreshJavaAppearance(x, y - 1, z, reader);
        RefreshJavaAppearance(x, y + 1, z, reader);
    }
    bool GameSession::JavaColumn1122(java::Reader& in) {
        auto column = java::v1122::ReadColumn(in, javaPlay.skyLight);
        if (!column || !SaneColumn(column->x, column->z))
            return false;
        // Validate NBT before replacing the previous world column.
        struct Tile {
            int x, y, z;
            json::Value nbt;
        };
        std::vector<Tile> tiles;
        for (const auto& bytes : column->blockEntities) {
            java::Reader tag{bytes};
            json::Value nbt;
            if (!java::ReadJavaNbt(tag, nbt) || tag.Remaining() || !nbt.IsObject())
                return false;
            const auto coord = [&](const char* name) -> std::optional<int> {
                const auto* value = nbt.Find(name);
                if (!value || !value->IsNumber() || !std::isfinite(value->number) ||
                    value->number < INT32_MIN || value->number > INT32_MAX ||
                    std::trunc(value->number) != value->number)
                    return std::nullopt;
                return static_cast<int>(value->number);
            };
            auto x = coord("x"), y = coord("y"), z = coord("z");
            if (!x || !y || !z || *y < 0 || *y >= 256 || *x < column->x * 16 || *x >= column->x * 16 + 16 ||
                *z < column->z * 16 || *z >= column->z * 16 + 16)
                continue;
            tiles.push_back({*x, *y, *z, std::move(nbt)});
        }
        java::Reader empty{};
        if (!JavaColumn(empty, column->x, column->z, column->mask, javaPlay.skyLight, column->full, &*column))
            return false;
        if (column->full)
            blockEntities.RemoveChunk(column->x, column->z);
        for (const auto& tile : tiles)
            blockEntities.Set(tile.x, tile.y, tile.z, tile.nbt);
        return true;
    }
    bool GameSession::JavaColumn(java::Reader& in, int x, int z, uint16_t mask, bool sky, bool full,
                                 const java::v1122::Column* modern) {
        if (!SaneColumn(x, z) || (!modern && in.Remaining() < java::ColumnBytes(mask, sky, full)))
            return false;
        netLevel.EnsureChunk(x, z, true);
        JavaChunkLight lighting;
        lighting.sky = sky;
        JavaChunkStates states;
        std::vector<std::array<int, 3>> contextual;
        const auto section = [&](int y, const auto& cells) {
            if (std::ranges::any_of(cells, [](auto state) {
                    return state != 0;
                }))
                states.sections[y] = std::make_shared<const JavaChunkStates::Section>(cells);
            std::array<uint16_t, 4096> mapped{};
            java::ReorderSection(cells, mapped, [&](uint16_t state) {
                return JavaBlock(state);
            });
            netLevel.SetSubChunk(x, z, y, mapped.data());
            for (int i = 0; i < 4096; ++i)
                if (java::ContextualBlock(cells[i]))
                    contextual.push_back({x * 16 + (i & 15), y * 16 + (i >> 8), z * 16 + ((i >> 4) & 15)});
        };
        const auto biomes = [&](auto b) {
            auto biome = java::ExpandBiomes(b);
            for (int y = 0; y < 16; y++)
                netLevel.SetBiomeSubChunk(x, z, y, biome.data());
        };
        const auto lights = [&](int y, const auto& light) {
            lighting.sections[y] = std::make_shared<const std::array<uint8_t, 4096>>(light);
        };
        bool ok = true;
        if (modern) {
            for (const auto& entry : modern->sections) {
                section(entry.y, entry.states);
                lights(entry.y, entry.lighting);
            }
            if (full)
                biomes(std::span<const uint8_t>(modern->biomes));
        } else {
            ok = java::DecodeColumn(in, mask, sky, full, section, biomes, lights);
        }
        if (ok) {
            if (full && mask != 0xffff) {
                std::array<uint16_t, 4096> air{};
                for (int y = 0; y < 16; y++)
                    if (!(mask & (1u << y)))
                        netLevel.SetSubChunk(x, z, y, air.data());
            }
            netLevel.SetJavaStates(x, z, std::move(states), mask, full);
            JavaBlockSnapshotReader reader(netLevel);
            for (const auto& c : contextual)
                RefreshJavaAppearance(c[0], c[1], c[2], reader);
            // Partial sections can change a door or tall plant crossing a section boundary.
            if (!full)
                for (int sy = 0; sy < 16; ++sy)
                    if (mask & (1u << sy)) {
                        const bool below = sy > 0 && !(mask & (1u << (sy - 1)));
                        const bool above = sy < 15 && !(mask & (1u << (sy + 1)));
                        if (!below && !above)
                            continue;
                        for (int lz = 0; lz < 16; ++lz)
                            for (int lx = 0; lx < 16; ++lx) {
                                if (below)
                                    RefreshJavaAppearance(x * 16 + lx, sy * 16 - 1, z * 16 + lz, reader);
                                if (above)
                                    RefreshJavaAppearance(x * 16 + lx, sy * 16 + 16, z * 16 + lz, reader);
                            }
                    }
            RefreshJavaColumnBorder(x, z);
            netLevel.SetJavaLighting(x, z, std::move(lighting), full);
            netLevel.MarkComplete(x, z);
            ++loadProgress.chunksReceived;
        }
        return ok;
    }
}
