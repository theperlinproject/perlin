#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include <algorithm>
#include <mutex>
#include <utility>

namespace perlin {
    using namespace java_session_detail;

    void session::MovementState::DismountJava() {
        ridingUid = 0;
        ridingDriver = false;
        javaPassengerCount = 0;
        javaPassengerIndex = 0;
    }

    void GameSession::ResetJavaAttributesLocked() {
        javaPlay.movementAttribute = {};
        javaPlay.attackCooldown = {};
        javaPlay.attack1201 = {};
        playerState.ownFlagWords[0] &= ~(uint64_t(entity::flag::Gliding) | uint64_t(entity::flag::UsingItem));
        playerState.serverUsingItem = false;
        playerState.serverStoppedUsingItem = false;
    }

    void java::PlayState::ClearSkinRequests() {
        skinRequests.clear();
        skinQueue.clear();
        skinCache.clear();
    }

    void java::PlayState::ResetWorldExtras() {
        lookBlock.reset();
        recipes1122.clear();
        highlightedRecipes1122.clear();
        advancements1122.Clear();
        advancementTab1122.clear();
        recipeBookOpen1122 = false;
        recipeBookFilter1122 = false;
        lastRecipe1122.reset();
    }

    void java::PlayState::ResetMovementHistory() {
        position = {};
        sentSprint = false;
        sentSneak = false;
        sentHeldSlot = 0;
        sentViewDistance = -1;
        invulnerable = false;
    }

    void GameSession::ResetJavaConnection() {
        javaPlay.dimensions.clear();
        JavaCancelPack();
        javaPlay.modernBlocks.clear();
        javaPlay.worldKey.clear();
        javaPlay.chatHistory = {};
        javaPlay.chatSigner = {};
        javaPlay.state1201 = {};
        javaPlay.advancementTree.reset();
        javaPlay.trims = {};
        javaPlay.recipeOutputs.clear();
        javaPlay.chatPeers.clear();
        javaPlay.secureChat = false;
        javaPlay.sequence = javaPlay.playerState = javaPlay.menuState = 0;
        javaPlay.joined = false;
        javaPlay.skyLight = true;
        javaPlay.wireDimension = 0;
        ResetJavaPlayExtras(true);
        javaPlay.ClearSkinRequests();
        {
            std::lock_guard lock(blockChanges.crackMutex);
            blockChanges.crackStates.clear();
        }
        {
            std::lock_guard lock(serverUi.tabMutex);
            serverUi.tabPlayers.clear();
            serverUi.javaTabHeader.clear();
            serverUi.javaTabFooter.clear();
        }
        {
            std::lock_guard lock(playerState.attrMutex);
            ResetJavaAttributesLocked();
        }
        javaPlay.sprintState = -1;
        javaPlay.blocksKnown.fill(false);
        javaPlay.creativeSnapshot = {};
        javaPlay.commandMinecarts.clear();
        javaPlay.appearanceCache.clear();
        javaSession->ResetMovement();
        javaPlay.ResetMovementHistory();
        motionState.DismountJava();
        {
            std::lock_guard lock(worldExtraMutex);
            javaPlay.ResetWorldExtras();
        }
        javaPlay.scoreIds.clear();
        javaPlay.teamWarningAt = {};
        {
            std::lock_guard lock(serverUi.mutex);
            javaPlay.teams.Clear();
            serverUi.bossBars.clear();
            javaPlay.bossIds.clear();
            javaPlay.bossSerial = 0;
            javaPlay.displayObjectives = {};
            serverUi.objectives.clear();
            serverUi.scoreValues.clear();
            serverUi.sidebarObjective.clear();
            serverUi.scoreboardCache.Invalidate();
        }
        {
            std::lock_guard lock(statusMutex);
            javaPlay.inventory = {};
            javaPlay.inventory.hasOffhand = IsJava1122() || javaPlay.modern;
            javaPlay.creativeTabs = {};
            if (javaPlay.modern) {
                javaPlay.inventory.shieldId =
                    java::v763::ItemStack(java::v763::ItemId("minecraft:shield"), 1).id;
                javaPlay.inventory.takeCraftingResult = java::v763::TakeCraftingResult;
            }
            javaPlay.cooldowns1122.clear();
            javaPlay.slotViewCache = {};
            ResetJavaWindowLocked();
            javaPlay.serverClosed = false;
        }
    }

