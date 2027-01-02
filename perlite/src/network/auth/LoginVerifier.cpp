#include "network/auth/LoginVerifier.hpp"

#include "network/http/Http.hpp"
#include "network/bedrock/Es384.hpp"
#include "protocol/Version.hpp"
#include "util/Base64.hpp"
#include "util/JsonText.hpp"
#include "util/TaskGroup.hpp"

#include <openssl/bn.h>
#include <openssl/evp.h>

#include <openssl/core_names.h>
#include <openssl/md5.h>
#include <openssl/param_build.h>
#include <openssl/rsa.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

namespace perlin::server::auth {
    namespace {
        int64_t Now() {
            return std::chrono::duration_cast<std::chrono::seconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        }

        bool VerifyEs384(std::string_view input, std::string_view signature,
                         const std::string& publicKeyB64) {
            return es384::Verify(es384::FromPublicDer(B64UrlDecode(publicKeyB64)).get(), input, signature);
        }

        // A token that names the key which signed it.
        struct Jwt {
            std::string signature, x5u;
            std::string_view signedText;
            json::Document payload;
        };

        bool Split(std::string_view token, Jwt& out) {
            auto parts = es384::SplitToken(token);
            if (!parts)
                return false;
            const auto header = json::Document::Parse(parts->header);
            auto payload = json::Document::Parse(parts->payload);
            if (!header || !payload || header->root()["alg"].str() != "ES384")
                return false;
            out.x5u = header->root()["x5u"].str();
            out.payload = std::move(*payload);
            out.signedText = parts->signedText;
            out.signature = std::move(parts->signature);
            return !out.x5u.empty();
        }

        bool InTime(json::View payload) {
            const int64_t now = Now();
            constexpr int64_t kSlack = 300;
            if (payload["nbf"].isNumber() && now + kSlack < payload["nbf"].int64())
                return false;
            if (payload["exp"].isNumber() && now - kSlack > payload["exp"].int64())
                return false;
            return true;
        }

        struct TokenKey {
            std::string kty, alg;
            es384::Key key;
        };

        struct TokenStore {
            std::mutex mutex;
            std::string issuer;
            std::map<std::string, std::shared_ptr<TokenKey>> keys;
        };

        TokenStore& Tokens() {
            static TokenStore store;
            return store;
        }

