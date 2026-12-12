#pragma once
#include "network/java/JavaVersions.hpp"
#include <bit>
#include <cstdint>
#include <cmath>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <limits>
#include <algorithm>
#include <cctype>

namespace perlin::java {
    inline constexpr int kProtocol = static_cast<int>(Version::Release189);
    inline constexpr size_t kMaxPacket = 8u << 20;
    using Bytes = std::vector<uint8_t>;
    struct Writer {
        Bytes bytes;
        void U8(uint8_t x) {
            bytes.push_back(x);
        }
        void U16(uint16_t x) {
            U8(static_cast<uint8_t>(x >> 8));
            U8(static_cast<uint8_t>(x));
        }
        void U32(uint32_t x) {
            U16(static_cast<uint16_t>(x >> 16));
            U16(static_cast<uint16_t>(x));
        }
        void U64(uint64_t x) {
            U32(static_cast<uint32_t>(x >> 32));
            U32(static_cast<uint32_t>(x));
        }
        void F32(float x) {
            U32(std::bit_cast<uint32_t>(x));
        }
        void F64(double x) {
            U64(std::bit_cast<uint64_t>(x));
        }
        void Var(uint32_t x) {
            do {
                uint8_t v = x & 127;
                x >>= 7;
                U8(v | (x ? 128 : 0));
            } while (x);
        }
        void Raw(std::span<const uint8_t> x) {
            bytes.insert(bytes.end(), x.begin(), x.end());
        }
        void Array(std::span<const uint8_t> x) {
            Var(static_cast<uint32_t>(x.size()));
            Raw(x);
        }
        void String(std::string_view s) {
            Var(static_cast<uint32_t>(s.size()));
            bytes.insert(bytes.end(), s.begin(), s.end());
        }
        void Position(int x, int y, int z) {
            U64((uint64_t(x) & 0x3ffffff) << 38 | (uint64_t(y) & 0xfff) << 26 | (uint64_t(z) & 0x3ffffff));
        }
    };
    struct Reader {
        std::span<const uint8_t> data;
        size_t at = 0;
        bool ok = true;
        size_t Remaining() const {
            return data.size() - at;
        }
        std::span<const uint8_t> Raw(size_t n) {
            if (!ok || n > Remaining()) {
                ok = false;
                return {};
            }
            auto s = data.subspan(at, n);
            at += n;
            return s;
        }
        uint8_t U8() {
            auto x = Raw(1);
            return x.empty() ? 0 : x[0];
        }
        uint16_t U16() {
            uint16_t a = U8();
            return (a << 8) | U8();
        }
        uint32_t U32() {
            uint32_t a = U16();
            return (a << 16) | U16();
        }
        uint64_t U64() {
            uint64_t a = U32();
            return (a << 32) | U32();
        }
        float F32() {
            return std::bit_cast<float>(U32());
        }
        double F64() {
            return std::bit_cast<double>(U64());
        }
        uint32_t Var() {
            uint32_t x = 0;
            for (unsigned i = 0; i < 5; i++) {
                uint8_t b = U8();
                if (!ok || (i == 4 && (b & 0xf0))) {
                    ok = false;
                    return 0;
                }
                x |= uint32_t(b & 127) << (7 * i);
                if (!(b & 128))
                    return x;
            }
            ok = false;
            return 0;
        }
        std::span<const uint8_t> Array(size_t max = kMaxPacket) {
            size_t n = Var();
            if (n > max) {
                ok = false;
                return {};
            }
            return Raw(n);
        }
        std::string String(size_t max = 32767 * 4) {
            auto b = Array(max);
            return std::string(b.begin(), b.end());
        }
        void Position(int& x, int& y, int& z) {
            uint64_t p = U64();
            auto sx = [](uint64_t v, unsigned n) {
                return int(int64_t(v << (64 - n)) >> (64 - n));
            };
            x = sx(p >> 38, 26);
            y = sx((p >> 26) & 4095, 12);
            z = sx(p & 0x3ffffff, 26);
        }
    };
    enum class Decode { NeedMore, Packet, Invalid };
    Bytes Frame(uint32_t id, std::span<const uint8_t> body, int compression);
    Decode Extract(Bytes& pending, size_t& offset, Bytes& packet, int compression);
    // Guava Hashing.sha1().hashBytes(...).toString(): lowercase hex.
    std::string Sha1Hex(std::span<const uint8_t> data);
    std::string SignedSha1(std::string_view serverId, std::span<const uint8_t> secret,
                           std::span<const uint8_t> key);
    // Java strings are limited in UTF-16 code units; supplementary characters count twice.
    inline size_t Utf16Length(std::string_view s) {
        size_t n = 0;
        for (unsigned char c : s) {
            if ((c & 0xc0) != 0x80)
                n += (c >= 0xf0) ? 2 : 1;
        }
        return n;
    }
    // java.util.UUID.fromString accepts five dash-separated hexadecimal groups.
    inline bool LooseUuid(std::string_view s) {
        int groups = 1;
        size_t run = 0;
        if (s.empty() || s.size() > 36)
            return false;
        for (char c : s) {
            if (c == '-') {
                if (!run || ++groups > 5)
                    return false;
                run = 0;
                continue;
            }
            if (!std::isxdigit(static_cast<unsigned char>(c)) || ++run > 16)
                return false;
        }
        return groups == 5 && run;
    }
    inline bool ValidUsername(std::string_view s) {
        return !s.empty() && s.size() <= 16 && std::ranges::all_of(s, [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        });
    }
}
