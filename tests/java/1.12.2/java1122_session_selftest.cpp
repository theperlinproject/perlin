#include "network/java/1.12.2/Java1122Extras.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "network/java/JavaActorFields.hpp"
#include "network/java/JavaCreative.hpp"
#include "network/java/1.12.2/Java1122Sounds.hpp"
#include "network/java/JavaAttackCooldown.hpp"
#include "network/java/JavaForgeStatus.hpp"
#include <gtest/gtest.h>
#include <cstdlib>
using namespace perlin::java;
namespace v = perlin::java::v1122;

TEST(JavaSession1122, DispatchesEveryPacket) {
    std::set<uint32_t> handlers;
    for (uint32_t i = 0; i < 80; ++i)
        EXPECT_TRUE(handlers.insert(v::SessionHandler(i)).second) << "distinct packet dispatch";
    EXPECT_EQ(v::SessionHandler(0x20), 0x120) << "modern routes";
    EXPECT_EQ(v::SessionHandler(0x2f), 8);
    EXPECT_EQ(v::SessionHandler(0x43), 0x143);
}

TEST(JavaSession1122, RelativeCoordinates) {
    Writer p;
    p.U16(0x8000);
    p.U16(0x7fff);
    p.U16(1);
    Reader delta{p.bytes};
    EXPECT_EQ(v::RelativeCoordinate(delta), -8) << "relative scale";
    EXPECT_EQ(v::RelativeCoordinate(delta), 32767. / 4096);
    EXPECT_EQ(v::RelativeCoordinate(delta), 1. / 4096);
}

TEST(JavaSession1122, ReadsMetadata) {
    Writer p;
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
    EXPECT_TRUE(v::ReadMetadata(metadata, values)) << "modern metadata";
    EXPECT_TRUE(v::Complete(metadata));
    EXPECT_EQ(values.size(), 3);
    using Kind = ActorFieldKind;
    const auto fields = [&](const MetadataTarget& target) {
        return ActorFields(values, kMetadata1122, target);
    };
    auto shared = fields({"minecraft:player", true, true});
    ASSERT_EQ(shared.size(), 3) << "semantic conversion";
    EXPECT_EQ(shared[0].integer, Sprinting);
    EXPECT_FALSE(shared[0].sent & UsingItem);
    EXPECT_EQ(shared[1].kind, Kind::Health);
    EXPECT_EQ(shared[1].real, 19.5f);
    EXPECT_EQ(shared[2].kind, Kind::SkinParts);
    for (size_t n = 0; n < p.bytes.size(); ++n) {
        Reader truncated{std::span(p.bytes).first(n)};
        EXPECT_FALSE(v::ReadMetadata(truncated, values));
    }
}

TEST(JavaSession1122, EncodesInteractions) {
    Writer p;
    p.Var(23);
    p.Var(0);
    auto use = v::EncodeShared(2, p.bytes);
    ASSERT_TRUE(use) << "main hand interact";
    EXPECT_EQ(use->id, v::Serverbound::UseEntity);
    EXPECT_EQ(use->body.bytes, Bytes({23, 0, 0}));
    p = {};
    p.Var(23);
    p.Var(1);
    auto attack = v::EncodeShared(2, p.bytes);
    ASSERT_TRUE(attack) << "attack has no hand";
    EXPECT_EQ(attack->body.bytes, Bytes({23, 1}));
    auto swing = v::EncodeShared(10, {});
    ASSERT_TRUE(swing) << "main hand swing";
    EXPECT_EQ(swing->id, v::Serverbound::Animation);
    EXPECT_EQ(swing->body.bytes, Bytes({0}));
}

TEST(JavaSession1122, ShieldIsInTheCreativeTabs) {
    const auto combat = BuildCreativeTab(8, 442);
    const auto search = BuildCreativeTab(5, 442);
    ASSERT_EQ(combat.size(), BuildCreativeTab(8, -1).size() + 1)
        << "shield is in combat and search only for versions with offhand support";
    EXPECT_EQ(combat.back().id, 442);
    ASSERT_EQ(search.size(), BuildCreativeTab(5, -1).size() + 1);
    EXPECT_EQ(search.back().id, 442);
    EXPECT_EQ(StackLimit(combat.back().id), 1) << "shield does not stack or populate the player tab";
    EXPECT_TRUE(BuildCreativeTab(11, 442).empty());
}

