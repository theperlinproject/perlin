#include "client/features/replay/PlaybackControls.hpp"
#include "client/features/replay/Studio.hpp"

#include "client/systems/bindings/Keys.hpp"
#include "client/systems/replay/ExportForm.hpp"
#include "client/ui/ReplayControls.hpp"
#include "client/ui/TextEdit.hpp"
#include "util/Log.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string_view>
#include <utility>

namespace perlin::replay {
    namespace fs = std::filesystem;

    namespace {
        using Clock = std::chrono::steady_clock;
        using ui::PanelRow;

        enum ExportTab { Video, Output, Advanced };

        struct QualityPreset {
            std::string_view id;
            const char* container;
            const char* codec;
            int crf;
        };

        constexpr QualityPreset kQualityPresets[] = {
            {"ex_fast", "mp4", "h264", 22},
            {"ex_sharp", "mp4", "h264", 16},
            {"ex_master", "mov", "prores", 12},
            {"ex_lossless", "mkv", "ffv1", 0},
        };

        const QualityPreset* FindQualityPreset(std::string_view id) {
            for (const auto& preset : kQualityPresets)
                if (preset.id == id)
                    return &preset;
            return nullptr;
        }

        void ApplyQualityPreset(ExportConfig& config, const QualityPreset& preset) {
            config.container = preset.container;
            config.codec = preset.codec;
            config.crf = preset.crf;
            config.bitrateKbps = 0;
            config.automaticHardware = config.container == "mp4";
            config.preset.clear();
            config.pixelFormat.clear();
            config.encoderOverride.clear();
            config.muxerOverride.clear();
            config.extensionOverride.clear();
            config.extraArgs.clear();
            config.transparent = false;
        }

        std::string Num(double v, int decimals = 0) {
            char buf[48];
            std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
            return buf;
        }
        PanelRow Header(const std::string& label) {
            PanelRow r;
            r.kind = PanelRow::Kind::Header;
            r.label = label;
            return r;
        }
        PanelRow Info(const std::string& label, const std::string& value = {}) {
            PanelRow r;
            r.kind = PanelRow::Kind::Info;
            r.label = label;
            r.value = value;
            return r;
        }
        PanelRow Cycle(const std::string& id, const std::string& label, const std::string& value,
                       bool enabled = true) {
            PanelRow r;
            r.kind = PanelRow::Kind::Cycle;
            r.id = id;
            r.label = label;
            r.value = value;
            r.enabled = enabled;
            return r;
        }
        PanelRow Field(const std::string& id, const std::string& label, const std::string& value,
                       bool focused, bool enabled = true) {
            PanelRow r;
            r.kind = PanelRow::Kind::Field;
            r.id = id;
            r.label = label;
            r.value = value;
            r.focused = focused;
            r.enabled = enabled;
            return r;
        }
        PanelRow Toggle(const std::string& id, const std::string& label, bool on, bool enabled = true) {
            PanelRow r;
            r.kind = PanelRow::Kind::Toggle;
            r.id = id;
            r.label = label;
            r.on = on;
            r.enabled = enabled;
            return r;
        }
        PanelRow Btn(const std::string& id, const std::string& label, bool enabled = true) {
            PanelRow r;
            r.kind = PanelRow::Kind::Button;
            r.id = id;
            r.label = label;
            r.enabled = enabled;
            return r;
        }

    }

    // A compressed, playable MP4 even on SDKs without H.264.
    void Studio::UsePlayableCodec(ExportConfig& config) {
        const auto* codec = ffmpeg::FindCodec(config.codec);
        if (exportUi.cat.available && config.container == "mp4" && config.encoderOverride.empty() && codec &&
            !ffmpeg::CodecAvailable(*codec, exportUi.cat) &&
            ffmpeg::CodecAvailable(*ffmpeg::FindCodec("mpeg4"), exportUi.cat)) {
            config.codec = "mpeg4";
            exportUi.status = "Selected MPEG-4 MP4 (previous codec not available)";
        }
    }

