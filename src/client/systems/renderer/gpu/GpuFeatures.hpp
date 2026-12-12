#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <conduit/device.hpp>
#include "client/systems/renderer/gpu/OcclusionTuner.hpp"
#include "client/systems/renderer/gpu/TerrainCrossover.hpp"
#include "client/systems/renderer/gpu/DeviceTuner.hpp"

namespace perlin::gpu {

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

        void Init(const conduit::adapter_info& adapter, const conduit::device_features& features,
                  const std::string& dataDir);
        bool On(Feature f) const {
            return state[f];
        }
        Level CurrentLevel() const {
            return level;
        }

        void GpuBegin(conduit::device& dev, conduit::command_list& list, uint32_t slot, uint32_t slots,
                      OcclusionSample sample = {}, TerrainTimingSample terrainSample = {},
                      TunerSample tunerSample = {});
        void GpuEnd(conduit::command_list& list, double cpuMs = -1);
        void Mark(conduit::command_list& list, const char* label);
        void Release(conduit::device& dev);
        void TimeEveryFrame(bool on, bool details = true) {
            everyFrame = on;
            detailed = details;
        }
        double LastGpuMs() const {
            return lastGpuMs;
        }
        double TakeGpuSample() {
            const double ms = peakSampleMs;
            peakSampleMs = -1.0;
            return ms;
        }
        bool TimingActive() const {
            return frameTimed;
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
        Level level = Level::Basic;

        conduit::query_set_handle queries;
        std::vector<conduit::buffer_handle> readback;
        struct Pending {
            bool valid = false;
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
        bool everyFrame = false, detailed = false;
        double lastGpuMs = -1.0, peakSampleMs = -1.0;
        double period = 1.0;
    };

}
