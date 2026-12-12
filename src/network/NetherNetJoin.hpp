#pragma once
#include "network/Transport.hpp"
#include <algorithm>
#include <optional>
#include <string_view>

namespace perlin::nethernet {
    std::optional<NetherNetServerInfo> ParseJoinAdvertisement(std::string_view body);

    inline bool ValidJoinVersion(std::string_view version) {
        if (version.empty() || version.size() > 32)
            return false;
        int dots = 0;
        bool digit = false;
        for (char c : version) {
            if (c >= '0' && c <= '9')
                digit = true;
            else if (c == '.' && digit && dots < 3) {
                ++dots;
                digit = false;
            } else
                return false;
        }
        return digit && dots > 0;
    }
    inline bool ValidDecimal(std::string_view value, size_t limit) {
        return !value.empty() && value.size() <= limit && std::ranges::all_of(value, [](char c) {
            return c >= '0' && c <= '9';
        });
    }
    struct JoinPreference {
        int previousProtocol = 0;
        std::string previousVersion;
        int overrideProtocol = 0;
        std::string overrideVersion;
        bool transfer = false;
        bool retryCurrent = false;
    };
    struct JoinProfile {
        int protocol = kBedrockProtocol;
        std::string version = kBedrockVersion;
    };
    inline bool SupportedProtocol(int protocol) {
        return protocol >= kOldestBedrockProtocol && protocol <= kBedrockProtocol;
    }
    inline std::optional<JoinProfile> SelectJoinProfile(const NetherNetServerInfo& info,
                                                        const JoinPreference& preference = {}) {
        const auto valid = [](int protocol, std::string_view version) {
            return SupportedProtocol(protocol) && ValidJoinVersion(version);
        };
        if (preference.overrideProtocol > 0) {
            const int protocol = preference.overrideProtocol;
            if (protocol == kBedrockProtocol)
                return JoinProfile{};
            if (valid(protocol, preference.overrideVersion))
                return JoinProfile{protocol, preference.overrideVersion};
            if (protocol == info.protocol && valid(protocol, info.version))
                return JoinProfile{protocol, info.version};
            return std::nullopt;
        }
        if (preference.retryCurrent || info.protocol == kBedrockProtocol)
            return JoinProfile{};
        if (valid(info.protocol, info.version))
            return JoinProfile{info.protocol, info.version};
        // A transfer proxy may publish 121/1.0, an empty version or protocol 0.
        // Retain a complete, supported previous profile until a real login rejects it.
        if (preference.transfer && valid(preference.previousProtocol, preference.previousVersion))
            return JoinProfile{preference.previousProtocol, preference.previousVersion};
        return JoinProfile{};
    }
    inline bool ApplyJoinProfile(NetherNetServerInfo& info, const JoinPreference& preference) {
        const auto selected = SelectJoinProfile(info, preference);
        if (!selected)
            return false;
        info.advertisedProtocol = info.protocol;
        info.advertisedVersion = info.version;
        info.protocol = selected->protocol;
        info.version = selected->version;
        return true;
    }
    inline std::string JoinRegistrationPath(const NetherNetServerInfo& info, uint64_t id) {
        const auto profile = SelectJoinProfile(info).value_or(JoinProfile{});
        return "/v1/join?version=" + profile.version + "&protocol=" + std::to_string(profile.protocol) +
               "&platform=1&id=" + std::to_string(id);
    }
    inline bool ValidJoinRegistrationPath(std::string_view path) {
        constexpr std::string_view prefix = "/v1/join?version=";
        if (!path.starts_with(prefix))
            return false;
        path.remove_prefix(prefix.size());
        const auto protocol = path.find("&protocol=");
        if (protocol == path.npos || !ValidJoinVersion(path.substr(0, protocol)))
            return false;
        path.remove_prefix(protocol + std::string_view("&protocol=").size());
        const auto platform = path.find("&platform=1&id=");
        if (platform == path.npos || !ValidDecimal(path.substr(0, platform), 10))
            return false;
        path.remove_prefix(platform + std::string_view("&platform=1&id=").size());
        return ValidDecimal(path, 20);
    }
}
