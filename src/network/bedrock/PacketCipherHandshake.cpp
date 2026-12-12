#include "network/bedrock/PacketCipher.hpp"
#include "network/bedrock/ClientIdentity.hpp"
#include "util/Json.hpp"
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/x509.h>

namespace perlin {
    bool PacketCipher::InitFromHandshake(const ClientIdentity& identity, const std::string& token,
                                         std::string& error) {
        const size_t a = token.find('.');
        const size_t b = a == std::string::npos ? a : token.find('.', a + 1);
        if (b == std::string::npos) {
            error = "malformed handshake token";
            return false;
        }
        auto header = json::Document::Parse(B64UrlDecode(token.substr(0, a)));
        auto payload = json::Document::Parse(B64UrlDecode(token.substr(a + 1, b - a - 1)));
        if (!header || !payload || !header->root()["x5u"].isString() || !payload->root()["salt"].isString()) {
            error = "handshake token has no key or salt";
            return false;
        }
        const std::string der = B64UrlDecode(header->root()["x5u"].str());
        const unsigned char* p = reinterpret_cast<const unsigned char*>(der.data());
        EVP_PKEY* pkey = d2i_PUBKEY(nullptr, &p, static_cast<long>(der.size()));
        if (!pkey) {
            error = "bad server public key";
            return false;
        }
        EC_KEY* peer = EVP_PKEY_get1_EC_KEY(pkey);
        EVP_PKEY_free(pkey);
        if (!peer || !identity.Key()) {
            error = "no EC key for the handshake";
            if (peer)
                EC_KEY_free(peer);
            return false;
        }
        uint8_t secret[64];
        const int secretLen =
            ECDH_compute_key(secret, sizeof(secret), EC_KEY_get0_public_key(peer), identity.Key(), nullptr);
        EC_KEY_free(peer);
        if (secretLen <= 0) {
            error = "ECDH failed";
            return false;
        }
        const std::string salt = B64UrlDecode(payload->root()["salt"].str());
        std::string input = salt;
        input.append(reinterpret_cast<char*>(secret), size_t(secretLen));
        uint8_t key[32];
        unsigned int len = 0;
        EVP_Digest(input.data(), input.size(), key, &len, EVP_sha256(), nullptr);
        if (!InitWithKey(key)) {
            error = "could not start AES";
            return false;
        }
        return true;
    }

}
