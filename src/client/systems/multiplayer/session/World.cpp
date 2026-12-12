#include "client/systems/multiplayer/GameSession.hpp"
#include <mutex>

namespace perlin {

    // The commit lock excludes publication of chunks decoded for the previous level.
    void GameSession::ResetChunkTracking() {
        chunkPipeline.loadOrder.Synchronize(netLevel.IngestGeneration());
        chunkPipeline.changes.clear();
    }

    void GameSession::AdoptWorld(GameSession& source) {
        if (&source == this)
            return;

        source.WaitChunkWorkIdle();
        std::scoped_lock lock(chunkPipeline.commitMutex, source.chunkPipeline.commitMutex);
        chunkPipeline.CancelQueuedWork();
        source.chunkPipeline.CancelQueuedWork();

        netLevel.TakeFrom(source.netLevel);
        blockEntities.TakeFrom(source.blockEntities);
        ResetChunkTracking();
        source.ResetChunkTracking();
    }

    void GameSession::WaitChunkWorkIdle() {
        chunkPipeline.WaitUntilIdle();
    }

    bool GameSession::ChunkWorkIdle() {
        return chunkPipeline.Idle();
    }

    void GameSession::ReplayEpoch(int64_t epoch) {
        if (epoch == netLevel.Epoch())
            return;
        WaitChunkWorkIdle();
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        netLevel.SetEpoch(epoch);
    }

    bool GameSession::ReplayCanRewind(int64_t epoch) const {
        return netLevel.CanRewindTo(epoch);
    }

    bool GameSession::ReplayRewindWorld(int64_t epoch) {
        WaitChunkWorkIdle();
        std::lock_guard lock(chunkPipeline.commitMutex);
        if (!chunkPipeline.Rewind(netLevel, epoch))
            return false;
        ResetChunkTracking();
        chunkPipeline.completionCv.notify_all();
        return true;
    }

    void GameSession::DropFormsForWorldChange() {
        std::lock_guard lock(serverUi.mutex);
        serverUi.CloseFormsLocked();
        serverUi.openBook.reset();
        javaPlay.forms.clear();
        serverUi.signForms.clear();
        serverUi.pendingDdui.clear();
        serverUi.openDdui.clear();
        serverUi.dduiState.Clear();
    }

    void GameSession::ResetWorldForDimension() {
        ClearLocalActors();
        loadProgress.viewRadiusChunks = 0;
        std::lock_guard commitLock(chunkPipeline.commitMutex);
        DropFormsForWorldChange();
        chunkPipeline.CancelQueuedWork();
        netLevel.Clear();
        ResetChunkTracking();
        blockEntities.Clear();
        chunkPipeline.ClearBlobWaits();

        std::lock_guard requestLock(loadProgress.reqMutex);
        loadProgress.seenColumns.clear();
        chunkPipeline.ClearColumns();
    }

}
