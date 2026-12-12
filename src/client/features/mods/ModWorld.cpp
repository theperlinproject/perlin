#include "client/features/mods/ModViews.hpp"
#include "client/systems/config/AntiAliasing.hpp"
#include "client/features/mods/ModsInternal.hpp"
#include "client/systems/renderer/chunk/BlockColours.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include <filesystem>
#include <thread>
#include "client/features/mods/ModHost.hpp"
#if PERLIN_API_REVISION >= 8
#include <perlin/peer_api.hpp>
#endif

#include "client/systems/i18n/Lang.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/player/BlockDestroy.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/model/BlockEntities.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/player/Interaction.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "util/JsonValue.hpp"
#include "client/systems/text/McFont.hpp"
#include "network/Transport.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>
#include "util/Platform.hpp"

namespace perlin {
    using abi::Status;
    namespace {
        constexpr uint8_t kMapWaterFlag = 2, kMapLavaFlag = 4, kMapLeavesFlag = 8, kMapSnowFlag = 16,
                          kMapRockFlag = 32;

        class NameCache {
        public:
            const std::string& Get(uint16_t id) {
                const auto it = names.find(id);
                if (it != names.end())
                    return it->second;
                return names.emplace(id, BlockPalette::Instance().Name(id)).first->second;
            }

        private:
            std::unordered_map<uint16_t, std::string> names;
        };

        std::string StateText(const BlockPalette::StateValue& v) {
            switch (v.kind) {
            case BlockPalette::StateValue::Bool:
                return v.i ? "true" : "false";
            case BlockPalette::StateValue::Int:
                return std::to_string(v.i);
            default:
                return v.s;
            }
        }

        bool MatchName(const std::string& have, const std::string& want, bool exact) {
            if (want.empty())
                return false;
            if (exact)
                return have == want || have == "minecraft:" + want;
            return have.contains(want);
        }

        bool Finite(double v) {
            return std::isfinite(v) && std::fabs(v) < 1.0e7;
        }

    }
    void ModHost::RegisterBlockOps() {
        auto* blockPalette = &BlockPalette::Instance();
#if PERLIN_API_REVISION >= 9
        scope.Handle<abi::Op::ClientRegionSnapshot>(
            [this, blockPalette](mods::CallContext&, const abi::ServerRegionSpec& r)
                -> std::expected<abi::WorldVolumeSnapshot, abi::Status> {
                using S = abi::Status;
                if (!modLevel)
                    return std::unexpected(S::Unavailable);
                if (int(r.dimension) != (modLive ? modLive->World().DimensionId() : 0))
                    return std::unexpected(S::Unavailable);
                const auto cells = modLevel->SnapshotRegion(r.x, r.y, r.z, r.width, r.height, r.depth);
                if (cells.empty())
                    return std::unexpected(S::BadArguments);
                abi::WorldVolumeSnapshot out;
                out.region = r;
                std::map<uint16_t, uint16_t> indices;
                auto& palette = *blockPalette;
                auto index = [&](uint16_t id) {
                    auto [it, added] = indices.try_emplace(id, uint16_t(out.palette.size()));
                    if (added) {
                        abi::BlockInfo info;
                        info.loaded = true;
                        info.name = palette.Name(id);
                        info.runtimeId = uint32_t(palette.RuntimeId(id));
                        for (const auto& [k, v] : palette.States(id))
                            info.states.emplace_back(k, StateText(v));
                        out.palette.push_back(std::move(info));
                    }
                    return it->second;
                };
                for (const auto& c : cells) {
                    out.primary.push_back(c.loaded ? index(c.primary) : uint16_t(65535));
                    out.secondary.push_back(c.loaded ? index(c.secondary) : uint16_t(65535));
                    out.biomes.push_back(c.biome);
                }
                return out;
            });
#endif
        using abi::Op;
        using mods::CallContext;

        scope.Register(Op::WorldState, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::WorldState s;
            s.rain = deps.rainLevel;
            s.thunder = deps.thunderLevel;
            if (modLive) {
                s.dimension = static_cast<abi::Dimension>(modLive->World().DimensionId());
                const auto world = modLive->World().Settings();
                s.difficulty = static_cast<abi::Difficulty>(world.difficulty);
                s.worldGameMode = static_cast<abi::GameMode>(world.worldGameMode);
                s.commandsEnabled = world.commandsEnabled;
                for (const auto& rule : world.rules)
                    s.rules.emplace_back(rule.first, rule.second);
                int64_t day = 0;
                int tod = 0;
                if (modLive->World().GetTime(day, tod)) {
                    s.day = day;
                    s.timeOfDay = tod;
                }
                double ticks = 0;
                if (modLive->World().GetTicks(ticks))
                    s.totalTicks = ticks;
                int spawn[3];
                if (modLive->World().HasSpawn()) {
                    modLive->World().GetSpawn(spawn);
                    s.haveSpawn = true;
                    s.spawnX = spawn[0];
                    s.spawnY = spawn[1];
                    s.spawnZ = spawn[2];
                }
            }
            w.write(s);
            return Status::Ok;
        });

