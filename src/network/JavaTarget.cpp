#include "network/JavaTarget.hpp"

namespace perlin::java {
    constexpr std::string_view kScheme = "java://";
    constexpr std::string_view kScheme1201 = "java-1.20.1://";
    int ProtocolIndex(std::string_view s) {
        s = str::TrimView(s);
        return s.starts_with(kScheme1201) ? 2 : s.starts_with(kScheme) ? 1 : 0;
    }

    bool IsTarget(std::string_view s) {
        return ProtocolIndex(s) != 0;
    }

    std::string Address(std::string_view s) {
        s = str::TrimView(s);
        if (IsTarget(s))
            s.remove_prefix(ProtocolIndex(s) == 2 ? kScheme1201.size() : kScheme.size());
        return std::string(s);
    }

    std::string Target(std::string_view s, int protocol) {
        auto address = Address(str::TrimView(s));
        return protocol ? std::string(protocol == 2 ? kScheme1201 : kScheme) + address : address;
    }

    bool ParseTarget(std::string_view s, std::string& host, uint16_t& port) {
        s = str::TrimView(s);
        if (IsTarget(s))
            s.remove_prefix(ProtocolIndex(s) == 2 ? kScheme1201.size() : kScheme.size());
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
