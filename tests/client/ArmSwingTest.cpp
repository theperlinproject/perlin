#include "InteractionFixture.hpp"
#include "MovementProtocolFixtures.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/systems/player/BlockDestroy.hpp"
#include "network/Stream.hpp"
#include "network/Transport.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <bitset>
#include <chrono>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace perlin {
    namespace {
        // The packets of an attack button that is held over whole frames, in the order of the game's frame:
        // the ticks run first, then the press of the frame is answered.
        class ArmSwing : public testing::Test {
        protected:
            using Packets = std::vector<std::string>;

            test::InteractionRig rig;
            bedrock::GameSession session;
            ui::HudItem& held = rig.player.Equipped().hotbar[0];
            FrameContext frame;
            // One list of packets for every tick, each ends with the movement packet.
            std::vector<Packets> ticks{1};
            struct Dig {
                size_t tick;
                proto::Action action;
                int x, face;
                bool operator==(const Dig&) const = default;
            };
            std::vector<Dig> digs;

            void SetUp() override {
                session.BeginReplayMode("arm", 7, kBedrockProtocol);
                MovementProtocolTestAccess::Initialize(session);
                session.NetLevel().EnsureChunk(0, 0);
                for (int x = 0; x < 16; ++x) {
                    place(x, "minecraft:obsidian");
                }
                physics::State ground;
                ground.onGround = true;
                MovementProtocolTestAccess::Place(rig.player, ground);
                rig.input.SetCaptured(true);
                frame.live = &session;
                frame.frameStart = std::chrono::steady_clock::time_point(std::chrono::hours(1));
                session.Observers().SetSentTap([this](uint32_t id, const std::vector<uint8_t>& body) {
                    net::ReadStream in(body.data(), body.size());
                    if (proto::AnimatePacket swing; id == swing.kId && proto::Read(in, swing)) {
                        EXPECT_EQ(swing.hand, 0);
                        ticks.back().push_back(swing.swingSource.value_or("none"));
                    } else if (id == proto::InventoryTransactionPacket::kId) {
                        ticks.back().push_back("hit");
                    } else if (id == proto::PlayerAuthInputPacket::kId) {
                        proto::PlayerAuthInputPacket input;
                        EXPECT_TRUE(proto::Read(in, input));
                        if (input.blockAction) {
                            for (const auto& entry : *input.blockAction) {
                                digs.push_back({ticks.size(), entry.action, entry.position.x, entry.face});
                            }
                        }
                        ticks.emplace_back();
                    }
                });
            }

            void TearDown() override {
                session.Observers().SetSentTap({});
            }

            void place(int x, const char* block) {
                session.NetLevel().SetBlock(x, 64, 2, test::G().blockRegistry.Intern(block));
            }

            void aim(AimHit::Kind kind, int x = 2) {
                auto& hit = rig.interactionPlayer.aimHit;
                hit = {};
                hit.kind = kind;
                hit.bx = x;
                hit.by = 64;
                hit.bz = 2;
                hit.entity = kind == AimHit::Kind::Entity ? 9 : 0;
            }

            void effect(int id, int amplifier) {
                proto::MobEffectPacket packet;
                packet.runtimeEntityId = 7;
                packet.eventId = proto::MobEffectPacketEventId::Add;
                packet.effectId = id;
                packet.amplifier = amplifier;
                packet.duration = 10000;
                const net::context::ScopedSettings context({session.Connection().Protocol(), -1});
                session.InjectIncoming(packet.kId, net::Encode(packet));
            }

            void draw(bool attack, double seconds = 0.05) {
                std::bitset<kActionCount> buttons;
                buttons.set(static_cast<size_t>(Action::Attack), attack);
                rig.inputManager.SetControlActions(buttons, std::numeric_limits<uint64_t>::max());
                rig.inputManager.Poll();
                frame.frameStart += std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::duration<double>(seconds));
                for (elapsed += seconds; elapsed >= 0.05 - 1e-9; elapsed -= 0.05) {
                    rig.interactionPlayer.TickHeldAttack(session);
                    session.Actions().SendMove({});
                }
                interaction::InteractionTestAccess::BreakTick(rig.interactionPlayer, frame, held, seconds);
            }

            // Starts in the middle of the game, with the buttons read once.
            void begin() {
                interaction::InteractionTestAccess::BreakTick(rig.interactionPlayer, frame, held, 0);
                ticks.assign(1, {});
                digs.clear();
            }

            std::vector<size_t> swings() const {
                std::vector<size_t> out;
                for (size_t tick = 0; tick < ticks.size(); ++tick) {
                    out.insert(out.end(), std::ranges::count(ticks[tick], "mine"), tick);
                }
                return out;
            }

        private:
            double elapsed = 0;
        };
    }

    TEST_F(ArmSwing, MiningSwingsAgainFromTheMiddleOfASwing) {
        struct Case {
            int effect, amplifier;
            size_t every;
        };
        // Six ticks, shorter with haste and conduit power, longer with mining fatigue.
        for (const auto& [id, amplifier, every] :
             {Case{0, 0, 4}, {3, 0, 3}, {3, 1, 3}, {26, 1, 3}, {3, 3, 2}, {4, 0, 5}, {4, 2, 7}}) {
            for (const double seconds : {0.05, 1.0 / 240, 0.13}) {
                SCOPED_TRACE(testing::Message() << "effect " << id << " " << amplifier << ", " << seconds);
                MovementProtocolTestAccess::Initialize(session);
                if (id) {
                    effect(id, amplifier);
                }
                begin();
                aim(AimHit::Kind::Block);
                for (double t = 0; t < 2.5; t += seconds) {
                    draw(true, seconds);
                }
                const auto sent = swings();
                ASSERT_GT(sent.size(), 5);
                // The press swings the arm, and so does the next tick, which finds the button held.
                EXPECT_LE(sent[1] - sent[0], 1);
                for (size_t i = 2; i < sent.size(); ++i) {
                    EXPECT_EQ(sent[i] - sent[i - 1], every) << i;
                }
                for (int i = 0; i < 20; ++i) {
                    draw(false);
                }
                session.Player().ResetEffects();
            }
        }
    }

    TEST_F(ArmSwing, TheSwingComesBeforeTheMovementOfItsTick) {
        begin();
        aim(AimHit::Kind::Block);
        for (int i = 0; i < 11; ++i) {
            draw(true);
        }
        ASSERT_EQ(ticks.size(), 12);
        // The first frame has a tick before it answers the press.
        const std::vector<Packets> expected{{}, {"mine", "mine"}, {}, {}, {}, {"mine"}, {}, {},
                                            {}, {"mine"},         {}, {}};
        EXPECT_EQ(ticks, expected);
        for (int i = 0; i < 8; ++i) {
            draw(false);
        }
        for (size_t tick = 12; tick < ticks.size(); ++tick) {
            EXPECT_TRUE(ticks[tick].empty()) << "a released button does not swing";
        }
    }

    TEST_F(ArmSwing, TheRhythmGoesOnOverTheNextBlock) {
        place(2, "minecraft:dirt");
        begin();
        aim(AimHit::Kind::Block);
        bool loaded = false;
        for (int i = 0; i < 40; ++i) {
            draw(true);
            if (session.NetLevel().GetBlock(2, 64, 2, loaded) == 0) {
                aim(AimHit::Kind::Block, 3);
            }
        }
        EXPECT_EQ(rig.interactionPlayer.aimHit.bx, 3) << "the first block broke";
        const auto sent = swings();
        for (size_t i = 2; i < sent.size(); ++i) {
            EXPECT_LE(sent[i] - sent[i - 1], 4);
        }
        EXPECT_GE(sent.size(), 11);
    }

    // Servers show clicks per second. A held button must not look like twenty of them.
    TEST_F(ArmSwing, AHeldButtonReportsABlockOnlyAtItsStartAndEnd) {
        for (const double seconds : {0.05, 1.0 / 240, 0.13}) {
            SCOPED_TRACE(seconds);
            place(2, "minecraft:dirt");
            begin();
            aim(AimHit::Kind::Block);
            bool loaded = false;
            const auto broken = [&] {
                return session.NetLevel().GetBlock(2, 64, 2, loaded) == 0;
            };
            for (double t = 0; t < 3 && !broken(); t += seconds) {
                draw(true, seconds);
            }
            ASSERT_TRUE(broken());
            draw(false);
            draw(false);
            draw(false);
            ASSERT_EQ(digs.size(), 4);
            EXPECT_EQ(digs[0].action, proto::Action::StartBreak);
            EXPECT_EQ(digs[1].action, proto::Action::ContinueBreak);
            EXPECT_EQ(digs[2].action, proto::Action::PredictBreak);
            EXPECT_EQ(digs[1].tick, digs[2].tick);
            const size_t took = digs[2].tick - digs[0].tick;
            EXPECT_GE(took, 15) << "a server that counts the ticks accepts the break";
            EXPECT_LE(took, 18);
            // Without this a server goes on, and breaks the block that is placed there next.
            EXPECT_EQ(digs[3].action, proto::Action::AbortBreak);
            EXPECT_EQ(digs[3].x, 2);
            EXPECT_EQ(digs[3].face, 0) << "nothing is left of the progress";
        }
    }

    TEST_F(ArmSwing, AHeldButtonMovesOnWithOneReport) {
        place(2, "minecraft:dirt");
        place(3, "minecraft:dirt");
        begin();
        aim(AimHit::Kind::Block);
        for (int i = 0; i < 4; ++i) {
            draw(true);
        }
        aim(AimHit::Kind::Block, 3);
        for (int i = 0; i < 4; ++i) {
            draw(true);
        }
        draw(false);
        draw(false);
        ASSERT_EQ(digs.size(), 3);
        EXPECT_EQ(digs[0].action, proto::Action::StartBreak);
        EXPECT_EQ(digs[1].action, proto::Action::ContinueBreak);
        EXPECT_EQ(digs[1].x, 3);
        EXPECT_EQ(digs[2].action, proto::Action::AbortBreak);
        EXPECT_EQ(digs[2].x, 3);
        EXPECT_NEAR(digs[2].face, 20, 1) << "an abort tells how far the block was, in percent";
    }

    TEST_F(ArmSwing, AFastTurnDoesNotDelayTheAbort) {
        for (int x = 1; x <= 8; ++x) {
            place(x, "minecraft:dirt");
        }
        begin();
        for (int x = 1; x <= 8; ++x) {
            aim(AimHit::Kind::Block, x);
            draw(true, 0.005);
        }
        draw(false, 0.005);
        draw(false);
        ASSERT_EQ(digs.size(), 9);
        EXPECT_EQ(digs.front().action, proto::Action::StartBreak);
        EXPECT_EQ(digs.back().action, proto::Action::AbortBreak);
        EXPECT_EQ(digs.back().x, 8);
        EXPECT_EQ(digs.back().tick, digs.front().tick) << "the next movement packet takes them all";
    }

    TEST(MiningSpeed, FollowsTheGame) {
        const destroy::BlockInfo stone{.known = true, .hardness = 1.5f};
        const auto speed = [&](const destroy::Conditions& conditions) {
            return destroy::ProgressPerTick(stone, conditions) / destroy::ProgressPerTick(stone, {});
        };
        EXPECT_FLOAT_EQ(speed({.haste = 2}), 1.4f);
        EXPECT_FLOAT_EQ(speed({.miningFatigue = 2}), 0.09f);
        EXPECT_FLOAT_EQ(speed({.steady = false}), 0.2f);
        EXPECT_FLOAT_EQ(speed({.steady = false, .inWater = true}), 0.04f);
    }

    TEST_F(ArmSwing, AHitBeforeMiningAddsNoReports) {
        session.Entities().AddEntity(9, 90, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        begin();
        aim(AimHit::Kind::Entity);
        draw(true);
        aim(AimHit::Kind::Block);
        for (int i = 0; i < 40; ++i) {
            draw(true);
        }
        ASSERT_EQ(digs.size(), 1);
        EXPECT_EQ(digs[0].action, proto::Action::StartBreak);
        draw(false);
        draw(false);
        ASSERT_EQ(digs.size(), 2);
        EXPECT_EQ(digs[1].action, proto::Action::AbortBreak);
    }

    TEST_F(ArmSwing, AMissSwingsOnce) {
        begin();
        aim(AimHit::Kind::None);
        for (int i = 0; i < 20; ++i) {
            draw(true);
        }
        EXPECT_TRUE(swings().empty());
        size_t sent = 0;
        for (const auto& tick : ticks) {
            sent += tick.size();
        }
        EXPECT_EQ(sent, 1);
        EXPECT_EQ(ticks[1], Packets{"attack"});
    }

    TEST_F(ArmSwing, AHitSwingsBeforeAndAfter) {
        session.Entities().AddEntity(9, 90, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
        begin();
        aim(AimHit::Kind::Entity);
        const Packets both{"attack", "hit", "attack"}, only{"hit"};
        draw(true);
        EXPECT_EQ(ticks.back(), both);
        draw(false);
        draw(true);
        EXPECT_EQ(ticks.back(), only) << "a quick click hits, but the arm is still in its first half";
        for (int i = 0; i < 6; ++i) {
            draw(false);
        }
        draw(true);
        EXPECT_EQ(ticks.back(), both);
    }

    TEST_F(ArmSwing, CreativeSwingsAtEveryBreak) {
        test::ReceiveGameMode(session, ui::GameMode::Creative);
        begin();
        aim(AimHit::Kind::Block);
        draw(true);
        const Packets twice{"mine", "mine"};
        EXPECT_EQ(ticks.back(), twice) << "the press and the break of the same moment";
        aim(AimHit::Kind::Block, 3);
        for (int i = 0; i < 12; ++i) {
            draw(true);
            bool loaded = false;
            if (session.NetLevel().GetBlock(3, 64, 2, loaded) == 0) {
                aim(AimHit::Kind::Block, 4);
            }
        }
        const auto sent = swings();
        ASSERT_GT(sent.size(), 4);
        for (size_t i = 1; i < sent.size(); ++i) {
            EXPECT_LE(sent[i] - sent[i - 1], 4);
        }
    }

    TEST_F(ArmSwing, ABlockThatMayNotBeMinedSwingsOnce) {
        test::ReceiveGameMode(session, ui::GameMode::Creative);
        held.name = "minecraft:diamond_sword";
        held.count = 1;
        begin();
        aim(AimHit::Kind::Block);
        for (int i = 0; i < 12; ++i) {
            draw(true);
        }
        EXPECT_TRUE(swings().empty());
        EXPECT_EQ(ticks[1], Packets{"attack"});
        for (size_t tick = 2; tick < ticks.size(); ++tick) {
            EXPECT_TRUE(ticks[tick].empty()) << tick;
        }
    }

    TEST_F(ArmSwing, TheServerSwingsTheOwnArm) {
        begin();
        const auto inject = [&](const auto& packet) {
            const net::context::ScopedSettings context({session.Connection().Protocol(), -1});
            session.InjectIncoming(packet.kId, net::Encode(packet));
        };
        proto::AnimatePacket swing;
        swing.actionId = proto::AnimatePacketActionId::SwingArm;
        swing.runtimeEntityId = 7;
        swing.hasSwingSource = true;
        swing.swingSource = "attack";
        const auto shown = [&] {
            return std::exchange(session.Events().ownSwing, std::nullopt);
        };
        inject(swing);
        EXPECT_EQ(shown(), false);
        EXPECT_EQ(ticks.back(), Packets{"attack"}) << "the game tells the server of this swing too";
        draw(false);
        inject(swing);
        EXPECT_EQ(shown(), std::nullopt) << "an echo does not start the arm again";
        EXPECT_TRUE(ticks.back().empty());
        for (int i = 0; i < 8; ++i)
            draw(false);

        swing.hand = 1;
        inject(swing);
        EXPECT_EQ(shown(), std::nullopt) << "the offhand swings only with its experiment";

        proto::EntityEventPacket event;
        event.runtimeEntityId = 7;
        event.eventId = proto::EntityEventPacketEventId::ArmSwing;
        inject(event);
        EXPECT_EQ(shown(), false);
        EXPECT_EQ(ticks.back(), Packets{"attack"});
    }
}
