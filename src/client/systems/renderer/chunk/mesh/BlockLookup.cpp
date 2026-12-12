#include "client/systems/renderer/chunk/mesh/BlockMesher.hpp"

namespace perlin::mesh_detail {
    bool IsWaterTex(const std::string& t) {
        return TexHas(t, "still_water") || TexHas(t, "water_flow") || TexHas(t, "flowing_water") ||
               TexHas(t, "water_still");
    }
    static bool IsLavaName(uint16_t id) {
        const std::string name = BlockPalette::Instance().Name(id);
        return name == "minecraft:lava" || name == "minecraft:flowing_lava";
    }

    const GeomInfo& GeomFor(uint16_t id) {
        struct Slot {
            GeomInfo info;
            bool ready = false;
        };
        constexpr size_t kPageBits = 8;
        constexpr size_t kPageSize = size_t(1) << kPageBits;
        static thread_local std::vector<std::unique_ptr<Slot[]>> pages(65536 >> kPageBits);

        std::unique_ptr<Slot[]>& page = pages[id >> kPageBits];
        if (!page)
            page = std::make_unique<Slot[]>(kPageSize);
        Slot& slot = page[id & (kPageSize - 1)];
        if (slot.ready)
            return slot.info;

        GeomInfo g;
        {
            auto& pal = BlockPalette::Instance();
            {
                const std::string nm = pal.Name(id);
                g.stoneStairs = nm == "minecraft:stone_stairs";
                g.fire = nm == "minecraft:fire" || nm == "minecraft:soul_fire";
                g.endPortal = nm == "minecraft:end_portal";
                if (g.fire && pal.HasState(id, "minecraft:connection_north")) {
                    g.fireConnKnown = true;
                    static const char* kConn[5] = {"minecraft:connection_north", "minecraft:connection_east",
                                                   "minecraft:connection_south", "minecraft:connection_west",
                                                   "minecraft:connection_up"};
                    for (int c = 0; c < 5; c++)
                        if (pal.StateInt(id, kConn[c], 0) != 0)
                            g.fireConn |= static_cast<uint8_t>(1u << c);
                }
                g.kelp = nm == "minecraft:kelp" || nm == "minecraft:kelp_plant";
                g.grassPlant = JavaGrassPlant(nm);
                g.grass = JavaGrassBlock(nm) || g.grassPlant;
                g.foliage = JavaFoliageKind(nm);
                static const char* kBurn[] = {
                    "planks",        "_log",        "_wood",          "leaves",
                    "wool",          "carpet",      "hay_block",      "bookshelf",
                    "tnt",           "vine",        "coal_block",     "dried_kelp_block",
                    "bamboo_block",  "scaffolding", "azalea",         "lectern",
                    "loom",          "composter",   "beehive",        "bee_nest",
                    "target",        "wooden_",     "fence",          "stripped_",
                    "bamboo_mosaic", "moss_",       "hanging_roots",  "glow_lichen",
                    "cherry",        "mangrove",    "crafting_table", "chiseled_bookshelf"};
                for (const char* k : kBurn)
                    if (nm.contains(k) && !nm.contains("nether") && !nm.contains("crimson") &&
                        !nm.contains("warped")) {
                        g.flammable = true;
                        break;
                    }
            }
            if (pal.HasState(id, "minecraft:vertical_half") && !pal.Name(id).contains("double")) {
                g.slab = true;
                g.slabTop = pal.StateString(id, "minecraft:vertical_half", "bottom") == "top";
            }
            if (pal.HasState(id, "upper_block_bit")) {
                g.dblPlant = true;
                g.upper = pal.StateInt(id, "upper_block_bit", 0) != 0;
            }
            if (pal.HasState(id, "height"))
                g.snowH = pal.StateInt(id, "height", -1);
            if (pal.HasState(id, "liquid_depth"))
                g.liquidDepth = pal.StateInt(id, "liquid_depth", 0);
            if (pal.HasState(id, "growth"))
                g.growth = pal.StateInt(id, "growth", -1);
            if (pal.HasState(id, "weirdo_direction")) {
                g.stair = true;
                g.stairDir = pal.StateInt(id, "weirdo_direction", 0) & 3;
                g.stairTop = pal.StateInt(id, "upside_down_bit", 0) != 0;
                std::string c = pal.StateString(id, "minecraft:corner", "none");
                g.stairCorner = (c == "inner_left")    ? 1
                                : (c == "inner_right") ? 2
                                : (c == "outer_left")  ? 3
                                : (c == "outer_right") ? 4
                                                       : 0;
            }
            if (pal.HasState(id, "minecraft:connection_north")) {
                g.fence = true;
                g.fenceArm[0] = pal.StateInt(id, "minecraft:connection_east", 0) != 0;
                g.fenceArm[1] = pal.StateInt(id, "minecraft:connection_west", 0) != 0;
                g.fenceArm[2] = pal.StateInt(id, "minecraft:connection_south", 0) != 0;
                g.fenceArm[3] = pal.StateInt(id, "minecraft:connection_north", 0) != 0;
            }
            if (pal.HasState(id, "wall_connection_type_east")) {
                g.wall = true;
                auto arm = [&](const char* k) {
                    std::string v = pal.StateString(id, k, "none");
                    return v == "tall" ? 2 : (v == "short" ? 1 : 0);
                };
                g.wallArm[0] = arm("wall_connection_type_east");
                g.wallArm[1] = arm("wall_connection_type_west");
                g.wallArm[2] = arm("wall_connection_type_south");
                g.wallArm[3] = arm("wall_connection_type_north");
                g.wallPost = pal.StateInt(id, "wall_post_bit", 0) != 0;
            }
            if (pal.HasState(id, "bite_counter"))
                g.cakeBites = pal.StateInt(id, "bite_counter", -1);
            if (pal.HasState(id, "vine_direction_bits"))
                g.vineBits = pal.StateInt(id, "vine_direction_bits", 0) & 15;
        }
        slot.info = g;
        slot.ready = true;
        return slot.info;
    }

