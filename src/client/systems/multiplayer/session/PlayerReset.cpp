#include "client/systems/multiplayer/GameSession.hpp"
#include <mutex>

namespace perlin {
    void session::LocalPlayerState::ResetAbilities() {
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

    void session::LocalPlayerState::ResetAttributesLocked() {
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

    void GameSession::ResetLocalPlayer() {
        playerState.ResetAbilities();
        {
            std::lock_guard lock(playerState.attrMutex);
            playerState.ResetAttributesLocked();
            motionState.ownSeatOffset.reset();
        }
        playerState.chargedItemUseReset = false;
        playerState.serverUsingItem = false;
        playerState.serverStoppedUsingItem = false;
    }

    void GameSession::ResetActiveEffectsLocked() {
        playerState.activeEffects.clear();
        playerState.pendingMovementEffects.clear();
        playerState.pendingEffectUpdates.clear();
        motionState.serverMotions.clear();
    }

    void session::InventoryState::ResetRevisions() {
        ++itemStateRevision;
        itemSlotRevisions.fill(0);
        itemCooldownRevisions.clear();
    }

    void GameSession::ResetSessionItemsLocked() {
        inventoryState.ResetRevisions();
        inventoryState.itemCooldowns.Clear();
        ResetContainerStateLocked();
        ForgetInventoryRequestsLocked(false);
    }

    void GameSession::ResetCreativeCatalogLocked() {
        inventoryState.recipeUnlocks.Clear();
        creative.groups.clear();
        creative.items.clear();
        ++creative.version;
        inventoryState.creativeRaw.clear();
    }

}
