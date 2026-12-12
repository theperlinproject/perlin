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
    using namespace batchcodec;

    void GameSession::RecordLocalActor(uint64_t id, bool removed, const entity::LocalActor& actor) {
        if (!tapActive.load(std::memory_order_acquire))
            return;
        const auto data = entity::EncodeLocalActor(id, removed, actor);
        std::lock_guard lock(tapMutex);
        if (recordTap)
            recordTap(0, entity::kLocalActorRecord, data);
    }

    void GameSession::InjectIncoming(uint32_t id, const std::vector<uint8_t>& body) {
        if (id != entity::kLocalActorRecord) {
            OnGamePacket(id, body, true);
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
            if (id == GetRuntimeId() || localActors.contains(id))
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

    void GameSession::PushChat(const std::string& line) {
        std::lock_guard lock(chatMutex);
        if (chatInbox.size() < 256)
            chatInbox.push_back({line, {}});
    }

    void GameSession::PushSound(SoundRequest request) {
        std::lock_guard lock(soundMutex);
        if (soundInbox.size() < 256)
            soundInbox.push_back(std::move(request));
    }

    std::vector<GameSession::SoundRequest> GameSession::TakeSounds() {
        std::lock_guard lock(soundMutex);
        std::vector<SoundRequest> out;
        out.swap(soundInbox);
        return out;
    }

    void GameSession::PushParticle(ParticleEvent event) {
        std::lock_guard lock(particleMutex);
        if (particleInbox.size() < 512)
            particleInbox.push_back(std::move(event));
    }

    std::vector<GameSession::ParticleEvent> GameSession::TakeParticles() {
        std::lock_guard lock(particleMutex);
        std::vector<ParticleEvent> out;
        out.swap(particleInbox);
        return out;
    }

    void GameSession::PushJavaChat(java::RichChat line) {
        std::lock_guard lock(chatMutex);
        if (chatInbox.size() < 256)
            chatInbox.push_back(std::move(line));
    }
    std::vector<java::RichChat> GameSession::TakeChat() {
        std::lock_guard lock(chatMutex);
        std::vector<java::RichChat> out;
        out.swap(chatInbox);
        return out;
    }

    bool GameSession::SendChat(const std::string& message) {
        if (IsJava()) {
            const auto text = java::OutgoingChat(message, javaModern ? 256 : 100);
            if (!text)
                return false;
            java::Writer p;
            p.String(*text);
            return SendJava(0x01, p);
        }
        proto::TextPacket p;
        p.category = proto::TextPacketCategory::Authored;
        p.type = proto::TextPacketType::Chat;
        p.sourceName = playerName;
        p.message = message;
        Log("bedrock", "chat> {}", message);
        return Send(p);
    }

    bool GameSession::SendLatencyReply(uint64_t timestamp) {
        proto::NetworkStackLatencyPacket p;
        // The native reader converts milliseconds to nanoseconds in an unsigned
        // 64-bit value. The reply writes that value and keeps the server flag.
        p.timestamp = timestamp * uint64_t{1'000'000};
        p.needsResponse = 1;
        ++latencyRequests;
        if (Send(p)) {
            ++latencyReplies;
            return true;
        }
        ++latencyReplyFailures;
        return false;
    }

    bool GameSession::SendScriptMessage(const std::string& id, const std::string& data) {
        if (IsJava()) {
            if (!id.starts_with("perlin:") || id.size() <= 7 || id.size() > 20 || data.size() > 32767)
                return false;
            java::Writer msg;
            msg.String(id);
            msg.Raw(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(data.data()), data.size()));
            return SendJava(0x17, msg);
        }
        proto::ScriptMessagePacket p;
        p.messageId = id;
        p.data = data;
        return Send(p);
    }

    bool GameSession::SendCommand(const std::string& command) {
        if (IsJava())
            return SendChat(command.starts_with('/') ? command : "/" + command);
        proto::CommandRequestPacket p;
        p.command = !command.empty() && command[0] == '/' ? command : "/" + command;
        p.origin.type = "player";
        p.origin.uuid = net::RandomUuidV4();
        p.origin.requestId = std::string();
        p.origin.playerEntityId = 0;
        p.internal = false;
        p.version = "latest";
        Log("bedrock", "command> {}", command);
        return Send(p);
    }

    bool GameSession::SendSettingsCommand(const std::string& command) {
        proto::SettingsCommandPacket p;
        p.commandLine = !command.empty() && command[0] == '/' ? command : "/" + command;
        p.suppressOutput = false;
        Log("bedrock", "settings command> {}", command);
        return Send(p);
    }

    bool GameSession::SendSkinUpdate() {
        if (!skin.hasSkin() && !skin.hasCape())
            return false;
        proto::PlayerSkinPacket p;
        std::string hex;
        for (char c : playerUuid)
            if (c != '-')
                hex += c;
        for (size_t i = 0; i < 16 && i * 2 + 1 < hex.size(); i++)
            p.uuid.bytes[i] = static_cast<uint8_t>(std::stoi(hex.substr(i * 2, 2), nullptr, 16));
        const std::string skinId = brand::MarkSkinId(skin.skinId);
        p.skin.skinId = skinId;
        p.skin.fullSkinId = skinId;
        if (skin.hasSkin()) {
            p.skin.skinData.width = skin.skinWidth;
            p.skin.skinData.height = skin.skinHeight;
            p.skin.skinData.data = skin.skinRgba;
        }
        if (skin.hasCape()) {
            p.skin.capeData.width = skin.capeWidth;
            p.skin.capeData.height = skin.capeHeight;
            p.skin.capeData.data = skin.capeRgba;
            p.skin.capeId = skin.capeId;
            p.skin.capeOnClassic = true;
        }
        const char* geometry = skin.slimArms ? "geometry.humanoid.customSlim" : "geometry.humanoid.custom";
        p.skin.skinResourcePack = std::string("{\"geometry\":{\"default\":\"") + geometry + "\"}}";
        p.skin.armSize = skin.slimArms ? proto::SkinArmSize::Slim : proto::SkinArmSize::Wide;
        p.skin.geometryData = B64UrlDecode(kDefaultSkinGeometryB64);
        p.skin.geometryDataVersion = "0.0.0";
        p.skin.animationData = std::string();
        p.skin.skinColor = static_cast<int32_t>(0xffb37b62u);
        p.skin.premium = false;
        p.skin.persona = false;
        p.skin.primaryUser = true;
        p.skin.trusted = "true";
        p.oldSkinName = lastSentSkinName;
        lastSentSkinName = skinId;
        p.skinName = skinId;
        return Send(p);
    }

    void GameSession::NoteTime(int64_t v) {
        std::lock_guard<std::mutex> lk(timeMutex);
        timeTotal = v >= 0 ? v : ((v % 24000) + 24000) % 24000;
        timeAt = SimClock::Now();
    }

    void GameSession::NoteClock(int64_t time, bool paused) {
        std::lock_guard<std::mutex> lk(timeMutex);
        timeTotal = time;
        clockPaused = paused;
        timeAt = SimClock::Now();
    }

    void GameSession::SetEmbeddedPaused(bool paused) {
        std::lock_guard<std::mutex> lk(timeMutex);
        if (embeddedPaused == paused)
            return;
        const auto now = SimClock::Now();
        if (timeTotal >= 0 && dayCycleRunning && !clockPaused && !embeddedPaused &&
            timeAt.time_since_epoch().count() != 0)
            timeTotal += std::chrono::duration_cast<std::chrono::milliseconds>(now - timeAt).count() / 50;
        timeAt = now;
        embeddedPaused = paused;
    }

    void GameSession::SetDayCycle(bool running) {
        std::lock_guard<std::mutex> lk(timeMutex);
        const auto now = SimClock::Now();
        if (timeTotal >= 0 && dayCycleRunning && !clockPaused && !embeddedPaused && timeAt.time_since_epoch().count() != 0)
            timeTotal += std::chrono::duration_cast<std::chrono::milliseconds>(now - timeAt).count() / 50;
        timeAt = now;
        dayCycleRunning = running;
    }

    bool GameSession::GetWorldTicks(double& outTicks) const {
        std::lock_guard<std::mutex> lk(timeMutex);
        if (timeTotal < 0)
            return false;
        double advance = 0.0;
        if (dayCycleRunning && !clockPaused && !embeddedPaused && timeAt.time_since_epoch().count() != 0)
            advance = std::chrono::duration<double, std::milli>(SimClock::Now() - timeAt).count() / 50.0;
        outTicks = static_cast<double>(timeTotal) + advance;
        return true;
    }

    bool GameSession::GetWorldTime(int64_t& outDay, int& outTicksOfDay) const {
        std::lock_guard<std::mutex> lk(timeMutex);
        if (timeTotal < 0)
            return false;
        int64_t adv =
            dayCycleRunning && !clockPaused && !embeddedPaused
                ? std::chrono::duration_cast<std::chrono::milliseconds>(SimClock::Now() - timeAt).count() / 50
                : 0;
        int64_t total = timeTotal + adv;
        outDay = total / 24000;
        outTicksOfDay = static_cast<int>(total % 24000);
        return true;
    }

}
