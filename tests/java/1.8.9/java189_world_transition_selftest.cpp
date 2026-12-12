#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "network/java/JavaMovement.hpp"
#include <cstdlib>
#include <iostream>

using namespace perlin;
int main() {
    unsigned checks = 0;
    auto check = [&](bool ok, const char* what) {
        ++checks;
        if (!ok) {
            std::cerr << what << '\n';
            std::exit(1);
        }
    };
    for (unsigned flags = 0; flags < 8; ++flags)
        check(session::JavaWorldReady(flags & 1, flags & 2, flags & 4) == (flags == 7), "Java loading gate");
    check(!session::WorldTransitionObserved(-1, 0, true, 0, 1), "first world does not restart loading");
    check(!session::WorldTransitionObserved(0, 0, true, 1, 1), "steady world does not restart loading");
    check(session::WorldTransitionObserved(0, 0, true, 1, 3),
          "proxy round trip in one poll changes world serial");
    check(session::WorldTransitionObserved(0, 1, true, 1, 2), "different Java dimension");
    check(!session::WorldTransitionObserved(0, 0, false, 1, 2), "Bedrock same dimension behaviour unchanged");
    check(session::WorldTransitionObserved(0, 1, false, 1, 1), "Bedrock dimension change");
    // A sparse world can supply the initial position before a single terrain column.
    java::Writer packet;
    packet.F64(0.5);
    packet.F64(64);
    packet.F64(-0.5);
    packet.F32(90);
    packet.F32(0);
    packet.U8(0);
    java::Reader reader{packet.bytes};
    java::PositionLook previous{}, position{};
    bool ack = false, known = false;
    check(!session::JavaWorldReady(true, ack, known), "wait before S08");
    check(java::ReadPositionLook(reader, previous, position) && reader.Remaining() == 0, "S08 decoded");
    known = true;
    check(!session::JavaWorldReady(true, ack, known), "wait for outgoing acknowledgement");
    ack = true;
    check(session::JavaWorldReady(true, ack, known), "no terrain quota after S08 ACK");
    ack = known = false;
    check(!session::JavaWorldReady(true, ack, known), "respawn resets readiness");
    std::cout << checks << " Java world transition checks passed\n";
}
