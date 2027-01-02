#pragma once
// Per-device runtime selection between equivalent render paths.
//
// Each tunable is a choice between two paths that produce the same image
// (for example a terrain depth prepass or not). Which one is faster depends
// on the GPU, driver and resolution, so instead of guessing or asking the
// user to set an environment variable, the renderer measures both on the
// player's own device and keeps the winner.
//
// A trial interleaves the two paths in ABBA blocks while the view is roughly
// stable, so slow drift in scene cost cancels out. Each block skips its first
// frames (pipeline and cache warmup) and uses the median of the rest. A path
// replaces the default only if both A/B pairs favour it by a clear margin, in
// two separate trials. Results are stored per device, API, driver and
// resolution bucket and reused on the next launch; a stored result is checked
// again once per session after a long stable period.
//
// Only one trial runs at a time and only on frames the caller marks as
// measurable, so it never overlaps the existing occlusion or CPU/GPU culling
// trials. No GPU waits are added: timings arrive when a frame slot recycles.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>

namespace perlin::gpu {
    enum class Tunable : uint8_t { TerrainPrepass, TerrainReplay, HudIndirect, EntityCompute, Count };

    inline const char* TunableName(Tunable t) {
        switch (t) {
        case Tunable::TerrainPrepass:
            return "terrain-prepass";
        case Tunable::TerrainReplay:
            return "terrain-replay";
        case Tunable::HudIndirect:
            return "hud-indirect";
        case Tunable::EntityCompute:
            return "entity-compute";
        default:
            return "?";
        }
    }

    struct TunerSample {
        uint64_t generation = 0;
        uint32_t index = 0;
        explicit operator bool() const {
            return generation != 0;
        }
    };

    class DeviceTuner {
    public:
        static constexpr uint32_t kTunables = static_cast<uint32_t>(Tunable::Count);
        static constexpr uint32_t kWarmup = 2, kMeasured = 3, kBlock = kWarmup + kMeasured, kBlocks = 4;
        static constexpr uint32_t kStableFrames = 30;    // stable view before a trial starts
        static constexpr uint32_t kRetryFrames = 240;    // after an aborted/inconclusive trial
        static constexpr uint32_t kRecheckFrames = 7200; // re-validate a stored result once per session
        static constexpr uint32_t kMaxLateFrames = 120;  // abandon a trial whose readbacks never arrive

        // `device` identifies the GPU+API+driver; `bucket` the resolution class.
        void SetDevice(std::string device) {
            if (device == deviceKey)
                return;
            deviceKey = std::move(device);
            for (auto& k : knobs)
                k = Knob{};
            AbortTrial();
        }
        void SetBucket(uint32_t bucket) {
            if (bucket == resolutionBucket)
                return;
            // Persist this class in the in-memory cache before switching views.
            if (dirty) {
                Save();
                dirty = true;
            }
            resolutionBucket = bucket;
            stable = 0;
            for (auto& k : knobs) {
                k.decided = false;
                k.wins = 0;
                k.losses = 0;
                k.checked = false;
            }
            ApplyStored();
            AbortTrial();
        }

        // Called once per frame, before Choose. `sceneKey` should change when the
        // view changes enough that timings are no longer comparable; `canMeasure`
        // is false when timestamps are unavailable or another trial is running.
        void BeginFrame(uint64_t sceneKey, bool canMeasure) {
            sample = {};
            ++frame;
            if (sceneKey != scene || !canMeasure) {
                scene = sceneKey;
                stable = 0;
                if (trial >= 0)
                    AbortTrial();
                if (!canMeasure)
                    return;
            } else {
                ++stable;
            }
            if (trial >= 0 && frame - trialStart > kBlocks * kBlock + kMaxLateFrames)
                AbortTrial();
        }

        // Path for `t` on this frame. An unsupported alternative is always off,
        // even when it is the preferred default or a previously stored winner.
        // `fallback` is the preferred initial choice only on supported frames.
        bool Choose(Tunable t, bool supported, bool fallback) {
            const auto i = static_cast<size_t>(t);
            Knob& k = knobs[i];
            k.supported = supported;
            k.fallback = supported && fallback;
            if (!supported) {
                if (trial == static_cast<int>(i))
                    AbortTrial();
                return false;
            }
            if (trial == static_cast<int>(i)) {
                if (step < kBlocks * kBlock) {
                    const uint32_t n = step++;
                    const uint32_t block = n / kBlock, within = n % kBlock;
                    if (within >= kWarmup)
                        sample = {generation, block * kMeasured + (within - kWarmup)};
                    // ABBA: blocks 0 and 3 run the current choice, 1 and 2 the other.
                    const bool current = Current(k);
                    return (block == 0 || block == 3) ? current : !current;
                }
                return Current(k);
            }
            if (trial < 0 && stable >= kStableFrames && frame >= nextTrial && Wants(k)) {
                trial = static_cast<int>(i);
                trialStart = frame;
                step = 0;
                received = 0;
                prep.fill(0);
                ++generation;
                if (!generation)
                    ++generation;
                return Choose(t, supported, fallback);
            }
            return Current(k);
        }

        TunerSample Sample() const {
            return sample;
        }
        bool TrialActive() const {
            return trial >= 0;
        }

        bool Testing(Tunable knob) const {
            return trial == static_cast<int>(knob);
        }
        // The timestamp arrives later. Charge CPU preparation to its own
        // sample so moving work off the GPU cannot appear to be free.
        void SetEntityPrep(TunerSample s, double ms) {
            if (Testing(Tunable::EntityCompute) && s && s.generation == generation &&
                s.index < prep.size() && ms >= 0 && std::isfinite(ms))
                prep[s.index] = ms;
        }

