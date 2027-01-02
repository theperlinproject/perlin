#include "client/systems/renderer/gpu/transfer/UploadRegions.hpp"
#include "client/systems/renderer/gpu/passes/UiTexturePolicy.hpp"
#include "render/UiPrimitives.hpp"
#include "client/systems/renderer/gpu/device/GpuCore.hpp"
#include "client/systems/renderer/gpu/device/DeviceRecovery.hpp"
#if defined(__ANDROID__)
#include "util/AndroidFramePacing.hpp"
#endif
#ifdef __APPLE__
#include "client/systems/renderer/gpu/device/MetalPresentation.hpp"
#endif
#include "util/GamePerformance.hpp"
#include "util/Env.hpp"
#include "util/GraphicsDebugger.hpp"
#include "util/FrameIdSet.hpp"
#include "client/systems/renderer/gpu/device/SubmissionPlanning.hpp"
#include "client/systems/renderer/gpu/transfer/StagingCopyRuns.hpp"
#include <filesystem>

#include "util/Log.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include <algorithm>
#include <chrono>
#include <unordered_set>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <tuple>
#include <numeric>
#include <limits>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#include <emscripten/html5_webgl.h>

// clang-format off
EM_JS(void, perlin_web_gpu_submit_frame, (), {
    if (Module['perlinWebGpuSubmitFrame']) Module['perlinWebGpuSubmitFrame']();
});
// clang-format on
// clang-format off
EM_JS(void, perlin_web_frame_presented, (), {
    if (Module['perlinFramePresented']) Module['perlinFramePresented']();
});
// clang-format on
#endif

#if defined(__EMSCRIPTEN__) && defined(CONDUIT_HAS_GLES)
#if !defined(CONDUIT_WEBGL_INDEX_BUFFER_ABI) || CONDUIT_WEBGL_INDEX_BUFFER_ABI < 2
#error                                                                                                       \
    "WebGL needs the corrected Conduit index-buffer backend. Set PERLIN_CONDUIT_DIR to the updated Conduit checkout."
#endif
#endif

namespace perlin::gpu {
    using namespace conduit;