    void Studio::ExportOpenMenu() {
        ReleaseCameraInput();
        EditorFinishDrag();
        replayCtl.SetPaused(true);
        LoadExportConfig();
        exportUi.cfg.hideGui = replayUi.hideHud;
        if (replayUi.inMs >= 0 || replayUi.outMs >= 0)
            exportUi.cfg.range = RangeMode::InOut;
        else if (exportUi.cfg.range == RangeMode::InOut)
            exportUi.cfg.range = RangeMode::Whole;
        if (!exportUi.catQueried) {
            exportUi.catQueried = true;
            exportUi.cat = replay::ffmpeg::QueryPreferred();
        }
        exportUi.open = true;
        exportUi.scrollDrag.Reset();
        exportUi.tab = ExportTab::Video;
        exportUi.scroll = 0;
        exportUi.focus.clear();
        exportUi.signature.clear();
        exportUi.leftDown = true;
        exportUi.openedAt = Clock::now();
        exportUi.status.clear();
        exportUi.countFps = -1;
        UsePlayableCodec(exportUi.cfg);
        if (hud)
            hud->Overlay().ClearOverlay();
    }

    namespace {
        constexpr auto kEscapeGrace = std::chrono::milliseconds(120);
        constexpr auto kCaretBlink = std::chrono::milliseconds(500);
        constexpr size_t kStatusChars = 96;

        struct ExportPanelView {
            const replay::ExportConfig& cfg;
            const replay::ExportDerived& derived;
            const replay::ffmpeg::Catalog& catalog;
            const std::string& focus;
            std::map<std::string, std::string>& text;
            const replay::ffmpeg::Downloader* downloader;
            size_t queued;
            replay::CameraMode camera;
            long long frames;
        };

        PanelRow FieldRow(const ExportPanelView& v, const std::string& id, const std::string& label,
                          bool enabled = true) {
            const bool focused = v.focus == id;
            return Field(id, label, focused ? v.text[id] : replay::ExportFieldText(v.cfg, id), focused,
                         enabled);
        }

        std::string ContainerLabel(const ExportPanelView& v, const replay::ffmpeg::Container& container) {
            std::string label = container.label;
            if (v.catalog.available && !container.imageSequence && !container.muxer.empty() &&
                !v.catalog.HasMuxer(container.muxer))
                label += " (unavailable)";
            return label;
        }

        std::string CodecLabel(const ExportPanelView& v) {
            const replay::ffmpeg::Codec* codec = v.derived.codec;
            std::string label = codec ? codec->label : v.cfg.codec;
            if (codec && v.catalog.available && !ffmpeg::CodecAvailable(*codec, v.catalog))
                label += " (missing)";
            return label;
        }

