#include "client/systems/player/component/bedrock/interaction/CrossbowCharged.hpp"
#include "client/systems/player/component/bedrock/interaction/EndUseRequest.hpp"
#include "client/systems/player/component/bedrock/interaction/HeldItem.hpp"
#include "client/systems/player/component/bedrock/interaction/HeldUseEnded.hpp"
#include "client/systems/player/component/bedrock/interaction/PressAnswered.hpp"
#include "client/systems/player/component/bedrock/interaction/RepeatingUse.hpp"
#include "client/systems/player/component/bedrock/interaction/ServerStoppedUse.hpp"
#include "client/systems/player/component/bedrock/interaction/StartUseRequest.hpp"
#include "client/systems/player/component/bedrock/interaction/StartsOnPress.hpp"
#include "client/systems/player/component/bedrock/interaction/UseClock.hpp"
#include "client/systems/player/component/bedrock/interaction/UseInput.hpp"
#include "client/systems/player/component/bedrock/interaction/UseNeedsRelease.hpp"
#include "client/systems/player/component/bedrock/interaction/UseRequest.hpp"
#include "client/systems/player/component/bedrock/interaction/UseTarget.hpp"
#include "client/systems/player/system/bedrock/interaction/ItemUseTick.hpp"

#include <gtest/gtest.h>
#include <cstdio>
#include <entt/entity/handle.hpp>
#include <entt/entity/registry.hpp>
#include <optional>
#include <string>
#include <vector>

using namespace perlin;
using namespace perlin::interaction;

namespace {

    // A player with an item in the hand. Like the session, it answers the requests of each list.
    struct Hands {
        entt::registry actors;
        entt::entity self = actors.create();
        entt::handle player{actors, self};
        uint64_t tick = 100;
        int duration = 32;
        bool oncePerPress = false;
        bool throwable = false, stays = true;
        std::vector<EndUseRequest> ends;
        int airUses = 0, clicks = 0;

        Hands() {
            hold("minecraft:apple");
            player.emplace<StartsOnPress>();
            player.emplace<UseTarget>();
            player.emplace<UseClock>();
        }

        void hold(std::string name, int slot = 0, Hand hand = Hand::Main) {
            player.emplace_or_replace<HeldItem>(std::move(name), slot, hand);
        }
        void run(std::span<const ecs::System> systems) {
            ecs::run(systems, actors);
        }
        void end() {
            if (const auto* request = player.try_get<EndUseRequest>()) {
                ends.push_back(*request);
            }
            run(endUse);
        }
        std::optional<UseRequest> answer() {
            const auto* request = player.try_get<UseRequest>();
            if (!request) {
                return std::nullopt;
            }
            const UseRequest taken = *request;
            player.remove<UseRequest>();
            if (taken.inAir && !player.get<HeldItem>().empty()) {
                ++airUses;
                player.get<UseClock>().delayAirUse();
                if (throwable) {
                    player.emplace_or_replace<RepeatingUse>();
                } else if (stays) {
                    start();
                }
            }
            return taken;
        }
        void start(std::optional<glm::ivec3> brushed = std::nullopt) {
            player.emplace_or_replace<StartUseRequest>(
                UsingItem{player.get<HeldItem>(), tick, duration, oncePerPress, brushed});
            run(startUse);
        }
        // One frame of 50 ms with one tick of movement in it.
        void frame(bool held, bool pressed = false) {
            player.emplace_or_replace<UseInput>(held, pressed);
            auto& clock = player.get<UseClock>();
            clock.tick = tick;
            clock.frame += std::chrono::milliseconds(50);
            run(settleUse);
            end();
            run(bedrockItemUse.beforeMovement);
            if (answer()) {
                player.emplace_or_replace<PressAnswered>();
            }
            end();
            ++tick;
            player.get<UseClock>().sinceUse += 0.05;
            run(settleUse);
            end();
            run(bedrockItemUse.afterAim);
            end();
            run(bedrockItemUse.click);
            if (const auto request = answer(); request && request->click) {
                ++clicks;
            }
            run(bedrockItemUse.release);
            end();
        }
        void holdFor(int frames) {
            for (int i = 0; i < frames; ++i) {
                frame(true);
            }
        }
        bool isUsing() const {
            return player.all_of<UsingItem>();
        }
    };