    namespace {
#ifdef __EMSCRIPTEN__
        // Check the actual browser surface, not just the swapchain descriptor.
        // The latter can report a successful resize while the drawing buffer
        // is still at a previous extent (e.g. docking Chrome DevTools).
        bool BrowserCanvasMatches(uint32_t w, uint32_t h, api backend) {
            int cw = 0, ch = 0;
            if (emscripten_get_canvas_element_size("#canvas", &cw, &ch) != EMSCRIPTEN_RESULT_SUCCESS)
                return false;
            if (cw != static_cast<int>(w) || ch != static_cast<int>(h)) {
                if (emscripten_set_canvas_element_size("#canvas", static_cast<int>(w), static_cast<int>(h)) !=
                        EMSCRIPTEN_RESULT_SUCCESS ||
                    emscripten_get_canvas_element_size("#canvas", &cw, &ch) != EMSCRIPTEN_RESULT_SUCCESS)
                    return false;
            }
            int bw = cw, bh = ch;
#ifdef CONDUIT_HAS_GLES
            if ((backend == conduit::api::gles || backend == conduit::api::opengl)) {
                const auto ctx = emscripten_webgl_get_current_context();
                if (ctx <= 0 ||
                    emscripten_webgl_get_drawing_buffer_size(ctx, &bw, &bh) != EMSCRIPTEN_RESULT_SUCCESS)
                    return false;
            }
#endif
            const bool ok = cw == static_cast<int>(w) && ch == static_cast<int>(h) &&
                            bw == static_cast<int>(w) && bh == static_cast<int>(h);
            // Only report actual size changes, including disagreements.
            static std::tuple<uint32_t, uint32_t, int, int, int, int> last{};
            const auto actual = std::tuple{w, h, cw, ch, bw, bh};
            if (last != actual) {
                last = actual;
                Log("display", "web surface requested {}x{}, canvas {}x{}, drawing buffer {}x{}{}", w, h, cw,
                    ch, bw, bh, ok ? "" : " (waiting for resize)");
            }
            return ok;
        }
#endif
    }
    using namespace upload;
    bool Gpu::CreateRing(uint32_t slot, uint64_t minimum, bool indexOnly) {
        buffer_desc bd;
        const uint64_t base =
            indexOnly ? std::min<uint64_t>(settings.ringChunkBytes, 512ull << 10) : settings.ringChunkBytes;
        const uint64_t extra = indexOnly ? 0 : uniformRangeBytes;
        bd.size = std::max(base, AlignUp(minimum, 65536)) + extra;
        buffer_usage plain = buffer_usage::vertex | buffer_usage::uniform | buffer_usage::copy_src;
        if (!SeparateIndexBuffers())
            plain = plain | buffer_usage::index;
        if (Caps().features.multi_draw_indirect)
            plain = plain | buffer_usage::indirect;
        bd.memory = memory_class::upload;
        if (!indexOnly && (Api() == api::vulkan || Api() == api::d3d12) &&
            Caps().features.resizable_bar && Caps().adapter.type == adapter_type::discrete &&
            SafeModeLevel().load() == 0 && !PERLIN_ENV("PERLIN_NO_BAR_RING")) {
            const auto budget = device->query_memory_budget();
            const auto limit = budget.device_budget - budget.device_budget / 5;
            if (budget.valid && budget.device_usage < limit && bd.size <= limit - budget.device_usage)
                bd.memory = memory_class::gpu_mappable;
        }
        bd.name = indexOnly ? "frame index ring" : "frame ring";
        RingChunk ring;
        ring.indexOnly = indexOnly;
        if (indexOnly) {
            bd.usage = buffer_usage::index | buffer_usage::copy_src;
            ring.buffer = device->create_buffer(bd);
        } else {
            if (ringStorage) {
                bd.usage = plain | buffer_usage::storage;
                ring.buffer = device->create_buffer(bd);
                if (!ring.buffer) {
                    ringStorage = false;
                    Log("gpu",
                        "the frame ring cannot be shader storage here: gpu culling of entities is off");
                }
            }
            if (!ring.buffer) {
                bd.usage = plain;
                ring.buffer = device->create_buffer(bd);
            }
        }
        if (!ring.buffer)
            return false;
        ring.data = device->map(ring.buffer);
        if (!ring.data) {
            device->destroy(ring.buffer);
            return false;
        }
        ring.size = bd.size - extra;
        bind_group_handle group{};
        if (!indexOnly) {
            bind_group_entry entry;
            entry.binding = 0;
            entry.buffer = {ring.buffer, 0, uniformRangeBytes};
            bind_group_desc gd;
            gd.layout = uniformLayout;
            gd.entries = std::span<const bind_group_entry>(&entry, 1);
            gd.name = "uniform ring";
            group = device->create_bind_group(gd);
            if (!group) {
                device->destroy(ring.buffer);
                return false;
            }
        }
        rings[slot].push_back(ring);
        // Keep chunk numbers identical in both arrays. Index chunks have no uniform binding.
        ringGroups[slot].push_back(group);
        return true;
    }

    void Gpu::ReleaseRings() {
        for (size_t s = 0; s < rings.size(); s++) {
            for (RingChunk& r : rings[s])
                device->destroy(r.buffer);
            for (bind_group_handle g : ringGroups[s])
                if (g)
                    device->destroy(g);
        }
        rings.clear();
        ringGroups.clear();
        ringCursor.clear();
        indexRingCursor.clear();
        frameOpen = false;
        liveUploadWindow = false;
    }

    RingSlice Gpu::Ring(uint64_t bytes, uint64_t align) {
        return RingImpl(bytes, align, false);
    }

    RingSlice Gpu::IndexRing(uint64_t bytes, uint64_t align) {
        return RingImpl(bytes, align, SeparateIndexBuffers());
    }

    RingSlice Gpu::RingImpl(uint64_t bytes, uint64_t align, bool indexOnly) {
        const uint32_t slot = FrameSlot();
        auto& chunks = rings[slot];
        auto& cursor = indexOnly ? indexRingCursor[slot] : ringCursor[slot];
        // A large terrain or atlas upload can leave usable tails behind the cursor.
        // Visit them only on a miss, before allocating another mapped buffer.
        const auto start = cursor;
        for (size_t n = 0; n < chunks.size(); ++n) {
            const size_t candidate = start + n;
            const auto i =
                static_cast<uint32_t>(candidate < chunks.size() ? candidate : candidate - chunks.size());
            RingChunk& r = chunks[i];
            if (r.indexOnly != indexOnly || r.sealed)
                continue;
            const uint64_t at = AlignUp(r.used, align);
            if (at <= r.size && bytes <= r.size - at) {
                r.used = at + bytes;
                cursor = i;
                return {r.buffer, i, at, r.data + at};
            }
        }
        // The first slice starts at zero and already meets every offset alignment.
        if (!CreateRing(slot, bytes, indexOnly))
            return {};
        RingChunk& r = chunks.back();
        r.used = bytes;
        cursor = static_cast<uint32_t>(chunks.size() - 1);
        return {r.buffer, cursor, 0, r.data};
    }

