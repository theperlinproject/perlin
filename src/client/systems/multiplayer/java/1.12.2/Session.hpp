#pragma once
#include "client/systems/multiplayer/java/Session.hpp"
#include "network/java/1.12.2/Java1122Wire.hpp"

namespace perlin::java::session::v1122 {
    Packet EncodeUse(const std::optional<BlockHit>& hit, bool offhand);

    class Session final : public session::Session {
    public:
        Version Protocol() const override;
        uint32_t IncomingHandler(uint32_t id) const override;
        std::optional<Packet> EncodeShared(uint32_t id, const Writer& body) const override;
        Packet EncodeInteract(uint32_t target, bool offhand, const std::optional<std::array<float, 3>>& point,
                              bool sneaking = false) const override;
        Packet EncodeSwing(bool offhand) const override;
        void ResetMovement() override;
        float ReportedYaw() const override;
        bool EmitMovement(const PositionLook& pose, bool ground, const Emit& emit, bool& emitted) override;
        bool ReadCorrection(Reader& in, const PositionLook& previous, Correction& out) const override;
        bool EmitCorrection(const Correction& correction, const Emit& emit) const override;
        bool ReadMetadata(Reader& in, std::string_view type, bool player, bool living,
                          std::vector<Metadata>& out) const override;

    private:
        java::v1122::MovementEncoder movement;
    };
}
