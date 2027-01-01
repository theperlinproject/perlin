#include "client/screen/PauseNavigation.hpp"
#include "util/PackPath.hpp"
#include "util/RemoveEntry.hpp"
#include "client/screen/screens/ScreenInternal.hpp"
#include "client/screen/screens/pause/PauseFrame.hpp"
#include <system_error>
#include <algorithm>
#include <cstdio>
#include "util/Strings.hpp"
#include "util/Utf8.hpp"
#include "util/Log.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/Scene.hpp"
namespace perlin::screen {
    namespace {
        std::string PackIconSource(const std::string& dir, const std::string& name, const PackMeta& meta,
                                   const char* fallback) {
            return meta.hasIcon ? "mchead:pack:" + dir + "/" + name : std::string(fallback);
        }
    }

    ui::McFont& PackMenuFont() {
        return ui::McFont::Instance();
    }

    void SubmitPackOverlay(ui::Hud& hud, const ui::SceneDoc& doc, const char* label) {
        std::string error;
        if (!hud.Overlay().SetOverlay(doc, error))
            Log("ui", "{} screen: {}", label, error);
    }

    void PauseScreen::OpenPackFolder(const std::string& dir) {
        if (services.pickFile("pack"))
            return;
        std::error_code e;
        std::filesystem::create_directories(dir, e);
        services.openUrl("file://" + std::filesystem::absolute(dir, e).generic_string());
    }

    void PauseScreen::LeavePackMenu(PauseFrame& f) {
        packUi.removing.clear();
        services.commitTexturePacks();
        services.options.Save();
        packUi.shaderPendingInit = false;
        if (this->view == pause_view::kMods)
            this->view = pause_view::kMenu;
        else
            optionsUi.page = options_page::kMain;
        optionsUi.signature.clear();
        this->signature.clear();
        f.hud.Overlay().ClearOverlay();
    }

    void PauseScreen::ListPacks(TimePoint now, const std::string& dir, bool allowMcpack) {
        if (now - packUi.foundAt < std::chrono::milliseconds(1000) && packUi.metaStampDir == dir)
            return;
        packUi.foundAt = now;
        packUi.metaStampDir = dir;
        packUi.foundCache.clear();
        std::error_code e;
        std::filesystem::create_directories(dir, e);
        for (const auto& entry : std::filesystem::directory_iterator(dir, e)) {
            // Texture pack names round-trip through UTF-8 settings and native paths.
            std::string name, ext;
            try {
                name =
                    allowMcpack ? paths::PackName(entry.path().filename()) : entry.path().filename().string();
                ext = str::Lower(paths::PackName(entry.path().extension()));
            } catch (const std::system_error&) {
                continue;
            }
            // What is left of a deleted pack that another program still had open.
            if (name.starts_with(".removed"))
                continue;
            if (entry.is_directory(e) || ext == ".zip" || (allowMcpack && ext == ".mcpack"))
                packUi.foundCache.push_back(std::move(name));
        }
        std::ranges::sort(packUi.foundCache);
    }

    const PackMeta& PauseScreen::PackMetaFor(const std::string& dir, const std::string& name) {
        const std::string path = dir + "/" + name;
        auto& slot = packUi.metaCache[path];
        std::string error;
        if (!paths::TryPack(dir, name, error, [&](const std::filesystem::path& native) {
                std::error_code e;
                const std::string stamp =
                    std::to_string(std::filesystem::is_directory(native, e)
                                       ? 0
                                       : std::filesystem::file_size(native, e)) +
                    ":" +
                    std::to_string(static_cast<long long>(
                        std::filesystem::last_write_time(native, e).time_since_epoch().count()));
                if (slot.stamp != stamp) {
                    slot.stamp = stamp;
                    slot.meta = ReadPackMeta(native, services.options.language);
                    if (slot.meta.hasIcon)
                        services.uiAssets.SetHead("pack:" + path, slot.meta.icon);
                }
                return true;
            })) {
            slot = {};
            slot.meta.name = name;
        }
        return slot.meta;
    }

