#include "network/NetherNet.hpp"
#include "network/NetherNetSignal.hpp"
#include "network/NetherNetJoin.hpp"
#include "network/WebOfferCompatibility.hpp"

#include "network/Http.hpp"

#include <emscripten.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <iostream>
#include <random>
#include <thread>
#include "util/Log.hpp"

extern "C" {
void perlin_nn_js_begin(uint32_t generation, const char* iceServers);
int perlin_nn_js_state(uint32_t generation);
int perlin_nn_js_offer(uint32_t generation, char* out, int capacity);
int perlin_nn_js_error(uint32_t generation, char* out, int capacity);
void perlin_nn_js_set_answer(uint32_t generation, const char* sdp);
int perlin_nn_js_send(uint32_t generation, const uint8_t* data, int size, int reliable);
int perlin_nn_js_max_message(uint32_t generation);
void perlin_nn_js_close(uint32_t generation);
void perlin_nn_js_stats(uint32_t generation, double* out);
}

namespace perlin {
    namespace {
        std::mutex g_activeMutex;
        NetherNet* g_active = nullptr;
        uint32_t g_activeGeneration = 0;
        std::atomic<uint32_t> g_nextGeneration{1};
        std::mutex g_iceMutex;
        std::string g_iceServers = "stun:stun.l.google.com:19302";

        enum JsState { kIdle = 0, kGathering = 1, kOfferReady = 2, kOpen = 3, kFailed = 4, kAnswered = 5 };

        using nethernet::StripIdentityLines;

        std::string JsError(uint32_t generation) {
            std::string text(512, '\0');
            const int n = perlin_nn_js_error(generation, text.data(), static_cast<int>(text.size()));
            text.resize(static_cast<size_t>(std::max(0, n)));
            return text;
        }

        bool WaitForState(uint32_t generation, int expected, int timeoutMs) {
            const auto start = std::chrono::steady_clock::now();
            for (;;) {
                const int state = perlin_nn_js_state(generation);
                if (state == kFailed || state == kIdle)
                    return false;
                if (state == expected)
                    return true;
                if (std::chrono::steady_clock::now() - start > std::chrono::milliseconds(timeoutMs))
                    return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
            }
        }
    }

    struct NetherNet::Impl {
        uint32_t generation = 0;
        size_t fragmentSize = kFragmentSize;
    };

    void NetherNet::SetIceServers(const std::string& servers) {
        std::lock_guard lock(g_iceMutex);
        g_iceServers = servers;
    }

    NetherNet::NetherNet() = default;

    NetherNet::~NetherNet() {
        Disconnect();
    }

    bool NetherNet::ProbeAt(const std::string& host, SignalingRoute route, NetherNetServerInfo& info,
                            std::string& error, int timeoutSecs) {
        http::Response r =
            http::RequestWebSignaling(host, route.port, route.https, "GET", "/v1/join", "", "", timeoutSecs);
        if (r.status == 0) {
            error =
                "could not reach the NetherNet signaling endpoint (server down, relay unavailable, or blocked by CORS). "
                "For servers without CORS support, run serve.py locally or ask the server operator to enable CORS.";
            if (!r.error.empty())
                error += " (" + r.error + ")";
            return false;
        }
        if (r.status < 200 || r.status >= 300) {
            error = "GET /v1/join -> HTTP " + std::to_string(r.status) + " " + r.body;
            return false;
        }
        auto parsed = nethernet::ParseJoinAdvertisement(r.body);
        if (!parsed) {
            error = "GET /v1/join returned non-JSON: " + r.body;
            return false;
        }
        info = std::move(*parsed);
        return true;
    }

    void NetherNet::OnReliableMessage(const uint8_t* data, size_t size) {
        receive->Reliable(data, size);
    }
    void NetherNet::OnUnreliableMessage(const uint8_t* data, size_t size) {
        receive->Unreliable(data, size);
    }

    void NetherNet::OnWebMessage(bool reliable, const uint8_t* data, size_t size) {
        if (reliable)
            OnReliableMessage(data, size);
        else
            OnUnreliableMessage(data, size);
    }

    void NetherNet::OnWebClosed() {
        connected = false;
    }

    bool NetherNet::ConnectFriend(friendworld::Lease&, const ClientIdentity&) {
        lastError = "joining a friend's world isn't available in the browser";
        return false;
    }