TEST(JavaSession1122, ShieldsGoToTheOffhand) {
    const auto combat = BuildCreativeTab(8, 442);

    const Bytes granted{0, 0, 36, 1, 186, 1, 0, 0, 0};
    Reader grant{granted};
    const int window = grant.U8();
    const int slot = grant.U16();
    Slot shield;
    Inventory equipped;
    equipped.hasOffhand = true;
    EXPECT_EQ(v::SessionHandler(0x16), 0x2f) << "Set Slot grants the same shield as creative selection";
    EXPECT_TRUE(ReadSlot(grant, shield));
    EXPECT_FALSE(grant.Remaining());
    EXPECT_EQ(shield, combat.back());
    EXPECT_TRUE(equipped.Set(window, slot, shield));
    EXPECT_EQ(v::ItemName(equipped.player[36].id, 0), "minecraft:shield");
    equipped.Transfer(36);
    EXPECT_EQ(equipped.player[45], shield) << "granted shield equips in offhand";
    EXPECT_TRUE(Empty(equipped.player[36]));
    equipped.Open(2, {WindowKind::Chest, 27});
    EXPECT_TRUE(equipped.Set(0, 10, shield))
        << "player inventory grant stays in the player inventory while a chest is open";
    EXPECT_EQ(equipped.player[10], shield);
    EXPECT_TRUE(Empty(equipped.container[10]));

    Writer selected;
    selected.U16(45);
    WriteSlot(selected, shield);
    auto creative = v::EncodeShared(0x10, selected.bytes);
    ASSERT_TRUE(creative) << "creative offhand uses slot 45 and the original shield id";
    EXPECT_EQ(creative->id, v::Serverbound::CreativeSlot);
    EXPECT_EQ(creative->body.bytes, Bytes({0, 45, 1, 186, 1, 0, 0, 0}));
}

TEST(JavaSession1122, OffhandSlotDependsOnTheVersion) {
    Inventory old, modern;
    modern.hasOffhand = true;
    EXPECT_EQ(old.Size(), 45) << "player size versioned";
    EXPECT_EQ(old.At(45), nullptr);
    EXPECT_EQ(modern.Size(), 46);
    EXPECT_NE(modern.At(45), nullptr);
    EXPECT_TRUE(modern.Set(-2, 40, MakeStack(442, 1, 0))) << "direct offhand slot";
    EXPECT_EQ(modern.player[45].id, 442);
    EXPECT_FALSE(old.Set(-2, 40, MakeStack(442, 1, 0))) << "legacy rejects offhand";
    modern.player[45] = {};
    modern.player[9] = MakeStack(442, 1, 0);
    modern.Transfer(9);
    EXPECT_EQ(modern.player[45].id, 442) << "shift shield to offhand";
    EXPECT_TRUE(Empty(modern.player[9]));
    EXPECT_EQ(DescribeWindow("minecraft:brewing_stand", 0)->slots, 4) << "brewing slots versioned";
    EXPECT_EQ(DescribeWindow("minecraft:brewing_stand", 0, true)->slots, 5);
}

