#include "network/java/JavaWire.hpp"

namespace perlin::java {
    const VersionProfile kVersion1201{Version::Release1201, "1.20.1", 111, 51, false};

    const VersionProfile* FindVersion(Version version) {
        switch (version) {
        case Version::Release189:
            return &kVersion189;
        case Version::Release1122:
            return &kVersion1122;
        case Version::Release1201:
            return &kVersion1201;
        }
        return nullptr;
    }

    bool RegisteredPlay(Version version, uint32_t id, bool clientbound) {
        const auto* profile = FindVersion(version);
        return profile && id < (clientbound ? profile->clientboundPlayCount : profile->serverboundPlayCount);
    }

    bool ValidateHandshake(uint32_t id, std::span<const uint8_t> body, Version version) {
        if (id != 0)
            return false;
        Reader in{body};
        const auto protocol = in.Var();
        const auto host = in.String(255 * 4);
        const auto port = in.U16();
        const auto next = in.Var();
        return in.ok && in.Remaining() == 0 && FindVersion(version) &&
               protocol == static_cast<uint32_t>(version) && !host.empty() && port &&
               (next == 1 || next == 2);
    }
}
