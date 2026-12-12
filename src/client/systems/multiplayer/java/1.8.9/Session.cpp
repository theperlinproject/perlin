#include "network/java/JavaInventory.hpp"
#include <cmath>
#include "client/systems/multiplayer/java/1.8.9/Session.hpp"

namespace perlin::java::session::v189 {
    Version Session::Protocol() const {
        return Version::Release189;
    }

    uint32_t Session::IncomingHandler(uint32_t id) const {
        return id;
    }

    void Session::ResetMovement() {
        movement = {};
    }

    float Session::ReportedYaw() const {
        return movement.last.yaw;
    }

    Packet Session::EncodeInteract(uint32_t target, bool, const std::optional<std::array<float, 3>>& point,
                                   bool) const {
        Packet packet{0x02, {}};
        packet.body.Var(target);
        packet.body.Var(point ? 2 : 0);
        if (point) {
            for (float coordinate : *point)
                packet.body.F32(coordinate);
        }
        return packet;
    }

    Packet Session::EncodeSwing(bool) const {
        return {0x0a, {}};
    }

    Packet EncodeUse(const std::optional<BlockHit>& hit, const Slot& held) {
        // C08 uses a sentinel position and face for use in air.
        const BlockHit air{-1, -1, -1, 255, {}};
        const BlockHit& target = hit ? *hit : air;
        Packet packet{0x08, {}};
        packet.body.Position(target.x, target.y, target.z);
        packet.body.U8(static_cast<uint8_t>(target.face));
        WriteSlot(packet.body, held);
        for (float offset : target.cursor) {
            const int sixteenths = std::isfinite(offset) ? static_cast<int>(offset * 16.0f) : 0;
            packet.body.U8(static_cast<uint8_t>(sixteenths));
        }
        return packet;
    }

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