TEST(JavaSession1122, BrewingStand) {
    Inventory brewing;
    brewing.hasOffhand = true;
    brewing.Open(1, *DescribeWindow("minecraft:brewing_stand", 5, true));
    EXPECT_EQ(brewing.Size(), 41) << "brewing boundaries exclude offhand";
    EXPECT_EQ(brewing.PlayerWire(9), 5);
    EXPECT_EQ(brewing.PlayerWire(36), 32);
    EXPECT_EQ(brewing.PlayerWire(45), -1);
    EXPECT_TRUE(brewing.Valid(4, MakeStack(377, 1, 0))) << "brewing fuel and ingredients";
    EXPECT_FALSE(brewing.Valid(4, MakeStack(331, 1, 0)));
    EXPECT_TRUE(brewing.Valid(3, MakeStack(437, 1, 0)));
    EXPECT_FALSE(brewing.Valid(3, MakeStack(410, 1, 0)));
    brewing.player[9] = MakeStack(377, 12, 0);
    brewing.Transfer(5);
    EXPECT_EQ(brewing.container[4].count, 12) << "fuel shift click";
    EXPECT_TRUE(Empty(brewing.player[9]));
    brewing.player[9] = MakeStack(438, 1, 0);
    brewing.Transfer(5);
    EXPECT_EQ(brewing.container[0].id, 438) << "splash potion shift click";
    EXPECT_TRUE(Empty(brewing.player[9]));
    brewing.player[36] = MakeStack(441, 1, 0);
    brewing.Click(0, 0, 2);
    EXPECT_EQ(brewing.container[0].id, 441) << "number swap potions";
    EXPECT_EQ(brewing.player[36].id, 438);
    brewing.player[36] = MakeStack(374, 16, 0);
    brewing.Click(1, 0, 2);
    EXPECT_EQ(brewing.container[1].count, 1) << "number swap respects slot limit";
    EXPECT_EQ(brewing.player[36].count, 15);
    brewing.player[36] = MakeStack(331, 4, 0);
    brewing.Click(4, 0, 2);
    EXPECT_EQ(brewing.container[4].id, 377) << "reject invalid number swap";
    EXPECT_EQ(brewing.player[36].id, 331);
    for (int i = 219; i <= 234; ++i)
        EXPECT_EQ(StackLimit(i), 1) << "shulker boxes nonstackable";
}

TEST(JavaSession1122, RocketMetadata) {
    Writer p;
    std::vector<v::MetadataValue> values;
    using Kind = ActorFieldKind;
    const auto fields = [&](const MetadataTarget& target) {
        return ActorFields(values, kMetadata1122, target);
    };
    auto shared = fields({"minecraft:player", true, true});
    p = {};
    p.U8(7);
    p.Var(1);
    p.Var(42);
    p.U8(255);
    Reader rocket{p.bytes};
    EXPECT_TRUE(v::ReadMetadata(rocket, values)) << "rocket metadata decode";
    shared = fields({"minecraft:fireworks_rocket"});
    ASSERT_EQ(shared.size(), 1);
    EXPECT_EQ(shared[0].kind, Kind::RocketTarget);
    EXPECT_EQ(shared[0].integer, 42);
    EXPECT_TRUE(fields({"minecraft:item"}).empty()) << "rocket metadata isolated by entity type";
}

TEST(JavaSession1122, SwapsHandsAndMapsSounds) {
    Writer p;
    p.U8(6);
    p.Position(0, 0, 0);
    p.U8(0);
    auto swap = v::EncodeShared(7, p.bytes);
    ASSERT_TRUE(swap) << "offhand swap action wire";
    EXPECT_EQ(swap->id, v::Serverbound::Dig);
    EXPECT_EQ(swap->body.bytes, p.bytes);
    EXPECT_EQ(v::BlockName(251 * 16 + 14), "minecraft:red_concrete") << "modern registry";
    EXPECT_EQ(v::ItemName(442, 0), "minecraft:shield");
    ASSERT_EQ(v::Sounds.size(), 549) << "sound registry";
    EXPECT_EQ(v::Sounds.back(), "weather.rain.above");
}

TEST(JavaSession1122, BossBars) {
    Writer p;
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
    EXPECT_TRUE(v::ReadBossUpdate(boss, b)) << "boss add";
    EXPECT_EQ(b.health, .5f);
    EXPECT_EQ(b.overlay, 4);
    EXPECT_EQ(b.uuid[15], 15);
    for (size_t n = 0; n < p.bytes.size(); ++n) {
        Reader r{std::span(p.bytes).first(n)};
        EXPECT_FALSE(v::ReadBossUpdate(r, b)) << "truncated boss";
    }
}