    TEST(ItemUse, Eating) {
        Hands hands;
        hands.frame(false);
        EXPECT_FALSE(hands.isUsing()) << "an idle button uses nothing";
        EXPECT_EQ(hands.airUses, 0);
        hands.frame(true, true);
        EXPECT_TRUE(hands.isUsing()) << "a press starts the use once, before the movement";
        EXPECT_EQ(hands.airUses, 1);
        EXPECT_EQ(hands.clicks, 0);
        hands.holdFor(31);
        EXPECT_TRUE(hands.isUsing()) << "food is still eaten after 31 ticks";
        EXPECT_EQ(hands.airUses, 1);
        hands.frame(true);
        EXPECT_EQ(hands.ends, std::vector{EndUseRequest::Complete}) << "food is eaten after 32 ticks";
        EXPECT_TRUE(hands.isUsing()) << "the held button starts the next piece";
        EXPECT_EQ(hands.airUses, 2);
        EXPECT_EQ(hands.player.get<UsingItem>().ticks(hands.tick), 0) << "the next piece has its own clock";
        hands.frame(false);
        EXPECT_FALSE(hands.isUsing()) << "letting go releases the use";
        EXPECT_EQ(hands.ends.back(), EndUseRequest::Release);
        hands.frame(false);
        EXPECT_EQ(hands.ends.size(), 2) << "a use is released once";
        EXPECT_FALSE((hands.player.any_of<UseNeedsRelease, RepeatingUse>()))
            << "nothing is remembered after the release";
    }

    TEST(ItemUse, ChangingTheItem) {
        Hands hands;
        hands.frame(true, true);
        hands.hold("minecraft:apple", 1);
        hands.frame(true);
        EXPECT_FALSE(hands.isUsing()) << "another slot cancels the use without a release";
        EXPECT_EQ(hands.ends, std::vector{EndUseRequest::Cancel});
        hands.holdFor(3);
        EXPECT_TRUE(hands.isUsing()) << "the held button uses the item of the new slot";
        EXPECT_EQ(hands.airUses, 2);
        hands.hold("minecraft:bow", 2);
        hands.duration = kUseUntilReleased;
        hands.holdFor(5);
        EXPECT_EQ(hands.player.get<UsingItem>().item.name, "minecraft:bow")
            << "every slot is used, whatever it holds";
        EXPECT_EQ(hands.airUses, 3);
        hands.frame(false);
        hands.hold("minecraft:apple", 1);
        hands.holdFor(8);
        EXPECT_EQ(hands.airUses, 3) << "a use that was let go does not continue in another slot";

        Hands offhand;
        offhand.hold("minecraft:shield", 0, Hand::Off);
        offhand.duration = kUseUntilReleased;
        offhand.frame(true, true);
        offhand.hold("minecraft:shield", 3, Hand::Off);
        offhand.holdFor(100);
        EXPECT_TRUE(offhand.isUsing()) << "the hotbar selection does not lower a shield in the other hand";

        Hands emptied;
        emptied.duration = 1;
        emptied.frame(true, true);
        emptied.hold("", 1);
        emptied.holdFor(10);
        EXPECT_EQ(emptied.airUses, 1) << "an empty slot has nothing to use";
        emptied.hold("minecraft:apple", 2);
        emptied.frame(true);
        EXPECT_EQ(emptied.airUses, 2) << "the held button goes on after an empty slot";
    }

