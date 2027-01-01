#pragma once
#include "client/systems/multiplayer/ModChannelQueue.hpp"
#include "client/systems/multiplayer/session/Views.hpp"
#include "network/java/JavaChat.hpp"

#include <optional>
#include <string>
#include <vector>

namespace perlin::session {
    // Packet handlers add events. The frame loop takes whole buffers.
    struct EventInbox {
        void PushChat(const std::string& line);
        void PushRichChat(java::RichChat line);
        void PushSound(SoundRequest request);
        void PushParticle(ParticleEvent event);
        std::vector<java::RichChat> TakeChat();
        std::vector<SoundRequest> TakeSounds();
        std::vector<ParticleEvent> TakeParticles();

        std::vector<java::RichChat> chat;
        std::vector<SoundRequest> sounds;
        std::vector<ParticleEvent> particles;
        // The hand that the server let the player swing, true for the offhand.
        std::optional<bool> ownSwing;
        // The server sends "perlin:<channel>" messages to client mods. The others belong to the scripting API.
        ModChannelQueue scriptMessages;
    };
}
