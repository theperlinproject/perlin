#include "client/systems/renderer/chunk/mesh/BlockMesher.hpp"

namespace perlin::mesh_detail {
    static constexpr std::array kGrassGridOffsets = {-kGrassBiomeStep, 0, kGrassBiomeStep};

    struct GrassBlendSample {
        int x, y, z, distanceSquared;
        float weight;
    };

    static const std::array<GrassBlendSample, 8>& GrassBlendSamples(int dx, int dy, int dz) {
        // A block is at most three blocks from its snapped point on each axis.
        constexpr int kReach = kGrassBiomeStep - 1;
        constexpr int kSize = 2 * kReach + 1;
        const auto index = [](int x, int y, int z) {
            return ((x + kReach) * kSize + y + kReach) * kSize + z + kReach;
        };
        static const auto samples = [index] {
            std::array<std::array<GrassBlendSample, 8>, kSize * kSize * kSize> result{};
            for (int x = -kReach; x <= kReach; ++x)
                for (int y = -kReach; y <= kReach; ++y)
                    for (int z = -kReach; z <= kReach; ++z) {
                        std::array<GrassBlendSample, 27> candidates{};
                        size_t i = 0;
                        for (const int sx : kGrassGridOffsets)
                            for (const int sy : kGrassGridOffsets)
                                for (const int sz : kGrassGridOffsets) {
                                    const int dx = x - sx, dy = y - sy, dz = z - sz;
                                    candidates[i++] = {sx, sy, sz, dx * dx + dy * dy + dz * dz, 0.0f};
                                }
                        auto& nearest = result[index(x, y, z)];
                        std::partial_sort(candidates.begin(), candidates.begin() + nearest.size(),
                                          candidates.end(),
                                          [](const GrassBlendSample& a, const GrassBlendSample& b) {
                                              return std::tie(a.distanceSquared, a.x, a.y, a.z) <
                                                     std::tie(b.distanceSquared, b.x, b.y, b.z);
                                          });
                        for (size_t j = 0; j < nearest.size(); ++j) {
                            nearest[j] = candidates[j];
                            nearest[j].weight =
                                1.0f / (std::sqrt(static_cast<float>(nearest[j].distanceSquared)) +
                                        std::numeric_limits<float>::epsilon());
                        }
                    }
            return result;
        }();
        return samples[index(dx, dy, dz)];
    }

    bool TexHas(const std::string& tex, const char* sub) {
        return tex.contains(sub);
    }
    static bool IsGrassTintTexture(std::string_view tex) {
        static constexpr std::string_view kNames[] = {"grass_top",
                                                      "grass_block_top",
                                                      "grass_block_side_overlay",
                                                      "grass_side_overlay",
                                                      "grass_carried",
                                                      "tallgrass",
                                                      "tall_grass",
                                                      "short_grass",
                                                      "double_plant_grass",
                                                      "fern",
                                                      "reeds",
                                                      "sugar_cane"};
        return std::ranges::any_of(kNames, [&](std::string_view name) {
            return tex.contains(name);
        });
    }

    static std::array<float, 4> GrassTint(const std::array<float, 3>& rgb) {
        return {rgb[0], rgb[1], rgb[2], 1};
    }
    static bool IsLavaTex(const std::string& t) {
        return TexHas(t, "lava_") || TexHas(t, "lava");
    }

    static uint32_t PosHash(int x, int y, int z) {
        uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
                     static_cast<uint32_t>(z) * 1440662683u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return h ^ (h >> 16);
    }

    BlockMesher::BlockMesher(Tessellator& tess, const BlockCache& cache, BlockLibrary* library,
                             BiomeTints* tints, const ChunkLighting::Result& lighting, ChunkPos pos,
                             const LightRegistry& registry, TerrainLighting terrainLighting)
        : tess(tess), cache(cache), library(library), tints(tints), lighting(lighting), pos(pos),
          registry(registry), terrainLighting(terrainLighting), textured(library && library->Ready()),
          haveTints(tints && tints->Ready()), baseX(pos.x * 16), baseZ(pos.z * 16), biomeNames(256) {}

