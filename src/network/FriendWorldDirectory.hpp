#pragma once
#include "network/Http.hpp"
#include "util/Json.hpp"
#include <map>

namespace perlin::friendworld::directory {
    constexpr int kConnectionWebSocket = 3;
    constexpr int kConnectionJsonRpc = 7;
    struct Connection {
        int type = 0;
        std::string hostNetworkId;
    };
    std::string QuoteBigIds(const std::string& body);
    http::Response Mpsd(const char* method, const std::string& path, const std::string& body,
                        const std::string& authorization,
                        const std::map<std::string, std::string>& extra = {});
    std::string Failure(const http::Response& r, const char* what);
    bool PickConnection(const json::View custom, Connection& out);
    std::string SessionPath(std::string location);

}
