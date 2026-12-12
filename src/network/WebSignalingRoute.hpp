#pragma once
#include "network/NetherNetJoin.hpp"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace perlin::http::web {
    inline std::optional<std::string> SignalingRelayUrl(std::string_view base, std::string_view host,
                                                        uint16_t port, bool tls, std::string_view method,
                                                        std::string_view path) {
        if (base.empty() || host.empty() || port == 0 || host.size() > 253 ||
            !std::ranges::all_of(host, [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                       c == '.' || c == '-' || c == ':';
            }))
            return std::nullopt;
        if (method == "GET") {
            if (path != "/v1/join" && !nethernet::ValidJoinRegistrationPath(path))
                return std::nullopt;
        } else if (method == "POST") {
            constexpr std::string_view prefix = "/v1/join/";
            if (!path.starts_with(prefix))
                return std::nullopt;
            const auto id = path.substr(prefix.size());
            if (id.empty() || id.size() > 20 || !std::ranges::all_of(id, [](char c) {
                    return c >= '0' && c <= '9';
                }))
                return std::nullopt;
        } else {
            return std::nullopt;
        }
        return std::string(base) + (tls ? "/https/" : "/http/") + std::string(host) + "/" +
               std::to_string(port) + std::string(path);
    }
}
