#include "client/systems/multiplayer/session/NetworkStats.hpp"
#include "network/bedrock/BatchPipeline.hpp"
#include "network/ReceiveQueue.hpp"
#include "network/LatencySamples.hpp"
#include "network/NetherNetFraming.hpp"
#include "network/RttEstimator.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace perlin;
using namespace std::chrono_literals;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x);                                      \
            std::abort();                                                                                    \
        }                                                                                                    \
    } while (false)

class Fixture final : public Transport {
public:
    ReceiveQueue queue;
    std::atomic<bool> connected{true};
    std::atomic<int> sent{0};
    std::atomic<bool> holdWait{false}, waiting{false};
    void Disconnect() override {
        connected = false;
        queue.Close();
    }
    bool SendReliable(const std::vector<uint8_t>&) override {
        ++sent;
        return true;
    }
    bool SendUnreliable(const std::vector<uint8_t>& data) override {
        return SendReliable(data);
    }
    bool TryReceive(std::vector<uint8_t>& out) override {
        return queue.Pop(out);
    }
    bool TryReceiveTimed(ReceivedBatch& out) override {
        return queue.Pop(out);
    }
    bool SupportsReceiveWait() const override {
        return true;
    }
    bool WaitForData(std::chrono::milliseconds timeout) override {
        waiting = true;
        while (holdWait)
            std::this_thread::yield();
        return queue.Wait(timeout);
    }
    bool IsConnected() const override {
        return connected;
    }
    std::string LastError() const override {
        return {};
    }
    const NetherNetServerInfo& Info() const override {
        return info;
    }

private:
    NetherNetServerInfo info;
};

static void Await(const auto& condition) {
    const auto end = NetworkClock::now() + 3s;
    while (!condition()) {
        CHECK(NetworkClock::now() < end);
        std::this_thread::sleep_for(1ms);
    }
}
static PreparedBatch Decode(ReceivedBatch&& in) {
    PreparedBatch out;
    out.bytes = std::move(in.bytes);
    out.received = in.received;
    out.barrier = out.bytes.front() == 250;
    return out;
}
static void CheckReceiveTotals() {
    session::NetworkStats stats;
    CHECK(stats.ReceiveTotals().packets == 0);
    CHECK(stats.PacketCounts().empty());
    std::thread dispatch([&] {
        for (uint32_t i = 1; i <= 1000; ++i)
            stats.ReceivedBedrockPacket(i, 7);
    });
    for (int i = 0; i < 1000; ++i) {
        const auto snapshot = stats.ReceiveTotals();
        CHECK(snapshot.bytes == snapshot.packets * 7);
        CHECK(snapshot.lastId == snapshot.packets);
    }
    dispatch.join();
    stats.ReceivedBedrockPacket(42, 3);
    const auto totals = stats.ReceiveTotals();
    CHECK(totals.packets == 1001 && totals.bytes == 7003 && totals.lastId == 42);
    const auto counts = stats.PacketCounts();
    CHECK(counts.size() == 1000 && counts.at(42) == 2);
    stats.SetJavaTotals(9000, 1300);
    CHECK(stats.ReceiveTotals().packets == 1300);
    CHECK(stats.ReceiveTotals().bytes == 9000);
    CHECK(stats.PacketCounts() == counts);
}

int main() {
    CheckReceiveTotals();
    {
        Fixture net;
        BatchPipeline pipeline;
        CHECK(pipeline.Start(net, Decode));
        for (int i = 0; i < 250; ++i)
            net.queue.Push({static_cast<uint8_t>(i)});
        net.queue.Push({250});
        net.queue.Push({251});
        for (int i = 0; i <= 250; ++i) {
            PreparedBatch batch;
            Await([&] {
                return pipeline.PopOrDecode(net, batch);
            });
            CHECK(batch.bytes == std::vector<uint8_t>{static_cast<uint8_t>(i)});
            CHECK(batch.barrier == (i == 250));
            CHECK(batch.ready >= batch.received);
        }
        Await([&] {
            return pipeline.Drained();
        });
        pipeline.Stop();
        ReceivedBatch after;
        CHECK(net.TryReceiveTimed(after) && after.bytes == std::vector<uint8_t>{251});
    }
    {
        Fixture net;
        BatchPipeline pipeline;
        net.holdWait = true;
        CHECK(pipeline.Start(net, Decode));
        Await([&] {
            return net.waiting.load();
        });
        // The receive worker is parked. The main thread can take a ready
        // packet without waiting for the worker or adding another frame.
        net.queue.Push({1});
        PreparedBatch packet;
        CHECK(pipeline.PopOrDecode(net, packet) && packet.bytes == std::vector<uint8_t>{1});
        net.holdWait = false;
        net.Disconnect();
        pipeline.Stop();
    }
    {
        Fixture net;
        BatchPipeline pipeline;
        std::atomic<bool> decoding{false}, release{false};
        CHECK(pipeline.Start(net, [&](ReceivedBatch&& in) {
            decoding = true;
            while (!release)
                std::this_thread::yield();
            return Decode(std::move(in));
        }));
        net.queue.Push({1});
        Await([&] {
            return decoding.load();
        });
        net.queue.Push({2});
        PreparedBatch packet;
        // An in-flight older decode must not block input or allow packet 2
        // to overtake packet 1. Sending does not use the receive gate.
        CHECK(!pipeline.PopOrDecode(net, packet));
        CHECK(net.SendReliable({9}) && net.sent == 1);
        release = true;
        Await([&] {
            return pipeline.PopOrDecode(net, packet);
        });
        CHECK(packet.bytes == std::vector<uint8_t>{1});
        Await([&] {
            return pipeline.PopOrDecode(net, packet);
        });
        CHECK(packet.bytes == std::vector<uint8_t>{2});
        net.Disconnect();
        pipeline.Stop();
    }
    {
        std::vector<uint8_t> data(nethernet::kFragmentSize * 2 + 17, 0x4a), rebuilt;
        int expected = 2;
        CHECK(nethernet::SendFragments(data, [&](uint8_t remaining, const uint8_t* p, size_t n) {
            CHECK(remaining == expected--);
            rebuilt.insert(rebuilt.end(), p, p + n);
            // libdatachannel false means buffered; the next fragment is still sent.
            return false;
        }));
        CHECK(expected == -1 && rebuilt == data);
    }
    {
        RttEstimator rtt;
        CHECK(rtt.Timeout() == 1000);
        rtt.Sample(20);
        CHECK(rtt.Rtt() == 20 && rtt.Jitter() == 10 && rtt.Timeout() == 250);
        rtt.Sample(1400);
        CHECK(rtt.Rtt() > 20 && rtt.Jitter() > 10 && rtt.Timeout() > 250);
        LatencySamples samples;
        for (int i = 1; i <= 100; ++i)
            samples.Add(i);
        const auto s = samples.Read();
        CHECK(s.p50 == 50 && s.p95 == 95 && s.p99 == 99 && s.count == 100);
    }
    std::puts("network latency selftest passed");
}
