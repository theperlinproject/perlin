#include "network/bedrock/BatchCodec.hpp"
#include "network/bedrock/PacketHeader.hpp"
#include "network/bedrock/PacketCipher.hpp"
#include <miniz.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace perlin::batchcodec {
    bool SnappyCompress(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
        out.clear();
        out.reserve(in.size() + in.size() / 65536 * 3 + 8);
        size_t n = in.size();
        do {
            uint8_t b = n & 0x7F;
            n >>= 7;
            out.push_back(n ? (b | 0x80) : b);
        } while (n);
        const auto literal = [&](size_t from, size_t to) {
            while (from < to) {
                const size_t chunk = std::min<size_t>(to - from, 65536);
                const size_t l = chunk - 1;
                if (l < 60) {
                    out.push_back(static_cast<uint8_t>(l << 2));
                } else if (l < 256) {
                    out.push_back(60 << 2);
                    out.push_back(static_cast<uint8_t>(l));
                } else {
                    out.push_back(61 << 2);
                    out.push_back(static_cast<uint8_t>(l & 0xFF));
                    out.push_back(static_cast<uint8_t>(l >> 8));
                }
                out.insert(out.end(), in.begin() + from, in.begin() + from + chunk);
                from += chunk;
            }
        };
        const auto copy = [&](size_t offset, size_t len) {
            while (len > 0) {
                const size_t l = len >= 68 ? 64 : (len > 64 ? 60 : len);
                out.push_back(static_cast<uint8_t>(((l - 1) << 2) | 2));
                out.push_back(static_cast<uint8_t>(offset & 0xFF));
                out.push_back(static_cast<uint8_t>(offset >> 8));
                len -= l;
            }
        };
        constexpr size_t kBlock = 65536;
        const size_t total = in.size();
        for (size_t base = 0; base < total; base += kBlock) {
            const size_t end = std::min(total, base + kBlock);
            thread_local std::array<int32_t, 1 << 14> table;
            table.fill(-1);
            const auto load = [&](size_t i) {
                return static_cast<uint32_t>(in[i]) | (static_cast<uint32_t>(in[i + 1]) << 8) |
                       (static_cast<uint32_t>(in[i + 2]) << 16) | (static_cast<uint32_t>(in[i + 3]) << 24);
            };
            size_t pos = base, lit = base;
            while (pos + 4 <= end) {
                const uint32_t h = (load(pos) * 0x1e35a7bdu) >> 18;
                const int32_t cand = table[h];
                table[h] = static_cast<int32_t>(pos);
                if (cand >= static_cast<int32_t>(base) && load(static_cast<size_t>(cand)) == load(pos)) {
                    size_t len = 4;
                    while (pos + len < end && in[cand + len] == in[pos + len])
                        len++;
                    literal(lit, pos);
                    copy(pos - static_cast<size_t>(cand), len);
                    pos += len;
                    lit = pos;
                } else {
                    pos++;
                }
            }
            literal(lit, end);
        }
        return true;
    }

    bool SnappyDecompress(const uint8_t* in, size_t inLen, std::vector<uint8_t>& out) {
        out.clear();
        size_t p = 0;
        uint64_t total = 0;
        int shift = 0;
        while (true) {
            if (p >= inLen || shift > 35)
                return false;
            const uint8_t b = in[p++];
            total |= static_cast<uint64_t>(b & 0x7F) << shift;
            shift += 7;
            if (!(b & 0x80))
                break;
        }
        if (total > (1u << 28))
            return false;
        out.reserve(static_cast<size_t>(
            std::min<uint64_t>(total, std::max<uint64_t>(256, std::min<uint64_t>(inLen, 65536) * 4))));
        while (p < inLen) {
            const uint8_t tag = in[p++];
            const int type = tag & 3;
            if (type == 0) {
                uint64_t len = tag >> 2;
                if (len >= 60) {
                    const int extra = static_cast<int>(len) - 59;
                    if (p + extra > inLen)
                        return false;
                    len = 0;
                    for (int i = 0; i < extra; i++)
                        len |= static_cast<uint64_t>(in[p + i]) << (8 * i);
                    p += extra;
                }
                len += 1;
                if (len > inLen - p || len > total - out.size())
                    return false;
                out.insert(out.end(), in + p, in + p + len);
                p += static_cast<size_t>(len);
            } else {
                size_t len, offset;
                if (type == 1) {
                    if (p >= inLen)
                        return false;
                    len = 4 + ((tag >> 2) & 7);
                    offset = (static_cast<size_t>(tag >> 5) << 8) | in[p++];
                } else if (type == 2) {
                    if (p + 2 > inLen)
                        return false;
                    len = 1 + (tag >> 2);
                    offset = in[p] | (static_cast<size_t>(in[p + 1]) << 8);
                    p += 2;
                } else {
                    if (p + 4 > inLen)
                        return false;
                    len = 1 + (tag >> 2);
                    offset = static_cast<size_t>(in[p]) | (static_cast<size_t>(in[p + 1]) << 8) |
                             (static_cast<size_t>(in[p + 2]) << 16) | (static_cast<size_t>(in[p + 3]) << 24);
                    p += 4;
                }
                if (offset == 0 || offset > out.size() || len > total - out.size())
                    return false;
                // Each copy is non-overlapping; grow the already produced
                // pattern exponentially for short repeating backreferences.
                const size_t start = out.size();
                out.resize(start + len);
                size_t copied = std::min(offset, len);
                std::memcpy(out.data() + start, out.data() + start - offset, copied);
                while (copied < len) {
                    const size_t count = std::min(copied, len - copied);
                    std::memcpy(out.data() + start + copied, out.data() + start, count);
                    copied += count;
                }
            }
            if (out.size() > total)
                return false;
        }
        return out.size() == total;
    }

    namespace {
        struct Deflater {
            mz_stream stream{};
            bool initialized = false;
            bool Reset() {
                if (initialized)
                    return mz_deflateReset(&stream) == MZ_OK;
                initialized = mz_deflateInit2(&stream, MZ_DEFAULT_LEVEL, MZ_DEFLATED, -MZ_DEFAULT_WINDOW_BITS,
                                              9, MZ_DEFAULT_STRATEGY) == MZ_OK;
                return initialized;
            }
            ~Deflater() {
                if (initialized)
                    mz_deflateEnd(&stream);
            }
        };
        struct Inflater {
            mz_stream stream{};
            bool initialized = false;
            bool Reset() {
                if (initialized)
                    return mz_inflateReset(&stream) == MZ_OK;
                initialized = mz_inflateInit2(&stream, -MZ_DEFAULT_WINDOW_BITS) == MZ_OK;
                return initialized;
            }
            ~Inflater() {
                if (initialized)
                    mz_inflateEnd(&stream);
            }
        };
    }

    bool RawDeflate(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
        out.clear();
        if (in.size() > std::numeric_limits<unsigned>::max())
            return false;
        thread_local Deflater cache;
        if (!cache.Reset())
            return false;
        auto& stream = cache.stream;
        stream.next_in = in.data();
        stream.avail_in = static_cast<unsigned>(in.size());
        constexpr size_t chunk = 65536;
        int rc;
        do {
            const size_t start = out.size();
            const size_t space = start == 0 ? std::clamp(in.size(), size_t{256}, chunk) : chunk;
            if (space > std::numeric_limits<size_t>::max() - start)
                return false;
            out.resize(start + space);
            stream.next_out = out.data() + start;
            stream.avail_out = static_cast<unsigned>(space);
            rc = mz_deflate(&stream, MZ_FINISH);
            out.resize(start + space - stream.avail_out);
            if (rc != MZ_OK && rc != MZ_STREAM_END) {
                out.clear();
                return false;
            }
        } while (rc != MZ_STREAM_END);
        return true;
    }

    bool RawInflate(const uint8_t* in, size_t inLen, std::vector<uint8_t>& out) {
        out.clear();
        if (inLen > std::numeric_limits<unsigned>::max())
            return false;
        thread_local Inflater cache;
        if (!cache.Reset())
            return false;
        auto& stream = cache.stream;
        stream.next_in = in;
        stream.avail_in = static_cast<unsigned>(inLen);
        constexpr size_t limit = 64 * 1024 * 1024;
        constexpr size_t chunk = 64 * 1024;
        int rc;
        do {
            const size_t start = out.size();
            // One extra byte lets us distinguish an exact-limit stream from
            // an oversized stream without unbounded allocation.
            const size_t preferred = start == 0 ? std::clamp(inLen, size_t{256}, chunk)
                                                : std::min(chunk, std::max(start, size_t{256}));
            const size_t space = std::min(preferred, limit + 1 - start);
            out.resize(start + space);
            stream.next_out = out.data() + start;
            stream.avail_out = static_cast<unsigned>(space);
            rc = mz_inflate(&stream, MZ_SYNC_FLUSH);
            out.resize(start + space - stream.avail_out);
            if ((rc != MZ_OK && rc != MZ_STREAM_END) || out.size() > limit) {
                out.clear();
                return false;
            }
        } while (rc != MZ_STREAM_END);
        return true;
    }

    PreparedBatch Prepare(ReceivedBatch incoming, PacketCipher* cipher, bool compressed,
                          std::span<const uint32_t> barrierIds) {
        PreparedBatch out;
        out.received = incoming.received;
        out.decoding = NetworkClock::now();
        out.bytes = std::move(incoming.bytes);
        if (cipher && cipher->Active() && !cipher->DecryptInPlace(out.bytes)) {
            out.error = "packet checksum mismatch (encryption out of step)";
            return out;
        }
        out.wireBytes = out.bytes.size();
        if (compressed) {
            if (out.bytes.empty()) {
                out.error = "empty batch";
                return out;
            }
            const uint8_t mode = out.bytes.front();
            if (mode == 0xFF) {
                out.offset = 1;
            } else if (mode == 0x00 || mode == 0x01) {
                std::vector<uint8_t> decoded;
                const bool ok = mode == 0x00
                                    ? RawInflate(out.bytes.data() + 1, out.bytes.size() - 1, decoded)
                                    : SnappyDecompress(out.bytes.data() + 1, out.bytes.size() - 1, decoded);
                if (!ok) {
                    out.error = mode == 0x00 ? "batch raw-inflate failed" : "batch snappy decompress failed";
                    return out;
                }
                out.bytes = std::move(decoded);
            } else {
                out.error = "bad compressor byte " + std::to_string(mode);
                return out;
            }
        }
        // Never decode past a codec-changing packet using an old snapshot.
        // Malformed batches also stop prefetching; the owner reports the error.
        if (barrierIds.empty() || out.bytes.size() == out.offset)
            return out;
        wire::Reader reader(out.bytes.data() + out.offset, out.bytes.size() - out.offset);
        wire::FramedPacket frame;
        for (;;) {
            const auto result = wire::ReadFramedPacket(reader, frame);
            if (result == wire::PacketReadResult::End)
                break;
            if (result != wire::PacketReadResult::Packet ||
                (frame.header.ForPrimaryClient() &&
                 std::ranges::find(barrierIds, frame.header.id) != barrierIds.end())) {
                out.barrier = true;
                break;
            }
        }
        out.ready = NetworkClock::now();
        return out;
    }
}
