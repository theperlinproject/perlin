#if defined(PERLIN_JAVA_SRV) && defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <windns.h>
#elif defined(PERLIN_JAVA_SRV)
#include <sys/types.h>
#include <netinet/in.h>
#include <arpa/nameser.h>
#include <resolv.h>
#endif
#include "network/java/JavaConnection.hpp"
#include "network/java/JavaSrv.hpp"
#include "network/java/JavaWire.hpp"
#include <charconv>
#include "network/java/1.12.2/Java1122Wire.hpp"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <openssl/rsa.h>
#include <array>
#include <optional>
#include <span>

namespace perlin::java {
#ifndef __EMSCRIPTEN__
    namespace {
        bool IpLiteral(std::string_view host) {
            if (host.find(':') != std::string_view::npos)
                return true;
            return !host.empty() && host.find_first_not_of("0123456789.") == std::string_view::npos;
        }
    }
#endif
    // ServerAddress.getServerAddress: the first _minecraft._tcp SRV record, or nothing.
    std::optional<std::pair<std::string, uint16_t>> LookupSrv(const std::string& host) {
#if defined(PERLIN_JAVA_SRV) && defined(_WIN32)
        PDNS_RECORDA records = nullptr;
        const std::string query = "_minecraft._tcp." + host;
        if (DnsQuery_A(query.c_str(), DNS_TYPE_SRV, DNS_QUERY_STANDARD, nullptr,
                       reinterpret_cast<PDNS_RECORD*>(&records), nullptr) != 0 ||
            !records)
            return std::nullopt;
        std::optional<std::pair<std::string, uint16_t>> found;
        for (auto* r = records; r && !found; r = r->pNext)
            if (r->wType == DNS_TYPE_SRV && r->Data.SRV.pNameTarget && r->Data.SRV.wPort)
                found =
                    std::pair{std::string(r->Data.SRV.pNameTarget), static_cast<uint16_t>(r->Data.SRV.wPort)};
        DnsRecordListFree(records, DnsFreeRecordList);
        return found;
#elif defined(PERLIN_JAVA_SRV)
        std::array<uint8_t, 4096> answer{};
        const std::string query = "_minecraft._tcp." + host;
#if defined(__GLIBC__) || defined(__APPLE__)
        struct __res_state state{};
        if (res_ninit(&state) != 0)
            return std::nullopt;
        const int n =
            res_nquery(&state, query.c_str(), 1, 33, answer.data(), static_cast<int>(answer.size()));
        res_nclose(&state);
#else
        const int n = res_query(query.c_str(), 1, 33, answer.data(), static_cast<int>(answer.size()));
#endif
        if (n <= 0)
            return std::nullopt;
        return ParseSrvAnswer(
            std::span<const uint8_t>(answer.data(), std::min<size_t>(static_cast<size_t>(n), answer.size())));
#else
        (void)host;
        return std::nullopt;
#endif
    }
    struct Connection::Cipher {
        EVP_CIPHER_CTX* enc = EVP_CIPHER_CTX_new();
        EVP_CIPHER_CTX* dec = EVP_CIPHER_CTX_new();
        ~Cipher() {
            EVP_CIPHER_CTX_free(enc);
            EVP_CIPHER_CTX_free(dec);
        }
        bool Init(const std::array<uint8_t, 16>& key) {
            return enc && dec &&
                   EVP_EncryptInit_ex(enc, EVP_aes_128_cfb8(), nullptr, key.data(), key.data()) == 1 &&
                   EVP_DecryptInit_ex(dec, EVP_aes_128_cfb8(), nullptr, key.data(), key.data()) == 1;
        }
        bool Encrypt(Bytes& data) {
            return Apply(enc, data, true);
        }
        bool Decrypt(Bytes& data) {
            return Apply(dec, data, false);
        }
        static bool Apply(EVP_CIPHER_CTX* ctx, Bytes& data, bool encrypt) {
            if (data.empty())
                return true;
            int n = 0;
            Bytes out(data.size() + 16);
            if ((encrypt ? EVP_EncryptUpdate(ctx, out.data(), &n, data.data(), static_cast<int>(data.size()))
                         : EVP_DecryptUpdate(ctx, out.data(), &n, data.data(),
                                             static_cast<int>(data.size()))) != 1 ||
                static_cast<size_t>(n) != data.size())
                return false;
            out.resize(n);
            data.swap(out);
            return true;
        }
    };
    Connection::Connection() = default;
    Connection::~Connection() {
        Close();
    }
    bool Connection::Open(std::string h, uint16_t p, std::string name, Authorize auth, bool status,
                          Version requestedVersion, std::string profileId) {
        if (state != State::Closed || !FindVersion(requestedVersion) || h.empty() || !p ||
            (!status && !ValidUsername(name)))
            return false;

        inBundle = false;
        bundleBytes = 0;
        bundle.clear();
        profile = std::move(profileId);
        error.clear();
        version = requestedVersion;
        cipher.reset();
        pending.clear();
        offset = 0;
        compression = -1;
        uuid.clear();
        txBytes = rxBytes = txPackets = rxPackets = 0;
#if defined(__EMSCRIPTEN__)
        Fail("Java multiplayer requires a native TCP socket. Browsers need a separate gateway.");
        return false;
#else
        host = std::move(h);
        port = p;
        username = std::move(name);
        authorize = std::move(auth);
        statusOnly = status;
        // ServerAddress.fromString resolves SRV records when the port is 25565, and the
        // handshake then carries the SRV target and port.
        if (port == 25565 && !IpLiteral(host) && host != "localhost")
            if (auto srv = LookupSrv(host)) {
                std::string target = std::move(srv->first);
                if (target.ends_with('.'))
                    target.pop_back();
                if (!target.empty()) {
                    host = std::move(target);
                    port = srv->second;
                }
            }
        const std::string authority = host.find(':') != std::string::npos ? "[" + host + "]" : host;
        state = State::Opening;
        deadline = std::chrono::steady_clock::now() + std::chrono::seconds(status ? 5 : 30);
        if (socket.Open({.id = 1,
                         .url = "tcp://" + authority + ":" + std::to_string(port),
                         .timeoutMs = status ? 4000 : 10000}) != util::SocketResult::Ok) {
            Fail("Unable to open Java TCP connection");
            return false;
        }
        return true;
#endif
    }
    void Connection::Fail(std::string reason) {
        error = std::move(reason);
        state = State::Failed;
        socket.Close(1, 0, {});
    }
    void Connection::Close() {
        state = State::Closed;
        socket.CloseAll();
    }

