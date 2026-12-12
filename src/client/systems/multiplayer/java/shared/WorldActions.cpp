#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "network/java/JavaChunks.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "network/java/JavaPlayState.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "network/java/JavaLegacyText.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include "client/systems/multiplayer/java/shared/JavaSkins.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <chrono>
#include <deque>
#include <future>

namespace perlin {
    java::WorldActions::WorldActions(GameSession& owner) : game(owner) {}

    using java_session_detail::SaneColumn;

    uint16_t java::WorldActions::ResolveBlock(uint16_t value) {
        auto& play = game.javaPlay;

        if (value == 0)
            return 0;
        if (value >= play.blocks.size())
            return ResolveBlock(16);
        if (play.blocksKnown[value])
            return play.blocks[value];
        auto& palette = game.blockPalette;
        const auto name = game.IsJava1122() ? java::v1122::BlockName(value) : java::LegacyBlock(value);
        int32_t hash = palette.FindHashMatching(name, game.IsJava1122() ? java::v1122::BlockProperties(value)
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
        play.blocks[value] = local;
        play.blocksKnown[value] = true;
        return local;
    }

    void java::WorldActions::RefreshAppearance(int x, int y, int z, JavaBlockSnapshotReader& reader) {
        auto& play = game.javaPlay;

        const auto raw = reader.Get(x, y, z);
        if (!raw || !java::ContextualBlock(*raw))
            return;
        const auto key = java::LegacyAppearanceKey(*raw, [&](int dx, int dy, int dz) {
            return reader.Get(x + dx, y + dy, z + dz).value_or(0);
        });
        auto found = play.appearanceCache.find(key);
        uint16_t mapped;
        if (found != play.appearanceCache.end())
            mapped = found->second;
        else {
            const auto appearance = java::LegacyAppearance(key);
            auto& palette = game.blockPalette;
            auto hash = palette.FindHashMatching(appearance.first, appearance.second);
            mapped = hash ? palette.Intern(hash) : ResolveBlock(*raw);
            if (play.appearanceCache.size() < 16384)
                play.appearanceCache.emplace(key, mapped);
        }
        game.netLevel.SetJavaAppearance(x, y, z, mapped);
    }

    void java::WorldActions::RefreshColumnBorder(int cx, int cz) {
        JavaBlockSnapshotReader reader(game.netLevel);
        // Also refresh already-loaded columns when an adjacent column arrives or unloads.
        for (const auto& side : std::array<std::array<int, 4>, 4>{
                 {{-1, 0, 15, -1}, {1, 0, 0, -1}, {0, -1, -1, 15}, {0, 1, -1, 0}}}) {
            const int nx = cx + side[0], nz = cz + side[1];
            auto states = game.netLevel.JavaStatesSnapshot(nx, nz);
            if (!states)
                continue;
            for (int sy = 0; sy < 16; ++sy)
                if (const auto& section = states->sections[sy]) {
                    for (int ly = 0; ly < 16; ++ly)
                        for (int i = 0; i < 16; ++i) {
                            const int lx = side[2] < 0 ? i : side[2], lz = side[3] < 0 ? i : side[3];
                            if (java::ContextualBlock((*section)[(ly * 16 + lz) * 16 + lx]))
                                RefreshAppearance(nx * 16 + lx, sy * 16 + ly, nz * 16 + lz, reader);
                        }
                }
        }
    }

    void java::WorldActions::SetBlock(int x, int y, int z, uint16_t state) {
        const int bottom = game.javaPlay.modern ? game.javaPlay.dimension.bottom * 16 : 0;
        const int top = game.javaPlay.modern ? bottom + game.javaPlay.dimension.sections * 16 : 256;
        if (y < bottom || y >= top)
            return;

        auto previous = game.netLevel.GetJavaBlock(x, y, z);
        if (previous && (*previous >> 4) != (state >> 4))
            game.blockEntities.Remove(x, y, z);
        game.netLevel.SetJavaBlock(x, y, z, ResolveBlock(state), state);

        if (game.javaPlay.modern)
            return;

        JavaBlockSnapshotReader reader(game.netLevel);
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx)
                RefreshAppearance(x + dx, y, z + dz, reader);
        RefreshAppearance(x, y - 1, z, reader);
        RefreshAppearance(x, y + 1, z, reader);
    }

