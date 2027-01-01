#include "client/systems/renderer/WeatherRenderer.hpp"
#include "client/systems/renderer/WeatherVisuals.hpp"
#include "client/systems/renderer/WeatherClimate.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/AssetJobs.hpp"
#include "client/systems/resources/ClientAssets.hpp"
#include "util/Paths.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <limits>
#include "client/systems/gfx/Frustum.hpp"
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/gfx/Lightmap.hpp"
#include "client/systems/blocks/BiomeTints.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "world/level/Level.hpp"
#include "world/level/block/Blocks.hpp"

namespace perlin {
    namespace {
        constexpr double kRefreshSeconds = 1.2;
        constexpr double kMissingChunkAgeSeconds = 0.8;
        constexpr int kColumnsPerFrame = 48;

        uint32_t PackRGB(glm::vec3 rgb) {
            const auto q = [](float v) {
                return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            return (q(rgb.z) << 16) | (q(rgb.y) << 8) | q(rgb.x);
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
        const std::string name = BlockRegistry::Instance().Name(id);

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
            "air",       "short_grass", "tallgrass", "tall_grass", "fern",          "flower",   "poppy",
            "dandelion", "torch",       "sapling",   "vine",       "sugar_cane",    "wheat",    "rail",
            "button",    "lever",       "tripwire",  "web",        "fire",          "mushroom", "sweet_berry",
            "carpet",    "snow_layer",  "sign",      "painting",   "pressure_plate"};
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
            // Snow drifts sideways and shows each of its pieces twice.
            auto& pieces = snow ? snowPieces : rainPieces;
            pieces = weather_visuals::VisiblePieces(t.pixels, t.width, t.height, snow ? 32 : 48);
            Log("weather", "{}: {} ({}x{}, {} pieces)", name, source, t.width, t.height, pieces.size());
            return renderer.UiCreateTexture(t.width, t.height, t.pixels.data(), false, true);
        };
        rainTexture = load(false);
        snowTexture = load(true);
    }

