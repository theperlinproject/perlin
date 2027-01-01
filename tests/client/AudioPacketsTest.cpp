#include "client/systems/audio/MixGain.hpp"
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "client/features/audio/AudioDirector.hpp"
#include "SelfTestGlobals.hpp"

#include "../support/TempDirectory.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace perlin::test {
    namespace {
        void WriteTone(const std::filesystem::path& root) {
            std::filesystem::create_directories(root / "sounds");
            std::ofstream(root / "sounds/sound_definitions.json")
                << R"({"sound_definitions":{"compat_tone":{"category":"block","sounds":["sounds/tone"]}}})";
            std::vector<uint8_t> wav;
            const auto tag = [&](const char* text) {
                wav.insert(wav.end(), text, text + 4);
            };
            const auto u16 = [&](uint16_t value) {
                wav.push_back(value & 255);
                wav.push_back(value >> 8);
            };
            const auto u32 = [&](uint32_t value) {
                for (int i = 0; i < 4; ++i)
                    wav.push_back(static_cast<uint8_t>(value >> (i * 8)));
            };
            tag("RIFF");
            u32(36 + 96000);
            tag("WAVE");
            tag("fmt ");
            u32(16);
            u16(1);
            u16(1);
            u32(48000);
            u32(96000);
            u16(2);
            u16(16);
            tag("data");
            u32(96000);
            for (int frame = 0; frame < 48000; ++frame)
                u16(frame < 24000 ? 16384 : 8192);
            std::ofstream(root / "sounds/tone.wav", std::ios::binary)
                .write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
        }

        proto::PlaySoundPacket Tone(std::optional<uint64_t> handle) {
            proto::PlaySoundPacket play;
            play.name = "compat_tone";
            play.volume = play.pitch = 1;
            play.handle = handle;
            play.loopCount = -1;
            return play;
        }
    }

    class AudioPackets : public testing::TestWithParam<int> {
    protected:
        void SetUp() override {
            WriteTone(root.Path());
            options.sound.music = 0;
            camera.x = camera.y = camera.z = 0;
            director.Update(nullptr, 0, 0);
            // Without a device only the test consumes the mixer.
            engine.Close();
            session.BeginReplayMode("sound", 7, GetParam());
            session.Observers().SetSentTap([this](uint32_t, const std::vector<uint8_t>&) {
                ++replies;
            });
        }

        template <class P> void Inject(const P& packet) {
            session.InjectIncoming(P::kId, net::Encode(packet));
            director.Update(&session, 1, 0);
        }

        float Sample() {
            float output[2]{};
            engine.Mix(output, 1);
            return output[0];
        }

        void DrainFade() {
            float output[2048]{};
            engine.Mix(output, 1024);
        }

        const net::context::ScopedSettings codec{{GetParam(), -1}};
        const TempDirectory root;
        Options options;
        audio::AudioEngine engine;
        audio::SoundSystem sounds{engine};
        Camera camera;
        LocalPlayer player;
        audio::AudioDirector director{{options,
                                       sounds,
                                       engine,
                                       camera,
                                       player,
                                       G().blockPalette,
                                       {},
                                       [this] {
                                           return root.Path().string();
                                       },
                                       [] {
                                           return std::vector<std::string>{};
                                       },
                                       [] {
                                           return 0;
                                       }}};
        bedrock::GameSession session;
        size_t replies = 0;
    };
    INSTANTIATE_TEST_SUITE_P(Protocols, AudioPackets, testing::Values(2193, kBedrockProtocol),
                             testing::PrintToStringParamName());

    TEST_P(AudioPackets, HandleAddressesTheVoice) {
        auto play = Tone(0);
        Inject(play);
        EXPECT_EQ(engine.Active(), size_t{1}) << "PlaySound creates a handle-addressable voice";
        EXPECT_NEAR(Sample(), 0.5f * audio::kMixHeadroom, 1e-5f) << "playback reaches decoded PCM";
        std::vector<float> passes(size_t{48000} * 2 * 3);
        engine.Mix(passes.data(), 48000 * 3);
        EXPECT_NEAR(Sample(), 0.5f * audio::kMixHeadroom, 1e-5f)
            << "an infinite loop is still playing after several passes";
        proto::ClientboundUpdateSoundDataPacket update;
        update.serverSoundHandle = 0;
        update.update.type = proto::SoundDataUpdateType::SetVolume;
        update.update.volume = 0.25f;
        Inject(update);
        EXPECT_NEAR(Sample(), 0.125f * audio::kMixHeadroom, 1e-5f)
            << "server volume update reaches the existing voice";
        update.update.type = proto::SoundDataUpdateType::Pause;
        Inject(update);
        EXPECT_EQ(Sample(), 0.0f) << "script pause silences the selected server handle";
        update.update.type = proto::SoundDataUpdateType::SeekTo;
        update.update.seconds = 0.75f;
        Inject(update);
        update.update.type = proto::SoundDataUpdateType::Resume;
        Inject(update);
        EXPECT_NEAR(Sample(), 0.0625f * audio::kMixHeadroom, 1e-5f)
            << "seek during pause is retained on resume";
        update.update.type = proto::SoundDataUpdateType::SetPitch;
        update.update.pitch = 0;
        Inject(update);
        EXPECT_NEAR(Sample(), 0.0625f * audio::kMixHeadroom, 1e-5f) << "pitch update keeps the same handle";
        update.update.type = proto::SoundDataUpdateType::Fade;
        update.update.targetVolume = 0;
        update.update.duration = 0;
        Inject(update);
        EXPECT_EQ(Sample(), 0.0f) << "zero-duration fade updates the selected voice";
        update.update.type = proto::SoundDataUpdateType::SetVolume;
        update.update.volume = 1;
        update.serverSoundHandle = 999;
        Inject(update);
        EXPECT_EQ(Sample(), 0.0f) << "an unknown server handle cannot address a local voice";
        update.serverSoundHandle = 0;
        Inject(update);
        EXPECT_NEAR(Sample(), 0.25f * audio::kMixHeadroom, 1e-5f)
            << "a silent server voice can be made audible again";
        update.update.type = proto::SoundDataUpdateType::Stop;
        Inject(update);
        DrainFade();
        EXPECT_EQ(engine.Active(), size_t{0}) << "stop removes the mapped voice";
        EXPECT_EQ(replies, size_t{0}) << "sound control dispatch produces no protocol reply";
    }

    TEST_P(AudioPackets, PlaybackStartsAtItsPosition) {
        auto play = Tone(11);
        play.playbackPositionSeconds = 0.75f;
        Inject(play);
        EXPECT_NEAR(Sample(), 0.25f * audio::kMixHeadroom, 1e-5f)
            << "initial playback position survives PlaySound dispatch";
        director.Update(nullptr, 2, 0);
        DrainFade();
        EXPECT_EQ(engine.Active(), size_t{0}) << "server handles are stopped when leaving their session";
    }

    TEST_P(AudioPackets, RangeCheckAndItsBypass) {
        auto play = Tone(12);
        play.coordinates.x = 128;
        Inject(play);
        EXPECT_EQ(engine.Active(), size_t{0})
            << "default server range check rejects the exact 16-block boundary";
        play.bypassListenerRangeCheck = true;
        Inject(play);
        EXPECT_EQ(engine.Active(), size_t{1}) << "range bypass permits starting at that position";
        float sides[2]{};
        engine.Mix(sides, 1);
        EXPECT_NEAR(std::max(sides[0], sides[1]), 0.5f * audio::kMixHeadroom / 16.0f, 1e-5f)
            << "range bypass preserves spatial attenuation";
        camera.x = 16;
        director.Update(&session, 3, 0);
        EXPECT_GT(Sample(), 0.49f * audio::kMixHeadroom)
            << "a bypassed positional voice becomes audible when the listener approaches";
        director.Update(nullptr, 4, 0);
        DrainFade();
    }

    TEST_P(AudioPackets, LoopWithoutAHandle) {
        auto play = Tone({});
        Inject(play);
        EXPECT_EQ(engine.Active(), size_t{1})
            << "a server loop need not have an externally controllable handle";
        director.Update(nullptr, 5, 0);
        DrainFade();
        EXPECT_EQ(engine.Active(), size_t{0}) << "unaddressable server loops also end with their session";
    }

    TEST_P(AudioPackets, StopBehindALongFrame) {
        const auto play = Tone(90);
        proto::ClientboundUpdateSoundDataPacket update;
        update.update.volume = 1;
        session.InjectIncoming(play.kId, net::Encode(play));
        update.serverSoundHandle = 90;
        update.update.type = proto::SoundDataUpdateType::SetVolume;
        for (int i = 0; i < 300; ++i)
            session.InjectIncoming(update.kId, net::Encode(update));
        update.update.type = proto::SoundDataUpdateType::Stop;
        Inject(update);
        DrainFade();
        EXPECT_EQ(engine.Active(), size_t{0}) << "a stop queued behind a long frame still ends its loop";
    }

    TEST_P(AudioPackets, HandlesAreNotMerged) {
        auto play = Tone(77);
        Inject(play);
        Inject(play);
        EXPECT_EQ(engine.Active(), size_t{2}) << "server plays with handles are not merged by proximity";
        director.Update(nullptr, 6, 0);
        DrainFade();
        EXPECT_EQ(engine.Active(), size_t{0}) << "session cleanup retains ownership after a handle is reused";
    }
}
