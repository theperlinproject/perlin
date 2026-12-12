#include "network/XboxRequests.hpp"
#include "network/XboxAuth.hpp"
#include "network/bedrock/ClientIdentity.hpp"
#include "util/Strings.hpp"
#include "util/UtcTime.hpp"

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/pem.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>

namespace perlin::xbox::detail {
    std::string UrlEnc(const std::string& s) {
        static const char* hex = "0123456789ABCDEF";
        std::string out;
        for (unsigned char c : s) {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
                out += static_cast<char>(c);
            else {
                out += '%';
                out += hex[c >> 4];
                out += hex[c & 15];
            }
        }
        return out;
    }

    std::string Url::Full() const {
        return std::string(tls ? "https://" : "http://") + host + path;
    }
    bool ParseUrl(std::string s, Url& out) {
        out = {};
        if (s.starts_with("https://")) {
            s = s.substr(8);
        } else if (s.starts_with("http://")) {
            s = s.substr(7);
            out.tls = false;
            out.port = 80;
        } else {
            return false;
        }
        const size_t slash = s.find('/');
        std::string hostPort = slash == std::string::npos ? s : s.substr(0, slash);
        out.path = slash == std::string::npos ? "/" : s.substr(slash);
        const size_t colon = hostPort.rfind(':');
        if (colon != std::string::npos) {
            out.port = static_cast<uint16_t>(std::atoi(hostPort.c_str() + colon + 1));
            hostPort.resize(colon);
        }
        out.host = hostPort;
        return !out.host.empty();
    }

    bool GlobMatch(const std::string& pattern, const std::string& text) {
        size_t p = 0, t = 0, star = std::string::npos, mark = 0;
        while (t < text.size()) {
            if (p < pattern.size() && pattern[p] == '*') {
                star = p++;
                mark = t;
            } else if (p < pattern.size() && pattern[p] == text[t]) {
                p++;
                t++;
            } else if (star != std::string::npos) {
                p = star + 1;
                t = ++mark;
            } else {
                return false;
            }
        }
        while (p < pattern.size() && pattern[p] == '*')
            p++;
        return p == pattern.size();
    }

    void PutBe32(std::string& out, uint32_t v) {
        for (int i = 3; i >= 0; i--)
            out += static_cast<char>((v >> (i * 8)) & 0xFF);
    }
    void PutBe64(std::string& out, uint64_t v) {
        for (int i = 7; i >= 0; i--)
            out += static_cast<char>((v >> (i * 8)) & 0xFF);
    }

    uint64_t WindowsTime(int64_t unixNanos) {
        return static_cast<uint64_t>(unixNanos / 100 + 116444736000000000LL);
    }

    std::string Digest(const Policy& policy, const std::string& method, const std::string& path,
                       const std::vector<std::string>& headerValues, const std::string& body,
                       int64_t unixNanos) {
        std::string data;
        PutBe32(data, policy.version);
        data += '\0';
        PutBe64(data, WindowsTime(unixNanos));
        data += '\0';
        data += method;
        data += '\0';
        data += path;
        data += '\0';
        for (const std::string& h : headerValues) {
            data += h;
            data += '\0';
        }
        data.append(body, 0, policy.maxBody == 0 ? body.size() : std::min(policy.maxBody, body.size()));
        data += '\0';
        unsigned char digest[32];
        unsigned int len = 0;
        EVP_Digest(data.data(), data.size(), digest, &len, EVP_sha256(), nullptr);
        return std::string(reinterpret_cast<char*>(digest), 32);
    }

    std::string SignWith(EC_KEY* key, const Policy& policy, const std::string& method,
                         const std::string& path, const std::vector<std::string>& headerValues,
                         const std::string& body, int64_t unixNanos) {
        const std::string digest = Digest(policy, method, path, headerValues, body, unixNanos);
        ECDSA_SIG* sig = ECDSA_do_sign(reinterpret_cast<const unsigned char*>(digest.data()), 32, key);
        if (!sig)
            return {};
        const BIGNUM* r = nullptr;
        const BIGNUM* s = nullptr;
        ECDSA_SIG_get0(sig, &r, &s);
        unsigned char raw[64];
        BN_bn2binpad(r, raw, 32);
        BN_bn2binpad(s, raw + 32, 32);
        ECDSA_SIG_free(sig);
        std::string out;
        PutBe32(out, policy.version);
        PutBe64(out, WindowsTime(unixNanos));
        out.append(reinterpret_cast<char*>(raw), 64);
        return B64Standard(out);
    }

