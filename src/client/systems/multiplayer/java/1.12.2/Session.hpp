#pragma once
#include "client/systems/multiplayer/java/Session.hpp"
#include "network/Java1122Wire.hpp"

namespace perlin::java::session::v1122 {
    class Session final : public session::Session {
    public:
        Version Protocol() const override { return Version::Release1122; }
        uint32_t IncomingHandler(uint32_t id) const override;
        std::optional<Packet> EncodeShared(uint32_t id, const Writer& body) const override;
        void ResetMovement() override { movement.Reset(); }
        float ReportedYaw() const override { return movement.last.yaw; }
        bool EmitMovement(const PositionLook& pose, bool ground, const Emit& emit, bool& emitted) override;
        bool ReadCorrection(Reader& in, const PositionLook& previous, Correction& out) const override;
        bool EmitCorrection(const Correction& correction, const Emit& emit) const override;
        bool ReadMetadata(Reader& in, std::string_view type, bool player, bool living,
                          std::vector<Metadata>& out) const override;

    private:
        java::v1122::MovementEncoder movement;
    };
}
