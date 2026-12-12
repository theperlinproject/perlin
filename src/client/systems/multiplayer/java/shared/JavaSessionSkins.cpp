#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "client/systems/multiplayer/java/shared/JavaSkins.hpp"

#include <chrono>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace perlin {
    using java_session_detail::SkinCacheKey;

    // Called with tabMutex held. Skin results are published on the session thread, not an HTTP worker.
    void GameSession::PublishJavaSkin(const std::string& uuid,
                                      const std::shared_ptr<const entity::SkinData>& data) {
        if (!data)
            return;
        for (auto& p : serverUi.tabPlayers)
            if (p.uuid == uuid)
                p.skin = data;
        entities.SetSkin(uuid, data);
        if (uuid == connectionState.playerUuid && !javaPlay.localAppearance && !data->skinRgba.empty()) {
            LoadedSkin loaded;
            loaded.skinWidth = data->skinWidth;
            loaded.skinHeight = data->skinHeight;
            loaded.skinRgba = data->skinRgba;
            loaded.capeWidth = data->capeWidth;
            loaded.capeHeight = data->capeHeight;
            loaded.capeRgba = data->capeRgba;
            loaded.slimArms = data->slim;
            loaded.skinId = data->skinId;
            loaded.capeId = data->capeRgba.empty() ? "" : std::to_string(data->serial);
            SetSkin(std::move(loaded));
        }
    }
    void GameSession::QueueJavaSkin(const std::string& uuid, const java::Textures& textures) {
        if (uuid.empty())
            return;
        if (auto old = javaPlay.skinRequests.find(uuid);
            old != javaPlay.skinRequests.end() && old->second == textures) {
            if (auto cached = javaPlay.skinCache.find(SkinCacheKey(textures));
                cached != javaPlay.skinCache.end())
                PublishJavaSkin(uuid, cached->second);
            return;
        }
        if (javaPlay.skinRequests.size() >= 4096 && !javaPlay.skinRequests.contains(uuid))
            return;
        javaPlay.skinRequests[uuid] = textures;
        if (auto cached = javaPlay.skinCache.find(SkinCacheKey(textures));
            cached != javaPlay.skinCache.end()) {
            PublishJavaSkin(uuid, cached->second);
            return;
        }
        auto fallback = std::make_shared<entity::SkinData>();
        fallback->slim = java::DefaultSlim(uuid);
        fallback->skinId = fallback->slim ? "java:alex" : "java:steve";
        PublishJavaSkin(uuid, fallback);
        if (textures.Empty()) {
            if (javaPlay.skinCache.size() < 256)
                javaPlay.skinCache.emplace(SkinCacheKey(textures), fallback);
            return;
        }
        std::erase_if(javaPlay.skinQueue, [&](const auto& req) {
            return req.uuid == uuid;
        });
        if (javaPlay.skinQueue.size() < 512) {
            if (uuid == connectionState.playerUuid)
                javaPlay.skinQueue.push_front({uuid, textures});
            else
                javaPlay.skinQueue.push_back({uuid, textures});
        }
    }
    void GameSession::PumpJavaSkins() {
        for (auto it = javaPlay.skinJobs.begin(); it != javaPlay.skinJobs.end();) {
            if (it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            auto result = it->result.get();
            auto request = std::move(it->request);
            it = javaPlay.skinJobs.erase(it);
            if (!result)
                continue;
            std::lock_guard lock(serverUi.tabMutex);
            auto current = javaPlay.skinRequests.find(request.uuid);
            if (current == javaPlay.skinRequests.end() || current->second != request.textures)
                continue;
            if (javaPlay.skinCache.size() >= 256)
                javaPlay.skinCache.erase(javaPlay.skinCache.begin());
            javaPlay.skinCache[SkinCacheKey(request.textures)] = result;
            PublishJavaSkin(request.uuid, result);
        }
        while (javaPlay.skinJobs.size() < 8 && !javaPlay.skinQueue.empty()) {
            auto request = std::move(javaPlay.skinQueue.front());
            javaPlay.skinQueue.pop_front();
            auto current = javaPlay.skinRequests.find(request.uuid);
            if (current == javaPlay.skinRequests.end() || current->second != request.textures)
                continue;
            if (auto cached = javaPlay.skinCache.find(SkinCacheKey(request.textures));
                cached != javaPlay.skinCache.end()) {
                std::lock_guard lock(serverUi.tabMutex);
                PublishJavaSkin(request.uuid, cached->second);
                continue;
            }
            javaPlay.skinJobs.push_back(
                {request, std::async(std::launch::async, [textures = request.textures] {
                     return java::DownloadTextures(textures);
                 })});
        }
    }
}
