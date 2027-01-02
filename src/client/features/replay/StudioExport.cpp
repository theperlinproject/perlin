#include "client/ui/GuiViewport.hpp"
#include "client/systems/replay/ExportLimits.hpp"
#include "client/features/replay/Studio.hpp"

#include "client/systems/bindings/Keys.hpp"
#include "util/JsonValue.hpp"
#include "client/ui/ReplayControls.hpp"
#include "client/systems/replay/LibavEncoder.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <utility>
#include "util/Log.hpp"
#include "util/Platform.hpp"
#include "util/FileIo.hpp"

namespace perlin::replay {
    namespace fs = std::filesystem;

    namespace {
        using Clock = std::chrono::steady_clock;

        constexpr auto kExportTimeout = std::chrono::seconds(120);
        constexpr auto kWriterPollInterval = std::chrono::milliseconds(2);
        constexpr auto kProgressInterval = std::chrono::milliseconds(250);

        long long CaptureQueueLimit(int width, int height) {
            constexpr long long queueBudget = 256LL << 20;
            constexpr long long largeFrameBytes = 64LL << 20;
            constexpr long long minFrames = 2, maxFrames = 12;
            const long long frameBytes = static_cast<long long>(width) * height * 4;
            if (frameBytes > largeFrameBytes)
                return minFrames;
            return std::clamp(queueBudget / std::max(1LL, frameBytes), minFrames, maxFrames);
        }

        std::string ConfigPath() {
            return replay::ReplayDirectory() + "/export_settings.json";
        }

        int Even(int v) {
            return std::max(2, v & ~1);
        }

        std::string Num(double v, int decimals = 0) {
            char buf[48];
            std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
            return buf;
        }
    }

    std::string Studio::MediaPath(const MediaClip& clip) const {
        if (!SafeMediaName(clip.file))
            return {};
        return (fs::path(replayCtl.Path() + ".media") / clip.file).string();
    }

