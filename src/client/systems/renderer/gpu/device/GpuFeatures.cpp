#include "client/systems/renderer/gpu/device/GpuFeatures.hpp"
#include "client/systems/renderer/gpu/device/DeviceRecovery.hpp"

#include "util/Log.hpp"
#include "util/Strings.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace perlin::gpu {

    struct FeatureSetting {
        const char* name;
        const char* enable;
        const char* disable;
    };

    static constexpr FeatureSetting settings[] = {
        {"gpu_cull", "PERLIN_GPU_CULL", "PERLIN_NO_GPU_CULL"},
        {"occlusion", "PERLIN_OCCLUSION", "PERLIN_NO_OCCLUSION"},
        {"face_cull", "PERLIN_FACE_CULL", "PERLIN_NO_FACE_CULL"},
        {"shadow_cull", "PERLIN_GPU_SHADOW_CULL", "PERLIN_NO_GPU_SHADOW_CULL"},
        {"entity_cull", "PERLIN_GPU_ENTITY_CULL", "PERLIN_NO_GPU_ENTITY_CULL"},
        {"gpu_ui", "PERLIN_GPU_UI", "PERLIN_NO_GPU_UI"},
    };
    static_assert(std::size(settings) == GpuFeatures::kFeatureCount);

    static bool envSet(const char* name) {
        const char* value = std::getenv(name);
        return value && *value && std::strcmp(value, "0") != 0;
    }

    const char* GpuFeatures::Name(Feature f) {
        return settings[f].name;
    }

    const char* GpuFeatures::LevelName(Level level) {
        switch (level) {
        case Level::Basic:
            return "basic";
        case Level::MultiDraw:
            return "multi-draw";
        case Level::GpuDriven:
            return "gpu-driven";
        case Level::GpuDrivenOcclusion:
            return "gpu-driven with occlusion culling";
        }
        return "basic";
    }

    bool GpuFeatures::Software(const Profile& p) {
        if (p.type == conduit::adapter_type::cpu)
            return true;
        return str::ContainsAny(str::Lower(p.name), {"llvmpipe", "lavapipe", "softpipe", "swiftshader",
                                                     "microsoft basic render", "warp"});
    }

    bool GpuFeatures::TileBased(const Profile& p) {
        switch (p.vendor) {
        case 0x13B5:
        case 0x5143:
        case 0x1010:
        case 0x144D:
        case 0x106B:
            return true;
        default:
            break;
        }
        return p.api == conduit::api::metal || (p.api == conduit::api::gles || p.api == conduit::api::opengl);
    }

    static bool IntelShared(const GpuFeatures::Profile& p) {
        return p.vendor == 0x8086 && p.type == conduit::adapter_type::integrated;
    }

    static bool AppleVulkan(const GpuFeatures::Profile& p) {
        return p.vendor == 0x106B && p.api == conduit::api::vulkan;
    }

    GpuFeatures::Level GpuFeatures::Choose(const Profile& p, std::array<bool, kFeatureCount>& out) {
        out.fill(false);
        const bool tileBased = TileBased(p);
        const bool software = Software(p);
        const bool driven = p.gpuDriven && p.compute && p.multiDraw && p.safeMode == 0;
        // Hidden pixels are free on a tile-based GPU, hidden corners are not. On Apple's desktop chips
        // culling the terrain first takes a third off its pass at 16 chunks (measured on an M5).
        if (AppleVulkan(p) && driven && !software) {
            out[GpuCull] = out[FaceCull] = out[Occlusion] = true;
            return Level::GpuDrivenOcclusion;
        }
        if (tileBased && !software)
            return Level::Basic;
        out[GpuUi] =
            p.multiDraw && p.firstInstance && p.safeMode < 2 && !ConservativeD3D12(p.api, p.safeMode);
        if (!driven)
            return out[GpuUi] ? Level::MultiDraw : Level::Basic;
        out[GpuCull] = true;
        out[FaceCull] = true;
        out[ShadowCull] = true;
        out[EntityCull] = p.firstInstance && !software;
        const bool desktop = p.type == conduit::adapter_type::discrete ||
                             (p.type == conduit::adapter_type::integrated && !tileBased);
        // Keep face, entity and indirect culling. Explicit overrides still apply.
        out[Occlusion] = desktop && !software && !tileBased && !IntelShared(p);
        return out[Occlusion] ? Level::GpuDrivenOcclusion : Level::GpuDriven;
    }

    bool GpuFeatures::MeasuresOcclusion(const Profile& p) {
        std::array<bool, kFeatureCount> on;
        return IntelShared(p) && !Software(p) && Choose(p, on) == Level::GpuDriven;
    }

    void GpuFeatures::ApplyEnvironment() {
        for (int f = 0; f < kFeatureCount; f++) {
            if (envSet(settings[f].disable))
                state[f] = false;
            else if (envSet(settings[f].enable))
                state[f] = true;
        }
    }

    void GpuFeatures::Init(const conduit::adapter_info& adapter, const conduit::device_features& features,
                           const std::string& dataDir) {
        Profile p;
        p.type = adapter.type;
        p.api = adapter.api;
        p.vendor = adapter.vendor_id;
        p.name = adapter.name;
        p.gpuDriven = features.gpu_driven || (features.multi_draw_indirect && features.draw_indirect_count);
        p.multiDraw = features.multi_draw_indirect;
        p.compute = features.compute_dispatch && features.indexed_indirect;
        p.firstInstance = features.draw_indirect_first_instance;
        {
            const int hangs = CountedResets(dataDir);
            if (hangs > 0 && !envSet("PERLIN_GPU_RESET")) {
                SafeModeLevel() = hangs;
                p.safeMode = hangs;
            }
        }
        level = Choose(p, state);
        ApplyEnvironment();
        measuresOcclusion = MeasuresOcclusion(p) && !state[Occlusion] && !envSet(settings[Occlusion].disable);
        std::string summary;
        for (int f = 0; f < kFeatureCount; f++)
            summary.append(" ").append(settings[f].name).append(state[f] ? "=on" : "=off");
        Log("render", "feature level: {} on {}{}{}", LevelName(level), adapter.name,
            p.safeMode ? " (safe mode after a graphics driver reset)" : "", summary);
        if (state[Occlusion] && p.type == conduit::adapter_type::integrated)
            Log("render", "occlusion culling eligible; adaptive workload threshold on shared-memory GPU");
        else if (measuresOcclusion)
            Log("render", "occlusion culling is measured first on this GPU");
    }

    void GpuFeatures::GpuBegin(conduit::device& dev, conduit::command_list& list, uint32_t slot,
                               uint32_t slots, OcclusionSample sample, TerrainTimingSample terrainSample,
                               TunerSample tunerSample) {
        frameTimed = false;
        frameSample = sample;
        terrainFrameSample = terrainSample;
        tunerFrameSample = tunerSample;
        if ((!everyFrame && !forLog && !queries) || !dev.caps().features.timestamp_queries)
            return;
        slots = std::max(1u, slots);
        if (!queries) {
            conduit::query_set_desc qd;
            qd.count = kQueriesPerSlot * slots;
            qd.name = "gpu pass times";
            queries = dev.create_query_set(qd);
            if (!queries)
                return;
            readback.assign(slots, {});
            pending.assign(slots, {});
            for (auto& b : readback) {
                conduit::buffer_desc bd;
                bd.size = kQueriesPerSlot * sizeof(uint64_t);
                bd.usage = conduit::buffer_usage::copy_dst;
                bd.memory = conduit::memory_class::readback;
                bd.name = "gpu pass times";
                b = dev.create_buffer(bd);
            }
            if (std::any_of(readback.begin(), readback.end(), [](auto b) {
                    return !b;
                })) {
                Release(dev);
                return;
            }
            period = dev.timestamp_period_ns();
        }
        curSlot = slot % static_cast<uint32_t>(readback.size());
        Pending& p = pending[curSlot];
        if (p.valid && readback[curSlot]) {
            bool resolved = false;
            dev.invalidate(readback[curSlot], 0, kQueriesPerSlot * sizeof(uint64_t));
            if (const uint8_t* data = dev.map(readback[curSlot])) {
                uint64_t t[kQueriesPerSlot];
                std::memcpy(t, data, p.used * sizeof(uint64_t));
                const uint32_t last = p.used - 1;
                resolved = t[last] > t[0] && period > 0;
                if (resolved && p.forLog) {
                    logMs += static_cast<double>(t[last] - t[0]) * period * 1e-6;
                    logFrames++;
                } else if (resolved) {
                    lastGpuMs = static_cast<double>(t[last] - t[0]) * period * 1e-6;
                    if (!p.repeat)
                        raySampleMs = lastGpuMs;
                    auto& peak = p.repeat ? repeatSampleMs : peakSampleMs;
                    peak = std::max(peak, lastGpuMs);
                    if (p.sample)
                        occlusionTiming = {p.sample, lastGpuMs};
                    if (p.terrainSample)
                        terrainTiming = {p.terrainSample, p.cpuMs, lastGpuMs};
                    if (p.tunerSample)
                        tunerTiming = {p.tunerSample, lastGpuMs};
                    if (p.used > 2) {
                        AddPass("setup", static_cast<double>(t[1] - t[0]) * period * 1e-6);
                        for (uint32_t i = 1; i < last; i++)
                            if (t[i + 1] >= t[i])
                                AddPass(p.labels[i - 1],
                                        static_cast<double>(t[i + 1] - t[i]) * period * 1e-6);
                        if (++passFrames >= 240) {
                            std::string line =
                                "gpu ms:"; // graphics timeline; independent queue work is not additive
                            char buf[64];
                            for (const auto& [label, total] : passTotals) {
                                std::snprintf(buf, sizeof(buf), " %s=%.3f", label, total / passFrames);
                                line += buf;
                            }
                            Log("profile", "{}", line);
                            passTotals.clear();
                            passFrames = 0;
                        }
                    }
                }
            }
            if (dev.caps().adapter.api == conduit::api::d3d12) {
                timestamps.Observe(resolved);
                if (!TimingAvailable())
                    lastGpuMs = -1.0;
            }
        }
        p.valid = false;
        if (!forLog && (!everyFrame || !TimingAvailable()))
            return;
        list.write_timestamp(queries, curSlot * kQueriesPerSlot);
        used = 1;
        frameLabels.clear();
        frameTimed = true;
    }

    void GpuFeatures::AddPass(const char* label, double ms) {
        for (auto& [l, total] : passTotals)
            if (l == label || std::strcmp(l, label) == 0) {
                total += ms;
                return;
            }
        passTotals.emplace_back(label, ms);
    }

    void GpuFeatures::Mark(conduit::command_list& list, const char* label) {
        if (!frameTimed || !detailed || used + 1 >= kQueriesPerSlot)
            return;
        list.write_timestamp(queries, curSlot * kQueriesPerSlot + used);
        used++;
        frameLabels.push_back(label);
    }

    void GpuFeatures::GpuEnd(conduit::command_list& list, double cpuMs, bool repeat) {
        if (!frameTimed)
            return;
        list.write_timestamp(queries, curSlot * kQueriesPerSlot + used);
        used++;
        list.resolve_queries(queries, curSlot * kQueriesPerSlot, used, readback[curSlot], 0);
        Pending& p = pending[curSlot];
        p.valid = true;
        p.repeat = repeat;
        p.forLog = !everyFrame;
        p.used = used;
        p.labels.swap(frameLabels);
        p.sample = frameSample;
        p.terrainSample = terrainFrameSample;
        p.tunerSample = tunerFrameSample;
        p.cpuMs = cpuMs;
        frameTimed = false;
    }

    void GpuFeatures::Release(conduit::device& dev) {
        for (auto& b : readback)
            if (b)
                dev.destroy(b);
        readback.clear();
        pending.clear();
        if (queries)
            dev.destroy(queries);
        queries = {};
        timestamps = {};
        frameTimed = false;
        raySampleMs = lastGpuMs = peakSampleMs = repeatSampleMs = -1.0;
        frameSample = {};
        occlusionTiming = {};
        terrainFrameSample = {};
        terrainTiming = {};
        tunerFrameSample = {};
        tunerTiming = {};
    }

}