    void Gpu::FlushRings() {
        frameOpen = false;
        liveUploadWindow = false;
        FlushRingWrites();
    }

    void Gpu::FlushRingWrites() {
        if (rings.empty())
            return;
        for (RingChunk& r : rings[FrameSlot()])
            if (r.used && !r.sealed)
                device->flush(r.buffer, 0, r.used);
    }

    void Gpu::ReclaimUploadMemory() {
        // Keep a warm allocation during sustained streaming; shed one-off spikes
        // after a quiet interval. Never release bytes referenced by pending writes.
        const uint32_t kQuietFrames = pendingBytes.capacity() > (64ull << 20) ? 30 : 120;
        if (pendingBytes.capacity() > (4ull << 20) && pendingPeak <= pendingBytes.capacity() / 4) {
            if (pendingLowFrames < kQuietFrames)
                ++pendingLowFrames;
            if (pendingLowFrames >= kQuietFrames && pendingBytes.empty()) {
                decltype(pendingBytes)().swap(pendingBytes);
                pendingLowFrames = 0;
            }
        } else {
            pendingLowFrames = 0;
        }
        pendingPeak = pendingBytes.size();
    }

    void Gpu::WaitForInputSlot() {
#if defined(__ANDROID__)
        if (!swapCompletion || device->lost())
            return;
        const auto oldest = platform::AndroidInputSlot(queuedFrames, Frames());
        if (!oldest)
            return;
        // Wait for the GL worker to return from swap before sampling input.
        // Device begin_frame still owns slot retirement, including on timeout.
        frame::ProfileScope slot(frame::Profiler::DeviceBegin);
        constexpr uint64_t budgetNs = 16'000'000;
        (void)device->wait_fence(swapCompletion, oldest, budgetNs);
#elif !defined(__EMSCRIPTEN__)
        // begin_frame waits for the display as well, but by then the input of the frame is already read
        // and up to a frame old.
        using WaitClock = std::chrono::steady_clock;
        const auto unready = [this] {
            return !device->lost() && device->next_frame_ready() == std::optional(false);
        };
        if (!unready())
            return;
        frame::ProfileScope slot(frame::Profiler::DeviceBegin);
        const auto giveUp = WaitClock::now() + std::chrono::milliseconds(50);
        while (unready() && WaitClock::now() < giveUp) {
            const auto due = WaitClock::now() + std::chrono::microseconds(250);
            if (!performance::TryWaitUntil(due))
                std::this_thread::sleep_until(due);
        }
#endif
    }