    bool java::WorldActions::ReadColumn1122(java::Reader& in) {
        auto column = java::v1122::ReadColumn(in, game.javaPlay.skyLight);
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
        if (!ReadColumn(empty, column->x, column->z, column->mask, game.javaPlay.skyLight, column->full,
                        &*column))
            return false;
        if (column->full)
            game.blockEntities.RemoveChunk(column->x, column->z);
        for (const auto& tile : tiles)
            game.blockEntities.Set(tile.x, tile.y, tile.z, tile.nbt);
        return true;
    }

    bool java::WorldActions::ReadColumn(java::Reader& in, int x, int z, uint16_t mask, bool sky, bool full,
                                        const java::v1122::Column* modern) {
        auto& level = game.netLevel;

        if (!SaneColumn(x, z) || (!modern && in.Remaining() < java::ColumnBytes(mask, sky, full)))
            return false;
        level.EnsureChunk(x, z, true);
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
                return ResolveBlock(state);
            });
            game.netLevel.SetSubChunk(x, z, y, mapped.data());
            for (int i = 0; i < 4096; ++i)
                if (java::ContextualBlock(cells[i]))
                    contextual.push_back({x * 16 + (i & 15), y * 16 + (i >> 8), z * 16 + ((i >> 4) & 15)});
        };
        const auto biomes = [&](auto b) {
            auto biome = java::ExpandBiomes(b);
            for (int y = 0; y < 16; y++)
                game.netLevel.SetBiomeSubChunk(x, z, y, biome.data());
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
                        level.SetSubChunk(x, z, y, air.data());
            }
            level.SetJavaStates(x, z, std::move(states), mask, full);
            JavaBlockSnapshotReader reader(game.netLevel);
            for (const auto& c : contextual)
                RefreshAppearance(c[0], c[1], c[2], reader);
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
                                    RefreshAppearance(x * 16 + lx, sy * 16 - 1, z * 16 + lz, reader);
                                if (above)
                                    RefreshAppearance(x * 16 + lx, sy * 16 + 16, z * 16 + lz, reader);
                            }
                    }
            RefreshColumnBorder(x, z);
            level.SetJavaLighting(x, z, std::move(lighting), full);
            level.MarkComplete(x, z);
            ++game.loadProgress.chunksReceived;
        }
        return ok;
    }

    java::BorderBounds java::WorldActions::Border() const {
        std::lock_guard lock(game.worldExtraMutex);
        return game.javaPlay.border.Bounds(java::WorldBorder::Clock::now());
    }

    std::map<std::string, int32_t> java::WorldActions::Statistics() const {
        std::lock_guard lock(game.worldExtraMutex);
        return game.javaPlay.statistics;
    }

    std::string java::WorldActions::ServerBrand() const {
        std::lock_guard lock(game.worldExtraMutex);
        return game.javaPlay.plugins.brand;
    }

    uint64_t java::WorldActions::CameraEntity() const {
        return game.javaPlay.cameraEntity.load();
    }

    std::pair<std::string, std::string> java::WorldActions::TabDecoration() const {
        auto& uiState = game.serverUi;

        std::lock_guard lock(uiState.tabMutex);
        return {uiState.javaTabHeader, uiState.javaTabFooter};
    }

    std::vector<perlin::session::TabPlayer> java::WorldActions::TabPlayers() const {
        auto players = game.serverUi.PlayerList();
        std::lock_guard lock(game.serverUi.mutex);
        auto key = [&](const perlin::session::TabPlayer& p) {
            auto* team = game.javaPlay.teams.Find(p.name);
            return std::tuple(p.javaGameMode == 3, team ? team->id : std::string{}, p.name);
        };
        std::ranges::stable_sort(players, [&](const auto& a, const auto& b) {
            return key(a) < key(b);
        });
        for (auto& p : players)
            if (!p.javaDisplayName)
                p.javaDisplayName = game.javaPlay.teams.Format(p.name);
        return players;
    }

    void java::WorldActions::SetSleeping(uint64_t eid, bool asleep) {
        auto& player = game.playerState;

        if (eid == game.motionState.runtimeId) {
            std::lock_guard lock(player.attrMutex);
            const auto flag = proto::FlagsMetadataFlags2::Sleeping;
            if (asleep)
                player.ownFlagWords[1] |= flag;
            else
                player.ownFlagWords[1] &= ~static_cast<uint64_t>(flag);
            player.ownFlagWordsKnown[1] = true;
        }
        game.entities.SetSleeping(eid, asleep, true);
    }

    void java::WorldActions::PredictBreak(int x, int y, int z) {
        PredictPlace(x, y, z, 0);
    }

    void java::WorldActions::PredictPlace(int x, int y, int z, uint16_t state) {
        if (!game.javaPlay.modern) {
            SetBlock(x, y, z, state);
            return;
        }

        const uint16_t wireState = state == 0 ? 0 : UINT16_MAX;
        Predict1201(x, y, z, {ResolveBlock(state), state, wireState});
    }

    std::optional<std::string> java::WorldActions::NameTag(const entity::Entity& e, bool pointed,
                                                           bool withinScoreRange, bool ridden) const {
        auto& uiState = game.serverUi;
        auto& play = game.javaPlay;

        if (e.spectator || e.isItem || e.dying || e.scale <= 0)
            return std::nullopt;
        if (!e.isPlayer) {
            // Render.canRenderName (not living): only always-shown custom names.
            // RenderArmorStand.canRenderName: getAlwaysRenderNameTag, invisible or not.
            // RenderLiving.canRenderName: visible, not ridden, and always shown or pointed at.
            if (e.nameTag.empty())
                return std::nullopt;
            const bool always = e.alwaysShowNameTag.value_or(false);
            static constexpr std::string_view kNotLiving[] = {"minecraft:minecart",
                                                              "minecraft:boat",
                                                              "minecraft:item_frame",
                                                              "minecraft:painting",
                                                              "minecraft:falling_block",
                                                              "minecraft:tnt",
                                                              "minecraft:xp_orb",
                                                              "minecraft:arrow",
                                                              "minecraft:ender_crystal",
                                                              "minecraft:leash_knot",
                                                              "minecraft:snowball",
                                                              "minecraft:egg",
                                                              "minecraft:fireball",
                                                              "minecraft:small_fireball",
                                                              "minecraft:ender_pearl",
                                                              "minecraft:wither_skull",
                                                              "minecraft:potion",
                                                              "minecraft:splash_potion",
                                                              "minecraft:xp_bottle",
                                                              "minecraft:fireworks_rocket",
                                                              "minecraft:eye_of_ender_signal",
                                                              "minecraft:fishing_hook"};
            const bool living = std::ranges::find(kNotLiving, e.type) == std::end(kNotLiving);
            if (e.type == "minecraft:armor_stand" || !living)
                return always ? std::optional<std::string>(java::LegacyDisplayText(e.nameTag)) : std::nullopt;
            if (e.HiddenByMetadata() || ridden || !(always || pointed))
                return std::nullopt;
            return java::LegacyDisplayText(e.nameTag);
        }
        if (e.name.empty())
            return std::nullopt;
        std::lock_guard lock(uiState.mutex);
        // RendererLivingEntity.canRenderName for another player: a team decides alone;
        // without a team the player must be visible and carry no passenger.
        const auto* team = play.teams.Find(e.name);
        if (team) {
            if (!play.teams.NameVisible(e.name, game.playerName, false))
                return std::nullopt;
        } else if (ridden || (e.HiddenByMetadata() && game.GameType() != 6))
            return std::nullopt;
        std::string label = play.teams.Format(e.name);
        if (withinScoreRange && !play.displayObjectives[2].empty()) {
            auto id = play.scoreIds.find(e.name);
            auto obj = uiState.objectives.find(play.displayObjectives[2]);
            if (id != play.scoreIds.end() && obj != uiState.objectives.end()) {
                auto score = uiState.scoreValues.find({obj->first, id->second});
                if (score != uiState.scoreValues.end())
                    label += "\n§r" + std::to_string(score->second.score) + " " + obj->second.display;
            }
        }
        return java::LegacyDisplayText(label);
    }

    void java::WorldActions::ApplyMetadata(uint64_t eid, const std::vector<java::Metadata>& metadata) {
        auto& motion = game.motionState;
        auto& player = game.playerState;
        auto& entities = game.entities;
        auto& play = game.javaPlay;

        entity::Entity e;
        const bool known = entities.Find(eid, e);
        uint64_t flags = known ? e.flags : 0;
        const bool modern = game.IsJava1122() || play.modern;
        const bool local = eid == motion.runtimeId;
        uint64_t baseMask = 63ull;
        if (modern)
            baseMask = (baseMask & ~uint64_t(entity::flag::UsingItem)) | entity::flag::Gliding;
        if (play.modern)
            baseMask |= entity::flag::Swimming;
        uint64_t touched = 0;
        if (local && modern) {
            std::lock_guard lock(player.attrMutex);
            flags = player.ownFlagWords[0];
        }
        bool changed = false;
        for (const auto& m : metadata) {
            if (play.modern && m.index == 11 && m.type == 1) {
                entities.SetVariant(eid, m.integer, std::nullopt, std::nullopt);
                continue;
            }

            if (play.modern && m.type == 8 && m.index == 5) {
                entities.SetProperty(eid, "java_no_gravity", m.integer ? 1.f : 0.f);
                continue;
            }

            if (play.modern && m.type == 8 && (m.index == 12 || m.index == 13)) {
                entities.SetProperty(eid, m.index == 12 ? "java_left_paddle" : "java_right_paddle",
                                     m.integer ? 1.f : 0.f);
                continue;
            }

            if (play.modern && m.type == 20 && m.index == 6 && e.isPlayer) {
                switch (m.integer) {
                case 1: // Fall flying
                case 3: // Swimming
                case 4: // Spin attack
                    entities.SetBoundingBox(eid, 0.6f, 0.6f);
                    break;
                case 2: // Sleeping
                case 7: // Dying
                    entities.SetBoundingBox(eid, 0.2f, 0.2f);
                    break;
                case 5: // Crouching
                    entities.SetBoundingBox(eid, 0.6f, 1.5f);
                    break;
                default:
                    entities.SetBoundingBox(eid, 0.6f, 1.8f);
                    break;
                }

                continue;
            }

            const bool rocket = play.modern
                                    ? m.index == 9 && m.type == 19
                                    : m.index == java::v1122::kRocketAttachmentMetadata && m.type == 1;
            if (modern && rocket) {
                std::lock_guard lock(game.worldExtraMutex);
                if (m.integer > 0 && uint64_t(m.integer) == motion.runtimeId)
                    play.attachedRockets.insert(eid);
                else
                    play.attachedRockets.erase(eid);
                continue;
            }
            if (modern && e.type == "minecraft:boat") {
                if (m.index == java::v1122::kBoatTypeMetadata && m.integer >= 0 && m.integer <= 5)
                    entities.SetVariant(eid, m.integer, std::nullopt, std::nullopt);
                if (m.index == java::v1122::kBoatLeftPaddleMetadata ||
                    m.index == java::v1122::kBoatRightPaddleMetadata)
                    entities.SetProperty(eid,
                                         m.index == java::v1122::kBoatLeftPaddleMetadata
                                             ? "java_left_paddle"
                                             : "java_right_paddle",
                                         m.integer ? 1.f : 0.f);
            }
            if (m.index == 0 && m.type == 0) {
                flags = (flags & ~baseMask) | (static_cast<uint8_t>(m.integer) & baseMask & 63ull);
                if (modern && (m.integer & 0x80))
                    flags |= entity::flag::Gliding;
                if (play.modern && (m.integer & 0x10))
                    flags |= entity::flag::Swimming;
                touched |= baseMask;
                changed = true;
                if (eid == motion.runtimeId)
                    play.sprintState = (m.integer & 8) ? 1 : 0;
            } // EntityPlayerSP.isSprinting reads this flag.
            const auto activeHand = play.modern ? 8 : java::v1122::kActiveHandMetadata;
            if (modern && m.index == activeHand && m.type == 0) {
                const bool active = (m.integer & 1) != 0;
                flags = active ? flags | entity::flag::UsingItem : flags & ~uint64_t(entity::flag::UsingItem);
                touched |= entity::flag::UsingItem;
                changed = true;
                if (local) {
                    const bool wasActive = player.serverUsingItem.exchange(active);
                    if (wasActive && !active)
                        player.serverStoppedUsingItem = true;
                } else {
                    entities.SetProperty(eid, "java_active_hand", (m.integer & 2) ? 1.f : 0.f);
                }
            }
            if (m.index == 1 && m.type == 1 && eid == motion.runtimeId) {
                std::lock_guard lock(game.statusMutex);
                player.vitals.air = std::max(0, m.integer);
            }
            if (m.index == 2 && m.type == 4 && (!e.isPlayer || !m.text.empty()))
                entities.SetNameTag(eid, m.text);
            if (m.index == 3 && m.type == 0)
                entities.SetAlwaysShowNameTag(eid, m.integer != 0);
            if ((m.index == 23 || m.index == 24) && m.type == 4 && e.type == "minecraft:minecart") {
                std::lock_guard lock(game.worldExtraMutex);
                auto& c = play.commandMinecarts[eid];
                (m.index == 23 ? c.first : c.second) = m.text;
            }
            // Protocol 47 armor stands have independent small and marker bits.
            // Marker stands are point-sized, including for label placement and targeting.
            if (m.index == 10 && m.type == 0 && e.type == "minecraft:armor_stand") {
                const bool marker = (m.integer & 0x10) != 0, smallStand = (m.integer & 1) != 0;
                entities.SetBoundingBox(eid,
                                        marker       ? 0.f
                                        : smallStand ? .25f
                                                     : .5f,
                                        marker       ? 0.f
                                        : smallStand ? .9875f
                                                     : 1.975f);
            }
            if (m.index == 10 && m.type == 0 && e.isPlayer)
                entities.SetJavaSkinParts(eid, static_cast<uint8_t>(m.integer));
            if (m.index == 6 && m.type == 3 && std::isfinite(m.real)) {
                if (eid == motion.runtimeId) {
                    std::lock_guard lock(game.statusMutex);
                    player.vitals.health = std::max(0.f, m.real);
                } else
                    entities.SetHealth(eid, m.real);
            }
            if (play.modern && m.index == 12 && m.type == 0 &&
                (e.type == "minecraft:zombified_piglin" || e.type == "minecraft:zombie_villager" ||
                 e.type == "minecraft:piglin" || e.type == "minecraft:drowned" ||
                 e.type == "minecraft:husk")) {
                flags = m.integer ? flags | entity::flag::Baby : flags & ~uint64_t(entity::flag::Baby);
                touched |= entity::flag::Baby;
                changed = true;
            }
            if (modern && m.index == java::v1122::kBabyMetadata && m.type == 0) {
                flags = m.integer ? flags | entity::flag::Baby : flags & ~uint64_t(entity::flag::Baby);
                touched |= entity::flag::Baby;
                changed = true;
            }
            if (m.index == 12 && m.type == 0 &&
                (e.type == "minecraft:zombie" || e.type == "minecraft:zombie_pigman" ||
                 e.type == "minecraft:pig" || e.type == "minecraft:sheep" || e.type == "minecraft:cow" ||
                 e.type == "minecraft:chicken" || e.type == "minecraft:villager" ||
                 e.type == "minecraft:horse" || e.type == "minecraft:rabbit" ||
                 e.type == "minecraft:mooshroom" || e.type == "minecraft:ocelot" ||
                 e.type == "minecraft:wolf")) {
                const bool baby = (e.type == "minecraft:zombie" || e.type == "minecraft:zombie_pigman")
                                      ? m.integer != 0
                                      : m.integer < 0;
                flags = baby ? (flags | entity::flag::Baby) : (flags & ~entity::flag::Baby);
                changed = true;
            }
            if (m.index == 16 && m.type == 0 && e.type == "minecraft:sheep") {
                entities.SetVariant(eid, std::nullopt, std::nullopt, m.integer & 15);
                flags = (m.integer & 16) ? (flags | entity::flag::Sheared) : (flags & ~entity::flag::Sheared);
                changed = true;
            }
            if (m.index == 16 && m.type == 0 &&
                (e.type == "minecraft:slime" || e.type == "minecraft:magma_cube"))
                entities.SetScale(eid, static_cast<float>(std::clamp(m.integer, 1, 127)));
            if (m.index == 10 && m.type == 5 && e.type == "minecraft:item" && m.item.id >= 0) {
                const auto name = play.modern ? game.javaInventory.DescribeItem(m.item).name
                                  : modern    ? java::v1122::ItemName(m.item.id, m.item.damage)
                                              : java::ItemName(m.item.id, m.item.damage);
                uint32_t block = 0;
                if (m.item.id <= (modern ? 255 : 197))
                    block = static_cast<uint32_t>(game.blockPalette.RuntimeId(
                        ResolveBlock(static_cast<uint16_t>((m.item.id << 4) | (m.item.damage & 15)))));
                entities.AddItem(eid, eid, e.pos, name, m.item.count, m.item.damage, block, false);
            }
            const bool frame =
                e.type == "minecraft:item_frame" || (play.modern && e.type == "minecraft:glow_item_frame");
            if (frame && m.type == 5 && m.index == 8) {
                const auto name = play.modern ? game.javaInventory.DescribeItem(m.item).name
                                  : modern    ? java::v1122::ItemName(m.item.id, m.item.damage)
                                              : java::ItemName(m.item.id, m.item.damage);
                entities.SetHeld(eid, name, m.item.damage);
            }
            if (frame && m.type == 0 && m.index == 9) {
                entities.SetProperty(eid, "item_frame_rotation", static_cast<float>(m.integer & 7));
            }
        }
        if (changed) {
            if (eid == motion.runtimeId) {
                std::lock_guard lock(player.attrMutex);
                const uint64_t mask = modern ? touched : 63ull;
                player.ownFlagWords[0] = (player.ownFlagWords[0] & ~mask) | (flags & mask);
                player.ownFlagWordsKnown[0] = true;
            } else
                entities.SetFlags(eid, flags);
        }
    }

    using java_session_detail::SkinCacheKey;

    // Called with tabMutex held. Skin results are published on the session thread, not an HTTP worker.
    void java::WorldActions::PublishSkin(const std::string& uuid,
                                         const std::shared_ptr<const entity::SkinData>& data) {
        if (!data)
            return;
        for (auto& p : game.serverUi.tabPlayers)
            if (p.uuid == uuid)
                p.skin = data;
        game.entities.SetSkin(uuid, data);
        if (uuid == game.connectionState.playerUuid && !game.javaPlay.localAppearance &&
            !data->skinRgba.empty()) {
            LoadedSkin loaded;
            loaded.skinWidth = data->skinWidth;
            loaded.skinHeight = data->skinHeight;
            loaded.skinRgba = data->skinRgba;
            loaded.capeWidth = data->capeWidth;
            loaded.capeHeight = data->capeHeight;
            loaded.capeRgba = data->capeRgba;
            loaded.slimArms = data->slim;
            loaded.skinId = data->skinId;
            loaded.capeId = data->capeRgba.empty() ? "" : std::to_string(data->serial);
            game.SetSkin(std::move(loaded));
        }
    }

    void java::WorldActions::QueueSkin(const std::string& uuid, const java::Textures& textures) {
        auto& play = game.javaPlay;

        if (uuid.empty())
            return;
        if (auto old = play.skinRequests.find(uuid);
            old != play.skinRequests.end() && old->second == textures) {
            if (auto cached = play.skinCache.find(SkinCacheKey(textures)); cached != play.skinCache.end())
                PublishSkin(uuid, cached->second);
            return;
        }
        if (play.skinRequests.size() >= 4096 && !play.skinRequests.contains(uuid))
            return;
        play.skinRequests[uuid] = textures;
        if (auto cached = play.skinCache.find(SkinCacheKey(textures)); cached != play.skinCache.end()) {
            PublishSkin(uuid, cached->second);
            return;
        }
        auto fallback = std::make_shared<entity::SkinData>();
        fallback->slim = java::DefaultSlim(uuid);
        fallback->skinId = fallback->slim ? "java:alex" : "java:steve";
        PublishSkin(uuid, fallback);
        if (textures.Empty()) {
            if (play.skinCache.size() < 256)
                play.skinCache.emplace(SkinCacheKey(textures), fallback);
            return;
        }
        std::erase_if(play.skinQueue, [&](const auto& req) {
            return req.uuid == uuid;
        });
        if (play.skinQueue.size() < 512) {
            if (uuid == game.connectionState.playerUuid)
                play.skinQueue.push_front({uuid, textures});
            else
                play.skinQueue.push_back({uuid, textures});
        }
    }

    void java::WorldActions::PumpSkins() {
        auto& play = game.javaPlay;

        for (auto it = play.skinJobs.begin(); it != play.skinJobs.end();) {
            if (it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            auto result = it->result.get();
            auto request = std::move(it->request);
            it = play.skinJobs.erase(it);
            if (!result)
                continue;
            std::lock_guard lock(game.serverUi.tabMutex);
            auto current = play.skinRequests.find(request.uuid);
            if (current == play.skinRequests.end() || current->second != request.textures)
                continue;
            if (play.skinCache.size() >= 256)
                play.skinCache.erase(play.skinCache.begin());
            play.skinCache[SkinCacheKey(request.textures)] = result;
            PublishSkin(request.uuid, result);
        }
        while (play.skinJobs.size() < 8 && !play.skinQueue.empty()) {
            auto request = std::move(play.skinQueue.front());
            play.skinQueue.pop_front();
            auto current = play.skinRequests.find(request.uuid);
            if (current == play.skinRequests.end() || current->second != request.textures)
                continue;
            if (auto cached = play.skinCache.find(SkinCacheKey(request.textures));
                cached != play.skinCache.end()) {
                std::lock_guard lock(game.serverUi.tabMutex);
                PublishSkin(request.uuid, cached->second);
                continue;
            }
            play.skinJobs.push_back({request, std::async(std::launch::async, [textures = request.textures] {
                                         return java::DownloadTextures(textures);
                                     })});
        }
    }

    bool java::WorldActions::PredictBlockState(int x, int y, int z, uint16_t wireState) {
        if (!game.javaPlay.modern || java::v763::BlockName(wireState).empty())
            return false;

        const auto [local, raw] = ResolveBlock1201(wireState);
        return Predict1201(x, y, z, {local, raw, wireState});
    }

    bool java::WorldActions::Predict1201(int x, int y, int z, java::v763::VerifiedBlock block) {
        const auto states = game.netLevel.JavaStatesSnapshot(x >> 4, z >> 4);
        const auto dimension = Dimension1201();
        const int section = (y >> 4) - dimension.bottom;
        if (!states || !game.javaPlay.sequence || section < 0 || section >= dimension.sections)
            return false;

        const java::v763::VerifiedBlock original{game.netLevel.GetBlock(x, y, z), states->Get(x, y, z),
                                                 states->WireState(x, y, z)};
        game.javaPlay.predictions.Predict({x, y, z}, game.javaPlay.sequence, original,
                                          game.javaPlay.position);
        game.netLevel.SetJavaBlock(x, y, z, block.local, block.raw, block.wireState);
        return true;
    }

    bool java::WorldActions::Allied(const std::string& member) const {
        std::lock_guard lock(game.serverUi.mutex);
        const auto* own = game.javaPlay.teams.Find(game.playerName);
        return own && game.javaPlay.teams.Find(member) == own;
    }
}
