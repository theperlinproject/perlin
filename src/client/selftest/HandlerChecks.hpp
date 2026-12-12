#pragma once
namespace perlin::selftest::handler {
    void Check(bool ok, const char* what);
    template <class P> void Inject(perlin::GameSession& s, const P& packet) {
        s.InjectIncoming(P::kId, perlin::net::Encode(packet));
    }

    void CheckLoginAndPlayer();
}