    void BlockMesher::Learn(const std::string& tex, TexFacts& facts) {
        facts.known = true;
        facts.redstone = TexHas(tex, "redstone_dust");
        facts.bamboo = tex.contains("bamboo_leaf") || tex.contains("bamboo_small_leaf");
        facts.grass = IsGrassTintTexture(tex);
        facts.hash = std::hash<std::string>()(tex);
    }

    const BlockMesher::TexFacts& BlockMesher::ModelTextureFacts(const std::vector<std::string>& textures,
                                                                uint16_t index) {
        if (modelTexFacts.size() < textures.size())
            modelTexFacts.resize(textures.size());
        TexFacts& f = modelTexFacts[index];
        if (!f.known)
            Learn(textures[index], f);
        return f;
    }

    const BlockMesher::TexFacts& BlockMesher::NameFacts(const std::string& tex) {
        TexFacts& facts = nameFacts[&tex];
        if (!facts.known)
            Learn(tex, facts);
        return facts;
    }

    const BlockMesher::TileFacts& BlockMesher::FactsOfTile(int tile) {
        TileFacts& facts = tileFacts[tile];
        if (!facts.known) {
            facts.path = library->TilePathOf(tile);
            Learn(facts.path, facts);
        }
        return facts;
    }

    bool BlockMesher::GrassTinted(const BlockCtx& blk, const TexFacts& facts, int tile) {
        return blk.gi->grassPlant || facts.grass || (library && FactsOfTile(tile).grass);
    }

    bool BlockMesher::OneBiomeInRow(int y) {
        constexpr size_t kRow = static_cast<size_t>(kBiomeWidth) * kBiomeWidth;
        if (oneBiomeRows.empty())
            oneBiomeRows.resize(static_cast<size_t>(cache.yRows), -1);
        int8_t& known = oneBiomeRows[static_cast<size_t>(y - cache.yBase)];
        if (known < 0) {
            const uint8_t* row = &cache.biome[static_cast<size_t>(y - cache.yBase) * kRow];
            known = std::memcmp(row, row + 1, kRow - 1) == 0;
        }
        return known != 0;
    }

    const std::string kPlainsName = "minecraft:plains";

    std::array<int, 2> BlockMesher::Sample(int lx, int ly, int lz) const {
        if (tFullbright)
            return {15, 15};
        const uint8_t packed = lighting.At(lx, ly, lz);
        return {ChunkLighting::Result::Block(packed), ChunkLighting::Result::Sky(packed)};
    }

    CellLight BlockMesher::OwnLight(int lx, int ly, int lz, uint16_t cellId) const {
        std::array<int, 2> l = Sample(lx, ly, lz);
        if (!cache.Occ(lx, ly, lz) && registry.Resolve(cellId).opacity >= kMaxLight) {
            static constexpr int kOffsets[6][3] = {{1, 0, 0},  {-1, 0, 0}, {0, 1, 0},
                                                   {0, -1, 0}, {0, 0, 1},  {0, 0, -1}};
            for (const auto& o : kOffsets) {
                const std::array<int, 2> n = Sample(lx + o[0], ly + o[1], lz + o[2]);
                l[0] = std::max(l[0], n[0]);
                l[1] = std::max(l[1], n[1]);
            }
        }
        return CellLight{static_cast<float>(l[0]), static_cast<float>(l[1])};
    }