    struct IdMemo {
        std::vector<const BlockAppearance*> app = std::vector<const BlockAppearance*>(65536, nullptr);
        std::vector<int8_t> solid = std::vector<int8_t>(65536, -1);
        std::vector<int8_t> water = std::vector<int8_t>(65536, -1);
        std::vector<int8_t> translucent = std::vector<int8_t>(65536, -1);
        std::vector<int8_t> ao = std::vector<int8_t>(65536, -1);
        std::vector<int8_t> leaves = std::vector<int8_t>(65536, -1);
        std::vector<const ModelEntry*> model = std::vector<const ModelEntry*>(65536, nullptr);
        std::vector<int8_t> modelKnown = std::vector<int8_t>(65536, 0);
        std::vector<int8_t> bambooKind = std::vector<int8_t>(65536, -1);
        std::vector<uint32_t> stamp = std::vector<uint32_t>(65536, 0);
        uint32_t epoch = 1;
        uint32_t seenGlobal = 0;
        uint64_t seenLibrary = 0;

        void Reset(uint32_t global, uint64_t library) {
            if (seenGlobal != global || seenLibrary != library) {
                seenGlobal = global;
                seenLibrary = library;
                if (++epoch == 0) {
                    std::ranges::fill(stamp, 0);
                    epoch = 1;
                }
            }
        }
        void Touch(uint16_t id) {
            if (stamp[id] == epoch)
                return;
            stamp[id] = epoch;
            app[id] = nullptr;
            solid[id] = -1;
            water[id] = -1;
            translucent[id] = -1;
            ao[id] = -1;
            leaves[id] = -1;
            modelKnown[id] = 0;
            bambooKind[id] = -1;
            model[id] = nullptr;
        }
    };
    std::atomic<uint32_t> gMemoGlobal{1};
    static IdMemo& Memo() {
        static thread_local IdMemo m;
        return m;
    }
    const BlockAppearance* LookupApp(BlockLibrary* library, uint16_t id) {
        IdMemo& m = Memo();
        m.Touch(id);
        const BlockAppearance*& slot = m.app[id];
        if (!slot)
            slot = &library->Look(id);
        return slot;
    }

    // Only consulted for position-offset models, cached with the existing mesher epoch.
    int BambooKind(uint16_t id) {
        auto& memo = Memo();
        memo.Touch(id);
        auto& kind = memo.bambooKind[id];
        if (kind < 0) {
            const auto& palette = BlockPalette::Instance();
            const auto name = palette.Name(id);
            if (name.empty())
                return 0;
            if (name == "minecraft:bamboo" || name == "bamboo") {
                const auto thickness =
                    palette.StateString(id, "bamboo_stalk_thickness",
                                        palette.StateString(id, "minecraft:bamboo_stalk_thickness", "thin"));
                kind = thickness == "thick" ? 2 : 1;
            } else if (name == "minecraft:bamboo_sapling" || name == "bamboo_sapling") {
                kind = 3;
            } else {
                kind = 0;
            }
        }
        return kind;
    }

