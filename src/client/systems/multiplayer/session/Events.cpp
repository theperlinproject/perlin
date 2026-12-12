#include "client/systems/multiplayer/GameSession.hpp"
#include <mutex>
#include <utility>

namespace perlin {
    void GameSession::PushChat(const std::string& line) {
        PushRichChat({line, {}});
    }

    void GameSession::PushSound(SoundRequest request) {
        std::lock_guard lock(inbox.mutex);
        if (inbox.sounds.size() < 256)
            inbox.sounds.push_back(std::move(request));
    }

    std::vector<GameSession::SoundRequest> GameSession::TakeSounds() {
        std::lock_guard lock(inbox.mutex);
        return std::exchange(inbox.sounds, {});
    }

    void GameSession::PushParticle(ParticleEvent event) {
        std::lock_guard lock(inbox.mutex);
        if (inbox.particles.size() < 512)
            inbox.particles.push_back(std::move(event));
    }

    std::vector<GameSession::ParticleEvent> GameSession::TakeParticles() {
        std::lock_guard lock(inbox.mutex);
        return std::exchange(inbox.particles, {});
    }

    void GameSession::PushRichChat(java::RichChat line) {
        std::lock_guard lock(inbox.mutex);
        if (inbox.chat.size() < 256)
            inbox.chat.push_back(std::move(line));
    }
    std::vector<java::RichChat> GameSession::TakeChat() {
        std::lock_guard lock(inbox.mutex);
        return std::exchange(inbox.chat, {});
    }

}
