#pragma once
#include "network/bedrock/ClientIdentity.hpp"
#include "network/Transport.hpp"
#include "util/ServerAddress.hpp"
#include <algorithm>
#include <atomic>
#include "network/ReceiveQueue.hpp"
#include "network/NetherNetFraming.hpp"
#include "network/NetherNetJoin.hpp"
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace perlin {

    namespace friendworld {
        struct Lease;
        struct IceServerInfo;
    }

    namespace nethernet {
        class SignalInbox;
        class CandidateLog;
    }

    class NetherNet : public Transport {
    public:
        static constexpr size_t kFragmentSize = nethernet::kFragmentSize;

        NetherNet();
        ~NetherNet() override;

        NetherNet(const NetherNet&) = delete;
        NetherNet& operator=(const NetherNet&) = delete;

        static void SetIceServers(const std::string& servers);

        // Tries the signaling addresses in the game's order: HTTPS on the
        // port (and on 443 for the default port), then plain HTTP on the same
        // ports. The route that answers is kept for the join.
        static bool Probe(const std::string& host, SignalingRoute& route, NetherNetServerInfo& info,
                          std::string& error, int timeoutSecs) {
            std::vector<SignalingRoute> candidates{route};
            if (route.fallbackPort)
                candidates.push_back({route.fallbackPort, 0, route.https, false});
            if (route.httpFallback && route.https) {
                candidates.push_back({route.port, 0, false, false});
                if (route.fallbackPort)
                    candidates.push_back({80, 0, false, false});
            }
            std::string firstError;
            for (size_t i = 0; i < candidates.size(); ++i) {
                SignalingRoute candidate = candidates[i];
                candidate.fallbackPort = 0;
                candidate.httpFallback = false;
                const bool last = i + 1 == candidates.size();
                if (ProbeAt(host, candidate, info, error, last ? timeoutSecs : std::min(timeoutSecs, 3))) {
                    route = candidate;
                    return true;
                }
                if (firstError.empty())
                    firstError = error;
            }
            error = firstError;
            return false;
        }
        static bool ProbeLocal(const std::string& host, uint16_t port, NetherNetServerInfo& info,
                               std::string& error, int timeoutSecs) {
            return ProbeAt(host, {port, 0, false}, info, error, timeoutSecs);
        }

        bool Connect(const std::string& host, SignalingRoute route, const ClientIdentity& identity,
                     int probeTimeout, const nethernet::JoinPreference& preference = {});
        bool ConnectFriend(friendworld::Lease& lease, const ClientIdentity& identity);
        void Disconnect() override;

        bool SendReliable(const std::vector<uint8_t>& data) override;
        bool SendUnreliable(const std::vector<uint8_t>& data) override;
        bool SendPacket(const std::vector<uint8_t>& data) {
            return SendReliable(data);
        }

        bool TryReceive(std::vector<uint8_t>& out) override;
        bool TryReceiveTimed(ReceivedBatch& out) override {
            return receive->queue.Pop(out);
        }
#ifndef __EMSCRIPTEN__
        bool SupportsReceiveWait() const override {
            return true;
        }
        bool WaitForData(std::chrono::milliseconds timeout) override {
            return receive->queue.Wait(timeout);
        }
#endif
        TransportStats Stats() const override;

#ifdef __EMSCRIPTEN__
        void OnWebMessage(bool reliable, const uint8_t* data, size_t size);
        void OnWebClosed();
#endif

        bool IsConnected() const override;
#ifdef __EMSCRIPTEN__
        std::string LastError() const override;
#else
        std::string LastError() const override {
            return lastError;
        }
#endif
        const NetherNetServerInfo& Info() const override {
            return serverInfo;
        }

    private:
        static bool ProbeAt(const std::string& host, SignalingRoute route, NetherNetServerInfo& info,
                            std::string& error, int timeoutSecs);
        void OnReliableMessage(const uint8_t* data, size_t size);
        void OnUnreliableMessage(const uint8_t* data, size_t size);

        bool Fail(std::string why);
        std::expected<void, std::string> BuildPeer(const std::vector<friendworld::IceServerInfo>& relays);
        std::shared_ptr<nethernet::CandidateLog> WirePeerCallbacks();
        std::expected<void, std::string> OpenChannels();
        std::expected<std::string, std::string> BuildSignedOffer(const friendworld::Lease& lease,
                                                                 const ClientIdentity& identity);
        std::expected<void, std::string> SendOffer(friendworld::Lease& lease, const std::string& connectionId,
                                                   const std::string& signedOffer,
                                                   const nethernet::CandidateLog& candidates);
        void AddRemoteCandidate(const std::string& text);
        std::expected<void, std::string> AwaitChannelOpen(const friendworld::Lease& lease,
                                                          nethernet::SignalInbox& inbox);
        std::expected<void, std::string> NegotiateWithHost(friendworld::Lease& lease,
                                                           const ClientIdentity& identity,
                                                           const nethernet::CandidateLog& candidates);

        std::shared_ptr<int> life = std::make_shared<int>(0);
        std::atomic<bool> connected{false};
        std::string lastError;
        NetherNetServerInfo serverInfo;

        struct Signals;
        struct Impl;
        std::unique_ptr<Impl> impl;

        struct ReceiveState {
            ReceiveQueue queue;
            std::vector<uint8_t> reassembly;
            std::mutex reassemblyMutex;
            void Reliable(const uint8_t* data, size_t size) {
                if (!size)
                    return;
                std::lock_guard lock(reassemblyMutex);
                if (data[0] == 0 && reassembly.empty()) {
                    queue.Push(std::vector<uint8_t>(data + 1, data + size));
                    return;
                }
                reassembly.insert(reassembly.end(), data + 1, data + size);
                if (data[0] == 0) {
                    queue.Push(std::move(reassembly));
                    reassembly.clear();
                }
            }
            void Unreliable(const uint8_t* data, size_t size) {
                if (size)
                    queue.Push(std::vector<uint8_t>(data + 1, data + size));
            }
        };
        std::shared_ptr<ReceiveState> receive = std::make_shared<ReceiveState>();
    };

}
