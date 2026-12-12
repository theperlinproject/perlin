#include "client/systems/multiplayer/session/LocalPlayerState.hpp"

namespace perlin::session {

    float LocalPlayerState::MovementSpeedAttribute() const {
        std::lock_guard lock(attrMutex);
        const auto it = ownAttributes.find("minecraft:movement");
        return it == ownAttributes.end() ? 0.1f : it->second;
    }

    MovementAttributeState LocalPlayerState::CaptureMovementAttribute() const {
        std::lock_guard lock(attrMutex);
        return movementState;
    }

    std::array<bool, 4> LocalPlayerState::MovementAttributePresence() const {
        std::lock_guard lock(attrMutex);
        return {ownAttributes.contains("minecraft:movement"),
                ownAttributes.contains("minecraft:underwater_movement"),
                ownAttributes.contains("minecraft:lava_movement"),
                ownAttributes.contains("minecraft:air_drag_modifier")};
    }

    std::optional<proto::PlayerAttributesEntry> LocalPlayerState::MovementAttribute() const {
        std::lock_guard lock(attrMutex);
        return movementAttribute;
    }

    bool LocalPlayerState::ServerSprinting() const {
        std::lock_guard lock(attrMutex);
        return (ownFlagWords[0] & proto::FlagsMetadataFlags1::Sprinting) != 0;
    }

    bool LocalPlayerState::ServerSwimming() const {
        std::lock_guard lock(attrMutex);
        return (ownFlagWords[0] & proto::FlagsMetadataFlags1::Swimming) != 0;
    }

    std::array<float, 2> LocalPlayerState::ActorSize() const {
        std::lock_guard lock(attrMutex);
        return {ownWidth * ownScale, ownHeight * ownScale};
    }

    float LocalPlayerState::Scale() const {
        std::lock_guard lock(attrMutex);
        return ownScale;
    }

    float LocalPlayerState::UnderwaterMovementSpeedAttribute() const {
        std::lock_guard lock(attrMutex);
        const auto it = ownAttributes.find("minecraft:underwater_movement");
        return it == ownAttributes.end() ? 0.02f : it->second;
    }

    float LocalPlayerState::LavaMovementSpeedAttribute() const {
        std::lock_guard lock(attrMutex);
        const auto it = ownAttributes.find("minecraft:lava_movement");
        return it == ownAttributes.end() ? 0.02f : it->second;
    }

    std::optional<float> LocalPlayerState::AirDragAttribute() const {
        std::lock_guard lock(attrMutex);
        const auto it = ownAttributes.find("minecraft:air_drag_modifier");
        return it == ownAttributes.end() ? std::nullopt : std::optional<float>(it->second);
    }

    bool LocalPlayerState::MayFly() const {
        return mayFly;
    }

    bool LocalPlayerState::Instabuild() const {
        return instabuild;
    }

    bool LocalPlayerState::MayMine() const {
        return mayMine;
    }

    bool LocalPlayerState::IsFlying() const {
        return isFlying;
    }

    uint32_t LocalPlayerState::AbilitiesSeq() const {
        return abilitiesSeq;
    }

    bool LocalPlayerState::Invisible() const {
        std::lock_guard lock(attrMutex);
        return (ownFlagWords[0] & (1ull << 5)) != 0;
    }

    bool LocalPlayerState::Sleeping() const {
        std::lock_guard lock(attrMutex);
        return (ownFlagWords[1] & proto::FlagsMetadataFlags2::Sleeping) != 0 || (ownPlayerFlags & 2) != 0;
    }

    bool LocalPlayerState::ServerGliding() const {
        std::lock_guard<std::mutex> lk(attrMutex);
        return ((ownFlagWords[0] >> 32) & 1ull) != 0;
    }

    bool LocalPlayerState::PushTowardsClosestSpace() const {
        std::lock_guard<std::mutex> lk(attrMutex);
        return (ownFlagWords[1] & proto::FlagsMetadataFlags2::PushTowardsClosestSpace) != 0;
    }

    std::array<uint64_t, 2> LocalPlayerState::ActorFlags() const {
        std::lock_guard lock(attrMutex);
        auto flags = ownFlagWords;
        if (!ownFlagWordsKnown[0])
            flags[0] |= proto::FlagsMetadataFlags1::AffectedByGravity;
        return flags;
    }

    float LocalPlayerState::FlySpeed() const {
        return flySpeed;
    }

    float LocalPlayerState::VFlySpeed() const {
        return vFlySpeed;
    }

    float LocalPlayerState::WalkSpeed() const {
        return walkSpeed;
    }

    bool LocalPlayerState::DeathPending() const {
        std::lock_guard<std::mutex> lk(deathMutex);
        return deathPending;
    }

    std::string LocalPlayerState::DeathCause() const {
        std::lock_guard<std::mutex> lk(deathMutex);
        return deathCause;
    }

    uint32_t LocalPlayerState::HurtCount() const {
        return hurtCounter.load();
    }

    HurtSource LocalPlayerState::LatestHurtSource() const {
        std::lock_guard lock(hurtMutex);
        return hurtSource;
    }

    uint32_t LocalPlayerState::InputLocks() const {
        return inputLocks.load();
    }

    bool LocalPlayerState::IsImmobile() const {
        return immobile.load();
    }

    std::string LocalPlayerState::NameTag() const {
        std::lock_guard lock(attrMutex);
        return ownNameTag;
    }

    void LocalPlayerState::ResetAbilities() {
        mayFly = false;
        noClip = false;
        instabuild = false;
        isFlying = false;
        mayMine = true;
        flySpeed = 0.05f;
        vFlySpeed = 1.0f;
        walkSpeed = 0.1f;
        ++abilitiesSeq;
    }

    void LocalPlayerState::ResetAttributesLocked() {
        ownFlagWords = {};
        ownFlagWordsKnown = {};
        ownPlayerFlags = 0;
        inputLocks = 0;
        immobile = false;
        ownAttributes.clear();
        movementAttribute.reset();
        movementState = {};
        pendingAttributeUpdates.clear();
        freezeUpdates.clear();
        ownScale = 1.0f;
        ownWidth = 0.6f;
        ownHeight = 1.8f;
        ownNameTag.clear();
    }
}