    bool Studio::ImportMedia(const std::string& path) {
        if (!replayCtl.Playing())
            return false;
        const fs::path source(path);
        std::string ext = source.extension().string();
        std::ranges::transform(ext, ext.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        MediaKind kind;
        if (!ClassifyMedia(ext, kind))
            return false;
        if (exportJob.active) {
            SetStatus("Cannot import while exporting");
            return true;
        }
        if (timeline.media.size() >= 128) {
            SetStatus("Project has 128 media clips");
            return true;
        }
        std::error_code ec;
        if (!fs::is_regular_file(source, ec)) {
            SetStatus("Media file is unavailable");
            return true;
        }
        const double duration = replayCtl.DurationMs();
        if (duration <= 0) {
            SetStatus("Replay is empty");
            return true;
        }
        fs::create_directories(replayCtl.Path() + ".media", ec);
        if (ec) {
            SetStatus("Cannot create media folder: " + ec.message());
            return true;
        }
        MediaClip clip;
        clip.kind = kind;
        clip.label = source.filename().string();
        const auto stamp =
            std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
        clip.file = "clip_" + std::to_string(stamp) + ext;
        for (int n = 0; fs::exists(MediaPath(clip), ec); ++n)
            clip.file = "clip_" + std::to_string(stamp) + "_" + std::to_string(n) + ext;
        ec.clear();
        if (!fs::copy_file(source, MediaPath(clip), fs::copy_options::none, ec)) {
            SetStatus("Could not import media: " + ec.message());
            return true;
        }
        clip.startMs = std::clamp(replayCtl.TimeMs(), 0.0, std::max(0.0, duration - 100));
        clip.endMs = std::min(duration, clip.startMs + (kind == MediaKind::Audio ? 30000 : 5000));
        if (kind == MediaKind::Image || kind == MediaKind::Video) {
            clip.width = 0.3f;
            clip.height = 0.3f;
        }
        Timeline before = EditorState();
        timeline.media.push_back(std::move(clip));
        EditorRecord(std::move(before));
        if (!editorUi.open)
            OpenEditor();
        editorUi.cleanPreview = false;
        editorUi.inspectorTab = ui::ReplayInspector::Media;
        editorUi.layout.inspector = true;
        editorUi.sel = {};
        editorUi.sideScroll = 0;
        editorUi.mediaSelection = static_cast<int>(timeline.media.size()) - 1;
        editorUi.signature.clear();
        timelineDirty = true;
        SetStatus("Imported media at playhead");
        return true;
    }

    void Studio::LoadExportConfig() {
        if (exportUi.cfgLoaded)
            return;
        exportUi.cfgLoaded = true;
        std::string configText;
        if (file::Read(ConfigPath(), configText))
            exportUi.cfg = replay::ExportConfig::FromJson(configText);
    }

    void Studio::SaveExportConfig() {
        std::error_code ec;
        fs::create_directories(replay::ReplayDirectory(), ec);
        std::ofstream out(ConfigPath(), std::ios::binary | std::ios::trunc);
        if (out)
            out << exportUi.cfg.ToJson();
    }

    void Studio::FramebufferSizeEffective(int& w, int& h) {
        if (exportJob.active) {
            w = exportJob.renderW;
            h = exportJob.renderH;
            return;
        }
        host.FramebufferSize(w, h);
    }

    void Studio::ExportJob::ConfigureEncoder(const ffmpeg::Catalog& catalog) {
        settings = replay::ffmpeg::Settings{};
        settings.ffmpegPath = catalog.available ? catalog.path : std::string();
        settings.container = cfg.container;
        settings.codec = cfg.codec;
        settings.encoderOverride = cfg.encoderOverride;
        settings.muxerOverride = cfg.muxerOverride;
        settings.width = outW;
        settings.height = outH;
        settings.inputWidth = renderW;
        settings.inputHeight = renderH;
        settings.fps = cfg.fps;
        settings.crf = cfg.crf;
        settings.bitrateKbps = cfg.bitrateKbps;
        settings.preset = cfg.preset;
        settings.pixelFormat = cfg.pixelFormat;
        settings.transparent = cfg.transparent;
        settings.extraArgs = cfg.extraArgs;
        settings.gifColors = cfg.gifColors;
    }

    bool Studio::ExportJob::StartEncoder(const ffmpeg::Catalog& catalog, bool imageSequence,
                                         std::string& status) {
        settings.automaticHardware = cfg.automaticHardware;
        const std::string hardware = ffmpeg::ProbeHardwareEncoder(settings, catalog);
        if (!hardware.empty()) {
            settings.encoderOverride = hardware;
            Log("export", "Using hardware encoder {}", hardware);
        }

        if (imageSequence && cfg.container == "png" &&
            (!catalog.available || !catalog.HasEncoder("png") || !catalog.HasMuxer("image2"))) {
            useFfmpeg = false;
            return true;
        }
        if (!catalog.available && cfg.container != "builtin") {
            status = "ffmpeg is needed for this format (Advanced tab), or pick PNG sequence";
            return false;
        }
        encoder = std::make_unique<ffmpeg::Encoder>();
        std::string error;
        bool started = encoder->Start(settings, catalog, error);
        if (!started && !hardware.empty()) {
            settings.encoderOverride.clear();
            encoder = std::make_unique<ffmpeg::Encoder>();
            started = encoder->Start(settings, catalog, error);
        }
        if (!started) {
            encoder.reset();
            status = error;
            return false;
        }
        useFfmpeg = true;
        return true;
    }

    bool Studio::ExportStart(const ExportRequest& req) {
        ExportJob& j = exportJob;
        if (j.active)
            return false;
        if (!replayCtl.Playing() || !session || !renderer) {
            exportUi.status = "Open a replay first";
            return false;
        }
        replay::ExportConfig cfg = req.cfg;
        if (!exportUi.catQueried) {
            exportUi.cat = ffmpeg::QueryPreferred();
            exportUi.catQueried = true;
        }
        if (!req.screenshot && !exportUi.cat.available && cfg.container != "png" &&
            cfg.container != "builtin") {
            exportUi.status = "FFmpeg is unavailable. Choose PNG or explicitly select legacy AVI.";
            return false;
        }
        const replay::ffmpeg::Container* cont = replay::ffmpeg::FindContainer(cfg.container);
        if (!cont) {
            exportUi.status = "Unknown format";
            return false;
        }
        const std::string replayName = replayCtl.Meta().name.empty() ? "replay" : replayCtl.Meta().name;
        j.cfg = cfg;
        j.screenshot = req.screenshot;
        j.encoder.reset();
        j.useFfmpeg = false;
        const int ssaa = std::clamp(cfg.ssaa, 1, kMaxExportSsaa);
        int outW = std::clamp(cfg.width, kMinExportSide, kMaxExportSide),
            outH = std::clamp(cfg.height, kMinExportSide, kMaxExportSide);
        if (!req.screenshot && !cont->imageSequence) {
            outW = Even(outW);
            outH = Even(outH);
        }
        const int renderW = outW * ssaa, renderH = outH * ssaa;
        if (renderW > kMaxExportSide || renderH > kMaxExportSide) {
            if (ssaa > 1) {
                ExportRequest fallback = req;
                fallback.cfg.ssaa = ssaa - 1;
                return ExportStart(fallback);
            }
            exportUi.status = "Resolution too large (max 16384)";
            return false;
        }
        j.outW = outW;
        j.outH = outH;
        j.renderW = renderW;
        j.renderH = renderH;
        int windowW = 0, windowH = 0;
        host.FramebufferSize(windowW, windowH);
        // The HUD keeps the share of the picture that it has on the screen.
        j.guiScale = ui::ResolveGuiScale(windowW, windowH, options.guiScale, options.guiScaleExact).unit *
                     static_cast<float>(renderH) / static_cast<float>(std::max(1, windowH));
        j.name = replay::ExpandNameTemplate(cfg.nameTemplate, replayName, outW, outH, cfg.fps, cfg.container);
        const std::string dir = replay::ExportDirectory(cfg);
        std::error_code ec;
        fs::create_directories(dir, ec);
        if (ec) {
            exportUi.status = "Cannot create " + dir;
            return false;
        }

        const auto range = ResolveExportRange(cfg, replayCtl.DurationMs(), replayUi.inMs, replayUi.outMs);
        j.startMs = range.startMs;
        j.endMs = range.endMs;
        if (req.screenshot) {
            j.startMs = j.endMs = replayCtl.TimeMs();
            j.total = 1;
        } else {
            if (j.endMs <= j.startMs + 1) {
                exportUi.status = "The selected range is empty";
                return false;
            }
            j.total = replay::CountExportFrames(timeline, j.startMs, j.endMs, cfg.fps);
            if (j.total < 1) {
                exportUi.status = "Nothing to export";
                return false;
            }
        }

        if (req.screenshot) {
            if (std::ranges::any_of(timeline.media, [&](const auto& c) {
                    return c.kind != MediaKind::Audio && c.startMs <= j.startMs && c.endMs > j.startMs;
                })) {
                exportUi.status = "Use video export for composited media layers";
                return false;
            }
            j.outPath = replay::UniquePath(dir + "/" + j.name + ".png", false);
        } else {
            j.ConfigureEncoder(exportUi.cat);
            auto& settings = j.settings;
            settings.soundRate = cfg.sound ? sounds.SampleRate() : 0;
            const std::string ext = !cfg.extensionOverride.empty() ? cfg.extensionOverride : cont->ext;
            if (cont->imageSequence) {
                const std::string seqDir = replay::UniquePath(dir + "/" + j.name, true);
                fs::create_directories(seqDir, ec);
                j.outPath = seqDir;
                settings.outputPath = seqDir + "/" + j.name + "_%05d." + ext;
            } else {
                j.outPath = replay::UniquePath(dir + "/" + j.name + "." + ext, false);
                settings.outputPath = j.outPath;
            }
            // Use the embedded encoder for ordinary video. Only media graphs
            // currently need the optional external tool.
            auto catalog = exportUi.cat;
            std::vector<const MediaClip*> activeMedia;
            std::vector<double> boundaries;
            for (const auto& c : timeline.media) {
                if (c.endMs <= j.startMs || c.startMs >= j.endMs)
                    continue;
                activeMedia.push_back(&c);
                boundaries.push_back(std::max(c.startMs, j.startMs));
                boundaries.push_back(std::min(c.endMs, j.endMs));
            }
            if (!activeMedia.empty()) {
                if (catalog.builtin || !catalog.available) {
                    const auto external = ffmpeg::Query(ffmpeg::FindExecutable());
                    if (external.available)
                        catalog = external;
                }
            }
            settings.ffmpegPath = catalog.path;
            settings.duration = static_cast<double>(j.total) / cfg.fps;
            if (!activeMedia.empty()) {
                if (catalog.builtin || !catalog.available || cont->imageSequence ||
                    cfg.container == "builtin" || cfg.container == "gif" || cfg.container == "webp" ||
                    cfg.container == "apng") {
                    exportUi.status =
                        "Imported media requires optional external FFmpeg and a regular video container (e.g. MP4)";
                    return false;
                }
                const auto times = ExportTimes(timeline, j.startMs, j.endMs, cfg.fps, boundaries);
                for (size_t i = 0; i < activeMedia.size(); ++i) {
                    const auto& c = *activeMedia[i];
                    ffmpeg::MediaInput input;
                    input.path = MediaPath(c);
                    if (!fs::is_regular_file(input.path, ec)) {
                        exportUi.status = "Missing media: " + c.label;
                        return false;
                    }
                    input.kind = static_cast<ffmpeg::MediaInput::Kind>(c.kind);
                    input.start = times[i * 2];
                    input.end = times[i * 2 + 1];
                    if (input.end <= input.start)
                        continue;
                    input.offset = c.offsetMs / 1000.0;
                    if (c.startMs < j.startMs)
                        input.offset += ExportTimes(timeline, c.startMs, j.startMs, cfg.fps, {j.startMs})[0];
                    input.x = c.x;
                    input.y = c.y;
                    input.width = c.width;
                    input.height = c.height;
                    input.volume = c.volume;
                    if (c.kind == MediaKind::Video) {
                        const auto info = RunCapture({catalog.path, "-hide_banner", "-i", input.path});
                        input.hasAudio = info.find("Audio:") != std::string::npos;
                    }
                    settings.media.push_back(std::move(input));
                }
            }
            if (!j.StartEncoder(catalog, cont->imageSequence, exportUi.status))
                return false;
        }

        j.savedHideHud = replayUi.hideHud;
        j.savedPaused = replayCtl.Paused();
        j.savedMenu = replayUi.menuOpen;
        j.savedEditor = editorUi.open;
        editorUi.open = false;
        j.savedSpeed = replayCtl.Speed();
        j.savedTimeMs = replayCtl.TimeMs();
        j.savedMode = replayCtl.cameraMode;
        if (!timeline.camera.empty() && !req.keepsView)
            replayCtl.cameraMode = replay::CameraMode::Keyframes;
        replayUi.hideHud = cfg.hideGui;
        replayUi.menuOpen = false;
        watchUi.drag = WatchUi::Drag::Idle;
        exportUi.open = false;
        host.ClosePause();
        if (hud)
            hud->Overlay().ClearOverlay();
        input.SetTextMode(false);
        replayCtl.SetPaused(false);
        replayCtl.SetSpeed(1.0);
        renderer->SetForcedSize(renderW, renderH);
        j.offscreen = false;
        j.targetInitialized = false;
        j.stepMs = 1000.0 / cfg.fps;
        j.targetMs = j.startMs;
        j.frame = 0;
        j.virtualUs = 0;
        j.virtualBase = Clock::now();
        j.realStart = Clock::now();
        j.phaseStart = j.realStart;
        j.lastOverlay = {};
        j.settleIters = j.quietIters = 0;
        j.progress = {};
        {
            std::lock_guard<std::mutex> lk(j.capMutex);
            j.ready.clear();
            j.recycled.clear();
            j.sound.clear();
            j.stopWriter = false;
            j.sizeMismatch = false;
            j.writerError.clear();
        }
        j.captureEpoch = std::make_shared<int>(0);
        j.written = 0;
        j.lastWritten = 0;
        j.lastTitle = {};
        j.lastProgress = Clock::now();
        j.hasOverlay = false;
        j.maxInFlight = CaptureQueueLimit(renderW, renderH);
        j.phase = req.screenshot ? ExportJob::Phase::Settle : ExportJob::Phase::Seeking;
        if (!req.screenshot)
            replayCtl.Seek(j.startMs);
        j.active = true;
        j.soundSamples = 0;
        sounds.BeginCapture();
        automationExportState = abi::ReplayExportState::Running;
        lastExportError.clear();
        j.writer = std::thread([this] {
            ExportWriterLoop();
        });
        Log("export", "{} {}x{} (render {}x{}) {} fps, {} frames -> {}",
            (req.screenshot ? "screenshot" : "video"), outW, outH, renderW, renderH, cfg.fps, j.total,
            j.outPath);
        return true;
    }

    void Studio::ExportFinish(bool cancelled, const std::string& error) {
        ExportJob& j = exportJob;
        if (!j.active)
            return;
        j.captureEpoch.reset();
        std::string message;
        std::string err = error;
        {
            std::lock_guard<std::mutex> lk(j.capMutex);
            if (cancelled || !err.empty())
                j.ready.clear();
            j.stopWriter = true;
        }
        j.capCv.notify_all();
        if (j.writer.joinable())
            j.writer.join();
        {
            std::lock_guard<std::mutex> lk(j.capMutex);
            if (err.empty() && !j.writerError.empty())
                err = j.writerError;
        }
        j.frame = j.written.load();
        if (j.encoder) {
            std::string finishError;
            if (!j.encoder->Finish(finishError) && err.empty())
                err = finishError;
            j.encoder.reset();
        }
        if (renderer) {
            renderer->SetForcedSize(0, 0);
            renderer->SetExportTarget(false);
        }
        j.offscreen = false;
        j.active = false;
        sounds.EndCapture();
        automationExportState = !err.empty() ? abi::ReplayExportState::Failed
                                : cancelled  ? abi::ReplayExportState::Cancelled
                                             : abi::ReplayExportState::Succeeded;
        lastExportError = err;
        host.SetStatusHint("");
        host.ShowExportProgress({}, 0);
        replayUi.hideHud = j.savedHideHud;
        replayCtl.SetSpeed(j.savedSpeed);
        replayCtl.SetPaused(j.savedPaused);
        replayCtl.cameraMode = j.savedMode;
        replayUi.menuOpen = j.savedMenu;
        editorUi.open = j.savedEditor;
        editorUi.signature.clear();
        editorUi.openedAt = Clock::now();
        replayUi.openedAt = Clock::now();
        replayCtl.Seek(j.savedTimeMs);
        {
            std::lock_guard lk(j.capMutex);
            j.ready.clear();
            j.recycled.clear();
        }
        replayUi.signature.clear();
        if (hud)
            hud->Overlay().ClearOverlay();
        const double secs = std::chrono::duration<double>(Clock::now() - j.realStart).count();
        if (!err.empty()) {
            message = "Export failed: " + err;
        } else if (cancelled) {
            message = "Export cancelled (" + std::to_string(j.frame) + " frames kept)";
        } else {
            exportUi.lastOutput = j.outPath;
            exportUi.published = host.PublishMedia(j.outPath);
            message = exportUi.published ? std::string("Saved to your gallery: ")
                      : j.screenshot     ? std::string("Screenshot saved: ")
                                         : std::string("Video saved: ");
            message += fs::path(j.outPath).filename().string();
            Log("export", "wrote {} in {} s", j.outPath, Num(secs, 1));
        }
        Log("export", "{}", message);
        exportUi.status = message;
        SetStatus(message);
        // A phone has no folder to open, only its gallery.
        replayUi.statusOpensFolder = err.empty() && !cancelled && (exportUi.published || !platform::kMobile);
        replayUi.statusUntil = Clock::now() + std::chrono::seconds(12);
        if (!cancelled && err.empty() && !exportUi.queue.empty())
            ExportStartNext();
        else if (cancelled)
            exportUi.queue.clear();
    }

    void Studio::ExportStartNext() {
        while (!exportUi.queue.empty()) {
            ExportRequest r = exportUi.queue.front();
            exportUi.queue.erase(exportUi.queue.begin());
            if (ExportStart(r))
                return;
            Log("export", "queued job skipped: {}", exportUi.status);
        }
    }

    void Studio::ExportWriterLoop() {
        ExportJob& j = exportJob;
        for (;;) {
            ExportJob::CapturedFrame frame;
            std::vector<float> sound;
            {
                std::unique_lock<std::mutex> lk(j.capMutex);
                j.capCv.wait(lk, [&] {
                    return j.stopWriter || !j.ready.empty();
                });
                if (j.ready.empty())
                    return;
                frame = std::move(j.ready.front());
                j.ready.pop_front();
                if (!j.sound.empty()) {
                    sound = std::move(j.sound.front());
                    j.sound.pop_front();
                }
            }
            j.capCv.notify_all();
            bool ok = true;
            std::string err;
            const long long index = j.written.load() + 1;
            if (j.screenshot || (!j.useFfmpeg)) {
                std::vector<uint8_t> scaled;
                const uint8_t* data = frame.data.data();
                if (j.renderW != j.outW) {
                    scaled = replay::ffmpeg::DownscaleBgra(frame.data.data(), j.renderW, j.renderH,
                                                           static_cast<size_t>(j.renderW) * 4, false, j.outW,
                                                           j.outH);
                    data = scaled.data();
                }
                std::string target = j.outPath;
                if (!j.screenshot) {
                    char name[64];
                    std::snprintf(name, sizeof name, "_%05lld.png", index);
                    target = j.outPath + "/" + j.name + name;
                }
                ok = replay::ffmpeg::WritePngBgra(target, j.outW, j.outH, data,
                                                  static_cast<size_t>(j.outW) * 4, false, false);
                if (!ok)
                    err = "could not write " + target;
            } else {
                ok = j.encoder->WriteFrame(frame.data.data(), frame.data.size()) &&
                     (sound.empty() || j.encoder->WriteSound(sound));
                if (!ok)
                    err = "the encoder stopped: " + j.encoder->Log().substr(0, 400);
            }
            if (!ok) {
                std::lock_guard<std::mutex> lk(j.capMutex);
                j.writerError = err;
                j.ready.clear();
                return;
            }
            {
                std::lock_guard lk(j.capMutex);
                if (j.recycled.size() < 2)
                    j.recycled.push_back(std::move(frame.data));
            }
            j.written++;
            j.capCv.notify_all();
        }
    }

    bool Studio::ShadersCompiling() const {
        return renderer->PipelinesPending() || renderer->JavaShaderPackLoad().active;
    }

    bool Studio::ExportSceneReady() const {
        if (!levelRenderer || !session || levelRenderer->PendingMeshes() || levelRenderer->MeshesInFlight() ||
            levelRenderer->PendingUploads() || !session->ChunkWorkIdle() || ShadersCompiling())
            return false;
        using Terrain = LevelRenderer::NearbyTerrain;
        const Terrain terrain = levelRenderer->TerrainNear(session->NetLevel(), camera.x, camera.z);
        // Later frames may be empty for a moment, for example while the player changes dimension.
        const bool mayBeEmpty = exportJob.frame > 0 || exportJob.screenshot;
        return terrain == Terrain::Drawn || (terrain == Terrain::Missing && mayBeEmpty);
    }

    bool Studio::ExportStalled(Clock::time_point now) {
        ExportJob& j = exportJob;
        ExportJob::Progress seen;
        if (levelRenderer) {
            seen.waiting = levelRenderer->PendingChunkColumns() + levelRenderer->PendingUploads();
            seen.drawn = levelRenderer->UploadedChunks();
        }
        if (session)
            seen.received = session->Loading().ChunksReceived();
        seen.timeMs = replayCtl.TimeMs();
        // A shader pack can take minutes to compile the first time.
        if (seen != j.progress || ShadersCompiling()) {
            j.progress = seen;
            j.phaseStart = now;
        }
        return now - j.phaseStart > kExportTimeout;
    }

    void Studio::ExportPreFrame(Clock::time_point& frameStart, float& dt) {
        ExportJob& j = exportJob;
        const auto realNow = Clock::now();
        if (!j.targetInitialized) {
            j.offscreen = renderer->SetExportTarget(true);
            j.targetInitialized = true;
            Log("export", "{} capture target", j.offscreen ? "offscreen" : "window");
        }
        if (!host.Running() || PressedBack() || host.TakeExportCancel()) {
            ExportFinish(true, "");
            return;
        }
        if (!replayCtl.Playing() || !session || !session->Observers().replayMode) {
            ExportFinish(true, "the replay was closed");
            return;
        }
        {
            std::string werr;
            {
                std::lock_guard<std::mutex> lk(j.capMutex);
                werr = j.writerError;
                if (werr.empty() && j.sizeMismatch)
                    werr = "capture resolution did not match the requested export size";
            }
            if (!werr.empty()) {
                ExportFinish(false, werr);
                return;
            }
        }
        if (realNow - j.lastTitle > kProgressInterval) {
            j.lastTitle = realNow;
            const long long done = j.written.load();
            const double elapsed = std::chrono::duration<double>(realNow - j.realStart).count();
            std::string t =
                "Exporting " +
                Num(100.0 * static_cast<double>(done) / static_cast<double>(std::max<long long>(1, j.total)),
                    1) +
                "% (" + std::to_string(done) + "/" + std::to_string(j.total) + ")";
            if (done > 2 && elapsed > 0.5) {
                t += ", " + Num(static_cast<double>(done) / elapsed, 1) + " fps, " +
                     ui::FormatReplayTime(elapsed / static_cast<double>(done) *
                                          static_cast<double>(j.total - done) * 1000.0) +
                     " left";
            }
            host.SetStatusHint(t);
            if (j.offscreen && !j.screenshot)
                host.ShowExportProgress(t, static_cast<float>(done) /
                                               static_cast<float>(std::max<long long>(1, j.total)));
        }
        if (j.written.load() != j.lastWritten) {
            j.lastWritten = j.written.load();
            j.lastProgress = realNow;
        } else if (j.frame > j.written.load() && realNow - j.lastProgress > kExportTimeout) {
            ExportFinish(false, "capture or encoder stopped responding");
            return;
        }
        switch (j.phase) {
        case ExportJob::Phase::Seeking:
            if (!replayCtl.SeekPending() && host.LoadingDone() && sessionReady) {
                j.phase = ExportJob::Phase::Settle;
                j.settleIters = j.quietIters = 0;
                j.phaseStart = realNow;
            } else if (ExportStalled(realNow)) {
                ExportFinish(false, "timed out while seeking to the start");
                return;
            }
            break;
        case ExportJob::Phase::Settle: {
            j.settleIters++;
            j.quietIters = ExportSceneReady() ? j.quietIters + 1 : 0;
            const int requiredQuietFrames = j.frame == 0 ? 3 : 1;
            const bool atTarget = !replayCtl.SeekPending() && host.LoadingDone() && sessionReady &&
                                  replayCtl.TimeMs() + 0.001 >= j.targetMs;
            if (atTarget && j.settleIters >= requiredQuietFrames && j.quietIters >= requiredQuietFrames)
                j.phase = ExportJob::Phase::Capture;
            else if (ExportStalled(realNow)) {
                const bool empty =
                    levelRenderer && levelRenderer->TerrainNear(session->NetLevel(), camera.x, camera.z) ==
                                         LevelRenderer::NearbyTerrain::Missing;
                ExportFinish(false, empty ? "there is no terrain around the camera"
                                          : "Timed out waiting for replay time or chunks; no duplicate "
                                            "frame was written");
                return;
            }
            break;
        }
        case ExportJob::Phase::Capture:
            break;
        case ExportJob::Phase::Captured: {
            bool mismatch = false;
            long long queued = 0;
            {
                std::lock_guard<std::mutex> lk(j.capMutex);
                mismatch = j.sizeMismatch;
                queued = static_cast<long long>(j.ready.size());
            }
            if (mismatch) {
                ExportFinish(false, "the window size changed during the export");
                return;
            }
            if (j.frame >= j.total) {
                j.phase = ExportJob::Phase::Draining;
                j.lastProgress = realNow;
                j.lastWritten = j.written.load();
                break;
            }
            if (j.frame - j.written.load() >= j.maxInFlight || queued >= j.maxInFlight) {
                std::this_thread::sleep_for(kWriterPollInterval);
                break;
            }
            j.targetMs = timeline.speed.empty() ? j.startMs + static_cast<double>(j.frame) * j.stepMs
                                                : j.targetMs + j.stepMs * timeline.SpeedAt(j.targetMs);
            j.phase = ExportJob::Phase::Advance;
            break;
        }
        case ExportJob::Phase::Draining: {
            const long long done = j.written.load();
            if (done >= j.total) {
                ExportFinish(false, "");
                return;
            }
            if (done != j.lastWritten) {
                j.lastWritten = done;
                j.lastProgress = realNow;
            } else if (realNow - j.lastProgress > kExportTimeout) {
                ExportFinish(false, "the encoder stopped responding");
                return;
            }
            std::this_thread::sleep_for(kWriterPollInterval);
            break;
        }
        case ExportJob::Phase::Advance:
            break;
        }
        if (j.phase == ExportJob::Phase::Advance) {
            j.virtualUs = std::llround(static_cast<double>(j.frame) * 1000000.0 / j.cfg.fps);
            j.phase = ExportJob::Phase::Settle;
            j.settleIters = j.quietIters = 0;
            j.phaseStart = realNow;
        }
        frameStart = j.virtualBase + std::chrono::microseconds(j.virtualUs);
        dt = host.LoadingDone() && !replayCtl.SeekPending()
                 ? static_cast<float>(std::max(0.0, j.targetMs - replayCtl.TimeMs()) / 1000.0)
                 : 0.0f;
    }

    void Studio::ExportPostRender() {
        ExportJob& j = exportJob;
        if (!j.active)
            return;
        // The replay has already advanced and world/mesh updates have run for this
        // frame. Capture it immediately when the scene is ready, not a duplicate.
        if (j.phase == ExportJob::Phase::Settle && j.frame > 0 && replayCtl.TimeMs() + 0.001 >= j.targetMs &&
            !replayCtl.SeekPending() && host.LoadingDone() && sessionReady && ExportSceneReady())
            j.phase = ExportJob::Phase::Capture;
        if (j.phase != ExportJob::Phase::Capture)
            return;
        if (j.encoder && j.encoder->WritesSound()) {
            const long long until =
                std::llround(static_cast<double>(j.frame + 1) * j.settings.soundRate / j.cfg.fps);
            const int samples = static_cast<int>(until - std::exchange(j.soundSamples, until));
            std::vector<float> part(static_cast<size_t>(samples) * 2, 0.0f);
            sounds.Capture(part.data(), samples);
            std::lock_guard lk(j.capMutex);
            j.sound.push_back(std::move(part));
        }
        ExportJob* job = &j;
        const std::weak_ptr<int> epoch = j.captureEpoch;
        renderer->RequestFrameCapture(
            [job, epoch](uint32_t w, uint32_t h, uint32_t pitch, const uint8_t* bgra, bool flipY) {
                if (epoch.expired())
                    return;
                ExportJob::CapturedFrame f;
                const bool match = bgra && w == static_cast<uint32_t>(job->renderW) &&
                                   h == static_cast<uint32_t>(job->renderH) && pitch >= w * 4;
                if (match) {
                    {
                        std::lock_guard lk(job->capMutex);
                        if (!job->recycled.empty()) {
                            f.data = std::move(job->recycled.back());
                            job->recycled.pop_back();
                        }
                    }
                    f.data.resize(static_cast<size_t>(w) * h * 4);
                    if (!flipY && pitch == w * 4) {
                        std::memcpy(f.data.data(), bgra, f.data.size());
                    } else
                        for (uint32_t y = 0; y < h; y++) {
                            const uint8_t* src = bgra + static_cast<size_t>(flipY ? h - 1 - y : y) * pitch;
                            std::memcpy(f.data.data() + static_cast<size_t>(y) * w * 4, src,
                                        static_cast<size_t>(w) * 4);
                        }
                }
                {
                    std::lock_guard<std::mutex> lk(job->capMutex);
                    if (match)
                        job->ready.push_back(std::move(f));
                    else
                        job->sizeMismatch = true;
                }
                job->capCv.notify_all();
            });
        if (j.frame == j.written.load())
            j.lastProgress = Clock::now();
        j.frame++;
        j.phase = ExportJob::Phase::Captured;
    }

    void Studio::ExportOverlay(ui::Hud& h, int fbW, int fbH) {
        ExportJob& j = exportJob;
        const auto now = Clock::now();
        if (j.offscreen) {
            if (h.Overlay().HasOverlay())
                h.Overlay().ClearOverlay();
            return;
        }
        const bool visible = (!j.screenshot && (j.phase == ExportJob::Phase::Seeking ||
                                                j.phase == ExportJob::Phase::Draining ||
                                                (j.phase == ExportJob::Phase::Settle && j.frame == 0)));
        if (!visible) {
            if (h.Overlay().HasOverlay())
                h.Overlay().ClearOverlay();
            return;
        }
        const bool rebuild = !j.hasOverlay || now - j.lastOverlay > kProgressInterval;
        if (!rebuild) {
            std::string error;
            if (!h.Overlay().HasOverlay() && !h.Overlay().SetOverlay(j.overlay, error))
                Log("ui", "export overlay: {}", error);
            h.UpdateOverlay(fbW, fbH, options.guiScale);
            return;
        }
        j.lastOverlay = now;
        const long long done = j.written.load();
        const double elapsed = std::chrono::duration<double>(now - j.realStart).count();
        const double perFrame = done > 0 ? elapsed / static_cast<double>(done) : 0.0;
        const double eta = perFrame * static_cast<double>(j.total - done);
        ui::PanelModel m;
        m.progress = static_cast<float>(done) / static_cast<float>(std::max<long long>(1, j.total));
        const auto info = [&](const std::string& a, const std::string& b) {
            ui::PanelRow r;
            r.kind = ui::PanelRow::Kind::Info;
            r.label = a;
            r.value = b;
            m.rows.push_back(r);
        };
        m.exportLayer = j.offscreen;
        m.title = "Exporting";
        m.status =
            "Frame " + std::to_string(std::min(done + 1, j.total)) + "/" + std::to_string(j.total) + "   " +
            Num(100.0 * static_cast<double>(done) / static_cast<double>(std::max<long long>(1, j.total)), 0) +
            "%";
        info("Time left",
             done > 2 && elapsed > 0.5 ? ui::FormatReplayTime(eta * 1000.0) : std::string("estimating..."));
        ui::PanelRow esc;
        esc.kind = ui::PanelRow::Kind::Info;
        esc.label = "Press Esc to cancel";
        m.rows.push_back(esc);
        const auto [scale, guiW, guiH] = ui::OverlayViewport(h, fbW, fbH);
        std::string error;
        m.scroll = 0;
        j.overlay = ui::BuildPanel(m, guiW, guiH);
        j.hasOverlay = true;
        if (!h.Overlay().SetOverlay(j.overlay, error))
            Log("ui", "export overlay: {}", error);
        h.UpdateOverlay(fbW, fbH, options.guiScale);
    }
}