        scope.Register(Op::Block, [this, blockPalette](CallContext&, abi::Reader& r, abi::Writer& w) {
            const int32_t x = r.get<int32_t>(), y = r.get<int32_t>(), z = r.get<int32_t>();
            if (!r.Ok())
                return Status::BadArguments;
            if (!modLevel)
                return Status::Unavailable;
            abi::BlockInfo info;
            bool loaded = false;
            const uint16_t id = modLevel->GetBlock(x, y, z, loaded);
            info.loaded = loaded;
            if (loaded) {
                BlockPalette& palette = *blockPalette;
                info.runtimeId = static_cast<uint32_t>(palette.RuntimeId(id));
                info.name = palette.Name(id);
                for (const auto& s : palette.States(id))
                    info.states.emplace_back(s.first, StateText(s.second));
                info.biome = modLevel->GetBiome(x, y, z);
                info.liquid = modLevel->GetLiquid(x, y, z);
            }
            w.write(info);
            return Status::Ok;
        });

        scope.Register(Op::BlockProps, [](CallContext&, abi::Reader& r, abi::Writer& w) {
            std::string name = r.str();
            if (!r.Ok() || name.empty() || name.size() > 128)
                return Status::BadArguments;
            if (!name.contains(':'))
                name = "minecraft:" + name;
            abi::BlockProps out;
            const destroy::BlockInfo info = destroy::Lookup(name);
            out.known = info.known;
            out.hardness = info.hardness;
            out.tool = static_cast<abi::Tool>(std::clamp(info.tool, 0, 6));
            out.harvestLevel = info.harvestLevel;
            out.needsSupportBelow = destroy::NeedsSupportBelow(name);
            out.breaksWholeStack = destroy::BreaksWholeStack(name);
            out.displayName = ui::UiAssets::Instance().ItemName(name);
            out.properties = BlockPalette::Instance().BlockProperties(name);
            w.write(out);
            return Status::Ok;
        });

