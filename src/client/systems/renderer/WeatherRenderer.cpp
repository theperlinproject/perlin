#include "client/systems/renderer/WeatherRenderer.hpp"
#include "client/systems/renderer/WeatherVisuals.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/AssetJobs.hpp"
#include "client/systems/resources/ClientAssets.hpp"
#include "util/Paths.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/blocks/BiomeTints.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "world/level/Level.hpp"
#include "world/level/block/BlockPalette.hpp"

namespace perlin {
    namespace {
        int64_t Key(int x, int z) {
            return static_cast<int64_t>((static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) |
                                        static_cast<uint32_t>(z));
        }

        class JavaRandom {
        public:
            void SetSeed(int64_t seed) {
                state = (static_cast<uint64_t>(seed) ^ 0x5DEECE66Dull) & ((1ull << 48) - 1);
                haveGaussian = false;
            }
            float NextFloat() {
                return static_cast<float>(Next(24)) / static_cast<float>(1 << 24);
            }
            double NextDouble() {
                return static_cast<double>((static_cast<int64_t>(Next(26)) << 27) + Next(27)) *
                       (1.0 / static_cast<double>(1ll << 53));
            }
            double NextGaussian() {
                if (haveGaussian) {
                    haveGaussian = false;
                    return nextGaussian;
                }
                double v1, v2, sq;
                do {
                    v1 = 2.0 * NextDouble() - 1.0;
                    v2 = 2.0 * NextDouble() - 1.0;
                    sq = v1 * v1 + v2 * v2;
                } while (sq >= 1.0 || sq == 0.0);
                const double mul = std::sqrt(-2.0 * std::log(sq) / sq);
                nextGaussian = v2 * mul;
                haveGaussian = true;
                return v1 * mul;
            }

        private:
            int32_t Next(int bits) {
                state = (state * 0x5DEECE66Dull + 0xBull) & ((1ull << 48) - 1);
                return static_cast<int32_t>(static_cast<int64_t>(state) >> (48 - bits));
            }
            uint64_t state = 0;
            bool haveGaussian = false;
            double nextGaussian = 0.0;
        };

        uint32_t Pack(glm::vec3 rgb, float alpha) {
            const auto q = [](float v) {
                return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            return (q(alpha) << 24) | (q(rgb.z) << 16) | (q(rgb.y) << 8) | q(rgb.x);
        }
    }

    void WeatherRenderer::Reset() {
        columns.clear();
        blocking.clear();
    }

    bool WeatherRenderer::Blocks(Level&, uint16_t id) {
        if (id == 0)
            return false;
        const auto found = blocking.find(id);
        if (found != blocking.end())
            return found->second;
        const std::string name = BlockPalette::Instance().Name(id);

        auto hasToken = [&](const char* word) {
            const size_t len = std::strlen(word);
            for (size_t p = name.find(word); p != std::string::npos; p = name.find(word, p + 1)) {
                const bool left = p == 0 || name[p - 1] == ':' || name[p - 1] == '_';
                const bool right = p + len >= name.size() || name[p + len] == '_' || name[p + len] == '.';
                if (left && right)
                    return true;
            }
            return false;
        };
        static const char* const kThrough[] = {
            "air",      "short_grass", "tallgrass",     "tall_grass", "fern",       "flower",
            "poppy",    "dandelion",   "torch",         "sapling",    "vine",       "sugar_cane",
            "wheat",    "rail",        "button",        "lever",      "tripwire",   "web",
            "fire",     "mushroom",    "sweet_berry",   "carpet",     "snow_layer", "sign",
            "painting", "button",      "pressure_plate"};
        bool blocks = true;
        for (const char* word : kThrough)
            if (hasToken(word)) {
                blocks = false;
                break;
            }
        blocking[id] = blocks;
        return blocks;
    }

    void WeatherRenderer::LoadTextures(RenderContext& renderer) {
        texturesTried = true;
        auto& uiAssets = ui::UiAssets::Instance();
        const auto valid = [](const Texture& t) {
            return t.width > 0 && t.height > 0 && t.width <= 4096 && t.height <= 4096 &&
                   t.pixels.size() == static_cast<size_t>(t.width) * t.height * 4;
        };
        const std::string dir = clientassets::Directory(paths::DataDir());
        const auto load = [&](bool snow) -> uint32_t {
            const char* name = snow ? "snow" : "rain";
            Texture t;
            const char* source = "resource pack";
            if (!uiAssets.PackImage(std::string("textures/environment/") + name + ".png", t) || !valid(t)) {
                source = "Java assets";
                // The existing download worker publishes Done only after extraction.
                if (!clientAssetsReady || !LoadTexture(dir + "/weather_" + name + ".png", t) || !valid(t)) {
                    source = "procedural fallback";
                    t.width = weather_visuals::TileWidth;
                    t.height = weather_visuals::TileHeight;
                    t.pixels = weather_visuals::FallbackTile(snow);
                }
            }
            Log("weather", "{}: {} ({}x{})", name, source, t.width, t.height);
            return renderer.UiCreateTexture(t.width, t.height, t.pixels.data(), false, true);
        };
        rainTexture = load(false);
        snowTexture = load(true);
    }