    uint16_t ResolveDoor(uint16_t self, uint16_t other, bool selfUpper) {
        thread_local std::unordered_map<uint32_t, uint16_t> memo;
        const uint32_t key =
            (static_cast<uint32_t>(self) << 17) | (static_cast<uint32_t>(other) << 1) | (selfUpper ? 1u : 0u);
        if (const auto it = memo.find(key); it != memo.end())
            return it->second;
        BlockPalette& pal = BlockPalette::Instance();
        uint16_t result = self;
        const std::string name = pal.Name(self);
        if (pal.Name(other) == name) {
            const uint16_t lower = selfUpper ? other : self;
            const uint16_t upper = selfUpper ? self : other;
            auto states = pal.States(self);
            const auto lowerStates = pal.States(lower);
            const auto upperStates = pal.States(upper);
            const auto find = [](const std::vector<std::pair<std::string, BlockPalette::StateValue>>& v,
                                 const char* k) -> const BlockPalette::StateValue* {
                for (const auto& e : v)
                    if (e.first == k)
                        return &e.second;
                return nullptr;
            };
            for (auto& e : states) {
                const auto& src = e.first == "door_hinge_bit" ? upperStates : lowerStates;
                if (e.first == "door_hinge_bit" || e.first == "open_bit" ||
                    e.first == "minecraft:cardinal_direction")
                    if (const auto* v = find(src, e.first.c_str()))
                        e.second = *v;
            }
            std::ranges::sort(states, [](const auto& a, const auto& b) {
                return a.first < b.first;
            });
            result = pal.Intern(BlockPalette::HashState(name, states));
        }
        memo[key] = result;
        return result;
    }

    struct KindMemo {
        std::array<std::atomic<int8_t>, 65536> v;
        KindMemo() {
            for (auto& e : v)
                e.store(-1, std::memory_order_relaxed);
        }
    };

    int SpecialKind(uint16_t id) {
        static KindMemo memo;
        const int8_t known = memo.v[id].load(std::memory_order_relaxed);
        if (known >= 0)
            return known;
        int8_t m = -1;
        {
            const std::string name = BlockPalette::Instance().Name(id);
            if (name.empty())
                return 0;
            const std::string shortName = name.starts_with("minecraft:") ? name.substr(10) : name;
            const bool sign =
                shortName.size() > 5 && shortName.compare(shortName.size() - 5, 5, "_sign") == 0;
            const auto ends = [&](const char* suffix) {
                const size_t n = std::strlen(suffix);
                return shortName.size() > n && shortName.compare(shortName.size() - n, n, suffix) == 0;
            };
            const bool skull = ends("_skull") ||
                               (ends("_head") && shortName != "piston_head" && !shortName.contains("bed")) ||
                               shortName.contains("copper_golem_statue") || shortName == "conduit" ||
                               shortName == "standing_banner" || shortName == "wall_banner";
            const bool chest = shortName == "chest" || shortName == "trapped_chest" ||
                               shortName == "ender_chest" || ends("copper_chest");
            m = shortName == "bed"             ? 1
                : sign                         ? 2
                : skull                        ? 3
                : shortName == "bubble_column" ? 4
                : chest                        ? 5
                                               : 0;
        }
        memo.v[id].store(m, std::memory_order_relaxed);
        return m;
    }

    bool IsDoorId(uint16_t id) {
        static KindMemo memo;
        int8_t m = memo.v[id].load(std::memory_order_relaxed);
        if (m < 0) {
            BlockPalette& pal = BlockPalette::Instance();
            const std::string name = pal.Name(id);
            m = name.size() > 5 && name.compare(name.size() - 5, 5, "_door") == 0 &&
                        pal.BlockHasProperty(name, "door_hinge_bit")
                    ? 1
                    : 0;
            memo.v[id].store(m, std::memory_order_relaxed);
        }
        return m == 1;
    }