    TEST(ItemUse, ServerStop) {
        Hands hands;
        hands.frame(true, true);
        hands.holdFor(4);
        hands.player.emplace<ServerStoppedUse>();
        hands.frame(true);
        EXPECT_EQ(hands.ends, std::vector{EndUseRequest::ServerStop})
            << "the server ends a use without a release";
        EXPECT_EQ(hands.airUses, 2) << "the held button starts again after a server stop";
        EXPECT_TRUE(hands.isUsing());

        Hands fresh;
        fresh.player.emplace<ServerStoppedUse>();
        fresh.frame(true, true);
        EXPECT_TRUE(fresh.isUsing()) << "a stop received before the press does not end the new use";
        fresh.frame(true);
        EXPECT_TRUE(fresh.isUsing()) << "a stop is only heard once";

        Hands spear;
        spear.duration = kUseUntilReleased;
        spear.oncePerPress = true;
        spear.frame(true, true);
        spear.holdFor(4);
        spear.player.emplace<ServerStoppedUse>();
        spear.holdFor(10);
        EXPECT_FALSE(spear.isUsing()) << "a stopped spear waits for a new press";
        EXPECT_EQ(spear.airUses, 1);
        spear.hold("minecraft:bread", 1);
        spear.frame(true);
        EXPECT_TRUE(spear.isUsing()) << "only the stopped spear waits";
        spear.hold("minecraft:apple");
        spear.frame(false);
        spear.holdFor(4);
        spear.frame(true, true);
        EXPECT_TRUE(spear.isUsing()) << "a new press raises the spear again";
    }

    TEST(ItemUse, Crossbow) {
        Hands hands;
        hands.hold("minecraft:crossbow");
        hands.player.remove<StartsOnPress>();
        hands.duration = 25;
        hands.frame(true, true);
        EXPECT_TRUE(hands.isUsing()) << "a crossbow loads after the click on the aimed block";
        EXPECT_EQ(hands.clicks, 1);
        hands.player.emplace<CrossbowCharged>();
        hands.frame(true);
        EXPECT_TRUE(hands.isUsing()) << "the loaded crossbow does not end the use early";
        hands.holdFor(40);
        EXPECT_FALSE(hands.isUsing()) << "the press that loaded a crossbow does not fire it";
        EXPECT_EQ(hands.airUses, 1);
        hands.hold("minecraft:apple", 1);
        hands.holdFor(8);
        EXPECT_EQ(hands.airUses, 1) << "a loaded crossbow ends what the held button does";
        hands.hold("minecraft:crossbow");
        hands.frame(false);
        hands.frame(true, true);
        EXPECT_EQ(hands.airUses, 2) << "a new press fires it";

        Hands instant;
        instant.player.remove<StartsOnPress>();
        instant.duration = 0;
        instant.frame(true, true);
        instant.frame(true);
        EXPECT_EQ(instant.ends, std::vector{EndUseRequest::Complete})
            << "a use without a duration ends at once";

        Hands endless;
        endless.duration = -5;
        endless.frame(true, true);
        endless.holdFor(200);
        EXPECT_TRUE(endless.isUsing()) << "a negative duration waits for the release";
    }

    TEST(ItemUse, Throwing) {
        Hands hands;
        hands.player.remove<StartsOnPress>();
        hands.throwable = true;
        hands.frame(true, true);
        hands.holdFor(3);
        EXPECT_EQ(hands.airUses, 1) << "a held throw waits 200 ms";
        hands.frame(true);
        EXPECT_EQ(hands.airUses, 2) << "a held button keeps throwing";
        hands.player.get<UseTarget>().use = blockuse::Use::Interact;
        hands.holdFor(8);
        EXPECT_EQ(hands.airUses, 4) << "a held throw goes on in front of a block";
        EXPECT_EQ(hands.clicks, 1) << "and does not click it";
        hands.frame(false);
        EXPECT_FALSE(hands.player.all_of<RepeatingUse>()) << "letting go ends the throwing";
        hands.player.get<UseTarget>().use = blockuse::Use::Nothing;
        hands.holdFor(4);
        EXPECT_EQ(hands.airUses, 4) << "only a press throws again";
    }

