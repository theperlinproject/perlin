#pragma once

#include "client/systems/multiplayer/session/Views.hpp"
#include "network/java/JavaPlayState.hpp"
#include "network/java/1.20.1/Java1201.hpp"
#include "network/java/1.12.2/Java1122Chunks.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaTextures.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include "world/level/Level.hpp"

namespace perlin {
    class GameSession;
}

namespace perlin::physics::java189 {
    struct MiningConditions;
}

namespace perlin::java {
    class WorldActions {
    public:
        bool Allied(const std::string& member) const;
        java::v763::Dimension Dimension1201() const;
        float MiningProgress(uint16_t state, const physics::java189::MiningConditions& input) const;
        void SetBiomeName(uint8_t id, const std::string& name);
        std::pair<uint16_t, uint16_t> ResolveBlock1201(uint32_t state);
        bool PredictBlockState(int x, int y, int z, uint16_t wireState);
        void ApplyBlockCorrection(const java::v763::BlockCorrection& correction);
        void PredictBreak(int x, int y, int z);
        void PredictPlace(int x, int y, int z, uint16_t state);
        std::pair<std::string, std::string> TabDecoration() const;
        // RendererLivingEntity / RenderLiving / RenderArmorStand / Render.canRenderName of 1.8.9.
        std::optional<std::string> NameTag(const entity::Entity& e, bool pointed, bool withinScoreRange,
                                           bool ridden) const;
        std::vector<perlin::session::TabPlayer> TabPlayers() const;
        java::BorderBounds Border() const;
        std::map<std::string, int32_t> Statistics() const;
        std::string ServerBrand() const;
        uint64_t CameraEntity() const;
        void SetSleeping(uint64_t id, bool asleep);
        void ApplyMetadata(uint64_t eid, const std::vector<java::Metadata>& metadata);
        void QueueSkin(const std::string& uuid, const java::Textures& textures);
        void PumpSkins();
        bool ReadColumn(java::Reader& in, int x, int z, uint16_t mask, bool sky, bool full,
                        const java::v1122::Column* modern = nullptr);
        bool ReadColumn1122(java::Reader& in);
        uint16_t ResolveBlock(uint16_t state);
        void RefreshColumnBorder(int x, int z);
        void SetBlock(int x, int y, int z, uint16_t state);

    private:
        friend class perlin::GameSession;
        explicit WorldActions(GameSession& game);
        bool Predict1201(int x, int y, int z, java::v763::VerifiedBlock block);
        void PublishSkin(const std::string& uuid, const std::shared_ptr<const entity::SkinData>& skin);
        void RefreshAppearance(int x, int y, int z, JavaBlockSnapshotReader& reader);

        GameSession& game;
    };
}
