#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/resources/Brand.hpp"
#include "client/systems/multiplayer/DefaultSkinGeometry.hpp"
#include "network/bedrock/ClientIdentity.hpp"
#include "network/Uuid.hpp"
#include "network/java/JavaChat.hpp"
#include "util/Log.hpp"

#include <mutex>
#include <utility>

namespace perlin {
    namespace {
        std::string CommandLine(const std::string& command) {
            return command.starts_with('/') ? command : "/" + command;
        }
    }

    bool GameSession::SendChat(const std::string& message) {
        if (IsJava()) {
            const auto text = java::OutgoingChat(message, javaPlay.modern ? 256 : 100);
            if (!text)
                return false;
            java::Writer p;
            p.String(*text);
            return javaPackets.Send(0x01, p);
        }
        proto::TextPacket p;
        p.category = proto::TextPacketCategory::Authored;
        p.type = proto::TextPacketType::Chat;
        p.sourceName = playerName;
        p.message = message;
        Log("bedrock", "chat> {}", message);
        return Send(p);
    }

    bool GameSession::SendScriptMessage(const std::string& id, const std::string& data) {
        if (IsJava()) {
            if (!id.starts_with("perlin:") || id.size() <= 7 || id.size() > 20 || data.size() > 32767)
                return false;
            java::Writer msg;
            msg.String(id);
            msg.Raw(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(data.data()), data.size()));
            return javaPackets.Send(0x17, msg);
        }
        proto::ScriptMessagePacket p;
        p.messageId = id;
        p.data = data;
        return Send(p);
    }

    bool GameSession::SendCommand(const std::string& command) {
        if (IsJava())
            return SendChat(CommandLine(command));
        proto::CommandRequestPacket p;
        p.command = CommandLine(command);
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
        p.commandLine = CommandLine(command);
        p.suppressOutput = false;
        Log("bedrock", "settings command> {}", command);
        return Send(p);
    }

    bool GameSession::SendSkinUpdate() {
        if (!skin.hasSkin() && !skin.hasCape())
            return false;
        proto::PlayerSkinPacket p;
        std::string hex;
        for (char c : connectionState.playerUuid)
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
        p.oldSkinName = bedrockSession.lastSentSkinName;
        bedrockSession.lastSentSkinName = skinId;
        p.skinName = skinId;
        return Send(p);
    }

    std::vector<GameSession::ScriptMessage> GameSession::TakeScriptMessages() {
        return scriptMessages.Take();
    }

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
