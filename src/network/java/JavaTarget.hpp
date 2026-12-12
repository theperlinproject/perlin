#pragma once
#include "util/ServerAddress.hpp"
#include "network/java/JavaVersions.hpp"
namespace perlin::java {
    enum class TargetProtocol : uint32_t { Bedrock = 0, Java189 = 47, Java1122 = 340, Java1201 = 763 };
    inline constexpr std::string_view kScheme = "java://";
    inline constexpr std::string_view kScheme1122 = "java+340://";
    constexpr std::string_view kScheme1201 = "java-1.20.1://";

    TargetProtocol ProtocolForTarget(std::string_view s);
    bool IsTarget(std::string_view s);
    Version VersionForTarget(std::string_view s);
    std::string_view Scheme(TargetProtocol protocol);
    std::string Address(std::string_view s);
    std::string Target(std::string_view s, TargetProtocol protocol);
    std::string Target(std::string_view s, bool java);
    bool ParseTarget(std::string_view s, std::string& host, uint16_t& port);
    bool Loopback(std::string_view host);
}
