#include "client/systems/audio/MixGain.hpp"
#include "client/systems/audio/SoundSystem.hpp"
#include "util/JsonValue.hpp"
#include "client/systems/audio/Subtitles.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "util/FileIo.hpp"

#include <gtest/gtest.h>
#include <fstream>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace perlin::audio;
namespace {
    namespace fs = std::filesystem;

    void Put32(std::vector<uint8_t>& b, uint32_t v) {
        for (int i = 0; i < 4; i++)
            b.push_back(static_cast<uint8_t>(v >> (8 * i)));
    }
    void Put16(std::vector<uint8_t>& b, uint16_t v) {
        b.push_back(static_cast<uint8_t>(v));
        b.push_back(static_cast<uint8_t>(v >> 8));
    }

    std::vector<uint8_t> MakeWav(const std::vector<int16_t>& samples, int rate, int channels) {
        std::vector<uint8_t> b = {'R', 'I', 'F', 'F'};
        Put32(b, 36 + static_cast<uint32_t>(samples.size() * 2));
        for (char c : std::string("WAVEfmt "))
            b.push_back(static_cast<uint8_t>(c));
        Put32(b, 16);
        Put16(b, 1);
        Put16(b, static_cast<uint16_t>(channels));
        Put32(b, rate);
        Put32(b, rate * channels * 2);
        Put16(b, static_cast<uint16_t>(channels * 2));
        Put16(b, 16);
        for (char c : std::string("data"))
            b.push_back(static_cast<uint8_t>(c));
        Put32(b, static_cast<uint32_t>(samples.size() * 2));
        for (int16_t s : samples)
            Put16(b, static_cast<uint16_t>(s));
        return b;
    }

    std::vector<uint8_t> MakeFsb(uint32_t codec, const std::vector<uint8_t>& data, uint64_t samples,
                                 int freqIndex, bool stereo) {
        std::vector<uint8_t> b = {'F', 'S', 'B', '5'};
        Put32(b, 1);
        Put32(b, 1);
        Put32(b, 8);
        Put32(b, 0);
        Put32(b, static_cast<uint32_t>(data.size()));
        Put32(b, codec);
        while (b.size() < 60)
            b.push_back(0);
        const uint64_t mode =
            (static_cast<uint64_t>(freqIndex) << 1) | (stereo ? 1ull << 5 : 0) | (samples << 34);
        Put32(b, static_cast<uint32_t>(mode));
        Put32(b, static_cast<uint32_t>(mode >> 32));
        b.insert(b.end(), data.begin(), data.end());
        return b;
    }

    PcmPtr Constant(int16_t value, int frames, int rate = 48000) {
        auto p = std::make_shared<Pcm>();
        p->rate = rate;
        p->channels = 1;
        p->samples.assign(static_cast<size_t>(frames), value);
        return p;
    }
}

class AudioTest : public testing::Test {
protected:
    AudioTest() {
        perlin::i18n::Lang::Get().LoadFromText(
            "\nsubtitles.block.generic.footsteps=Footsteps\nsubtitles.block.generic.break=Block broken\n"
            "subtitles.entity.cow.ambient=Cow moos\nsubtitles.entity.zombie.ambient=Zombie groans\n"
            "subtitles.entity.polar_bear.hurt=Polar Bear hurts\nsubtitles.entity.pig.death=Pig dies\n"
            "subtitles.entity.generic.explode=Explosion\nentity.polar_bear.name=Polar Bear\n");
    }
};