        void AddVideoTab(ui::PanelModel& m, const ExportPanelView& v) {
            const replay::ExportConfig& c = v.cfg;
            const replay::ExportDerived& d = v.derived;
            m.rows.push_back(Info("Output", std::to_string(c.width) + "x" + std::to_string(c.height) + " | " +
                                                FpsLabel(c.fps) + " FPS | " +
                                                Num(static_cast<double>(v.frames) / c.fps, 2) + " seconds"));
            m.rows.push_back(
                v.catalog.available
                    ? Info(v.catalog.builtin ? "FFmpeg (built in)" : "FFmpeg (external)", "Ready")
                    : Info("FFmpeg unavailable", "PNG or explicit legacy AVI only"));
            m.rows.push_back(Header("Quick quality presets"));
            m.rows.push_back(Btn("ex_fast", "Fast MP4 / small file", v.catalog.available));
            m.rows.push_back(Btn("ex_sharp", "High quality MP4 / recommended", v.catalog.available));
            m.rows.push_back(Btn("ex_master", "Editing master / ProRes HQ",
                                 v.catalog.available &&
                                     ffmpeg::CodecAvailable(*ffmpeg::FindCodec("prores"), v.catalog) &&
                                     v.catalog.HasMuxer("mov")));
            m.rows.push_back(Btn("ex_lossless", "Pixel-perfect RGB / FFV1",
                                 v.catalog.available &&
                                     ffmpeg::CodecAvailable(*ffmpeg::FindCodec("ffv1"), v.catalog) &&
                                     v.catalog.HasMuxer("matroska")));
            m.rows.push_back(Header("Format and quality"));
            m.rows.push_back(Cycle("ex_container", "Container", ContainerLabel(v, *d.container)));
            if (!d.imageSequence && !d.custom)
                m.rows.push_back(Cycle("ex_codec", "Codec", CodecLabel(v)));
            else if (d.custom)
                m.rows.push_back(Info("Set encoder and muxer on the Advanced tab"));
            m.rows.push_back(
                Toggle("ex_hw", "Automatic GPU encoding", c.automaticHardware, !d.imageSequence));
            if (!d.imageSequence && !d.custom && d.codec && d.codec->usesCrf)
                m.rows.push_back(Cycle("ex_crf", "Quality (lower = better)", std::to_string(c.crf)));
            m.rows.push_back(Header("Picture"));
            m.rows.push_back(
                Cycle("ex_res", "Resolution",
                      replay::ResolutionPresets()[static_cast<size_t>(d.resolutionPreset)].label));
            m.rows.push_back(Cycle("ex_aspect", "Aspect ratio", d.aspect->label));
            m.rows.push_back(FieldRow(v, "ex_w", "Width"));
            m.rows.push_back(FieldRow(v, "ex_h", "Height"));
            m.rows.push_back(Cycle("ex_fpsp", "Frame rate",
                                   d.fpsPreset >= 0 ? replay::FpsLabel(c.fps) + " fps" : "Custom"));
            m.rows.push_back(FieldRow(v, "ex_fps", "FPS (any value)"));
            if (c.fps > 120)
                m.rows.push_back(
                    Info("High FPS", "Player may not decode at full speed; output timing is fixed"));
            m.rows.push_back(
                Cycle("ex_ssaa", "Supersampling", c.ssaa == 1 ? "Off" : std::to_string(c.ssaa) + "x"));
            m.rows.push_back(Info("Native render", std::to_string(c.width * c.ssaa) + "x" +
                                                       std::to_string(c.height * c.ssaa) +
                                                       " (no dynamic resolution)"));
        }

        void AddOutputTab(ui::PanelModel& m, const ExportPanelView& v) {
            using replay::CameraMode;
            const replay::ExportConfig& c = v.cfg;
            static const char* const kRange[] = {"Whole replay", "Between in / out points",
                                                 "Custom (seconds)"};
            m.rows.push_back(Header("Range"));
            m.rows.push_back(Cycle("ex_range", "Range", kRange[static_cast<int>(c.range)]));
            if (c.range == replay::RangeMode::Custom) {
                m.rows.push_back(FieldRow(v, "ex_start", "Start (s)"));
                m.rows.push_back(FieldRow(v, "ex_end", "End (s)"));
            }
            m.rows.push_back(Info("Replay span", ui::FormatReplayTime(v.derived.rangeStartMs) + " - " +
                                                     ui::FormatReplayTime(v.derived.rangeEndMs)));
            m.rows.push_back(Info("Output", std::to_string(v.frames) + " frames, " +
                                                Num(static_cast<double>(v.frames) / c.fps, 1) + " s"));
            m.rows.push_back(Header("Rendering"));
            m.rows.push_back(Toggle("ex_gui", "Hide GUI", c.hideGui));
            if (ffmpeg::SoundEncoder(c.container, c.muxerOverride).empty())
                m.rows.push_back(Info("Game sound", "Not possible in this format"));
            else
                m.rows.push_back(Toggle("ex_sound", "Game sound", c.sound));
            m.rows.push_back(Info("Camera", std::string(v.camera == CameraMode::Keyframes ? "keyframe path"
                                                        : v.camera == CameraMode::Follow  ? "recorded player"
                                                                                          : "free camera")));
            m.rows.push_back(Header("File"));
            m.rows.push_back(FieldRow(v, "ex_name", "File name"));
            m.rows.push_back(FieldRow(v, "ex_dir", "Folder"));
            m.rows.push_back(Info("Saves to", replay::ExportDirectory(c)));
            m.rows.push_back(Info("Name tags", "{replay} {date} {time} {res} {fps}"));
            m.rows.push_back(Btn("ex_openfolder", "Open export folder"));
        }

