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
        for (auto& p : tabPlayers)
            if (p.uuid == uuid)
                p.skin = data;
        entities.SetSkin(uuid, data);
        if (uuid == playerUuid && !javaLocalAppearance && !data->skinRgba.empty()) {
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
        if (auto old = javaSkinRequests.find(uuid);
            old != javaSkinRequests.end() && old->second == textures) {
            if (auto cached = javaSkinCache.find(SkinCacheKey(textures)); cached != javaSkinCache.end())
                PublishJavaSkin(uuid, cached->second);
            return;
        }
        if (javaSkinRequests.size() >= 4096 && !javaSkinRequests.contains(uuid))
            return;
        javaSkinRequests[uuid] = textures;
        if (auto cached = javaSkinCache.find(SkinCacheKey(textures)); cached != javaSkinCache.end()) {
            PublishJavaSkin(uuid, cached->second);
            return;
        }
        auto fallback = std::make_shared<entity::SkinData>();
        fallback->slim = java::DefaultSlim(uuid);
        fallback->skinId = fallback->slim ? "java:alex" : "java:steve";
        PublishJavaSkin(uuid, fallback);
        if (textures.Empty()) {
            if (javaSkinCache.size() < 256)
                javaSkinCache.emplace(SkinCacheKey(textures), fallback);
            return;
        }
        std::erase_if(javaSkinQueue, [&](const auto& req) { return req.uuid == uuid; });
        if (javaSkinQueue.size() < 512) {
            if (uuid == playerUuid)
                javaSkinQueue.push_front({uuid, textures});
            else
                javaSkinQueue.push_back({uuid, textures});
        }
    }
    void GameSession::PumpJavaSkins() {
        for (auto it = javaSkinJobs.begin(); it != javaSkinJobs.end();) {
            if (it->result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                ++it;
                continue;
            }
            auto result = it->result.get();
            auto request = std::move(it->request);
            it = javaSkinJobs.erase(it);
            if (!result)
                continue;
            std::lock_guard lock(tabMutex);
            auto current = javaSkinRequests.find(request.uuid);
            if (current == javaSkinRequests.end() || current->second != request.textures)
                continue;
            if (javaSkinCache.size() >= 256)
                javaSkinCache.erase(javaSkinCache.begin());
            javaSkinCache[SkinCacheKey(request.textures)] = result;
            PublishJavaSkin(request.uuid, result);
        }
        while (javaSkinJobs.size() < 8 && !javaSkinQueue.empty()) {
            auto request = std::move(javaSkinQueue.front());
            javaSkinQueue.pop_front();
            auto current = javaSkinRequests.find(request.uuid);
            if (current == javaSkinRequests.end() || current->second != request.textures)
                continue;
            if (auto cached = javaSkinCache.find(SkinCacheKey(request.textures));
                cached != javaSkinCache.end()) {
                std::lock_guard lock(tabMutex);
                PublishJavaSkin(request.uuid, cached->second);
                continue;
            }
            javaSkinJobs.push_back({request, std::async(std::launch::async, [textures = request.textures] {
                                        return java::DownloadTextures(textures);
                                    })});
        }
    }
}