TEST_F(AudioTest, Decoders) {
    Pcm pcm;
    const auto wav = MakeWav({100, -200, 300, -400}, 22050, 2);
    EXPECT_TRUE(DecodeSound(wav, ".wav", pcm));
    EXPECT_EQ(pcm.rate, 22050);
    EXPECT_EQ(pcm.channels, 2);
    EXPECT_EQ(pcm.Frames(), 2);
    EXPECT_EQ(pcm.samples[1], -200);

    std::vector<uint8_t> raw;
    for (int16_t s : {1, 2, 3, 4})
        Put16(raw, static_cast<uint16_t>(s));
    EXPECT_TRUE(DecodeSound(MakeFsb(2, raw, 4, 9, false), ".fsb", pcm));
    EXPECT_EQ(pcm.rate, 48000);
    EXPECT_EQ(pcm.channels, 1);
    EXPECT_EQ(pcm.Frames(), 4);
    EXPECT_EQ(pcm.samples[3], 4);

    std::vector<uint8_t> frame(0x8C, 0);
    for (int i = 0; i < 8 * 4; i++) {
        frame[12 + i * 4] = 0x11;
        frame[13 + i * 4] = 0x11;
        frame[14 + i * 4] = 0x11;
        frame[15 + i * 4] = 0x11;
    }
    EXPECT_TRUE(DecodeSound(MakeFsb(16, frame, 256, 8, false), ".fsb", pcm));
    EXPECT_EQ(pcm.Frames(), 256);
    EXPECT_EQ(pcm.samples[0], 1);
    EXPECT_EQ(pcm.samples[255], 1);
    frame[0] = 0x11;
    frame[1] = 0x11;
    frame[2] = 0x11;
    frame[3] = 0x11;
    frame[8] = 64;
    EXPECT_TRUE(DecodeSound(MakeFsb(16, frame, 256, 8, false), ".fsb", pcm));
    EXPECT_EQ(pcm.samples[0], ((64 + 60 * 64) >> 6));
    EXPECT_FALSE(DecodeSound({1, 2, 3}, ".fsb", pcm));
    EXPECT_FALSE(DecodeSound(raw, ".mp3", pcm));
    EXPECT_GT(MakeFsb(2, raw, 4, 9, false).size(), 60);

    if (const char* dir = std::getenv("PERLIN_TEST_SOUNDS")) {
        const fs::path p = fs::path(dir) / "mob/cow/say1.fsb";
        if (fs::exists(p)) {
            std::ifstream f(p, std::ios::binary);
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            EXPECT_TRUE(DecodeSound(bytes, ".fsb", pcm));
            double e = 0, c = 0;
            for (size_t i = 0; i + 1 < pcm.samples.size(); i++) {
                e += double(pcm.samples[i]) * pcm.samples[i];
                c += double(pcm.samples[i]) * pcm.samples[i + 1];
            }
            EXPECT_EQ(pcm.Frames(), 22016);
            EXPECT_GT(c / e, 0.95);
        }
    }
}

namespace {
    float RenderPeak(AudioEngine& engine, int frames, float* left = nullptr, float* right = nullptr) {
        std::vector<float> buf(static_cast<size_t>(frames) * 2, 0.0f);
        engine.Mix(buf.data(), frames);
        float peak = 0, l = 0, r = 0;
        for (int i = 0; i < frames; i++) {
            l = std::max(l, std::fabs(buf[i * 2]));
            r = std::max(r, std::fabs(buf[i * 2 + 1]));
        }
        peak = std::max(l, r);
        if (left)
            *left = l;
        if (right)
            *right = r;
        return peak;
    }
}

TEST_F(AudioTest, Mixer) {
    {
        AudioEngine engine;
        Volumes volume;
        volume.v[static_cast<int>(Category::Master)] = 0.4f;
        engine.SetVolumes(volume);
        Voice voice;
        voice.pcm = Constant(32767, 48000);
        for (int i = 0; i < 6; ++i)
            engine.Start(voice);
        const float peak = RenderPeak(engine, 480);
        EXPECT_GT(peak, 0.35f);
        EXPECT_LE(peak, 0.4f);
    }
    {
        AudioEngine engine;
        Voice v;
        v.pcm = Constant(16384, 48000);
        v.category = Category::Music;
        engine.Start(v);
        EXPECT_NEAR(RenderPeak(engine, 480), (0.5f) * kMixHeadroom, 0.01f);
    }
    {
        AudioEngine engine;
        Volumes vol;
        vol.v[static_cast<int>(Category::Master)] = 0.5f;
        vol.v[static_cast<int>(Category::Music)] = 0.5f;
        engine.SetVolumes(vol);
        Voice v;
        v.pcm = Constant(16384, 48000);
        v.category = Category::Music;
        engine.Start(v);
        EXPECT_NEAR(RenderPeak(engine, 480), (0.125f) * kMixHeadroom, 0.005f);
        Voice w;
        w.pcm = Constant(16384, 48000);
        w.category = Category::Master;
        engine.StopAll();
        RenderPeak(engine, 2000);
        engine.Start(w);
        EXPECT_NEAR(RenderPeak(engine, 480), (0.25f) * kMixHeadroom, 0.005f);
    }
    {
        AudioEngine engine;
        engine.SetListener({0, 0, 0}, 0.0f);
        Voice v;
        v.pcm = Constant(16384, 48000);
        v.positional = true;
        v.position = {0.0, 0.0, 8.5};
        v.range = 16.0f;
        engine.Start(v);
        float l = 0, r = 0;
        RenderPeak(engine, 480, &l, &r);
        EXPECT_NEAR(AudioEngine::Attenuation(8.5f, 16.0f), 0.5f, 1e-5f);
        EXPECT_FLOAT_EQ(AudioEngine::Attenuation(0.2f, 16.0f, 1.0f, true), 1.0f);
        EXPECT_FLOAT_EQ(AudioEngine::Attenuation(2.0f, 16.0f, 1.0f, true), 0.5f);
        EXPECT_FLOAT_EQ(AudioEngine::Attenuation(8.0f, 16.0f, 1.0f, true), 0.125f);
        EXPECT_FLOAT_EQ(AudioEngine::Attenuation(16.5f, 16.0f, 1.0f, true), 0.0f);
        EXPECT_FLOAT_EQ(AudioEngine::Attenuation(12.0f, 48.0f, 0.0f), 0.75f);
        EXPECT_NEAR(l, r, 0.02f);
        EXPECT_GT(l, 0.06f);
        EXPECT_LT(l, 0.175f);
        AudioEngine distantAudio;
        distantAudio.SetListener({0, 0, 0}, 0.0f);
        Voice f = v;
        f.position = {0, 0, 40};
        distantAudio.Start(f);
        EXPECT_LT(RenderPeak(distantAudio, 480), 1e-6f);
    }
    {
        AudioEngine engine;
        engine.SetListener({0, 0, 0}, 0.0f);
        Voice v;
        v.pcm = Constant(16384, 48000);
        v.positional = true;
        v.position = {-3.0, 0.0, 0.0};
        engine.Start(v);
        float l = 0, r = 0;
        RenderPeak(engine, 480, &l, &r);
        EXPECT_GT(r, l * 3.0f);
        AudioEngine back;
        back.SetListener({0, 0, 0}, 180.0f);
        back.Start(v);
        RenderPeak(back, 480, &l, &r);
        EXPECT_GT(l, r * 3.0f);
    }
    {
        AudioEngine engine;
        Voice v;
        v.pcm = Constant(8000, 4800);
        v.pitch = 2.0f;
        engine.Start(v);
        RenderPeak(engine, 1000);
        EXPECT_EQ(engine.Active(), 1);
        RenderPeak(engine, 2000);
        EXPECT_EQ(engine.Active(), 0);
        Voice loop;
        loop.pcm = Constant(8000, 4800);
        loop.loop = true;
        loop.name = "x";
        engine.Start(loop);
        RenderPeak(engine, 100);
        EXPECT_TRUE(engine.Playing("x"));
        engine.StopName("x");
        RenderPeak(engine, 2000);
        EXPECT_EQ(engine.Active(), 0);
    }
}