    std::array<float, 4> BlockMesher::BiomeTintForRaw(const BlockCtx& blk, const std::string& biomeName,
                                                      const std::string& tex, int tile, bool isTop) {
        const BlockAppearance* app = blk.app;
        const bool bedrock = UsesBedrockStyle(terrainLighting);
        (void)isTop;
        if (app && (blk.gi->grassPlant || IsGrassTintTexture(tex) ||
                    (library && IsGrassTintTexture(library->TilePathOf(tile)))))
            return GrassTint(haveTints ? tints->Grass(biomeName, 0, 0, bedrock) : BiomeTints::kDefaultGrass);
        if (app && (TexHas(tex, "leaf") || TexHas(tex, "leaves") || TexHas(tex, "vine") ||
                    TexHas(app->texTop, "leaves") || TexHas(app->texTop, "leaf"))) {
            const auto kind = blk.gi->foliage;
            if (kind != FoliageTintKind::Other) {
                const auto c = haveTints ? tints->FoliageFor(kind, biomeName, bedrock)
                                         : JavaFoliageFallback(kind, biomeName);
                return {c[0], c[1], c[2], 1};
            }
        }
        if (!haveTints || !app)
            return {app ? app->tintR : 1, app ? app->tintG : 1, app ? app->tintB : 1, 0};
        if (IsWaterTex(tex)) {
            auto c = tints->Water(biomeName);
            return {c[0], c[1], c[2], 1};
        }
        if (IsLavaTex(tex))
            return {1, 1, 1, 1};
        if (TexHas(tex, "leaf_litter")) {
            const auto c = tints->DryFoliage(biomeName, bedrock);
            return {c[0], c[1], c[2], 1};
        }
        if (library && library->SaturationOf(tile) > 0.25f)
            return {1, 1, 1, 1};
        if (TexHas(tex, "vine") && !TexHas(tex, "cave_vines") && !TexHas(tex, "twisting") &&
            !TexHas(tex, "weeping")) {
            auto c = tints->Foliage(biomeName, bedrock);
            return {c[0], c[1], c[2], 1};
        }
        if (TexHas(tex, "leaves") || TexHas(tex, "leaf")) {
            if (TexHas(tex, "birch")) {
                const auto c = tints->FoliageFor(FoliageTintKind::Birch, biomeName, bedrock);
                return {c[0], c[1], c[2], 1};
            }
            if (TexHas(tex, "spruce") || TexHas(tex, "evergreen")) {
                const auto c = tints->FoliageFor(FoliageTintKind::Evergreen, biomeName, bedrock);
                return {c[0], c[1], c[2], 1};
            }
            auto c = tints->Foliage(biomeName, bedrock);
            return {c[0], c[1], c[2], 1};
        }
        if (app->useCarriedColor) {
            auto c = tints->Foliage(biomeName, bedrock);
            return {c[0], c[1], c[2], 1};
        }
        return {app->tintR, app->tintG, app->tintB, 0};
    }

    std::array<float, 3> BlockMesher::GrassAnchorTint(int x, int y, int z) {
        auto& cached = grassAnchorTints[cache.GrassBiomeIndex(x, y, z)];
        if (cached)
            return *cached;

        struct BiomeCount {
            uint8_t id;
            int count;
        };
        std::array<BiomeCount, 27> counts;
        auto end = counts.begin();
        for (const int dz : kGrassGridOffsets)
            for (const int dy : kGrassGridOffsets)
                for (const int dx : kGrassGridOffsets) {
                    const auto id = cache.grassBiomes[cache.GrassBiomeIndex(x + dx, y + dy, z + dz)];
                    auto biome = std::find_if(counts.begin(), end, [id](const BiomeCount& c) {
                        return c.id == id;
                    });
                    if (biome == end)
                        *end++ = {id, 1};
                    else
                        ++biome->count;
                }

        // A right-first min-heap preserves Bedrock's selection when biome frequencies tie.
        const int dominant = std::min(static_cast<int>(end - counts.begin()), 4);
        const auto sift = [&](int hole, int size, BiomeCount value) {
            const int start = hole;
            while (2 * hole + 1 < size) {
                int child = 2 * hole + 1;
                if (child + 1 < size && counts[child + 1].count <= counts[child].count)
                    ++child;
                counts[hole] = counts[child];
                hole = child;
            }
            while (hole > start) {
                const int parent = (hole - 1) / 2;
                if (counts[parent].count <= value.count)
                    break;
                counts[hole] = counts[parent];
                hole = parent;
            }
            counts[hole] = value;
        };
        for (int parent = dominant / 2 - 1; parent >= 0; --parent)
            sift(parent, dominant, counts[parent]);
        for (auto biome = counts.begin() + dominant; biome != end; ++biome)
            if (biome->count > counts[0].count)
                sift(0, dominant, *biome);
        for (int size = dominant - 1; size > 0; --size) {
            const auto smallest = counts[0];
            sift(0, size, counts[size]);
            counts[size] = smallest;
        }
        std::array<float, 3> color{};
        for (auto biome = counts.begin(); biome != counts.begin() + dominant; ++biome) {
            std::string& name = biomeNames[biome->id];
            if (name.empty())
                name = tints->NameForId(biome->id);
            const auto tint = tints->Grass(name, baseX + x, baseZ + z, UsesBedrockStyle(terrainLighting));
            const float weight = static_cast<float>(biome->count) / 27.0f;
            for (int c = 0; c < 3; ++c)
                color[c] += tint[c] * weight;
        }
        cached = color;
        return color;
    }