    const ModelEntry* ModelFor(BlockLibrary* library, uint16_t id) {
        if (!library)
            return nullptr;
        IdMemo& m = Memo();
        m.Touch(id);
        if (!m.modelKnown[id]) {
            m.modelKnown[id] = 1;
            const ModelEntry* geo = library->Geometry().Empty() ? nullptr : library->Geometry().Find(id);
            const auto& geometry = GeomFor(id);
            // The bundled model refers to the original single side texture. A layered
            // grass appearance must use the resolved base and overlay, including Better Grass.
            // Explicit server geometry remains authoritative.
            bool layeredGrass = false;
            if (!geo && geometry.grass && !geometry.grassPlant) {
                const auto* app = LookupApp(library, id);
                layeredGrass = app->shape == BlockAppearance::Shape::Cube && app->top && app->side &&
                               app->bottom && app->overlayTile && app->overlayFrac > 0;
            }
            if (!geo && !layeredGrass && !geometry.kelp && library->Models().Loaded()) {
                const BlockPalette& pal = BlockPalette::Instance();
                geo = library->Models().Find(pal.NetworkId(id));
                if (!geo)
                    if (const int32_t current = pal.CurrentHash(id); current != pal.NetworkId(id))
                        geo = library->Models().Find(current);
            }
            m.model[id] = geo;
        }
        return m.model[id];
    }

    int LiquidKind(BlockLibrary* library, uint16_t id) {
        IdMemo& m = Memo();
        m.Touch(id);
        int8_t& slot = m.water[id];
        if (slot < 0) {
            const BlockAppearance* a = library ? LookupApp(library, id) : nullptr;
            slot = a && (IsWaterTex(a->texTop) || IsWaterTex(a->texSide)) ? 1 : (a && IsLavaName(id) ? 2 : 0);
            if (!slot && BlockPalette::Instance().Name(id) == "minecraft:bubble_column")
                slot = 1;
        }
        return slot;
    }
    bool IsLiquidId(BlockLibrary* library, uint16_t id) {
        return LiquidKind(library, id) != 0;
    }

    bool IsTranslucentId(BlockLibrary* library, uint16_t id) {
        IdMemo& m = Memo();
        m.Touch(id);
        int8_t& slot = m.translucent[id];
        if (slot < 0) {
            slot = 0;
            if (library) {
                const BlockAppearance& a = *LookupApp(library, id);
                const int tiles[3] = {a.top, a.side, a.bottom};
                for (int tile : tiles)
                    if (tile && library->AlphaOf(tile).translucent)
                        slot = 1;
            }
        }
        return slot != 0;
    }

    static bool LightsByShape(uint16_t id) {
        std::string n = BlockPalette::Instance().Name(id);
        if (n.starts_with("minecraft:"))
            n.erase(0, 10);
        auto ends = [&](const char* s) {
            const size_t l = std::strlen(s);
            return n.size() >= l && n.compare(n.size() - l, l, s) == 0;
        };
        if (n.contains("double"))
            return false;
        return ends("_stairs") || ends("_slab") || n == "farmland" || n == "grass_path" || n == "dirt_path" ||
               n == "snow_layer";
    }

    bool IsLeafBlock(uint16_t id) {
        if (id == 0)
            return false;
        IdMemo& m = Memo();
        m.Touch(id);
        if (m.leaves[id] < 0)
            m.leaves[id] = BlockPalette::Instance().Name(id).contains("leaves") ? 1 : 0;
        return m.leaves[id] == 1;
    }
    float AoShadeUncached(const BlockCache& cache, BlockLibrary* library, int x, int y, int z) {
        const uint16_t id = cache.Get(x, y, z);
        if (id == 0)
            return 1.0f;
        if (cache.Occ(x, y, z))
            return 0.2f;
        IdMemo& m = Memo();
        m.Touch(id);
        if (m.ao[id] < 0) {
            const std::string name = BlockPalette::Instance().Name(id);
            const BlockAppearance* a = library ? LookupApp(library, id) : nullptr;
            const bool cube =
                a && a->shape == BlockAppearance::Shape::Cube && (a->top | a->side | a->bottom) != 0;
            m.ao[id] = cube &&
                               (name.contains("leaves") || name == "minecraft:ice" ||
                                name == "minecraft:frosted_ice") &&
                               !IsLiquidId(library, id)
                           ? 1
                           : 0;
        }
        return m.ao[id] == 1 ? 0.2f : 1.0f;
    }