namespace {
    void Write(const fs::path& p, const std::string& text) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << text;
    }
}

TEST_F(AudioTest, SoundSystem) {
    const fs::path root = fs::temp_directory_path() / "perlin_audio_selftest";
    fs::remove_all(root);
    const auto wav = MakeWav(std::vector<int16_t>(2400, 12000), 48000, 1);
    for (const char* f : {"sounds/step/stone1.wav", "sounds/mob/cow/say1.wav", "sounds/mob/cow/say2.wav"}) {
        fs::create_directories((root / f).parent_path());
        std::ofstream(root / f, std::ios::binary)
            .write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
    }
    Write(root / "sounds/sound_definitions.json", R"({"format_version":"1.14.0","sound_definitions":{
        "step.stone":{"category":"block","sounds":[{"name":"sounds/step/stone1","volume":0.5}]},
        "mob.cow.say":{"category":"neutral","max_distance":null,"sounds":["sounds/mob/cow/say1",{"name":"sounds/mob/cow/say2","weight":2}]}}})");
    Write(
        root / "sounds.json",
        R"({"block_sounds":{"stone":{"events":{"break":{"sound":"break.stone","volume":1.0},"item.use.on":{"sound":"step.stone"}}},"normal":{"events":{"place":{"sound":"step.stone"}}}},
        "interactive_sounds":{"block_sounds":{"stone":{"events":{"step":{"sound":"step.stone","volume":0.5,"pitch":[0.9,1.1]}}}}},
        "entity_sounds":{"defaults":{"events":{"hurt":"mob.generic.hurt"}},"entities":{"cow":{"pitch":0.6,"events":{"ambient":"mob.cow.say","step":{"sound":"mob.cow.step"}}},
            "splash_potion":{"events":{"land":"mob.cow.say"}}}},
        "individual_named_sounds":{"sounds":{"cow.moo":{"sound":"mob.cow.say","volume":0.4}}}})");
    Write(root / "blocks.json", R"({"stone":{"sound":"stone","textures":"stone"}})");

    AudioEngine engine;
    SoundSystem sounds(engine);
    std::string lastSubtitle;
    bool lastGlobal = false;
    sounds.SetSubtitleHook([&](const std::string& s, const glm::dvec3&, float, bool g) {
        lastSubtitle = s;
        lastGlobal = g;
    });
    sounds.SetBlockNamer([](int32_t id) {
        return id == 7 ? std::string("minecraft:stone") : std::string();
    });
    sounds.Configure(root.string());
    EXPECT_TRUE(sounds.HasSounds());
    EXPECT_EQ(sounds.DefinitionCount(), 2);
    EXPECT_EQ(EventKey("minecraft:item_use_on"), EventKey("ItemUseOn"));
    EXPECT_EQ(EventKey("item.use.on"), "itemuseon");
    sounds.LoadBlocksText(R"({"grass":{"sound":"grass"}})");
    sounds.SetBlockResourceKey([](const std::string& name) {
        return name == "minecraft:grass_block" ? std::string("grass") : std::string();
    });
    EXPECT_EQ(sounds.BlockSoundType("minecraft:grass_block"), "grass");
    sounds.LoadBlocksText(R"({"minecraft:grass_block":{"sound":"custom_grass"}})");
    EXPECT_EQ(sounds.BlockSoundType("minecraft:grass_block"), "custom_grass");
    EXPECT_EQ(sounds.BlockSoundType("minecraft:stone"), "stone");
    sounds.LoadBlocksText(R"({"custom:stone":{"sound":"wood"}})");
    EXPECT_EQ(sounds.BlockSoundType("custom:stone"), "wood");
    EXPECT_EQ(sounds.BlockSoundType("minecraft:stone"), "stone");

    sounds.LoadBlocksText(R"({"custom:brick":{"textures":"brick"}})");
    EXPECT_EQ(sounds.BlockSoundType("custom:brick"), "normal");
    EXPECT_EQ(sounds.BlockSoundType("custom:unlisted"), "normal");
    for (const char* silent : {"", "minecraft:air", "minecraft:water", "minecraft:light_block_7"})
        EXPECT_TRUE(sounds.BlockSoundType(silent).empty()) << silent;

    EXPECT_TRUE(sounds.PlayLevelSound("Step", {1, 2, 3}, 7, "", false, false));
    EXPECT_EQ(engine.Active(), 1);
    EXPECT_EQ(lastSubtitle, "step.stone");
    EXPECT_TRUE(sounds.PlayBlockEvent("custom:brick", "place", {0, 0, 0}));
    EXPECT_EQ(SubtitleText(lastSubtitle), "Footsteps");
    EXPECT_TRUE(sounds.PlayLevelSound("minecraft:item_use_on", {0, 0, 0}, 7, "", false, false));
    EXPECT_FALSE(sounds.PlayLevelSound("break", {0, 0, 0}, 7, "", false, false));
    EXPECT_TRUE(sounds.PlayLevelSound("ambient", {0, 0, 0}, 0, "minecraft:cow", false, false));
    EXPECT_EQ(lastSubtitle, "mob.cow.say");
    EXPECT_EQ(SubtitleText(lastSubtitle), "Cow moos");
    for (const int32_t below : {-1, 0, 7}) {
        lastSubtitle.clear();
        EXPECT_TRUE(sounds.PlayLevelSound("Land", {}, below, "minecraft:splash_potion", false, false))
            << below;
        EXPECT_EQ(lastSubtitle, "mob.cow.say") << "a potion breaks with its own sound";
    }
    lastSubtitle.clear();
    EXPECT_FALSE(sounds.PlayLevelSound("Land", {}, 7, "minecraft:cow", false, false));
    EXPECT_TRUE(lastSubtitle.empty()) << "a cow has no landing sound of its own";
    EXPECT_TRUE(sounds.PlayNamed("cow.moo", {0, 0, 0}, 1.0f, 1.0f));
    EXPECT_TRUE(sounds.PlayNamed("mob.cow.say", {0, 0, 0}, 1.0f, 1.0f, false));
    EXPECT_TRUE(lastGlobal);
    EXPECT_FALSE(sounds.PlayNamed("does.not.exist", {0, 0, 0}, 1.0f, 1.0f));
    EXPECT_TRUE(sounds.PlayNamed("step.stone", {0, 0, 0}, 1.0f, 1.0f));
    sounds.LoadDefinitionsText(R"({"step.stone":{"category":"block","sounds":null}})");
    EXPECT_TRUE(sounds.PlayNamed("step.stone", {0, 0, 0}, 1.0f, 1.0f));

    EXPECT_TRUE(sounds.PlayNamed("step.stone", {1, 0, 0}, 1.0f, 1.0f));
    EventSound cow;
    EXPECT_TRUE(sounds.FindEntityEvent("minecraft:cow", "ambient", cow));
    EXPECT_NEAR(cow.pitchLo, 0.6f, 1e-6f);
    sounds.LoadDefinitionsText(R"({"sound_definitions":{
        "random.burp":{"sounds":["sounds/step/stone1"]},
        "random.totem":{"sounds":["sounds/step/stone1"]}}})");
    EXPECT_TRUE(sounds.PlayLevelSound("Burp", {}, 0, "", false, false));
    EXPECT_EQ(lastSubtitle, "random.burp");
    EXPECT_TRUE(sounds.PlayLevelSound("TotemUsed", {}, 0, "", false, false));
    EXPECT_EQ(lastSubtitle, "random.totem");
    sounds.LoadDefinitionsText(R"({"sound_definitions":{"random.fizz":{"sounds":["sounds/step/stone1"]}}})");
    sounds.PlayLocalExtinguish({1.5, 0.5, -2.5});
    EXPECT_EQ(lastSubtitle, "random.fizz") << "putting out a fire hisses";
    EXPECT_TRUE(sounds.breaks.Echo(1.5, 0.5, -2.5)) << "the sound the server sends for it is an echo";

    const fs::path low = root / "low", high = root / "high";
    for (const auto& pack : {low, high}) {
        Write(pack / "sounds/sound_definitions.json", R"({"sound_definitions":{
            "pack.test":{"category":"block","sounds":["sounds/custom/tone"]}}})");
        fs::create_directories(pack / "sounds/custom");
        const auto tone = MakeWav(std::vector<int16_t>(2400, pack == high ? 8000 : 4000), 48000, 1);
        std::ofstream(pack / "sounds/custom/tone.wav", std::ios::binary)
            .write(reinterpret_cast<const char*>(tone.data()), static_cast<std::streamsize>(tone.size()));
    }
    AudioEngine layeredEngine;
    SoundSystem layered(layeredEngine);
    layered.Configure(root.string(), {high.string(), low.string()});
    EXPECT_EQ(layered.DefinitionCount(), 3);
    EXPECT_TRUE(layered.PlayNamed("pack.test", {}, 1, 1, false));
    EXPECT_NEAR(RenderPeak(layeredEngine, 2400), (8000.0f / 32768.0f) * kMixHeadroom, 1e-5f);

    layered.Configure(root.string(), {low.string()});
    EXPECT_TRUE(layered.PlayNamed("pack.test", {}, 1, 1, false));
    EXPECT_NEAR(RenderPeak(layeredEngine, 2400), (4000.0f / 32768.0f) * kMixHeadroom, 1e-5f);
    layered.Configure(root.string());
    EXPECT_FALSE(layered.PlayNamed("pack.test", {}, 1, 1, false));
    // A selected pack can replace a vanilla sound without shipping definitions.
    const auto replacement = MakeWav(std::vector<int16_t>(2400, 20000), 48000, 1);
    SoundSystem::PackAssets local{1, 1, [&](uint32_t layer, const std::string& path, auto& bytes) {
                                      if (layer != 0 || path != "sounds/step/stone1.wav")
                                          return false;
                                      bytes = replacement;
                                      return true;
                                  }};
    layered.Configure(root.string(), {}, local);
    EXPECT_TRUE(layered.PlayNamed("step.stone", {}, 1, 1, false));
    EXPECT_NEAR(RenderPeak(layeredEngine, 2400), (10000.0f / 32768.0f) * kMixHeadroom, 1e-5f);
    layered.Configure(root.string(), {}, {2, 0, {}});
    EXPECT_TRUE(layered.PlayNamed("step.stone", {}, 1, 1, false));
    EXPECT_GT(std::fabs(RenderPeak(layeredEngine, 2400) - (10000.0f / 32768.0f) * kMixHeadroom), 1e-3f);
    // Switch definitions without replacing the vanilla waveform. Explicit silence
    // must override both the lower mapping and the built-in fallback.
    const std::string mapping =
        R"({"block_sounds":{"stone":{"events":{"step":{"sound":"step.stone","volume":0.25},"hit":""}}}})";
    SoundSystem::PackAssets soundOnly{3, 1, [&](uint32_t layer, const std::string& path, auto& bytes) {
                                          if (layer != 0 || path != "sounds.json")
                                              return false;
                                          bytes.assign(mapping.begin(), mapping.end());
                                          return true;
                                      }};
    layered.Configure(root.string(), {}, soundOnly);
    EventSound mapped;
    EXPECT_TRUE(layered.FindBlockEvent("stone", "step", mapped));
    EXPECT_EQ(mapped.volumeLo, 0.25f);
    EXPECT_TRUE(layered.PlayBlockEvent("stone", "step", {}));
    EXPECT_NEAR(RenderPeak(layeredEngine, 2400), (12000.0f / 32768.0f) * 0.5f * 0.25f * kMixHeadroom, 1e-5f);
    EXPECT_TRUE(layered.PlayBlockEvent("stone", "hit", {}));
    EXPECT_EQ(RenderPeak(layeredEngine, 2400), 0.0f);
    // The lists of the game stay as they were without the pack.
    layered.Configure(root.string());
    EXPECT_TRUE(layered.FindBlockEvent("stone", "step", mapped));
    EXPECT_EQ(mapped.volumeLo, 0.5f);
    EXPECT_FALSE(layered.FindBlockEvent("stone", "hit", mapped));
    EXPECT_EQ(layered.DefinitionCount(), 2);
    Write(root / "blocks.json", R"({"stone":{"sound":"wood"}})");
    layered.Reload();
    EXPECT_EQ(layered.BlockSoundType("minecraft:stone"), "wood") << "a reload reads the files again";
    // Java format, event references and pack-local waveform selection.
    const std::string javaMapping =
        R"({"pack.tone":{"replace":true,"sounds":[{"name":"custom/tone","volume":0.5}]},"pack.alias":{"sounds":[{"name":"pack.tone","type":"event","volume":0.5}]}})";
    SoundSystem::PackAssets javaPack{4, 1,
                                     [&](uint32_t layer, const std::string& path, auto& bytes) {
                                         if (layer != 0)
                                             return false;
                                         if (path == "sounds.json") {
                                             bytes.assign(javaMapping.begin(), javaMapping.end());
                                             return true;
                                         }
                                         if (path == "sounds/custom/tone.wav") {
                                             bytes = replacement;
                                             return true;
                                         }
                                         return false;
                                     },
                                     [](uint32_t) {
                                         return true;
                                     }};
    layered.Configure(root.string(), {}, javaPack);
    layered.SetJavaMode(true);
    EXPECT_TRUE(layered.PlayNamed("minecraft:pack.alias", {}, 1, 1, false));
    EXPECT_NEAR(RenderPeak(layeredEngine, 2400), (20000.0f / 32768.0f) * 0.25f * kMixHeadroom, 1e-5f);
    layered.SetJavaMode(false);
    EXPECT_FALSE(layered.PlayNamed("pack.alias", {}, 1, 1, false));
    fs::remove_all(root);
}

