#include "network/JavaWire.hpp"

namespace perlin::java {
    bool ValidateHandshake(uint32_t id, std::span<const uint8_t> body, uint32_t expected) {
        if (id != 0)
            return false;
        Reader in{body};
        const auto protocol = in.Var();
        const auto host = in.String(255 * 4);
        const auto port = in.U16();
        const auto next = in.Var();
        return in.ok && in.Remaining() == 0 && protocol == expected && !host.empty() && port &&
               (next == 1 || next == 2);
    }
}