    void BlockCache::FillRaw(Level& level, const ChunkPos& pos, int yLo, int yHi, bool blendGrass) {
        yBase = yLo;
        yRows = yHi - yLo + 1;
        const size_t n = static_cast<size_t>(18) * static_cast<size_t>(yRows) * 18;
        cells.assign(n, 0);
        liquid.assign(n, 0);
        anyLiquid = false;
        solid.assign(n, 0);
        biome.assign(static_cast<size_t>(yRows) * kBiomeWidth * kBiomeWidth, Chunk::DEFAULT_BIOME);
        aoCell.assign(n, 0xFF);
        const Chunk* around[3][3];
        for (int dz = 0; dz < 3; dz++)
            for (int dx = 0; dx < 3; dx++) {
                const auto it = level.chunks.find({pos.x + dx - 1, pos.z + dz - 1});
                around[dz][dx] = it == level.chunks.end() ? nullptr : &it->second;
            }

        for (int y = yLo; y <= yHi; y++)
            for (int z = -kBiomeBlendRadius; z < 16 + kBiomeBlendRadius; z++) {
                const Chunk* const* row = around[z < 0 ? 0 : (z > 15 ? 2 : 1)];
                const int zz = z & 15;
                uint8_t* colours = biome.data() + static_cast<size_t>(y - yBase) * kBiomeWidth * kBiomeWidth +
                                   BiomeColumn(0, z);
                if (row[0])
                    row[0]->CopyRun(y, zz, 16 - kBiomeBlendRadius, kBiomeBlendRadius, nullptr,
                                    colours - kBiomeBlendRadius, nullptr);
                if (row[2])
                    row[2]->CopyRun(y, zz, 0, kBiomeBlendRadius, nullptr, colours + 16, nullptr);
                if (z < -1 || z > 16) {
                    if (row[1])
                        row[1]->CopyRun(y, zz, 0, 16, nullptr, colours, nullptr);
                } else {
                    const size_t base = Idx(0, y, z);
                    if (row[1])
                        row[1]->CopyRun(y, zz, 0, 16, &cells[base], colours, &liquid[base]);
                    if (row[0])
                        row[0]->CopyRun(y, zz, 15, 1, &cells[base - 1], nullptr, &liquid[base - 1]);
                    if (row[2])
                        row[2]->CopyRun(y, zz, 0, 1, &cells[base + 16], nullptr, &liquid[base + 16]);
                }
            }
        grassBiomes.clear();
        if (!blendGrass)
            return;
        grassBiomeBaseY = (yLo & ~15) + kGrassBiomeMin;
        const int lastY = (yHi & ~15) + kGrassBiomeMax;
        grassBiomes.resize(GrassBiomeIndex(kGrassBiomeMax, lastY, kGrassBiomeMax) + 1);
        for (int y = grassBiomeBaseY; y <= lastY; y += kGrassBiomeStep)
            for (int z = kGrassBiomeMin; z <= kGrassBiomeMax; z += kGrassBiomeStep)
                for (int x = kGrassBiomeMin; x <= kGrassBiomeMax; x += kGrassBiomeStep) {
                    const Chunk* chunk = around[(z >> 4) + 1][(x >> 4) + 1];
                    // The native biome grid starts with biome ID 0 in cells outside the loaded world.
                    if (chunk && y >= Chunk::MIN_Y && y < Chunk::MIN_Y + Chunk::HEIGHT)
                        grassBiomes[GrassBiomeIndex(x, y, z)] = chunk->GetBiome(x & 15, y, z & 15);
                }
    }

    void BlockCache::Classify(BlockLibrary* library) {
        IdMemo& m = Memo();
        const size_t n = cells.size();
        // Terrain runs are often the same block ID for hundreds of cells.
        // Only look up the memo and its epoch on a change of ID.
        uint16_t lastId = 0;
        uint8_t lastSolid = 0;
        for (size_t ci = 0; ci < n; ci++) {
            const uint16_t id = cells[ci];
            if (id != lastId) {
                lastId = id;
                if (id == 0) {
                    lastSolid = 0;
                } else {
                    m.Touch(id);
                    int8_t sv = m.solid[id];
                    if (sv < 0) {
                        sv = ComputeSolid(library, id) ? 1 : 0;
                        m.solid[id] = sv;
                    }
                    lastSolid = static_cast<uint8_t>(sv);
                }
            }
            solid[ci] = lastSolid;
        }
    }