TEST(JavaSession1122, Passengers) {
    Writer p;
    p.Var(1);
    p.Var(2);
    p.Var(3);
    p.Var(4);
    Reader passengers{p.bytes};
    v::PassengerUpdate passenger;
    EXPECT_TRUE(v::ReadPassengers(passengers, passenger));
    EXPECT_EQ(passenger.riders, std::vector<uint32_t>({3, 4}));
    p.bytes.back() = 3;
    Reader duplicate{p.bytes};
    EXPECT_FALSE(v::ReadPassengers(duplicate, passenger)) << "duplicate rider";
}

TEST(JavaSession1122, Recipes) {
    Writer p;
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
    EXPECT_TRUE(v::ReadRecipes(recipes, recipe)) << "recipe init";
    EXPECT_TRUE(recipe.open);
    EXPECT_EQ(recipe.recipes.size(), 2);
    EXPECT_EQ(recipe.highlighted[0], 8);
}

TEST(JavaSession1122, Advancements) {
    Writer p;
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
    EXPECT_TRUE(v::ReadAdvancements(advancements, a)) << "advancement update";
    EXPECT_TRUE(a.reset);
    EXPECT_EQ(a.added[0], "minecraft:test");
    for (size_t n = 0; n < p.bytes.size(); ++n) {
        Reader r{std::span(p.bytes).first(n)};
        EXPECT_FALSE(v::ReadAdvancements(r, a)) << "truncated advancement";
    }
    v::AdvancementState advancementsState;
    advancementsState.Apply(a);
    EXPECT_TRUE(advancementsState.Completed("minecraft:test")) << "earned advancement";
    v::AdvancementUpdate tree;
    v::AdvancementDefinition child;
    child.id = "minecraft:child";
    child.parent = "minecraft:test";
    child.requirements = {{"a", "b"}, {"c"}};
    tree.definitions.push_back(child);
    tree.progress[child.id] = {{"a", 1}, {"b", std::nullopt}, {"c", 2}};
    advancementsState.Apply(tree);
    EXPECT_TRUE(advancementsState.Completed(child.id)) << "AND of OR advancement groups";
    tree.definitions.clear();
    tree.progress[child.id]["c"] = std::nullopt;
    advancementsState.Apply(tree);
    EXPECT_FALSE(advancementsState.Completed(child.id)) << "missing requirement";
    tree = {};
    tree.removed.push_back("minecraft:test");
    advancementsState.Apply(tree);
    EXPECT_TRUE(advancementsState.definitions.empty()) << "recursive advancement removal";
    EXPECT_TRUE(advancementsState.progress.empty());
}

TEST(JavaSession1122, BabyMetadata) {
    Writer p;
    std::vector<v::MetadataValue> values;
    using Kind = ActorFieldKind;
    const auto fields = [&](const MetadataTarget& target) {
        return ActorFields(values, kMetadata1122, target);
    };
    p = {};
    p.U8(12);
    p.Var(6);
    p.U8(1);
    p.U8(255);
    Reader babyRead{p.bytes};
    EXPECT_TRUE(v::ReadMetadata(babyRead, values)) << "read baby flag";
    auto baby = fields({"minecraft:llama", false, true});
    ASSERT_EQ(baby.size(), 1) << "baby llama flag";
    EXPECT_EQ(baby[0].kind, Kind::Baby);
    EXPECT_EQ(baby[0].integer, 1);
    EXPECT_TRUE(fields({"minecraft:creeper", false, true}).empty()) << "baby index type isolation";
}

