#pragma once
#include "client/systems/multiplayer/java/Session.hpp"

namespace perlin::java::session::v189 {
    class Session final : public session::Session {
    public:
        Version Protocol() const override { return Version::Release189; }
        uint32_t IncomingHandler(uint32_t id) const override { return id; }
        std::optional<Packet> EncodeShared(uint32_t id, const Writer& body) const override;
        void ResetMovement() override { movement = {}; }
        float ReportedYaw() const override { return movement.last.yaw; }
        bool EmitMovement(const PositionLook& pose, bool ground, const Emit& emit, bool& emitted) override;
        bool ReadCorrection(Reader& in, const PositionLook& previous, Correction& out) const override;
        bool EmitCorrection(const Correction& correction, const Emit& emit) const override;
        bool ReadMetadata(Reader& in, std::string_view type, bool player, bool living,
                          std::vector<Metadata>& out) const override;

    private:
        MovementEncoder movement;
    };
}