        void AddAdvancedTab(ui::PanelModel& m, const ExportPanelView& v) {
            const replay::ExportConfig& c = v.cfg;
            const replay::ExportDerived& d = v.derived;
            const replay::ffmpeg::Catalog& cat = v.catalog;
            const bool seq = d.imageSequence;
            m.rows.push_back(Header("Quality"));
            m.rows.push_back(Cycle(
                "ex_crf", "Quality (CRF)",
                std::to_string(c.crf) + (c.bitrateKbps > 0 ? " (ignored)" : "") + "  lower = better", !seq));
            m.rows.push_back(FieldRow(v, "ex_br", "Bitrate kbps (0=CRF)", !seq));
            m.rows.push_back(Header("Encoder options"));
            m.rows.push_back(FieldRow(v, "ex_preset", "Encoder preset", !seq));
            m.rows.push_back(FieldRow(v, "ex_pix", "Pixel format", !seq));
            m.rows.push_back(FieldRow(v, "ex_enc", d.custom ? "Encoder (required)" : "Encoder override"));
            m.rows.push_back(FieldRow(v, "ex_mux", "Muxer override"));
            m.rows.push_back(FieldRow(v, "ex_ext", "File extension"));
            m.rows.push_back(FieldRow(v, "ex_extra", "Extra ffmpeg args"));
            m.rows.push_back(Header(cat.builtin ? "Built-in encoders" : "FFmpeg"));
            if (cat.available) {
                m.rows.push_back(Info("Found", cat.path));
                m.rows.push_back(Info("Encoders / muxers", std::to_string(cat.encoders.size()) + " / " +
                                                               std::to_string(cat.muxers.size())));
            } else {
                const std::string dir = replay::ExportDirectory(c);
                m.rows.push_back(Info("ffmpeg was not found"));
                m.rows.push_back(Info("Put ffmpeg(.exe) in", dir.substr(0, dir.rfind('/')).substr(0, 60)));
            }
            const bool downloading = v.downloader && v.downloader->Running();
            if (replay::ffmpeg::Downloader::Supported()) {
                if (cat.builtin)
                    m.rows.push_back(Info("Optional tool", "Only needed for imported media layers"));
                m.rows.push_back(Btn(
                    "ex_dl",
                    downloading
                        ? "Downloading FFmpeg " + Num(std::max(0.0f, v.downloader->Progress()) * 100.0f) + "%"
                        : (cat.builtin ? "Install optional media tool" : "Download FFmpeg (about 150 MB)"),
                    !downloading));
            }
            if (!cat.builtin)
                m.rows.push_back(Btn("ex_recheck", "Check for ffmpeg again"));
            if (v.queued > 0) {
                m.rows.push_back(Header("Queue"));
                m.rows.push_back(Info("Waiting jobs", std::to_string(v.queued)));
                m.rows.push_back(Btn("ex_clearq", "Clear queue"));
            }
        }
    }

    void Studio::ExportCloseMenu(ui::Hud& h, TimePoint now) {
        ExportUi& u = exportUi;
        u.open = false;
        input.SetTextMode(false);
        ReleaseCameraInput();
        editorUi.leftDown = true;
        editorUi.openedAt = now;
        u.focus.clear();
        SaveExportConfig();
        h.Overlay().ClearOverlay();
        replayUi.signature.clear();
        replayUi.openedAt = now;
        replayUi.leftDown = true;
    }

    void Studio::ExportPollDownload() {
        ExportUi& u = exportUi;
        if (!u.downloader || !u.downloader->Finished() || u.downloadHandled)
            return;
        u.downloadHandled = true;
        u.downloader->Join();
        if (!u.downloader->Succeeded()) {
            u.status = u.downloader->Status();
            return;
        }
        u.cat = ffmpeg::QueryPreferred();
        const auto mediaTool = ffmpeg::Query(ffmpeg::FindExecutable());
        u.status = mediaTool.available ? "Optional FFmpeg media tool is ready"
                                       : "FFmpeg installed but could not be started";
    }