    static bool ValidateModernLogin(uint32_t id, std::span<const uint8_t> body) {
        Reader in{body};
        if (id == 0) {
            if (!ValidUsername(in.String(64)))
                return false;

            if (in.U8())
                in.Raw(16);
        } else if (id == 2) {
            in.Var();
            if (in.U8())
                return false;
        } else {
            return id == 1 && ValidateServerboundLogin(id, body);
        }

        return in.ok && !in.Remaining();
    }

    bool Connection::SendFrame(uint32_t id, std::span<const uint8_t> body) {
        bool valid = false;
        switch (state.load()) {
        case State::Opening:
            valid = ValidateHandshake(id, body, version);
            break;

        case State::Login:
            valid = version == Version::Release1201 ? ValidateModernLogin(id, body)
                                                    : ValidateServerboundLogin(id, body);
            break;

        case State::Status:
            valid = ValidateStatus(id, body, false);
            break;

        case State::Play:
            if (version == Version::Release1201)
                valid = RegisteredPlay(version, id, false);
            else if (version == Version::Release1122)
                valid = v1122::ValidateServerbound(id, body);
            else
                valid = ValidateServerboundPlay(id, body);
            break;

        default:
            return false;
        }

        if (!valid)
            return false;
        Bytes frame = Frame(id, body, compression);
        if (frame.empty())
            return false;
        if (cipher && !cipher->Encrypt(frame))
            return false;
        auto n = frame.size();
        if (socket.Send(1, true, std::move(frame)) != util::SocketResult::Ok)
            return false;
        txBytes += n;
        ++txPackets;
        return true;
    }
    bool Connection::Send(uint32_t id, std::span<const uint8_t> body) {
        std::lock_guard lock(sendMutex);
        return SendFrame(id, body);
    }
    bool Connection::Handshake() {
        Writer h;
        h.Var(static_cast<uint32_t>(version));
        h.String(host);
        h.U16(port);
        h.Var(statusOnly ? 1 : 2);
        if (!Send(0, h.bytes))
            return false;
        state = statusOnly ? State::Status : State::Login;
        Writer login;
        if (!statusOnly)
            login.String(username);
        if (!statusOnly && version == Version::Release1201) {
            std::erase(profile, '-');
            login.U8(!profile.empty());
            if (!profile.empty()) {
                if (profile.size() != 32)
                    return false;
                for (size_t i = 0; i < 32; i += 2) {
                    unsigned byte = 0;
                    auto end = profile.data() + i + 2;
                    if (std::from_chars(end - 2, end, byte, 16).ptr != end)
                        return false;
                    login.U8(byte);
                }
            }
        }
        return Send(0, login.bytes);
    }
    bool Connection::Encryption(Reader& in) {
        const auto serverId = in.String(80);
        auto key = in.Array(8192);
        auto token = in.Array(1024);
        if (!in.ok || key.empty() || token.empty() || in.Remaining())
            return false;
        if (!authorize) {
            Fail("This server requires a verified Java account. Add and select one in Accounts.");
            return false;
        }
        const unsigned char* cursor = key.data();
        std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> pub(
            d2i_PUBKEY(nullptr, &cursor, static_cast<long>(key.size())), EVP_PKEY_free);
        if (!pub || cursor != key.data() + key.size() || EVP_PKEY_base_id(pub.get()) != EVP_PKEY_RSA ||
            EVP_PKEY_bits(pub.get()) < 1024 || EVP_PKEY_bits(pub.get()) > 4096)
            return false;
        std::array<uint8_t, 16> secret{};
        if (RAND_bytes(secret.data(), static_cast<int>(secret.size())) != 1)
            return false;
        const auto hash = SignedSha1(serverId, secret, key);
        std::string why;
        if (hash.empty() || !authorize(hash, why)) {
            Fail(why.empty() ? "Java session authorization failed" : why);
            return false;
        }
        auto rsa = [&](std::span<const uint8_t> input, Bytes& result) {
            std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx(
                EVP_PKEY_CTX_new(pub.get(), nullptr), EVP_PKEY_CTX_free);
            size_t n = 0;
            if (!ctx || EVP_PKEY_encrypt_init(ctx.get()) <= 0 ||
                EVP_PKEY_CTX_set_rsa_padding(ctx.get(), RSA_PKCS1_PADDING) <= 0 ||
                EVP_PKEY_encrypt(ctx.get(), nullptr, &n, input.data(), input.size()) <= 0)
                return false;
            result.resize(n);
            if (EVP_PKEY_encrypt(ctx.get(), result.data(), &n, input.data(), input.size()) <= 0)
                return false;
            result.resize(n);
            return true;
        };
        Bytes encSecret, encToken;
        if (!rsa(secret, encSecret) || !rsa(token, encToken))
            return false;
        auto next = std::make_unique<Cipher>();
        if (!next->Init(secret))
            return false;
        Writer reply;
        reply.Array(encSecret);
        reply.Array(encToken);
        std::lock_guard lock(sendMutex);
        if (!SendFrame(1, reply.bytes))
            return false;
        cipher = std::move(next);
        return true;
    }
    bool Connection::HandleLogin(uint32_t id, Reader& in) {
        switch (id) {
        case 0: {
            auto reason = in.String();
            if (!in.ok || in.Remaining())
                return false;
            Fail(std::move(reason));
            return false;
        }
        case 1:
            if (cipher)
                return false;
            return Encryption(in);
        case 2: { // S02: readStringFromBuffer(36) parsed by UUID.fromString, then any name of up to 16 characters.
            std::string idText;
            if (version == Version::Release1201) {
                static constexpr char hex[] = "0123456789abcdef";
                for (auto b : in.Raw(16)) {
                    if (idText.size() == 8 || idText.size() == 13 || idText.size() == 18 ||
                        idText.size() == 23)
                        idText += '-';
                    idText += hex[b >> 4];
                    idText += hex[b & 15];
                }
            } else
                idText = in.String(36 * 4);
            auto name = in.String(16 * 4);
            if (version == Version::Release1201) {
                auto count = in.Var();
                if (count > in.Remaining() / 3)
                    return false;
                while (count-- && in.ok) {
                    in.String();
                    in.String();
                    if (in.U8())
                        in.String();
                }
            }
            if (!in.ok || in.Remaining() || !LooseUuid(idText) || Utf16Length(name) > 16)
                return false;
            uuid = std::move(idText);
            username = std::move(name);
            state = State::Play;
            return true;
        }
        case 3: {
            return SetCompression(in);
        }
        case 4: {
            if (version != Version::Release1201)
                return false;
            Writer response;
            response.Var(in.Var());
            in.String();
            in.Raw(in.Remaining());
            response.U8(0);
            return in.ok && Send(2, response.bytes);
        }
        default:
            return false;
        }
    }
    bool Connection::SetCompression(Reader& in) {
        const auto threshold = static_cast<int32_t>(in.Var());
        if (!in.ok || in.Remaining() || threshold > static_cast<int32_t>(kMaxPacket))
            return false;
        std::lock_guard lock(sendMutex);
        compression = threshold < 0 ? -1 : threshold;
        return true;
    }
    bool Connection::HandleModernPlay(uint32_t id, Reader& in, const Receive& receive) {
        if (!receive || id > 0x6e)
            return false;

        if (id == 0x00) {
            if (in.Remaining())
                return false;

            inBundle = !inBundle;
            if (inBundle)
                return true;

            auto batch = std::move(bundle);
            bundle.clear();
            bundleBytes = 0;
            for (const auto& [type, bytes] : batch) {
                Reader body{bytes};
                if (!receive(type, body) || !body.ok || body.Remaining())
                    return false;
            }

            return true;
        }

        if (!inBundle)
            return receive(id, in);

        if (bundle.size() >= 4096 || in.Remaining() > kMaxPacket - bundleBytes)
            return false;

        const auto body = in.Raw(in.Remaining());
        bundleBytes += body.size();
        bundle.emplace_back(id, Bytes(body.begin(), body.end()));
        return in.ok;
    }