    bool BlockMesher::LevelGrass(int gy) {
        GrassLevel& level = grassLevels[cache.GrassBiomeIndex(kGrassBiomeMin, gy, kGrassBiomeMin) /
                                        static_cast<size_t>(kGrassBiomeRow)];
        if (level.even < 0) {
            level.even = 1;
            for (int y = gy - 2 * kGrassBiomeStep; y <= gy + 2 * kGrassBiomeStep; y += kGrassBiomeStep) {
                const uint8_t* row =
                    &cache.grassBiomes[cache.GrassBiomeIndex(kGrassBiomeMin, y, kGrassBiomeMin)];
                if (std::memcmp(row, row + 1, kGrassBiomeRow - 1) != 0 ||
                    tints->GrassVariesWithPosition(tints->NameForId(*row), UsesBedrockStyle(terrainLighting)))
                    level.even = 0;
            }
        }
        return level.even == 1;
    }

    std::array<float, 4> BlockMesher::BlendGrassTint(int x, int y, int z) {
        if (grassAnchorTints.empty()) {
            grassAnchorTints.resize(cache.grassBiomes.size());
            grassLevels.resize(cache.grassBiomes.size() / kGrassBiomeRow + 1);
        }
        // Bedrock truncates the signed offset from the subchunk center when snapping to the grid.
        const auto snap = [](int coord) {
            const int center = (coord & ~15) + 8;
            return center + (coord - center) / kGrassBiomeStep * kGrassBiomeStep;
        };
        const int gx = snap(x), gy = snap(y), gz = snap(z);
        if (!LevelGrass(gy))
            return SumGrassTint(gx, gy, gz, x - gx, y - gy, z - gz);
        auto& known = grassLevels[cache.GrassBiomeIndex(kGrassBiomeMin, gy, kGrassBiomeMin) /
                                  static_cast<size_t>(kGrassBiomeRow)]
                          .tints;
        if (!known)
            known = std::make_unique<GrassOffsets>();
        const int offset = ((x - gx + kGrassReach) * kGrassOffsets + y - gy + kGrassReach) * kGrassOffsets +
                           z - gz + kGrassReach;
        auto& tint = (*known)[static_cast<size_t>(offset)];
        if (!tint)
            tint = SumGrassTint(gx, gy, gz, x - gx, y - gy, z - gz);
        return *tint;
    }

    std::array<float, 4> BlockMesher::SumGrassTint(int gx, int gy, int gz, int dx, int dy, int dz) {
        const auto& samples = GrassBlendSamples(dx, dy, dz);
        std::array<float, 3> color{};
        float weightSum = 0.0f;
        for (const auto& sample : samples) {
            const auto tint = GrassAnchorTint(gx + sample.x, gy + sample.y, gz + sample.z);
            for (int c = 0; c < 3; ++c)
                color[c] += std::clamp(tint[c], 0.0f, 1.0f) * sample.weight;
            weightSum += sample.weight;
        }
        for (float& channel : color)
            channel /= weightSum;
        return GrassTint(color);
    }

    BlockMesher::KnownBlock& BlockMesher::Known(uint16_t id) {
        KnownBlock& known = knownBlocks[id % knownBlocks.size()];
        if (!known.ready || known.id != id)
            known = {.id = id,
                     .ready = true,
                     .door = IsDoorId(id),
                     .cullLeaves = cache.cullInnerLeaves && IsLeafBlock(id),
                     .geometry = &GeomFor(id),
                     .app = textured ? LookupApp(library, id) : nullptr,
                     .model = textured ? ModelFor(library, id) : nullptr};
        return known;
    }

