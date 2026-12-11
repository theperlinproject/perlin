#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/session/JavaSessionInternal.hpp"
#include "world/level/block/BlockPalette.hpp"

namespace perlin {
    namespace {
        auto LegacyStates() {
            std::unordered_map<std::string, uint16_t> result;
            for (uint16_t i = 0; i < 198 * 16; i++)
                result.try_emplace(java::LegacyBlock(i), i);
            result["minecraft:cave_air"] = 0;
            result["minecraft:void_air"] = 0;
            result["minecraft:grass"] = 31 * 16 + 1;
            return result;
        }
    }

    std::pair<uint16_t, uint16_t> GameSession::Java1201Block(uint32_t state) {
        if (auto found = javaModernBlocks.find(state); found != javaModernBlocks.end())
            return found->second;

        static const auto legacy = LegacyStates();
        std::string name(java::v763::BlockName(state));
        auto it = legacy.find(name);
        const uint16_t base = it == legacy.end() ? 16 : it->second;
        const auto raw = java::v763::CollisionState(state, base);
        uint16_t local = 0;

        if (raw && (it != legacy.end() || name == "minecraft:snow")) {
            local = JavaBlock(raw);
        } else if (raw) {
            const auto hash = blockPalette.FindHashMatching(name, java::LegacyProperties(raw));
            local = hash ? blockPalette.Intern(hash) : JavaBlock(raw);
        }

        return javaModernBlocks.emplace(state, std::pair{local, raw}).first->second;
    }

    void GameSession::SetJavaBiomeName(uint8_t id, const std::string& name) {
        javaLocalBiomes.try_emplace(name, id);
    }

    bool GameSession::Java1201World(java::Reader& in, bool respawn) {
        uint32_t eid = 0;
        uint8_t mode = 0;
        if (!respawn) {
            eid = in.U32();
            bool hard = in.U8() != 0;
            mode = in.U8() | (hard ? 8 : 0);
            in.U8();
            auto levels = in.Var();
            if (levels > 4096)
                return false;
            for (uint32_t i = 0; i < levels; i++)
                in.String();

            javaDimensions.clear();
            java::v763::Biomes biomes;
            if (!java::v763::Registry(in, javaDimensions, biomes))
                return false;

            javaBiomeIds.clear();
            for (const auto& [id, name] : biomes) {
                if (javaBiomeIds.size() <= id)
                    javaBiomeIds.resize(size_t(id) + 1, Chunk::DEFAULT_BIOME);

                auto local = javaLocalBiomes.find(name);
                if (local != javaLocalBiomes.end())
                    javaBiomeIds[id] = local->second;
            }
        }
        auto type = in.String();
        auto key = in.String();
        auto entry = javaDimensions.find(type);
        if (entry == javaDimensions.end())
            return false;
        auto dim = entry->second;
        if (dim.bottom < -4 || dim.sections < 1 || dim.bottom + dim.sections > 20)
            return false;
        in.U64();
        if (respawn) {
            mode = in.U8();
            in.U8();
        } else {
            in.Var();
            grantedRadius = std::min(in.Var(), 32u);
            in.Var();
            in.U8();
            in.U8();
        }
        in.U8();
        bool flat = in.U8() != 0;
        if (respawn)
            in.U8();
        if (in.U8()) {
            in.String();
            in.U64();
        }
        in.Var();
        if (!in.ok || in.Remaining())
            return false;

        const int wire = type == "minecraft:the_nether" ? -1 : type == "minecraft:the_end" ? 1 : 0;
        if (respawn) {
            int difficulty;
            {
                std::lock_guard lock(worldMutex);
                difficulty = world.difficulty;
            }

            const bool changed = javaWorldKey != key || javaWireDimension != wire;
            if (!RespawnJavaWorld(mode, wire, difficulty, flat, changed))
                return false;
        } else if (!JoinJavaWorld(eid, mode, wire, 0, flat)) {
            return false;
        }

        javaPredictions = {};
        javaWorldKey = std::move(key);
        javaDimension = dim;
        javaSkyLight = dim.sky;
        javaLastGround = false;
        return true;
    }

