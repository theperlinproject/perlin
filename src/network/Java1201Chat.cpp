#include "network/Java1201Chat.hpp"
#include "network/JavaTextures.hpp"
#include "util/JsonValue.hpp"

#include <charconv>
#include <chrono>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

namespace perlin::java::v763 {
    namespace {
        using Key = std::shared_ptr<EVP_PKEY>;
        using Context = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

        bool ParseUuid(std::string_view value, Uuid& result) {
            auto uuid = CanonicalUuid(value);
            std::erase(uuid, '-');
            if (uuid.size() != 32)
                return false;

            for (size_t i = 0; i < result.size(); ++i) {
                const auto* start = uuid.data() + 2 * i;
                if (std::from_chars(start, start + 2, result[i], 16).ptr != start + 2)
                    return false;
            }

            return true;
        }

        int ReadNumber(std::string_view value) {
            int number = 0;
            const auto* end = value.data() + value.size();
            auto parsed = std::from_chars(value.data(), end, number);
            return parsed.ec == std::errc{} && parsed.ptr == end ? number : -1;
        }

        int64_t ParseExpiry(std::string_view text) {
            using namespace std::chrono;
            if (text.size() < 20 || text.back() != 'Z' || text[4] != '-' || text[7] != '-' ||
                text[10] != 'T' || text[13] != ':' || text[16] != ':')
                return 0;

            const auto date = year{ReadNumber(text.substr(0, 4))} / ReadNumber(text.substr(5, 2)) /
                              ReadNumber(text.substr(8, 2));
            const int hour = ReadNumber(text.substr(11, 2));
            const int minute = ReadNumber(text.substr(14, 2));
            const int second = ReadNumber(text.substr(17, 2));
            if (!date.ok() || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59)
                return 0;

            int fraction = 0;
            if (text.size() > 20) {
                if (text[19] != '.')
                    return 0;

                std::string digits(text.substr(20, text.size() - 21));
                digits.resize(3, '0');
                fraction = ReadNumber(digits);
                if (fraction < 0)
                    return 0;
            }

            const auto timestamp = sys_days(date) + hours(hour) + minutes(minute) + seconds(second);
            return duration_cast<milliseconds>(timestamp.time_since_epoch()).count() + fraction;
        }

        Bytes Decode(std::string_view text) {
            if (text.starts_with("-----BEGIN ")) {
                const auto begin = text.find("-----", 11);
                const auto end = text.find("-----END ");
                if (begin == text.npos || end == text.npos || begin + 5 >= end)
                    return {};

                text = text.substr(begin + 5, end - begin - 5);
            }

            std::string data;
            for (const char c : text) {
                if (c != '\n' && c != '\r' && c != ' ')
                    data += c;
            }

            if (data.empty() || data.size() > 16384 || data.size() % 4)
                return {};

            Bytes result(3 * data.size() / 4);
            const auto* encoded = reinterpret_cast<const unsigned char*>(data.data());
            int count = EVP_DecodeBlock(result.data(), encoded, static_cast<int>(data.size()));
            OPENSSL_cleanse(data.data(), data.size());
            if (count < 0)
                return {};

            while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
                text.remove_suffix(1);

            if (text.ends_with('='))
                --count;
            if (text.ends_with("=="))
                --count;

            result.resize(count);
            return result;
        }

        Key PublicKey(std::span<const uint8_t> bytes) {
            const auto* input = bytes.data();
            Key key(d2i_PUBKEY(nullptr, &input, static_cast<long>(bytes.size())), EVP_PKEY_free);
            if (!key || input != bytes.data() + bytes.size() || EVP_PKEY_base_id(key.get()) != EVP_PKEY_RSA)
                return {};

            return key;
        }
    }

