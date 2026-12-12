#pragma once
#include "network/TokenStore.hpp"
#include <openssl/ec.h>
#include <vector>

namespace perlin::xbox::detail {
    struct Url {
        std::string host;
        uint16_t port = 443;
        bool tls = true;
        std::string path = "/";
        std::string Full() const;
    };

    using Policy = auth::SignaturePolicy;
    std::string UrlEnc(const std::string& s);
    bool ParseUrl(std::string s, Url& out);
    bool GlobMatch(const std::string& pattern, const std::string& text);
    std::string SignWith(EC_KEY* key, const Policy& policy, const std::string& method,
                         const std::string& path, const std::vector<std::string>& headerValues,
                         const std::string& body, int64_t unixNanos);
    EC_KEY* NewProofKey();
    std::string KeyToPem(EC_KEY* key);
    EC_KEY* KeyFromPem(const std::string& pem);
    bool KeyFromPemValid(const std::string& pem);
    std::string JwkJson(EC_KEY* key);

}
