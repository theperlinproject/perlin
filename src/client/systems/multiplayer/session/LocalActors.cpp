#include "client/systems/multiplayer/GameSession.hpp"
#include <atomic>
#include <mutex>

namespace perlin {
    void GameSession::RecordLocalActor(uint64_t id, bool removed, const entity::LocalActor& actor) {
        if (!observers.tapActive.load(std::memory_order_acquire))
            return;
        const auto data = entity::EncodeLocalActor(id, removed, actor);
        std::lock_guard lock(observers.tapMutex);
        if (observers.recordTap)
            observers.recordTap(0, entity::kLocalActorRecord, data);
    }

    void GameSession::InjectIncoming(uint32_t id, const std::vector<uint8_t>& body) {
        if (id != entity::kLocalActorRecord) {
            bedrockSession.DispatchPacket(id, body, true);
            return;
        }
        if (!IsReplay())
            return;
        uint64_t actorId = 0;
        bool removed = false;
        entity::LocalActor actor;
        if (!entity::DecodeLocalActor(body, actorId, removed, actor))
            return;
        std::lock_guard lock(localActorMutex);
        if (removed) {
            entities.RemoveLocalActor(actorId);
            localActors.erase(actorId);
        } else if ((localActors.contains(actorId) || localActors.size() < entity::kLocalActorLimit) &&
                   entities.UpsertLocalActor(actorId, actor))
            localActors[actorId] = {"", std::move(actor)};
    }

    uint64_t GameSession::SpawnLocalActor(const std::string& owner, const entity::LocalActor& actor) {
        if (owner.empty() || !entity::ValidLocalActor(actor) || GetState() != State::InGame)
            return 0;
        std::lock_guard lock(localActorMutex);
        if (localActors.size() >= entity::kLocalActorLimit)
            return 0;
        static std::atomic<uint64_t> next{entity::kLocalActorIdBase};
        for (int attempt = 0; attempt < 1024; ++attempt) {
            const uint64_t id = next.fetch_add(1);
            if (!entity::IsLocalActorId(id))
                return 0;
            if (id == motionState.RuntimeId() || localActors.contains(id))
                continue;
            if (!entities.UpsertLocalActor(id, actor))
                continue;
            localActors.emplace(id, OwnedLocalActor{owner, actor});
            RecordLocalActor(id, false, actor);
            return id;
        }
        return 0;
    }
    bool GameSession::UpdateLocalActor(const std::string& owner, uint64_t id,
                                       const entity::LocalActor& actor) {
        if (!entity::ValidLocalActor(actor))
            return false;
        std::lock_guard lock(localActorMutex);
        auto it = localActors.find(id);
        if (it == localActors.end() || it->second.owner != owner || owner.empty() ||
            !entities.UpsertLocalActor(id, actor))
            return false;
        it->second.actor = actor;
        RecordLocalActor(id, false, actor);
        return true;
    }
    bool GameSession::RemoveLocalActor(const std::string& owner, uint64_t id) {
        std::lock_guard lock(localActorMutex);
        auto it = localActors.find(id);
        if (it == localActors.end() || it->second.owner != owner || owner.empty())
            return false;
        entities.RemoveLocalActor(id);
        localActors.erase(it);
        RecordLocalActor(id, true);
        return true;
    }
    std::vector<std::pair<uint64_t, entity::LocalActor>>
    GameSession::LocalActors(const std::string& owner) const {
        std::lock_guard lock(localActorMutex);
        std::vector<std::pair<uint64_t, entity::LocalActor>> out;
        for (const auto& [id, a] : localActors)
            if (!owner.empty() && a.owner == owner)
                out.emplace_back(id, a.actor);
        return out;
    }
    std::optional<entity::LocalActor> GameSession::FindLocalActor(const std::string& owner,
                                                                  uint64_t id) const {
        std::lock_guard lock(localActorMutex);
        const auto it = localActors.find(id);
        if (owner.empty() || it == localActors.end() || it->second.owner != owner)
            return std::nullopt;
        return it->second.actor;
    }
    void GameSession::SweepLocalActors(const std::set<std::string>& running) {
        std::lock_guard lock(localActorMutex);
        for (auto it = localActors.begin(); it != localActors.end();) {
            if (it->second.owner.empty() || running.contains(it->second.owner)) {
                ++it;
                continue;
            }
            entities.RemoveLocalActor(it->first);
            RecordLocalActor(it->first, true);
            it = localActors.erase(it);
        }
    }
    void GameSession::ClearLocalActors() {
        std::lock_guard lock(localActorMutex);
        for (const auto& [id, actor] : localActors) {
            entities.RemoveLocalActor(id);
            RecordLocalActor(id, true);
        }
        localActors.clear();
    }

}
