#include "client/systems/multiplayer/GameSession.hpp"

#include <chrono>
#include "network/Http.hpp"
#include <openssl/crypto.h>
#include <openssl/rand.h>

namespace perlin {
    void java::PlayerActions::PrepareChat(const std::string& token) {
        auto response = http::Request("api.minecraftservices.com", 443, true, "POST", "/player/certificates",
                                      {}, "application/json", {{"Authorization", "Bearer " + token}});

        if (response.status == 200)
            game.javaPlay.chatSigner.Load(game.javaPlay.profileId, response.body);

        OPENSSL_cleanse(response.body.data(), response.body.size());
    }

    bool java::PlayPackets::Send1201(uint32_t id, const java::Writer& packet) {
        java::Reader in{packet.bytes};
        java::Writer out;

        switch (id) {
        case 0x01: {
            auto text = in.String();
            if (!in.ok || text.empty() || in.Remaining())
                return false;

            std::lock_guard lock(game.javaPlay.chatMutex);
            const bool command = text.starts_with('/');
            if (game.javaPlay.secureChat && !game.javaPlay.chatSigner.Active() && !command)
                return false;

            java::v763::ChatMessage message;
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            message.timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
            message.text = command ? text.substr(1) : text;
            message.seen = game.javaPlay.chatHistory.Seen();

            if (RAND_bytes(reinterpret_cast<unsigned char*>(&message.salt), sizeof(message.salt)) != 1)
                return false;

            out.String(message.text);
            out.U64(message.timestamp);
            out.U64(message.salt);

            auto signer = game.javaPlay.chatSigner;
            java::Bytes signature;
            if (command) {
                const auto [name, argument] = game.javaPlay.state1201.commands.SignedArgument(message.text);
                if (game.javaPlay.chatSigner.Active() && !name.empty()) {
                    message.text = argument;
                    if (!signer.Sign(message, signature))
                        return false;

                    out.Var(1);
                    out.String(name);
                    out.Raw(signature);
                } else {
                    out.Var(0);
                }
            } else {
                if (game.javaPlay.chatSigner.Active() && !signer.Sign(message, signature))
                    return false;

                out.U8(!signature.empty());
                out.Raw(signature);
            }

            game.javaPlay.chatHistory.WriteUpdate(out);
            if (!game.javaPlay.Transport()->Send(command ? 0x04 : 0x05, out.bytes))
                return false;

            game.javaPlay.chatSigner = std::move(signer);
            game.javaPlay.chatHistory.CommitUpdate();
            return true;
        }

        case 0x02: {
            in.Var();
            const auto action = in.Var();
            if (!in.ok || action > 2)
                return false;

            out.Raw(packet.bytes);
            out.U8(game.javaPlay.sentSneak);
            return game.javaPlay.Transport()->Send(0x10, out.bytes);
        }

        case 0x07: {
            const auto action = in.U8();
            int x, y, z;
            in.Position(x, y, z);
            const auto face = in.U8();

            if (!in.ok || in.Remaining())
                return false;

            const auto sequence = action <= 2 ? ++game.javaPlay.sequence : 0;
            java::v763::WriteAction(out, action, x, y, z, face, sequence);
            return game.javaPlay.Transport()->Send(0x1d, out.bytes);
        }

        case 0x0a:
            return game.javaPlay.Transport()->Send(0x2f, packet.bytes);

        case 0x10: {
            out.U16(in.U16());
            java::Slot item;
            if (!java::ReadSlot(in, item) || !java::v763::WriteItem(out, item))
                return false;

            return game.javaPlay.Transport()->Send(0x2b, out.bytes);
        }

        case 0x13:
            out.U8(in.U8() & 2);
            return in.ok && game.javaPlay.Transport()->Send(0x1c, out.bytes);

        case 0x16:
            if (in.Var() > 1 || !in.ok)
                return false;

            return game.javaPlay.Transport()->Send(0x07, packet.bytes);

        case 0x17: {
            const auto channel = in.String();
            if (!in.ok)
                return false;

            if (channel == "MC|ItemName")
                return game.javaPlay.Transport()->Send(0x23, in.Raw(in.Remaining()));

            if (channel == "MC|TrSel") {
                out.Var(in.U32());
                return in.ok && !in.Remaining() && game.javaPlay.Transport()->Send(0x26, out.bytes);
            }

            if (channel == "MC|Beacon") {
                for (int i = 0; i < 2; ++i) {
                    const auto effect = int32_t(in.U32());
                    out.U8(effect > 0);
                    if (effect > 0)
                        out.Var(effect);
                }

                return in.ok && !in.Remaining() && game.javaPlay.Transport()->Send(0x27, out.bytes);
            }

            return channel.contains(':') && game.javaPlay.Transport()->Send(0x0d, packet.bytes);
        }

        default:
            return game.javaSession->SendShared(id, packet);
        }
    }
}
