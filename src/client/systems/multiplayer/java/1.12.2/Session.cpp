#include "client/systems/multiplayer/java/1.12.2/Session.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"

namespace perlin::java::session::v1122 {
    Version Session::Protocol() const {
        return Version::Release1122;
    }

    void Session::ResetMovement() {
        movement.Reset();
    }

    float Session::ReportedYaw() const {
        return movement.last.yaw;
    }

    namespace {
        java::v1122::Hand HandFor(bool offhand) {
            return offhand ? java::v1122::Hand::Off : java::v1122::Hand::Main;
        }

        Packet Native(java::v1122::Packet packet) {
            return {static_cast<uint32_t>(packet.id), std::move(packet.body)};
        }
    }

    Packet Session::EncodeInteract(uint32_t target, bool offhand,
                                   const std::optional<std::array<float, 3>>& point, bool) const {
        return Native(java::v1122::InteractEntity(target, HandFor(offhand), point));
    }

    Packet Session::EncodeSwing(bool offhand) const {
        return Native(java::v1122::HandPacket(java::v1122::Serverbound::Animation, HandFor(offhand)));
    }

    Packet EncodeUse(const std::optional<BlockHit>& hit, bool offhand) {
        const auto hand = HandFor(offhand);
        if (!hit)
            return Native(java::v1122::HandPacket(java::v1122::Serverbound::UseItem, hand));
        return Native(java::v1122::BlockPlace(hit->x, hit->y, hit->z, hit->face, hand, hit->cursor[0],
                                              hit->cursor[1], hit->cursor[2]));
    }

    uint32_t Session::IncomingHandler(uint32_t id) const {
        return java::v1122::SessionHandler(id);
    }
    std::optional<Packet> Session::EncodeShared(uint32_t id, const Writer& body) const {
        auto encoded = java::v1122::EncodeShared(id, body.bytes);
        if (!encoded)
            return std::nullopt;
        return Native(std::move(*encoded));
    }
    bool Session::EmitMovement(const PositionLook& pose, bool ground, const Emit& emit, bool& emitted) {
        emitted = false;
        auto next = movement;
        auto packet = next.Encode(pose, ground);
        if (packet && !emit(Native(std::move(*packet))))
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
            if (!emit(Native(std::move(packet))))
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