TEST_F(AudioTest, EffectsFiledUnderMusicStayAudible) {
    const fs::path root = fs::temp_directory_path() / "perlin_audio_music_effects";
    fs::remove_all(root);
    const auto wav = MakeWav(std::vector<int16_t>(2400, 12000), 48000, 1);
    fs::create_directories(root / "sounds");
    std::ofstream(root / "sounds/tone.wav", std::ios::binary)
        .write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
    Write(root / "sounds/sound_definitions.json", R"({"sound_definitions":{
        "server.effect":{"category":"music","sounds":["sounds/tone"]},
        "server.song":{"category":"music","sounds":[{"name":"sounds/tone","stream":true}]}}})");
    const auto peak = [&](const char* name) {
        AudioEngine engine;
        SoundSystem sounds(engine);
        sounds.Configure(root.string());
        Volumes volume;
        volume.v[static_cast<size_t>(Category::Music)] = 0.0f;
        engine.SetVolumes(volume);
        EXPECT_TRUE(sounds.PlayNamed(name, {0, 0, 0}, 1.0f, 1.0f));
        return RenderPeak(engine, 1200);
    };
    EXPECT_GT(peak("server.effect"), 0.0f);
    EXPECT_EQ(peak("server.song"), 0.0f);
    fs::remove_all(root);
}

