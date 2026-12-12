#pragma once
#include "util/JsonValue.hpp"
#include <cstdint>
#include <string>
#include <string_view>

namespace perlin::java {
    inline std::string CanonicalUuid(std::string_view uuid) {
        std::string hex;
        for (char c : uuid) {
            if (c == '-')
                continue;
            if (c >= 'A' && c <= 'F')
                c += 32;
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) || hex.size() >= 32)
                return {};
            hex += c;
        }
        if (hex.size() != 32)
            return {};
        for (int i : {20, 16, 12, 8})
            hex.insert(i, 1, '-');
        return hex;
    }
    inline bool DefaultSlim(std::string_view uuid) {
        auto canonical = CanonicalUuid(uuid);
        if (canonical.empty())
            return false;
        unsigned parity = 0;
        for (size_t i : {size_t(7), size_t(17), size_t(27), size_t(35)}) {
            char c = canonical[i];
            parity ^= unsigned(c <= '9' ? c - '0' : c - 'a' + 10);
        }
        return (parity & 1) != 0;
    }
    // Never issue arbitrary HTTP requests from untrusted player-list properties. Legacy HTTP URLs
    // are upgraded to HTTPS on Mojang's texture CDN, and no user-supplied headers are forwarded.
    inline std::string TexturePath(std::string_view url) {
        constexpr std::string_view https = "https://textures.minecraft.net/texture/",
                                   http = "http://textures.minecraft.net/texture/";
        if (url.starts_with(https))
            url.remove_prefix(https.size());
        else if (url.starts_with(http))
            url.remove_prefix(http.size());
        else
            return {};
        if (url.size() < 32 || url.size() > 64)
            return {};
        for (char c : url)
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
                return {};
        return "/texture/" + std::string(url);
    }
    inline bool DecodeTextureBase64(std::string_view encoded, std::string& out) {
        out.clear();
        if (encoded.empty() || encoded.size() > 65536 || encoded.size() % 4 != 0)
            return false;
        auto value = [](char c) -> int {
            if (c >= 'A' && c <= 'Z')
                return c - 'A';
            if (c >= 'a' && c <= 'z')
                return c - 'a' + 26;
            if (c >= '0' && c <= '9')
                return c - '0' + 52;
            if (c == '+')
                return 62;
            if (c == '/')
                return 63;
            return -1;
        };
        out.reserve(encoded.size() / 4 * 3);
        for (size_t i = 0; i < encoded.size(); i += 4) {
            int a = value(encoded[i]), b = value(encoded[i + 1]);
            int c = encoded[i + 2] == '=' ? -2 : value(encoded[i + 2]),
                d = encoded[i + 3] == '=' ? -2 : value(encoded[i + 3]);
            if (a < 0 || b < 0 || c == -1 || d == -1 || (c == -2 && d != -2) ||
                ((c == -2 || d == -2) && i + 4 != encoded.size()))
                return false;
            if ((c == -2 && (b & 15)) || (d == -2 && c >= 0 && (c & 3)))
                return false;
            out += char((a << 2) | (b >> 4));
            if (c >= 0)
                out += char((b << 4) | (c >> 2));
            if (d >= 0)
                out += char((c << 6) | d);
        }
        return true;
    }
    struct Textures {
        std::string skin, cape;
        bool slim = false;
        bool operator==(const Textures&) const = default;
        bool Empty() const {
            return skin.empty() && cape.empty();
        }
    };
    inline Textures ParseTextures(std::string_view encoded, std::string_view uuid) {
        Textures result;
        result.slim = DefaultSlim(uuid);
        std::string decoded, error;
        json::Value root;
        if (!DecodeTextureBase64(encoded, decoded) || !json::Value::Parse(decoded, root, error))
            return result;
        const auto* textures = root.Find("textures");
        if (!textures || !textures->IsObject())
            return result;
        const auto path = [](const json::Value* entry) {
            const auto* url = entry ? entry->Find("url") : nullptr;
            return url ? TexturePath(url->StringOr("")) : std::string{};
        };
        const auto* skin = textures->Find("SKIN");
        result.skin = path(skin);
        result.cape = path(textures->Find("CAPE"));
        if (!result.skin.empty()) {
            const auto* metadata = skin->Find("metadata");
            const auto* model = metadata ? metadata->Find("model") : nullptr;
            result.slim = model && model->StringOr("") == "slim";
        }
        return result;
    }
    inline bool ValidTexturePng(std::string_view bytes, bool cape) {
        if (bytes.size() < 33 || bytes.size() > 2 * 1024 * 1024 ||
            bytes.substr(0, 8) != std::string_view("\x89PNG\r\n\x1a\n", 8) || bytes.substr(12, 4) != "IHDR")
            return false;
        const auto u32 = [&](size_t off) {
            uint32_t n = 0;
            for (int i = 0; i < 4; i++)
                n = (n << 8) | static_cast<unsigned char>(bytes[off + i]);
            return n;
        };
        if (u32(8) != 13)
            return false;
        const auto w = u32(16), h = u32(20);
        return cape ? ((w == 64 || w == 128 || w == 256) && h == w / 2) : w == 64 && (h == 32 || h == 64);
    }
}
