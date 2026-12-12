#pragma once

#include "network/java/JavaTextures.hpp"

#include <string>
#include <span>
#include <cstdint>

namespace perlin::java_session_detail {
    inline std::string HexUuid(std::span<const uint8_t> bytes) {
        static constexpr char hex[] = "0123456789abcdef";
        std::string text;
        for (size_t i = 0; i < bytes.size(); ++i) {
            if (i == 4 || i == 6 || i == 8 || i == 10)
                text += '-';
            text += hex[bytes[i] >> 4];
            text += hex[bytes[i] & 15];
        }
        return text;
    }

    inline bool SaneColumn(int x, int z) {
        return x >= -1875000 && x <= 1875000 && z >= -1875000 && z <= 1875000;
    }

    inline std::string SkinCacheKey(const java::Textures& t) {
        return t.skin + "|" + t.cape + (t.slim ? "|slim" : "|classic");
    }
}
