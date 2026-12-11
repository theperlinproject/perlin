#include "client/systems/multiplayer/java/1.8.9/Session.hpp"

namespace perlin::java::session::v189 {
    std::optional<Packet> Session::EncodeShared(uint32_t id, const Writer& body) const {
        if (!RegisteredPlay(Protocol(), id, false))
            return std::nullopt;
        return Packet{id, body};
    }
    bool Session::EmitMovement(const PositionLook& pose, bool ground, const Emit& emit, bool& emitted) {
        emitted = false;
        auto next = movement;
        Packet packet;
        packet.id = next.Encode(pose, ground, packet.body);
        if (!emit(packet))
            return false;
        movement = next;
        emitted = true;
        return true;
    }
    bool Session::ReadCorrection(Reader& in, const PositionLook& previous, Correction& out) const {
        Correction correction;
        if (!ReadPositionLook(in, previous, correction.pose))
            return false;
        out = correction;
        return true;
    }
    bool Session::EmitCorrection(const Correction& correction, const Emit& emit) const {
        Packet packet{0x06, {}};
        for (const auto c : correction.pose.position)
            packet.body.F64(c);
        packet.body.F32(correction.pose.yaw);
        packet.body.F32(correction.pose.pitch);
        packet.body.U8(0);
        return emit(packet);
    }
    bool Session::ReadMetadata(Reader& in, std::string_view, bool, bool, std::vector<Metadata>& out) const {
        return java::ReadMetadata(in, out);
    }
}
