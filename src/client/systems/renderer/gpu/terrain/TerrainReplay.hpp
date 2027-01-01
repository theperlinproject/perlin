#pragma once

#include <array>
#include <bit>
#include <cstdint>

namespace perlin::gpu {
    // Opaque stock terrain only. The color and depth images are a pair and
    // remain unusable until the frame containing both writes is submitted.
    class TerrainReplay {
    public:
        enum class Action { Draw, Capture, Replay };

        // Large Metal views already have a separate visibility probe and
        // lighting cache. Smaller views must earn the extra resolve by timing it.
        static constexpr uint32_t metalProbeChunks = 512;
        static constexpr bool CanTimeMetal(uint64_t chunks, uint64_t pixels, bool timer) {
            return timer && chunks >= 128 && chunks < metalProbeChunks && pixels <= chunks * 16384;
        }
        struct Scene {
            std::array<float, 16> projection{};
            std::array<float, 3> camera{}, cameraRest{};
            std::array<float, 24> planes{};
            uint64_t mesh = 0, cave = 0;
            int radius = 0;
            bool cavesEnabled = false;
            bool SameView(const Scene& other) const {
                return camera == other.camera && cameraRest == other.cameraRest &&
                       projection == other.projection && planes == other.planes && radius == other.radius &&
                       cavesEnabled == other.cavesEnabled;
            }
        };
        struct Lighting {
            uint64_t atlas = 0, lightmap = 0;
            std::array<float, 8> fog{};
            bool operator==(const Lighting&) const = default;
        };

        const char* Change(const Scene& scene, const Lighting& lighting) const {
            if (!scene.SameView(scene_))
                return "view";
            if (scene.mesh != scene_.mesh || scene.cave != scene_.cave)
                return "geometry";
            if (lighting.atlas != lighting_.atlas)
                return "atlas";
            if (lighting.lightmap != lighting_.lightmap)
                return "lightmap";
            return lighting.fog != lighting_.fog ? "fog" : "none";
        }

        Action Select(const Scene& scene, const Lighting& lighting) {
            // Only a changed view needs a fresh camera warmup. Treat mesh
            // and visibility updates like lighting ticks: discard the pixels
            // immediately but keep the view history while standing still.
            const bool geometry = scene.mesh != scene_.mesh || scene.cave != scene_.cave;
            if (!scene.SameView(scene_)) {
                scene_ = scene;
                Invalidate();
            }
            if (geometry || lighting != lighting_) {
                scene_.mesh = scene.mesh;
                scene_.cave = scene.cave;
                lighting_ = lighting;
                // Remember the measured interval between animation ticks.
                // Capture the new tick immediately when previous ticks lasted
                // long enough. Never capture every third frame at 60 Hz
                // just before a 20 Hz texture change invalidates it again.
                periodic_ = unchanged_ == minInterval;
                unchanged_ = 0;
                ready_ = pending_ = false;
            }
            if (unchanged_ < minInterval)
                ++unchanged_;
            if (stable_ < warmup) {
                ++stable_;
                return Action::Draw;
            }
            if (ready_)
                return Action::Replay;
            return CanCapture() ? Action::Capture : Action::Draw;
        }

        void Invalidate() {
            stable_ = unchanged_ = 0;
            slowSubmits_ = slowRetirements_ = recentReplays_ = 0;
            slotsRemaining_ = 0;
            ready_ = pending_ = periodic_ = isolated_ = false;
        }
        bool CanCapture() const {
            return Stable() && !ready_ && !pending_;
        }
        bool Stable() const {
            return stable_ == warmup && (periodic_ || unchanged_ == minInterval);
        }
        void Captured() {
            pending_ = true;
            slotsRemaining_ = 0;
        }
        bool CapturePending() const {
            return pending_;
        }
        // An infrequent indirect submission can block on the driver even
        // when replay is cheap. Require three stalls in the last 64 captures
        // before switching selection for this view. A camera move resets it.
        void ObserveGpuSubmit(double ms, unsigned slots = 0) {
            if (!pending_)
                return;
            slowSubmits_ = (slowSubmits_ << 1) | static_cast<uint64_t>(ms >= stallMs);
            slowRetirements_ <<= 1;
            slotsRemaining_ = slots;
        }
        bool WaitingForCapture() const {
            return ready_ && slotsRemaining_ != 0;
        }
        // The driver can wait for an indirect draw at the following submit
        // or when reusing its frame slot. Count either only once per refresh.
        void ObserveReplay(double acquireMs, double submitMs) {
            if (!WaitingForCapture())
                return;
            --slotsRemaining_;
            // Both waits are on the same thread. Even a single missed 240 Hz
            // frame is costly here, since this frame draws only the cached view.
            if (acquireMs + submitMs >= 1000.0 / 240.0)
                slowRetirements_ |= 1;
        }
        bool PreferCpuRefresh() const {
            if (stable_ < warmup || ready_ || pending_)
                return false;
            // Atlas, light and geometry revisions can arrive on adjacent frames.
            // Keep the measured path through the short redraws before recapture,
            // but stop as soon as the view moves or reuse becomes infrequent.
            const bool blocked = std::popcount(slowSubmits_) >= 3;
            return (blocked && CanCapture()) ||
                   (isolated_ && (blocked || std::popcount(slowRetirements_) >= 3));
        }
        void EndFrame(bool submitted) {
            recentReplays_ = (recentReplays_ << 1) | static_cast<uint64_t>(ready_);
            // A burst of redraws can straddle the reuse threshold. Require
            // four more misses to leave the CPU path than to enter it, so
            // adjacent updates do not keep restarting indirect submissions.
            if (slowSubmits_ || slowRetirements_)
                isolated_ = std::popcount(recentReplays_) >= (isolated_ ? 52 : 56);
            else
                isolated_ = false;
            if (!submitted)
                Invalidate();
            else if (pending_)
                ready_ = true;
            pending_ = false;
        }

    private:
        static constexpr unsigned warmup = 12;
        static constexpr unsigned minInterval = 4;
        static constexpr double stallMs = 6.0;
        Scene scene_{};
        Lighting lighting_{};
        uint64_t slowSubmits_ = 0, slowRetirements_ = 0, recentReplays_ = 0;
        unsigned slotsRemaining_ = 0;
        unsigned stable_ = 0, unchanged_ = 0;
        bool ready_ = false, pending_ = false, periodic_ = false, isolated_ = false;
    };
}
