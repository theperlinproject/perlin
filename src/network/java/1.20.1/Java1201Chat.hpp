#pragma once

#include "network/java/JavaProtocol.hpp"

#include <array>
#include <memory>

struct evp_pkey_st;

namespace perlin::java::v763 {
    using Uuid = std::array<uint8_t, 16>;

    struct ChatMessage {
        Uuid sender{};
        Uuid session{};
        uint32_t index = 0;
        uint64_t salt = 0;
        int64_t timestamp = 0;
        std::string text;
        std::vector<Bytes> seen;
    };

    Bytes SignedContent(const ChatMessage& message);
    bool VerifyChat(const ChatMessage& message, std::span<const uint8_t> signature,
                    std::span<const uint8_t> publicKey);

    class ChatSigner {
    public:
        bool Load(std::string_view profile, std::string_view certificate);
        bool Announce(std::string_view profile, int64_t now, Writer& out);
        bool Active() const;
        bool Sign(ChatMessage& message, Bytes& signature);

    private:
        std::shared_ptr<evp_pkey_st> key;
        Uuid sender{};
        Uuid session{};
        Bytes encodedKey;
        Bytes proof;
        int64_t expires = 0;
        uint32_t nextIndex = 0;
        bool announced = false;
    };
}
