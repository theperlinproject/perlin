#pragma once
#include "client/systems/multiplayer/session/Views.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace perlin::session {
    struct LocalPlayerState {
        void ResetAbilities();
        void ResetAttributesLocked();

        std::atomic<uint32_t> inputLocks{0};
        std::atomic<bool> immobile{false};

        mutable std::mutex deathMutex;
        std::string deathCause;
        bool deathPending = false;

        mutable std::mutex attrMutex;
        std::map<std::string, float> ownAttributes;
        std::array<uint64_t, 2> ownFlagWords{};
        std::array<bool, 2> ownFlagWordsKnown{};
        std::optional<proto::PlayerAttributesEntry> movementAttribute;
        MovementAttributeState movementState;
        std::vector<AttributeUpdate> pendingAttributeUpdates;
        std::vector<FreezeUpdate> freezeUpdates;

        int64_t ownPlayerFlags = 0;
        float ownScale = 1.0f, ownWidth = 0.6f, ownHeight = 1.8f;
        int predictionSyncCountdown = -1;

        bool mayFly = false;
        bool noClip = false;
        bool instabuild = false;
        bool mayMine = true;
        std::atomic<bool> chargedItemUseReset{false};
        std::atomic<bool> serverUsingItem{false};
        std::atomic<bool> serverStoppedUsingItem{false};
        std::atomic<int> gameType{0};
        bool isFlying = false;
        uint32_t abilitiesSeq = 0;
        float flySpeed = 0.05f;
        float vFlySpeed = 1.0f;
        float walkSpeed = 0.1f;

        std::atomic<uint32_t> hurtCounter{0};
        float lastHealth = -1.0f;
        std::chrono::steady_clock::time_point lastHurtAt;

        mutable std::mutex hurtMutex;
        HurtSource hurtSource;
        float knockX = 0, knockZ = 0;
        std::chrono::steady_clock::time_point knockAt;

        Vitals vitals;

        std::string ownNameTag;

        struct ActiveEffect {
            int id = 0;
            int amplifier = 0;
            int32_t duration = 0;
            uint64_t appliedTick = 0;
            bool ambient = false, particles = true;
        };
        std::vector<ActiveEffect> activeEffects;
        std::vector<EffectUpdate> pendingEffectUpdates;
        std::vector<ServerMovementEffect> pendingMovementEffects;
    };
}
