#include "client/systems/multiplayer/GameSession.hpp"

#include <chrono>
#include "network/Http.hpp"
#include <openssl/crypto.h>
#include <openssl/rand.h>

namespace perlin {
    void GameSession::PrepareJavaChat(const std::string& token) {
        auto response = http::Request("api.minecraftservices.com", 443, true, "POST", "/player/certificates",
                                      {}, "application/json", {{"Authorization", "Bearer " + token}});

        if (response.status == 200)
            javaChatSigner.Load(javaProfileId, response.body);

        OPENSSL_cleanse(response.body.data(), response.body.size());
    }

    bool GameSession::SendJava(uint32_t id, const java::Writer& packet) {
        if (!javaConnection)
            return false;

        if (javaModern)
            return SendJava1201(id, packet);

        return javaConnection->Send(id, packet.bytes);
    }

    bool GameSession::SendJava1201(uint32_t id, const java::Writer& packet) {
        java::Reader in{packet.bytes};
        java::Writer out;

        switch (id) {
        case 0x01: {
            auto text = in.String();
            if (!in.ok || text.empty() || in.Remaining())
                return false;

            const bool command = text.starts_with('/');
            if (javaSecureChat && !javaChatSigner.Active() && !command)
                return false;

            java::v763::ChatMessage message;
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            message.timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
            message.text = command ? text.substr(1) : text;
            message.seen = javaChatHistory.Seen();

            if (RAND_bytes(reinterpret_cast<unsigned char*>(&message.salt), sizeof(message.salt)) != 1)
                return false;

            out.String(message.text);
            out.U64(message.timestamp);
            out.U64(message.salt);

            java::Bytes signature;
            if (command) {
                const auto [name, argument] = javaPlay.commands.SignedArgument(message.text);
                if (javaChatSigner.Active() && !name.empty()) {
                    message.text = argument;
                    if (!javaChatSigner.Sign(message, signature))
                        return false;

                    out.Var(1);
                    out.String(name);
                    out.Raw(signature);
                } else {
                    out.Var(0);
                }
            } else {
                if (javaChatSigner.Active() && !javaChatSigner.Sign(message, signature))
                    return false;

                out.U8(!signature.empty());
                out.Raw(signature);
            }

            javaChatHistory.WriteUpdate(out);
            return javaConnection->Send(command ? 0x04 : 0x05, out.bytes);
        }

        case 0x02: {
            in.Var();
            const auto action = in.Var();
            if (!in.ok || action > 2)
                return false;

            out.Raw(packet.bytes);
            if (action != 1)
                out.Var(useOffhand ? 1 : 0);
            out.U8(javaSentSneak);
            return javaConnection->Send(0x10, out.bytes);
        }

        case 0x07: {
            const auto action = in.U8();
            int x, y, z;
            in.Position(x, y, z);
            const auto face = in.U8();

            if (!in.ok || in.Remaining())
                return false;

            const auto sequence = action <= 2 ? ++javaSequence : 0;
            java::v763::WriteAction(out, action, x, y, z, face, sequence);
            return javaConnection->Send(0x1d, out.bytes);
        }

        case 0x0a:
            out.Var(useOffhand ? 1 : 0);
            return javaConnection->Send(0x2f, out.bytes);

        case 0x10: {
            out.U16(in.U16());
            java::Slot item;
            if (!java::ReadSlot(in, item) || !java::v763::WriteItem(out, item))
                return false;

            return javaConnection->Send(0x2b, out.bytes);
        }

        case 0x13:
            out.U8(in.U8() & 2);
            return in.ok && javaConnection->Send(0x1c, out.bytes);

        case 0x16:
            if (in.Var() > 1 || !in.ok)
                return false;

            return javaConnection->Send(0x07, packet.bytes);

        case 0x17: {
            const auto channel = in.String();
            if (!in.ok)
                return false;

            if (channel == "MC|ItemName")
                return javaConnection->Send(0x23, in.Raw(in.Remaining()));

            if (channel == "MC|TrSel") {
                out.Var(in.U32());
                return in.ok && !in.Remaining() && javaConnection->Send(0x26, out.bytes);
            }

            if (channel == "MC|Beacon") {
                for (int i = 0; i < 2; ++i) {
                    const auto effect = int32_t(in.U32());
                    out.U8(effect > 0);
                    if (effect > 0)
                        out.Var(effect);
                }

                return in.ok && !in.Remaining() && javaConnection->Send(0x27, out.bytes);
            }

            return channel.contains(':') && javaConnection->Send(0x0d, packet.bytes);
        }

        case 0x11:
            return javaConnection->Send(0x0a, packet.bytes);

        case 0x05:
            return javaConnection->Send(0x16, packet.bytes);
        case 0x06:
            return javaConnection->Send(0x15, packet.bytes);
        case 0x09:
            return javaConnection->Send(0x28, packet.bytes);
        case 0x0b:
            return javaConnection->Send(0x1e, packet.bytes);
        case 0x0c:
            return javaConnection->Send(0x1f, packet.bytes);
        case 0x0d:
            return javaConnection->Send(0x0c, packet.bytes);
        case 0x15:
            return javaConnection->Send(0x08, packet.bytes);
        case 0x18:
            return javaConnection->Send(0x30, packet.bytes);
        default:
            return false;
        }
    }
}
