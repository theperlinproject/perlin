#pragma once

#include "util/VarInt.hpp"

#include <cstdint>
#include <span>

namespace perlin::wire {
    // Bedrock's game packet header is one unsigned VarInt. Keep routing
    // metadata intact until the receiving session has validated it.
    struct PacketHeader {
        static constexpr uint32_t kIdMask = 0x3ffu;
        static constexpr uint32_t kHeaderMask = 0x3fffu;
        // Bedrock 26.60 selects the receiving handler with bits 10–11 and
        // passes bits 12–13 to the packet as the remote player's slot.
        static constexpr unsigned kTargetShift = 10;
        static constexpr unsigned kSenderShift = 12;
        uint32_t id = 0;
        uint8_t senderSubClientId = 0;
        uint8_t targetSubClientId = 0;
        uint32_t reserved = 0;

        static constexpr PacketHeader Decode(uint32_t raw) {
            return {raw & kIdMask, static_cast<uint8_t>((raw >> kSenderShift) & 3u),
                    static_cast<uint8_t>((raw >> kTargetShift) & 3u), raw & ~kHeaderMask};
        }

        constexpr uint32_t Encode() const {
            return (id & kIdMask) | ((targetSubClientId & 3u) << kTargetShift) |
                   ((senderSubClientId & 3u) << kSenderShift) | (reserved & ~kHeaderMask);
        }

        // Perlin currently implements one local player (sub-client zero).
        // The receiving slot is selected by the destination alone.
        constexpr bool ForPrimaryClient() const {
            return targetSubClientId == 0;
        }
    };

    struct FramedPacket {
        PacketHeader header;
        std::span<const uint8_t> body;
    };

    enum class PacketReadResult { Packet, End, TruncatedBatch, TruncatedHeader };

    // Consume exactly one length-delimited packet, including its full header.
    // Return a borrowed body so routing can be checked before copying or decoding.
    inline PacketReadResult ReadFramedPacket(Reader& batch, FramedPacket& out) {
        if (batch.Remaining() == 0)
            return PacketReadResult::End;
        uint32_t size = 0;
        if (!batch.ReadVarUint32(size) || batch.Remaining() < size)
            return PacketReadResult::TruncatedBatch;
        Reader packet(batch.Cursor(), size);
        uint32_t raw = 0;
        if (!packet.ReadVarUint32(raw))
            return PacketReadResult::TruncatedHeader;
        out = {PacketHeader::Decode(raw), {packet.Cursor(), packet.Remaining()}};
        batch.Skip(size);
        return PacketReadResult::Packet;
    }
}