TEST_F(AudioTest, Subtitles) {
    EXPECT_EQ(SubtitleText("mob.zombie.say"), "Zombie groans");
    EXPECT_EQ(SubtitleText("mob.polar_bear.hurt"), "Polar Bear hurts");
    EXPECT_EQ(SubtitleText("mob.pig.death"), "Pig dies");
    EXPECT_EQ(SubtitleText("dig.stone"), "Block broken");
    EXPECT_EQ(SubtitleText("random.explode"), "Explosion");
    EXPECT_TRUE(SubtitleText("music.game").empty());

    Subtitles s;
    s.Add("mob.cow.say", {10, 0, 0}, 1.0f, false, 0.0);
    s.Add("random.explode", {0, 0, 5}, 1.0f, false, 0.5);
    s.Add("mob.cow.say", {10, 0, 0}, 1.0f, false, 1.0);
    EXPECT_EQ(s.Count(), 2);
    auto lines = s.Visible({0, 0, 0}, 0.0f, 1.2);
    EXPECT_EQ(lines.size(), 2);
    for (const auto& l : lines) {
        if (l.text == "Cow moos")
            EXPECT_EQ(l.direction, -1);
        if (l.text == "Explosion")
            EXPECT_EQ(l.direction, 0);
        EXPECT_LE(l.brightness, 1.0f);
        EXPECT_GE(l.brightness, 75.0f / 255.0f);
    }
    s.Add("mob.zombie.say", {100, 0, 0}, 1.0f, false, 1.2);
    EXPECT_EQ(s.Visible({0, 0, 0}, 0.0f, 1.3).size(), 2);
    EXPECT_TRUE(s.Visible({0, 0, 0}, 0.0f, 4.6).empty());
}