    const std::array<float, 4>& BlockMesher::TintIn(int biome, const BlockCtx& blk, const std::string& tex,
                                                    int tile, bool isTop, size_t texHash) {
        const TintKey key{blk.app, tile, texHash, biome};
        auto known = tintMemo.find(key);
        if (known == tintMemo.end()) {
            std::string& name = biomeNames[static_cast<size_t>(biome) & 255];
            if (name.empty() && haveTints)
                name = tints->NameForId(biome);
            known =
                tintMemo.emplace(key, BiomeTintForRaw(blk, haveTints ? name : kPlainsName, tex, tile, isTop))
                    .first;
        }
        return known->second;
    }

    std::array<float, 4> BlockMesher::BiomeTintFor(BlockCtx& blk, const std::string& tex, int tile,
                                                   bool isTop) {
        return BiomeTintFor(blk, tex, tile, isTop, NameFacts(tex));
    }

    std::array<float, 4> BlockMesher::BiomeTintFor(BlockCtx& blk, const std::string& tex, int tile,
                                                   bool isTop, const TexFacts& facts) {
        auto tint = NaturalTintFor(blk, tex, tile, isTop, facts);
        if (!colors || !blk.app || facts.redstone)
            return tint;
        const auto become = [&](const std::optional<std::array<float, 3>>& color) {
            if (color)
                std::ranges::copy(*color, tint.begin());
        };
        const bool grass = GrassTinted(blk, facts, tile);
        // Leaves with colours of their own, such as cherry, have no tint to replace.
        const bool leaves = !grass && tint[3] == 1.0f && (tint[0] != 1 || tint[1] != 1 || tint[2] != 1) &&
                            (blk.gi->foliage != FoliageTintKind::Other || TexHas(tex, "leaf") ||
                             TexHas(tex, "leaves") || TexHas(tex, "vine"));
        if (!grass && !leaves)
            return tint;
        become(grass ? colors->grass : colors->foliage);
        for (int i = 0; i < 3; ++i)
            tint[i] = std::lerp(tint[i], 1.0f, colors->snow);
        return tint;
    }

