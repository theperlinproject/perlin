#include "client/systems/audio/SoundEvents.hpp"
#include "client/systems/audio/MixGain.hpp"
#include "client/systems/config/AntiAliasing.hpp"
#include "client/systems/resources/PackRoots.hpp"

#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>

using namespace perlin;
using namespace perlin::audio;
static unsigned checks = 0;
#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        ++checks;                                                                                            \
        if (!(condition))                                                                                    \
            throw std::runtime_error(std::string(#condition) + " at line " + std::to_string(__LINE__));      \
    } while (false)
static bool Close(float a, float b) {
    return std::abs(a - b) < 1e-5f;
}
static void Load(SoundEvents& events, std::string_view text) {
    json::Value doc;
    std::string error;
    CHECK(json::Value::Parse(text, doc, error));
    events.Load(doc);
}
int main(int argc, char** argv) {
    SoundEvents events;
    Load(events, R"({
        "block_sounds":{
            "stone":{"volume":0.8,"pitch":[0.9,1.2],"events":{"hit":{"sound":"hit.stone","volume":0.25,"pitch":0.5},"break":"dig.stone"}},
            "derived":{"base":"stone"},"cycle":{"base":"loop"},"loop":{"base":"cycle"}},
        "interactive_sounds":{"block_sounds":{"stone":{"events":{"step":{"sound":"step.stone","volume":0.3}}}},
            "entity_sounds":{"entities":{"horse":{"volume":0.45,"events":{"step":{"default":"soft","wood":"wood"}}}}}},
        "entity_sounds":{"defaults":{"events":{"hurt":"old.hurt"}},"entities":{"cow":{"events":{"ambient":"moo"}},
            "cat":{"events":{"ambient":"meow"},"variants":{"map":{"baby":{"events":{"ambient":{"sound":"kitten","pitch":0.5}}}}}}}},
        "individual_event_sounds":{"events":{"explode":{"sound":"boom","volume":4}}},
        "individual_named_sounds":{"sounds":{"alias":{"sound":"moo","volume":0.4}}}
    })");
    EventSound s;
    CHECK(events.FindBlock("stone", "hit", s) && s.sound == "hit.stone" && Close(s.volumeLo, 0.25f) &&
          Close(s.pitchLo, 0.5f));
    CHECK(events.FindBlock("derived", "break", s) && s.sound == "dig.stone" && Close(s.volumeLo, 0.8f) &&
          Close(s.pitchHi, 1.2f));
    CHECK(events.FindBlock("derived", "step", s) && s.sound == "step.stone");
    CHECK(!events.FindBlock("cycle", "hit", s));
    CHECK(events.FindEntity("minecraft:horse", "step", s, false, "wood") && s.sound == "wood" &&
          Close(s.volumeLo, 0.45f));
    CHECK(events.FindEntity("cat", "ambient", s, true) && s.sound == "kitten" && s.babyVariant &&
          Close(s.pitchLo, 0.5f));
    CHECK(events.FindEntity("cow", "hurt", s) && s.sound == "old.hurt");
    CHECK(events.FindIndividual("Explode") && Close(events.FindIndividual("Explode")->volumeLo, 4));
    CHECK(events.FindNamed("alias") && Close(events.FindNamed("alias")->volumeLo, 0.4f));
    Load(events,
         R"({"block_sounds":{"stone":{"events":{"hit":"","step":{"sound":"quiet.step","volume":[0.1,0.2]}}}},
        "entity_sounds":{"defaults":{"events":{"hurt":"new.hurt"}},"entities":{"cat":{"events":{"ambient":"new.meow"}}}},
        "individual_named_sounds":{"sounds":{"alias":""}}})");
    CHECK(events.FindBlock("derived", "hit", s) && !s.Valid());
    CHECK(events.FindBlock("stone", "step", s) && s.sound == "quiet.step" && Close(s.volumeLo, 0.1f) &&
          Close(s.volumeHi, 0.2f));
    CHECK(events.FindEntity("cow", "hurt", s) && s.sound == "new.hurt");
    CHECK(events.FindEntity("cat", "ambient", s, true) && s.sound == "new.meow");
    CHECK(events.FindNamed("alias") && !events.FindNamed("alias")->Valid());
    CHECK(packroots::Discover({"wrapper/sounds.json"}).size() == 1);
    auto roots = packroots::Discover({"assets/minecraft/sounds.json"});
    CHECK(roots.size() == 1 && roots[0].java && roots[0].prefix == "assets/minecraft/");
    CHECK(Close(VoiceGain(4.0f, 0.25f), 0.25f));
    CHECK(VoiceGain(1, 0) == 0);
    float left = 1, right = 0.25f;
    NormalizeStereo(left, right);
    CHECK(left == 0.5f && right == 0.125f);
    std::mt19937 rng(137);
    std::uniform_real_distribution<float> value(-100, 100);
    for (int i = 0; i < 100000; ++i) {
        const float a = value(rng), b = value(rng);
        left = a;
        right = b;
        NormalizeStereo(left, right);
        CHECK(std::abs(left) <= 1.000001f && std::abs(right) <= 1.000001f);
        CHECK(std::abs(left * b - right * a) < 0.00003f);
    }
    for (int level : antialiasing::kLevels) {
        CHECK(antialiasing::FromSlider(antialiasing::ToSlider(level)) == level);
        CHECK(antialiasing::Parse(std::to_string(level)) == level);
    }
    CHECK(antialiasing::Parse("160") == -1 && antialiasing::Parse("off") == 0);
    CHECK(antialiasing::Clamp(1000) == 16 && antialiasing::Clamp(-10) == 0);
    int last = 0;
    for (int i = 0; i <= 10000; ++i) {
        const int level = antialiasing::FromSlider(i / 10000.0f);
        CHECK(level >= last);
        last = level;
    }
    if (argc > 1) {
        SoundEvents reference;
        std::ifstream f(argv[1], std::ios::binary);
        CHECK(f.good());
        const std::string text{std::istreambuf_iterator<char>(f), {}};
        Load(reference, text);
        CHECK(reference.BlockCount() == 140);
        CHECK(reference.FindBlock("normal", "hit", s) && Close(s.volumeLo, 0.27f) && Close(s.pitchLo, 0.5f));
        CHECK(reference.FindBlock("metal", "hit", s) && Close(s.pitchLo, 0.75f) && Close(s.volumeLo, 0.3f));
        CHECK(reference.FindBlock("metal", "step", s) && Close(s.pitchLo, 1.5f) && Close(s.volumeLo, 0.35f));
        CHECK(reference.FindBlock("amethyst_cluster", "hit", s) && Close(s.pitchLo, 0.5f) &&
              Close(s.pitchHi, 1.2f));
        CHECK(reference.FindBlock("bamboo_sapling", "hit", s) && !s.Valid());
        CHECK(reference.FindBlock("copper_chest", "break", s) && s.sound == "dig.copper");
        CHECK(reference.FindEntity("cat", "ambient", s, true) && s.sound == "mob.baby_cat.ambient" &&
              Close(s.pitchLo, 0.5f));
        CHECK(reference.FindEntity("horse", "step", s, false, "wood") && s.sound == "mob.horse.wood" &&
              Close(s.volumeLo, 0.45f));
        CHECK(reference.FindIndividual("explode") && Close(reference.FindIndividual("explode")->volumeLo, 4));
    }
    std::cout << checks << " sound-pack, mix and AA-setting checks passed\n";
}