    Bytes SignedContent(const ChatMessage& message) {
        Writer out;
        out.U32(1);
        out.Raw(message.sender);
        out.Raw(message.session);
        out.U32(message.index);
        out.U64(message.salt);
        out.U64(
            std::chrono::floor<std::chrono::seconds>(std::chrono::milliseconds(message.timestamp)).count());
        out.U32(message.text.size());
        out.bytes.insert(out.bytes.end(), message.text.begin(), message.text.end());
        out.U32(message.seen.size());

        for (const auto& entry : message.seen)
            out.Raw(entry);

        return std::move(out.bytes);
    }

    bool VerifyChat(const ChatMessage& message, std::span<const uint8_t> signature,
                    std::span<const uint8_t> publicKey) {
        const auto key = PublicKey(publicKey);
        Context ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        if (!key || !ctx || signature.size() != 256 ||
            EVP_DigestVerifyInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1)
            return false;

        const auto input = SignedContent(message);
        return EVP_DigestVerify(ctx.get(), signature.data(), signature.size(), input.data(), input.size()) ==
               1;
    }

    bool ChatSigner::Load(std::string_view profile, std::string_view certificate) {
        *this = {};
        json::Value response;
        std::string error;
        if (!ParseUuid(profile, sender) || !json::Value::Parse(certificate, response, error))
            return false;

        const auto* pair = response.Find("keyPair");
        const auto* expiry = response.Find("expiresAt");
        const auto* signature = response.Find("publicKeySignatureV2");
        if (!pair || !expiry || !signature)
            return false;

        const auto* publicKey = pair->Find("publicKey");
        auto* privateKey = response.Find("keyPair")->Find("privateKey");
        if (!publicKey || !privateKey)
            return false;

        expires = ParseExpiry(expiry->string);
        proof = Decode(signature->string);
        encodedKey = Decode(publicKey->string);
        const auto published = PublicKey(encodedKey);
        auto secret = Decode(privateKey->string);
        OPENSSL_cleanse(privateKey->string.data(), privateKey->string.size());
        if (!published || expires <= 0 || proof.empty() || proof.size() > 4096 || secret.empty()) {
            OPENSSL_cleanse(secret.data(), secret.size());
            return false;
        }

        const auto* input = secret.data();
        Key signing(d2i_AutoPrivateKey(nullptr, &input, static_cast<long>(secret.size())), EVP_PKEY_free);
        OPENSSL_cleanse(secret.data(), secret.size());
        if (!signing || input != secret.data() + secret.size() || EVP_PKEY_bits(signing.get()) != 2048 ||
            i2d_PUBKEY(signing.get(), nullptr) != static_cast<int>(encodedKey.size()))
            return false;

        Bytes derived(encodedKey.size());
        auto* output = derived.data();
        if (i2d_PUBKEY(signing.get(), &output) <= 0 || derived != encodedKey)
            return false;

        key = std::move(signing);
        return true;
    }

    bool ChatSigner::Announce(std::string_view profile, int64_t now, Writer& out) {
        Uuid identity;
        if (!key || now >= expires || !ParseUuid(profile, identity) || identity != sender ||
            RAND_bytes(session.data(), session.size()) != 1)
            return false;

        session[6] = (session[6] & 15) | 0x40;
        session[8] = (session[8] & 63) | 0x80;
        out.Raw(session);
        out.U64(expires);
        out.Array(encodedKey);
        out.Array(proof);

        nextIndex = 0;
        announced = true;
        return true;
    }

    bool ChatSigner::Active() const {
        return announced;
    }

    bool ChatSigner::Sign(ChatMessage& message, Bytes& signature) {
        if (!announced || message.timestamp >= expires || nextIndex > INT32_MAX)
            return false;

        message.sender = sender;
        message.session = session;
        message.index = nextIndex;

        const auto input = SignedContent(message);
        Context ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        if (!ctx || EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1)
            return false;

        signature.resize(256);
        size_t length = signature.size();
        if (EVP_DigestSign(ctx.get(), signature.data(), &length, input.data(), input.size()) != 1 ||
            length != signature.size())
            return false;

        ++nextIndex;
        return true;
    }
}
