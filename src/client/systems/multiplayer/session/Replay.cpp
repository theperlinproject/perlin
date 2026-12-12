#include "client/systems/multiplayer/GameSession.hpp"
#include "util/Log.hpp"
#include <algorithm>
#include <mutex>

namespace perlin {
    using namespace proto;
    void GameSession::BeginReplayMode(const std::string& name, uint64_t localRuntimeId, int protocol) {
        cameraEffects.Reset();
        ResetLocalPlayer();
        {
            std::lock_guard lock(statusMutex);
            ResetSessionItemsLocked();
        }
        observers.replayMode = true;
        playerName = name;
        motionState.runtimeId = localRuntimeId;
        connectionState.serverProtocol = protocol;
        connectionState.shieldItemId = -1;
        net::context::SetProtocol(protocol);
        state = State::InGame;
        netLevel.EnableUndo(static_cast<size_t>(768) << 20);
    }

    bool GameSession::IsReplay() const {
        return observers.replayMode;
    }

    void GameSession::ReplaySelectSlot(int slot) {
        std::lock_guard lock(statusMutex);
        inventory.selected = std::clamp(slot, 0, 8);
    }

    void GameSession::TakeReplayClientEvents(std::vector<ReplayClientEvent>& out) {
        out.insert(out.end(), observers.replayClientEvents.begin(), observers.replayClientEvents.end());
        observers.replayClientEvents.clear();
    }

    void GameSession::InjectClientPacket(uint32_t id, const std::vector<uint8_t>& body) {
        const net::context::ScopedSettings codecScope(PacketCodecSettings());
        if (!observers.replayMode)
            return;
        if (!observers.replayClientReady) {
            observers.replayClientReady = true;
            observers.replayClientDispatcher.On<AnimatePacket>([this](const AnimatePacket& p) {
                if (p.actionId != AnimatePacketActionId::SwingArm)
                    return;
                ReplayClientEvent e;
                e.kind = ReplayClientEvent::Kind::Swing;
                observers.replayClientEvents.push_back(e);
            });
            observers.replayClientDispatcher.On<MobEquipmentPacket>([this](const MobEquipmentPacket& p) {
                ReplayClientEvent e;
                e.kind = ReplayClientEvent::Kind::Hotbar;
                e.slot = p.selectedSlot;
                observers.replayClientEvents.push_back(e);
            });
            observers.replayClientDispatcher.On<PlayerActionPacket>([this](const PlayerActionPacket& p) {
                ReplayClientEvent e;
                e.kind = ReplayClientEvent::Kind::BlockAction;
                e.action = static_cast<uint32_t>(p.action);
                e.x = p.position.x;
                e.y = p.position.y;
                e.z = p.position.z;
                e.face = p.face;
                observers.replayClientEvents.push_back(e);
            });
            observers.replayClientDispatcher.On<PlayerAuthInputPacket>([this](const auto& p) {
                const auto each = [&](const auto& list) {
                    for (const auto& a : list) {
                        ReplayClientEvent e;
                        e.kind = ReplayClientEvent::Kind::BlockAction;
                        e.action = static_cast<uint32_t>(a.action);
                        e.x = a.position.x;
                        e.y = a.position.y;
                        e.z = a.position.z;
                        e.face = a.face;
                        observers.replayClientEvents.push_back(e);
                    }
                };
                if constexpr (requires { p.blockAction.has_value(); }) {
                    if (p.blockAction.has_value())
                        each(*p.blockAction);
                } else {
                    each(p.blockAction);
                }
            });
        }
        observers.replayClientDispatcher.Dispatch(id, body.data(), body.size());
    }

    void GameSession::SetPacketHandler(PacketHandler h) {
        observers.onPacket = std::move(h);
    }

    void GameSession::SetDroppedPackets(std::vector<uint32_t> ids) {
        std::lock_guard<std::mutex> lk(observers.dropMutex);
        observers.dropped.assign(ids.begin(), ids.end());
        observers.dropActive.store(!observers.dropped.empty(), std::memory_order_release);
    }

    std::vector<std::pair<uint32_t, uint32_t>> GameSession::PacketCounts() {
        const auto counts = networkStats.PacketCounts();
        std::vector<std::pair<uint32_t, uint32_t>> out;
        out.reserve(counts.size());
        for (const auto& [id, count] : counts)
            out.emplace_back(id, static_cast<uint32_t>(count));
        return out;
    }

    bool GameSession::SendRaw(uint32_t id, const std::vector<uint8_t>& body) {
        const net::context::ScopedSettings codecScope(PacketCodecSettings());
        return bedrockSession.Transmit(id, body, true);
    }

    void GameSession::SetDroppedOutgoing(std::vector<uint32_t> ids) {
        std::lock_guard<std::mutex> lk(observers.dropMutex);
        observers.droppedOut.assign(ids.begin(), ids.end());
        observers.dropOutActive.store(!observers.droppedOut.empty(), std::memory_order_release);
    }

    void GameSession::SetRecordTap(RecordTap t) {
        std::lock_guard<std::mutex> lk(observers.tapMutex);
        observers.recordTap = std::move(t);
        observers.tapActive.store(static_cast<bool>(observers.recordTap), std::memory_order_release);
    }

    void GameSession::SetSentTap(SentTap t) {
        std::lock_guard<std::mutex> lk(observers.tapMutex);
        observers.sentTap = std::move(t);
        observers.sentTapActive.store(static_cast<bool>(observers.sentTap), std::memory_order_release);
    }
}
