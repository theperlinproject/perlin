#include "client/features/audio/AudioDirector.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "SelfTestGlobals.hpp"
#include "network/Stream.hpp"

#include <gtest/gtest.h>
#include <thread>

namespace {
    using namespace perlin;

    template <class P> void Inject(GameSession& s, const P& packet) {
        s.InjectIncoming(P::kId, net::Encode(packet));
    }

    TEST(AudioDirector, BreakEchoesFollowTheCell) {
        using namespace std::chrono_literals;
        audio::BreakSounds history;
        const auto t = std::chrono::steady_clock::now();
        history.Played(-1.5, 64.5, 3.5, true, t);
        history.Played(-0.5, 64.5, 3.5, true, t + 30ms);
        EXPECT_TRUE(history.Echo(-2, 64, 3, t + 180ms));
        EXPECT_FALSE(history.Echo(-2, 65, 3, t + 180ms));
        EXPECT_FALSE(history.Echo(-2, 64, 3, t + 810ms));
        history.Played(5, 65, 4, false, t);
        EXPECT_TRUE(history.Echo(5.5, 65.5, 4.5, t + 10ms));
        EXPECT_FALSE(history.Echo(5.5, 65.5, 4.5, t + 100ms));
    }

    TEST(AudioDirector, MusicGroupsDoNotIncludeCreditsOrRecords) {
        using namespace perlin::audio;
        EXPECT_EQ(MusicFor("menu/menu1.ogg"), MusicScene::Menu);
        EXPECT_EQ(MusicFor("game/calm1.ogg"), MusicScene::Game);
        EXPECT_EQ(MusicFor("game/creative/creative1.ogg"), MusicScene::Creative);
        EXPECT_EQ(MusicFor("game/nether/nether_wastes/nether1.ogg"), MusicScene::Nether);
        EXPECT_EQ(MusicFor("game/end/end.ogg"), MusicScene::End);
        EXPECT_EQ(MusicFor("game/end/credits.ogg"), MusicScene::Off);
        EXPECT_EQ(MusicFor("records/cat.ogg"), MusicScene::Off);
    }

    struct Rig {
        Options options;
        audio::AudioEngine engine;
        audio::SoundSystem sounds{engine};
        Camera camera;
        LocalPlayer player;
        ui::HudState hudState;
        std::vector<session::SoundRequest> noted;
        int vanillaCalls = 0;
        std::string root;
        audio::AudioDirector director{audio::AudioDirector::Deps{options, sounds, engine, camera, player,
                                                                 test::G().blockPalette,
                                                                 [this](const session::SoundRequest& r) {
                                                                     noted.push_back(r);
                                                                 },
                                                                 [this] {
                                                                     vanillaCalls++;
                                                                     return root;
                                                                 },
                                                                 [] {
                                                                     return std::vector<std::string>{};
                                                                 },
                                                                 [] {
                                                                     return 0;
                                                                 }}};
    };
}

namespace perlin::test {
    TEST(AudioDirector, FrameHooksRunEachUpdate) {
        Rig r;
        r.hudState.subtitles.push_back({"stale", 0, 1.0f});
        r.options.sound.subtitles = false;
        r.director.Update(nullptr, 1.0, 0.016f);
        r.director.FillSubtitles(r.hudState);
        EXPECT_EQ(r.vanillaCalls, 1) << "update asks for the vanilla root each frame";
        EXPECT_TRUE(r.hudState.subtitles.empty()) << "disabled subtitles clear stale lines";
        r.director.Update(nullptr, 1.02, 0.016f);
        EXPECT_EQ(r.vanillaCalls, 2) << "root is consulted again on the next frame";
        EXPECT_TRUE(r.noted.empty()) << "no session means no sound requests";
    }

