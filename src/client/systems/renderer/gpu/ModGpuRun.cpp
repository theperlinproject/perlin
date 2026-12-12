#include "client/systems/renderer/gpu/ModGpuRun.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <chrono>

namespace perlin::gpu {
    using stream::Cmd;

    void ModGpu::UseBuffer(conduit::command_list& list, const std::string& plugin, uint32_t id, Buffer& b,
                           conduit::state want) {
        if (b.current == want) {
            if (want == conduit::state::shader_write)
                list.uav_barrier(b.handle);
            return;
        }
        const bool wantWrite = conduit::is_write_state(want);
        if (!wantWrite && b.current != conduit::state::undefined && !conduit::is_write_state(b.current) &&
            (static_cast<uint32_t>(b.current) & static_cast<uint32_t>(want)) == static_cast<uint32_t>(want))
            return;
        conduit::buffer_barrier bb;
        bb.buffer = b.handle;
        bb.before = b.current;
        bb.after = want;
        list.barrier(bb);
        b.current = want;
        if (!b.touched) {
            b.touched = true;
            touched.emplace_back(plugin, id);
        }
    }

    void ModGpu::RestoreBuffers(conduit::command_list& list) {
        for (const auto& [plugin, id] : touched) {
            const auto p = plugins.find(plugin);
            if (p == plugins.end())
                continue;
            const auto it = p->second.buffers.find(id);
            if (it == p->second.buffers.end())
                continue;
            it->second.touched = false;
            if (it->second.current == it->second.resting)
                continue;
            conduit::buffer_barrier bb;
            bb.buffer = it->second.handle;
            bb.before = it->second.current;
            bb.after = it->second.resting;
            list.barrier(bb);
            it->second.current = it->second.resting;
        }
        touched.clear();
    }

    void ModGpu::FlushWrites(conduit::command_list& list) {
        for (const PendingWrite& w : pending) {
            const auto p = plugins.find(w.plugin);
            if (p == plugins.end())
                continue;
            const auto it = p->second.buffers.find(w.id);
            if (it == p->second.buffers.end() || !w.bytes || w.offset + w.bytes->size() > it->second.size)
                continue;
            const RingSlice staging = gpu.Ring(w.bytes->size(), 16);
            if (!staging.data) {
                Report(w.plugin, "out of upload memory for a buffer write");
                continue;
            }
            std::memcpy(staging.data, w.bytes->data(), w.bytes->size());
            UseBuffer(list, w.plugin, w.id, it->second, conduit::state::copy_dst);
            list.copy_buffer(it->second.handle, w.offset, staging.buffer, staging.offset, w.bytes->size());
        }
        pending.clear();
    }

    void ModGpu::FlushReads(conduit::command_list& list) {
        for (PendingRead& r : reads) {
            if (r.copied)
                continue;
            const auto p = plugins.find(r.plugin);
            if (p == plugins.end())
                continue;
            const auto it = p->second.buffers.find(r.id);
            if (it == p->second.buffers.end())
                continue;
            UseBuffer(list, r.plugin, r.id, it->second, conduit::state::copy_src);
            list.copy_buffer(r.staging, 0, it->second.handle, r.offset, r.size);
            r.copied = true;
            r.issuedFrame = gpu.Dev().frame_number();
        }
    }

