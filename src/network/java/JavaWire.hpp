#pragma once
#include "network/java/JavaSlot.hpp"

namespace perlin::java {
    // Wire layouts checked against the protocol-47 registrations in the Java 1.8.9 client.
    // These readers validate payload shape, not gameplay semantics.
    inline bool RegisteredPlay(uint32_t id, bool clientbound) {
        return RegisteredPlay(Version::Release189, id, clientbound);
    }
    bool ValidateHandshake(uint32_t id, std::span<const uint8_t> body, Version version = Version::Release189);

    inline bool ValidateStatus(uint32_t id, std::span<const uint8_t> body, bool clientbound) {
        if (id == 1)
            return body.size() == 8;
        if (id != 0)
            return false;
        if (!clientbound)
            return body.empty();
        Reader in{body};
        in.String();
        return in.ok && in.Remaining() == 0;
    }
    inline bool ValidateServerboundLogin(uint32_t id, std::span<const uint8_t> body) {
        Reader in{body};
        if (id == 0) {
            if (!ValidUsername(in.String(64)))
                return false;
        } else if (id == 1) {
            if (in.Array(8192).empty() || in.Array(8192).empty())
                return false;
        } else
            return false;
        return in.ok && in.Remaining() == 0;
    }
    inline bool ReadNbtRoot(Reader& in) {
        const auto type = in.U8();
        if (!type)
            return in.ok;
        if (type != 10)
            return false;
        in.Raw(in.U16());
        size_t budget = 100000;
        return SkipNbtPayload(in, type, 0, budget);
    }
    inline bool ReadVarLong(Reader& in) {
        for (unsigned i = 0; i < 10; i++) {
            const auto b = in.U8();
            if (!in.ok || (i == 9 && (b & 0xfe)))
                return false;
            if (!(b & 128))
                return true;
        }
        return false;
    }
    // For packets that do not yet have a dedicated gameplay consumer. Always consume
    // the complete known structure instead of interpreting it as another protocol.
    inline bool ReadAuxiliaryPlay(uint32_t id, Reader& in) {
        switch (id) {
        case 0x0a:
            in.Var();
            in.Raw(8);
            break; // use bed
        case 0x14:
            in.Var();
            break; // entity (no motion)
        case 0x2c:
            in.Var();
            in.Raw(13);
            break;   // global entity
        case 0x34: { // map: scale, icon list, optional color rectangle
            in.Var();
            in.U8();
            const auto count = in.Var();
            if (!in.ok || count > in.Remaining() / 3)
                return false;
            in.Raw(size_t(count) * 3);
            const auto columns = in.U8();
            if (columns) {
                const auto rows = in.U8(), x = in.U8(), y = in.U8();
                const auto pixels = in.Array(16384);
                if (!rows || x + columns > 128 || y + rows > 128 || pixels.size() != size_t(columns) * rows)
                    return false;
            }
            break;
        }
        case 0x35:
            in.Raw(9);
            if (!ReadNbtRoot(in))
                return false;
            break;   // block entity NBT
        case 0x37: { // statistics
            const auto n = in.Var();
            if (!in.ok || n > in.Remaining() / 2)
                return false;
            for (uint32_t i = 0; i < n; i++) {
                in.String();
                in.Var();
                if (!in.ok)
                    return false;
            }
            break;
        }
        case 0x3a: { // tab completion
            const auto n = in.Var();
            if (!in.ok || n > in.Remaining())
                return false;
            for (uint32_t i = 0; i < n; i++) {
                in.String();
                if (!in.ok)
                    return false;
            }
            break;
        }
        case 0x3f:
            in.String(80);
            in.Raw(in.Remaining());
            break; // plugin message
        case 0x41:
            in.U8();
            break;   // difficulty
        case 0x42: { // combat event
            const auto action = in.Var();
            if (action == 1) {
                in.Var();
                in.U32();
            } else if (action == 2) {
                in.Var();
                in.U32();
                in.String();
            } else if (action != 0)
                return false;
            break;
        }
        case 0x43:
            in.Var();
            break;   // camera entity
        case 0x44: { // world border
            switch (in.Var()) {
            case 0:
                in.F64();
                break;
            case 1:
                in.F64();
                in.F64();
                if (!ReadVarLong(in))
                    return false;
                break;
            case 2:
                in.F64();
                in.F64();
                break;
            case 3:
                for (int i = 0; i < 4; i++)
                    in.F64();
                if (!ReadVarLong(in))
                    return false;
                in.Var();
                in.Var();
                in.Var();
                break;
            case 4:
            case 5:
                in.Var();
                break;
            default:
                return false;
            }
            break;
        }
        case 0x46:
            in.Var();
            break; // set compression (connection consumes this)
        case 0x49:
            in.Var();
            if (!ReadNbtRoot(in))
                return false;
            break; // entity NBT
        default:
            return false;
        }
        return in.ok && in.Remaining() == 0;
    }
    // Validate all serverbound play layouts, including currently unused features.
    // On failure do not transmit the invalid payload.
    inline bool ValidateServerboundPlay(uint32_t id, std::span<const uint8_t> body) {
        Reader in{body};
        Slot slot;
        switch (id) {
        case 0x00:
            in.Var();
            break;
        case 0x01:
            in.String(400);
            break;
        case 0x02: {
            in.Var();
            auto action = in.Var();
            if (action == 2)
                in.Raw(12);
            else if (action > 2)
                return false;
            break;
        }
        case 0x03:
            in.U8();
            break;
        case 0x04:
            in.Raw(25);
            break;
        case 0x05:
            in.Raw(9);
            break;
        case 0x06:
            in.Raw(33);
            break;
        case 0x07:
            if (in.Var() > 5)
                return false;
            in.Raw(9);
            break;
        case 0x08:
            in.Raw(9);
            if (!ReadSlot(in, slot))
                return false;
            in.Raw(3);
            break;
        case 0x09:
            in.U16();
            break;
        case 0x0a:
            break;
        case 0x0b:
            in.Var();
            if (in.Var() > 6)
                return false;
            in.Var();
            break;
        case 0x0c:
            in.Raw(9);
            break;
        case 0x0d:
            in.U8();
            break;
        case 0x0e:
            in.Raw(7);
            if (!ReadSlot(in, slot))
                return false;
            break;
        case 0x0f:
            in.Raw(4);
            break;
        case 0x10:
            in.U16();
            if (!ReadSlot(in, slot))
                return false;
            break;
        case 0x11:
            in.Raw(2);
            break;
        case 0x12:
            in.Raw(8);
            for (int i = 0; i < 4; i++)
                in.String(384 * 4);
            break;
        case 0x13:
            in.Raw(9);
            break;
        case 0x14:
            in.String();
            if (in.U8())
                in.Raw(8);
            break;
        case 0x15:
            in.String(28);
            in.Raw(4);
            break;
        case 0x16:
            if (in.Var() > 2)
                return false;
            break;
        case 0x17:
            in.String(80);
            in.Raw(in.Remaining());
            break;
        case 0x18:
            in.Raw(16);
            break;
        case 0x19:
            in.String(160);
            if (in.Var() > 3)
                return false;
            break;
        default:
            return false;
        }
        return in.ok && in.Remaining() == 0;
    }
}
