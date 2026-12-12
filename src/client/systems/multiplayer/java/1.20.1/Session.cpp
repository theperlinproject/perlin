#include "client/systems/multiplayer/java/1.20.1/Session.hpp"
#include "network/java/1.20.1/Java1201.hpp"

namespace perlin::java::session::v1201 {
    Packet EncodeBookEdit(uint32_t slot, const std::vector<std::string>& pages,
                          std::optional<std::string_view> title) {
        Packet packet{0x0e, {}};
        packet.body.Var(slot);
        packet.body.Var(static_cast<uint32_t>(pages.size()));

        for (const auto& page : pages)
            packet.body.String(page);

        packet.body.U8(title.has_value());
        if (title)
            packet.body.String(*title);

        return packet;
    }

    std::optional<Packet> EncodeSignEdit(int x, int y, int z, bool front, std::string_view text) {
        Packet packet{0x2e, {}};
        if (!java::v763::WriteSign(packet.body, x, y, z, front, text))
            return std::nullopt;

        return packet;
    }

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

    Packet Session::EncodeInteract(uint32_t target, bool offhand,
                                   const std::optional<std::array<float, 3>>& point, bool sneaking) const {
        Packet packet{0x10, {}};
        packet.body.Var(target);
        packet.body.Var(point ? 2 : 0);
        if (point) {
            for (float coordinate : *point)
                packet.body.F32(coordinate);
        }

        packet.body.Var(offhand ? 1 : 0);
        packet.body.U8(sneaking);
        return packet;
    }

    Packet Session::EncodeSwing(bool offhand) const {
        Packet packet{0x2f, {}};
        packet.body.Var(offhand ? 1 : 0);
        return packet;
    }

    Packet EncodeUse(const BlockHit& hit, bool offhand, uint32_t sequence) {
        Packet packet{0x31, {}};
        packet.body.Var(offhand ? 1 : 0);
        packet.body.U64(v763::Position(hit.x, hit.y, hit.z));
        packet.body.Var(hit.face);
        for (float coordinate : hit.cursor)
            packet.body.F32(coordinate);

        packet.body.U8(0); // The current ray picker only reports exterior hits.
        packet.body.Var(sequence);
        return packet;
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
        v763::WritePlayerPose(position.body, correction.pose, false);
        return emit(position);
    }

    bool Session::ReadMetadata(Reader& in, std::string_view type, bool player, bool,
                               std::vector<Metadata>& out) const {
        return v763::MetadataFields(in, out, player ? "minecraft:player" : type);
    }
}
