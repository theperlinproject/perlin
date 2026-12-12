#include "network/java/1.20.1/Java1201Chat.hpp"
#include "network/java/1.20.1/Java1201.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaWindows.hpp"
#include "network/java/JavaTextures.hpp"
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

        json::Value ReadComponent(Reader& in) {
            auto raw = in.String();
            json::Value value;
            std::string error;
            if (json::Value::Parse(raw, value, error))
                return value;

            return json::Value(std::move(raw));
        }

        bool ReadFilteredContent(Reader& in, std::string_view text, json::Value& content) {
            auto units = Utf16(text);
            if (units.size() > 256)
                return false;

            if (in.U8())
                content = ReadComponent(in);
            else
                content = json::Value(std::string(text));

            const auto filter = in.Var();
            if (filter == 0)
                return in.ok;

            if (filter == 1) {
                content = {};
                return in.ok;
            }

            if (filter != 2)
                return false;

            const auto words = in.Var();
            if (!in.ok || words > in.Remaining() / 8)
                return false;

            // The mask indexes signed UTF-16 units, independent of any unsigned replacement.
            std::array<uint64_t, 4> bits{};
            for (uint32_t i = 0; i < words; ++i) {
                const auto word = in.U64();
                if (i < bits.size())
                    bits[i] = word;
            }

            content = json::Value::MakeObject();
            auto parts = json::Value::MakeArray();
            size_t start = 0;
            while (start < units.size()) {
                const bool hidden = (bits[start / 64] >> (start % 64)) & 1;
                size_t end = start + 1;
                while (end < units.size() && bool((bits[end / 64] >> (end % 64)) & 1) == hidden)
                    ++end;

                if (hidden) {
                    auto run = json::Value::MakeObject();
                    run.Set("color", json::Value("dark_gray"));
                    run.Set("text", json::Value(std::string(end - start, '#')));
                    parts.Push(std::move(run));
                } else {
                    // A mask can cut a surrogate pair. Do not emit invalid UTF-8.
                    if (units[start] >= 0xdc00 && units[start] <= 0xdfff)
                        units[start] = 0xfffd;

                    if (units[end - 1] >= 0xd800 && units[end - 1] <= 0xdbff)
                        units[end - 1] = 0xfffd;

                    parts.Push(json::Value(Utf8(std::u16string_view(units).substr(start, end - start))));
                }

                start = end;
            }

            content.Set("extra", std::move(parts));
            return in.ok;
        }

        json::Value DecorateChat(const ChatType& type, const json::Value& sender, const json::Value& target,
                                 const json::Value& content) {
            auto line = type.style;
            auto args = json::Value::MakeArray();
            // The renderer's supported translations take at most three arguments.
            // Avoid copying repeated components beyond the last displayed placeholder.
            for (const auto parameter : type.parameters) {
                if (args.array.size() == 3)
                    break;

                switch (parameter) {
                case ChatParameter::Sender:
                    args.Push(sender);
                    break;
                case ChatParameter::Target:
                    args.Push(target);
                    break;
                case ChatParameter::Content:
                    args.Push(content);
                    break;
                }
            }

            const bool outgoing = type.translation == "chat.type.team.sent";
            if ((outgoing || type.translation == "chat.type.team.text") && args.array.size() == 3) {
                auto parts = json::Value::MakeArray();
                if (outgoing)
                    parts.Push(json::Value("-> "));

                parts.Push(std::move(args.array[0]));
                parts.Push(json::Value(" <"));
                parts.Push(std::move(args.array[1]));
                parts.Push(json::Value("> "));
                parts.Push(std::move(args.array[2]));
                line.Set("extra", std::move(parts));
            } else {
                line.Set("translate", json::Value(type.translation));
                line.Set("with", std::move(args));
            }

            return line;
        }
    }

    bool ReadChatLine(Reader& in, const ChatTypes& chatTypes, std::optional<std::string_view> signedText,
                      RichChat& line, bool& visible) {
        json::Value content;
        if (signedText) {
            if (!ReadFilteredContent(in, *signedText, content))
                return false;
        } else {
            content = ReadComponent(in);
        }

        const auto id = in.Var();
        const auto sender = ReadComponent(in);
        const auto target = in.U8() ? ReadComponent(in) : json::Value("");
        if (!in.ok || in.Remaining())
            return false;

        visible = !content.IsNull();
        if (!visible)
            return true;

        ChatStyle written;
        const auto entry = chatTypes.find(id);
        if (entry == chatTypes.end()) {
            if (!chatTypes.empty())
                return false;

            if (signedText) {
                line.text = "<";
                AppendChat(sender, {}, written, line.text);
                line.text += "> ";
            }

            AppendChat(content, {}, written, line.text, 0, &line.actions);
            return true;
        }

        const auto decorated = DecorateChat(entry->second, sender, target, content);
        AppendChat(decorated, {}, written, line.text, 0, &line.actions);
        return true;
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
