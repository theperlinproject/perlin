#include "client/systems/resources/Brand.hpp"
#include "util/Paths.hpp"
#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"

#include "client/systems/mods/ModManager.hpp"
#include "util/SimClock.hpp"
#include "util/GamePerformance.hpp"
#include "util/SystemInfo.hpp"
#include "client/systems/multiplayer/NbtJson.hpp"
#include "client/systems/multiplayer/PacketLog.hpp"
#include "client/systems/multiplayer/BlobCache.hpp"
#include "client/systems/multiplayer/DeviceProfile.hpp"
#include "client/systems/multiplayer/DefaultSkinGeometry.hpp"

#include "network/ClientIdentity.hpp"

#include <openssl/ec.h>
#include "network/NetherNet.hpp"
#include "util/VarInt.hpp"
#include "network/LoginClaims.hpp"
#include "network/LoginBuilder.hpp"
#include "network/Uuid.hpp"
#include "network/PacketHeader.hpp"
#include "protocol/Packets.hpp"
#include "util/Json.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "world/level/chunk/ChunkCodec.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include "network/BatchCodec.hpp"

#include <algorithm>
#include <unordered_set>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <mutex>
#include <random>
#include <set>
#include <streambuf>
#include <thread>
#include "util/Log.hpp"

namespace perlin {
    void GameSession::DropFormsForWorldChange() {
        {
            std::lock_guard<std::mutex> lk(serverUiMutex);
            pendingForms.clear();
            openBook.reset();
            javaForms.clear();
            signForms.clear();
            pendingDdui.clear();
            openDdui.clear();
            dduiState.Clear();
        }
        formClosed = true;
    }

    void GameSession::ResetWorldForDimension() {
        ClearLocalActors();
        viewRadiusChunks = 0;
        std::lock_guard commitLock(chunkCommitMutex);
        DropFormsForWorldChange();
        CancelQueuedChunkWork();
        netLevel.Clear();
        chunkLoadOrder.Synchronize(netLevel.IngestGeneration());
        chunkChanges.clear();
        blockEntities.Clear();
        {
            std::lock_guard<std::mutex> blk(blobMutex);
            blobWaits.clear();
            blobWaiters.clear();
        }
        std::lock_guard<std::mutex> lk(reqMutex);
        seenColumns.clear();
        requestedSlots.clear();
        colPending.clear();
        reqQueue = {};
        reqQueueFar = {};
        columns.clear();
        lodScanCentre[0] = lodScanCentre[1] = INT32_MIN;
        inflight.clear();
        retries.clear();
    }
}
