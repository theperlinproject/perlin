#include "network/bedrock/PacketCipher.hpp"

#include <openssl/evp.h>
#include <openssl/crypto.h>
#include <limits>

#include <cstring>

namespace perlin {
    struct PacketCipher::Impl {
        EVP_CIPHER_CTX* enc = nullptr;
        EVP_CIPHER_CTX* dec = nullptr;
        EVP_MD_CTX* sendHash = nullptr;
        EVP_MD_CTX* recvHash = nullptr;
        uint8_t key[32] = {};
        uint64_t sendCounter = 0;
        uint64_t recvCounter = 0;

        ~Impl() {
            if (enc)
                EVP_CIPHER_CTX_free(enc);
            if (dec)
                EVP_CIPHER_CTX_free(dec);
            if (sendHash)
                EVP_MD_CTX_free(sendHash);
            if (recvHash)
                EVP_MD_CTX_free(recvHash);
            OPENSSL_cleanse(key, sizeof(key));
        }

        static bool Checksum(EVP_MD_CTX* ctx, uint64_t counter, const uint8_t* data, size_t n,
                             const uint8_t* key, uint8_t out[8]) {
            uint8_t c[8];
            for (int i = 0; i < 8; i++)
                c[i] = uint8_t(counter >> (8 * i));
            unsigned char digest[32];
            unsigned int len = 0;
            if (!ctx || EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr) != 1 ||
                EVP_DigestUpdate(ctx, c, 8) != 1 || EVP_DigestUpdate(ctx, data, n) != 1 ||
                EVP_DigestUpdate(ctx, key, 32) != 1 || EVP_DigestFinal_ex(ctx, digest, &len) != 1 ||
                len != 32)
                return false;
            std::memcpy(out, digest, 8);
            return true;
        }
    };

    PacketCipher::PacketCipher() : impl(std::make_unique<Impl>()) {}
    PacketCipher::~PacketCipher() = default;

    bool PacketCipher::InitWithKey(const uint8_t key[32]) {
        active = false;
        Impl& s = *impl;
        if (!s.sendHash)
            s.sendHash = EVP_MD_CTX_new();
        if (!s.recvHash)
            s.recvHash = EVP_MD_CTX_new();
        if (!s.sendHash || !s.recvHash)
            return false;
        std::memcpy(s.key, key, 32);
        uint8_t iv[16];
        std::memcpy(iv, key, 12);
        iv[12] = 0;
        iv[13] = 0;
        iv[14] = 0;
        iv[15] = 2;
        for (EVP_CIPHER_CTX** ctx : {&s.enc, &s.dec}) {
            if (*ctx)
                EVP_CIPHER_CTX_free(*ctx);
            *ctx = EVP_CIPHER_CTX_new();
            if (!*ctx || EVP_EncryptInit_ex(*ctx, EVP_aes_256_ctr(), nullptr, key, iv) != 1)
                return false;
        }
        s.sendCounter = s.recvCounter = 0;
        active = true;
        return true;
    }

    std::vector<uint8_t> PacketCipher::Encrypt(const std::vector<uint8_t>& plain) {
        auto out = plain;
        if (!EncryptInPlace(out))
            out.clear();
        return out;
    }

    bool PacketCipher::EncryptInPlace(std::vector<uint8_t>& plain) {
        if (!active || plain.size() > static_cast<size_t>(std::numeric_limits<int>::max()) - 8)
            return false;
        Impl& s = *impl;
        const size_t n = plain.size();
        plain.resize(n + 8);
        if (!Impl::Checksum(s.sendHash, s.sendCounter, plain.data(), n, s.key, plain.data() + n))
            return false;
        int outLen = 0;
        if (EVP_EncryptUpdate(s.enc, plain.data(), &outLen, plain.data(), static_cast<int>(plain.size())) !=
                1 ||
            static_cast<size_t>(outLen) != plain.size())
            return false;
        ++s.sendCounter;
        return true;
    }

    bool PacketCipher::Decrypt(const std::vector<uint8_t>& cipher, std::vector<uint8_t>& plain) {
        plain = cipher;
        return DecryptInPlace(plain);
    }

    bool PacketCipher::DecryptInPlace(std::vector<uint8_t>& plain) {
        if (!active || plain.size() < 8 ||
            plain.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
            return false;
        Impl& s = *impl;
        int outLen = 0;
        if (EVP_EncryptUpdate(s.dec, plain.data(), &outLen, plain.data(), static_cast<int>(plain.size())) !=
                1 ||
            static_cast<size_t>(outLen) != plain.size())
            return false;
        const size_t n = plain.size() - 8;
        uint8_t sum[8];
        if (!Impl::Checksum(s.recvHash, s.recvCounter++, plain.data(), n, s.key, sum))
            return false;
        const bool ok = CRYPTO_memcmp(sum, plain.data() + n, 8) == 0;
        plain.resize(n);
        return ok;
    }
}