TEST_F(AudioTest, ServerPlaybackControls) {
    {
        AudioEngine engine;
        Voice voice;
        voice.pcm = Constant(16384, 64);
        voice.loop = true;
        const uint64_t id = engine.Start(voice);
        EXPECT_NE(id, 0);
        EXPECT_TRUE(engine.Active(id));
        std::vector<uint64_t> activeIds;
        EXPECT_TRUE(engine.TryActiveVoices(activeIds));
        EXPECT_EQ(activeIds, std::vector<uint64_t>{id});
        EXPECT_NEAR(RenderPeak(engine, 1), (0.5f) * kMixHeadroom, 1e-6f);
        engine.SetVolume(id, 0.25f);
        EXPECT_NEAR(RenderPeak(engine, 1), (0.125f) * kMixHeadroom, 1e-6f);
        engine.SetScriptPaused(id, true);
        EXPECT_EQ(RenderPeak(engine, 16), 0.0f);
        EXPECT_TRUE(engine.Active(id));
        engine.SetScriptPaused(id, false);
        EXPECT_NEAR(RenderPeak(engine, 1), (0.125f) * kMixHeadroom, 1e-6f);
        engine.SetVolume(id, 1.0f);
        engine.FadeVolume(id, 4.0f / 48000.0f, 0.0f);
        float samples[8]{};
        engine.Mix(samples, 4);
        EXPECT_GT(samples[0], samples[2]);
        EXPECT_GT(samples[2], samples[4]);
        EXPECT_GE(samples[4], samples[6]);
        EXPECT_LT(std::fabs(samples[6]), 1e-5f);
        EXPECT_EQ(RenderPeak(engine, 1), 0.0f);
        engine.SetVolume(id, 1.0f);
        engine.SetVolume(id, std::numeric_limits<float>::quiet_NaN());
        EXPECT_NEAR(RenderPeak(engine, 1), (0.5f) * kMixHeadroom, 1e-6f);
        Volumes muted;
        muted.v[static_cast<size_t>(Category::Master)] = 0.0f;
        engine.SetVolumes(muted);
        engine.SetVolume(id, std::numeric_limits<float>::max());
        engine.FadeVolume(id, 0.00003f, -std::numeric_limits<float>::max());
        float extreme[4]{};
        engine.Mix(extreme, 2);
        for (float value : extreme) {
            EXPECT_TRUE(std::isfinite(value));
            EXPECT_EQ(value, 0.0f);
        }
        engine.SetScriptPaused(id, true);
        engine.Stop(id);
        EXPECT_FALSE(engine.Active(id));
        EXPECT_TRUE(engine.TryActiveVoices(activeIds));
        EXPECT_TRUE(activeIds.empty());
        EXPECT_EQ(RenderPeak(engine, 1), 0.0f);
        EXPECT_EQ(engine.Active(), 0);
    }
    {
        AudioEngine engine;
        auto pcm = std::make_shared<Pcm>();
        pcm->rate = 48000;
        pcm->channels = 1;
        pcm->samples = {4096, 8192, 12288, 16384, 20480, 24576, 28672};
        Voice voice;
        voice.pcm = pcm;
        const uint64_t id = engine.Start(voice);
        engine.SetPitch(id, 2.0f);
        float samples[4]{};
        engine.Mix(samples, 2);
        EXPECT_NEAR(samples[0], 0.125f * kMixHeadroom, 1e-6f);
        EXPECT_NEAR(samples[2], 0.375f * kMixHeadroom, 1e-6f);
        engine.Seek(id, 1.0f / 48000.0f);
        engine.SetPitch(id, 0.0f);
        engine.SetScriptPaused(id, true);
        EXPECT_EQ(RenderPeak(engine, 10), 0.0f);
        engine.SetScriptPaused(id, false);
        EXPECT_NEAR(RenderPeak(engine, 3), (0.25f) * kMixHeadroom, 1e-6f);
        engine.SetPitch(id, std::numeric_limits<float>::max());
        RenderPeak(engine, 2);
        EXPECT_FALSE(engine.Active(id));
    }
    {
        AudioEngine engine;
        Voice voice;
        voice.pcm = Constant(16384, 2);
        voice.repeats = 2;
        const uint64_t id = engine.Start(voice);
        float samples[16]{};
        engine.Mix(samples, 8);
        for (int frame = 0; frame < 6; ++frame)
            EXPECT_EQ(samples[frame * 2], 0.5f * kMixHeadroom);
        EXPECT_EQ(samples[12], 0.0f);
        EXPECT_EQ(samples[14], 0.0f);
        EXPECT_FALSE(engine.Active(id));
    }
    {
        AudioEngine engine;
        Voice voice;
        voice.pcm = Constant(16384, 100);
        voice.position = {100, 0, 0};
        voice.positional = true;
        EXPECT_EQ(engine.Start(voice), 0);
        voice.bypassRangeCheck = true;
        const uint64_t id = engine.Start(voice);
        EXPECT_NE(id, 0);
        EXPECT_EQ(RenderPeak(engine, 2), 0.0f);
        engine.SetListener({100, 0, 0}, 0);
        EXPECT_GT(RenderPeak(engine, 2), 0.49f * kMixHeadroom);
    }
    {
        AudioEngine engine;
        Voice voice;
        voice.pcm = Constant(16384, 100);
        voice.name = "server-owned";
        voice.positional = true;
        voice.allowMerge = false;
        const uint64_t first = engine.Start(voice), second = engine.Start(voice);
        EXPECT_NE(first, 0);
        EXPECT_NE(second, 0);
        EXPECT_NE(first, second);
        EXPECT_EQ(engine.Active(), 2);
    }
}