        scope.Register(Op::BlockEntityData, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const int32_t x = r.get<int32_t>(), y = r.get<int32_t>(), z = r.get<int32_t>();
            if (!r.Ok())
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            abi::BlockEntityInfo out;
            BlockEntity be;
            if (modLive->BlockEntities().Get(x, y, z, be)) {
                out.present = true;
                out.id = be.id;
                out.color = be.color;
                out.waxed = be.waxed;
                out.rotation = be.rotation;
                out.frontText = be.front.text;
                out.backText = be.back.text;
                out.frontGlow = be.front.glow;
                out.backGlow = be.back.glow;
                out.base = be.base;
                out.bannerType = be.bannerType;
                for (const auto& [code, colour] : be.patterns)
                    out.patterns.emplace_back(code, colour);
                out.nbt = be.nbt;
            }
            w.write(out);
            return Status::Ok;
        });

        scope.Register(Op::DisplayName, [](CallContext&, abi::Reader& r, abi::Writer& w) {
            const auto kind = static_cast<abi::NameKind>(r.get<uint8_t>());
            const std::string id = r.str();
            const int32_t aux = r.get<int32_t>();
            if (!r.Ok() || id.empty() || id.size() > 128)
                return Status::BadArguments;
            std::string text;
            if (kind == abi::NameKind::Entity) {
                std::string shortName = id;
                if (const size_t colon = shortName.find(':'); colon != std::string::npos)
                    shortName = shortName.substr(colon + 1);
                if (!i18n::Lang::Get().Find("entity." + shortName + ".name", text) &&
                    !i18n::Lang::Get().Find("entity." + id + ".name", text))
                    text = id;
            } else {
                text = ui::UiAssets::Instance().ItemName(id, aux);
            }
            w.raw(text.data(), text.size());
            return Status::Ok;
        });

        scope.Register(Op::BreakProgress, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            const LocalBreakState state = deps.localBreak();
            abi::BreakState out;
            out.active = state.active;
            out.x = state.x;
            out.y = state.y;
            out.z = state.z;
            out.progress = state.progress;
            w.write(out);
            return Status::Ok;
        });

        scope.SetImageLoader(
            [](const std::string& path, int& width, int& height, std::vector<uint8_t>& rgba) {
                Texture t;
                if (!ui::UiAssets::Instance().Image(path, t) || t.width <= 0 || t.height <= 0)
                    return false;
                width = t.width;
                height = t.height;
                rgba.assign(t.pixels.begin(), t.pixels.end());
                return true;
            });
    }

    void ModHost::RegisterTerrainOps() {
        using abi::Op;
        using mods::CallContext;

        scope.Register(Op::MapChunk, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const int32_t cx = r.get<int32_t>(), cz = r.get<int32_t>(), caveY = r.get<int32_t>();
            if (!r.Ok())
                return Status::BadArguments;
            if (!modLevel || !deps.levelRenderer)
                return Status::Unavailable;
            static BlockColours colours;
            static const void* atlasSeen = nullptr;
            static size_t atlasSize = 0;
            static std::vector<uint8_t> traits;
            enum : uint8_t { known = 1, water = 2, lava = 4, snow = 8, leaves = 16, cube = 32, tree = 64 };
            const BlockLibrary& blocks = deps.levelRenderer->Blocks();
            const BiomeTints& tints = deps.levelRenderer->Tints();
            struct MapEntry {
                uint64_t version = 0;
                const void* level = nullptr;
                uint64_t epoch = 0;
                std::vector<uint8_t> bytes;
            };
            static std::unordered_map<uint64_t, MapEntry> mapCache;
            static uint64_t colourEpoch = 0;
            if (blocks.AtlasPixels().data() != atlasSeen || blocks.AtlasPixels().size() != atlasSize) {
                atlasSeen = blocks.AtlasPixels().data();
                atlasSize = blocks.AtlasPixels().size();
                colours.Invalidate();
                traits.clear();
                colourEpoch++;
                mapCache.clear();
            }
            const auto traitsOf = [&](uint16_t id) -> uint8_t {
                if (id >= traits.size())
                    traits.resize(static_cast<size_t>(id) + 1, 0);
                uint8_t& t = traits[id];
                if (!(t & known)) {
                    const std::string& name = BlockPalette::Instance().Name(id);
                    t = known;
                    if (name.contains("water"))
                        t |= water;
                    if (name.contains("lava"))
                        t |= lava;
                    if (name.contains("snow_layer"))
                        t |= snow;
                    if (name.contains("leaves"))
                        t |= leaves;
                    if (name.contains("leaves") || name.ends_with("_log") || name.ends_with("_wood") ||
                        name.ends_with("_stem") || name.ends_with("_hyphae") ||
                        name.contains("mushroom_block") || name.contains("mushroom_stem") ||
                        name.contains("bamboo") || name.contains("vine") || name.contains("azalea") ||
                        name.contains("mangrove_roots") || name.contains("wart_block") ||
                        name.contains("shroomlight") || name.contains("bee_nest") || name.contains("cocoa"))
                        t |= tree;
                    if (id != 0 && blocks.Look(id).shape == BlockAppearance::Shape::Cube)
                        t |= cube;
                }
                return t;
            };
            std::unique_lock<std::mutex> lock(modLevel->mutex, std::defer_lock);
            for (int attempt = 0; attempt < 64 && !lock.try_lock(); attempt++)
                std::this_thread::yield();
            if (!lock.owns_lock())
                return Status::Unavailable;
            const auto it = modLevel->chunks.find({cx, cz});
            int lo = 0, hi = 0;
            if (it == modLevel->chunks.end() || !it->second.YRange(lo, hi)) {
                w.boolean(false).put<uint64_t>(0);
                return Status::Ok;
            }
            const Chunk& chunk = it->second;
            const uint64_t cacheKey =
                (static_cast<uint64_t>(static_cast<uint32_t>(cx)) * 0x9E3779B97F4A7C15ull) ^
                (static_cast<uint64_t>(static_cast<uint32_t>(cz)) << 20) ^
                static_cast<uint64_t>(static_cast<uint32_t>(caveY)) * 0xC2B2AE3D27D4EB4Full;
            if (const auto hit = mapCache.find(cacheKey);
                hit != mapCache.end() && hit->second.version == chunk.version &&
                hit->second.level == modLevel && hit->second.epoch == colourEpoch) {
                w.raw(hit->second.bytes.data(), hit->second.bytes.size());
                return Status::Ok;
            }
            const size_t replyStart = w.data.size();
            w.boolean(true).put<uint64_t>(chunk.version * 31 +
                                          static_cast<uint64_t>(caveY == INT32_MIN ? 0 : caveY + 1000));
            const auto rgb = [](const BlockColours::Rgb& c) {
                return static_cast<uint32_t>(c.r) << 16 | static_cast<uint32_t>(c.g) << 8 | c.b;
            };
            for (int z = 0; z < 16; z++)
                for (int x = 0; x < 16; x++) {
                    int16_t top = static_cast<int16_t>(lo - 1);
                    for (int ty = hi; ty >= lo; ty--) {
                        const uint16_t id = chunk.Get(x, ty, z);
                        if (id == 0)
                            continue;
                        const uint8_t t = traitsOf(id);
                        if ((t & cube) && !(t & tree) && !(t & water)) {
                            top = static_cast<int16_t>(ty);
                            break;
                        }
                    }
                    int y = hi;
                    int bottom = lo;
                    bool rock = false;
                    if (caveY != INT32_MIN) {
                        y = std::min(hi, caveY);
                        int ceiling = 0;
                        while (y >= lo && chunk.Get(x, y, z) != 0 && chunk.GetLiquid(x, y, z) == 0 &&
                               ceiling < 4) {
                            y--;
                            ceiling++;
                        }
                        rock = ceiling >= 4;
                        bottom = std::max(lo, y - 64);
                    }
                    int waterTop = Chunk::MIN_Y - 1;
                    uint16_t waterId = 0, floorId = 0;
                    int floorY = lo - 1;
                    uint8_t flags = 1;
                    if (rock) {
                        w.put<uint32_t>(0x1A1A1Eu)
                            .put<int16_t>(static_cast<int16_t>(caveY))
                            .put<int16_t>(top);
                        w.put<uint8_t>(0).put<uint8_t>(static_cast<uint8_t>(1 | kMapRockFlag));
                        continue;
                    }
                    for (; y >= bottom; y--) {
                        const uint16_t id = chunk.Get(x, y, z);
                        const uint16_t liquid = chunk.GetLiquid(x, y, z);
                        if (id == 0 && liquid == 0)
                            continue;
                        const bool isWater = liquid != 0 || (traitsOf(id) & water);
                        if (isWater) {
                            if (waterTop < Chunk::MIN_Y) {
                                waterTop = y;
                                waterId = liquid ? liquid : id;
                            }
                            if (!liquid || id == 0)
                                continue;
                        }
                        if (id == 0)
                            continue;
                        const uint8_t t = traitsOf(id);
                        if (t & lava)
                            flags |= kMapLavaFlag;
                        if (t & snow)
                            flags |= kMapSnowFlag;
                        else if (!(t & cube) && !(t & lava))
                            continue;
                        if (t & leaves)
                            flags |= kMapLeavesFlag;
                        floorY = y;
                        floorId = id;
                        break;
                    }
                    const int biome = chunk.GetBiome(x, std::max(floorY, Chunk::MIN_Y), z);
                    uint32_t colour = 0;
                    int16_t height = static_cast<int16_t>(floorY + 1);
                    uint8_t depth = 0;
                    if (waterTop >= Chunk::MIN_Y) {
                        flags |= kMapWaterFlag;
                        const BlockColours::Rgb wc = colours.ColourOf(waterId, biome, true, blocks, tints);
                        const BlockColours::Rgb fc =
                            floorId ? colours.ColourOf(floorId, biome, true, blocks, tints) : wc;
                        const int d = floorId ? std::max(1, waterTop - floorY) : 32;
                        depth = static_cast<uint8_t>(std::min(d, 255));
                        const float a = std::min(0.92f, 0.55f + d * 0.05f);
                        const BlockColours::Rgb mix{static_cast<uint8_t>(wc.r * a + fc.r * (1 - a)),
                                                    static_cast<uint8_t>(wc.g * a + fc.g * (1 - a)),
                                                    static_cast<uint8_t>(wc.b * a + fc.b * (1 - a))};
                        colour = rgb(mix);
                        height = static_cast<int16_t>(waterTop + 1);
                    } else if (floorId) {
                        colour = rgb(colours.ColourOf(floorId, biome, true, blocks, tints));
                    } else {
                        flags = 0;
                    }
                    w.put<uint32_t>(colour)
                        .put<int16_t>(height)
                        .put<int16_t>(top)
                        .put<uint8_t>(depth)
                        .put<uint8_t>(flags);
                }
            if (mapCache.size() > 2500)
                mapCache.clear();
            MapEntry& entry = mapCache[cacheKey];
            entry.version = chunk.version;
            entry.level = modLevel;
            entry.epoch = colourEpoch;
            entry.bytes.assign(w.data.begin() + static_cast<std::ptrdiff_t>(replyStart), w.data.end());
            return Status::Ok;
        });

        scope.Register(Op::ChunkLoaded, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const int32_t cx = r.get<int32_t>(), cz = r.get<int32_t>();
            if (!r.Ok())
                return Status::BadArguments;
            if (!modLevel)
                return Status::Unavailable;
            w.boolean(modLevel->HasChunk(cx, cz));
            return Status::Ok;
        });

        scope.Register(Op::Region, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            int32_t a[6];
            for (int32_t& v : a)
                v = r.get<int32_t>();
            if (!r.Ok())
                return Status::BadArguments;
            if (!modLevel)
                return Status::Unavailable;
            abi::Region region;
            region.x0 = std::min(a[0], a[3]);
            region.y0 = std::min(a[1], a[4]);
            region.z0 = std::min(a[2], a[5]);
            region.sx = std::abs(a[3] - a[0]) + 1;
            region.sy = std::abs(a[4] - a[1]) + 1;
            region.sz = std::abs(a[5] - a[2]) + 1;
            if (static_cast<int64_t>(region.sx) * region.sy * region.sz > 262144)
                return Status::BadArguments;
            NameCache names;
            std::unordered_map<std::string, uint16_t> index;
            region.palette.emplace_back();
            index[std::string()] = 0;
            region.cells.reserve(static_cast<size_t>(region.sx) * static_cast<size_t>(region.sy) *
                                 static_cast<size_t>(region.sz));
            for (int y = 0; y < region.sy; y++)
                for (int z = 0; z < region.sz; z++)
                    for (int x = 0; x < region.sx; x++) {
                        bool loaded = false;
                        const uint16_t id =
                            modLevel->GetBlock(region.x0 + x, region.y0 + y, region.z0 + z, loaded);
                        const std::string& name = loaded ? names.Get(id) : region.palette[0];
                        auto it = index.find(name);
                        if (it == index.end()) {
                            if (region.palette.size() >= 65535)
                                return Status::Failed;
                            it = index.emplace(name, static_cast<uint16_t>(region.palette.size())).first;
                            region.palette.push_back(name);
                        }
                        region.cells.push_back(it->second);
                    }
            w.write(region);
            return Status::Ok;
        });

        scope.Register(Op::Raycast, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            double v[6];
            for (double& d : v)
                d = r.get<double>();
            const double maxDistance = r.get<double>();
            const bool liquids = r.boolean();
            if (!r.Ok() || !Finite(v[0]) || !Finite(v[1]) || !Finite(v[2]) || !Finite(v[3]) ||
                !Finite(v[4]) || !Finite(v[5]) || !Finite(maxDistance))
                return Status::BadArguments;
            if (!modLevel || !deps.levelRenderer)
                return Status::Unavailable;
            glm::dvec3 dir(v[3], v[4], v[5]);
            if (glm::length(dir) < 1.0e-9)
                return Status::BadArguments;
            dir = glm::normalize(dir);
            const glm::dvec3 origin(v[0], v[1], v[2]);
            const double reach = std::clamp(maxDistance, 0.0, 256.0);
            const AimHit hit = Raycast(
                *modLevel, &deps.levelRenderer->Blocks(), {},
                [](const entity::Entity&) {
                    return glm::vec2(0.6f, 1.8f);
                },
                origin, dir, reach);
            abi::RayHit out;
            double blockDistance = reach;
            if (hit.kind == AimHit::Kind::Block) {
                out.hit = true;
                out.x = hit.bx;
                out.y = hit.by;
                out.z = hit.bz;
                out.face = static_cast<abi::Face>(hit.face);
                out.hx = hit.point.x;
                out.hy = hit.point.y;
                out.hz = hit.point.z;
                out.distance = hit.distance;
                bool loaded = false;
                out.block = BlockPalette::Instance().Name(modLevel->GetBlock(hit.bx, hit.by, hit.bz, loaded));
                blockDistance = hit.distance;
            }
            if (liquids) {
                glm::ivec3 previous(static_cast<int>(std::floor(origin.x)),
                                    static_cast<int>(std::floor(origin.y)),
                                    static_cast<int>(std::floor(origin.z)));
                for (double t = 0.0; t < blockDistance; t += 0.05) {
                    const glm::dvec3 p = origin + dir * t;
                    const glm::ivec3 cell(static_cast<int>(std::floor(p.x)),
                                          static_cast<int>(std::floor(p.y)),
                                          static_cast<int>(std::floor(p.z)));
                    if (modLevel->GetLiquid(cell.x, cell.y, cell.z) != 0) {
                        out = abi::RayHit{};
                        out.hit = true;
                        out.x = cell.x;
                        out.y = cell.y;
                        out.z = cell.z;
                        const glm::ivec3 d = previous - cell;
                        out.face = d.y < 0   ? abi::Face::Down
                                   : d.y > 0 ? abi::Face::Up
                                   : d.z < 0 ? abi::Face::North
                                   : d.z > 0 ? abi::Face::South
                                   : d.x < 0 ? abi::Face::West
                                             : abi::Face::East;
                        out.hx = p.x;
                        out.hy = p.y;
                        out.hz = p.z;
                        out.distance = t;
                        out.block = "liquid";
                        break;
                    }
                    previous = cell;
                }
            }
            w.write(out);
            return Status::Ok;
        });

        scope.Register(Op::Aim, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::AimState a;
            if (modLevel && deps.levelRenderer) {
                const std::vector<entity::Entity> entities =
                    modLive ? modLive->Entities().Snapshot() : deps.previewEntities.Snapshot();
                const bool creative = deps.hudState.mode == ui::GameMode::Creative;
                const AimHit hit = Raycast(
                    *modLevel, &deps.levelRenderer->Blocks(), entities,
                    [&](const entity::Entity& e) {
                        const auto hb = deps.entityRenderer.HitBox(e);
                        return glm::vec2(hb.first, hb.second);
                    },
                    {deps.camera.x, deps.camera.y, deps.camera.z}, glm::dvec3(deps.camera.Direction()), 5.7,
                    creative ? 7.0 : 3.0);
                a.distance = hit.distance;
                if (hit.kind == AimHit::Kind::Block) {
                    a.kind = abi::AimKind::Block;
                    a.block.hit = true;
                    a.block.x = hit.bx;
                    a.block.y = hit.by;
                    a.block.z = hit.bz;
                    a.block.face = static_cast<abi::Face>(hit.face);
                    a.block.hx = hit.point.x;
                    a.block.hy = hit.point.y;
                    a.block.hz = hit.point.z;
                    a.block.distance = hit.distance;
                    bool loaded = false;
                    a.block.block =
                        BlockPalette::Instance().Name(modLevel->GetBlock(hit.bx, hit.by, hit.bz, loaded));
                } else if (hit.kind == AimHit::Kind::Entity) {
                    a.kind = abi::AimKind::Entity;
                    a.entity = hit.entity;
                    for (const entity::Entity& e : entities)
                        if (e.runtimeId == hit.entity)
                            a.entityType = e.type;
                }
            }
            w.write(a);
            return Status::Ok;
        });
    }

    void ModHost::RegisterEntityOps() {
        using abi::Op;
        using mods::CallContext;

        scope.Register(Op::FindBlocks, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const int32_t cx = r.get<int32_t>(), cy = r.get<int32_t>(), cz = r.get<int32_t>();
            const int32_t radius = std::clamp(r.get<int32_t>(), 1, 32);
            const int32_t limit = std::clamp(r.get<int32_t>(), 1, 4096);
            const bool exact = r.boolean();
            const std::string name = r.str();
            if (!r.Ok() || name.empty())
                return Status::BadArguments;
            if (!modLevel)
                return Status::Unavailable;
            NameCache names;
            std::unordered_map<uint16_t, bool> matches;
            std::vector<abi::FoundBlock> found;
            for (int y = cy - radius; y <= cy + radius; y++)
                for (int z = cz - radius; z <= cz + radius; z++)
                    for (int x = cx - radius; x <= cx + radius; x++) {
                        bool loaded = false;
                        const uint16_t id = modLevel->GetBlock(x, y, z, loaded);
                        if (!loaded)
                            continue;
                        auto it = matches.find(id);
                        if (it == matches.end())
                            it = matches.emplace(id, MatchName(names.Get(id), name, exact)).first;
                        if (it->second) {
                            abi::FoundBlock b;
                            b.x = x;
                            b.y = y;
                            b.z = z;
                            b.name = names.Get(id);
                            found.push_back(std::move(b));
                        }
                    }
            const auto dist = [&](const abi::FoundBlock& b) {
                const double dx = b.x - cx, dy = b.y - cy, dz = b.z - cz;
                return dx * dx + dy * dy + dz * dz;
            };
            std::ranges::sort(found, [&](const abi::FoundBlock& a, const abi::FoundBlock& b) {
                return dist(a) < dist(b);
            });
            if (found.size() > static_cast<size_t>(limit))
                found.resize(static_cast<size_t>(limit));
            w.put<uint32_t>(static_cast<uint32_t>(found.size()));
            for (const auto& b : found)
                w.write(b);
            return Status::Ok;
        });

        scope.Register(Op::BlockNames, [](CallContext&, abi::Reader&, abi::Writer& w) {
            const std::vector<std::string> list = BlockPalette::Instance().AllNames();
            w.put<uint32_t>(static_cast<uint32_t>(list.size()));
            for (const auto& n : list)
                w.str(n);
            return Status::Ok;
        });

        scope.Register(Op::Entities, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const double radius = r.get<double>();
            const std::string type = r.str();
            const bool playersOnly = r.boolean();
            const bool includeItems = r.boolean();
            if (!r.Ok())
                return Status::BadArguments;
            const std::vector<entity::Entity> list =
                modLive ? modLive->Entities().Snapshot() : deps.previewEntities.Snapshot();
            const physics::State& st = deps.player.State();
            const double rx = modLive ? st.x : deps.camera.x, ry = modLive ? st.y : deps.camera.y - 1.62,
                         rz = modLive ? st.z : deps.camera.z;
            std::vector<const entity::Entity*> picked;
            for (const entity::Entity& e : list) {
                if (e.isSelf)
                    continue;
                if (playersOnly && !e.isPlayer)
                    continue;
                if (!includeItems && e.isItem)
                    continue;
                if (!type.empty() && !e.type.contains(type))
                    continue;
                if (radius > 0) {
                    const double dx = e.pos.x - rx, dy = e.pos.y - ry, dz = e.pos.z - rz;
                    if (dx * dx + dy * dy + dz * dz > radius * radius)
                        continue;
                }
                picked.push_back(&e);
                if (picked.size() >= 2048)
                    break;
            }
            w.put<uint32_t>(static_cast<uint32_t>(picked.size()));
            for (const entity::Entity* e : picked)
                w.write(mods::EntityDetails(*e));
            return Status::Ok;
        });

        scope.Register(Op::EntityById, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const uint64_t id = r.get<uint64_t>();
            if (!r.Ok())
                return Status::BadArguments;
            entity::Entity e;
            const bool ok = modLive ? modLive->Entities().Find(id, e) : deps.previewEntities.Find(id, e);
            if (!ok)
                return Status::NotFound;
            w.write(mods::EntityDetails(e));
            return Status::Ok;
        });

        scope.Register(Op::PlayerList, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            const auto list = modLive->ServerUi().PlayerList();
            w.put<uint32_t>(static_cast<uint32_t>(list.size()));
            for (const auto& p : list) {
                abi::PlayerEntry e;
                e.uuid = p.uuid;
                e.name = p.name;
                e.uid = p.uid;
                e.permission = static_cast<abi::PermissionLevel>(p.perm);
                w.write(e);
            }
            return Status::Ok;
        });
    }

}
