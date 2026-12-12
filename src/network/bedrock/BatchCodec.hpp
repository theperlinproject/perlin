#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include <span>
#include "network/bedrock/BatchPipeline.hpp"

namespace perlin {
    class PacketCipher;
}

namespace perlin::batchcodec {
    bool SnappyCompress(const std::vector<uint8_t>& in, std::vector<uint8_t>& out);
    bool SnappyDecompress(const uint8_t* in, size_t inLen, std::vector<uint8_t>& out);
    bool RawDeflate(const std::vector<uint8_t>& in, std::vector<uint8_t>& out);
    bool RawInflate(const uint8_t* in, size_t inLen, std::vector<uint8_t>& out);
    PreparedBatch Prepare(ReceivedBatch incoming, PacketCipher* cipher, bool compressed,
                          std::span<const uint32_t> barrierIds = {});
}
