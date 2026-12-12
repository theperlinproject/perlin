#include "network/java/JavaProtocol.hpp"
#include <openssl/evp.h>
#ifdef PERLIN_JAVA_TEST_ZLIB
#include <zlib.h>
#define mz_compressBound compressBound
#define mz_compress2 compress2
#define mz_uncompress uncompress
#define mz_ulong uLong
#define MZ_OK Z_OK
#else
#include <miniz.h>
#endif
namespace perlin::java {
    Bytes Frame(uint32_t id, std::span<const uint8_t> body, int compression) {
        if (body.size() >= kMaxPacket)
            return {};
        Writer payload;
        payload.Var(id);
        payload.Raw(body);
        Writer data;
        if (compression >= 0) {
            if (payload.bytes.size() >= static_cast<size_t>(compression)) {
                mz_ulong n = mz_compressBound(static_cast<mz_ulong>(payload.bytes.size()));
                Bytes compressed(n);
                if (mz_compress2(compressed.data(), &n, payload.bytes.data(),
                                 static_cast<mz_ulong>(payload.bytes.size()), 1) != MZ_OK)
                    return {};
                compressed.resize(n);
                data.Var(static_cast<uint32_t>(payload.bytes.size()));
                data.Raw(compressed);
            } else {
                data.Var(0);
                data.Raw(payload.bytes);
            }
        } else
            data.Raw(payload.bytes);
        if (data.bytes.size() > 0x1fffff)
            return {};
        Writer out;
        out.Array(data.bytes);
        return std::move(out.bytes);
    }
    Decode Extract(Bytes& pending, size_t& offset, Bytes& packet, int compression) {
        if (offset > pending.size())
            return Decode::Invalid;
        uint32_t len = 0;
        unsigned prefix = 0;
        for (; prefix < 3; prefix++) {
            if (offset + prefix >= pending.size())
                return Decode::NeedMore;
            uint8_t b = pending[offset + prefix];
            len |= uint32_t(b & 127) << (7 * prefix);
            if (!(b & 128)) {
                ++prefix;
                break;
            }
            if (prefix == 2)
                return Decode::Invalid;
        }
        if (!len || len > kMaxPacket)
            return Decode::Invalid;
        if (pending.size() - offset - prefix < len)
            return Decode::NeedMore;
        Reader in{std::span<const uint8_t>(pending).subspan(offset + prefix, len)};
        if (compression >= 0) {
            uint32_t plain = in.Var();
            if (!in.ok || plain > kMaxPacket || (plain && plain < static_cast<uint32_t>(compression)))
                return Decode::Invalid;
            if (plain) {
                packet.resize(plain);
                mz_ulong n = plain;
                auto b = in.Raw(in.Remaining());
                if (mz_uncompress(packet.data(), &n, b.data(), static_cast<mz_ulong>(b.size())) != MZ_OK ||
                    n != plain)
                    return Decode::Invalid;
            } else {
                auto b = in.Raw(in.Remaining());
                packet.assign(b.begin(), b.end());
            } // NettyCompressionDecoder accepts uncompressed bodies of any size.
        } else
            packet.assign(in.data.begin(), in.data.end());
        if (packet.empty())
            return Decode::Invalid;
        offset += prefix + len;
        return Decode::Packet;
    }
    std::string Sha1Hex(std::span<const uint8_t> data) {
        unsigned char hash[EVP_MAX_MD_SIZE];
        unsigned n = 0;
        if (EVP_Digest(data.data(), data.size(), hash, &n, EVP_sha1(), nullptr) != 1 || n != 20)
            return {};
        static constexpr char digits[] = "0123456789abcdef";
        std::string out;
        for (unsigned i = 0; i < n; ++i) {
            out += digits[hash[i] >> 4];
            out += digits[hash[i] & 15];
        }
        return out;
    }
    std::string SignedSha1(std::string_view serverId, std::span<const uint8_t> secret,
                           std::span<const uint8_t> key) {
        Writer all;
        all.bytes.insert(all.bytes.end(), serverId.begin(), serverId.end());
        all.Raw(secret);
        all.Raw(key);
        unsigned char hash[EVP_MAX_MD_SIZE];
        unsigned n = 0;
        if (EVP_Digest(all.bytes.data(), all.bytes.size(), hash, &n, EVP_sha1(), nullptr) != 1 || n != 20)
            return {};
        const bool negative = (hash[0] & 128) != 0;
        if (negative) {
            unsigned carry = 1;
            for (int i = 19; i >= 0; i--) {
                unsigned v = (hash[i] ^ 255u) + carry;
                hash[i] = static_cast<uint8_t>(v);
                carry = v >> 8;
            }
        }
        static constexpr char digits[] = "0123456789abcdef";
        std::string out;
        bool started = false;
        for (unsigned i = 0; i < n; i++)
            for (unsigned v : {unsigned(hash[i] >> 4), unsigned(hash[i] & 15)})
                if (v || started) {
                    out += digits[v];
                    started = true;
                }
        if (out.empty())
            return "0";
        return negative ? "-" + out : out;
    }
}
