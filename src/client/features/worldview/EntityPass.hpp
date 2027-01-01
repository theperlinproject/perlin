#pragma once
#include <array>
#include "client/features/debug/DebugOverlay.hpp"
#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/features/mods/ModHost.hpp"
#include "client/features/replay/Studio.hpp"
#include "client/features/worldview/ActorSight.hpp"
#include "client/features/worldview/Stage.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/screen/ScreenHost.hpp"
#include "client/systems/audio/SoundSystem.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/particle/DataParticles.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "client/systems/renderer/DynamicLights.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/renderer/LightBandCache.hpp"
#include "client/systems/renderer/WeatherRenderer.hpp"
#include "client/systems/replay/ReplayController.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "world/level/block/BlockPalette.hpp"

namespace perlin::worldview {
    class EntityPass {
    public:
        struct Deps {
            BlockPalette& blockPalette;
            ui::UiAssets& uiAssets;
            ServerPacks& serverPacks;
            debug::Overlay& debugOverlay;
            interaction::Player& interaction;
            LightBandCache& lightCache;
            ModHost& modHost;
            replay::Studio& replayStudio;
            Options& options;
            HandRenderer& handRenderer;
            entity::EntityRenderer& entityRenderer;
            WeatherRenderer& weather;
            particle::ParticleSystem& particles;
            particle::DataParticles& dataParticles;
            const Level*& particleLevel;
            audio::SoundSystem& sounds;
            Camera& camera;
            LocalPlayer& player;
            replay::ReplayController& replayCtl;
        };

        explicit EntityPass(Deps deps);
        EntityPass(const EntityPass&) = delete;
        EntityPass& operator=(const EntityPass&) = delete;

        void RenderEntities(FrameContext& f, const Stage& stage);
        // What the local player does this frame, for the world and for the dolls that show them.
        void describeOwnPlayer(const FrameContext& f, entity::EntityRenderer::FrameIn& ein) const;

    private:
        struct EntityLightEntry {
            int x = 0, y = 0, z = 0;
            std::chrono::steady_clock::time_point at;
            glm::vec3 colour{1.0f};
            int sky = 0, block = 0;
        };

        std::vector<entity::Entity>& CollectFrameEntities(FrameContext& f, const Stage& stage);
        void FilterEntitiesForReplay(std::vector<entity::Entity>& entities);
        entity::EntityRenderer::FrameIn BuildEntityFrameIn(FrameContext& f, const Stage& stage,
                                                           bool firstPerson);
        void AttachBlockCracks(FrameContext& f, const Stage& stage, entity::EntityRenderer::FrameIn& ein);
        void AttachEntityLighting(FrameContext& f, const Stage& stage, Level& entityLevel,
                                  entity::EntityRenderer::FrameIn& ein);
        void AttachSight(const FrameContext& f, const Stage& stage, const Level& entityLevel,
                         entity::EntityRenderer::FrameIn& ein);
        void RenderBlockEntityPass(FrameContext& f, const Stage& stage, const Level& entityLevel,
                                   const entity::EntityRenderer::FrameIn& ein);
        void TickParticles(FrameContext& f, const Stage& stage, Level& entityLevel,
                           entity::EntityRenderer::FrameIn& ein, const std::vector<entity::Entity>& entities);
        void RenderWeather(FrameContext& f, const Stage& stage);

        BlockPalette& blockPalette;
        ui::UiAssets& uiAssets;
        ServerPacks& serverPacks;
        debug::Overlay& debugOverlay;
        interaction::Player& interaction;
        LightBandCache& lightCache;
        ModHost& modHost;
        replay::Studio& replayStudio;
        Options& options;
        HandRenderer& handRenderer;
        entity::EntityRenderer& entityRenderer;
        WeatherRenderer& weather;
        particle::ParticleSystem& particles;
        particle::DataParticles& dataParticles;
        const Level*& particleLevel;
        audio::SoundSystem& sounds;
        Camera& camera;
        LocalPlayer& player;
        replay::ReplayController& replayCtl;

        ActorSight<mods::cull::Blocks> sight;
        // Four candidates per bucket bound lookup and eviction work on moving crowds.
        std::vector<std::array<EntityLightEntry, 4>> entityLight{1024};
        struct GroundSample {
            uint64_t revision = 0;
            int x = 0, y = 0, z = 0, top = 0;
            bool valid = false;
        };
        std::vector<GroundSample> groundSamples{1024};
        const Level* entityLightOwner = nullptr;
        uint64_t entityLightEpoch = 0;
        bool bedrockEntityLighting = false;
        struct Rocket {
            glm::dvec3 at, velocity;
        };
        Rocket TrailOf(const entity::Entity& rocket, const std::vector<entity::Entity>& entities,
                       GameSession* live) const;
        std::vector<Rocket> rockets;
        std::vector<particle::Quad> particleQuads;
        std::vector<entity::EntityRenderer::FrameIn::FireSprite> fireSprites;
        std::vector<SpecialBlock> specialBlocks;
        std::vector<entity::BlockEntityDraw> blockEntityDraws;
        BeaconShapes beacons;
        std::vector<int8_t> solidById;
        bool bedrockParticles = false, bedrockTotem = false;
        std::chrono::steady_clock::time_point dataParticleCheck{};
        double nextRainSound = 0.0;
    };
}