    EC_KEY* NewProofKey() {
        EC_KEY* key = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
        if (key && !EC_KEY_generate_key(key)) {
            EC_KEY_free(key);
            return nullptr;
        }
        return key;
    }

    std::string KeyToPem(EC_KEY* key) {
        BIO* bio = BIO_new(BIO_s_mem());
        std::string out;
        if (PEM_write_bio_ECPrivateKey(bio, key, nullptr, nullptr, 0, nullptr, nullptr) == 1) {
            char* data = nullptr;
            const long len = BIO_get_mem_data(bio, &data);
            out.assign(data, static_cast<size_t>(len));
        }
        BIO_free(bio);
        return out;
    }

    EC_KEY* KeyFromPem(const std::string& pem) {
        BIO* bio = BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
        EC_KEY* key = PEM_read_bio_ECPrivateKey(bio, nullptr, nullptr, nullptr);
        BIO_free(bio);
        if (key && EC_GROUP_get_curve_name(EC_KEY_get0_group(key)) != NID_X9_62_prime256v1) {
            EC_KEY_free(key);
            return nullptr;
        }
        return key;
    }

    bool KeyFromPemValid(const std::string& pem) {
        EC_KEY* key = KeyFromPem(pem);
        if (!key)
            return false;
        EC_KEY_free(key);
        return true;
    }

    std::string JwkJson(EC_KEY* key) {
        BIGNUM* x = BN_new();
        BIGNUM* y = BN_new();
        EC_POINT_get_affine_coordinates(EC_KEY_get0_group(key), EC_KEY_get0_public_key(key), x, y, nullptr);
        unsigned char xb[32], yb[32];
        BN_bn2binpad(x, xb, 32);
        BN_bn2binpad(y, yb, 32);
        BN_free(x);
        BN_free(y);
        return "{\"use\":\"sig\",\"kty\":\"EC\",\"crv\":\"P-256\",\"alg\":\"ES256\",\"x\":\"" +
               B64Url(xb, 32) + "\",\"y\":\"" + B64Url(yb, 32) + "\"}";
    }

    std::string SignRequest(void* ecKeyP256, const std::string& method, const std::string& pathAndQuery,
                            const std::string& authorization, const std::string& body, int64_t unixNanos,
                            size_t maxBodyBytes) {
        Policy policy;
        policy.maxBody = maxBodyBytes;
        return SignWith(static_cast<EC_KEY*>(ecKeyP256), policy, method, pathAndQuery, {authorization}, body,
                        unixNanos);
    }

    std::string RequestDigest(const std::string& method, const std::string& pathAndQuery,
                              const std::string& authorization, const std::string& body, int64_t unixNanos,
                              size_t maxBodyBytes) {
        Policy policy;
        policy.maxBody = maxBodyBytes;
        return Digest(policy, method, pathAndQuery, {authorization}, body, unixNanos);
    }

    int64_t ParseIsoTime(const std::string& iso) {
        int y, mo, d, h, mi, s;
        if (std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6)
            return 0;
        return utc::UnixSeconds(y, mo, d, h, mi, s);
    }

    int64_t ParseHttpDate(const std::string& date) {
        static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        char mon[4] = {};
        int d, y, h, mi, s;
        const size_t comma = date.find(',');
        if (comma == std::string::npos ||
            std::sscanf(date.c_str() + comma + 1, " %d %3s %d %d:%d:%d", &d, mon, &y, &h, &mi, &s) != 6)
            return 0;
        int m = -1;
        for (int i = 0; i < 12; i++)
            if (std::strcmp(mon, months[i]) == 0)
                m = i;
        if (m < 0)
            return 0;
        return utc::UnixSeconds(y, m + 1, d, h, mi, s);
    }
}