    void WeatherRenderer::RefreshColumn(const In& in, int x, int z, int cameraY, bool java, Column& column) {
        Level& level = *in.level;
        uint8_t biome = kDefaultBiome;
        int top = Chunk::MIN_Y;
        std::optional<BiomeWeather> serverClimate;
        {
            // Never wait behind chunk decoding/commits just to draw rain.
            std::unique_lock lock(level.mutex, std::try_to_lock);
            if (!lock.owns_lock())
                return;
            const auto found = level.chunks.find({x >> 4, z >> 4});
            if (found == level.chunks.end()) {
                column.kind = Column::Dry;
                column.stamp = in.seconds - kMissingChunkAgeSeconds;
                return;
            }
            const Chunk& chunk = found->second;
            // The precipitation height is a whole-column heightmap. A roof
            // more than 40 blocks above the player still blocks rain.
            top = 1 + chunk.FindBlockBelowPure(
                          x & 15, z & 15, Chunk::MIN_Y + Chunk::HEIGHT - 1,
                          [&](uint16_t id) {
                              return Blocks(level, id);
                          },
                          true);
            biome = chunk.GetBiome(
                x & 15, std::clamp(std::max(top, cameraY), Chunk::MIN_Y, Chunk::MIN_Y + Chunk::HEIGHT - 1),
                z & 15);
            serverClimate = level.WeatherForBiomeLocked(biome);
        }
        column.top = top;
        const auto climate = ResolveWeatherClimate(serverClimate, in.tints, biome, java);
        const auto kind = in.precipitationOverride >= 0
                              ? static_cast<int8_t>(in.precipitationOverride)
                              : static_cast<int8_t>(BiomeWeatherKind(climate, std::max(top, cameraY), java));
        if (kind && kind != column.kind)
            column.motion = weather_visuals::SampleMotion(x, z, kind == Column::Snow);
        column.kind = kind;
        column.stamp = in.seconds;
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
            columns.clear();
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
        if (cachedPrecipOverride != in.precipitationOverride) {
            cachedPrecipOverride = in.precipitationOverride;
            columns.clear();
            geometry.Invalidate();
            nextRefresh = 0;
        }
        const int radius = std::clamp(in.radius, 3, weather_visuals::MaxRadius);
        const int cx = static_cast<int>(std::floor(in.camera.x)),
                  cz = static_cast<int>(std::floor(in.camera.z));
        const int camY = static_cast<int>(std::floor(in.camera.y));
        const bool java = level.JavaProtocol() != 0;
        const uint64_t revision = level.BiomeWeatherRevision();
        const bool tintsReady = in.tints && in.tints->Ready();
        if (revision != climateRevision || tintsReady != climateReady) {
            columns.clear();
            climateRevision = revision;
            climateReady = tintsReady;
        }

        int budget = kColumnsPerFrame;
        if (columns.empty() || in.seconds < lastDraw) {
            columns.assign(weather_visuals::CacheSide * weather_visuals::CacheSide, {});
            geometry.Invalidate();
            refreshRadius = 0;
        }
        lastDraw = in.seconds;
        if (refreshX != cx || refreshZ != cz || refreshRadius != radius || in.seconds >= nextRefresh) {
            refreshX = cx;
            refreshZ = cz;
            refreshRadius = radius;
            nextRefresh = std::numeric_limits<double>::max();
            // Refresh the nearest columns first; the fixed work budget keeps
            // precipitation from causing a main-thread stall after teleportation.
            const auto refreshIfDue = [&](int dx, int dz) {
                const int x = cx + dx, z = cz + dz;
                auto& column = columns[weather_visuals::ColumnIndex(x, z)];
                if (!column.assigned || column.x != x || column.z != z) {
                    geometry.Invalidate();
                    column = {};
                    column.assigned = true;
                    column.x = x;
                    column.z = z;
                }
                if (in.seconds >= column.stamp + kRefreshSeconds) {
                    --budget;
                    const int top = column.top;
                    const auto kind = column.kind;
                    RefreshColumn(in, x, z, camY, java, column);
                    if (column.top != top || column.kind != kind)
                        geometry.Invalidate();
                }
                nextRefresh = std::min(nextRefresh, column.stamp + kRefreshSeconds);
            };
            // Traverse only the perimeter of each ring, in the original row order.
            for (int ring = 1; ring <= radius && budget > 0; ++ring) {
                for (int dz = -ring; dz <= ring && budget > 0; ++dz) {
                    if (dz == -ring || dz == ring) {
                        for (int dx = -ring; dx <= ring && budget > 0; ++dx)
                            refreshIfDue(dx, dz);
                    } else {
                        refreshIfDue(-ring, dz);
                        if (budget > 0)
                            refreshIfDue(ring, dz);
                    }
                }
            }
            if (budget <= 0)
                nextRefresh = in.seconds;
        }
        const auto light = [&](bool snow) {
            if (in.lightmap) {
                constexpr int skyLight = 15;
                const int blockLight = snow ? 3 : 0;
                const auto* p = in.lightmap + (skyLight * kLightmapSize + blockLight) * 4;
                return glm::vec3(p[0], p[1], p[2]) / 255.0f;
            }
            return glm::vec3(std::clamp(in.light, 0.0f, 1.0f));
        };
        const weather_visuals::WeatherGeometry::View view{
            .cell = {cx, camY, cz},
            .radius = radius,
            .cameraX = in.camera.x,
            .cameraZ = in.camera.z,
            .rain = in.rain,
            .rainRGB = PackRGB(light(false)),
            .snowRGB = PackRGB(light(true)),
        };
        if (geometry.Update(columns, view, in.frustum ? &in.frustum->soa : nullptr, in.ticks)) {
            rainBounds = {};
            snowBounds = {};
        }
        const auto submit = [&](const std::vector<UiVertex>& vertices, uint32_t texture, MeshSphere& bounds,
                                const std::vector<SheetPiece>& pieces) {
            if (!texture || vertices.empty())
                return;
            UiDraw draw;
            draw.material = DrawMaterial::Weather;
            draw.texture = texture;
            draw.premultiplied = false;
            draw.alphaCutoff = weather_visuals::AlphaCutoff;
            constexpr uint8_t alphaBlend = 1;
            draw.blend = alphaBlend;
            draw.depth = true;
            draw.depthWrite = false;
            constexpr uint8_t fullbright = 2;
            draw.emissive = fullbright;
            // Nearly all of a sheet is empty, and the screen is covered by a dozen of them. Those close to
            // the camera reach far above and below the screen.
            shownSheets = vertices;
            if (in.frustum)
                weather_visuals::ClipSheets(shownSheets, in.frustum->planes);
            if (shownSheets.empty() ||
                in.renderer->UiSubmitSheets(UiLayer::WorldLate, draw, shownSheets, pieces))
                return;
            draw.mesh = in.renderer->UiCreateFrameQuadMesh(vertices.data(),
                                                           static_cast<uint32_t>(vertices.size()), &bounds);
            if (draw.mesh)
                in.renderer->UiSubmit(UiLayer::WorldLate, draw);
        };
        submit(geometry.Rain(), rainTexture, rainBounds, rainPieces);
        submit(geometry.Snow(), snowTexture, snowBounds, snowPieces);
    }
}
