#pragma once
#include "util/ServerAddress.hpp"
namespace perlin::java {
    int ProtocolIndex(std::string_view s);
    bool IsTarget(std::string_view s);
    std::string Address(std::string_view s);
    std::string Target(std::string_view s, int protocol);
    bool ParseTarget(std::string_view s, std::string& host, uint16_t& port);
    bool Loopback(std::string_view host);
}