    void PauseScreen::UpdatePackMenu(PauseFrame& f) {
        const float scale = static_cast<float>(f.scale);
        PackMenuInput in;
        in.gx = f.mx / scale;
        in.gy = f.my / scale;
        in.click = f.down && !this->leftDown && f.clickReady;
        in.wheel = host.inputManager.Scroll() * 20.0f;
        constexpr int kModsScrollPage = -2;
        const int page = view == pause_view::kOptions ? optionsUi.page : kModsScrollPage;
        if (packUi.scrollPage != page || !f.down) {
            packUi.scrollA.Reset();
            packUi.scrollB.Reset();
            storageUi.drag.Reset();
        }
        packUi.scrollPage = page;
        if (this->view == pause_view::kOptions && optionsUi.page == options_page::kResourcePacks)
            UpdateResourcePackPage(f, in);
        else if (this->view == pause_view::kOptions && optionsUi.page == options_page::kLanguage)
            UpdateLanguagePage(f, in);
        else if (this->view == pause_view::kOptions && optionsUi.page == options_page::kShaderPacks)
            UpdateShaderPackPage(f, in);
        else if (this->view == pause_view::kOptions && optionsUi.page == options_page::kStorage)
            UpdateStoragePage(f, in);
        else
            UpdateModsPage(f, in);
    }