        es384::Key RsaKey(const std::string& nB64, const std::string& eB64) {
            const std::string n = B64UrlDecode(nB64), e = B64UrlDecode(eB64);
            if (n.empty() || e.empty())
                return nullptr;
            BIGNUM* bn = BN_bin2bn(reinterpret_cast<const unsigned char*>(n.data()),
                                   static_cast<int>(n.size()), nullptr);
            BIGNUM* be = BN_bin2bn(reinterpret_cast<const unsigned char*>(e.data()),
                                   static_cast<int>(e.size()), nullptr);
            OSSL_PARAM_BLD* bld = OSSL_PARAM_BLD_new();
            EVP_PKEY* out = nullptr;
            if (bn && be && bld && OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_RSA_N, bn) == 1 &&
                OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_RSA_E, be) == 1) {
                OSSL_PARAM* params = OSSL_PARAM_BLD_to_param(bld);
                EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_name(nullptr, "RSA", nullptr);
                if (params && ctx && EVP_PKEY_fromdata_init(ctx) == 1)
                    EVP_PKEY_fromdata(ctx, &out, EVP_PKEY_PUBLIC_KEY, params);
                EVP_PKEY_CTX_free(ctx);
                OSSL_PARAM_free(params);
            }
            OSSL_PARAM_BLD_free(bld);
            BN_free(bn);
            BN_free(be);
            return es384::Own(out);
        }

        es384::Key EcKey(const std::string& xB64, const std::string& yB64) {
            const std::string x = B64UrlDecode(xB64), y = B64UrlDecode(yB64);
            if (x.size() != 48 || y.size() != 48)
                return nullptr;
            std::string point;
            point.push_back(4);
            point += x;
            point += y;
            OSSL_PARAM_BLD* bld = OSSL_PARAM_BLD_new();
            EVP_PKEY* out = nullptr;
            if (bld &&
                OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "secp384r1", 0) == 1 &&
                OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, point.data(), point.size()) ==
                    1) {
                OSSL_PARAM* params = OSSL_PARAM_BLD_to_param(bld);
                EVP_PKEY_CTX* ctx = EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr);
                if (params && ctx && EVP_PKEY_fromdata_init(ctx) == 1)
                    EVP_PKEY_fromdata(ctx, &out, EVP_PKEY_PUBLIC_KEY, params);
                EVP_PKEY_CTX_free(ctx);
                OSSL_PARAM_free(params);
            }
            OSSL_PARAM_BLD_free(bld);
            return es384::Own(out);
        }

        bool VerifyWith(EVP_PKEY* key, const std::string& alg, std::string_view input,
                        const std::string& signature) {
            if (alg == "ES384")
                return es384::Verify(key, input, signature);
            if (alg != "RS256" || !key)
                return false;
            EVP_MD_CTX* ctx = EVP_MD_CTX_new();
            const bool ok =
                ctx && EVP_DigestVerifyInit(ctx, nullptr, EVP_sha256(), nullptr, key) == 1 &&
                EVP_DigestVerify(ctx, reinterpret_cast<const unsigned char*>(signature.data()),
                                 signature.size(), reinterpret_cast<const unsigned char*>(input.data()),
                                 input.size()) == 1;
            EVP_MD_CTX_free(ctx);
            return ok;
        }

        std::string UuidFromXuid(const std::string& xuid) {
            const std::string name = "pocket-auth-1-xuid:" + xuid;
            unsigned char h[16];
            unsigned int len = 0;
            EVP_Digest(name.data(), name.size(), h, &len, EVP_md5(), nullptr);
            h[6] = static_cast<unsigned char>((h[6] & 0x0f) | 0x30);
            h[8] = static_cast<unsigned char>((h[8] & 0x3f) | 0x80);
            char out[37];
            std::snprintf(out, sizeof out,
                          "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", h[0], h[1],
                          h[2], h[3], h[4], h[5], h[6], h[7], h[8], h[9], h[10], h[11], h[12], h[13], h[14],
                          h[15]);
            return out;
        }

        struct TokenLogin {
            bool parsed = false, verified = false;
            std::string cpk, xuid, name, uuid, error;
        };

        TokenLogin ParseToken(const std::string& token) {
            TokenLogin out;
            const auto parts = es384::SplitToken(token);
            const auto headerDocument = parts ? json::Document::Parse(parts->header) : std::nullopt;
            const auto payloadDocument = parts ? json::Document::Parse(parts->payload) : std::nullopt;
            const json::View header = json::Root(headerDocument), payload = json::Root(payloadDocument);
            if (!headerDocument || !payloadDocument) {
                out.error = "malformed multiplayer token";
                return out;
            }
            out.cpk = payload["cpk"].str();
            if (out.cpk.empty()) {
                out.error = "the multiplayer token names no client key";
                return out;
            }
            out.parsed = true;
            out.xuid = payload["xid"].str();
            out.name = payload["xname"].str();
            out.uuid = payload["leguuid"].str();
            if (out.uuid.empty() && !out.xuid.empty())
                out.uuid = UuidFromXuid(out.xuid);
            const std::string alg = header["alg"].str(), kid = header["kid"].str();
            std::shared_ptr<TokenKey> key;
            std::string issuer;
            {
                TokenStore& store = Tokens();
                std::lock_guard lock(store.mutex);
                issuer = store.issuer;
                if (const auto it = store.keys.find(kid); it != store.keys.end())
                    key = it->second;
                else if (kid.empty() && store.keys.size() == 1)
                    key = store.keys.begin()->second;
            }
            bool audience = false;
            json::View aud = payload["aud"];
            if (aud.isString())
                audience = aud.str() == "api://auth-minecraft-services/multiplayer";
            for (json::View v : aud.items())
                audience |= v.str() == "api://auth-minecraft-services/multiplayer";
            std::string iss = payload["iss"].str();
            while (!iss.empty() && iss.back() == '/')
                iss.pop_back();
            std::string want = issuer;
            while (!want.empty() && want.back() == '/')
                want.pop_back();
            out.verified = key && VerifyWith(key->key.get(), alg, parts->signedText, parts->signature) &&
                           InTime(payload) && audience && !want.empty() && iss == want && !out.xuid.empty();
            if (!out.verified)
                out.error = key ? "the multiplayer token is not signed by the authorization service"
                                : "the authorization service's keys are not loaded";
            return out;
        }
    }

    const std::vector<std::string>& DefaultRootKeys() {
        static const std::vector<std::string> keys = {
            "MHYwEAYHKoZIzj0CAQYFK4EEACIDYgAECRXueJeTDqNRRgJi/vlRufByu/2G0i2Ebt6YMar5QX/"
            "R0DIIyrJMcUpruK4QveTfJSTp3Shlq4Gk34cD/4GUWwkv0DVuzeuB+tXija7HBxii03NHDbPAD0AKnLr2wdAp",
            "MHYwEAYHKoZIzj0CAQYFK4EEACIDYgAE8ELkixyLcwlZryUQcu1TvPOmI2B7vX83ndnWRUaXm74wFfa5f/"
            "lwQNTfrLVHa2PmenpGI6JhIMUJaWZrjmMj90NoKNFSNBuKdm8rYiXsfaz3K36x/1U26HpG0ZxK/V1V"};
        return keys;
    }

    Login VerifyLogin(const std::string& identityJson, const std::string& clientToken,
                      const std::vector<std::string>& rootKeys) {
        Login out;
        const auto identityDocument = json::Document::Parse(identityJson);
        const json::View identity = json::Root(identityDocument);
        if (!identityDocument) {
            out.error = "the identity is not json";
            return out;
        }
        std::vector<std::string> chain;
        json::View source = identity;
        std::optional<json::Document> certificate;
        if (identity["Certificate"].isString()) {
            certificate = json::Document::Parse(identity["Certificate"].str());
            if (!certificate) {
                out.error = "the certificate is not json";
                return out;
            }
            source = certificate->root();
        }
        for (json::View t : source["chain"].items())
            if (!t.str().empty())
                chain.push_back(t.str());
        const std::string tokenText = identity["Token"].str();
        if (!tokenText.empty()) {
            const TokenLogin token = ParseToken(tokenText);
            if (!token.parsed) {
                out.error = token.error;
                return out;
            }
            out.clientKey = token.cpk;
            out.name = token.name;
            out.uuid = token.uuid;
            if (token.verified) {
                out.xboxVerified = true;
                out.xuid = token.xuid;
            }
            out.chainValid = true;
            Jwt client;
            if (Split(clientToken, client) && client.x5u == out.clientKey &&
                VerifyEs384(client.signedText, client.signature, out.clientKey) &&
                InTime(client.payload.root())) {
                out.clientData = std::move(client.payload);
                out.clientDataValid = true;
            } else {
                out.chainValid = false;
                out.xboxVerified = false;
                out.xuid.clear();
                out.error = "the client data is not signed by the key in the multiplayer token";
                return out;
            }
            if (!token.verified && !token.error.empty())
                out.error = token.error;
            return out;
        }
        if (chain.empty() || chain.size() > 8) {
            out.error = "no certificate chain";
            return out;
        }

        struct Identity {
            std::string name, xuid, uuid;
            bool found = false;
        };
        Identity claimed, verified;
        std::string expectedKey;
        bool rooted = false;
        for (size_t i = 0; i < chain.size(); i++) {
            Jwt jwt;
            if (!Split(chain[i], jwt)) {
                out.error = "malformed certificate link " + std::to_string(i);
                return out;
            }
            if (i > 0 && jwt.x5u != expectedKey) {
                out.error = "certificate link " + std::to_string(i) +
                            " is not signed by the key the previous link named";
                return out;
            }
            if (!VerifyEs384(jwt.signedText, jwt.signature, jwt.x5u) || !InTime(jwt.payload.root())) {
                out.error =
                    "certificate link " + std::to_string(i) + " has a bad signature or is out of date";
                return out;
            }
            for (const std::string& root : rootKeys)
                if (jwt.x5u == root)
                    rooted = true;
            json::View extra = jwt.payload.root()["extraData"];
            if (extra.isObject()) {
                Identity& dst = rooted ? verified : claimed;
                dst.name = extra["displayName"].str();
                dst.xuid = extra["XUID"].str();
                dst.uuid = extra["identity"].str();
                dst.found = true;
            }
            expectedKey = jwt.payload.root()["identityPublicKey"].str();
            if (expectedKey.empty()) {
                out.error = "certificate link " + std::to_string(i) + " names no key";
                return out;
            }
        }
        out.chainValid = true;
        out.clientKey = expectedKey;
        if (rooted && verified.found && !verified.xuid.empty()) {
            out.xboxVerified = true;
            out.name = verified.name;
            out.xuid = verified.xuid;
            out.uuid = verified.uuid;
        } else {
            out.name = claimed.name.empty() ? verified.name : claimed.name;
            out.uuid = claimed.uuid;
        }

        Jwt client;
        if (Split(clientToken, client) && client.x5u == out.clientKey &&
            VerifyEs384(client.signedText, client.signature, out.clientKey) &&
            InTime(client.payload.root())) {
            out.clientData = std::move(client.payload);
            out.clientDataValid = true;
        } else {
            out.chainValid = false;
            out.xboxVerified = false;
            out.xuid.clear();
            out.error = "the client data is not signed by the key in the certificate";
        }
        return out;
    }

    Login ReadLocalLogin(const std::string& identityJson, const std::string& clientToken) {
        Login out;
        Jwt client;
        const auto identity = json::Document::Parse(identityJson);
        if (!identity || !Split(clientToken, client)) {
            out.error = "malformed local login";
            return out;
        }
        const TokenLogin token = ParseToken(identity->root()["Token"].str());
        out.error = token.error;
        out.chainValid = token.parsed;
        out.name = token.name;
        out.uuid = token.uuid;
        out.clientKey = token.cpk;
        out.clientData = std::move(client.payload);
        out.clientDataValid = true;
        return out;
    }

    bool VerifyOfferBinding(const std::string& offerSdp, const std::string& clientKey, std::string& error) {
        std::string payload = "{\"fingerprint\":[";
        bool first = true;
        std::istringstream in(offerSdp);
        std::string line;
        std::string assertionAttr;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.starts_with("a=fingerprint:")) {
                const std::string rest = line.substr(14);
                const size_t sp = rest.find(' ');
                if (sp == std::string::npos)
                    continue;
                payload += std::string(first ? "" : ",") + "{\"algorithm\":\"" +
                           perlin::json::Escape(rest.substr(0, sp)) + "\",\"digest\":\"" +
                           perlin::json::Escape(rest.substr(sp + 1)) + "\"}";
                first = false;
            } else if (line.starts_with("a=identity:") && assertionAttr.empty()) {
                assertionAttr = line.substr(11);
            }
        }
        payload += "]}";
        if (first) {
            error = "the offer has no dtls fingerprint";
            return false;
        }
        if (assertionAttr.empty()) {
            error = "the offer carries no identity assertion";
            return false;
        }
        const auto envelope = json::Document::Parse(B64UrlDecode(assertionAttr));
        const auto assertionDocument =
            envelope ? json::Document::Parse(envelope->root()["assertion"].str()) : std::nullopt;
        const json::View assertion = json::Root(assertionDocument);
        if (!assertionDocument) {
            error = "the identity assertion is malformed";
            return false;
        }
        const std::string fps = assertion["fingerprints"].str();
        const size_t gap = fps.find("..");
        if (gap == std::string::npos) {
            error = "the fingerprint signature is malformed";
            return false;
        }
        const std::string signingInput = fps.substr(0, gap) + "." + B64Url(payload);
        if (!VerifyEs384(signingInput, B64UrlDecode(fps.substr(gap + 2)), clientKey)) {
            error = "the offer's fingerprints are not signed by the player's key";
            return false;
        }
        return true;
    }

    bool SetTokenKeys(const std::string& issuer, json::View jwks) {
        std::map<std::string, std::shared_ptr<TokenKey>> keys;
        for (json::View k : jwks["keys"].items()) {
            auto key = std::make_shared<TokenKey>();
            key->kty = k["kty"].str();
            key->alg = k["alg"].str();
            if (key->kty == "RSA")
                key->key = RsaKey(k["n"].str(), k["e"].str());
            else if (key->kty == "EC")
                key->key = EcKey(k["x"].str(), k["y"].str());
            if (key->key)
                keys[k["kid"].str()] = std::move(key);
        }
        // Publish the issuer and keys together. A failed refresh must leave the
        // previous pair intact and schedule a retry even if old keys still work.
        if (keys.empty() || issuer.empty())
            return false;
        TokenStore& store = Tokens();
        std::lock_guard lock(store.mutex);
        store.issuer = issuer;
        store.keys.swap(keys);
        return true;
    }

    bool TokenKeysReady() {
        TokenStore& store = Tokens();
        std::lock_guard lock(store.mutex);
        return !store.keys.empty();
    }

    namespace {
        std::optional<json::Document> Fetch(const std::string& url) {
            if (!url.starts_with("https://")) {
                return std::nullopt;
            }
            const http::Response r = http::GetUrl(url, {}, 15);
            return r.status == 200 ? json::Document::Parse(r.body) : std::nullopt;
        }

        bool RefreshTokenKeys() {
            const auto discovery = Fetch(
                std::string(
                    "https://client.discovery.minecraft-services.net/api/v1.0/discovery/MinecraftPE/builds/") +
                kBedrockVersion);
            std::string issuer =
                json::Root(discovery)["result"]["serviceEnvironments"]["auth"]["prod"]["issuer"].str();
            while (!issuer.empty() && issuer.back() == '/')
                issuer.pop_back();
            const auto config = Fetch(issuer + "/.well-known/openid-configuration");
            const auto keys = Fetch(json::Root(config)["jwks_uri"].str());
            if (!keys)
                return false;
            return SetTokenKeys(config->root()["issuer"].str(issuer), keys->root());
        }
    }

    void StartTokenKeyRefresh() {
        static std::atomic<bool> started{false};
        if (started.exchange(true))
            return;
        ProcessTasks().Run([](StopToken stop) {
            int failures = 0;
            while (!stop.stop_requested()) {
                const bool ok = RefreshTokenKeys();
                failures = ok ? 0 : failures + 1;
                const auto delay = ok ? std::chrono::seconds(30 * 60)
                                      : std::chrono::seconds(std::min(300, 10 << std::min(failures, 5)));
                const auto deadline = std::chrono::steady_clock::now() + delay;
                while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        });
    }
}
