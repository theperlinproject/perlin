#include "client/systems/model/LocalActor.hpp"
#include <cassert>
#include <limits>
int main() {
    using namespace perlin::entity;
    LocalActor a;
    a.type = "example:actor";
    a.nameTag = "Test";
    a.x = -42.25;
    a.y = 64;
    a.z = 19.5;
    a.variant = 3;
    a.scale = 2;
    a.headYaw = 35;
    a.variables["animation.speed"] = 1.25f;
    auto bytes = EncodeLocalActor(kLocalActorIdBase, false, a);
    uint64_t id = 0;
    bool removed = true;
    LocalActor b;
    assert(DecodeLocalActor(bytes, id, removed, b));
    assert(id == kLocalActorIdBase && !removed && b.type == a.type && b.nameTag == a.nameTag);
    assert(b.x == a.x && b.y == a.y && b.z == a.z && b.scale == a.scale && b.variant == a.variant);
    assert(b.variables == a.variables && b.headYaw == a.headYaw);
    for (size_t i = 0; i < bytes.size(); ++i) {
        std::vector<uint8_t> truncated(bytes.begin(), bytes.begin() + i);
        assert(!DecodeLocalActor(truncated, id, removed, b));
    }
    bytes.push_back(0);
    assert(!DecodeLocalActor(bytes, id, removed, b));
    bytes = EncodeLocalActor(kLocalActorIdBase, true);
    assert(DecodeLocalActor(bytes, id, removed, b) && removed);
    assert(!DecodeLocalActor(EncodeLocalActor(123, true), id, removed, b));
    a.x = std::numeric_limits<double>::infinity();
    assert(!ValidLocalActor(a));
    a.x = 0;
    a.variables["BAD!"] = 0;
    assert(!ValidLocalActor(a));
}