TEST_F(AudioTest, PausedWorldsAreSilent) {
    AudioEngine engine;
    auto pcm = std::make_shared<Pcm>();
    pcm->channels = 1;
    pcm->rate = 48000;
    pcm->samples.assign(1000, 16000);
    const auto play = [&](Category category) {
        Voice voice;
        voice.pcm = pcm;
        voice.category = category;
        return engine.Start(std::move(voice));
    };
    const auto wind = play(Category::Player);
    float samples[20]{};
    engine.HoldWorld(true);
    engine.Mix(samples, 10);
    EXPECT_EQ(samples[10], 0.0f);
    EXPECT_EQ(engine.InspectVoice(wind)->cursor, 0.0) << "it goes on from here";
    play(Category::Master);
    engine.Mix(samples, 10);
    EXPECT_NE(samples[10], 0.0f) << "menus still click";
    engine.HoldWorld(false);
    engine.Mix(samples, 10);
    EXPECT_GT(engine.InspectVoice(wind)->cursor, 0.0);
}

TEST_F(AudioTest, SilentVoicesKeepTheirPlace) {
    AudioEngine engine;
    auto pcm = std::make_shared<Pcm>();
    pcm->rate = 48000;
    for (int i = 0; i < 40; ++i)
        pcm->samples.push_back(static_cast<int16_t>(i * 512));
    Voice voice;
    voice.pcm = pcm;
    voice.category = Category::Music;
    voice.loop = true;
    engine.Start(voice);
    Volumes volume;
    volume.v[static_cast<size_t>(Category::Music)] = 0.0f;
    engine.SetVolumes(volume);
    EXPECT_EQ(RenderPeak(engine, 50), 0.0f);
    engine.SetVolumes({});
    float samples[2]{};
    engine.Mix(samples, 1);
    EXPECT_NEAR(samples[0], 10 * 512 / 32768.0f * kMixHeadroom, 1e-6f);
}

