#pragma once
#include "network/java/JavaProtocol.hpp"
#include "util/ModSocket.hpp"
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace perlin::java {
    std::optional<std::pair<std::string, uint16_t>> LookupSrv(const std::string& host);
    // Transport, framing and login state are independent of the world and UI.
    class Connection {
    public:
        enum class State { Closed, Opening, Login, Play, Status, Failed };
        using Authorize = std::function<bool(const std::string& serverHash, std::string& error)>;
        using Receive = std::function<bool(uint32_t, Reader&)>;
        Connection();
        ~Connection();
        Connection(const Connection&) = delete;
        Connection& operator=(const Connection&) = delete;
        bool Open(std::string host, uint16_t port, std::string username, Authorize authorize,
                  bool status = false, Version version = Version::Release189, std::string profile = {});
        void Poll(const Receive& receive);
        bool Send(uint32_t id, std::span<const uint8_t> body = {});
        void Close();
        State GetState() const {
            return state.load();
        }
        Version ProtocolVersion() const {
            return version;
        }
        const std::string& Error() const {
            return error;
        }
        const std::string& UUID() const {
            return uuid;
        }
        const std::string& Username() const {
            return username;
        }
        uint64_t TxBytes() const {
            return txBytes;
        }
        uint64_t RxBytes() const {
            return rxBytes;
        }
        uint64_t TxPackets() const {
            return txPackets;
        }
        uint64_t RxPackets() const {
            return rxPackets;
        }

    private:
        struct Cipher;
        bool HandleLogin(uint32_t id, Reader& in);
        bool SetCompression(Reader& in);
        bool Encryption(Reader& in);
        bool SendFrame(uint32_t id, std::span<const uint8_t> body);
        bool Handshake();
        void Fail(std::string reason);
        util::SocketSet socket;
        std::string host, username, uuid, error;
        uint16_t port = 0;
        Authorize authorize;
        std::atomic<State> state{State::Closed};
        std::chrono::steady_clock::time_point deadline{};
        bool statusOnly = false;
        Version version = Version::Release189;
        std::string profile;
        std::mutex sendMutex;
        int compression = -1;
        std::unique_ptr<Cipher> cipher;
        bool HandleModernPlay(uint32_t id, Reader& in, const Receive& receive);
        bool inBundle = false;
        size_t bundleBytes = 0;
        std::vector<std::pair<uint32_t, Bytes>> bundle;
        Bytes pending;
        size_t offset = 0;
        std::atomic<uint64_t> txBytes{0}, rxBytes{0}, txPackets{0}, rxPackets{0};
    };
}
