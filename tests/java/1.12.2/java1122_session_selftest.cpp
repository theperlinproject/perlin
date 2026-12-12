#include "network/java/1.12.2/Java1122Extras.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "network/java/JavaCreative.hpp"
#include "network/java/1.12.2/Java1122Sounds.hpp"
#include "network/java/1.12.2/Java1122Combat.hpp"
#include "network/java/JavaForgeStatus.hpp"
#include <iostream>
#include <cstdlib>
using namespace perlin::java;
namespace v = perlin::java::v1122;
unsigned checks = 0;
void Check(bool value, const char* text) {
    ++checks;
    if (!value) {
        std::cerr << "FAIL " << text << '\n';
        std::exit(1);
    }
}
int main() {
    std::set<uint32_t> handlers;
    for (uint32_t i = 0; i < 80; ++i)
        Check(handlers.insert(v::SessionHandler(i)).second, "distinct packet dispatch");
    Check(v::SessionHandler(0x20) == 0x120 && v::SessionHandler(0x2f) == 8 &&
              v::SessionHandler(0x43) == 0x143,
          "modern routes");
    Writer p;
    p.U16(0x8000);
    p.U16(0x7fff);
    p.U16(1);
    Reader delta{p.bytes};
    Check(v::RelativeCoordinate(delta) == -8 && v::RelativeCoordinate(delta) == 32767. / 4096 &&
              v::RelativeCoordinate(delta) == 1. / 4096,
          "relative scale");
    p = {};
    p.U8(0);
    p.Var(0);
    p.U8(0x18);
    p.U8(7);
    p.Var(2);
    p.F32(19.5f);
    p.U8(13);
    p.Var(0);
    p.U8(127);
    p.U8(255);
    Reader metadata{p.bytes};
    std::vector<v::MetadataValue> values;
    Check(v::ReadMetadata(metadata, values) && v::Complete(metadata) && values.size() == 3,
          "modern metadata");
    auto shared = v::SharedMetadata(values, "minecraft:player", true, true);
    Check(shared.size() == 3 && shared[0].integer == 8 && shared[1].index == 6 && shared[1].real == 19.5f &&
              shared[2].index == 10,
          "semantic conversion");
    for (size_t n = 0; n < p.bytes.size(); ++n) {
        Reader truncated{std::span(p.bytes).first(n)};
        Check(!v::ReadMetadata(truncated, values), "truncated metadata");
    }
    p = {};
    p.Var(23);
    p.Var(0);
    auto use = v::EncodeShared(2, p.bytes);
    Check(use && use->id == v::Serverbound::UseEntity && use->body.bytes == Bytes({23, 0, 0}),
          "main hand interact");
    p = {};
    p.Var(23);
    p.Var(1);
    auto attack = v::EncodeShared(2, p.bytes);
    Check(attack && attack->body.bytes == Bytes({23, 1}), "attack has no hand");
    auto swing = v::EncodeShared(10, {});
    Check(swing && swing->id == v::Serverbound::Animation && swing->body.bytes == Bytes({0}),
          "main hand swing");
    const auto combat = BuildCreativeTab(8, 442);
    const auto search = BuildCreativeTab(5, 442);
    Check(combat.size() == BuildCreativeTab(8, -1).size() + 1 && combat.back().id == 442 &&
              search.size() == BuildCreativeTab(5, -1).size() + 1 && search.back().id == 442,
          "shield is in combat and search only for versions with offhand support");
    Check(StackLimit(combat.back().id) == 1 && BuildCreativeTab(11, 442).empty(),
          "shield does not stack or populate the player tab");

    const Bytes granted{0, 0, 36, 1, 186, 1, 0, 0, 0};
    Reader grant{granted};
    const int window = grant.U8();
    const int slot = grant.U16();
    Slot shield;
    Inventory equipped;
    equipped.hasOffhand = true;
    Check(v::SessionHandler(0x16) == 0x2f && ReadSlot(grant, shield) && !grant.Remaining() &&
              shield == combat.back() && equipped.Set(window, slot, shield) &&
              v::ItemName(equipped.player[36].id, 0) == "minecraft:shield",
          "Set Slot grants the same shield as creative selection");
    equipped.Transfer(36);
    Check(equipped.player[45] == shield && Empty(equipped.player[36]), "granted shield equips in offhand");
    equipped.Open(2, {WindowKind::Chest, 27});
    Check(equipped.Set(0, 10, shield) && equipped.player[10] == shield && Empty(equipped.container[10]),
          "player inventory grant stays in the player inventory while a chest is open");

    Writer selected;
    selected.U16(45);
    WriteSlot(selected, shield);
    auto creative = v::EncodeShared(0x10, selected.bytes);
    Check(creative && creative->id == v::Serverbound::CreativeSlot &&
              creative->body.bytes == Bytes({0, 45, 1, 186, 1, 0, 0, 0}),
          "creative offhand uses slot 45 and the original shield id");

    Inventory old, modern;
    modern.hasOffhand = true;
    Check(old.Size() == 45 && old.At(45) == nullptr && modern.Size() == 46 && modern.At(45) != nullptr,
          "player size versioned");
    Check(modern.Set(-2, 40, MakeStack(442, 1, 0)) && modern.player[45].id == 442, "direct offhand slot");
    Check(!old.Set(-2, 40, MakeStack(442, 1, 0)), "legacy rejects offhand");
    modern.player[45] = {};
    modern.player[9] = MakeStack(442, 1, 0);
    modern.Transfer(9);
    Check(modern.player[45].id == 442 && Empty(modern.player[9]), "shift shield to offhand");
    Check(DescribeWindow("minecraft:brewing_stand", 0)->slots == 4 &&
              DescribeWindow("minecraft:brewing_stand", 0, true)->slots == 5,
          "brewing slots versioned");
    Inventory brewing;
    brewing.hasOffhand = true;
    brewing.Open(1, *DescribeWindow("minecraft:brewing_stand", 5, true));
    Check(brewing.Size() == 41 && brewing.PlayerWire(9) == 5 && brewing.PlayerWire(36) == 32 &&
              brewing.PlayerWire(45) == -1,
          "brewing boundaries exclude offhand");
    Check(brewing.Valid(4, MakeStack(377, 1, 0)) && !brewing.Valid(4, MakeStack(331, 1, 0)) &&
              brewing.Valid(3, MakeStack(437, 1, 0)) && !brewing.Valid(3, MakeStack(410, 1, 0)),
          "brewing fuel and ingredients");
    brewing.player[9] = MakeStack(377, 12, 0);
    brewing.Transfer(5);
    Check(brewing.container[4].count == 12 && Empty(brewing.player[9]), "fuel shift click");
    brewing.player[9] = MakeStack(438, 1, 0);
    brewing.Transfer(5);
    Check(brewing.container[0].id == 438 && Empty(brewing.player[9]), "splash potion shift click");
    brewing.player[36] = MakeStack(441, 1, 0);
    brewing.Click(0, 0, 2);
    Check(brewing.container[0].id == 441 && brewing.player[36].id == 438, "number swap potions");
    brewing.player[36] = MakeStack(374, 16, 0);
    brewing.Click(1, 0, 2);
    Check(brewing.container[1].count == 1 && brewing.player[36].count == 15,
          "number swap respects slot limit");
    brewing.player[36] = MakeStack(331, 4, 0);
    brewing.Click(4, 0, 2);
    Check(brewing.container[4].id == 377 && brewing.player[36].id == 331, "reject invalid number swap");
    for (int i = 219; i <= 234; ++i)
        Check(StackLimit(i) == 1, "shulker boxes nonstackable");
    p = {};
    p.U8(7);
    p.Var(1);
    p.Var(42);
    p.U8(255);
    Reader rocket{p.bytes};
    Check(v::ReadMetadata(rocket, values), "rocket metadata decode");
    shared = v::SharedMetadata(values, "minecraft:fireworks_rocket", false, false);
    Check(shared.size() == 1 && shared[0].index == v::kRocketAttachmentMetadata && shared[0].integer == 42,
          "rocket target semantic index");
    Check(v::SharedMetadata(values, "minecraft:item", false, false).empty(),
          "rocket metadata isolated by entity type");
    p = {};
    p.U8(6);
    p.Position(0, 0, 0);
    p.U8(0);
    auto swap = v::EncodeShared(7, p.bytes);
    Check(swap && swap->id == v::Serverbound::Dig && swap->body.bytes == p.bytes, "offhand swap action wire");
    Check(v::BlockName(251 * 16 + 14) == "minecraft:red_concrete" &&
              v::ItemName(442, 0) == "minecraft:shield",
          "modern registry");
    Check(v::Sounds.size() == 549 && v::Sounds.back() == "weather.rain.above", "sound registry");
    p = {};
    for (int i = 0; i < 16; ++i)
        p.U8(i);
    p.Var(0);
    p.String("{\"text\":\"Boss\"}");
    p.F32(.5);
    p.Var(2);
    p.Var(4);
    p.U8(3);
    Reader boss{p.bytes};
    v::BossUpdate b;
    Check(v::ReadBossUpdate(boss, b) && b.health == .5f && b.overlay == 4 && b.uuid[15] == 15, "boss add");
    for (size_t n = 0; n < p.bytes.size(); ++n) {
        Reader r{std::span(p.bytes).first(n)};
        Check(!v::ReadBossUpdate(r, b), "truncated boss");
    }
    p = {};
    p.Var(1);
    p.Var(2);
    p.Var(3);
    p.Var(4);
    Reader passengers{p.bytes};
    v::PassengerUpdate passenger;
    Check(v::ReadPassengers(passengers, passenger) && passenger.riders == std::vector<uint32_t>({3, 4}),
          "passengers");
    p.bytes.back() = 3;
    Reader duplicate{p.bytes};
    Check(!v::ReadPassengers(duplicate, passenger), "duplicate rider");
    p = {};
    p.Var(0);
    p.U8(1);
    p.U8(0);
    p.Var(2);
    p.Var(7);
    p.Var(8);
    p.Var(1);
    p.Var(8);
    Reader recipes{p.bytes};
    v::RecipesUpdate recipe;
    Check(v::ReadRecipes(recipes, recipe) && recipe.open && recipe.recipes.size() == 2 &&
              recipe.highlighted[0] == 8,
          "recipe init");
    p = {};
    p.U8(1);
    p.Var(1);
    p.String("minecraft:test");
    p.U8(0);
    p.U8(0);
    p.Var(1);
    p.String("a");
    p.Var(1);
    p.Var(1);
    p.String("a");
    p.Var(0);
    p.Var(1);
    p.String("minecraft:test");
    p.Var(1);
    p.String("a");
    p.U8(1);
    p.U64(1);
    Reader advancements{p.bytes};
    v::AdvancementUpdate a;
    Check(v::ReadAdvancements(advancements, a) && a.reset && a.added[0] == "minecraft:test",
          "advancement update");
    for (size_t n = 0; n < p.bytes.size(); ++n) {
        Reader r{std::span(p.bytes).first(n)};
        Check(!v::ReadAdvancements(r, a), "truncated advancement");
    }
    v::AdvancementState advancementsState;
    advancementsState.Apply(a);
    Check(advancementsState.Completed("minecraft:test"), "earned advancement");
    v::AdvancementUpdate tree;
    v::AdvancementDefinition child;
    child.id = "minecraft:child";
    child.parent = "minecraft:test";
    child.requirements = {{"a", "b"}, {"c"}};
    tree.definitions.push_back(child);
    tree.progress[child.id] = {{"a", 1}, {"b", std::nullopt}, {"c", 2}};
    advancementsState.Apply(tree);
    Check(advancementsState.Completed(child.id), "AND of OR advancement groups");
    tree.definitions.clear();
    tree.progress[child.id]["c"] = std::nullopt;
    advancementsState.Apply(tree);
    Check(!advancementsState.Completed(child.id), "missing requirement");
    tree = {};
    tree.removed.push_back("minecraft:test");
    advancementsState.Apply(tree);
    Check(advancementsState.definitions.empty() && advancementsState.progress.empty(),
          "recursive advancement removal");
    p = {};
    p.U8(12);
    p.Var(6);
    p.U8(1);
    p.U8(255);
    Reader babyRead{p.bytes};
    Check(v::ReadMetadata(babyRead, values), "read baby flag");
    auto baby = v::SharedMetadata(values, "minecraft:llama", false, true);
    Check(baby.size() == 1 && baby[0].index == v::kBabyMetadata && baby[0].integer == 1, "baby llama flag");
    Check(v::SharedMetadata(values, "minecraft:creeper", false, true).empty(), "baby index type isolation");
    p = {};
    p.U8(9);
    p.Var(1);
    p.Var(5);
    p.U8(10);
    p.Var(6);
    p.U8(1);
    p.U8(11);
    p.Var(6);
    p.U8(0);
    p.U8(255);
    Reader boatRead{p.bytes};
    Check(v::ReadMetadata(boatRead, values), "boat metadata decode");
    auto boat = v::SharedMetadata(values, "minecraft:boat", false, false);
    Check(boat.size() == 3 && boat[0].index == v::kBoatTypeMetadata && boat[0].integer == 5 &&
              boat[1].index == v::kBoatLeftPaddleMetadata && boat[1].integer == 1 &&
              boat[2].index == v::kBoatRightPaddleMetadata && boat[2].integer == 0,
          "boat variant and paddles");
    Check(v::SharedMetadata(values, "minecraft:item", false, false).empty(), "boat metadata isolation");
    perlin::json::Value status;
    std::string error;
    Check(
        perlin::json::Value::Parse(
            R"({"modinfo":{"type":"FML","modList":[{"modid":"forge","version":"14.23.5.2860"},{"modid":"example","version":"1.0"},{}]}})",
            status, error),
        "forge status fixture");
    auto forge = v::ReadForgeStatus(status);
    Check(forge && forge->mods.size() == 2 && forge->mods[1].first == "example",
          "forge server mod discovery");
    Check(!v::ReadForgeStatus(perlin::json::Value::MakeObject()), "vanilla status not forge");
    auto sign = SignEditPacket(1, 2, 3, "hello", true);
    Reader signRead{sign->bytes};
    signRead.U64();
    Check(signRead.String() == "hello", "plain modern sign");
    v::AttackCooldown cooldown;
    auto sword = MakeStack(276, 1, 0);
    cooldown.speed = 1.6;
    cooldown.Tick(sword);
    Check(cooldown.ticks == 0 && !cooldown.SprintBonus(), "new item resets attack timer");
    for (int i = 0; i < 12; ++i)
        cooldown.Tick(sword);
    Check(cooldown.Strength() == 1.f && cooldown.SprintBonus(), "sword recharge");
    sword.damage = 1;
    cooldown.Tick(sword);
    Check(cooldown.SprintBonus(), "durability does not reset timer");
    auto tagged = sword;
    tagged.encoded.pop_back();
    tagged.encoded.insert(tagged.encoded.end(), {10, 0, 0, 0});
    cooldown.Tick(tagged);
    Check(cooldown.SprintBonus(), "NBT change does not reset attack timer");
    cooldown.Tick(MakeStack(267, 1, 0));
    Check(cooldown.ticks == 0, "new weapon resets cooldown");
    cooldown.Reset();
    Check(!cooldown.SprintBonus(), "attack reset");
    std::cout << "java1122_session_selftest: " << checks << " checks passed\n";
}
