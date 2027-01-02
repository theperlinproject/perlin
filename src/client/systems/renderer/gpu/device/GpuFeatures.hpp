#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <conduit/device.hpp>
#include "client/systems/renderer/gpu/terrain/OcclusionTuner.hpp"
#include "client/systems/renderer/gpu/terrain/TerrainCrossover.hpp"
#include "client/systems/renderer/gpu/device/DeviceTuner.hpp"

namespace perlin::gpu {

    // Only for display. Backend IDs in settings and cache keys stay stable.
    inline std::string RendererLabel(conduit::api backend, const conduit::device_caps& caps) {
        using conduit::api;
        const uint32_t v = caps.adapter.api_version;
        std::string label = conduit::api_name(backend);
        switch (backend) {
        case api::gles:
#ifdef __EMSCRIPTEN__
            return "WebGL 2.0";
#endif
            [[fallthrough]];
        case api::opengl:
        case api::vulkan:
            if (v)
                return label + " " + std::to_string((v >> 22) & 127) + "." +
                       std::to_string((v >> 12) & 1023) + "." + std::to_string(v & 4095);
            break;
        case api::d3d11:
        case api::d3d12:
            if (v)
                return label + " (FL " + std::to_string(v >> 12) + "_" + std::to_string((v >> 8) & 15) + ")";
            break;
        case api::metal:
            if (v > 1000 && v < 2000)
                return label + " (Apple" + std::to_string(v - 1000) + ")";
            if (v > 2000 && v < 3000)
                return label + " (Mac" + std::to_string(v - 2000) + ")";
            break;
        case api::webgpu:
            // Older browser implementations may expose only limits.
#ifdef __EMSCRIPTEN__
            if (v == 1)
                return label + " (core)";
#else
            if (v)
                return label + " (wgpu-native " + std::to_string(v >> 24) + "." +
                       std::to_string((v >> 16) & 255) + "." + std::to_string((v >> 8) & 255) + "." +
                       std::to_string(v & 255) + ")";
#endif
            if (!caps.limits.max_texture2d)
                break;
            return label + " (max 2D " + std::to_string(caps.limits.max_texture2d) + ")";
        default:
            return label;
        }
        return label + " (version unavailable)";
    }

    // Some D3D12 drivers advertise timestamp queries but never resolve
    // them. Stop starting trials after repeated invalid completed queries.
    // The existing occasional log sample can restore timing at any point.
    class TimestampHealth {
    public:
        void Observe(bool resolved) {
            if (resolved)
                misses = 0;
            else if (Available())
                ++misses;
        }
        bool Available() const {
            return misses < 8;
        }

    private:
        unsigned misses = 0;
    };

    // Whether a pixel shader can read the three corners of its triangle. Older versions of Conduit do not say.
    template<class Features>
    bool ReadsTriangleCorners(const Features& features) {
        if constexpr (requires { features.fragment_barycentric; })
            return features.fragment_barycentric;
        else
            return false;
    }

    class GpuFeatures {
    public:
        enum Feature : uint8_t { GpuCull, Occlusion, FaceCull, ShadowCull, EntityCull, GpuUi, kFeatureCount };
        enum class Level : uint8_t { Basic, MultiDraw, GpuDriven, GpuDrivenOcclusion };

        struct Profile {
            conduit::adapter_type type = conduit::adapter_type::unknown;
            conduit::api api = conduit::api::none;
            uint32_t vendor = 0;
            std::string name;
            bool gpuDriven = false;
            bool multiDraw = false;
            bool firstInstance = false;
            bool compute = true;
            int safeMode = 0;
        };

        static const char* Name(Feature f);
        static const char* LevelName(Level level);
        static bool Software(const Profile& p);
        static bool TileBased(const Profile& p);
        static Level Choose(const Profile& p, std::array<bool, kFeatureCount>& out);
        // On these the depth pyramid shares its memory with the terrain. Whether skipping hidden terrain
        // pays off differs from one scene to the next.
        static bool MeasuresOcclusion(const Profile& p);

