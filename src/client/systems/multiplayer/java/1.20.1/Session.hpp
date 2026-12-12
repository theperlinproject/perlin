#pragma once

#include "client/systems/multiplayer/java/Session.hpp"

namespace perlin::java::session::v1201 {
    Packet EncodeUse(const BlockHit& hit, bool offhand, uint32_t sequence);
    Packet EncodeBookEdit(uint32_t slot, const std::vector<std::string>& pages,
                          std::optional<std::string_view> title);
    std::optional<Packet> EncodeSignEdit(int x, int y, int z, bool front, std::string_view text);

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
        MovementEncoder movement;
        bool previousGround = false;
    };
}
