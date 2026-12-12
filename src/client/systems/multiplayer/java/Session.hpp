#pragma once

#include "network/java/JavaConnection.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaMovement.hpp"
#include <memory>

namespace perlin::java::session {
    struct Packet {
        uint32_t id = 0;
        Writer body;
    };
    struct BlockHit {
        int x, y, z, face;
        std::array<float, 3> cursor;
    };

    struct Correction {
        PositionLook pose;
        uint32_t confirmation = 0;
    };

    // Owns the connection and version-specific protocol state. GameSession owns
    // the shared world, inventory view, entities and UI-facing session lifetime.
    class Session {
    public:
        using Emit = std::function<bool(const Packet&)>;
        virtual ~Session() = default;
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        virtual Version Protocol() const = 0;
        virtual uint32_t IncomingHandler(uint32_t id) const = 0;
        virtual std::optional<Packet> EncodeShared(uint32_t id, const Writer& body) const = 0;
        virtual Packet EncodeInteract(uint32_t target, bool offhand,
                                      const std::optional<std::array<float, 3>>& point,
                                      bool sneaking = false) const = 0;
        virtual Packet EncodeSwing(bool offhand) const = 0;
        virtual void ResetMovement() = 0;
        virtual float ReportedYaw() const = 0;
        // History is committed only after the packet was accepted by the transport.
        virtual bool EmitMovement(const PositionLook& pose, bool ground, const Emit& emit, bool& emitted) = 0;
        virtual bool ReadCorrection(Reader& in, const PositionLook& previous, Correction& out) const = 0;
        virtual bool EmitCorrection(const Correction& correction, const Emit& emit) const = 0;
        virtual bool ReadMetadata(Reader& in, std::string_view type, bool player, bool living,
                                  std::vector<Metadata>& out) const = 0;

        bool Open(const std::string& host, uint16_t port, const std::string& username,
                  const Connection::Authorize& authorize, const std::string& profile = {});
        Connection* Transport() const;
        bool SendShared(uint32_t id, const Writer& body);
        bool SendNative(const Packet& packet);
        bool SendMovement(const PositionLook& pose, bool ground, bool& emitted);
        bool SendCorrection(const Correction& correction);

    protected:
        Session() = default;

    private:
        std::unique_ptr<Connection> connection;
    };

    std::unique_ptr<Session> Create(Version version);
}
