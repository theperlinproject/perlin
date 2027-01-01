#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/renderer/WeatherGeometry.hpp"

namespace perlin {
    class Level;
    class BiomeTints;

    class WeatherRenderer {
    public:
        struct In {
            RenderContext* renderer = nullptr;
            Level* level = nullptr;
            const BiomeTints* tints = nullptr;
            glm::dvec3 camera{0.0};
            float rain = 0.0f;
            float thunder = 0.0f;
            double seconds = 0.0; // Elapsed frame time for cache expiry.
            double ticks = 0.0;   // Fractional animation tick, including replay seeks.
            const uint8_t* lightmap = nullptr;
            float light = 1.0f;
            bool enabled = true;
            int radius = 10;
            int precipitationOverride = -1; // -1 = biome default, 0 = dry, 1 = rain, 2 = snow
            const Frustum* frustum = nullptr;
        };
        void Draw(const In& in);
        void Reset();
        bool BlocksRain(Level& level, uint16_t id) {
            return Blocks(level, id);
        }

    private:
        using Column = weather_visuals::Column;
        std::vector<Column> columns;
        weather_visuals::WeatherGeometry geometry;
        MeshSphere rainBounds, snowBounds;
        int refreshX = 0, refreshZ = 0, refreshRadius = 0;
        double nextRefresh = 0, lastDraw = 0;
        uint32_t rainTexture = 0, snowTexture = 0;
        std::vector<UiVertex> shownSheets;
        std::vector<SheetPiece> rainPieces, snowPieces;
        bool texturesTried = false;
        bool clientAssetsReady = false;
        uint64_t packGeneration = 0, levelGeneration = 0, climateRevision = 0;
        bool climateReady = false;
        int cachedPrecipOverride = -1;
        RenderContext* textureRenderer = nullptr;
        Level* cachedLevel = nullptr;
        std::unordered_map<uint16_t, bool> blocking;
        bool Blocks(Level& level, uint16_t id);
        void RefreshColumn(const In& in, int x, int z, int cameraY, bool java, Column& column);
        void LoadTextures(RenderContext& renderer);
    };
}
