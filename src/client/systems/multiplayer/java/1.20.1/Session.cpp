#include "client/systems/multiplayer/java/1.20.1/Session.hpp"
#include "network/Java1201.hpp"

namespace perlin::java::session::v1201 {
    Version Session::Protocol() const {
        return Version::Release1201;
    }

    uint32_t Session::IncomingHandler(uint32_t id) const {
        return id;
    }

    std::optional<Packet> Session::EncodeShared(uint32_t id, const Writer& body) const {
        switch (id) {
        case 0x05:
            return Packet{0x16, body};
        case 0x06:
            return Packet{0x15, body};
        case 0x09:
            return Packet{0x28, body};
        case 0x0b:
            return Packet{0x1e, body};
        case 0x0c:
            return Packet{0x1f, body};
        case 0x0d:
            return Packet{0x0c, body};
        case 0x11:
            return Packet{0x0a, body};
        case 0x15:
            return Packet{0x08, body};
        case 0x18:
            return Packet{0x30, body};
        default:
            return std::nullopt;
        }
    }

    void Session::ResetMovement() {
        movement = {};
        previousGround = false;
    }

    float Session::ReportedYaw() const {
        return movement.last.yaw;
    }

    bool Session::EmitMovement(const PositionLook& pose, bool ground, const Emit& emit, bool& emitted) {
        emitted = false;
        auto next = movement;
        Writer body;
        const auto id = v763::Movement(next, pose, ground, previousGround, body);
        if (id && !emit(Packet{*id, std::move(body)}))
            return false;

        movement = next;
        previousGround = ground;
        emitted = id.has_value();
        return true;
    }

    bool Session::ReadCorrection(Reader& in, const PositionLook& previous, Correction& out) const {
        Reader pose{in.Raw(33)};
        const auto confirmation = in.Var();
        PositionLook next;
        if (!in.ok || in.Remaining() || !ReadPositionLook(pose, previous, next))
            return false;

        out = {next, confirmation};
        return true;
    }

    bool Session::EmitCorrection(const Correction& correction, const Emit& emit) const {
        Packet confirmation{0x00, {}};
        confirmation.body.Var(correction.confirmation);
        if (!emit(confirmation))
            return false;

        Packet position{0x15, {}};
        for (const auto coordinate : correction.pose.position)
            position.body.F64(coordinate);

        position.body.F32(correction.pose.yaw);
        position.body.F32(correction.pose.pitch);
        position.body.U8(0);
        return emit(position);
    }

    bool Session::ReadMetadata(Reader& in, std::string_view type, bool player, bool,
                               std::vector<Metadata>& out) const {
        return v763::MetadataFields(in, out, player ? "minecraft:player" : type);
    }
}