    void Connection::Poll(const Receive& receive) {
        auto s = state.load();
        if (s == State::Closed || s == State::Failed)
            return;
        if (s != State::Play && std::chrono::steady_clock::now() > deadline) {
            Fail("Java connection timed out");
            return;
        }
        std::vector<util::SocketEvent> events;
        socket.Poll(events);
        for (auto& e : events) {
            if (state == State::Failed || state == State::Closed)
                break;
            if (e.kind == util::SocketEvent::Kind::Open) {
                if (state != State::Opening || !Handshake()) {
                    Fail("Java handshake could not be sent");
                    break;
                }
                continue;
            }
            if (e.kind == util::SocketEvent::Kind::Close) {
                Fail(e.error.empty() ? "Java server closed the connection" : e.error);
                break;
            }
            rxBytes += e.data.size();
            if (cipher && !cipher->Decrypt(e.data)) {
                Fail("Java AES stream decryption failed");
                break;
            }
            if (offset) {
                pending.erase(pending.begin(), pending.begin() + static_cast<ptrdiff_t>(offset));
                offset = 0;
            }
            if (e.data.size() > kMaxPacket || pending.size() > kMaxPacket - e.data.size()) {
                Fail("Java receive buffer exceeded limit");
                break;
            }
            pending.insert(pending.end(), e.data.begin(), e.data.end());
            Bytes packet;
            for (;;) {
                auto result = Extract(pending, offset, packet, compression);
                if (result == Decode::NeedMore)
                    break;
                if (result == Decode::Invalid) {
                    Fail("Invalid Java packet framing");
                    break;
                }
                Reader in{packet};
                uint32_t id = in.Var();
                ++rxPackets;
                if (!in.ok) {
                    Fail("Invalid Java packet ID");
                    break;
                }
                const auto packetState = state.load();
                const auto bodyBytes = in.Remaining();
                const auto bodyStart = in.at;
                bool good = false;
                if (packetState == State::Login)
                    good = HandleLogin(id, in);
                else if (packetState == State::Play && version == Version::Release1201)
                    good = HandleModernPlay(id, in, receive);
                else if (packetState == State::Play && version == Version::Release189 && id == 0x46)
                    good = SetCompression(in);
                else if ((packetState == State::Play && RegisteredPlay(version, id, true)) ||
                         (packetState == State::Status && ValidateStatus(id, in.data.subspan(in.at), true))) {
                    if (packetState == State::Play && version == Version::Release1122 &&
                        id == static_cast<uint32_t>(v1122::Clientbound::PluginMessage)) {
                        Reader probe = in;
                        std::string channel;
                        Bytes payload;
                        if (v1122::ReadPluginMessage(probe, channel, payload) &&
                            v1122::ForgeChannel(channel)) {
                            Fail("This Forge 1.12.2 server requires a mod handshake (" + channel +
                                 "). Perlin does not yet support required Forge mods or custom registries.");
                            break;
                        }
                    }
                    good = receive && receive(id, in);
                    if (version == Version::Release1122 && packetState == State::Play)
                        good = good && in.Remaining() == 0;
                }
                if (!good || !in.ok) {
                    if (state != State::Failed && state != State::Closed) {
                        const char* phase = packetState == State::Login  ? "login"
                                            : packetState == State::Play ? "play"
                                                                         : "status";
                        Fail("Invalid Java packet " + std::to_string(id) + " (" + phase + ", body " +
                             std::to_string(bodyBytes) + " bytes, read " + std::to_string(in.at - bodyStart) +
                             ")");
                    }
                    break;
                }
                if (state == State::Failed || state == State::Closed)
                    break;
            }
        }
    }
}