    void GameSession::ResetJavaPlayExtras(bool newConnection) {
        javaPlay.cameraEntity = 0;
        SetJavaSleeping(motionState.runtimeId, false);
        for (const auto& [eid, at] : javaPlay.lightning)
            entities.RemoveRuntime(eid);
        javaPlay.lightning.clear();
        std::lock_guard lock(worldExtraMutex);
        javaPlay.border = {};
        javaPlay.combat = {};
        javaPlay.attachedRockets.clear();
        javaPlay.completion.reset();
        javaPlay.completionPending.reset();
        if (newConnection) {
            javaPlay.plugins = {};
            javaPlay.statistics.clear();
            serverUi.maps.clear();
        }
    }
    void GameSession::SetJavaSleeping(uint64_t eid, bool asleep) {
        if (eid == motionState.runtimeId) {
            std::lock_guard lock(playerState.attrMutex);
            const auto flag = proto::FlagsMetadataFlags2::Sleeping;
            if (asleep)
                playerState.ownFlagWords[1] |= flag;
            else
                playerState.ownFlagWords[1] &= ~static_cast<uint64_t>(flag);
            playerState.ownFlagWordsKnown[1] = true;
        }
        entities.SetSleeping(eid, asleep, true);
    }
    bool GameSession::SendStopSleeping() {
        if (!IsJava())
            return SendPlayerAction(6, 0, 0, 0, 0);
        java::Writer p;
        p.Var(static_cast<uint32_t>(motionState.runtimeId));
        p.Var(2);
        p.Var(0);
        return SendJava(0x0b, p);
    }
    bool GameSession::RequestJavaCompletion(const std::string& text) {
        if (!IsJava() || !Initialized() || text.empty() || text.size() > 1024)
            return false;
        {
            std::lock_guard lock(worldExtraMutex);
            if (javaPlay.completionPending)
                return false;
            javaPlay.completionPending = text;
            javaPlay.completion.reset();
        }
        if (javaPlay.modern) {
            java::Writer request;
            request.Var(++javaPlay.completionId);
            request.String(text);

            if (JavaTransport() && JavaTransport()->Send(0x09, request.bytes))
                return true;

            std::lock_guard lock(worldExtraMutex);
            javaPlay.completionPending.reset();
            return false;
        }

        std::optional<std::array<int, 3>> block;
        {
            std::lock_guard lock(worldExtraMutex);
            block = javaPlay.lookBlock;
        }
        java::Writer p;
        p.String(text);
        p.U8(block ? 1 : 0);
        if (block)
            p.Position((*block)[0], (*block)[1], (*block)[2]);
        if (SendJava(0x14, p))
            return true;
        std::lock_guard lock(worldExtraMutex);
        javaPlay.completionPending.reset();
        return false;
    }
    std::optional<std::pair<std::string, std::vector<std::string>>> GameSession::TakeJavaCompletion() {
        std::lock_guard lock(worldExtraMutex);
        auto result = std::move(javaPlay.completion);
        javaPlay.completion.reset();
        return result;
    }
    bool GameSession::RequestJavaStatistics() {
        if (!IsJava() || !javaPlay.modern || !Initialized())
            return false;

        java::Writer request;
        request.Var(1);
        return SendJava(0x16, request);
    }
    // PlayerCapabilities follow the game type (WorldSettings.GameType.configurePlayerCapabilities).
    void GameSession::JavaApplyGameType(int type) {
        playerState.gameType = type;
        ApplyGameTypeAbilities(type);
        if (type == 1) {
            javaPlay.invulnerable = true;
        } else if (type == 6) {
            playerState.mayFly = true;
            playerState.isFlying = true;
            playerState.noClip = true;
            playerState.instabuild = false;
            javaPlay.invulnerable = true;
        } else {
            javaPlay.invulnerable = false;
        }
        ++playerState.abilitiesSeq;
    }

}
