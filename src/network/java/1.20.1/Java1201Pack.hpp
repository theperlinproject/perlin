#pragma once

#include "network/java/JavaProtocol.hpp"

namespace perlin::java::v763 {
    struct PackOffer {
        std::string url;
        std::string hash;
        bool required = false;
        std::string prompt;
    };

    struct PackUrl {
        std::string host;
        std::string path;
        uint16_t port = 0;
        bool tls = false;
    };

    enum class PackStatus { Loaded, Declined, Failed, Accepted };

    constexpr size_t kPackLimit = 262144000;

    bool ReadPackOffer(Reader& in, PackOffer& offer);
    Writer PackResponse(PackStatus status);
    bool ParsePackUrl(std::string_view url, PackUrl& target);
    std::string PackDigest(std::string_view data);
    bool ValidatePack(std::string_view archive, const std::string& hash);
}
