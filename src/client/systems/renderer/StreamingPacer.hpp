#pragma once
// Learns how much chunk-mesh upload work a frame can absorb on this machine.
//
// The renderer gives chunk uploads a slice of the frame time. Whether that
// slice causes visible hitches depends on the CPU, driver and GPU, so the
// slice is scaled by a factor learned from the frames themselves:
//  - frames that uploaded meshes are compared with a running baseline of
//    frames that did not;
//  - a clear spike (both relative and absolute) after uploading shrinks the
//    factor multiplicatively, so a burst of streaming backs off quickly;
//  - a run of smooth upload frames while work is still queued grows it
//    slowly back, so streaming speed recovers when the machine has headroom.
// Purely CPU-side; no settings or environment variables involved.

#include <algorithm>
#include <cstdint>

namespace perlin {
    class StreamingPacer {
    public:
        static constexpr double kMin = 0.25, kMax = 2.0;

        // `frameMs`: duration of the frame that just finished. `uploaded`:
        // whether that frame uploaded meshes. `backlog`: uploads still waiting.
        void Observe(double frameMs, bool uploaded, bool backlog) {
            if (!(frameMs > 0.0) || frameMs > 250.0)
                return; // pauses, loading screens
            if (!uploaded) {
                baseline = baselineValid ? baseline * 0.95 + frameMs * 0.05 : frameMs;
                baselineValid = true;
                return;
            }
            if (!baselineValid)
                return;
            const bool spike = frameMs > baseline * 1.25 && frameMs - baseline > 1.0;
            if (spike) {
                scale = std::max(kMin, scale * 0.7);
                smooth = 0;
                ++spikes;
                return;
            }
            if (frameMs <= baseline * 1.10 && backlog && ++smooth >= 30) {
                scale = std::min(kMax, scale + 0.05);
                smooth = 0;
            }
        }
        double Scale() const {
            return scale;
        }
        double BaselineMs() const {
            return baselineValid ? baseline : 0.0;
        }
        uint32_t Spikes() const {
            return spikes;
        }
        void Reset() {
            *this = StreamingPacer{};
        }

    private:
        double scale = 1.0, baseline = 0.0;
        bool baselineValid = false;
        uint32_t smooth = 0, spikes = 0;
    };
}