    bool Studio::ExportTyped(ui::Hud& h, TimePoint now) {
        ExportUi& u = exportUi;
        for (const auto& t : inputManager.TakeTyped()) {
            if (!t.character && t.key == Key::Escape) {
                if (!u.focus.empty()) {
                    u.focus.clear();
                } else if (now - u.openedAt > kEscapeGrace) {
                    ExportCloseMenu(h, now);
                    return true;
                }
            } else if (!u.focus.empty()) {
                std::string& buf = u.text[u.focus];
                if (!t.character && (t.key == Key::Enter || t.key == Key::Tab))
                    u.focus.clear();
                else
                    ui::TextEdit::Focused().Apply(t, buf);
                if (!u.focus.empty())
                    replay::CommitExportField(u.cfg, u.focus, buf);
            }
        }
        return false;
    }

    void Studio::ExportOpenFolder() {
        std::error_code ec;
        std::string directory = replay::ExportDirectory(exportUi.cfg);
        fs::create_directories(directory, ec);
        host.OpenUrl(paths::FileUrl(std::move(directory)));
    }

    bool Studio::ExportClick(ui::Hud& h, const std::string& hover, const replay::ExportDerived& d,
                             TimePoint now) {
        ExportUi& u = exportUi;
        const bool havePlayback = replayCtl.Playing();
        bool refocus = false;
        std::string base;
        int dir = 0;
        if (hover.starts_with(ui::kPanelTabPrefix)) {
            u.tab = std::clamp(std::atoi(hover.c_str() + std::string_view(ui::kPanelTabPrefix).size()),
                               int(ExportTab::Video), int(ExportTab::Advanced));
            u.scroll = 0;
        } else if (replay::IsExportTextField(hover)) {
            u.focus = hover;
            u.text[hover] = replay::ExportFieldText(u.cfg, hover);
            refocus = true;
        } else if (replay::SplitCycleId(hover, base, dir)) {
            replay::StepExportOption(u.cfg, base, dir, input.IsKeyDown(Key::Shift), d);
        } else if (hover == "ex_hw") {
            u.cfg.automaticHardware = !u.cfg.automaticHardware;
        } else if (const auto* preset = FindQualityPreset(hover)) {
            auto& c = u.cfg;
            ApplyQualityPreset(c, *preset);
            if (c.codec == "h264" && !ffmpeg::CodecAvailable(*ffmpeg::FindCodec("h264"), u.cat)) {
                c.codec = "mpeg4";
                u.status = "MP4 / MPEG-4 (H.264 unavailable)";
            } else
                u.status = "Quality preset applied";
        } else if (hover == "ex_gui") {
            u.cfg.hideGui = !u.cfg.hideGui;
        } else if (hover == "ex_sound") {
            u.cfg.sound = !u.cfg.sound;
        } else if (hover == "ex_lastoutput") {
            if (u.published)
                host.ShowMedia(u.lastOutput);
            else
                host.OpenUrl(paths::FileUrl(u.lastOutput));
        } else if (hover == "ex_openfolder") {
            ExportOpenFolder();
        } else if (hover == "ex_dl") {
            if (!u.downloader)
                u.downloader = std::make_unique<replay::ffmpeg::Downloader>();
            u.downloadHandled = false;
            u.downloader->Start();
            u.status = "Downloading ffmpeg...";
        } else if (hover == "ex_recheck") {
            u.cat = ffmpeg::QueryPreferred();
            u.status = u.cat.available ? "ffmpeg found" : "ffmpeg still not found";
        } else if (hover == "ex_clearq") {
            u.queue.clear();
        } else if (hover == "ex_close") {
            ExportCloseMenu(h, now);
            return true;
        } else if ((hover == "ex_export" || hover == "ex_shot") && havePlayback) {
            SaveExportConfig();
            ExportRequest req;
            req.cfg = u.cfg;
            req.screenshot = hover == "ex_shot";
            if (ExportStart(req))
                return true;
        } else if (hover == "ex_queue" && havePlayback) {
            ExportRequest req;
            req.cfg = u.cfg;
            u.queue.push_back(req);
            u.status = "Added to queue (" + std::to_string(u.queue.size()) + ")";
        }
        if (!refocus)
            u.focus.clear();
        u.signature.clear();
        return false;
    }