        void Init(const conduit::adapter_info& adapter, const conduit::device_features& features,
                  const std::string& dataDir);
        bool On(Feature f) const {
            return state[f];
        }
        bool MeasuresOcclusion() const {
            return measuresOcclusion;
        }
        Level CurrentLevel() const {
            return level;
        }

        void GpuBegin(conduit::device& dev, conduit::command_list& list, uint32_t slot, uint32_t slots,
                      OcclusionSample sample = {}, TerrainTimingSample terrainSample = {},
                      TunerSample tunerSample = {});
        void GpuEnd(conduit::command_list& list, double cpuMs = -1, bool repeat = false);
        void Mark(conduit::command_list& list, const char* label);
        void Release(conduit::device& dev);
        void TimeEveryFrame(bool on, bool details = true) {
            everyFrame = on;
            detailed = details;
        }
        double LastGpuMs() const {
            return lastGpuMs;
        }
        // A frame that is only timed for the log. Nothing else sees its time.
        void TimeForLog(bool on) {
            forLog = on;
        }
        // The average of those frames since the last call, negative without any.
        double TakeLogGpuMs() {
            const double ms = logFrames ? logMs / logFrames : -1.0;
            logMs = 0;
            logFrames = 0;
            return ms;
        }
        // Independent of the frame generator's timing consumer. Never
        // present an interpolated frame or a reused timestamp as headroom.
        double TakeRaySample() {
            const double ms = raySampleMs;
            raySampleMs = -1.0;
            return ms;
        }
        double TakeGpuSample(bool repeat = false) {
            double& value = repeat ? repeatSampleMs : peakSampleMs;
            const double ms = value;
            value = -1.0;
            return ms;
        }
        bool TimingActive() const {
            return frameTimed;
        }
        bool TimingAvailable() const {
            return timestamps.Available();
        }
        OcclusionTiming TakeOcclusionTiming() {
            auto t = occlusionTiming;
            occlusionTiming = {};
            return t;
        }
        TerrainTiming TakeTerrainTiming() {
            auto t = terrainTiming;
            terrainTiming = {};
            return t;
        }
        struct TunerTiming {
            TunerSample sample{};
            double ms = -1;
        };
        TunerTiming TakeTunerTiming() {
            auto t = tunerTiming;
            tunerTiming = {};
            return t;
        }

    private:
        void ApplyEnvironment();

        std::array<bool, kFeatureCount> state{};
        bool measuresOcclusion = false;
        Level level = Level::Basic;

        TimestampHealth timestamps;
        conduit::query_set_handle queries;
        std::vector<conduit::buffer_handle> readback;
        struct Pending {
            bool repeat = false;
            bool valid = false;
            bool forLog = false;
            uint32_t used = 2;
            OcclusionSample sample{};
            TerrainTimingSample terrainSample{};
            TunerSample tunerSample{};
            double cpuMs = -1;
            std::vector<const char*> labels;
        };
        static constexpr uint32_t kQueriesPerSlot = 256;
        uint32_t used = 0;
        std::vector<const char*> frameLabels;
        std::vector<std::pair<const char*, double>> passTotals;
        int passFrames = 0;
        void AddPass(const char* label, double ms);
        std::vector<Pending> pending;
        uint32_t curSlot = 0;
        bool frameTimed = false;
        OcclusionSample frameSample{};
        OcclusionTiming occlusionTiming{};
        TerrainTimingSample terrainFrameSample{};
        TerrainTiming terrainTiming{};
        TunerSample tunerFrameSample{};
        TunerTiming tunerTiming{};
        bool everyFrame = false, detailed = false, forLog = false;
        double logMs = 0;
        int logFrames = 0;
        double raySampleMs = -1.0;
        double lastGpuMs = -1.0, peakSampleMs = -1.0, repeatSampleMs = -1.0;
        double period = 1.0;
    };

}