    std::array<float, 4> BlockMesher::NaturalTintFor(BlockCtx& blk, const std::string& tex, int tile,
                                                     bool isTop, const TexFacts& facts) {
        const int x = blk.x, y = blk.y, z = blk.z;
        const uint16_t id = blk.id;
        const BlockAppearance* app = blk.app;
        if (facts.redstone) {
            const float f =
                static_cast<float>(BlockRegistry::Instance().StateInt(id, "redstone_signal", 0)) / 15.0f;
            return {f * 0.6f + (f > 0.0f ? 0.4f : 0.3f), std::clamp(f * f * 0.7f - 0.5f, 0.0f, 1.0f),
                    std::clamp(f * f * 0.6f - 0.7f, 0.0f, 1.0f), 1.0f};
        }
        if (haveTints && app && tints->HasBetaClimate() && unsigned(x) < 16 && unsigned(z) < 16) {
            const bool leaves = blk.gi->foliage == FoliageTintKind::Biome;
            if (leaves || GrassTinted(blk, facts, tile)) {
                if (!betaColors)
                    betaColors = std::make_unique<BetaColors>();
                auto& color = (*betaColors)[int(leaves) * 256 + x * 16 + z];
                if (!color)
                    color = GrassTint(tints->BetaTint(baseX + x, baseZ + z, leaves));
                return *color;
            }
        }
        if (!cache.grassBiomes.empty() && app && blk.gi->grass && GrassTinted(blk, facts, tile)) {
            if (!blk.grassTint)
                blk.grassTint = BlendGrassTint(x, y, z);
            return *blk.grassTint;
        }
        const size_t texHash = facts.hash;
        std::optional<bool> grassTexture;
        const auto grassAt = [&](int biome, int sx, int sz) -> const std::array<float, 4>* {
            if (!haveTints || !app)
                return nullptr;
            auto& varies = grassVaries[static_cast<size_t>(biome)];
            std::string& name = biomeNames[static_cast<size_t>(biome)];
            if (!varies) {
                if (name.empty())
                    name = tints->NameForId(biome);
                varies = tints->GrassVariesWithPosition(name, UsesBedrockStyle(terrainLighting)) ? 1 : -1;
            }
            if (varies < 0)
                return nullptr;
            if (!grassTexture.has_value())
                grassTexture = GrassTinted(blk, facts, tile);
            if (!*grassTexture)
                return nullptr;
            // Every biome selecting the swamp map shares the same position-only sample.
            auto& tint = swampGrass[BlockCache::BiomeColumn(sx, sz)];
            if (!tint)
                tint =
                    GrassTint(tints->Grass(name, baseX + sx, baseZ + sz, UsesBedrockStyle(terrainLighting)));
            return &*tint;
        };
        const uint8_t* biomes = cache.BiomeCell(x, y, z);
        if (blk.blockUniform < 0) {
            blk.blockCentre = *biomes;
            blk.blockUniform = 1;
            const int reach = OneBiomeInRow(y) ? 0 : kBiomeBlendRadius;
            for (int dz = -reach; dz <= reach && blk.blockUniform; dz++)
                for (int dx = -reach; dx <= reach; dx++)
                    if (biomes[dz * kBiomeWidth + dx] != blk.blockCentre) {
                        blk.blockUniform = 0;
                        break;
                    }
        }
        const int centre = blk.blockCentre;
        const bool uniform = blk.blockUniform == 1;
        if (uniform && !grassAt(centre, x, z)) {
            TileTint& known = blk.block->tints[static_cast<size_t>(tile) % blk.block->tints.size()];
            if (known.biome != centre || known.tile != tile || known.texHash != texHash)
                known = {tile, centre, texHash, TintIn(centre, blk, tex, tile, isTop, texHash)};
            return known.tint;
        }
        for (const TileTint& blend : blk.blends)
            if (blend.biome == centre && blend.tile == tile && blend.texHash == texHash)
                return blend.tint;
        std::array<float, 4> sum{0, 0, 0, 0};
        std::array<float, 4> own{0, 0, 0, 0};
        int count = 0;
        const std::array<float, 4>* even = nullptr;
        int evenBiome = -1;
        for (int dz = -kBiomeBlendRadius; dz <= kBiomeBlendRadius; dz++)
            for (int dx = -kBiomeBlendRadius; dx <= kBiomeBlendRadius; dx++) {
                const int sx = x + dx, sz = z + dz;
                const int sample = biomes[dz * kBiomeWidth + dx];
                const auto* tint = sample == evenBiome ? even : grassAt(sample, sx, sz);
                if (!tint) {
                    tint = even = &TintIn(sample, blk, tex, tile, isTop, texHash);
                    evenBiome = sample;
                }
                for (int c = 0; c < 3; c++)
                    sum[c] += (*tint)[c];
                if (dx == 0 && dz == 0)
                    own = *tint;
                count++;
            }
        std::array<float, 4> r = {sum[0] / count, sum[1] / count, sum[2] / count, own[3]};
        blk.blends[1] = blk.blends[0];
        blk.blends[0] = {tile, centre, texHash, r};
        return r;
    }

