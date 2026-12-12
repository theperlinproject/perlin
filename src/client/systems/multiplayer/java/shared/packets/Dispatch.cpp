#include "client/systems/multiplayer/GameSession.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include "network/java/JavaWire.hpp"

namespace perlin {
    bool GameSession::SendJava1122(const java::v1122::Packet& packet) {
        return IsJava1122() && javaSession->SendNative({static_cast<uint32_t>(packet.id), packet.body});
    }
    bool GameSession::SendJava(uint32_t id, const java::Writer& packet) {
        if (javaPlay.modern)
            return JavaTransport() && SendJava1201(id, packet);

        return javaSession && javaSession->SendShared(id, packet);
    }
    bool GameSession::ReadJavaEntityMetadata(java::Reader& in, uint64_t eid, std::string_view type,
                                             bool player, bool living, std::vector<java::Metadata>& out) {
        return javaSession &&
               javaSession->ReadMetadata(in, type, player, living || eid == motionState.runtimeId, out);
    }
    bool GameSession::HandleJavaPacket(uint32_t id, java::Reader& in) {
        if (!javaSession || !java::RegisteredPlay(javaSession->Protocol(), id, true))
            return false;
        if (javaPlay.modern)
            return DecodeJava1201(id, in) && in.ok && !in.Remaining();

        id = javaSession->IncomingHandler(id);
        const bool handled =
            id >= 0x100 ? IsJava1122() && DecodeJava1122Packet(id, in) : DecodeJavaPacket(id, in);
        return handled && in.ok && in.Remaining() == 0;
    }
    bool GameSession::DecodeJavaPacket(uint32_t id, java::Reader& in) {
        switch (id) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x05:
        case 0x06:
        case 0x07:
        case 0x08:
        case 0x09:
        case 0x04:
            return DecodeJavaPlayerPacket(id, in);
        case 0x0a:
        case 0x0b:
        case 0x0c:
        case 0x0d:
        case 0x0e:
        case 0x0f:
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
        case 0x18:
        case 0x19:
        case 0x1a:
        case 0x1b:
        case 0x1c:
        case 0x1d:
        case 0x1e:
        case 0x1f:
        case 0x20:
            return DecodeJavaEntitiesPacket(id, in);
        case 0x21:
        case 0x22:
        case 0x23:
        case 0x24:
        case 0x25:
        case 0x26:
        case 0x27:
        case 0x28:
        case 0x29:
        case 0x2a:
        case 0x2b:
        case 0x2c:
            return DecodeJavaWorldPacket(id, in);
        case 0x2d:
        case 0x2e:
        case 0x2f:
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
        case 0x38:
        case 0x39:
        case 0x3a:
        case 0x3b:
        case 0x3c:
        case 0x3d:
        case 0x3e:
        case 0x3f:
        case 0x43:
        case 0x44:
        case 0x45:
        case 0x47:
        case 0x48:
        case 0x40:
        case 0x41:
        case 0x42:
        case 0x49:
            return DecodeJavaInterfacePacket(id, in);
        default:
            return false;
        }
    }

}
