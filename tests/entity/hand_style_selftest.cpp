#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/hand/HandRules.hpp"
#include "client/systems/hand/JavaHandPose.hpp"
#include "client/systems/hand/PoseMath.hpp"

#include <gtest/gtest.h>
#include <cmath>
#include <functional>

using namespace perlin;
using namespace perlin::hand;

namespace {

    ui::HudItem stack(const char* name) {
        ui::HudItem item;
        item.name = name;
        item.count = 1;
        return item;
    }

    ItemKind kindOf(const char* name, int aux = 0) {
        return itemLook(name, aux).kind;
    }

    TickIn holding(const Rules& rules, const char* main, const char* off = "") {
        TickIn in;
        in.rules = &rules;
        in.main = stack(main);
        in.off = stack(off);
        return in;
    }

    ItemUse use(const TickIn& in, int drawnTicks = 0) {
        const ui::HudItem& user = in.useOff ? in.off : in.main;
        return in.rules->use(in, itemLook(user.name, user.aux), drawnTicks);
    }

    bool close(const glm::mat4& a, const glm::mat4& b) {
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                if (!(std::abs(a[column][row] - b[column][row]) < 1e-4f)) {
                    return false;
                }
            }
        }
        return true;
    }

    TEST(HandStyle, ItemLooks) {
        EXPECT_EQ(kindOf("minecraft:bow"), ItemKind::Bow) << "an item is known by its identifier";
        EXPECT_EQ(kindOf("minecraft:filled_map"), ItemKind::Map);
        EXPECT_EQ(kindOf("minecraft:bread"), ItemKind::Food) << "food is known by the food table";
        EXPECT_EQ(kindOf("minecraft:stone"), ItemKind::Plain);
        EXPECT_EQ(kindOf("minecraft:skull", 4), ItemKind::Skull)
            << "the dragon head is not a skull in the hand";
        EXPECT_EQ(kindOf("minecraft:skull", 5), ItemKind::Plain);
        const ItemLook sword = itemLook("foo:big_sword", 0);
        EXPECT_TRUE(sword.tool) << "a sword of a server pack is held like a sword";
        EXPECT_TRUE(sword.sword);
        EXPECT_FALSE(sword.rod);
        EXPECT_TRUE(itemLook("minecraft:iron_pickaxe", 0).tool) << "a pickaxe is a tool and cannot block";
        EXPECT_FALSE(itemLook("minecraft:iron_pickaxe", 0).sword);
        EXPECT_EQ(sword.grip, HeldGrip::Tool);
        EXPECT_EQ(itemLook("minecraft:fishing_rod", 0).grip, HeldGrip::Rod);
        EXPECT_EQ(itemLook("minecraft:arrow", 0).grip, HeldGrip::Arrow);
        EXPECT_EQ(itemLook("minecraft:brush", 0).grip, HeldGrip::Flat);
        EXPECT_TRUE(itemLook("minecraft:red_carpet", 0).low);
        EXPECT_FALSE(itemLook("minecraft:moss_carpet", 0).low) << "only the dyed ones";
        EXPECT_TRUE(itemLook("minecraft:fishing_rod", 0).rod) << "a fishing rod points forwards";
        EXPECT_TRUE(itemLook("minecraft:iron_spear", 0).spear) << "only the game's own spears have a timing";
        EXPECT_FALSE(itemLook("foo:odd_spear", 0).spear);
        EXPECT_EQ(kindOf("foo:odd_spear"), ItemKind::Spear);
        for (const char* name :
             {"minecraft:shield", "minecraft:trident", "minecraft:crossbow", "minecraft:spyglass",
              "minecraft:goat_horn", "minecraft:brush", "minecraft:stone_spear"}) {
            EXPECT_TRUE(itemLook(name, 0).afterJava189()) << "newer items have no Java 1.8.9 pose";
        }
        for (const char* name : {"minecraft:bow", "minecraft:filled_map", "minecraft:zombie_head",
                                 "minecraft:apple", "minecraft:stone"}) {
            EXPECT_FALSE(itemLook(name, 0).afterJava189()) << "older items have a Java 1.8.9 pose";
        }
    }

    TEST(HandStyle, BedrockUse) {
        TickIn in = holding(bedrockRules, "minecraft:bow", "minecraft:shield");
        in.usePressed = true;
        EXPECT_FALSE(use(in).drawing) << "a press that the session did not accept draws nothing";
        in.useTicks = 0;
        EXPECT_TRUE(use(in).drawing) << "an accepted press draws the bow";
        in.usePressed = false;
        EXPECT_FALSE(use(in).drawing) << "a released button lowers the bow";
        EXPECT_FALSE(use(in).shieldRaised) << "the shield rests while standing";
        in.sneaking = true;
        EXPECT_FALSE(use(in).shieldRaised) << "the bow is still in use";
        in.useTicks = -1;
        EXPECT_TRUE(use(in).shieldRaised) << "sneaking raises the shield of either hand";
        in.swinging = true;
        EXPECT_FALSE(use(in).shieldRaised) << "the shield is down while the arm swings";

        for (const char* name : {"minecraft:brush", "minecraft:goat_horn", "minecraft:iron_spear"}) {
            TickIn tool = holding(bedrockRules, name);
            tool.usePressed = true;
            tool.useTicks = 3;
            EXPECT_TRUE(use(tool).drawing) << "Bedrock poses its own tools in use";
        }
        TickIn scope = holding(bedrockRules, "minecraft:spyglass");
        scope.usePressed = true;
        scope.useTicks = 0;
        EXPECT_TRUE(use(scope).scoping) << "a spyglass shows the scope";
        EXPECT_FALSE(use(scope).drawing);

        TickIn crossbow = holding(bedrockRules, "minecraft:crossbow");
        EXPECT_TRUE(use(crossbow, 25).drawing)
            << "a finished draw is held until the server loads the crossbow";
        EXPECT_FALSE(use(crossbow, 5).drawing) << "an interrupted draw is lowered at once";
        EXPECT_FALSE(use(crossbow, 40).drawing) << "a crossbow that is never loaded is lowered";
        crossbow.main.crossbow.projectile = CrossbowState::Projectile::Arrow;
        EXPECT_FALSE(use(crossbow, 25).drawing) << "the loaded crossbow ends the draw";
    }

    TEST(HandStyle, BedrockAnimationsCanSwingDuringLegacyJavaSwordBlock) {
        for (const Rules* rules : {&bedrockRules, &bedrockTwoHandsRules, &javaTwoHandsRules}) {
            TickIn modern = holding(*rules, "minecraft:diamond_sword");
            modern.usePressed = modern.hasAmmo = true;
            EXPECT_FALSE(use(modern).swordRaised);
        }
        TickIn in = holding(java189Rules, "minecraft:diamond_sword");
        in.usePressed = in.hasAmmo = true;
        EXPECT_EQ(chooseStyle(*in.rules, true), Style::JavaOnBedrockArm);
        const auto raised = use(in);
        EXPECT_TRUE(raised.swordRaised);
        EXPECT_FALSE(raised.drawing);
        EXPECT_FALSE(raised.shieldRaised);
        const glm::mat4 base(1);
        const Java189Use blocking{.swordRaised = raised.swordRaised, .swingWhileBlocking = true};
        EXPECT_FALSE(close(java189Item(base, {.swing = 0.4f}, blocking), java189Item(base, {}, blocking)));
        EXPECT_FALSE(
            close(java189Item(base, {.swing = 0.4f}, blocking), java189Item(base, {.swing = 0.4f}, {})));
        in.usePressed = false;
        EXPECT_FALSE(use(in).swordRaised);
    }

    TEST(HandStyle, TwoHandsUse) {
        TickIn in = holding(bedrockTwoHandsRules, "minecraft:stone", "minecraft:shield");
        in.sneaking = true;
        in.useTicks = 0;
        EXPECT_FALSE(use(in).shieldRaised) << "with two hands sneaking does not raise the shield";
        in.useOff = true;
        EXPECT_TRUE(use(in).shieldRaised) << "with two hands the used shield is raised";

        in = holding(javaTwoHandsRules, "minecraft:diamond_sword", "minecraft:shield");
        in.usePressed = in.hasAmmo = true;
        in.useTicks = 0;
        EXPECT_FALSE(use(in).swordRaised) << "a modern Java sword does not block";
        EXPECT_FALSE(use(in).shieldRaised);
        in.useOff = true;
        EXPECT_TRUE(use(in).shieldRaised) << "the off hand raises its shield";
        in = holding(javaTwoHandsRules, "minecraft:brush");
        in.useTicks = 0;
        EXPECT_FALSE(use(in).drawing) << "Java has no pose for a brush in use";
    }

    TEST(HandStyle, Java189Use) {
        TickIn in = holding(java189Rules, "minecraft:diamond_sword");
        in.usePressed = in.hasAmmo = true;
        EXPECT_TRUE(use(in).swordRaised) << "a 1.8.9 sword blocks while the button is held";
        in.main = stack("minecraft:bow");
        EXPECT_TRUE(use(in).drawing) << "a 1.8.9 bow draws while the button is held";
        in.hasAmmo = false;
        EXPECT_FALSE(use(in).drawing) << "a 1.8.9 bow needs an arrow";
    }

    TEST(HandStyle, Swings) {
        const ItemLook spear = itemLook("minecraft:netherite_spear", 0);
        EXPECT_EQ(bedrockRules.swingTicks(spear), 23) << "a Bedrock spear swings at its own speed";
        EXPECT_EQ(bedrockRules.swingTicks({}), 6);
        EXPECT_EQ(java189Rules.swingTicks(spear), 6) << "every Java item swings at one speed";
    }

    TEST(HandStyle, Styles) {
        EXPECT_EQ(chooseStyle(bedrockRules, true), Style::Bedrock)
            << "Bedrock animations draw the Bedrock hand";
        EXPECT_EQ(chooseStyle(bedrockTwoHandsRules, true), Style::Bedrock);
        EXPECT_EQ(chooseStyle(bedrockRules, false), Style::Java189WithNewItems)
            << "Java animations keep a pose for the items that 1.8.9 lacks";
        EXPECT_EQ(chooseStyle(java189Rules, false), Style::Java189) << "each Java version has its own hand";
        EXPECT_EQ(chooseStyle(javaTwoHandsRules, false), Style::JavaTwoHands);
        EXPECT_EQ(chooseStyle(java189Rules, true), Style::JavaOnBedrockArm)
            << "Java items can move on the Bedrock arm";
        EXPECT_EQ(chooseStyle(javaTwoHandsRules, true), Style::JavaOnBedrockArm);
        anim::gFirstPersonStyle = 1;
        EXPECT_EQ(chooseStyle(bedrockRules, true), Style::Java189WithNewItems)
            << "a mod can ask for the Java hand";
        anim::gFirstPersonStyle = 2;
        EXPECT_EQ(chooseStyle(bedrockRules, false), Style::BedrockModdedArm)
            << "a mod can ask for the Bedrock arm";
        EXPECT_EQ(chooseStyle(java189Rules, false), Style::JavaOnModdedArm);
        anim::gFirstPersonStyle = 0;
    }

    TEST(HandStyle, Poses) {
        const glm::mat4 one(1.0f);
        EXPECT_TRUE(close(javaItem(one, {}), T(0.56f, -0.52f, -0.72f))) << "a Java item rests at its place";
        EXPECT_TRUE(close(javaItem(one, {.equip = 1.0f}), T(0.56f, -1.12f, -0.72f)))
            << "a lowered item is off the screen";
        EXPECT_TRUE(close(javaItem(one, {.pointsAhead = true}),
                          T(0.56f, -0.52f, -0.72f) * T(-0.641864f, 0.0f, 0.0f) * Ry(10.0f)))
            << "a loaded crossbow points ahead at rest";
        EXPECT_TRUE(
            close(javaItem(one, {.swing = 0.5f, .pointsAhead = true}), javaItem(one, {.swing = 0.5f})))
            << "a loaded crossbow swings like any item";
        EXPECT_TRUE(close(javaSpearUse(one, {}, "foo:odd_spear", 30.0f),
                          javaSpearUse(one, {}, "minecraft:iron_spear", 30.0f)))
            << "a spear of a server pack moves like the iron one";

        using Pose = std::function<glm::mat4(const Motion&)>;
        const Pose mirrored[]{
            [&](const Motion& m) {
                return javaArm(one, m, false, 1.0f);
            },
            [&](const Motion& m) {
                return javaArm(one, m, true, 0.8f);
            },
            [&](const Motion& m) {
                return javaItem(one, m);
            },
            [&](const Motion& m) {
                return javaEating(one, m, 12.5f);
            },
            [&](const Motion& m) {
                return javaDrawing(one, m, ItemKind::Bow, 9.5f, 20.0f);
            },
            [&](const Motion& m) {
                return javaDrawing(one, m, ItemKind::Trident, 9.5f, 10.0f);
            },
            [&](const Motion& m) {
                return javaDrawing(one, m, ItemKind::Crossbow, 9.5f, 25.0f);
            },
            [&](const Motion& m) {
                return javaSpearUse(one, m, "minecraft:iron_spear", 40.0f);
            },
            [&](const Motion& m) {
                return javaSpearAttack(one, m.right, 0.3f);
            },
        };
        for (const Pose& pose : mirrored) {
            Motion motion{.swing = 0.3f, .equip = 0.2f, .right = true};
            const glm::mat4 right = pose(motion);
            motion.right = false;
            EXPECT_TRUE(close(pose(motion), kMirrorX * right * kMirrorX))
                << "the left hand mirrors the right one";
        }

        Java189Use drawing, eating, blocking;
        drawing.bowTicks = 7.5f;
        eating.eatRemaining = 20.0f;
        blocking.swordRaised = true;
        for (const Java189Use& held : {drawing, eating, blocking}) {
            EXPECT_TRUE(close(java189Item(one, {.swing = 0.4f}, held), java189Item(one, {}, held)))
                << "a 1.8.9 item in use does not swing";
            EXPECT_FALSE(close(java189Item(one, {}, held), java189Item(one, {}, {})))
                << "each use has its own pose";
        }
        EXPECT_FALSE(close(java189Item(one, {.swing = 0.4f}, {}), java189Item(one, {}, {})))
            << "a 1.8.9 item swings";
    }
}
