#include "client/systems/multiplayer/GameSession.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include "network/java/JavaWire.hpp"

namespace perlin {
    java::PlayPackets::PlayPackets(GameSession& owner) : game(owner) {}

    bool java::PlayPackets::Send1122(const java::v1122::Packet& packet) {
        return game.IsJava1122() &&
               game.javaSession->SendNative({static_cast<uint32_t>(packet.id), packet.body});
    }

    bool java::PlayPackets::Send(uint32_t id, const java::Writer& packet) {
        if (game.javaPlay.modern)
            return game.javaPlay.Transport() && Send1201(id, packet);

        return game.javaSession && game.javaSession->SendShared(id, packet);
    }

    bool java::PlayPackets::ReadEntityMetadata(java::Reader& in, uint64_t eid, std::string_view type,
                                               bool player, bool living, std::vector<java::Metadata>& out) {
        return game.javaSession && game.javaSession->ReadMetadata(
                                       in, type, player, living || eid == game.motionState.runtimeId, out);
    }

    bool java::PlayPackets::Handle(uint32_t id, java::Reader& in) {
        if (!game.javaSession || !java::RegisteredPlay(game.javaSession->Protocol(), id, true))
            return false;
        if (game.javaPlay.modern)
            return Decode1201(id, in) && in.ok && !in.Remaining();

        id = game.javaSession->IncomingHandler(id);
        const bool handled = id >= 0x100 ? game.IsJava1122() && Decode1122(id, in) : Decode(id, in);
        return handled && in.ok && in.Remaining() == 0;
    }

    bool java::PlayPackets::Decode(uint32_t id, java::Reader& in) {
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
            return DecodePlayer(id, in);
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
            return DecodeEntities(id, in);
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
            return DecodeWorld(id, in);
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
            return DecodeInterface(id, in);
        default:
            return false;
        }
    }

}