TEST(JavaSession1122, BoatMetadata) {
    Writer p;
    std::vector<v::MetadataValue> values;
    using Kind = ActorFieldKind;
    const auto fields = [&](const MetadataTarget& target) {
        return ActorFields(values, kMetadata1122, target);
    };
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
    EXPECT_TRUE(v::ReadMetadata(boatRead, values)) << "boat metadata decode";
    auto boat = fields({"minecraft:boat"});
    ASSERT_EQ(boat.size(), 3) << "boat variant and paddles";
    EXPECT_EQ(boat[0].kind, Kind::BoatType);
    EXPECT_EQ(boat[0].integer, 5);
    EXPECT_EQ(boat[1].kind, Kind::LeftPaddle);
    EXPECT_EQ(boat[1].integer, 1);
    EXPECT_EQ(boat[2].kind, Kind::RightPaddle);
    EXPECT_EQ(boat[2].integer, 0);
    EXPECT_TRUE(fields({"minecraft:item"}).empty()) << "boat metadata isolation";
}

TEST(JavaSession1122, ForgeStatus) {
    perlin::json::Value status;
    std::string error;
    EXPECT_TRUE(perlin::json::Value::Parse(
        R"({"modinfo":{"type":"FML","modList":[{"modid":"forge","version":"14.23.5.2860"},{"modid":"example","version":"1.0"},{}]}})",
        status, error))
        << "forge status fixture";
    auto forge = v::ReadForgeStatus(status);
    ASSERT_TRUE(forge) << "forge server mod discovery";
    ASSERT_EQ(forge->mods.size(), 2);
    EXPECT_EQ(forge->mods[1].first, "example");
    EXPECT_FALSE(v::ReadForgeStatus(perlin::json::Value::MakeObject())) << "vanilla status not forge";
}

TEST(JavaSession1122, PlainSignText) {
    auto sign = SignEditPacket(1, 2, 3, "hello", true);
    Reader signRead{sign->bytes};
    signRead.U64();
    EXPECT_EQ(signRead.String(), "hello") << "plain modern sign";
}

TEST(JavaSession1122, AttackCooldown) {
    AttackCooldown cooldown;
    auto sword = MakeStack(276, 1, 0);
    cooldown.speed = 1.6;
    cooldown.Tick(sword);
    EXPECT_EQ(cooldown.ticks, 0) << "new item resets attack timer";
    EXPECT_LE(cooldown.Strength(.5f), .9f);
    for (int i = 0; i < 12; ++i)
        cooldown.Tick(sword);
    EXPECT_EQ(cooldown.Strength(.5f), 1.f) << "sword recharge";
    EXPECT_GT(cooldown.Strength(.5f), .9f);
    sword.damage = 1;
    cooldown.Tick(sword);
    EXPECT_GT(cooldown.Strength(.5f), .9f) << "durability does not reset timer";
    auto tagged = sword;
    tagged.encoded.pop_back();
    tagged.encoded.insert(tagged.encoded.end(), {10, 0, 0, 0});
    cooldown.Tick(tagged);
    EXPECT_GT(cooldown.Strength(.5f), .9f) << "NBT change does not reset attack timer";
    cooldown.Tick(MakeStack(267, 1, 0));
    EXPECT_EQ(cooldown.ticks, 0) << "new weapon resets cooldown";
    cooldown.ticks = 0;
    EXPECT_LE(cooldown.Strength(.5f), .9f) << "attack reset";
}

TEST(Java1122Directions, AllFacesAndHorizontalVariants) {
    const char* names[] = {"down", "up", "north", "south", "west", "east"};
    const int rods[] = {0, 1, 3, 2, 5, 4};
    for (int face = 0; face < 6; ++face) {
        EXPECT_EQ(v::BlockProperties(198 * 16 + face),
                  (Properties{{"facing_direction", std::to_string(rods[face])}}));
        EXPECT_EQ(v::BlockProperties(218 * 16 + 8 + face),
                  (Properties{{"facing_direction", names[face]}, {"powered_bit", "1"}}));
    }
    const int sides[] = {3, 4, 2, 5};
    for (int id = 235; id <= 250; ++id)
        for (int dir = 0; dir < 4; ++dir)
            EXPECT_EQ(v::BlockProperties(id * 16 + dir),
                      (Properties{{"facing_direction", std::to_string(sides[dir])}}));
}
