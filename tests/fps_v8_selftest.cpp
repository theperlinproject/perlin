#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <random>
// Model the original and hoisted voice-gain calculations, including fades
// that finish mid-callback. No platform/audio libraries required.
int main() {
    std::mt19937 rng(20261202);
    auto randomGain = [&] {
        return static_cast<float>(rng() % 30001) / 10000.0f;
    };
    uint64_t samples = 0;
    for (int i = 0; i < 10000; ++i) {
        const float start = randomGain(), target = randomGain(), category = randomGain(),
                    attenuation = randomGain();
        const double total = 0.5 + (rng() % 24000) / 10.0;
        double remaining = i % 3 ? total : 0.0;
        float volume = start;
        float cached = std::clamp(volume * category, 0.0f, 1.0f) * attenuation;
        for (int j = 0; j < 1024; ++j) {
            if (remaining > 0.0) {
                remaining -= 1.0;
                const double fraction = std::clamp(1.0 - remaining / total, 0.0, 1.0);
                volume = static_cast<float>(start + (static_cast<double>(target) - start) * fraction);
                cached = std::clamp(volume * category, 0.0f, 1.0f) * attenuation;
            }
            const float previous = std::clamp(volume * category, 0.0f, 1.0f) * attenuation;
            const float fade = randomGain(), sample = randomGain(), pan = randomGain();
            const float a = sample * (previous * fade) * pan, b = sample * (cached * fade) * pan;
            assert(std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b));
            ++samples;
        }
    }
    std::cout << samples << " gain-hoisting sample comparisons passed\n";
}
