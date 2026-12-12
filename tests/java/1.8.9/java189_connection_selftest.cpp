#include "client/systems/multiplayer/java/Session.hpp"
#include "network/java/JavaTeams.hpp"
#include <chrono>
#include <iostream>
#include <thread>
using namespace perlin::java;
int main(int argc, char** argv) {
    if (argc != 2 && argc != 3)
        return 2;
    const bool online = argc == 3;
    bool authorized = false;
    std::string hash;
    Connection::Authorize auth;
    if (online)
        auth = [&](const std::string& h, std::string&) {
            authorized = true;
            hash = h;
            return true;
        };
    auto session = perlin::java::session::Create(Version::Release189);
    if (!session->Open("127.0.0.1", static_cast<uint16_t>(std::stoi(argv[1])), "Perlin", auth))
        return 3;
    Connection& c = *session->Transport();
    bool joined = false, keepalive = false, team = false, recovered = false;
    TeamBook teams;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline && c.GetState() != Connection::State::Failed &&
           !(joined && keepalive && team && recovered)) {
        c.Poll([&](uint32_t id, Reader& r) {
            if (id == 1) {
                joined = r.U32() == 1234;
                return joined;
            }
            if (id == 62) {
                TeamUpdate update;
                std::string_view reason;
                if (ConsumeTeamPacket(r, update, reason)) {
                    teams.Apply(update);
                    team = update.color == -1 && teams.Format("Player") == "[R] Player !";
                } else
                    recovered = r.ok && !r.Remaining() && team;
                return r.ok;
            }
            if (id == 0) {
                Writer w;
                auto k = r.Var();
                keepalive = k == 123456 && c.GetState() == Connection::State::Play;
                w.Var(k);
                return keepalive && c.Send(0, w.bytes);
            }
            return false;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!joined || !keepalive || !team || !recovered || c.Username() != "Perlin" ||
        c.UUID() != "12345678-1234-1234-1234-123456789012") {
        std::cerr << c.Error() << '\n';
        return 4;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    if (online) {
        if (!authorized || hash.empty())
            return 7;
        std::cout << "Session hash: " << hash << '\n';
    }
    std::cout << "Java loopback login, compression, scoreboard team recovery and keepalive passed\n";
}