    bool BlockCache::ComputeSolid(BlockLibrary* library, uint16_t id) {
        if (!library)
            return true;
        if (SpecialKind(id) == 1 || SpecialKind(id) == 3 || SpecialKind(id) == 5)
            return false;
        if (const ModelEntry* me = ModelFor(library, id); me && !me->cube)
            return false;
        const BlockAppearance& a = *LookupApp(library, id);
        if ((a.top | a.side | a.bottom) == 0)
            return false;
        if (a.shape != BlockAppearance::Shape::Cube)
            return false;
        const GeomInfo& g = GeomFor(id);
        if (g.stair || g.fence || g.wall || g.cakeBites >= 0)
            return false;
        BlockLibrary::TileAlpha at = library->AlphaOf(a.top);
        BlockLibrary::TileAlpha as = library->AlphaOf(a.side);
        BlockLibrary::TileAlpha ab = library->AlphaOf(a.bottom);
        if ((a.top && at.translucent) || (a.side && as.translucent) || (a.bottom && ab.translucent))
            return false;
        if (IsWaterTex(a.texTop) || IsWaterTex(a.texSide) || IsLavaName(id))
            return false;
        const bool sideHoles = a.side && as.holes && !(a.overlayFrac > 0 && a.overlayTile);
        bool holes = (a.top && at.holes) || sideHoles || (a.bottom && ab.holes);
        return !holes;
    }

    void ResetBlockMemo(BlockLibrary* library) {
        Memo().Reset(gMemoGlobal.load(), library ? library->CacheIdentity() : 0);
    }

}

namespace perlin {
    using namespace mesh_detail;
    void MesherInvalidateCaches() {
        gMemoGlobal++;
    }
    bool BlockFaceOcclusion(uint16_t id, FaceOcclusion& out) {
        if (!LightsByShape(id))
            return false;
        const physics::BlockShape& s = LevelCollision::ShapeOf(id);
        constexpr double eps = 1e-6;
        for (int dir = 0; dir < 6; dir++) {
            const int axis = dir < 2 ? 1 : (dir < 4 ? 2 : 0);
            const bool high = dir & 1;
            for (size_t b = 0; b < s.boxes.size(); b++) {
                const physics::Box& bx = s.boxes[b];
                const double lo[3] = {bx.x0, bx.y0, bx.z0}, hi[3] = {bx.x1, bx.y1, bx.z1};
                if (high ? hi[axis] < 1.0 - eps : lo[axis] > eps)
                    continue;
                const int a1 = axis == 0 ? 1 : 0;
                const int a2 = axis == 2 ? 1 : 2;
                for (int r = 0; r < 16; r++)
                    for (int q = 0; q < 16; q++) {
                        if (lo[a1] <= q / 16.0 + eps && hi[a1] >= (q + 1) / 16.0 - eps &&
                            lo[a2] <= r / 16.0 + eps && hi[a2] >= (r + 1) / 16.0 - eps) {
                            const int bit = r * 16 + q;
                            out.bits[dir][bit >> 6] |= 1ull << (bit & 63);
                        }
                    }
            }
        }
        return true;
    }

    int BlockLightOpacity(BlockLibrary& library, uint16_t id) {
        if (SpecialKind(id) == 3 || SpecialKind(id) == 5)
            return 0;
        {
            FaceOcclusion f;
            if (BlockFaceOcclusion(id, f)) {
                bool full = true;
                for (int d = 0; d < 6; d++)
                    full = full && f.Full(d);
                return full ? kMaxLight : 0;
            }
        }
        const BlockAppearance& a = library.Look(id);
        if ((a.top | a.side | a.bottom) == 0)
            return 0;
        if (a.shape != BlockAppearance::Shape::Cube)
            return 0;
        const GeomInfo& g = GeomFor(id);
        if (g.stair || g.slab) {
            FaceOcclusion f;
            if (BlockFaceOcclusion(id, f)) {
                bool full = true;
                for (int d = 0; d < 6; d++)
                    full = full && f.Full(d);
                return full ? kMaxLight : 0;
            }
            return kMaxLight;
        }
        if (g.fence || g.wall || g.cakeBites >= 0)
            return 0;
        if (IsWaterTex(a.texTop) || IsWaterTex(a.texSide) || IsLavaName(id))
            return 1;
        const int tiles[3] = {a.top, a.side, a.bottom};
        for (int i = 0; i < 3; i++)
            if (tiles[i] && library.AlphaOf(tiles[i]).holes &&
                !(i == 1 && a.overlayFrac > 0 && a.overlayTile))
                return 1;
        {
            const physics::BlockShape& shape = LevelCollision::ShapeOf(id);
            bool full = false;
            for (size_t b = 0; b < shape.boxes.size() && !full; b++) {
                const physics::Box& bx = shape.boxes[b];
                full = bx.x0 <= 1e-6 && bx.y0 <= 1e-6 && bx.z0 <= 1e-6 && bx.x1 >= 1.0 - 1e-6 &&
                       bx.y1 >= 1.0 - 1e-6 && bx.z1 >= 1.0 - 1e-6;
            }
            if (!full)
                return 0;
        }
        return kMaxLight;
    }

}