    void BlockMesher::MeshCell(int x, int y, int z, int pass) {
        uint16_t id = cache.Get(x, y, z);
        if (pass == 1 && y > cache.yBase && y < cache.yBase + cache.yRows - 1) {
            const size_t c = cache.Idx(x, y, z);
            if (cache.solid[c] && cache.solid[c - 1] && cache.solid[c + 1] && cache.solid[c - 18] &&
                cache.solid[c + 18] && cache.solid[c - 324] && cache.solid[c + 324])
                return;
        }
        if (pass == 0) {
            const uint16_t here = id;
            const bool column = here != 0 && SpecialKind(here) == 4;
            id = cache.Liquid(x, y, z);
            if (column && library && (id == 0 || !IsLiquidId(library, id)))
                id = ColumnWater(cache, library, x, y, z);
            if (id == 0 || !library || !IsLiquidId(library, id) || (!column && IsLiquidId(library, here)))
                return;
        }
        if (id == 0)
            return;
        if (pass == 1 && textured) {
            const int special = SpecialKind(id);
            if (special == 4)
                return;
            if (special) {
                tess.AddSpecial(baseX + x, y, baseZ + z, id);
                if (special != kMeshedSpecial)
                    return;
            }
        }
        KnownBlock* known = &Known(id);
        if (!cache.legacyJava) {
            BlockRegistry& palette = BlockRegistry::Instance();
            if (pass == 1 && textured && known->door) {
                const bool upperHalf = palette.StateInt(id, "upper_block_bit", 0) != 0;
                const int oy = upperHalf ? y - 1 : y + 1;
                if (oy >= cache.yBase && oy < cache.yBase + cache.yRows)
                    known = &Known(id = ResolveDoor(id, cache.Get(x, oy, z), upperHalf));
            }
            if (known->geometry->wall)
                known = &Known(id = ResolveWall(id, palette));
        }
        tess.SetLayer(RenderLayer::Cutout);
        KnownBlock& block = *known;
        const BlockAppearance* app = block.app;
        const ModelEntry* modelEntry = block.model;
        if (app && !modelEntry && (app->top | app->side | app->bottom) == 0) {
            if (!askedFor.insert(id).second)
                return;
            const std::string& wantName = BlockRegistry::Instance().Name(id);
            if (!wantName.empty() && !wantName.starts_with("minecraft:"))
                ServerBlocks::Instance().Want(wantName, pos.x, pos.z);
            static std::mutex logMutex;
            static std::unordered_set<uint16_t> logged;
            std::lock_guard<std::mutex> lk(logMutex);
            if (logged.insert(id).second)
                printf("[blocks] hidden untextured block id=%u name='%s' at (%d,%d,%d)\n",
                       static_cast<unsigned>(id), BlockRegistry::Instance().Name(id).c_str(), baseX + x, y,
                       baseZ + z);
            return;
        }
        float bx = static_cast<float>(baseX + x), by = static_cast<float>(y),
              bz = static_cast<float>(baseZ + z);
        tess.SetBlock(id, bx, by, bz);

        const GeomInfo& gi = *block.geometry;
        // Model faces sample their own corner lighting and biome tints. Skip the
        // fallback block light and biome name on this path.
        // Use the pack's crossed planes and cell light for Bedrock plants. Keep
        // custom geometry and the sunflower's additional head faces.
        const bool plantCross = gi.plant != PlantPlacement::None && gi.plant != PlantPlacement::Sunflower &&
                                UsesBedrockStyle(terrainLighting) && app && (app->side || app->top) &&
                                (!modelEntry || !modelEntry->direct);
        const bool scaffolding = gi.scaffolding && UsesBedrockStyle(terrainLighting) && app &&
                                 (!modelEntry || !modelEntry->direct);
        if (modelEntry && !plantCross && !scaffolding && !(gi.fire && app) &&
            (gi.portal == Portal::None || modelEntry->direct)) {
            BlockCtx model{x, y, z, pass, id, &block, app, modelEntry, bx, by, bz, &kPlainsName, &gi, 0};
            if (!modelEntry->direct && app && app->isotropicFaces)
                model.bhash = PosHash(baseX + x, y, baseZ + z);
            EmitModel(model);
            return;
        }

        const std::string* biomeName = &kPlainsName;
        if (haveTints) {
            const auto biome = cache.Biome(x, y, z);
            std::string& name = biomeNames[biome];
            if (name.empty())
                name = tints->NameForId(biome);
            biomeName = &name;
        }
        uint32_t bhash = PosHash(baseX + x, y, baseZ + z);

        BlockCtx blk{x, y, z, pass, id, &block, app, modelEntry, bx, by, bz, biomeName, &gi, bhash};
        if (scaffolding) {
            EmitScaffolding(blk);
            return;
        }
        if (gi.fire && app) {
            EmitFire(blk);
            return;
        }
        if (gi.portal != Portal::None && app) {
            EmitPortal(blk);
            return;
        }
        if (app && gi.chorusArms) {
            EmitChorusPlant(blk);
            return;
        }
        if (app && (gi.stair || gi.fence || gi.wall || gi.cakeBites >= 0)) {
            EmitStairLike(blk);
            return;
        }
        if (app && gi.dust) {
            EmitDust(blk);
            return;
        }
        if (app && app->shape == BlockAppearance::Shape::Flat) {
            EmitFlat(blk);
            return;
        }
        if (app && app->shape == BlockAppearance::Shape::Wall) {
            EmitWall(blk);
            return;
        }
        if (plantCross || (app && app->shape == BlockAppearance::Shape::Cross)) {
            EmitCross(blk);
            return;
        }
        EmitCubeOrLiquid(blk);
    }

}