    void ModGpu::BeginProfile() {
        auto& dev = gpu.Dev();
        profileActive = hub.Profiling();
        profileSlot = nullptr;
        // The current frame slot has already been waited on by the renderer.
        if (profileSlots.empty() && profileActive && dev.caps().features.timestamp_queries)
            profileSlots.resize(gpu.Frames());
        if (profileSlots.empty() || gpu.FrameSlot() >= profileSlots.size())
            return;
        auto& slot = profileSlots[gpu.FrameSlot()];
        if (slot.pending && slot.readback) {
            const auto bytes = slot.marks.size() * 2 * sizeof(uint64_t);
            dev.invalidate(slot.readback, 0, bytes);
            if (auto* data = dev.map(slot.readback))
                for (size_t i = 0; i < slot.marks.size(); ++i) {
                    uint64_t t[2];
                    std::memcpy(t, data + i * sizeof(t), sizeof(t));
                    if (t[1] >= t[0]) {
                        ModProfile sample;
                        sample.epoch = slot.marks[i].epoch;
                        sample.gpuSamples = 1;
                        const double ns = double(t[1] - t[0]) * dev.timestamp_period_ns();
                        if (std::isfinite(ns) && ns >= 0 && ns < 1e15) {
                            sample.gpuNanos = static_cast<uint64_t>(ns);
                            hub.RecordProfile(slot.marks[i].plugin, sample);
                        }
                    }
                }
        }
        slot.pending = false;
        slot.marks.clear();
        if (!profileActive || !dev.caps().features.timestamp_queries)
            return;
        if (!slot.queries) {
            conduit::query_set_desc q;
            q.count = kProfileLayers * 2;
            q.name = "plugin layer timestamps";
            slot.queries = dev.create_query_set(q);
        }
        if (!slot.readback) {
            conduit::buffer_desc b;
            b.size = kProfileLayers * 2 * sizeof(uint64_t);
            b.usage = conduit::buffer_usage::copy_dst;
            b.memory = conduit::memory_class::readback;
            b.name = "plugin layer timestamps";
            slot.readback = dev.create_buffer(b);
        }
        if (slot.queries && slot.readback)
            profileSlot = &slot;
    }
    void ModGpu::ResolveProfile(conduit::command_list& list) {
        if (!profileSlot || profileSlot->marks.empty())
            return;
        list.resolve_queries(profileSlot->queries, 0, static_cast<uint32_t>(profileSlot->marks.size() * 2),
                             profileSlot->readback, 0);
        profileSlot->pending = true;
        profileSlot = nullptr;
    }

    void ModGpu::RunLayer(conduit::command_list& list, const ModLayer& layer, const Screen* screen) {
        if (!layer.stream)
            return;
        PluginResources& res = plugins[layer.plugin];
        const auto& cmds = layer.stream->commands;
        Run run(*this, res, layer, &list, screen);
        if (profileActive)
            run.profile.epoch = hub.Profile(layer.plugin).epoch;
        using Clock = std::chrono::steady_clock;
        const auto begin = run.profile.epoch ? Clock::now() : Clock::time_point{};
        const bool timed = run.profile.epoch && profileSlot && profileSlot->marks.size() < kProfileLayers;
        if (timed)
            list.write_timestamp(profileSlot->queries, static_cast<uint32_t>(profileSlot->marks.size() * 2));
        for (size_t i = 0; i < cmds.size(); i++) {
            if (cmds[i].op == Cmd::BeginPass)
                run.BeginPass(cmds[i], cmds, i);
            else if (cmds[i].op == Cmd::EndPass)
                run.EndPass();
            else if (!run.skip || (cmds[i].op != Cmd::Draw && cmds[i].op != Cmd::DrawIndexed &&
                                   cmds[i].op != Cmd::DrawIndexedIndirect))
                run.Exec(cmds[i]);
        }
        if (run.inPass) {
            run.Err("a pass was not closed with EndPass");
            if (!run.skip)
                list.end_rendering();
        }
        for (; run.labels; run.labels--)
            list.end_debug_label();
        if (timed) {
            list.write_timestamp(profileSlot->queries,
                                 static_cast<uint32_t>(profileSlot->marks.size() * 2 + 1));
            profileSlot->marks.push_back({layer.plugin, run.profile.epoch});
        }
        if (run.profile.epoch) {
            run.profile.recordedLayers = 1;
            run.profile.cpuRecordNanos =
                std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin).count();
            hub.RecordProfile(layer.plugin, run.profile);
        }
    }

    void ModGpu::Record(conduit::command_list& list, ModStage stage, const Screen* screen) {
        if (!started)
            return;
        if (stage == ModStage::Pre) {
            BeginProfile();
            FlushWrites(list);
        }
        const auto layers = hub.SnapshotLayers(stage);
        for (const ModLayer& layer : *layers)
            RunLayer(list, layer, screen);
        if (stage == ModStage::Overlay) {
            FlushReads(list);
            ResolveProfile(list);
        }
        RestoreBuffers(list);
    }
}