    TEST(ItemUse, WheelEndsWhatTheButtonDoes) {
        Hands hands;
        hands.throwable = true;
        hands.frame(true, true);
        hands.player.emplace<HeldUseEnded>();
        hands.hold("minecraft:snowball", 1);
        hands.holdFor(10);
        EXPECT_EQ(hands.airUses, 1) << "the held button does nothing after the wheel turned";
        hands.frame(false);
        hands.frame(true, true);
        EXPECT_EQ(hands.airUses, 2) << "the next press works again";
        hands.holdFor(4);
        EXPECT_EQ(hands.airUses, 3);

        Hands builder;
        builder.player.remove<StartsOnPress>();
        builder.stays = false;
        builder.player.get<UseTarget>() = {.use = blockuse::Use::Place, .buildDue = true};
        builder.frame(true, true);
        builder.player.emplace<HeldUseEnded>();
        builder.holdFor(5);
        EXPECT_EQ(builder.clicks, 1) << "building stops as well";
    }

    TEST(ItemUse, Clicking) {
        Hands hands;
        hands.player.remove<StartsOnPress>();
        hands.player.get<UseTarget>().use = blockuse::Use::Interact;
        hands.frame(true, true);
        hands.holdFor(20);
        EXPECT_EQ(hands.clicks, 1) << "a held button opens a block once";
        EXPECT_EQ(hands.airUses, 0);

        Hands builder;
        builder.player.remove<StartsOnPress>();
        builder.stays = false;
        builder.player.get<UseTarget>() = {.use = blockuse::Use::Place, .buildDue = false};
        builder.frame(true, true);
        builder.holdFor(20);
        EXPECT_EQ(builder.clicks, 1) << "building repeats only when the next block is due";
        builder.player.get<UseTarget>().buildDue = true;
        builder.holdFor(3);
        EXPECT_EQ(builder.clicks, 4) << "a due block is placed in every frame";
        EXPECT_EQ(builder.airUses, 0) << "a placed block is not used in the air as well";

        builder.frame(false);
        builder.player.get<UseTarget>() = {};
        builder.frame(true, true);
        EXPECT_EQ(builder.airUses, 1) << "a block that found no place is used in the air";

        Hands crystals;
        crystals.player.remove<StartsOnPress>();
        crystals.stays = false;
        crystals.player.get<UseTarget>() = {.use = blockuse::Use::Spawn, .buildDue = false};
        crystals.frame(true, true);
        EXPECT_EQ(crystals.airUses, 0) << "nor is a crystal that went onto the block";
        crystals.holdFor(8);
        EXPECT_EQ(crystals.clicks, 1);
        crystals.player.get<UseTarget>().buildDue = true;
        crystals.holdFor(1);
        EXPECT_EQ(crystals.clicks, 2) << "a held button places the next crystal when it is due";
    }

    TEST(ItemUse, Brushing) {
        Hands hands;
        hands.player.remove<StartsOnPress>();
        hands.duration = kUseUntilReleased;
        const glm::ivec3 sand{1, 64, 1};
        hands.player.get<UseTarget>() = {.use = blockuse::Use::Brush, .cell = sand};
        hands.start(sand);
        hands.holdFor(50);
        EXPECT_TRUE(hands.isUsing()) << "the brush works on one block without new clicks";
        EXPECT_EQ(hands.clicks, 0);
        hands.player.get<UseTarget>().cell.x = 2;
        hands.frame(true);
        EXPECT_FALSE(hands.isUsing()) << "another block releases the brush";
        EXPECT_EQ(hands.ends, std::vector{EndUseRequest::Release});
        hands.holdFor(4);
        EXPECT_GT(hands.clicks, 0) << "the held brush clicks the next block";
    }

    TEST(ItemUse, QuickPress) {
        Hands hands;
        hands.player.remove<StartsOnPress>();
        hands.frame(false, true);
        EXPECT_EQ(hands.airUses, 1) << "a press and release within one frame uses the item and lets it go";
        EXPECT_EQ(hands.ends, std::vector{EndUseRequest::Release});
        EXPECT_FALSE(hands.isUsing());
    }

    TEST(ItemUse, AnsweredPress) {
        Hands hands;
        hands.throwable = true;
        hands.frame(true, true);
        EXPECT_EQ(hands.airUses, 1) << "a press that already used the item clicks nothing";
        EXPECT_EQ(hands.clicks, 0);
        EXPECT_FALSE(hands.player.all_of<PressAnswered>()) << "the answer belongs to one frame";
    }
}
