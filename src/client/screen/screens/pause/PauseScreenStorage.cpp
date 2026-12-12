#include "client/screen/screens/ScreenInternal.hpp"
#include "client/screen/screens/pause/PauseFrame.hpp"
#include <algorithm>
#include <cstdio>
#include "util/Strings.hpp"
#include "util/Utf8.hpp"
#include "util/Log.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/Scene.hpp"
#include "client/ui/ModCardLayout.hpp"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace perlin::screen {
    namespace {
        void SyncStorageJournal() {
#ifdef __EMSCRIPTEN__
            // clang-format off
            EM_ASM({
                if (Module.perlinSaveState)
                    Module.perlinSaveState();
            });
            // clang-format on
#endif
        }
    }
    void PauseScreen::UpdateStoragePage(PauseFrame& f, const PackMenuInput& in) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        auto& m = storageUi;
        auto& assets = ui::UiAssets::Instance();
        const auto root = std::filesystem::path(paths::DataDir());
        const auto clearIcons = [&] {
            for (const auto& key : m.iconKeys)
                assets.EraseHead(key);
            m.iconKeys.clear();
            ++m.iconRevision;
        };
        const auto refresh = [&] {
            if (m.scan.valid())
                return;
            const auto language = services.options.language;
            m.confirming = false;
            m.status = "Measuring cache files...";
#ifdef __EMSCRIPTEN__
            // MEMFS metadata is local; avoid requiring a new worker just to scan it.
            clearIcons();
            m.inventory = storage::ScanWithPackMetadata(root, language);
            m.status = m.inventory.incomplete ? "Some inaccessible files were skipped." : "";
#else
            m.scan = std::async(std::launch::async, [root, language] {
                return storage::ScanWithPackMetadata(root, language);
            });
#endif
            optionsUi.signature.clear();
        };
        if (!m.initialized) {
            m.initialized = true;
            m.queued = storage::ReadPending(root);
            m.selected = m.queued;
            m.scroll = 0;
            refresh();
        }
        if (m.scan.valid() && m.scan.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                clearIcons();
                m.inventory = m.scan.get();
                m.status = m.inventory.incomplete ? "Some inaccessible files were skipped." : "";
            } catch (const std::exception&) {
                m.inventory = {};
                m.status = "Could not read the cache. Try Refresh.";
            }
            optionsUi.signature.clear();
        }
        const bool busy = m.scan.valid();
        const auto& entries = m.inventory.entries;
        uint64_t total = 0, selectedBytes = 0;
        size_t selectedCount = 0;
        for (const auto& e : entries) {
            total += e.bytes;
            if (m.selected.contains(e.key)) {
                selectedBytes += e.bytes;
                ++selectedCount;
            }
        }
        const float width = std::min(560.0f, std::max(60.0f, float(guiW) - 24));
        const float x = std::floor((guiW - width) * .5f);
        const float top = 51, bottom = std::max(top + 1, float(guiH) - 66);
        const float listH = bottom - top, pitch = 56;
        const float content = 4 + pitch * entries.size();
        const float maxScroll = std::max(0.0f, content - listH);
        const float bw = std::floor((width - 12) * .25f), by = float(guiH) - 26;
        const auto inside = [&](float bx, float y, float w, float h) {
            return in.gx >= bx && in.gx < bx + w && in.gy >= y && in.gy < y + h;
        };
        const auto toggle = [&](const std::string& key) {
            if (!m.selected.erase(key))
                m.selected.insert(key);
            m.confirming = false;
            optionsUi.signature.clear();
        };
        if (inside(x, top, width, listH))
            m.scroll -= in.wheel;
        m.scroll = std::clamp(m.scroll, 0.0f, maxScroll);
        const auto bar = ui::MakeScrollbar(x + width - 7, top, listH, content, m.scroll, maxScroll);
        const bool scrollConsumed = m.drag.Update(bar, in.gx, in.gy, in.click, down, m.scroll);
        if (in.click && !scrollConsumed) {
            if (inside(x + (bw + 4) * 3, by, bw, 20)) {
                m.confirming = false;
                m.initialized = false;
                clearIcons();
                LeavePackMenu(f);
                this->leftDown = down;
                return;
            }
            if (!busy && inside(x, by, bw, 20)) {
                if (!entries.empty() && selectedCount == entries.size())
                    m.selected.clear();
                else
                    for (const auto& e : entries)
                        m.selected.insert(e.key);
                m.confirming = false;
            } else if (inside(x + bw + 4, by, bw, 20)) {
                refresh();
            } else if (!busy && selectedCount && inside(x + (bw + 4) * 2, by, bw, 20)) {
                if (!m.confirming) {
                    m.confirming = true;
                    m.status =
                        "Confirm deletion of " + std::to_string(selectedCount) + " item(s) on next launch.";
                } else {
                    // Only entries actually measured and displayed can be newly scheduled.
                    auto keys = m.queued;
                    for (const auto& e : entries)
                        if (m.selected.contains(e.key))
                            keys.insert(e.key);
                    if (storage::WritePending(root, keys)) {
                        m.queued = std::move(keys);
                        SyncStorageJournal();
                        m.status = "Cleanup scheduled. Restart Perlin to free the space.";
                    } else
                        m.status = "Could not schedule cleanup. Nothing was deleted.";
                    m.confirming = false;
                }
            } else if (!m.queued.empty() &&
                       inside(x + width - std::min(132.0f, width), by - 22, std::min(132.0f, width), 20)) {
                if (storage::WritePending(root, {})) {
                    m.queued.clear();
                    SyncStorageJournal();
                    m.status = "Scheduled cleanup cancelled.";
                } else
                    m.status = "Could not cancel scheduled cleanup.";
                m.confirming = false;
            } else if (!busy && inside(x, top, width - (maxScroll > 0 ? 9 : 0), listH)) {
                const int row = static_cast<int>(std::floor((in.gy - top + m.scroll - 2) / pitch));
                if (row >= 0 && static_cast<size_t>(row) < entries.size())
                    toggle(entries[row].key);
            }
            optionsUi.signature.clear();
        }
        selectedBytes = 0;
        selectedCount = 0;
        for (const auto& e : entries)
            if (m.selected.contains(e.key)) {
                selectedBytes += e.bytes;
                ++selectedCount;
            }
        std::string signature = "storage:" + std::to_string(guiW) + ":" + std::to_string(guiH) + ":" +
                                std::to_string(static_cast<int>(m.scroll)) + ":" + std::to_string(busy) +
                                ":" + std::to_string(entries.size()) + ":" + std::to_string(total);
        if (signature != optionsUi.signature || !hud.Overlay().HasOverlay()) {
            optionsUi.signature = signature;
            ui::SceneDoc doc;
            doc.scene.theme = ui::Theme::Menu;
            ui::SceneBuilder b(doc.scene.nodes);
            ui::kit::Dim(b, float(guiW), float(guiH), 150);
            const auto label = [&](float bx, float y, float w, const std::string& text,
                                   const char* color = "", const char* cls = "t clip ellipsis nowrap") {
                auto& n = ui::kit::Label(b, bx, y, w, cls, ui::kit::Plain(text, color));
                n.h = 10;
            };
            const auto btn = [&](const char* id, float bx, float y, float w, const std::string& text,
                                 bool disabled = false) {
                ui::kit::Button(b, id, bx, y, w, ui::kit::Plain(text), disabled).cls += " ellipsis";
            };
            label(x, 6, width, i18n::TrOr("perlin.options.storage.title", "Storage"), "", "t clip c nowrap");
            label(x, 20, width,
                  storage::Size(total) + " cached  |  " + std::to_string(entries.size()) + " items");
            label(x, 33, width, "Caches only. Saves, accounts, mods and personal packs are protected.",
                  "#aaaaaa");
            ui::kit::Begin(b, x, top, width, listH, "panel");
            const float rw = width - 4 - (maxScroll > 0 ? 8 : 0);
            if (entries.empty())
                label(6, 8, rw - 12, busy ? "Scanning..." : "No cached files found.", "#aaaaaa");
            const size_t first = std::min(
                entries.size(), static_cast<size_t>(std::max(0.0f, std::floor((m.scroll - 2) / pitch))));
            for (size_t i = first; i < entries.size(); ++i) {
                const float y = 2 + pitch * i - m.scroll;
                if (y >= listH)
                    break;
                const auto& e = entries[i];
                const bool checked = m.selected.contains(e.key);
                ui::kit::Rect(b, 2, y, rw, pitch - 2, checked ? "#263a4acc" : "#1c1c1c99");
                ui::kit::Box(b, 2, y, rw, pitch - 2, "prow", "st" + std::to_string(i));
                ui::kit::Rect(b, 8, y + 8, 12, 12, "#888888ff");
                ui::kit::Rect(b, 9, y + 9, 10, 10, checked ? "#527d45ff" : "#242424ff");
                if (checked) {
                    ui::kit::Rect(b, 11, y + 14, 3, 2, "#ffffffff");
                    ui::kit::Rect(b, 13, y + 12, 4, 2, "#ffffffff");
                    ui::kit::Rect(b, 12, y + 15, 2, 1, "#ffffffff");
                }
                const float sizeW = std::min(76.0f, rw * .3f);
                const bool showIcon = rw >= 150;
                float textX = 26;
                if (showIcon) {
                    const std::string key = "storage:" + std::to_string(m.iconRevision) + ":" + e.key;
                    if (e.isPack && e.pack.hasIcon) {
                        if (m.iconKeys.insert(key).second)
                            assets.SetHead(key, e.pack.icon);
                        ui::kit::Image(b, 26, y + 5, 32, 32, "mchead:" + key);
                    } else {
                        ui::kit::Box(b, 26, y + 5, 32, 32, "noicon");
                    }
                    textX = 63;
                }
                const float titleW = std::max(1.0f, rw - textX - sizeW - 4);
                const float fullW = std::max(1.0f, rw - textX - 4);
                const std::string name =
                    e.isPack && e.pack.hasManifest && !e.pack.name.empty() ? e.pack.name : e.name;
                auto& title = ui::kit::Label(b, textX, y + 4, titleW, "t clip ellipsis nowrap",
                                             ui::kit::Formatted(EnsureUtf8(name)));
                title.h = 10;
                const std::string kind = e.category +
                                         (e.pack.version.empty() ? "" : " | v" + e.pack.version) +
                                         (e.metadataFromExtracted ? " | extracted metadata" : "");
                label(textX, y + 15, titleW, EnsureUtf8(kind), "#aaaaaa");
                label(textX, y + 26, fullW,
                      e.isPack
                          ? EnsureUtf8(
                                e.pack.description.empty() || e.pack.description == "pack.description"
                                    ? (e.pack.hasManifest ? "No pack description" : "Manifest unavailable")
                                    : e.pack.description)
                          : "Generated data",
                      "#aaaaaa");
                // Always show the exact cache key, independent of the manifest's claimed title.
                label(8, y + 41, rw - 12, EnsureUtf8(e.key), "#909090");
                label(rw - sizeW, y + 4, sizeW - 3, storage::Size(e.bytes), "", "t clip right nowrap");
                if (m.queued.contains(e.key))
                    label(rw - sizeW, y + 15, sizeW - 3, "Scheduled", "#f0ce72", "t clip right nowrap");
            }
            if (maxScroll > 0) {
                const auto drawBar = ui::MakeScrollbar(width - 7, 0, listH, content, m.scroll, maxScroll);
                ui::kit::Box(b, drawBar.x, drawBar.top, drawBar.w, drawBar.h, "track");
                ui::kit::Box(b, drawBar.x, drawBar.thumbY, drawBar.w, drawBar.thumbH, "thumb");
            }
            b.End();
            label(x, bottom + 3, width,
                  std::to_string(selectedCount) + " selected  |  " + storage::Size(selectedBytes));
            label(x, bottom + 14, width - (m.queued.empty() ? 0 : std::min(136.0f, width)),
                  m.status.empty()
                      ? (m.queued.empty() ? "Delete takes effect on restart."
                                          : std::to_string(m.queued.size()) + " items scheduled.")
                      : m.status,
                  "#aaaaaa");
            if (!m.queued.empty())
                btn("stcancel", x + width - std::min(132.0f, width), by - 22, std::min(132.0f, width),
                    "Cancel cleanup");
            btn("stall", x, by, bw,
                selectedCount && selectedCount == entries.size() ? "Deselect all" : "Select all",
                busy || entries.empty());
            btn("strefresh", x + bw + 4, by, bw, "Refresh", busy);
            btn("stdelete", x + 2 * (bw + 4), by, bw, m.confirming ? "Confirm" : "Delete",
                busy || selectedCount == 0);
            btn("stdone", x + 3 * (bw + 4), by, bw, "Done");
            SubmitPackOverlay(hud, doc, "storage");
        }
        hud.Overlay().MouseMove(in.gx, in.gy);
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        this->leftDown = down;
    }

}