        // Returns true when this observation completed a decision (for logging).
        bool Observe(TunerSample s, double ms) {
            if (trial < 0 || s.generation != generation || s.index >= times.size() || !std::isfinite(ms) ||
                ms <= 0 || (received & (1u << s.index)))
                return false;
            times[s.index] = ms + prep[s.index];
            received |= 1u << s.index;
            if (received != (1u << times.size()) - 1u)
                return false;
            Knob& k = knobs[static_cast<size_t>(trial)];
            const double a0 = Median(0), b0 = Median(1), b1 = Median(2), a1 = Median(3);
            const double a = (a0 + a1) / 2, b = (b0 + b1) / 2;
            const double margin = std::max(0.05, a * 0.02);
            const bool otherWins = b0 < a0 && b1 < a1 && a - b >= margin;
            const bool currentWins = a0 <= b0 && a1 <= b1;
            lastA = a;
            lastB = b;
            lastKnob = static_cast<Tunable>(trial);
            bool decided = false;
            if (otherWins) {
                // Two trials must agree before switching away from the current path.
                if (++k.wins >= 2) {
                    k.value = !Current(k);
                    k.decided = true;
                    k.wins = k.losses = 0;
                    dirty = decided = true;
                }
            } else if (currentWins) {
                if (++k.losses >= 2 || k.decided) {
                    if (!k.decided) {
                        k.value = Current(k);
                        k.decided = true;
                        dirty = true;
                    }
                    k.wins = k.losses = 0;
                    decided = true;
                }
            }
            if (decided)
                k.checked = true;
            trial = -1;
            nextTrial = frame + (decided ? kRetryFrames : kRetryFrames / 4);
            return decided;
        }

        bool Value(Tunable t) const {
            const auto& k = knobs[static_cast<size_t>(t)];
            return k.supported && Current(k);
        }
        bool Decided(Tunable t) const {
            return knobs[static_cast<size_t>(t)].decided;
        }
        double LastCurrentMs() const {
            return lastA;
        }
        double LastOtherMs() const {
            return lastB;
        }
        Tunable LastKnob() const {
            return lastKnob;
        }

        // Persistence: one line per decision, "device|bucket|knob=0/1".
        // Decisions for other devices in the same file are preserved.
        void Load(std::string_view text) {
            stored.assign(text);
            ApplyStored();
        }
        std::string Save() {
            dirty = false;
            std::istringstream in(stored);
            std::ostringstream out;
            std::string line;
            const std::string own = deviceKey + "|" + std::to_string(resolutionBucket) + "|";
            while (std::getline(in, line))
                if (!line.empty() && line.rfind(own, 0) != 0)
                    out << line << '\n';
            for (uint32_t i = 0; i < kTunables; i++)
                if (knobs[i].decided)
                    out << own << TunableName(static_cast<Tunable>(i)) << '=' << (knobs[i].value ? 1 : 0)
                        << '\n';
            stored = out.str();
            return stored;
        }
        bool Dirty() const {
            return dirty;
        }

        static uint32_t BucketFor(uint32_t w, uint32_t h) {
            // Pixel-count classes: costs that depend on overdraw scale with area.
            const uint64_t px = uint64_t{w} * h;
            uint32_t b = 0;
            for (uint64_t edge = 640ull * 360; px > edge && b < 15; edge *= 2)
                ++b;
            // Similar pixel counts can expose very different geometry/overdraw on
            // 21:9 and 32:9 displays. Keep independent measured choices.
            if (h && uint64_t{w} >= uint64_t{h} * 3)
                b |= 32u;
            else if (h && uint64_t{w} * 10 >= uint64_t{h} * 21)
                b |= 16u;
            return b;
        }

    private:
        struct Knob {
            bool supported = false, fallback = false, decided = false, value = false, checked = false;
            uint32_t wins = 0, losses = 0;
        };
        static bool Current(const Knob& k) {
            return k.decided ? k.value : k.fallback;
        }
        bool Wants(const Knob& k) const {
            if (!k.decided)
                return true;
            return !k.checked && frame >= kRecheckFrames; // stored result: check once per session
        }
        double Median(uint32_t block) const {
            std::array<double, kMeasured> v{};
            for (uint32_t i = 0; i < kMeasured; i++)
                v[i] = times[block * kMeasured + i];
            std::sort(v.begin(), v.end());
            return v[kMeasured / 2];
        }
        void AbortTrial() {
            if (trial >= 0)
                nextTrial = frame + kRetryFrames / 4;
            trial = -1;
            step = 0;
            received = 0;
            sample = {};
        }
        void ApplyStored() {
            std::istringstream in(stored);
            std::string line;
            const std::string own = deviceKey + "|" + std::to_string(resolutionBucket) + "|";
            while (std::getline(in, line)) {
                if (line.rfind(own, 0) != 0)
                    continue;
                const auto eq = line.find('=');
                if (eq == std::string::npos)
                    continue;
                const std::string name = line.substr(own.size(), eq - own.size());
                for (uint32_t i = 0; i < kTunables; i++)
                    if (name == TunableName(static_cast<Tunable>(i))) {
                        knobs[i].decided = true;
                        knobs[i].value = line.compare(eq + 1, 1, "1") == 0;
                        knobs[i].checked = false;
                    }
            }
        }

        std::array<Knob, kTunables> knobs{};
        std::array<double, kBlocks * kMeasured> times{}, prep{};
        std::string deviceKey, stored;
        uint32_t resolutionBucket = 0;
        uint64_t scene = 0, frame = 0, trialStart = 0, nextTrial = 0, generation = 0;
        uint32_t stable = 0, step = 0, received = 0;
        int trial = -1;
        bool dirty = false;
        TunerSample sample{};
        double lastA = -1, lastB = -1;
        Tunable lastKnob = Tunable::Count;
    };
}