TEST_F(AudioTest, CapturedSoundsWaitForTheRecording) {
    AudioEngine engine;
    Voice voice;
    voice.pcm = Constant(16384, 480);
    engine.Start(voice);
    engine.BeginCapture();
    EXPECT_EQ(engine.Active(), 0) << "sounds from before the recording stay out of it";
    engine.Start(voice);
    std::vector<float> device(960), recording(960);
    engine.Mix(device.data(), 480);
    EXPECT_EQ(device[0], 0.0f) << "the device is silent and does not use the sound up";
    engine.Capture(recording.data(), 480);
    EXPECT_NEAR(recording[0], 0.5f * kMixHeadroom, 1e-4f);

    voice.name = "random.hurt";
    voice.positional = true;
    const auto first = engine.Start(voice);
    EXPECT_EQ(engine.Start(voice), first);
    engine.Capture(recording.data(), 240);
    std::vector<float> later(2 * 4800);
    engine.Capture(later.data(), 4800);
    EXPECT_NE(engine.Start(voice), first) << "repeats are told apart by the time in the recording";
    engine.EndCapture();
    EXPECT_EQ(engine.Active(), 0);
}

TEST_F(AudioTest, PackJson) {
    perlin::json::Value doc;
    std::string error;
    EXPECT_TRUE(perlin::json::Value::Parse(
        "\xef\xbb\xbf"
        R"({/* pack metadata */"url":"https://example.test/a/*b*/","items":[1,2,],})",
        doc, error));
    const auto* url = doc.Find("url");
    ASSERT_TRUE(url);
    EXPECT_EQ(url->StringOrEmpty(), "https://example.test/a/*b*/");
    for (const char* invalid : {R"({"a":1 "b":2})", "[1 2]", "[,1]", "1+2", "true false", "{} /*", "["}) {
        EXPECT_FALSE(perlin::json::Value::Parse(invalid, doc, error));
        EXPECT_FALSE(error.empty());
    }
}
