#include "client/systems/multiplayer/java/1.12.2/Session.hpp"
#include "network/Java1122SessionWire.hpp"

namespace perlin::java::session::v1122 {
    uint32_t Session::IncomingHandler(uint32_t id) const { return java::v1122::SessionHandler(id); }
    std::optional<Packet> Session::EncodeShared(uint32_t id, const Writer& body) const {
        auto encoded = java::v1122::EncodeShared(id, body.bytes);
        if (!encoded)
            return std::nullopt;
        return Packet{static_cast<uint32_t>(encoded->id), std::move(encoded->body)};
    }
    bool Session::EmitMovement(const PositionLook& pose, bool ground, const Emit& emit, bool& emitted) {
        emitted = false;
        auto next = movement;
        auto packet = next.Encode(pose, ground);
        if (packet && !emit(Packet{static_cast<uint32_t>(packet->id), std::move(packet->body)}))
            return false;
        movement = next;
        emitted = packet.has_value();
        return true;
    }
    bool Session::ReadCorrection(Reader& in, const PositionLook& previous, Correction& out) const {
        java::v1122::Teleport teleport;
        if (!java::v1122::ReadTeleport(in, previous, teleport))
            return false;
        out = {teleport.pose, teleport.id};
        return true;
    }
    bool Session::EmitCorrection(const Correction& correction, const Emit& emit) const {
        for (auto& packet : java::v1122::TeleportReplies({correction.pose, correction.confirmation}))
            if (!emit(Packet{static_cast<uint32_t>(packet.id), std::move(packet.body)}))
                return false;
        return true;
    }
    bool Session::ReadMetadata(Reader& in, std::string_view type, bool player, bool living,
                               std::vector<Metadata>& out) const {
        std::vector<java::v1122::MetadataValue> metadata;
        if (!java::v1122::ReadMetadata(in, metadata))
            return false;
        out = java::v1122::SharedMetadata(metadata, type, player, living);
        return true;
    }
}