    TEST(AudioDirector, QueuedRequestsPlayOnce) {
        Rig r;
        bedrock::GameSession session;
        proto::PlaySoundPacket play;
        play.name = "random.click";
        play.coordinates.x = 80;
        play.coordinates.y = 160;
        play.coordinates.z = 8;
        play.volume = 0.5f;
        play.pitch = 1.5f;
        play.bypassListenerRangeCheck = true;
        Inject(session, play);

        proto::LevelSoundEventPacket level;
        level.soundId = "break";
        level.position = {1.0f, 2.0f, 3.0f};
        level.extraData = 7;
        level.entityType = "minecraft:cow";
        level.isBabyMob = true;
        Inject(session, level);

        proto::StopSoundPacket stop;
        stop.name = "music.game";
        Inject(session, stop);
        proto::StopSoundPacket stopAll;
        stopAll.stopAll = true;
        Inject(session, stopAll);

        r.director.Update(&session, 2.0, 0.016f);
        EXPECT_EQ(r.noted.size(), size_t{4}) << "every queued request is dispatched exactly once";
        if (r.noted.size() == 4) {
            const auto& named = r.noted[0];
            EXPECT_EQ(named.kind, session::SoundRequest::Kind::Named) << "named sound keeps its name";
            EXPECT_EQ(named.name, "random.click");
            EXPECT_EQ(named.x, 10.0f) << "named sound coordinates are converted from eighths";
            EXPECT_EQ(named.y, 20.0f);
            EXPECT_EQ(named.z, 1.0f);
            EXPECT_EQ(named.volume, 0.5f) << "range bypass is preserved independently of spatial playback";
            EXPECT_EQ(named.pitch, 1.5f);
            EXPECT_TRUE(named.bypassListenerRangeCheck);
            EXPECT_FALSE(named.global);
            const auto& lvl = r.noted[1];
            EXPECT_EQ(lvl.kind, session::SoundRequest::Kind::Level) << "level sound keeps event details";
            EXPECT_EQ(lvl.name, "break");
            EXPECT_EQ(lvl.extra, 7);
            EXPECT_EQ(lvl.entityType, "minecraft:cow");
            EXPECT_TRUE(lvl.baby);
            EXPECT_EQ(r.noted[2].kind, session::SoundRequest::Kind::Stop) << "named stop request preserved";
            EXPECT_FALSE(r.noted[2].stopAll);
            EXPECT_EQ(r.noted[2].name, "music.game");
            EXPECT_EQ(r.noted[3].kind, session::SoundRequest::Kind::Stop) << "stop-all request preserved";
            EXPECT_TRUE(r.noted[3].stopAll);
        }
        r.director.Update(&session, 2.1, 0.016f);
        EXPECT_EQ(r.noted.size(), size_t{4}) << "dispatched requests are not replayed";
    }

    TEST(AudioDirector, PlacementsReachTheSoundHook) {
        Rig r;
        bedrock::GameSession session;
        r.director.NoteLocalPlace(10, 64, 10, audio::AudioDirector::Clock::now());
        proto::LevelSoundEventPacket echo;
        echo.soundId = "place";
        echo.position = {10.5f, 64.5f, 10.5f};
        Inject(session, echo);
        proto::LevelSoundEventPacket distantSound;
        distantSound.soundId = "place";
        distantSound.position = {50.0f, 64.0f, 50.0f};
        Inject(session, distantSound);
        r.director.Update(&session, 3.0, 0.016f);
        EXPECT_EQ(r.noted.size(), size_t{2}) << "both placements are reported to the sound note hook";
    }

    TEST(AudioDirector, NoSoundsMeanNoSubtitles) {
        Rig r;
        r.options.sound.subtitles = true;
        r.director.Update(nullptr, 4.0, 0.016f);
        r.director.FillSubtitles(r.hudState);
        EXPECT_TRUE(r.hudState.subtitles.empty()) << "enabled subtitles with no sounds show nothing";
        r.options.sound.subtitles = false;
        r.director.Update(nullptr, 4.1, 0.016f);
        r.director.FillSubtitles(r.hudState);
        EXPECT_TRUE(r.hudState.subtitles.empty()) << "turning subtitles off keeps the list empty";
    }
}