    bool NetherNet::Connect(const std::string& host, SignalingRoute route, const ClientIdentity& identity,
                            int probeTimeout, const nethernet::JoinPreference& preference) {
        Disconnect();
        receive = std::make_shared<ReceiveState>();
        lastError.clear();

        if (!Probe(host, route, serverInfo, lastError, probeTimeout))
            return false;
        Log("nethernet", "probe ok: '{}' protocol {} version {}", serverInfo.name, serverInfo.protocol,
            serverInfo.version);

        std::random_device rd;
        std::mt19937_64 rng((static_cast<uint64_t>(rd()) << 32) | rd());
        uint64_t netId = rng();
        if (netId == 0)
            netId = 1;

        if (!nethernet::ApplyJoinProfile(serverInfo, preference)) {
            lastError = "No supported version for the requested Bedrock protocol";
            return false;
        }
        Log("nethernet", "join profile: protocol {} version {} (advertised {} {})", serverInfo.protocol,
            serverInfo.version, serverInfo.advertisedProtocol, serverInfo.advertisedVersion);
        impl = std::make_unique<Impl>();
        uint32_t generation = g_nextGeneration.fetch_add(1);
        if (!generation)
            generation = g_nextGeneration.fetch_add(1);
        impl->generation = generation;
        {
            std::lock_guard lock(g_activeMutex);
            if (g_active)
                g_active->OnWebClosed();
            g_active = this;
            g_activeGeneration = generation;
        }

        std::string ice;
        {
            std::lock_guard lock(g_iceMutex);
            ice = g_iceServers;
        }
        perlin_nn_js_begin(generation, ice.c_str());
        Log("nethernet", "offer requested, gathering ICE...");
        if (!WaitForState(generation, kOfferReady, 20000)) {
            lastError = "WebRTC offer failed: " + JsError(generation);
            Disconnect();
            return false;
        }

        std::string offer(65536, '\0');
        const int offerSize = perlin_nn_js_offer(generation, offer.data(), static_cast<int>(offer.size()));
        if (offerSize <= 0 || static_cast<size_t>(offerSize) >= offer.size() - 1) {
            lastError = "WebRTC offer missing or too large";
            Disconnect();
            return false;
        }
        offer.resize(static_cast<size_t>(offerSize));
        std::string offerClean;
        offerClean.reserve(offer.size());
        for (size_t i = 0; i < offer.size(); i++) {
            if (offer[i] == '\r' && i + 1 < offer.size() && offer[i + 1] == '\r')
                continue;
            offerClean.push_back(offer[i]);
        }
        offer.swap(offerClean);
        if (offer.find("a=candidate:") == std::string::npos) {
            lastError = "WebRTC did not gather usable ICE candidates; check browser WebRTC policy";
            Disconnect();
            return false;
        }
        if (!offer.ends_with("\r\n")) {
            if (!offer.ends_with("\n"))
                offer += "\r\n";
        }
        if (offer.find("a=end-of-candidates") == std::string::npos)
            offer += "a=end-of-candidates\r\n";
        Log("nethernet", "completed browser ICE offer: {} bytes, host candidates {}", offer.size(),
            offer.find(" typ host") != std::string::npos);

        if (!identity.Valid() || identity.MultiplayerToken().empty()) {
            lastError = "no client identity for offer";
            Disconnect();
            return false;
        }
        // First try the browser's original complete SDP. Only a 400 triggers
        // the alternate formatting; never retry authentication or policy errors.
        std::string netIdStr;
        http::Response answer;
        const auto postOffer = [&](uint64_t id, const std::string& raw) {
            const std::string identified = identity.AssertOffer(raw);
            if (identified.empty())
                return false;
            netIdStr = std::to_string(id);
            const auto registration =
                http::RequestWebSignaling(host, route.port, route.https, "GET",
                                          nethernet::JoinRegistrationPath(serverInfo, id), "", "", 5);
            Log("nethernet", "join registration HTTP {}", registration.status);
            if (registration.status < 200 || registration.status >= 300)
                Log("nethernet",
                    "join registration not confirmed; trying the SDP offer (use the matching serve.py)");
            Log("nethernet", "offer ready ({} bytes), POSTing to /v1/join/{}...", identified.size(),
                netIdStr);
            answer = http::RequestWebSignaling(host, route.port, route.https, "POST", "/v1/join/" + netIdStr,
                                               identified, "application/sdp", 15);
            Log("nethernet", "POST status {}, answer {} bytes", answer.status, answer.body.size());
            return true;
        };
        if (!postOffer(netId, offer)) {
            lastError = "failed to build offer identity assertion";
            Disconnect();
            return false;
        }
        if (answer.status == 400) {
            auto compatible = nethernet::CompatibleWebOffer(offer);
            if (compatible != offer && perlin_nn_js_state(generation) == kOfferReady) {
                uint64_t retryId;
                do {
                    retryId = rng();
                } while (retryId == 0 || retryId == netId);
                Log("nethernet", "HTTP 400; retrying once with a normalized data-channel SDP");
                if (!postOffer(retryId, compatible)) {
                    lastError = "failed to sign normalized WebRTC offer";
                    Disconnect();
                    return false;
                }
            }
        }
        if (answer.status == 0) {
            lastError = "POST offer: request failed (CORS or connection). " + answer.error;
            Disconnect();
            return false;
        }
        if (answer.status < 200 || answer.status >= 300) {
            lastError = "POST /v1/join/" + netIdStr + " -> HTTP " + std::to_string(answer.status) + " " +
                        answer.body.substr(0, 300);
            if (answer.status == 400)
                lastError +=
                    " (server rejected the browser WebRTC offer; check server/browser SDP compatibility)";
            Disconnect();
            return false;
        }
        if (answer.body.size() < 16 || !answer.body.starts_with("v=")) {
            lastError = "signaling refused the offer (session error " + answer.body.substr(0, 32) + ")";
            Disconnect();
            return false;
        }

        perlin_nn_js_set_answer(generation, StripIdentityLines(answer.body).c_str());
        Log("nethernet", "remote description set, waiting for datachannel...");
        if (!WaitForState(generation, kOpen, 25000)) {
            const std::string detail = JsError(generation);
            lastError = "NetherNet data channels never became ready (ICE/DTLS/SCTP failed" +
                        (detail.empty() ? std::string() : ": " + detail) + "; check server UDP reachability)";
            Disconnect();
            return false;
        }

        const int maxMessage = perlin_nn_js_max_message(generation);
        if (maxMessage < 2) {
            lastError = "invalid WebRTC SCTP message size";
            Disconnect();
            return false;
        }
        impl->fragmentSize = std::min(kFragmentSize, static_cast<size_t>(maxMessage - 1));
        connected = true;
        if (perlin_nn_js_state(generation) != kOpen) {
            lastError = "WebRTC channel closed during startup: " + JsError(generation);
            Disconnect();
            return false;
        }
        Log("nethernet", "both data channels open; maximum fragment payload {} bytes", impl->fragmentSize);
        return true;
    }

