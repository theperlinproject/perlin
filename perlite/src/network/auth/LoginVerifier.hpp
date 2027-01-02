#pragma once
#include "util/Json.hpp"

#include <string>
#include <vector>

namespace perlin::server::auth {

    const std::vector<std::string>& DefaultRootKeys();

    struct Login {
        bool chainValid = false;
        bool xboxVerified = false;
        std::string name, xuid, uuid;
        std::string clientKey;
        json::Document clientData;
        bool clientDataValid = false;
        std::string error;
    };

    Login VerifyLogin(const std::string& identity, const std::string& clientToken,
                      const std::vector<std::string>& rootKeys);
    // Reads the login of a client in this process, whose signatures would only prove it to itself.
    Login ReadLocalLogin(const std::string& identity, const std::string& clientToken);

    bool SetTokenKeys(const std::string& issuer, json::View jwks);
    bool TokenKeysReady();
    void StartTokenKeyRefresh();

    bool VerifyOfferBinding(const std::string& offerSdp, const std::string& clientKey, std::string& error);
}