    bool GameSession::Java1201Column(java::Reader& in, bool full) {
        int x = int32_t(full ? in.U32() : in.Var());
        int z = int32_t(full ? in.U32() : in.Var());
        if (!javaJoined || !java_session_detail::SaneColumn(x, z))
            return false;

        std::vector<java::v763::Section> sections;
        std::vector<java::v763::BlockEntityUpdate> updates;
        if (full && !java::v763::Sections(in, javaDimension.sections, sections, updates))
            return false;
        java::v763::Light update;
        if (!update.Read(in, javaDimension.sections))
            return false;

        if (full) {
            javaPredictions.Forget(x, z);
            netLevel.EnsureChunk(x, z, true);
            JavaChunkStates states;
            states.bottom = Chunk::MIN_Y / 16;

            for (int i = 0; i < javaDimension.sections; i++) {
                int y = javaDimension.bottom + i;
                auto& cells = sections[i].cells;
                std::array<uint16_t, 4096> mapped{};
                auto raw = std::make_shared<JavaChunkStates::Section>();
                for (int j = 0; j < 4096; j++) {
                    auto [local, legacy] = Java1201Block(cells[j]);
                    (*raw)[j] = legacy;
                    mapped[java::PerlinCell(j & 15, j >> 8, (j >> 4) & 15)] = local;
                }

                std::array<uint8_t, 4096> biomes;
                for (int j = 0; j < 4096; ++j) {
                    const int bx = (j >> 8) / 4;
                    const int bz = ((j >> 4) & 15) / 4;
                    const int by = (j & 15) / 4;
                    const auto id = sections[i].biomes[by * 16 + bz * 4 + bx];
                    biomes[j] = id < javaBiomeIds.size() ? javaBiomeIds[id] : Chunk::DEFAULT_BIOME;
                }

                states.sections[y - states.bottom] = std::move(raw);
                netLevel.SetBiomeSubChunk(x, z, y, biomes.data());
                netLevel.SetSubChunk(x, z, y, mapped.data());
            }
            netLevel.SetJavaStates(x, z, std::move(states), 0, true);
            blockEntities.RemoveChunk(x, z);
            for (const auto& update : updates)
                blockEntities.Set(x * 16 + update.x, update.y, z * 16 + update.z, update.data);

            netLevel.MarkComplete(x, z);
            ++chunksReceived;
        }
        auto light = full ? JavaChunkLight{} : netLevel.JavaLightSnapshot(x, z);
        light.bottom = Chunk::MIN_Y / 16;
        light.authoritative = true;
        light.sky = javaDimension.sky;

        // The light masks include one extra section below and above the dimension.
        const auto skyChanges = update.mask[0] | update.mask[2];
        const auto blockChanges = update.mask[1] | update.mask[3];

        for (int section = 0; section < javaDimension.sections; ++section) {
            const int maskIndex = section + 1;
            const auto bit = 1ull << maskIndex;
            if (((skyChanges | blockChanges) & bit) == 0)
                continue;

            const int sectionY = javaDimension.bottom + section;
            auto& current = light.sections[sectionY - light.bottom];
            auto cells = std::make_shared<std::array<uint8_t, 4096>>();
            if (current)
                *cells = *current;

            const auto sky = update.data[0][maskIndex];
            const auto block = update.data[1][maskIndex];

            for (size_t j = 0; j < cells->size(); ++j) {
                auto& cell = (*cells)[j];

                if (skyChanges & bit) {
                    const auto value = sky.empty() ? 0 : java::Nibble(sky, j);
                    cell = (cell & 0x0f) | (value << 4);
                }

                if (blockChanges & bit) {
                    const auto value = block.empty() ? 0 : java::Nibble(block, j);
                    cell = (cell & 0xf0) | value;
                }
            }

            current = std::move(cells);
        }

        netLevel.SetJavaLighting(x, z, std::move(light), true);
        return true;
    }
}