    bool Studio::UpdateExportMenu(ui::Hud& h, int fbW, int fbH) {
        ExportUi& u = exportUi;
        replay::ExportConfig& c = u.cfg;
        const auto now = Clock::now();
        const int scale = ui::ReplayEditorScale(fbW, fbH, options.guiScale);
        const int guiW = fbW / scale, guiH = fbH / scale;

        ExportPollDownload();
        if (now - u.caretAt > kCaretBlink) {
            u.caretAt = now;
            u.caret = !u.caret;
        }
        if (ExportTyped(h, now))
            return true;
        if (const float wheel = inputManager.Scroll(); wheel != 0.0f)
            u.scroll = std::max(0, u.scroll - static_cast<int>(std::lround(wheel)));

        const double dur = replayCtl.DurationMs();
        const replay::ExportDerived d = replay::DeriveExportForm(c, dur, replayUi.inMs, replayUi.outMs);
        // Speed-keyframe timelines can contain millions of output frames. Recount
        // only when the range/rate changes, never on every UI redraw.
        if (u.countFps != c.fps || u.countStart != d.rangeStartMs || u.countEnd != d.rangeEndMs) {
            u.countFps = c.fps;
            u.countStart = d.rangeStartMs;
            u.countEnd = d.rangeEndMs;
            u.countFrames = d.rangeEndMs > d.rangeStartMs
                                ? replay::CountExportFrames(timeline, d.rangeStartMs, d.rangeEndMs, c.fps)
                                : 0;
        }
        const long long frames = u.countFrames;

        ui::PanelModel m;
        m.title = "Export video";
        m.studio = true;
        m.status = u.status.size() > kStatusChars ? u.status.substr(0, kStatusChars) + "..." : u.status;
        m.tabs = {"Video & quality", "Range & file", "Advanced"};
        m.tab = u.tab;
        m.caret = u.caret;
        const ExportPanelView view{
            c, d, u.cat, u.focus, u.text, u.downloader.get(), u.queue.size(), replayCtl.cameraMode, frames};
        if (u.tab == ExportTab::Video)
            AddVideoTab(m, view);
        else if (u.tab == ExportTab::Output) {
            AddOutputTab(m, view);
            if (!u.lastOutput.empty())
                m.rows.push_back(Btn("ex_lastoutput", "Open / download last export"));
        } else
            AddAdvancedTab(m, view);
        const bool havePlayback = replayCtl.Playing();
        m.buttons = {{"ex_export", "Export", havePlayback},
                     {"ex_queue", "Queue", havePlayback},
                     {"ex_shot", "Screenshot", havePlayback},
                     {"ex_close", "Close", true}};
        const ui::PanelLayout layout = ui::ComputePanelLayout(m, guiW, guiH);
        u.scroll = std::clamp(u.scroll, 0, std::max(0, static_cast<int>(m.rows.size()) - layout.visibleRows));
        const bool down = input.IsMouseDown(Mouse::Left);
        const bool scrollConsumed = u.scrollDrag.Update(
            ui::PanelScrollbar(layout, static_cast<int>(m.rows.size()), u.scroll),
            input.MouseX() / static_cast<float>(scale), input.MouseY() / static_cast<float>(scale),
            down && !u.leftDown && now - u.openedAt > kClickGrace, down, u.scroll);
        m.scroll = u.scroll;
        const ui::SceneDoc doc = ui::BuildPanel(m, guiW, guiH);
        if (const std::string dump = ui::DumpScene(doc); dump != u.signature || !h.Overlay().HasOverlay()) {
            u.signature = dump;
            std::string error;
            if (!h.Overlay().SetOverlay(doc, error))
                Log("ui", "export panel: {}", error);
        }
        h.Overlay().MouseMove(input.MouseX() / static_cast<float>(scale),
                              input.MouseY() / static_cast<float>(scale));
        h.UpdateOverlay(fbW, fbH, ui::ReplayEditorScale(fbW, fbH, options.guiScale));

        if (!scrollConsumed && !down && u.leftDown && now - u.openedAt > kClickGrace &&
            ExportClick(h, h.Overlay().OverlayHover(), d, now))
            return true;
        u.leftDown = down;
        return true;
    }
}