    void NetherNet::Disconnect() {
        connected = false;
        if (impl) {
            const auto generation = impl->generation;
            {
                std::lock_guard lock(g_activeMutex);
                if (g_active == this && g_activeGeneration == generation) {
                    g_active = nullptr;
                    g_activeGeneration = 0;
                }
            }
            perlin_nn_js_close(generation);
            impl.reset();
        }
        receive->queue.Close();
    }

    static bool SendFramed(uint32_t generation, size_t fragmentSize, bool reliable,
                           const std::vector<uint8_t>& data) {
        if (data.empty())
            return true;
        const size_t fragments = (data.size() - 1) / fragmentSize + 1;
        if (fragments > 256 || (!reliable && fragments != 1))
            return false;
        std::vector<uint8_t> message;
        message.reserve(std::min(data.size(), fragmentSize) + 1);
        for (size_t i = 0; i < fragments; ++i) {
            const size_t offset = i * fragmentSize;
            const size_t len = std::min(fragmentSize, data.size() - offset);
            message.resize(len + 1);
            message[0] = static_cast<uint8_t>(fragments - 1 - i);
            std::memcpy(message.data() + 1, data.data() + offset, len);
            // The synchronous JS proxy consumes the buffer before it returns.
            if (!perlin_nn_js_send(generation, message.data(), static_cast<int>(message.size()),
                                   reliable ? 1 : 0))
                return false;
        }
        return true;
    }

    bool NetherNet::SendReliable(const std::vector<uint8_t>& data) {
        return connected && impl && SendFramed(impl->generation, impl->fragmentSize, true, data);
    }

    bool NetherNet::SendUnreliable(const std::vector<uint8_t>& data) {
        return connected && impl && SendFramed(impl->generation, impl->fragmentSize, false, data);
    }

    bool NetherNet::IsConnected() const {
        return connected;
    }

    std::string NetherNet::LastError() const {
        if (!lastError.empty() || !impl || connected)
            return lastError;
        return JsError(impl->generation);
    }

    TransportStats NetherNet::Stats() const {
        TransportStats out;
        if (!impl || !connected)
            return out;
        double stats[3] = {-1, 0, 0};
        perlin_nn_js_stats(impl->generation, stats);
        out.rttMs = stats[0];
        out.bufferedSendBytes = static_cast<size_t>(std::max(0.0, stats[1]));
        out.route = stats[2] == 1 ? "direct" : stats[2] == 2 ? "relay" : "unknown";
        out.bufferedReceiveBytes = receive->queue.PendingBytes();
        return out;
    }

    bool NetherNet::TryReceive(std::vector<uint8_t>& out) {
        return receive->queue.Pop(out);
    }
}

extern "C" {
EMSCRIPTEN_KEEPALIVE void perlin_nn_on_message(uint32_t generation, const uint8_t* data, int size,
                                               int reliable) {
    std::lock_guard lock(perlin::g_activeMutex);
    if (size > 0 && perlin::g_active && perlin::g_activeGeneration == generation)
        perlin::g_active->OnWebMessage(reliable != 0, data, static_cast<size_t>(size));
}

EMSCRIPTEN_KEEPALIVE void perlin_nn_on_closed(uint32_t generation) {
    std::lock_guard lock(perlin::g_activeMutex);
    if (perlin::g_active && perlin::g_activeGeneration == generation)
        perlin::g_active->OnWebClosed();
}
}
