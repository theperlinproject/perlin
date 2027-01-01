#pragma once
#include "client/systems/blocks/BlockEntities.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/gfx/Lightmap.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/renderer/chunk/BlockPicture.hpp"
#include "client/ui/UiBackend.hpp"
#include "client/ui/WorldVolume.hpp"
#include "world/movement/ShulkerLid.hpp"

#include <glm/glm.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::screen {
    // Draws the parts of the world that packs show in their menus. The game does the same: it takes the
    // blocks and actors that stand in a place of the server's world, there is no file with a structure.
    class WorldVolumeView {
    public:
        using Clock = std::chrono::steady_clock;

        // What exists while the interface is drawn.
        struct Frame {
            RenderContext& renderer;
            const LevelRenderer& levelRenderer;
            entity::EntityRenderer& entityRenderer;
            Level& level;
            const BlockEntityStore& blockEntities;
            physics::ShulkerLidRules shulkerLid;
            std::span<const entity::Entity> actors;
            const entity::Entity* self = nullptr;
            const uint8_t* lightmap = nullptr;
            entity::EntityRenderer::FrameIn actorFrame;
            Clock::time_point now;
            int width = 0, height = 0;
        };

        void Paint(Frame& frame, const ui::UiBackend::VolumeDraw& draw);
        // Frees what no menu shows any more.
        void EndFrame(RenderContext& renderer, Clock::time_point now);

    private:
        struct Shown {
            ui::WorldVolume volume;
            uint64_t state = 0; // of the level and the block textures when the picture was taken
            bool taken = false;
            BlockPicture picture;
            BlockSheet sheet;
            float pixelsPerBlock = 0;
            std::array<uint8_t, kLightmapBytes> lightmap{};
            uint32_t mesh = 0, texture = 0;
            Clock::time_point drawnAt{}, checkedAt{}, animatedAt{};
        };

        Shown* Find(const ui::WorldVolume& volume);
        void Update(Shown& shown, Frame& frame, float pixelsPerBlock);
        void MakeSheet(Shown& shown, Frame& frame, float pixelsPerBlock);
        static void DrawTiles(const Shown& shown, const BlockLibrary& library, BlockSheet& sheet);
        static void Upload(Shown& shown, Frame& frame);
        static void Free(Shown& shown, RenderContext& renderer);
        void PaintActors(const ui::WorldVolume& volume, Frame& frame,
                         const entity::EntityRenderer::MenuScene& scene);

        std::vector<Shown> volumes;
        // Of this frame. A pack can ask for as many as it wants.
        int painted = 0, taken = 0, actorsLeft = 0;
        std::vector<entity::BlockEntityDraw> blockEntityDraws;
    };
}
