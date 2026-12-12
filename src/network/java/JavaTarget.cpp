#include "network/java/JavaTarget.hpp"

namespace perlin::java {
    TargetProtocol ProtocolForTarget(std::string_view s) {
        s = str::TrimView(s);
        if (s.starts_with(kScheme1201))
            return TargetProtocol::Java1201;

        if (s.starts_with(kScheme1122))
            return TargetProtocol::Java1122;
        if (s.starts_with(kScheme))
            return TargetProtocol::Java189;
        return TargetProtocol::Bedrock;
    }

    bool IsTarget(std::string_view s) {
        return ProtocolForTarget(s) != TargetProtocol::Bedrock;
    }

    Version VersionForTarget(std::string_view s) {
        const auto protocol = ProtocolForTarget(s);
        if (protocol == TargetProtocol::Java1201)
            return Version::Release1201;

        return protocol == TargetProtocol::Java1122 ? Version::Release1122 : Version::Release189;
    }

    std::string_view Scheme(TargetProtocol protocol) {
        switch (protocol) {
        case TargetProtocol::Java189:
            return kScheme;
        case TargetProtocol::Java1201:
            return kScheme1201;
        case TargetProtocol::Java1122:
            return kScheme1122;
        default:
            return {};
        }
    }

    std::string Address(std::string_view s) {
        s = str::TrimView(s);
        s.remove_prefix(Scheme(ProtocolForTarget(s)).size());
        return std::string(s);
    }

    std::string Target(std::string_view s, TargetProtocol protocol) {
        return std::string(Scheme(protocol)) + Address(s);
    }

    std::string Target(std::string_view s, bool java) {
        return Target(s, java ? TargetProtocol::Java189 : TargetProtocol::Bedrock);
    }

    bool ParseTarget(std::string_view s, std::string& host, uint16_t& port) {
        s = str::TrimView(s);
        s.remove_prefix(Scheme(ProtocolForTarget(s)).size());
        if (s.empty() || s.find_first_of("/?#@ \t\r\n") != std::string_view::npos)
            return false;
        if (!ParseServerAddress(s, host, port))
            return false;
        const bool explicitPort = s.starts_with('[')
                                      ? !s.ends_with(']')
                                      : s.find(':') != std::string_view::npos && s.find(':') == s.rfind(':');
        if (!explicitPort)
            port = 25565;
        else {
            const auto text = s.substr(s.rfind(':') + 1);
            if (text.empty() || text.find_first_not_of("0123456789") != std::string_view::npos)
                return false;
        }
        return !host.empty() && host.size() <= 255;
    }

    bool Loopback(std::string_view host) {
        return host == "127.0.0.1" || host == "::1" || host == "localhost";
    }
}