    void Gpu::BeginFrame() {
        const auto reportLoss = [this] {
            const FrameNote& note = LastFrameNote();
            Log("gpu", "graphics device lost; target {}x{}, resident chunks {}, mesh pages {}, safe level {}",
                TargetWidth(), TargetHeight(), note.chunks.load(), note.pages.load(), SafeModeLevel().load());
            if (GpuLostHandler())
                GpuLostHandler()();
#ifdef __EMSCRIPTEN__
            std::exit(3);
#else
            // Unwind to the render loop. Calling exit here destroys shared registries
            // while the embedded server can still be ticking.
            throw DeviceLost{};
#endif
        };
        if (device->lost())
            reportLoss();
        latency.SubmitStart();
        ReclaimUploadMemory();
        {
            frame::ProfileScope slot(frame::Profiler::DeviceBegin);
            const auto start = std::chrono::steady_clock::now();
            device->begin_frame();
            constexpr auto longWait = std::chrono::milliseconds(20);
            const auto elapsed = std::chrono::steady_clock::now() - start;
            deviceBeginMs = std::chrono::duration<double, std::milli>(elapsed).count();
            if (elapsed >= longWait)
                frame::Profiler::Get().Explain("the driver had " + driverWork.Describe());
        }
        driverWork.NextFrame();
        if (device->lost())
            reportLoss();
        if (greedy && ((greedy->Independent() && !ProbeAdapter()) || !greedy->Pump()))
            greedy.reset();
        RetireForgottenGroups();
        for (const bind_group_handle& g : retiredGroups)
            device->destroy(g);
        retiredGroups.clear();
        const uint32_t slot = FrameSlot();
        if (slot < transferSlots.size()) {
            auto& transfer = transferSlots[slot];
            const bool oversized = transfer.size > (2ull << 20) && transfer.used <= transfer.size / 4;
            transfer.lowCycles =
                transfer.buffer && (!transfer.used || oversized) ? transfer.lowCycles + 1 : 0;
            // begin_frame has waited for every queue that used this slot.
            const uint32_t quietCycles = transfer.size > (16ull << 20) ? 30 : 120;
            if (transfer.buffer && transfer.lowCycles >= quietCycles) {
                device->destroy(transfer.buffer);
                transfer = {};
            }
            transfer.used = 0;
        }
        auto& chunks = rings[slot];
        auto& groups = ringGroups[slot];
        constexpr uint32_t kIdleCycles = 240;
        for (size_t i = chunks.size(); i-- > 0;) {
            RingChunk& r = chunks[i];
            const bool oversized = r.size > 2 * settings.ringChunkBytes;
            // Keep a heavily used large buffer. A startup-sized allocation
            // serving only a small steady-state workload should eventually shrink.
            const bool underused = oversized && r.used <= r.size / 4 && r.used <= settings.ringChunkBytes;
            r.idle = (r.used && !underused) ? 0 : r.idle + 1;
            if (r.idle < kIdleCycles || (i == 0 && !oversized))
                continue;
            device->destroy(r.buffer);
            if (i < groups.size()) {
                if (groups[i])
                    device->destroy(groups[i]);
                groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(i));
            }
            chunks.erase(chunks.begin() + static_cast<std::ptrdiff_t>(i));
        }
        for (RingChunk& r : chunks) {
            r.used = 0;
            r.sealed = false;
        }
        ringCursor[slot] = 0;
        indexRingCursor[slot] = 0;
        frameOpen = true;
        liveUploadWindow = true;
    }

    void Gpu::EndFrame() {
        // Preserve the dependency chain even if the frame was abandoned
        // after recording cull work but before the frame-start upload flush.
        SubmitDeferredTerrainCompute();
        // A skipped surface frame must not leave uploads pointing into a frame ring that will
        // be recycled on a subsequent begin_frame. Keep those uploads in ordinary CPU staging.
        if (!bufferWrites.empty()) {
            auto& chunks = rings[FrameSlot()];
            for (BufferWrite& write : bufferWrites) {
                if (!write.staged)
                    continue;
                const auto ring = std::find_if(chunks.begin(), chunks.end(), [&](const RingChunk& r) {
                    return r.buffer == write.staged;
                });
                if (ring == chunks.end() || !ring->data || write.source > ring->used ||
                    write.bytes > ring->used - write.source) {
                    Log("gpu", "invalid staging allocation in skipped frame");
                    write.bytes = 0;
                    continue;
                }
                const uint64_t at = AlignUp(pendingBytes.size(), 16);
                pendingBytes.resize(at + write.bytes);
                TrackPendingPeak();
                std::memcpy(&pendingBytes[at], ring->data + write.source, write.bytes);
                write.source = at;
                write.staged = {};
            }
            std::erase_if(bufferWrites, [](const BufferWrite& w) {
                return w.bytes == 0;
            });
        }
        if (!imageWrites.empty()) {
            const auto& chunks = rings[FrameSlot()];
            for (auto& w : imageWrites) {
                if (!w.staged)
                    continue;
                const auto ring = std::find_if(chunks.begin(), chunks.end(), [&](const RingChunk& r) {
                    return r.buffer == w.staged;
                });
                const auto* desc = device->get_desc(w.texture);
                if (!desc || ring == chunks.end() || !ring->data || w.source > ring->used ||
                    w.ByteSize() > ring->used - w.source) {
                    w.blockRows = 0;
                    continue;
                }
                const uint64_t alignment =
                    std::lcm<uint64_t>(std::max<uint64_t>(16, Caps().limits.copy_offset_alignment),
                                       std::max<uint64_t>(1, FormatBytes(desc->format)));
                const uint64_t at = AlignUp(pendingBytes.size(), alignment);
                pendingBytes.resize(at + w.ByteSize());
                TrackPendingPeak();
                std::memcpy(&pendingBytes[at], ring->data + w.source, w.ByteSize());
                w.source = at;
                w.staged = {};
            }
            std::erase_if(imageWrites, [](const ImageWrite& w) {
                return !w.blockRows;
            });
        }
        frameOpen = false;
        liveUploadWindow = false;
#if defined(__ANDROID__)
        // One marker per frame slot, even if a resize skipped presentation.
        if (swapCompletion)
            device->signal_fence(swapCompletion, ++queuedFrames);
#endif
        device->end_frame();
#ifdef __EMSCRIPTEN__
        if (settings.api == api::webgpu)
            perlin_web_gpu_submit_frame();
#endif
    }

    void Gpu::LogSwapchain(uint32_t width, uint32_t height) const {
        constexpr std::string_view modes[] = {"vsync", "newest", "at once"};
        const auto mode = static_cast<size_t>(swapchain->get_present_mode());
        Log("display", "swapchain requested {}x{}, actual {}x{}, {} images, shows {}", width, height,
            targetWidth, targetHeight, swapchain->image_count(),
            mode < std::size(modes) ? modes[mode] : "unknown");
    }

    void Gpu::RefreshSurfaceExtent() {
        if (!swapchain)
            return;
        targetFormat = swapchain->get_format();
        if (swapchain->width() && swapchain->height()) {
            targetWidth = swapchain->width();
            targetHeight = swapchain->height();
        }
    }

    bool Gpu::AcquireImage(swapchain::image& out) {
        if (offscreen) {
            out.texture = offscreen;
            out.index = 0;
            return true;
        }
        frame::ProfileScope surface(frame::Profiler::SurfaceAcquire);
        const bool ok = swapchain && swapchain->acquire(out) && out.texture;
        surfaceResize.Acquired(ok, settings.api == api::vulkan || settings.api == api::webgpu);
        if (!ok)
            return false;
        if (settings.api == api::webgpu)
            webGpuSurfaceImage = out.texture;
        RefreshSurfaceExtent();
        // Some backends recreate inside acquire(). The acquired image is the final authority.
        if (const texture_desc* td = device->get_desc(out.texture); td && td->width && td->height) {
            targetWidth = td->width;
            targetHeight = td->height;
            targetFormat = td->format;
        }
        return true;
    }

    void Gpu::PresentImage() {
        if (swapchain && !offscreen) {
#if defined(_WIN32) && !defined(PERLIN_UWP)
            if (firstNativePresent)
                Log("gpu", "first native Present entered ({})", api_name(settings.api));
#endif
            latency.PresentStart();
            swapchain->present();
            latency.PresentEnd();
#if defined(_WIN32) && !defined(PERLIN_UWP)
            if (firstNativePresent) {
                Log("gpu", "first native Present returned ({})", api_name(settings.api));
                firstNativePresent = false;
            }
#endif
#ifdef __EMSCRIPTEN__
            perlin_web_frame_presented();
#endif
        }
    }

    bool Gpu::SetExportTarget(bool enabled, uint32_t w, uint32_t h) {
        if (!device || frameOpen)
            return false;
        if (settings.offscreen)
            return static_cast<bool>(offscreen);
        if (!enabled) {
            if (offscreen) {
                device->wait_idle();
                DestroyTexture(offscreen);
                offscreen = {};
                RefreshSurfaceExtent();
                surfaceResize.RequireRecreate();
            }
            return false;
        }
        if (offscreen)
            return true;
        if (!w || !h)
            return false;
        // Keep the native swapchain untouched; the export can use arbitrary
        // output sizes without a compositor, refresh-rate or window-size limit.
        texture_desc td;
        td.format = format::rgba8_unorm;
        td.width = w;
        td.height = h;
        td.usage = texture_usage::color_target | texture_usage::copy_src | texture_usage::sampled;
        td.name = "replay export target";
        const auto next = device->create_texture(td);
        if (!next)
            return false;
        device->wait_idle();
        offscreen = next;
        targetFormat = td.format;
        targetWidth = w;
        targetHeight = h;
        return true;
    }

    bool Gpu::PrepareSurface(uint32_t w, uint32_t h, bool drawable, bool nativeChanged) {
        const SurfaceExtent desired{w, h};
        if (offscreen) {
            if (!desired.Valid())
                return false;
            if (w == targetWidth && h == targetHeight) {
                surfaceResize.Complete(desired, true);
                return true;
            }
            if (settings.api != api::webgpu)
                device->wait_idle();
            texture_desc td;
            td.format = targetFormat;
            td.width = w;
            td.height = h;
            td.usage = texture_usage::color_target | texture_usage::copy_src | texture_usage::sampled;
            td.name = "offscreen target";
            const texture_handle next = device->create_texture(td);
            if (!next) {
                surfaceResize.Complete(desired, false);
                return false;
            }
            DestroyTexture(offscreen);
            offscreen = next;
            targetWidth = w;
            targetHeight = h;
            surfaceResize.Complete(desired, true);
            return true;
        }
#ifdef __EMSCRIPTEN__
        if (drawable && desired.Valid() && !BrowserCanvasMatches(w, h, settings.api)) {
            // Retry on the next animation frame; never render against a stale
            // default framebuffer or overwrite its newly resized contents.
            surfaceResize.Complete(desired, false);
            return false;
        }
#endif
#ifdef __EMSCRIPTEN__
        if (swapchain && surfaceResize.ReadyFor(desired) &&
            (swapchain->width() != w || swapchain->height() != h))
            surfaceResize.RequireRecreate();
#endif
        const bool vulkan = settings.api == api::vulkan;
        const auto action = surfaceResize.Plan(desired, drawable, static_cast<bool>(swapchain), nativeChanged,
                                               vulkan || settings.api == api::webgpu);
        switch (action) {
        case SurfaceResizeState::Action::Suspend:
            return false;
        case SurfaceResizeState::Action::Keep:
            RefreshSurfaceExtent();
            return true;
        case SurfaceResizeState::Action::Recreate:
            return RecreateSurface(w, h);
        case SurfaceResizeState::Action::Resize:
            break;
        }
        // Do not resize an in-flight Vulkan swapchain. This runs before begin_frame().
        if (vulkan)
            device->wait_idle();
        bool ok = swapchain->resize(w, h) && swapchain->width() && swapchain->height();
#ifdef __EMSCRIPTEN__
        if (ok)
            ok = swapchain->width() == w && swapchain->height() == h &&
                 BrowserCanvasMatches(w, h, settings.api);
#endif
        surfaceResize.Complete(desired, ok);
        if (ok) {
            RefreshSurfaceExtent();
            LogSwapchain(w, h);
        } else
            Log("render", "swapchain resize to {}x{} failed; retrying before the next frame", w, h);
        return ok;
    }

    bool Gpu::RecreateSurface(uint32_t w, uint32_t h) {
        if (offscreen || w == 0 || h == 0)
            return false;
        if (settings.api != api::webgpu)
            device->wait_idle();
        if (webGpuSurfaceImage) {
            ForgetTexture(webGpuSurfaceImage);
            webGpuSurfaceImage = {};
        }
        // Keep the native HWND alive while retiring the old swapchain. In particular, do not
        // destroy a Win32 child surface while the Vulkan presentation engine is using it.
        swapchain.reset();
        swapchainLifetime.reset();
        swapchain_desc sc;
        sc.window = settings.window;
        sc.width = w;
        sc.height = h;
        sc.image_count = SwapchainImages(settings.api, settings.present, settings.framesInFlight);
        sc.present = settings.present;
        sc.hdr = settings.hdr;
        sc.allow_sampling = true;
#ifdef __APPLE__
        MetalPresentation::Configure(sc);
#endif
        swapchainLifetime = settings.windowLifetime;
        swapchain = device->create_swapchain(sc);
        bool ok = swapchain && swapchain->width() && swapchain->height();
#ifdef __EMSCRIPTEN__
        if (ok)
            ok = swapchain->width() == w && swapchain->height() == h &&
                 BrowserCanvasMatches(w, h, settings.api);
#endif
        surfaceResize.Complete({w, h}, ok);
        if (ok) {
            RefreshSurfaceExtent();
            LogSwapchain(w, h);
        }
        Log("render", "swapchain recreation {}x{}: {}", w, h, ok ? "ok" : "failed");
        return ok;
    }

    void Gpu::SetPresentMode(present_mode mode) {
        if (settings.present == mode)
            return;
        settings.present = mode;
        if (settings.api == api::vulkan) {
            // A present-mode change is another swapchain change. Defer it to PrepareSurface.
            surfaceResize.RequireRecreate();
        } else if (swapchain) {
            swapchain->set_present_mode(mode);
        }
    }

}
