#include "client/systems/multiplayer/java/Session.hpp"
#include "client/systems/multiplayer/java/1.8.9/Session.hpp"
#include "client/systems/multiplayer/java/1.12.2/Session.hpp"
#include "client/systems/multiplayer/java/1.20.1/Session.hpp"

namespace perlin::java::session {
    Connection* Session::Transport() const {
        return connection.get();
    }

    bool Session::Open(const std::string& host, uint16_t port, const std::string& username,
                       const Connection::Authorize& authorize, const std::string& profile) {
        connection = std::make_unique<Connection>();
        ResetMovement();
        return connection->Open(host, port, username, authorize, false, Protocol(), profile);
    }
    bool Session::SendNative(const Packet& packet) {
        return connection && connection->Send(packet.id, packet.body.bytes);
    }
    bool Session::SendShared(uint32_t id, const Writer& body) {
        const auto packet = EncodeShared(id, body);
        return packet && SendNative(*packet);
    }
    bool Session::SendMovement(const PositionLook& pose, bool ground, bool& emitted) {
        return EmitMovement(
            pose, ground,
            [this](const Packet& p) {
                return SendNative(p);
            },
            emitted);
    }
    bool Session::SendCorrection(const Correction& correction) {
        return EmitCorrection(correction, [this](const Packet& p) {
            return SendNative(p);
        });
    }
    std::unique_ptr<Session> Create(Version version) {
        switch (version) {
        case Version::Release189:
            return std::make_unique<v189::Session>();
        case Version::Release1122:
            return std::make_unique<v1122::Session>();
        case Version::Release1201:
            return std::make_unique<v1201::Session>();
        }
        return nullptr;
    }
}
