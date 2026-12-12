#include "client/systems/multiplayer/session/LoadingProgress.hpp"

namespace perlin::session {

    bool LoadingProgress::Initialized() const {
        return initializedSent && !spawnPlacementPending.load();
    }

    int LoadingProgress::RequestedRadius() const {
        return chunkRadius;
    }

    int LoadingProgress::GrantedRadius() const {
        return grantedRadius.load();
    }

    bool LoadingProgress::HasStartPosition() const {
        return haveStartPos;
    }

    void LoadingProgress::GetStartPosition(float out[3]) const {
        out[0] = startPos[0];
        out[1] = startPos[1];
        out[2] = startPos[2];
    }

    bool LoadingProgress::HasSpawn() const {
        return gotSpawn;
    }

    int LoadingProgress::ChunksReceived() const {
        return chunksReceived;
    }

    bool LoadingProgress::HasBlockPosition() const {
        return haveBlockPos;
    }

    void LoadingProgress::GetBlockPosition(int out[3]) const {
        out[0] = lastBlockPos[0];
        out[1] = lastBlockPos[1];
        out[2] = lastBlockPos[2];
    }

    void LoadingProgress::ResetSpawn() {
        startGameSeen = false;
        spawnSeen = false;
        repeatSpawn = false;
    }
}
