#include "client/systems/model/EntityTracker.hpp"
#include <cstdlib>
#include <iostream>

using namespace perlin::entity;
static void Check(bool ok, const char* why) {
    if (!ok) {
        std::cerr << why << '\n';
        std::exit(1);
    }
}
int main() {
    EntityTracker tracker;
    for (int i = 0; i < 2048; ++i) {
        auto skin = std::make_shared<SkinData>();
        skin->skinRgba.resize(128 * 128 * 4);
        std::weak_ptr<const SkinData> owner = skin;
        const auto uuid = std::to_string(i);
        tracker.SetSkin(uuid, std::move(skin));
        tracker.RemoveSkin(uuid);
        Check(owner.expired(), "departed tab-list skin retained");
    }
    auto skin = std::make_shared<SkinData>();
    std::weak_ptr<const SkinData> owner = skin;
    tracker.SetSkin("visible", std::move(skin));
    tracker.AddPlayer(10, 20, "visible", "player", {}, 0, 0, 0, 0, "");
    tracker.RemoveSkin("visible");
    Check(!owner.expired(), "tab removal discarded a visible actor's skin");
    auto replacement = std::make_shared<SkinData>();
    std::weak_ptr<const SkinData> replacementOwner = replacement;
    tracker.SetSkin("visible", std::move(replacement), false);
    Check(owner.expired(), "skin replacement retained old skin");
    tracker.Remove(20);
    Check(replacementOwner.expired(), "skin update recreated a removed tab-list cache entry");
    const auto one = std::make_shared<SkinData>(), two = std::make_shared<SkinData>();
    Check(one->serial != two->serial && one->serial != 0, "skin cache serial collision");
    tracker.SetSkin("same", one);
    tracker.AddPlayer(100, 200, "same", "one", {}, 0, 0, 0, 0, "minecraft:sword");
    tracker.SetNameTag(100, "old name");
    Entity a;
    Check(tracker.Find(100, a) && a.skin == one && a.spawnSerial != 0, "spawn skin missing");
    const auto serial = a.spawnSerial;
    tracker.AddPlayer(101, 200, "same", "one", {}, 0, 0, 0, 0, "");
    Check(!tracker.Find(100, a) && tracker.Find(101, a) && a.spawnSerial != serial && a.nameTag.empty(),
          "old actor retained");
    tracker.AddPlayer(102, 201, "same", "other", {}, 0, 0, 0, 0, "");
    Check(tracker.Count() == 2, "different actors sharing UUID incorrectly merged");
    tracker.SetNameTag(101, "stale");
    tracker.SetArmor(101, 0, "minecraft:diamond_helmet");
    tracker.AddPlayer(101, 300, "different", "new", {}, 0, 0, 0, 0, "");
    tracker.Remove(200);
    Check(tracker.Find(101, a) && a.uniqueId == 300 && !a.skin && a.nameTag.empty() && a.armor[0].empty(),
          "recycled runtime inherited state or removed by old identity");
    const auto before = a.spawnSerial;
    tracker.SetNameTag(101, "retained");
    tracker.AddPlayer(101, 300, "different", "new", {}, 0, 0, 0, 0, "");
    Check(tracker.Find(101, a) && a.spawnSerial == before && a.nameTag == "retained",
          "duplicate add lost live metadata");
    tracker.SetHealth(101, 0);
    tracker.Remove(300);
    tracker.AddPlayer(103, 300, "different", "respawn", {}, 0, 0, 0, 0, "");
    Check(!tracker.Find(101, a) && tracker.Find(103, a) && !a.dying, "old corpse survived respawn");
    tracker.SetSelf(103, "different");
    tracker.SetSelf(102, "same");
    Check(tracker.Find(103, a) && !a.isSelf, "old local runtime still marked self");
    std::cout << "skin lifetimes and actor identity passed\n";
}
