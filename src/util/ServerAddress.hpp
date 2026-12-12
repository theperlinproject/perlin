#pragma once
#include "util/Strings.hpp"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace perlin {
    inline bool ParseServerAddress(std::string_view raw, std::string& host, uint16_t& port) {
        const std::string_view text = str::TrimView(raw);
        host = text;
        port = 19132;
        std::string_view portText;
        if (text.starts_with('[')) {
            const size_t close = text.find(']');
            if (close == std::string_view::npos)
                return false;
            host = text.substr(1, close - 1);
            if (close + 1 == text.size())
                return !host.empty();
            if (text[close + 1] != ':')
                return false;
            portText = text.substr(close + 2);
        } else {
            const size_t colon = text.rfind(':');

            if (colon == std::string_view::npos || text.find(':') != colon)
                return !host.empty();
            host = text.substr(0, colon);
            portText = text.substr(colon + 1);
        }
        portText = str::TrimView(portText);
        int value = 0;
        const auto [end, ec] = std::from_chars(portText.data(), portText.data() + portText.size(), value);
        if (ec != std::errc() || end == portText.data() || value <= 0 || value > 65535)
            return false;
        port = static_cast<uint16_t>(value);
        return !host.empty();
    }

    struct SignalingRoute {
        uint16_t port = 0;
        uint16_t fallbackPort = 0;
        bool https = true;
        // No scheme was given: like the game, fall back to plain HTTP when
        // HTTPS cannot reach the signaling server.
        bool httpFallback = false;
    };

    struct ServerTarget {
        std::string host;
        uint16_t gamePort = 0;
        SignalingRoute signaling;
    };

    inline std::optional<ServerTarget> ParseServerTarget(std::string_view address, bool forceHttps = false) {
        address = str::TrimView(address);
        const bool explicitHttps = address.starts_with("https://");
        const bool explicitHttp = address.starts_with("http://");
        if (explicitHttps || explicitHttp)
            address.remove_prefix(explicitHttps ? 8 : 7);
        while (address.ends_with('/'))
            address.remove_suffix(1);

        ServerTarget target;
        if (!ParseServerAddress(address, target.host, target.gamePort))
            return std::nullopt;
        const bool loopback =
            target.host == "localhost" || target.host == "127.0.0.1" || target.host == "::1";
        const bool https = forceHttps || explicitHttps || (!explicitHttp && !loopback);
        const auto colon = address.find(':');
        const bool explicitPort = address.starts_with('[')
                                      ? !address.ends_with(']')
                                      : colon != std::string_view::npos && colon == address.rfind(':');
        target.signaling = {target.gamePort, 0, https,
                            !explicitHttps && !explicitHttp && !forceHttps && !loopback};
        if (https && !explicitPort && (explicitHttps || forceHttps)) {
            target.signaling.port = 443;
        } else if (https && target.gamePort == 19132) {
            target.signaling.fallbackPort = 443;
        }
        return target;
    }
}