    void WeatherRenderer::Draw(const In& in) {
        if (!in.enabled || !in.renderer || !in.level || in.rain < 0.01f)
            return;
        const uint64_t generation = (static_cast<uint64_t>(ServerPacks::Instance().Generation()) << 32) ^
                                    TexturePack::Instance().Generation();
        const bool javaReady = assets::Client().stage.load() == assets::Stage::Done;
        if (textureRenderer != in.renderer || generation != packGeneration ||
            javaReady != clientAssetsReady) {
            if (textureRenderer == in.renderer) {
                if (rainTexture)
                    in.renderer->UiDestroyTexture(rainTexture);
                if (snowTexture)
                    in.renderer->UiDestroyTexture(snowTexture);
            }
            textureRenderer = in.renderer;
            packGeneration = generation;
            clientAssetsReady = javaReady;
            rainTexture = snowTexture = 0;
            texturesTried = false;
        }
        if (!texturesTried)
            LoadTextures(*in.renderer);
        if (!rainTexture && !snowTexture)
            return;
        Level& level = *in.level;
        if (cachedLevel != &level || levelGeneration != level.IngestGeneration()) {
            Reset();
            cachedLevel = &level;
            levelGeneration = level.IngestGeneration();
        }
        const int radius = std::clamp(in.radius, 3, 15);
        const int cx = static_cast<int>(std::floor(in.camera.x)),
                  cz = static_cast<int>(std::floor(in.camera.z));
        const int camY = static_cast<int>(std::floor(in.camera.y));

        int budget = 48;
        if (columns.size() > static_cast<size_t>((2 * radius + 1) * (2 * radius + 1) * 3)) {
            for (auto it = columns.begin(); it != columns.end();) {
                const int x = static_cast<int>(it->first >> 32),
                          z = static_cast<int>(static_cast<int32_t>(it->first & 0xffffffff));
                if (std::abs(x - cx) > radius + 4 || std::abs(z - cz) > radius + 4)
                    it = columns.erase(it);
                else
                    ++it;
            }
        }
        const auto refresh = [&](int x, int z, Column& c) {
            uint8_t biome = Chunk::DEFAULT_BIOME;
            int top = Chunk::MIN_Y;
            {
                // Never wait behind chunk decoding/commits just to draw rain.
                std::unique_lock lock(level.mutex, std::try_to_lock);
                if (!lock.owns_lock())
                    return;
                const auto found = level.chunks.find({x >> 4, z >> 4});
                if (found == level.chunks.end()) {
                    c.kind = 0;
                    c.stamp = in.seconds - 0.8;
                    return;
                }
                const Chunk& chunk = found->second;
                // The precipitation height is a whole-column heightmap. A roof
                // more than 40 blocks above the player still blocks rain.
                for (int y = Chunk::MIN_Y + Chunk::HEIGHT - 1; y >= Chunk::MIN_Y; --y) {
                    if (!chunk.HasSection(y)) {
                        y = (y & ~15);
                        continue;
                    }
                    if (Blocks(level, chunk.Get(x & 15, y, z & 15)) ||
                        chunk.GetLiquid(x & 15, y, z & 15) != 0) {
                        top = y + 1;
                        break;
                    }
                }
                biome = chunk.GetBiome(
                    x & 15, std::clamp(std::max(top, camY), Chunk::MIN_Y, Chunk::MIN_Y + Chunk::HEIGHT - 1),
                    z & 15);
            }
            c.top = top;
            c.kind = 1;
            if (in.tints && in.tints->Ready()) {
                float temperature = 0.5f, downfall = 0.5f;
                const std::string name = in.tints->NameForId(biome);
                if (in.tints->Climate(name, temperature, downfall)) {
                    if (downfall <= 0.0f)
                        c.kind = 0;
                    else if (temperature < 0.15f)
                        c.kind = 2;
                }
            }
            c.stamp = in.seconds;
        };

        static thread_local std::vector<UiVertex> rainV, snowV;
        static thread_local std::vector<uint32_t> rainI, snowI;
        rainV.clear();
        snowV.clear();
        rainI.clear();
        snowI.clear();
        // Refresh the nearest columns first; the fixed work budget keeps
        // precipitation from causing a main-thread stall after teleportation.
        for (int ring = 0; ring <= radius && budget > 0; ++ring)
            for (int dz = -ring; dz <= ring && budget > 0; ++dz)
                for (int dx = -ring; dx <= ring && budget > 0; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dz)) != ring || (!dx && !dz))
                        continue;
                    auto& c = columns[Key(cx + dx, cz + dz)];
                    if (in.seconds - c.stamp > 1.2) {
                        --budget;
                        refresh(cx + dx, cz + dz, c);
                    }
                }
        const double ticks = in.ticks;
        const int64_t gameTime = static_cast<int64_t>(std::floor(ticks));
        const float partial = static_cast<float>(ticks - static_cast<double>(gameTime));
        const auto light = [&](bool snow) {
            if (in.lightmap) {
                const auto* p = in.lightmap + (15 * 16 + (snow ? 3 : 0)) * 4;
                return glm::vec3(p[0], p[1], p[2]) / 255.0f;
            }
            return glm::vec3(std::clamp(in.light, 0.0f, 1.0f));
        };
        JavaRandom random;
        for (int dz = -radius; dz <= radius; dz++) {
            for (int dx = -radius; dx <= radius; dx++) {
                if (dx == 0 && dz == 0)
                    continue;
                const int x = cx + dx, z = cz + dz;
                const auto found = columns.find(Key(x, z));
                if (found == columns.end())
                    continue;
                const Column& c = found->second;
                if (!c.kind || (c.kind == 1 ? !rainTexture : !snowTexture))
                    continue;
                const int yTop = std::max(camY + radius, c.top), yBottom = std::max(camY - radius, c.top);
                if (yTop - yBottom == 0)
                    continue;
                random.SetSeed(static_cast<int64_t>(static_cast<int32_t>(weather_visuals::ColumnSeed(x, z))));
                const float px = static_cast<float>(x + 0.5 - in.camera.x),
                            pz = static_cast<float>(z + 0.5 - in.camera.z);
                const float distSq = px * px + pz * pz;
                const float alpha = weather_visuals::Opacity(c.kind == 2, distSq, radius, in.rain);
                if (alpha < 0.01f)
                    continue;
                const float len = std::sqrt(static_cast<float>(dx * dx + dz * dz));
                const float ax = -static_cast<float>(dz) / len * 0.5f,
                            az = static_cast<float>(dx) / len * 0.5f;
                const uint32_t color = Pack(light(c.kind == 2), alpha);
                const float x0 = static_cast<float>(x + 0.5) - ax, x1 = static_cast<float>(x + 0.5) + ax;
                const float z0 = static_cast<float>(z + 0.5) - az, z1 = static_cast<float>(z + 0.5) + az;
                const float y0 = static_cast<float>(yBottom), y1 = static_cast<float>(yTop);
                const float time = static_cast<float>(gameTime & 131071) + partial;
                float uOffset = 0.0f, vOffset = 0.0f;
                if (c.kind == 1) {
                    vOffset = weather_visuals::RainScroll(gameTime, partial, x, z, random.NextFloat());
                } else {
                    uOffset = static_cast<float>(random.NextDouble() + time * 0.01 * random.NextGaussian());
                    vOffset = -(static_cast<float>(gameTime & 511) + partial) / 512.0f +
                              static_cast<float>(random.NextDouble() + time * 0.001 * random.NextGaussian());
                }
                const float vTop = static_cast<float>(yBottom) * 0.25f + vOffset;
                const float vBottom = static_cast<float>(yTop) * 0.25f + vOffset;
                const float u0 = uOffset, u1 = uOffset + 1.0f;
                std::vector<UiVertex>& vs = c.kind == 1 ? rainV : snowV;
                std::vector<uint32_t>& is = c.kind == 1 ? rainI : snowI;
                const uint32_t first = static_cast<uint32_t>(vs.size());
                vs.push_back({x0, y1, z0, color, u0, vTop});
                vs.push_back({x1, y1, z1, color, u1, vTop});
                vs.push_back({x1, y0, z1, color, u1, vBottom});
                vs.push_back({x0, y0, z0, color, u0, vBottom});
                for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u})
                    is.push_back(first + k);
            }
        }
        const auto submit = [&](const std::vector<UiVertex>& vs, const std::vector<uint32_t>& is,
                                uint32_t texture) {
            if (vs.empty())
                return;
            const uint32_t mesh = in.renderer->UiCreateFrameMesh(vs.data(), static_cast<uint32_t>(vs.size()),
                                                                 is.data(), static_cast<uint32_t>(is.size()));
            if (!mesh)
                return;
            UiDraw draw;
            draw.material = DrawMaterial::Weather;
            draw.mesh = mesh;
            draw.texture = texture;
            draw.premultiplied = false;
            draw.alphaCutoff = weather_visuals::AlphaCutoff;
            draw.blend = 1;
            draw.depth = true;
            draw.depthWrite = false;
            draw.emissive = 2;
            in.renderer->UiSubmit(UiLayer::WorldLate, draw);
        };
        submit(rainV, rainI, rainTexture);
        submit(snowV, snowI, snowTexture);
    }
}