    void PauseScreen::UpdateResourcePackPage(PauseFrame& f, const PackMenuInput& in) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        [[maybe_unused]] const float gx = in.gx, gy = in.gy, wheel = in.wheel;
        [[maybe_unused]] bool click = in.click;
        [[maybe_unused]] const auto inside = [&](float x, float y, float w, float h) {
            return gx >= x && gx < x + w && gy >= y && gy < y + h;
        };
        const std::string dir = paths::DataDir() + "/texturepacks";
        ListPacks(now, dir, true);
        if (!packUi.pendingInit) {
            packUi.pendingInit = true;
            packUi.pending = services.options.texturePacks;
        }
        std::vector<std::string> existing;
        for (const std::string& name : packUi.pending)
            if (std::ranges::find(packUi.foundCache, name) != packUi.foundCache.end())
                existing.push_back(name);
        packUi.pending = existing;
        std::vector<ui::PackEntry> avail, sel;
        std::vector<std::string> availNames;
        for (size_t i = 0; i < packUi.pending.size(); i++) {
            const std::string& name = packUi.pending[i];
            const PackMeta& m = PackMetaFor(dir, name);
            ui::PackEntry e;
            e.name = EnsureUtf8(m.name.empty() ? name : m.name);
            e.desc = m.description;
            e.icon = PackIconSource(dir, name, m, "textures/blocks/stone");
            e.canUnselect = true;
            e.canUp = i > 0;
            e.canDown = true;
            e.removable = true;
            e.adjustable = services.packChoices && m.options.Adjustable();
            sel.push_back(e);
        }
        {
            ui::PackEntry e;
            e.name = i18n::TrOr("perlin.packs.defaultName", "Default");
            e.desc =
                i18n::TrOr("perlin.packs.defaultDesc", "The default look and feel of Minecraft (built-in)");
            e.icon = "textures/blocks/grass_side_carried";
            sel.push_back(e);
        }
        for (const std::string& name : packUi.foundCache) {
            if (std::ranges::find(packUi.pending, name) != packUi.pending.end())
                continue;
            const PackMeta& m = PackMetaFor(dir, name);
            ui::PackEntry e;
            e.name = EnsureUtf8(m.name.empty() ? name : m.name);
            e.desc = m.description;
            e.icon = PackIconSource(dir, name, m, "textures/blocks/stone");
            e.canSelect = true;
            e.removable = true;
            avail.push_back(e);
            availNames.push_back(name);
        }
        const ui::PackScreenLayout l = ui::ComputePackScreenLayout(static_cast<int>(avail.size()),
                                                                   static_cast<int>(sel.size()), guiW, guiH);
        const ui::PackRemovalLayout question(guiW, guiH);
        ui::PackRemoval removal;
        if (!packUi.removing.empty()) {
            const std::string name = packUi.removing;
            const bool there = std::ranges::contains(packUi.foundCache, name);
            const auto pressed = [&](float x) {
                return click && inside(x, question.buttonY, question.buttonW, 20.0f);
            };
            if (!there || pressed(question.cancelX)) {
                packUi.removing.clear();
            } else if (pressed(question.confirmX)) {
                // The game lets go of a pack in use before its file is deleted.
                std::erase(packUi.pending, name);
                if (std::ranges::contains(services.options.texturePacks, name))
                    services.commitTexturePacks();
                packUi.removeError.clear();
                if (paths::TryPack(dir, name, packUi.removeError, [&](const std::filesystem::path& native) {
                        return paths::RemoveEntry(native, packUi.removeError);
                    })) {
                    packUi.removing.clear();
                    packUi.metaCache.erase(dir + "/" + name);
                }
                packUi.foundAt = {};
                optionsUi.signature.clear();
                this->leftDown = down;
                return;
            } else {
                const PackMeta& m = PackMetaFor(dir, name);
                removal.name = EnsureUtf8(m.name.empty() ? name : m.name);
                removal.title = i18n::TrOr("perlin.packs.delete", "Delete this resource pack?");
                removal.text = packUi.removeError.empty()
                                   ? i18n::TrOr("perlin.packs.deleteHint", "Its file is deleted for good.")
                                   : packUi.removeError;
                removal.cancel = i18n::TrOr("gui.cancel", "Cancel");
                removal.confirm = i18n::TrOr("perlin.packs.deleteConfirm", "Delete");
            }
            // Nothing behind the question reacts.
            click = false;
        }
        const bool overLeft = inside(l.leftX, l.top, l.panelW, l.bottom - l.top);
        const bool overRight = inside(l.rightX, l.top, l.panelW, l.bottom - l.top);
        if (overLeft)
            packUi.scrollActive -= wheel;
        else if (overRight)
            packUi.scrollAvailable -= wheel;
        packUi.scrollActive = std::clamp(packUi.scrollActive, 0.0f, l.maxScrollA);
        packUi.scrollAvailable = std::clamp(packUi.scrollAvailable, 0.0f, l.maxScrollB);
        const float h = l.bottom - l.top;
        const auto leftBar = ui::MakeScrollbar(l.leftX + l.panelW - 6, l.top, h, avail.size() * l.rowH + 4,
                                               packUi.scrollActive, l.maxScrollA);
        const auto rightBar = ui::MakeScrollbar(l.rightX + l.panelW - 6, l.top, h, sel.size() * l.rowH + 4,
                                                packUi.scrollAvailable, l.maxScrollB);
        if (packUi.scrollA.Update(leftBar, gx, gy, click, down, packUi.scrollActive))
            click = false;
        if (packUi.scrollB.Update(rightBar, gx, gy, click, down, packUi.scrollAvailable))
            click = false;
        std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + "p" +
                                std::to_string(static_cast<int>(packUi.scrollActive)) + "," +
                                std::to_string(static_cast<int>(packUi.scrollAvailable));
        for (const auto& e : avail)
            signature += "|" + e.name + e.desc + e.icon;
        signature += "#";
        for (const auto& e : sel)
            signature += "|" + e.name + e.desc + e.icon + (e.canUp ? "u" : "") + (e.adjustable ? "g" : "");
        signature += "#" + removal.name + "|" + removal.text;
        if (signature != optionsUi.signature || !hud.Overlay().HasOverlay()) {
            optionsUi.signature = signature;
            SubmitPackOverlay(
                hud,
                ui::BuildPackScreen(
                    avail, sel, i18n::TrOr("perlin.packs.title", "Resource Packs"),
                    i18n::TrOr("perlin.packs.hint", "Drag and drop files into this window to add packs"),
                    i18n::TrOr("perlin.packs.available", "Available"),
                    i18n::TrOr("perlin.packs.selected", "Selected"),
                    i18n::TrOr("perlin.packs.openFolder", "Open Pack Folder"), i18n::TrOr("gui.done", "Done"),
                    packUi.scrollActive, packUi.scrollAvailable, guiW, guiH, removal),
                "resource packs");
        }
        hud.Overlay().MouseMove(gx, gy);
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        if (click) {
            const float sbA = l.maxScrollA > 0 ? 6.0f : 0.0f, sbS = l.maxScrollB > 0 ? 6.0f : 0.0f;
            bool changed = false;
            const auto onTrash = [&](float x, float rowY) {
                return inside(x, rowY + ui::PackScreenLayout::kGearY, ui::PackScreenLayout::kGear,
                              ui::PackScreenLayout::kGear);
            };
            const auto askRemoval = [&](const std::string& name) {
                packUi.removing = name;
                packUi.removeError.clear();
                this->leftDown = down;
            };
            if (inside(l.openX, l.btnY, l.btnW, 20.0f)) {
                OpenPackFolder(dir);
            } else if (inside(l.doneX, l.btnY, l.btnW, 20.0f)) {
                LeavePackMenu(f);
                this->leftDown = down;
                return;
            } else if (gy >= l.top && gy < l.bottom) {
                for (int i = 0; i < static_cast<int>(packUi.pending.size()) && !changed; i++) {
                    const float y = l.RowY(i, packUi.scrollAvailable);
                    if (sel[static_cast<size_t>(i)].adjustable &&
                        inside(l.GearX(), y + ui::PackScreenLayout::kGearY, ui::PackScreenLayout::kGear,
                               ui::PackScreenLayout::kGear)) {
                        OpenPackSettings(packUi.pending[static_cast<size_t>(i)]);
                        hud.Overlay().ClearOverlay();
                        this->leftDown = down;
                        return;
                    }
                    if (onTrash(l.TrashX(true, sel[static_cast<size_t>(i)].adjustable), y)) {
                        askRemoval(packUi.pending[static_cast<size_t>(i)]);
                        return;
                    }
                    const float ix = l.rightX + 4.0f, iy = y + 1.0f;
                    if (!inside(ix, iy, 32.0f, 32.0f) ||
                        !inside(l.rightX, l.top, l.panelW - sbS, l.bottom - l.top))
                        continue;
                    const float jx = gx - ix, jy = gy - iy;
                    if (jx < 16.0f) {
                        packUi.pending.erase(packUi.pending.begin() + i);
                    } else if (jy < 16.0f) {
                        if (i > 0)
                            std::swap(packUi.pending[static_cast<size_t>(i)],
                                      packUi.pending[static_cast<size_t>(i - 1)]);
                    } else if (i + 1 < static_cast<int>(packUi.pending.size())) {
                        std::swap(packUi.pending[static_cast<size_t>(i)],
                                  packUi.pending[static_cast<size_t>(i + 1)]);
                    }
                    changed = true;
                }
                for (int i = 0; i < static_cast<int>(avail.size()) && !changed; i++) {
                    if (onTrash(l.TrashX(false, false), l.RowY(i, packUi.scrollActive))) {
                        askRemoval(availNames[static_cast<size_t>(i)]);
                        return;
                    }
                    if (inside(l.leftX + 4.0f, l.RowY(i, packUi.scrollActive) + 1.0f, 32.0f, 32.0f) &&
                        inside(l.leftX, l.top, l.panelW - sbA, l.bottom - l.top)) {
                        packUi.pending.insert(packUi.pending.begin(), availNames[static_cast<size_t>(i)]);
                        changed = true;
                    }
                }
            }
            if (changed)
                optionsUi.signature.clear();
        }
        this->leftDown = down;
    }

    void PauseScreen::UpdateLogsPage(PauseFrame& f) {
        const auto& font = PackMenuFont();
        const float gx = f.mx / static_cast<float>(f.scale), gy = f.my / static_cast<float>(f.scale);
        const bool clicked = f.down && !leftDown && f.clickReady;
        const bool initial = !logUi.initialized;
        auto layout = diagnostics::LayoutLog(f.guiW, f.guiH, logUi.lines.size());
        const bool following = initial || logUi.scroll >= layout.maxScroll - 1.0f;
        bool dirty = initial || logUi.width != f.guiW || logUi.fontVersion != font.Version();
        if (initial || f.now >= logUi.nextRead) {
            logUi.nextRead = f.now + std::chrono::seconds(1);
            auto next = diagnostics::ReadLogSnapshot(std::filesystem::path(paths::DataDir()) / "perlin.log");
            if (next != logUi.snapshot) {
                logUi.snapshot = std::move(next);
                dirty = true;
            }
        }
        if (dirty) {
            logUi.initialized = true;
            logUi.width = f.guiW;
            logUi.lines =
                diagnostics::WrapLog(logUi.snapshot.text, layout.width - 22.0f, [&font](uint32_t cp) {
                    return font.Advance(cp);
                });
            logUi.fontVersion = font.Version();
            layout = diagnostics::LayoutLog(f.guiW, f.guiH, logUi.lines.size());
            if (following)
                logUi.scroll = layout.maxScroll;
            optionsUi.signature.clear();
        }
        logUi.scroll = std::clamp(logUi.scroll - host.inputManager.Scroll() * 33.0f, 0.0f, layout.maxScroll);
        const auto bar =
            ui::MakeScrollbar(layout.x + layout.width - 8.0f, layout.top, layout.bottom - layout.top,
                              static_cast<float>(logUi.lines.size()) * layout.lineHeight + 8.0f, logUi.scroll,
                              layout.maxScroll);
        const bool barUsed = logUi.bar.Update(bar, gx, gy, clicked, f.down, logUi.scroll);
        if (!f.down)
            logUi.dragging = false;
        if (!barUsed && clicked && gx >= layout.x && gx < bar.x && gy >= layout.top && gy < layout.bottom) {
            logUi.dragging = true;
            logUi.lastY = gy;
        }
        if (logUi.dragging && f.down) {
            logUi.scroll = std::clamp(logUi.scroll + logUi.lastY - gy, 0.0f, layout.maxScroll);
            logUi.lastY = gy;
        }
        const bool canCopy = logUi.snapshot.available && !logUi.snapshot.text.empty();
        if (clicked && !barUsed && gy >= layout.buttonY && gy < layout.buttonY + 20.0f) {
            if (gx >= layout.doneX && gx < layout.doneX + layout.buttonW) {
                logUi = {};
                optionsUi.page = panelSaved ? options_page::kMain : options_page::kPerlin;
                optionsUi.signature.clear();
                f.hud.Overlay().ClearOverlay();
                leftDown = f.down;
                return;
            }
            if (gx >= layout.copyX && gx < layout.copyX + layout.buttonW && canCopy &&
                ui::TextEdit::CopyToClipboard(logUi.snapshot.text))
                logUi.copiedUntil = f.now + std::chrono::seconds(2);
        }
        const std::string status = !logUi.snapshot.available ? "perlin.log is not available"
                                   : logUi.snapshot.truncated
                                       ? "perlin.log (latest 256 KiB; earlier lines omitted)"
                                       : "perlin.log";
        const bool copied = f.now < logUi.copiedUntil;
        const std::string key = "logs:" + std::to_string(f.guiW) + "x" + std::to_string(f.guiH) + ":" +
                                std::to_string(static_cast<int>(logUi.scroll)) + (copied ? ":copied" : "");
        if (optionsUi.signature != key || !f.hud.Overlay().HasOverlay()) {
            optionsUi.signature = key;
            SubmitPackOverlay(f.hud,
                              ui::BuildLogScreen(logUi.lines, status, copied ? "Copy requested" : "Copy",
                                                 canCopy, logUi.scroll, f.guiW, f.guiH),
                              "logs");
        }
        f.hud.Overlay().MouseMove(gx, gy);
        f.hud.UpdateOverlay(f.fbW, f.fbH, services.options.guiScale);
        leftDown = f.down;
    }

    void PauseScreen::UpdateLanguagePage(PauseFrame& f, const PackMenuInput& in) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        [[maybe_unused]] const float gx = in.gx, gy = in.gy, wheel = in.wheel;
        [[maybe_unused]] bool click = in.click;
        [[maybe_unused]] const auto inside = [&](float x, float y, float w, float h) {
            return gx >= x && gx < x + w && gy >= y && gy < y + h;
        };
        const auto langs = i18n::Lang::Get().Languages();
        std::vector<std::string> rows;
        int selectedRow = -1;
        for (size_t i = 0; i < langs.size(); i++) {
            rows.push_back(langs[i].name.empty() ? langs[i].code : langs[i].name);
            if (langs[i].code == services.options.language)
                selectedRow = static_cast<int>(i);
        }
        const ui::ShaderScreenLayout l =
            ui::ComputeShaderScreenLayout(static_cast<int>(rows.size()), guiW, guiH);
        packUi.shaderScroll = std::clamp(packUi.shaderScroll - wheel, 0.0f, l.maxScroll);
        const auto bar = ui::MakeScrollbar(guiW / 2.0f + l.colW / 2 + 6, l.listTop, l.listBottom - l.listTop,
                                           l.contentH, packUi.shaderScroll, l.maxScroll);
        if (packUi.scrollA.Update(bar, gx, gy, click, down, packUi.shaderScroll))
            click = false;
        std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + "l" +
                                std::to_string(static_cast<int>(packUi.shaderScroll)) + "|" +
                                std::to_string(selectedRow) + "|" + std::to_string(PackMenuFont().Version()) +
                                "|";
        for (const auto& r : rows)
            signature += r + ";";
        if (signature != optionsUi.signature || !hud.Overlay().HasOverlay()) {
            optionsUi.signature = signature;
            SubmitPackOverlay(
                hud,
                ui::BuildLanguageScreen(
                    rows, selectedRow, i18n::TrHeading("options.language", "Language"),
                    i18n::TrOr("perlin.language.subtitle", "Language translations may not be 100% accurate"),
                    i18n::TrOr("gui.done", "Done"), packUi.shaderScroll, guiW, guiH),
                "language");
        }
        hud.Overlay().MouseMove(gx, gy);
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        if (click) {
            const float doneX = l.colX + (l.colW - 200.0f) / 2.0f;
            if (inside(doneX, l.row1Y + 12.0f, 200.0f, 20.0f)) {
                LeavePackMenu(f);
                this->leftDown = down;
                return;
            }
            if (gy >= l.listTop && gy < l.listBottom && gx >= l.colX && gx < l.colX + l.colW)
                for (int i = 0; i < static_cast<int>(rows.size()); i++) {
                    if (!inside(l.colX, l.RowY(i, packUi.shaderScroll), l.colW, 18.0f))
                        continue;
                    services.options.language = langs[static_cast<size_t>(i)].code;
                    i18n::Lang::Get().Configure(services.uiAssets.VanillaRoot(), paths::DataDir(),
                                                services.options.language);
                    services.options.Save();
                    this->signature.clear();
                    optionsUi.signature.clear();
                    break;
                }
        }
        this->leftDown = down;
    }

    void PauseScreen::UpdateShaderPackPage(PauseFrame& f, const PackMenuInput& in) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        [[maybe_unused]] const float gx = in.gx, gy = in.gy, wheel = in.wheel;
        [[maybe_unused]] bool click = in.click;
        [[maybe_unused]] const auto inside = [&](float x, float y, float w, float h) {
            return gx >= x && gx < x + w && gy >= y && gy < y + h;
        };
        const std::string dir = paths::DataDir() + "/shaderpacks";
        ListPacks(now, dir, false);
        if (std::ranges::find(packUi.foundCache, kBundledPackName) == packUi.foundCache.end())
            packUi.foundCache.insert(packUi.foundCache.begin(), kBundledPackName);
        if (std::ranges::find(packUi.foundCache, kPathTracingPackName) == packUi.foundCache.end())
            packUi.foundCache.insert(packUi.foundCache.begin() + 1, kPathTracingPackName);
        if (!packUi.shaderPendingInit) {
            packUi.shaderPendingInit = true;
            packUi.shaderPending = services.options.shaderPack;
            packUi.shaderPendingEnabled = !services.options.shaderPack.empty();
        }
        std::vector<std::string> rows;
        rows.push_back(i18n::TrOr("perlin.shaders.title", "Shaders") + ": " +
                       (packUi.shaderPendingEnabled ? i18n::TrOr("perlin.shaders.enabled", "Enabled")
                                                    : i18n::TrOr("perlin.shaders.disabled", "Disabled")));
        int selectedRow = -1;
        for (size_t i = 0; i < packUi.foundCache.size(); i++) {
            rows.push_back(packUi.foundCache[i]);
            if (packUi.shaderPendingEnabled && packUi.foundCache[i] == packUi.shaderPending)
                selectedRow = static_cast<int>(i) + 1;
        }
        const ui::ShaderScreenLayout l =
            ui::ComputeShaderScreenLayout(static_cast<int>(rows.size()) + 1, guiW, guiH);
        packUi.shaderScroll = std::clamp(packUi.shaderScroll - wheel, 0.0f, l.maxScroll);
        const auto bar = ui::MakeScrollbar(guiW / 2.0f + l.colW / 2 + 6, l.listTop, l.listBottom - l.listTop,
                                           l.contentH, packUi.shaderScroll, l.maxScroll);
        if (packUi.scrollA.Update(bar, gx, gy, click, down, packUi.shaderScroll))
            click = false;

        std::string progressText;
        float progress = -1.0f;
        {
            const RenderContext::JavaPackLoad load =
                services.renderer ? services.renderer->JavaShaderPackLoad() : RenderContext::JavaPackLoad{};
            if (!services.javaPackPending.empty()) {
                progress = 0.0f;
                progressText =
                    live ? i18n::TrOr("perlin.shaders.loadingTextures", "Loading the block textures...")
                         : i18n::TrOr("perlin.shaders.loadsInWorld",
                                      "The shader pack loads when you join a world");
                if (!live)
                    progress = -1.0f;
            } else if (load.active) {
                progress =
                    load.total > 0 ? static_cast<float>(load.done) / static_cast<float>(load.total) : 0.0f;
                progressText = i18n::TrOr("perlin.shaders.compiling", "Compiling shaders") + " " +
                               std::to_string(load.done) + "/" + std::to_string(load.total) +
                               (load.current.empty() ? std::string() : ": " + load.current);
            } else if (services.renderer && !services.renderer->JavaShaderPackError().empty() &&
                       packUi.shaderLoadWatch) {
                progressText = services.renderer->JavaShaderPackError();
            }
            if (progress < 0.0f && progressText.empty() && packUi.closeWhenLoaded) {
                packUi.closeWhenLoaded = false;
                packUi.shaderLoadWatch = false;
                LeavePackMenu(f);
                this->leftDown = down;
                return;
            }
            if (progress < 0.0f && progressText.empty())
                packUi.shaderLoadWatch = false;
        }
        const std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + "s" +
                                      std::to_string(static_cast<int>(packUi.shaderScroll)) + "|" +
                                      std::to_string(selectedRow) + "|" +
                                      std::to_string(packUi.shaderPendingEnabled) + "|" + progressText + "|" +
                                      std::to_string(static_cast<int>(progress * 200.0f)) + "|" + [&] {
                                          std::string s;
                                          for (const auto& r : rows)
                                              s += r + ";";
                                          return s;
                                      }();
        if (signature != optionsUi.signature || !hud.Overlay().HasOverlay()) {
            optionsUi.signature = signature;
            SubmitPackOverlay(
                hud,
                ui::BuildShaderScreen(
                    rows, selectedRow, 0, i18n::TrHeading("perlin.shaderPacks", "Shader Packs"),
                    i18n::TrOr("perlin.shaders.select", "Select"),
                    "+ " + i18n::TrOr("perlin.shaders.drag", "Drag and Drop Shader Packs to add"),
                    i18n::TrOr("perlin.shaders.openFolder", "Open Shader Pack Folder..."),
                    i18n::TrOr("perlin.shaders.settings", "Shader Pack Settings..."),
                    i18n::TrOr("perlin.shaders.cancel", "Cancel"),
                    i18n::TrOr("perlin.shaders.apply", "Apply"), i18n::TrOr("gui.done", "Done"),
                    packUi.shaderScroll, guiW, guiH, progressText, progress),
                "shader packs");
        }
        hud.Overlay().MouseMove(gx, gy);
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        const auto apply = [&]() {
            const std::string wanted = packUi.shaderPendingEnabled ? packUi.shaderPending : std::string();

            if (wanted == services.options.shaderPack &&
                (wanted.empty() || services.renderer->JavaShaderPackActive() ||
                 !services.javaPackPending.empty()))
                return;
            services.options.shaderPack = wanted;
            services.options.Save();
            services.applyShaderPack();
            packUi.shaderLoadWatch = true;
        };

        if (click) {
            if (inside(l.openX, l.row1Y, l.btnW1, 20.0f)) {
                OpenPackFolder(dir);
            } else if (inside(l.settingsX, l.row1Y, l.btnW1, 20.0f)) {
                apply();
                packUi.shaderPendingInit = false;
                optionsUi.page = options_page::kShaderSettings;
                optionsUi.sub = 0;
                optionsUi.signature.clear();
                hud.Overlay().ClearOverlay();
            } else if (inside(l.cancelX, l.row2Y, l.thirdW, 20.0f)) {
                LeavePackMenu(f);
                this->leftDown = down;
                return;
            } else if (inside(l.applyX, l.row2Y, l.thirdW, 20.0f)) {
                apply();
            } else if (inside(l.doneX, l.row2Y, l.thirdW, 20.0f)) {
                apply();

                const bool loading = (!services.javaPackPending.empty() && live) ||
                                     (services.renderer && services.renderer->JavaShaderPackLoad().active);
                if (loading) {
                    packUi.closeWhenLoaded = true;
                    optionsUi.signature.clear();
                } else {
                    LeavePackMenu(f);
                    this->leftDown = down;
                    return;
                }
            } else if (gy >= l.listTop && gy < l.listBottom && gx >= l.colX && gx < l.colX + l.colW) {
                for (int i = 0; i < static_cast<int>(rows.size()); i++) {
                    if (!inside(l.colX, l.RowY(i, packUi.shaderScroll), l.colW, 18.0f))
                        continue;
                    if (i == 0) {
                        packUi.shaderPendingEnabled = !packUi.shaderPendingEnabled;
                        if (packUi.shaderPendingEnabled && packUi.shaderPending.empty() &&
                            !packUi.foundCache.empty())
                            packUi.shaderPending = packUi.foundCache.front();
                        if (packUi.shaderPendingEnabled && packUi.shaderPending.empty())
                            packUi.shaderPendingEnabled = false;
                    } else {
                        packUi.shaderPending = packUi.foundCache[static_cast<size_t>(i - 1)];
                        packUi.shaderPendingEnabled = true;
                    }
                    optionsUi.signature.clear();
                    break;
                }
            }
        }
        this->leftDown = down;
    }

}
