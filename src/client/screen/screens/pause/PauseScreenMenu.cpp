#include "client/screen/PauseNavigation.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "util/Env.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/screen/screens/ScreenInternal.hpp"
#include "client/screen/screens/pause/PauseFrame.hpp"
#include "client/screen/screens/title/WardrobeController.hpp"
#include <algorithm>
#include <map>
#include "options/OptionsModel.hpp"
#include "util/Log.hpp"

namespace perlin::screen {
    namespace {
        int PreviewPauseView() {
            if (!PERLIN_ENV("PERLIN_PREVIEW_OPTIONS"))
                return pause_view::kMenu;
            if (std::string_view(PERLIN_ENV("PERLIN_PREVIEW_OPTIONS")) == "report")
                return pause_view::kReport;
            if (std::string_view(PERLIN_ENV("PERLIN_PREVIEW_OPTIONS")) == "safe-area")
                return pause_view::kSafeArea;
            if (PERLIN_ENV("PERLIN_PREVIEW_OPTIONS")[0] == 'w')
                return pause_view::kWorld;
            if (PERLIN_ENV("PERLIN_PREVIEW_OPTIONS")[0] == 'm')
                return pause_view::kMods;
            if (PERLIN_ENV("PERLIN_PREVIEW_OPTIONS")[0] == 'd')
                return pause_view::kWardrobe;
            return pause_view::kOptions;
        }
    }

    Claim PauseScreen::Update(Frame& frame) {
        UpdatePauseScreen(frame.hud, frame.live, frame.fbW, frame.fbH);
        return Claim::None;
    }

    bool PauseScreen::WantsKeyboard() const {
        if (!IsOpen() || optionsUi.bindCapture >= 0)
            return false;
        if (WritesReport() || optionsUi.typingRow >= 0)
            return true;
        switch (view) {
        case pause_view::kOptions:
            return optionsUi.page == options_page::kMain && (panel.focused || panel.profiles.naming);
        case pause_view::kMods:
            return packUi.browser.focused || !packUi.script.path.empty();
        case pause_view::kWardrobe:
            return wardrobe.panel.Typing();
        case pause_view::kScreenshots:
            return gallery.focus;
        default:
            return false;
        }
    }

    void PauseScreen::Leave(GameSession* live) {
        OverlayScreen::Leave(live);
        if (view != pause_view::kMenu) {
            if (view == pause_view::kOptions && optionsUi.page == options_page::kModSettings)
                services.manager.SettingsClosed(services.modRequest.settingsFor);
            if (view == pause_view::kOptions && optionsUi.page == options_page::kPackSettings)
                ClosePackSettings();
            KeepClosedPanel();
            services.commitTexturePacks();
            services.options.Save();
        }
        CloseModEditor();
        CloseAdvancements(live);
        if (view == pause_view::kScreenshots)
            gallery.Clear();
        reportForm.Focus(report_form::Field::None);
        myReports = {};
        safeAreaBack = pause_view::kMenu;
        safeAreaDrag = -1;
        packUi.browser.focused = false;
        packUi.removing.clear();
        packUi.shaderPendingInit = packUi.closeWhenLoaded = false;
        optionsUi.bindCapture = optionsUi.typingRow = optionsUi.drag = -1;
        optionsUi.touchEditing = optionsUi.touchEditSeen = false;
        optionsUi.signature.clear();
        host.input.SetPadCapture(false);
        if (services.title.options) {
            services.title.options = false;
            services.title.signature.clear();
        }
        view = pause_view::kMenu;
    }

    void PauseScreen::UpdatePauseScreen(ui::Hud& hud, GameSession* live, int fbW, int fbH) {
        const bool preview = PERLIN_ENV("PERLIN_PREVIEW_PAUSE") != nullptr;
        const auto now = Clock::now();
        // A server keeps running behind the menu, so only a singleplayer world pauses by itself.
        const bool focusPause = host.input.TakeFocusPause() && services.inSingleplayer();
        const bool canOpen = (live || preview) && !host.screens.IsOpen(Id::Death) &&
                             !host.screens.IsOpen(Id::Form) && !host.screens.IsOpen(Id::Inventory) &&
                             !host.chat.IsOpen() && !host.screens.IsOpen(Id::Bed);
        const bool titlePage = services.title.active && this->IsOpen();
        if (services.modRequest.openView >= 0 && (canOpen || titlePage)) {
            if (!this->IsOpen()) {
                host.screens.Open(*this);
                this->openedAt = now;
                this->leftDown = true;
                host.inputManager.TakeTyped();
                host.input.SetTextMode(true);
                screen::CenterCursorForGui(host);
            }
            if (view == pause_view::kMods)
                CloseModEditor();
            this->view = services.modRequest.openView;
            optionsUi.page = services.modRequest.openPage;
            optionsUi.sub = 0;
            if (this->view == pause_view::kWardrobe)
                this->wardrobe.init = false;
            if (optionsUi.page == options_page::kModSettings && !services.modRequest.settingsFor.empty()) {
                packUi.modSelected = services.modRequest.settingsFor;
                view = pause_view::kMods;
                optionsUi.page = options_page::kMain;
                packUi.browser = {};
                packUi.modSearch.clear();
                packUi.modScroll = packUi.modDetailScroll = 0;
            }
            if (optionsUi.page == options_page::kPackSettings)
                OpenPackSettings(services.modRequest.settingsFor);
            services.modRequest.openView = pause_view::kNoRequest;
            services.modRequest.openPage = options_page::kMain;
            this->signature.clear();
            optionsUi.signature.clear();
            hud.Overlay().ClearOverlay();
        }
        if (!this->IsOpen() || this->view == pause_view::kMenu) {
            if (panelSaved) {
                storageUi.initialized = false;
                storageUi.confirming = false;
                panelSaved.reset();
                panel = {};
                optionsUi.drag = optionsUi.typingRow = -1;
            }
        }
        if (!this->IsOpen() && services.title.options && services.title.active) {
            host.screens.Open(*this);
            this->view = services.title.openView;
            services.title.openView = pause_view::kOptions;
            if (this->view == pause_view::kWardrobe)
                this->wardrobe.init = false;
            optionsUi.page = options_page::kMain;
            optionsUi.sub = 0;
            this->openedAt = now;
            this->signature.clear();
            optionsUi.signature.clear();
            this->leftDown = true;
            host.inputManager.TakeTyped();
            host.input.SetTextMode(true);
        } else if (!this->IsOpen() && canOpen &&
                   (focusPause || host.inputManager.Pressed(Action::Pause) ||
                    (preview && !this->previewOpened))) {
            this->previewOpened = true;
            host.screens.Open(*this);
            this->view = PreviewPauseView();
            this->players = false;
            optionsUi.page = PERLIN_ENV("PERLIN_PREVIEW_OPTIONS")
                                 ? std::atoi(PERLIN_ENV("PERLIN_PREVIEW_OPTIONS"))
                                 : options_page::kMain;
            this->openedAt = now;
            this->signature.clear();
            host.inputManager.TakeTyped();
            host.input.SetTextMode(true);
            screen::CenterCursorForGui(host);
        } else if (!this->IsOpen() && !live && !preview && host.inputManager.Pressed(Action::Pause)) {
            host.captureCursor(false);
        }
        if (this->IsOpen() && services.modRequest.openPanel >= 0) {
            panel.page = static_cast<settings::Page>(services.modRequest.openPanel);
            panel.search.clear();
            panel.focused = panel.shaderEditor = false;
            panel.dropdown = -1;
            optionsUi.scroll = 0;
            services.modRequest.openPanel = -1;
        }
        if (this->view != pause_view::kWardrobe || !this->IsOpen())
            this->wardrobe.init = false;
        if (!this->IsOpen()) {
            if (!packUi.browser.editing.empty())
                CloseModEditor();
            if (logUi.initialized)
                logUi = {};
            return;
        }
        bool resume =
            host.screens.IsOpen(Id::Death) || host.screens.IsOpen(Id::Inventory) || host.chat.IsOpen();
        if (optionsUi.bindCapture < 0)
            for (const auto& t : host.inputManager.TakeTyped()) {
                if (view == pause_view::kScreenshots) {
                    gallery.dirty = true;
                    if (!t.character && t.key == Key::Escape) {
                        if (!gallery.Back()) {
                            gallery.Clear();
                            view = pause_view::kMenu;
                            hud.Overlay().ClearOverlay();
                            break;
                        }
                    } else if (gallery.preview >= 0) {
                        if (!t.character && (t.key == Key::Left || t.key == Key::Right))
                            gallery.Step(t.key == Key::Left ? -1 : 1);
                    } else if (!t.character && t.ctrl && t.key == 'F') {
                        gallery.focus = true;
                    } else if (!t.character && t.key == Key::Enter) {
                        gallery.focus = false;
                    } else if (gallery.focus && ui::TextEdit::Focused().Apply(
                                                    t, gallery.search, ui::TextLimits{.maxBytes = 96})) {
                        gallery.Filter();
                    }
                    continue;
                }
                if (OnReport() && reportPicture.open) {
                    if (!t.character && t.mouse < 0 && (t.key == Key::Escape || t.key == Key::Enter)) {
                        reportPicture.open = false;
                        reportScene = {};
                    }
                    continue;
                }
                if (OnReport()) {
                    if (!reportForm.Type(t))
                        CloseReport(hud);
                    continue;
                }
                if (view == pause_view::kSafeArea) {
                    if (!t.character && t.mouse < 0 && (t.key == Key::Escape || t.key == Key::Enter))
                        CloseSafeArea(hud);
                    continue;
                }
                if (view == pause_view::kMyReports) {
                    if (!t.character && t.mouse < 0 && t.key == Key::Escape)
                        CloseMyReports(hud);
                    continue;
                }
                if (view == pause_view::kWardrobe) {
                    auto& browser = wardrobe.panel;
                    using wardrobe_ui::Menu;
                    if (!t.character && t.key == Key::Escape && browser.menu != Menu::Closed) {
                        browser.menu = Menu::Closed;
                        browser.ClearResult();
                        continue;
                    }
                    if (browser.Editing()) {
                        if (!t.character && t.key == Key::Enter)
                            browser.saveEdit = true;
                        else
                            ui::TextEdit::Focused().Apply(
                                t, browser.editName,
                                ui::TextLimits{.maxBytes = 192, .maxChars = 48, .accept = [](uint32_t ch) {
                                                   return ch >= 32 && ch != 127 && ch != 0xa7;
                                               }});
                        continue;
                    }
                    if (browser.menu == Menu::Player) {
                        if (!t.character && t.key == Key::Enter)
                            browser.find = true;
                        else if (ui::TextEdit::Focused().Apply(
                                     t, browser.username,
                                     ui::TextLimits{.maxBytes = 16, .accept = [](uint32_t ch) {
                                                        return ch < 128 && wardrobe_ui::ValidName(
                                                                               std::string(1, char(ch)));
                                                    }}))
                            browser.ClearResult();
                        continue;
                    }
                    if (browser.menu == Menu::Delete)
                        continue;
                    if (!t.character && t.ctrl && t.key == 'F') {
                        browser.menu = Menu::Closed;
                        browser.focused = true;
                        continue;
                    }
                    if (!t.character && t.key == Key::Escape &&
                        (browser.focused || !browser.search.empty())) {
                        browser.focused = false;
                        browser.search.clear();
                        browser.scroll = 0;
                        continue;
                    }
                    if (browser.focused) {
                        if (!t.character && t.key == Key::Enter)
                            browser.focused = false;
                        else if (ui::TextEdit::Focused().Apply(t, browser.search,
                                                               ui::TextLimits{.maxBytes = 96}))
                            browser.scroll = 0;
                        continue;
                    }
                }
                if (optionsUi.typingRow >= 0) {
                    if (t.character) {
                        const int key = t.key == ',' ? '.' : t.key;
                        if (optionsUi.typingText.size() < 16 && key > 0 && key < 128 &&
                            (std::isdigit(key) || key == '.' || key == '-'))
                            optionsUi.typingText += static_cast<char>(key);
                    } else if (t.key == Key::Backspace) {
                        if (!optionsUi.typingText.empty())
                            optionsUi.typingText.pop_back();
                    } else if (t.key == Key::Enter) {
                        optionsUi.typingCommit = !optionsUi.typingText.empty();
                        if (!optionsUi.typingCommit)
                            optionsUi.typingRow = -1;
                    } else if (t.key == Key::Escape && t.mouse < 0) {
                        optionsUi.typingRow = -1;
                    }
                    optionsUi.signature.clear();
                    continue;
                }
                if (view == pause_view::kOptions && optionsUi.page == options_page::kMain) {
                    panel.refresh = {};
                    if (panel.dropdown >= 0) {
                        panel.dropdown = -1;
                        if (!t.character && t.key == Key::Escape)
                            continue;
                    }
                    if (!t.character && t.key == Key::Escape && (panel.back || panel.shaderEditor) &&
                        panel.search.empty() && !panel.focused) {
                        panel.Back(optionsUi.scroll);
                        continue;
                    }
                    if (!t.character && t.ctrl && t.key == 'F') {
                        panel.focused = true;
                        continue;
                    }
                    if (auto& profile = panel.profiles; profile.naming && !panel.focused) {
                        if (!t.character && t.key == Key::Escape)
                            profile.StopNaming();
                        else if (!t.character && t.key == Key::Enter)
                            profile.commit = true;
                        else
                            ui::TextEdit::Focused().Apply(t, profile.input, ui::TextLimits{.maxBytes = 48});
                        continue;
                    }
                    if (panel.focused) {
                        if (!t.character && (t.key == Key::Escape || t.key == Key::Enter)) {
                            if (t.key == Key::Escape) {
                                panel.search.clear();
                                optionsUi.scroll = 0;
                            }
                            panel.focused = false;
                        } else if (ui::TextEdit::Focused().Apply(t, panel.search,
                                                                 ui::TextLimits{.maxBytes = 96})) {
                            optionsUi.scroll = 0;
                            optionsUi.drag = -1;
                        }
                        continue;
                    }
                    if (!t.character && t.key == Key::Escape && !panel.search.empty()) {
                        panel.search.clear();
                        optionsUi.scroll = 0;
                        continue;
                    }
                }
                if (view == pause_view::kMods) {
                    auto& b = packUi.browser;
                    const bool escape = !t.character && t.key == Key::Escape;
                    auto& source = packUi.script;
                    if (!source.id.empty()) {
                        if (escape)
                            source.close = true;
                        else if (!t.character && t.ctrl && t.key == 'S')
                            source.save = true;
                        else if (!source.path.empty()) {
                            source.discard = false;
                            source.message.clear();
                            auto& edit = ui::TextEdit::Focused();
                            if (!t.character && (t.key == Key::Up || t.key == Key::Down))
                                source.Vertical(t.key == Key::Up ? -1 : 1);
                            else if (!t.character && (t.key == Key::Enter || t.key == Key::Tab)) {
                                size_t pos, begin, end;
                                edit.State(source.text, pos, begin, end);
                                if (pos != source.cursor)
                                    begin = end = source.cursor;
                                std::string insert = t.key == Key::Enter ? "\n" : "    ";
                                if (source.text.size() + insert.size() <= source.limit) {
                                    edit.ReplaceRange(source.text, source.cursor, begin, end, insert);
                                    source.Index();
                                }
                            } else if (edit.Apply(
                                           t, source.text, source.cursor,
                                           ui::TextLimits{.maxBytes = source.limit, .multiline = true}))
                                source.Index();
                        }
                        continue;
                    }
                    if (b.popup != mod_panel::None || b.dropdown >= 0) {
                        if (escape)
                            b.Dismiss();
                        continue;
                    }
                    if (!t.character && t.ctrl && t.key == 'F') {
                        b.focused = true;
                        continue;
                    }
                    if (escape && (b.focused || !packUi.modSearch.empty())) {
                        b.focused = false;
                        packUi.modSearch.clear();
                        b.reveal = true;
                        packUi.modScroll = 0;
                        continue;
                    }
                    if (!escape) {
                        if (!t.character && t.key == Key::Enter)
                            b.focused = false;
                        else if ((b.focused || t.character) &&
                                 ui::TextEdit::Focused().Apply(t, packUi.modSearch,
                                                               ui::TextLimits{.maxBytes = 96})) {
                            b.focused = true;
                            b.filter = 0;
                            b.reveal = true;
                            packUi.modScroll = 0;
                            b.Dismiss();
                        }
                        continue;
                    }
                } else if (this->view == pause_view::kMods) {
                    ui::TextEdit::Focused().Apply(t, packUi.modSearch, ui::TextLimits{.maxBytes = 40});
                }
                if (!packUi.removing.empty()) {
                    if (!t.character && t.key == Key::Escape)
                        packUi.removing.clear();
                    continue;
                }
                if (!t.character && t.key == Key::Escape &&
                    now - this->openedAt > std::chrono::milliseconds(100)) {
                    if (this->view == pause_view::kOptions && optionsUi.page == options_page::kModSettings) {
                        services.manager.SettingsClosed(services.modRequest.settingsFor);
                        this->view = pause_view::kMods;
                        optionsUi.page = options_page::kMain;
                        optionsUi.sub = 0;
                        optionsUi.signature.clear();
                        hud.Overlay().ClearOverlay();
                    } else if (this->view == pause_view::kOptions && optionsUi.page != options_page::kMain) {
                        if (optionsUi.page == options_page::kLogs)
                            logUi = {};
                        services.commitTexturePacks();
                        services.options.Save();
                        packUi.shaderPendingInit = false;
                        switch (optionsUi.page) {
                        case options_page::kPackSettings:
                            ClosePackSettings();
                            break;
                        case options_page::kLogs:
                            optionsUi.page = panelSaved ? options_page::kMain : options_page::kPerlin;
                            break;
                        case options_page::kKeyBindings:
                            optionsUi.page = panelSaved ? options_page::kMain : options_page::kControls;
                            break;
                        case options_page::kShaderSettings:
                            optionsUi.page = panelSaved ? options_page::kMain : options_page::kShaderPacks;
                            break;
                        default:
                            optionsUi.page = options_page::kMain;
                            break;
                        }
                        optionsUi.sub = 0;
                        optionsUi.kbScroll = 0;
                        optionsUi.signature.clear();
                        hud.Overlay().ClearOverlay();
                    } else if (this->view != pause_view::kMenu) {
                        CloseAdvancements(live);
                        KeepClosedPanel();
                        services.options.Save();
                        this->view = pause_view::kMenu;
                        optionsUi.signature.clear();
                        this->signature.clear();
                        hud.Overlay().ClearOverlay();
                    } else {
                        resume = true;
                    }
                }
            }
        if ((services.title.options || services.replay.Playing()) && this->IsOpen() &&
            this->view == pause_view::kMenu)
            resume = true;
        if (resume || view != pause_view::kMods || !IsOpen()) {
            CloseModEditor();
            packUi.browser.Dismiss();
            packUi.browser.focused = false;
        }
        if (resume) {
            Leave(live);
            hud.Overlay().ClearOverlay();
            host.screens.Close(*this);
            if (!host.chat.IsOpen() && !host.screens.IsOpen(Id::Death) && !host.screens.IsOpen(Id::Inventory))
                host.input.SetTextMode(false);
            return;
        }

        const auto [scale, guiW, guiH] = ui::OverlayViewport(hud, fbW, fbH);
        const glm::vec2 pointer = screen::PointerOrPreview(host.input);
        float mx = pointer.x, my = pointer.y;
        bool down = host.input.MenuPrimaryDown();
        if (const char* spec = PERLIN_ENV("PERLIN_PREVIEW_CLICK")) {
            const double elapsed = std::chrono::duration<double>(now - this->openedAt).count();
            std::string rest = spec;
            size_t pos = 0;
            while (pos < rest.size()) {
                size_t end = rest.find(',', pos);
                if (end == std::string::npos)
                    end = rest.size();
                double at = 0;
                float cx = 0, cy = 0;
                if (std::sscanf(rest.substr(pos, end - pos).c_str(), "%lf:%f:%f", &at, &cx, &cy) == 3 &&
                    elapsed >= at && elapsed < at + 0.25) {
                    mx = cx;
                    my = cy;
                    down = true;
                }
                pos = end + 1;
            }
        }
        const bool clickReady = now - this->openedAt > std::chrono::milliseconds(150);
        hud.Overlay().SetPrimaryDown(down);
        PauseFrame f{hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady};
        if (this->view == pause_view::kOptions && optionsUi.page == options_page::kLogs)
            return UpdateLogsPage(f);
        if (logUi.initialized)
            logUi = {};
        if (view == pause_view::kScreenshots)
            return UpdateGallery(f);
        if (OnReport())
            return UpdateReportPage(f);
        if (view == pause_view::kMyReports)
            return UpdateMyReports(f);
        if (view == pause_view::kSafeArea)
            return UpdateSafeArea(f);
        if (this->view == pause_view::kOptions && optionsUi.page == options_page::kKeyBindings)
            return UpdateKeybindPage(f);
        if (this->view == pause_view::kWardrobe)
            return UpdateWardrobe(f);
        if (this->view == pause_view::kJavaAdvancements)
            return UpdateAdvancements(f);
        if (this->view == pause_view::kJavaStatistics)
            return UpdateJavaStatistics(f);
        const bool storage =
            view == pause_view::kOptions && (optionsUi.page == options_page::kStorage ||
                                             (optionsUi.page == options_page::kMain && panel.ShowsStorage()));
        if (!storage) {
            storageUi.initialized = false;
            storageUi.drag.Reset();
            for (const auto& key : storageUi.iconKeys)
                services.uiAssets.EraseHead(key);
            if (!storageUi.iconKeys.empty())
                ++storageUi.iconRevision;
            storageUi.iconKeys.clear();
        }
        if ((this->view == pause_view::kOptions &&
             (optionsUi.page == options_page::kLanguage || optionsUi.page == options_page::kResourcePacks ||
              optionsUi.page == options_page::kShaderPacks || optionsUi.page == options_page::kStorage)) ||
            this->view == pause_view::kMods)
            return UpdatePackMenu(f);
        if (this->view == pause_view::kOptions || this->view == pause_view::kWorld ||
            this->view == pause_view::kMods)
            return UpdateOptionsMenu(f);
        UpdatePauseMenu(f);
    }

    void PauseScreen::UpdatePauseMenu(PauseFrame& f) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        if (services.title.options) {
            services.title.options = false;
            services.title.signature.clear();
            this->view = pause_view::kMenu;
            host.screens.Close(*this);
            hud.Overlay().ClearOverlay();
            return;
        }

        ui::PauseScreenText t;
        t.title = i18n::Tr("menu.game");
        t.back = i18n::Tr("menu.returnToGame");
        t.options = i18n::Tr("menu.options");
        t.world = i18n::TrOr("perlin.worldOptions", "World Options");
        t.mods = i18n::TrOr("perlin.mods", "Mods");
        t.quit = services.inSingleplayer && services.inSingleplayer()
                     ? i18n::TrOr("perlin.saveAndQuit", "Save and Quit to Title")
                     : i18n::Tr("menu.disconnect");
        t.advancements = i18n::TrOr("gui.advancements", "Advancements");
        t.stats = i18n::TrOr("gui.stats", "Statistics");
        t.showJavaStats = !preview && live && live->Rules().statistics;
        t.showAdvancements = live && live->Rules().advancements == AdvancementsScreen::List;
        t.report = i18n::TrOr("perlin.report.title", "Report Issues");
        t.lan = i18n::TrOr("menu.shareToLan", "Open to LAN");
        t.players = i18n::TrOr("gui.playerList", "Player List");
        t.showReplay = live != nullptr && !preview && !live->Observers().replayMode;
        t.replayRecording = services.replay.Recording();
        t.replayStart = i18n::TrOr("perlin.replay.start", "Start Replay");
        t.replayStop = i18n::TrOr("perlin.replay.stop", "Stop Replay");
        t.showPanel = this->players && live;
        if (t.showPanel) {
            t.panelTitle = t.players;
            t.roleOperator = i18n::TrOr("permissions.level.operator", "Operator");
            t.roleMember = i18n::TrOr("permissions.level.member", "Member");
            t.roleVisitor = i18n::TrOr("permissions.level.visitor", "Visitor");
            auto list = live->ServerUi().PlayerList();
            std::ranges::stable_sort(list, [](const session::TabPlayer& a, const session::TabPlayer& b) {
                if (a.perm != b.perm)
                    return a.perm > b.perm;
                return a.name < b.name;
            });
            for (const session::TabPlayer& p : list)
                t.panel.push_back({p.name, p.perm});
        }
        std::string panelSig;
        for (const auto& r : t.panel)
            panelSig += r.name + ":" + std::to_string(r.perm) + ",";
        const std::string signature =
            std::to_string(guiW) + "x" + std::to_string(guiH) + (t.showPanel ? "P" : "p") + panelSig +
            (t.showAdvancements ? "A"
             : t.showJavaStats  ? "J"
                                : "B") +
            std::string(t.showReplay ? (t.replayRecording ? "R" : "r") : "") + t.replayStart + t.replayStop +
            t.title + t.back + t.options + t.quit + t.advancements + t.stats + t.report + t.lan + t.players +
            t.world + t.mods;
        if (signature != this->signature || !hud.Overlay().HasOverlay()) {
            this->signature = signature;
            std::string error;
            hud.Overlay().SetOverlay(ui::BuildPauseScreen(t, guiW, guiH), error);
        }
        float menuX = mx / static_cast<float>(scale), menuY = my / static_cast<float>(scale);
        hud.Overlay().MapPanelPointer(menuX, menuY);
        hud.Overlay().MouseMove(menuX, menuY);
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        if (!down && this->leftDown && clickReady) {
            const std::string hover = hud.Overlay().OverlayHover();
            if (hover == ui::kPauseResumeId) {
                hud.Overlay().ClearOverlay();
                host.screens.Close(*this);
                host.input.SetTextMode(false);
            } else if (hover == ui::kPauseReplayStartId && t.showReplay && live &&
                       !services.replay.Recording()) {
                services.toggleReplayRecording(true);
                this->signature.clear();
            } else if (hover == ui::kPauseReplayStopId && t.showReplay && live &&
                       services.replay.Recording()) {
                services.toggleReplayRecording(false);
                this->signature.clear();
            } else if (hover == ui::kPauseQuitId && !preview) {
                services.leaveToServerList(hud);
            } else if (hover == "advancements" && t.showAdvancements) {
                this->view = pause_view::kJavaAdvancements;
                advancementTab.clear();
                advancementScroll = 0;
                advancementDrag.Reset();
                this->signature.clear();
                hud.Overlay().ClearOverlay();
            } else if (t.showJavaStats && (hover == "javastats" || hover == "javaadvancements")) {
                this->view =
                    hover == "javastats" ? pause_view::kJavaStatistics : pause_view::kJavaAdvancements;
                javaStatsScroll = 0;
                javaStatsDrag.Reset();
                if (this->view == pause_view::kJavaStatistics)
                    java::Of(*live).javaScreens.RequestStatistics();
                else {
                    advancementPanel = {};
                    java::Of(*live).javaScreens.SetAdvancementsOpen(true);
                }

                this->signature.clear();
                hud.Overlay().ClearOverlay();
            } else if (hover == ui::kPauseScreenshotId && live && services.captureScreenshot) {
                hud.Overlay().ClearOverlay();
                this->signature.clear();
                services.captureScreenshot();
            } else if (hover == ui::kPauseReportId) {
                this->view = pause_view::kReport;
                hud.Overlay().ClearOverlay();
            } else if (hover == ui::kPausePlayersId) {
                this->players = !this->players;
            } else if (hover == ui::kPauseWardrobeId) {
                this->view = pause_view::kWardrobe;
                optionsUi.signature.clear();
                hud.Overlay().ClearOverlay();
            } else if (hover == ui::kPauseModsId) {
                this->view = pause_view::kMods;
                optionsUi.signature.clear();
                hud.Overlay().ClearOverlay();
            } else if (hover == ui::kPauseWorldId) {
                this->view = pause_view::kWorld;
                optionsUi.signature.clear();
                hud.Overlay().ClearOverlay();
            } else if (hover == ui::kPauseOptionsId) {
                this->view = pause_view::kOptions;
                optionsUi.page = options_page::kMain;
                optionsUi.sub = 0;
                optionsUi.signature.clear();
                hud.Overlay().ClearOverlay();
            }
        }
        this->leftDown = down;
    }

    void PauseScreen::CloseAdvancements(GameSession* live) {
        if (view != pause_view::kJavaAdvancements || !live)
            return;
        switch (live->Rules().advancements) {
        case AdvancementsScreen::List:
            java::Of(*live).javaScreens.SelectAdvancementTab(std::nullopt);
            break;
        case AdvancementsScreen::Tree:
            java::Of(*live).javaScreens.SetAdvancementsOpen(false);
            break;
        case AdvancementsScreen::None:
            break;
        }
    }

    void PauseScreen::UpdateAdvancements(PauseFrame& f) {
        switch (f.live ? f.live->Rules().advancements : AdvancementsScreen::None) {
        case AdvancementsScreen::List:
            return UpdateAdvancementList(f);
        case AdvancementsScreen::Tree:
            return UpdateAdvancementTree(f);
        case AdvancementsScreen::None:
            view = pause_view::kMenu;
            signature.clear();
        }
    }

    void PauseScreen::UpdateJavaStatistics(PauseFrame& f) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        if (!live || !live->Rules().statistics) {
            view = pause_view::kMenu;
            signature.clear();
            return;
        }
        std::vector<ui::ListRow> rows;
        const auto title = i18n::TrOr("gui.stats", "Statistics");
        for (const auto& [key, value] : java::Of(*live).javaWorld.Statistics()) {
            auto& row = rows.emplace_back();
            row.label = i18n::TrOr(key.c_str(), key.c_str());
            row.sub = std::to_string(value);
        }

        if (rows.empty())
            rows.emplace_back().label = "Waiting for server statistics...";

        const auto layout = ui::ComputeListLayout(static_cast<int>(rows.size()), guiW, guiH);
        javaStatsScroll =
            std::clamp(javaStatsScroll - host.inputManager.Scroll() * layout.pitch, 0.f, layout.maxScroll);
        const auto bar =
            ui::MakeScrollbar(float(guiW / 2 + 160), layout.listTop, layout.listBottom - layout.listTop,
                              layout.contentH, javaStatsScroll, layout.maxScroll);
        const bool dragged = javaStatsDrag.Update(bar, mx / float(scale), my / float(scale),
                                                  down && !leftDown && clickReady, down, javaStatsScroll);
        std::string sig =
            std::to_string(guiW) + "x" + std::to_string(guiH) + ":" + std::to_string(javaStatsScroll);
        for (const auto& r : rows)
            sig += r.label + "=" + r.sub + ";";
        if (sig != signature || !hud.Overlay().HasOverlay()) {
            signature = std::move(sig);
            std::string error;
            hud.Overlay().SetOverlay(
                ui::BuildListScreen(rows, title, i18n::TrOr("gui.done", "Done"), javaStatsScroll, guiW, guiH),
                error);
        }
        hud.Overlay().MouseMove(mx / float(scale), my / float(scale));
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        if (!dragged && !down && leftDown && clickReady && hud.Overlay().OverlayHover() == "listdone") {
            view = pause_view::kMenu;
            signature.clear();
            hud.Overlay().ClearOverlay();
        }
        leftDown = down;
    }

    void PauseScreen::UpdateAdvancementTree(PauseFrame& f) {
        const auto tree = java::Of(*f.live).javaScreens.AdvancementTree1201();
        const float x = f.mx / f.scale;
        const float y = f.my / f.scale;
        const bool changed =
            advancementPanel.Update(tree, f.guiW, f.guiH, x, y, f.down && !leftDown && f.clickReady, f.down,
                                    host.inputManager.Scroll());
        auto& overlay = f.hud.Overlay();
        if (changed || !overlay.HasOverlay()) {
            std::string error;
            overlay.SetOverlay(
                advancementPanel.Draw(i18n::TrOr("gui.advancements", "Advancements"),
                                      i18n::TrOr("advancements.empty", "No advancements available"),
                                      i18n::TrOr("gui.done", "Done")),
                error);
        }

        overlay.MouseMove(x, y);
        f.hud.UpdateOverlay(f.fbW, f.fbH, services.options.guiScale);
        if (!f.down && leftDown && f.clickReady) {
            const auto hover = overlay.OverlayHover();
            if (hover == "listdone") {
                java::Of(*f.live).javaScreens.SetAdvancementsOpen(false);
                view = pause_view::kMenu;
                signature.clear();
                overlay.ClearOverlay();
                advancementPanel = {};
            } else if (tree->tabs.size() > 1 && (hover == "previous_tab" || hover == "next_tab")) {
                const auto count = tree->tabs.size();
                const auto delta = hover == "next_tab" ? 1 : count - 1;
                java::Of(*f.live).javaScreens.SetAdvancementsOpen(
                    true, tree->tabs[(tree->selected + delta) % count].first);
            }
        }
        leftDown = f.down;
    }

    void PauseScreen::UpdateAdvancementList(PauseFrame& f) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        const auto state = java::Of(*live).javaScreens.Advancements();
        std::vector<std::string> roots;
        for (const auto& [id, def] : state.definitions)
            if (def.parent.empty() && def.display)
                roots.push_back(id);
        if (!roots.empty() && std::find(roots.begin(), roots.end(), advancementTab) == roots.end()) {
            if (java::Of(*live).javaScreens.SelectAdvancementTab(roots.front()))
                advancementTab = roots.front();
        }
        std::vector<ui::ListRow> rows;
        for (const auto& id : roots) {
            const auto& def = state.definitions.at(id);
            ui::ListRow row;
            row.label = java::ChatText(def.display->title);
            row.labelColor = id == advancementTab ? 2 : 0;
            row.buttons.push_back({id == advancementTab ? "Selected" : "Open", 65.f, id != advancementTab});
            rows.push_back(std::move(row));
        }
        // The list is an interim accessible view of the real advancement graph.
        // Filter by selected root; do not expose hidden unearned advancements.
        std::multimap<std::string, std::string> children;
        for (const auto& [id, def] : state.definitions)
            if (!def.parent.empty())
                children.emplace(def.parent, id);
        std::vector<std::string> pending;
        std::set<std::string> visited;
        if (std::find(roots.begin(), roots.end(), advancementTab) != roots.end())
            pending.push_back(advancementTab);
        if (!pending.empty()) {
            ui::ListRow heading;
            heading.header = true;
            heading.label = java::ChatText(state.definitions.at(advancementTab).display->title);
            rows.push_back(std::move(heading));
        }
        for (size_t i = 0; i < pending.size(); ++i) {
            const auto id = pending[i];
            if (!visited.insert(id).second)
                continue;
            const auto& def = state.definitions.at(id);
            const bool complete = state.Completed(id);
            if (def.display && (!(def.display->flags & 4) || complete)) {
                ui::ListRow row;
                row.label = java::ChatText(def.display->title) + (complete ? " [Done]" : "");
                row.sub = java::ChatText(def.display->description);
                row.labelColor = complete ? 2 : 0;
                rows.push_back(std::move(row));
            }
            const auto [begin, end] = children.equal_range(id);
            for (auto it = begin; it != end; ++it)
                pending.push_back(it->second);
        }
        if (rows.empty()) {
            ui::ListRow row;
            row.label = "No advancements available";
            rows.push_back(std::move(row));
        }
        const auto layout = ui::ComputeListLayout(static_cast<int>(rows.size()), guiW, guiH);
        advancementScroll =
            std::clamp(advancementScroll - host.inputManager.Scroll() * layout.pitch, 0.f, layout.maxScroll);
        const auto bar =
            ui::MakeScrollbar(float(guiW / 2 + 160), layout.listTop, layout.listBottom - layout.listTop,
                              layout.contentH, advancementScroll, layout.maxScroll);
        const bool dragged = advancementDrag.Update(bar, mx / float(scale), my / float(scale),
                                                    down && !leftDown && clickReady, down, advancementScroll);
        std::string sig = std::to_string(guiW) + "x" + std::to_string(guiH) + ":" +
                          std::to_string(advancementScroll) + advancementTab;
        for (const auto& r : rows)
            sig += r.label + "=" + r.sub + ";";
        if (sig != signature || !hud.Overlay().HasOverlay()) {
            signature = std::move(sig);
            std::string error;
            hud.Overlay().SetOverlay(ui::BuildListScreen(rows, i18n::TrOr("gui.advancements", "Advancements"),
                                                         i18n::TrOr("gui.done", "Done"), advancementScroll,
                                                         guiW, guiH),
                                     error);
        }
        hud.Overlay().MouseMove(mx / float(scale), my / float(scale));
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        if (!dragged && !down && leftDown && clickReady) {
            const auto hover = hud.Overlay().OverlayHover();
            if (hover == "listdone") {
                java::Of(*live).javaScreens.SelectAdvancementTab(std::nullopt);
                view = pause_view::kMenu;
                signature.clear();
                hud.Overlay().ClearOverlay();
            } else {
                for (size_t i = 0; i < roots.size(); ++i) {
                    if (hover == "lb0_" + std::to_string(i) && roots[i] != advancementTab &&
                        java::Of(*live).javaScreens.SelectAdvancementTab(roots[i])) {
                        advancementTab = roots[i];
                        advancementScroll = 0;
                        signature.clear();
                        break;
                    }
                }
            }
        }
        leftDown = down;
    }

    void PauseScreen::UndoBinding() {
        for (size_t i = optionsUi.bindUndo.size(); i-- > 0;) {
            const OptionsMenu::BindUndo u = optionsUi.bindUndo[i];
            if (u.device != optionsUi.bindDevice)
                continue;
            optionsUi.bindUndo.erase(optionsUi.bindUndo.begin() + static_cast<std::ptrdiff_t>(i));
            if (u.target >= 0) {
                if (optionsUi.bindDevice == 1)
                    services.options.SetPadKey(static_cast<Action>(u.target), u.previous);
                else
                    services.options.SetKey(static_cast<Action>(u.target), u.previous);
                AlternatesOf(static_cast<Action>(u.target)) = u.alternates;
            } else {
                services.manager.SetKeyBinding(u.plugin, u.id, u.previous.Serialize());
            }
            break;
        }
        if (panelSaved)
            panel.changed.set(
                size_t(optionsUi.bindDevice ? settings::Page::Controller : settings::Page::Mouse));
        else
            services.options.Save();
        optionsUi.signature.clear();
    }

    void PauseScreen::StartCapture(int device, int action, int slot) {
        optionsUi.bindDevice = device;
        optionsUi.bindCapture = action;
        optionsUi.bindSlot = slot;
        optionsUi.bindStartedAt = Clock::now();
        optionsUi.bindLeftArmed = false;
        optionsUi.signature.clear();
    }

    void PauseScreen::StoreCaptured(Action a, const Binding& key) {
        if (optionsUi.bindSlot < 0)
            return SetBindingOf(a, key);
        RememberBinding(a);
        SetAlternate(AlternatesOf(a), static_cast<size_t>(optionsUi.bindSlot),
                     key == BindingOf(a) ? Binding{} : key);
    }

    void PauseScreen::CaptureBinding(PauseFrame& f) {
        const bool down = f.down;
        const auto pluginKeys = services.manager.Keys();
        const auto setPlugin = [&](size_t k, const Binding& b) {
            if (k >= pluginKeys.size())
                return;
            const Binding before = Binding::Parse(pluginKeys[k].binding);
            if (!(before == b))
                optionsUi.bindUndo.push_back(
                    {-1, optionsUi.bindDevice, pluginKeys[k].plugin, pluginKeys[k].id, before});
            services.manager.SetKeyBinding(pluginKeys[k].plugin, pluginKeys[k].id, b.Serialize());
        };
        host.input.SetPadCapture(optionsUi.bindCapture >= 0 && optionsUi.bindDevice == 1);
        if (optionsUi.bindCapture >= 0) {
            bool captured = false;
            if (optionsUi.bindDevice == 1 && optionsUi.bindCapture < 1000 &&
                Clock::now() - optionsUi.bindStartedAt > std::chrono::milliseconds(300))
                for (int code = 0; code < 40 && !captured; code++)
                    if (host.input.IsPadDown(code)) {
                        StoreCaptured(static_cast<Action>(optionsUi.bindCapture), Binding::PadButton(code));
                        captured = true;
                    }
            for (const auto& t : host.inputManager.TakeTyped()) {
                if (t.character || t.mouse >= 0 ||
                    Clock::now() - optionsUi.bindStartedAt < std::chrono::milliseconds(120))
                    continue;
                if (captured)
                    continue;
                if (t.key != Key::Escape && optionsUi.bindDevice == 1) {
                    captured = true;
                    continue;
                }
                const Binding chosen = t.key == Key::Escape ? Binding{} : Binding::KeyboardKey(t.key);
                if (optionsUi.bindCapture >= 1000)
                    setPlugin(static_cast<size_t>(optionsUi.bindCapture - 1000), chosen);
                else
                    StoreCaptured(static_cast<Action>(optionsUi.bindCapture), chosen);
                captured = true;
            }
            if (!host.input.IsMouseDown(Mouse::Left))
                optionsUi.bindLeftArmed = true;
            for (int b = 0; b <= Mouse::Forward && !captured && optionsUi.bindDevice == 0; b++)
                if ((b != Mouse::Left || optionsUi.bindLeftArmed) && host.input.IsMouseDown(b) &&
                    Clock::now() - optionsUi.bindStartedAt > std::chrono::milliseconds(120)) {
                    if (optionsUi.bindCapture >= 1000)
                        setPlugin(static_cast<size_t>(optionsUi.bindCapture - 1000), Binding::MouseButton(b));
                    else
                        StoreCaptured(static_cast<Action>(optionsUi.bindCapture), Binding::MouseButton(b));
                    captured = true;
                }
            if (captured) {
                if (panelSaved && optionsUi.bindCapture < 1000)
                    panel.changed.set(
                        size_t(optionsUi.bindDevice ? settings::Page::Controller : settings::Page::Mouse));
                optionsUi.bindCapture = -1;
                host.input.SetPadCapture(false);
                if (!panelSaved)
                    services.options.Save();
                optionsUi.signature.clear();
            }
            this->leftDown = down;
            return;
        }
    }

    void PauseScreen::UpdateKeybindPage(PauseFrame& f, OptionsModel* target) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        struct Cat {
            const char* name;
            std::vector<std::pair<Action, const char*>> items;
        };
        static const Cat kCats[] = {{"Movement",
                                     {{Action::Jump, "Jump"},
                                      {Action::Sneak, "Sneak"},
                                      {Action::Sprint, "Sprint"},
                                      {Action::Left, "Strafe Left"},
                                      {Action::Right, "Strafe Right"},
                                      {Action::Back, "Walk Backwards"},
                                      {Action::Forward, "Walk Forwards"}}},
                                    {"Gameplay",
                                     {{Action::Attack, "Attack/Destroy"},
                                      {Action::PickBlock, "Pick Block"},
                                      {Action::Use, "Use Item/Place Block"}}},
                                    {"Inventory",
                                     {{Action::Drop, "Drop Selected Item"},
                                      {Action::SwapOffhand, "Swap Item With Offhand"},
                                      {Action::Hotbar1, "Hotbar Slot 1"},
                                      {Action::Hotbar2, "Hotbar Slot 2"},
                                      {Action::Hotbar3, "Hotbar Slot 3"},
                                      {Action::Hotbar4, "Hotbar Slot 4"},
                                      {Action::Hotbar5, "Hotbar Slot 5"},
                                      {Action::Hotbar6, "Hotbar Slot 6"},
                                      {Action::Hotbar7, "Hotbar Slot 7"},
                                      {Action::Hotbar8, "Hotbar Slot 8"},
                                      {Action::Hotbar9, "Hotbar Slot 9"},
                                      {Action::CycleItemLeft, "Cycle Item Left"},
                                      {Action::CycleItemRight, "Cycle Item Right"},
                                      {Action::Inventory, "Open/Close Inventory"}}},
                                    {"Multiplayer",
                                     {{Action::PlayerList, "List Players"},
                                      {Action::Chat, "Open Chat"},
                                      {Action::Emotes, "Emotes (Bedrock)"},
                                      {Action::Command, "Open Command"}}},
                                    {"Miscellaneous",
                                     {{Action::DebugScreen, "Debug Screen"},
                                      {Action::ToggleHud, "Hide GUI"},
                                      {Action::Screenshot, "Take Screenshot"},
                                      {Action::CyclePerspective, "Toggle Perspective"},
                                      {Action::Zoom, "Zoom"},
                                      {Action::Fullscreen, "Toggle Fullscreen"},
                                      {Action::MenuBack, "Menu Back"}}}};
        const auto keyText = [](const Binding& b) {
            std::string v = b.Serialize();
            for (const char* prefix : {"key.keyboard.", "key.mouse.", "pad."}) {
                const std::string pre = prefix;
                if (v.starts_with(pre))
                    v = v.substr(pre.size());
            }
            if (v == "left" || v == "right" || v == "middle")
                v += " button";
            else if (v == "back" || v == "forward")
                v = "mouse " + v;
            else if (v == "shift" || v == "control" || v == "alt")
                v = "left " + v;
            if (v.empty())
                return std::string("Not bound");
            if (v.size() == 1)
                v[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(v[0])));
            else {
                bool word = true;
                for (char& c : v) {
                    if (c == '_')
                        c = ' ';
                    if (word && c >= 'a' && c <= 'z')
                        c = static_cast<char>(c - 32);
                    word = c == ' ';
                }
            }
            return v;
        };
        const KeyBindings defaults = optionsUi.bindDevice == 1 ? DefaultPadBindings() : DefaultBindings();
        std::vector<ui::KeybindRow> rows;
        std::vector<int> rowAction;
        for (const Cat& c : kCats) {
            ui::KeybindRow h;
            h.header = true;
            h.label = c.name;
            rows.push_back(h);
            rowAction.push_back(-1);
            for (const auto& it : c.items) {
                ui::KeybindRow r;
                r.label = it.second;
                const Binding& b = BindingOf(it.first);
                const bool waiting =
                    optionsUi.bindCapture == static_cast<int>(it.first) && optionsUi.bindSlot < 0;
                r.value = waiting ? "> " + keyText(b) + " <" : keyText(b);
                r.color = waiting ? 2 : 0;
                r.canReset = !(b == defaults[static_cast<size_t>(it.first)]);
                rows.push_back(r);
                rowAction.push_back(static_cast<int>(it.first));
            }
        }
        if (target) {
            // Include actions that the classic page does not list.
            for (size_t i = 0; i < kActionCount; ++i) {
                if (std::find(rowAction.begin(), rowAction.end(), int(i)) != rowAction.end())
                    continue;
                const auto action = static_cast<Action>(i);
                const auto& binding = BindingOf(action);
                ui::KeybindRow row;
                const std::string id = ActionId(action);
                row.label = i18n::TrOr(id.c_str(), action == Action::Look    ? "Look"
                                                   : action == Action::Pause ? "Pause"
                                                                             : id.c_str());
                row.value = keyText(binding);
                row.canReset = !(binding == defaults[i]);
                rows.push_back(row);
                rowAction.push_back(int(i));
            }
        }
        const std::vector<mods::PluginKey> pluginKeys =
            optionsUi.bindDevice == 1 ? std::vector<mods::PluginKey>{} : services.manager.Keys();
        std::string lastPlugin;
        for (size_t k = 0; k < pluginKeys.size(); k++) {
            const mods::PluginKey& pk = pluginKeys[k];
            if (pk.plugin != lastPlugin) {
                lastPlugin = pk.plugin;
                ui::KeybindRow h;
                h.header = true;
                h.label = pk.plugin;
                rows.push_back(h);
                rowAction.push_back(-1);
            }
            ui::KeybindRow r;
            r.label = pk.label;
            const Binding b = Binding::Parse(pk.binding);
            const bool waiting = optionsUi.bindCapture == 1000 + static_cast<int>(k);
            r.value = waiting ? "> " + keyText(b) + " <" : keyText(b);
            r.color = waiting ? 2 : 0;
            r.canReset = false;
            rows.push_back(r);
            rowAction.push_back(1000 + static_cast<int>(k));
        }
        // A shared binding dispatches to every matching action. Show the
        // count on both settings pages, including plugin shortcuts.
        const auto rowBinding = [&](int id) {
            return id >= 1000 ? Binding::Parse(pluginKeys[static_cast<size_t>(id - 1000)].binding)
                              : BindingOf(static_cast<Action>(id));
        };
        std::vector<Binding> rowKeys;
        rowKeys.reserve(rowAction.size());
        std::map<std::pair<Binding::Device, int>, size_t> counts;
        for (const int id : rowAction) {
            const auto key = id < 0 ? Binding{} : rowBinding(id);
            rowKeys.push_back(key);
            if (key.device != Binding::Device::None)
                ++counts[{key.device, key.code}];
        }
        for (const auto& keys : services.options.alternateKeys)
            for (const Binding& key : keys)
                ++counts[{key.device, key.code}];
        const auto shared = [&](const Binding& key) {
            const auto count = counts.at({key.device, key.code});
            return count > 1 ? " ×" + std::to_string(count) : std::string();
        };
        for (size_t i = 0; i < rows.size(); ++i)
            if (rowKeys[i].device != Binding::Device::None && optionsUi.bindCapture != rowAction[i])
                rows[i].value += shared(rowKeys[i]);
        if (target) {
            const int device = optionsUi.bindDevice;
            const auto category = device ? settings::Page::Controller : settings::Page::Mouse;
            if (std::any_of(optionsUi.bindUndo.begin(), optionsUi.bindUndo.end(), [device](const auto& u) {
                    return u.device == device;
                })) {
                target->Group(category, "Bindings");
                target->rows.emplace_back("Last binding change", "Undo", -1.f, [this, device](float, bool) {
                    optionsUi.bindDevice = device;
                    UndoBinding();
                });
                target->rows.back().action = true;
            }
            for (size_t i = 0; i < rows.size(); ++i) {
                const auto& row = rows[i];
                if (row.header) {
                    target->Group(category,
                                  row.label == "Movement" ? "Movement Bindings" : row.label.c_str());
                    continue;
                }
                const int action = rowAction[i];
                const bool captured = optionsUi.bindCapture == action;
                const std::string press = "Press a key...";
                target->rows.emplace_back(row.label, captured && optionsUi.bindSlot < 0 ? press : row.value,
                                          -1.f, [this, device, action](float, bool) {
                                              StartCapture(device, action);
                                          });
                auto& result = target->rows.back();
                result.action = true;
                result.keywords = "key bindings keybind rebind clear unbind " + row.value;
                result.clearKey = [this, device, action] {
                    optionsUi.bindDevice = device;
                    if (action < 1000) {
                        SetBindingOf(static_cast<Action>(action), Binding{});
                        panel.changed.set(
                            size_t(device ? settings::Page::Controller : settings::Page::Mouse));
                    } else {
                        const auto keys = services.manager.Keys();
                        const size_t idx = action - 1000;
                        if (idx >= keys.size())
                            return;
                        const auto& key = keys[idx];
                        optionsUi.bindUndo.push_back(
                            {-1, device, key.plugin, key.id, Binding::Parse(key.binding)});
                        services.manager.SetKeyBinding(key.plugin, key.id, Binding{}.Serialize());
                    }
                    optionsUi.signature.clear();
                };
                if ((!captured || optionsUi.bindSlot >= 0) &&
                    (action < 1000
                         ? BindingOf(static_cast<Action>(action)).device == Binding::Device::None
                         : Binding::Parse(pluginKeys[action - 1000].binding).device == Binding::Device::None))
                    result.value = "Unbound";
                if (action >= 1000)
                    continue;
                result.keywords += " " + std::string(ActionId(static_cast<Action>(action)));
                const auto& alternates = AlternatesOf(static_cast<Action>(action));
                const auto ofPage = [device](const Binding& key) {
                    return (key.device == Binding::Device::Gamepad) == (device == 1);
                };
                if (row.canReset || std::ranges::any_of(alternates, ofPage)) {
                    result.resetKey = [this, device, action, category, value = defaults[action]] {
                        optionsUi.bindDevice = device;
                        const auto a = static_cast<Action>(action);
                        RememberBinding(a);
                        if (device == 1)
                            services.options.SetPadKey(a, value);
                        else
                            services.options.SetKey(a, value);
                        ReplaceAlternates(AlternatesOf(a), {}, device == 1);
                        panel.changed.set(size_t(category));
                        optionsUi.signature.clear();
                    };
                }
                const int used = static_cast<int>(alternates.size());
                if (result.value != "Unbound" && alternates.size() < kMaxAlternates) {
                    result.keywords += " second additional key";
                    result.addKey = [this, device, action, used] {
                        StartCapture(device, action, used);
                    };
                }
                int number = 1;
                for (int slot = 0; slot <= used; ++slot) {
                    const bool waiting = captured && optionsUi.bindSlot == slot;
                    if (slot < used ? !ofPage(alternates[slot]) : !waiting)
                        continue;
                    const std::string value =
                        waiting ? press : keyText(alternates[slot]) + shared(alternates[slot]);
                    target->rows.emplace_back(row.label + " (Key " + std::to_string(++number) + ")", value,
                                              -1.f, [this, device, action, slot](float, bool) {
                                                  StartCapture(device, action, slot);
                                              });
                    auto& extra = target->rows.back();
                    extra.action = true;
                    extra.keywords =
                        "key bindings keybind rebind clear unbind second additional key " + value;
                    extra.clearKey = [this, device, action, category, slot] {
                        optionsUi.bindDevice = device;
                        const auto a = static_cast<Action>(action);
                        RememberBinding(a);
                        SetAlternate(AlternatesOf(a), static_cast<size_t>(slot), Binding{});
                        panel.changed.set(size_t(category));
                        optionsUi.signature.clear();
                    };
                }
            }
            return;
        }
        const ui::KeybindLayout kl = ui::ComputeKeybindLayout(static_cast<int>(rows.size()), guiW, guiH);
        if (optionsUi.bindCapture < 0)
            optionsUi.kbScroll =
                std::clamp(optionsUi.kbScroll - host.inputManager.Scroll() * 20.0f, 0.0f, kl.maxScroll);
        else
            optionsUi.kbScroll = std::clamp(optionsUi.kbScroll, 0.0f, kl.maxScroll);
        const float gx = mx / static_cast<float>(scale), gy = my / static_cast<float>(scale);
        if (!this->leftDown)
            optionsUi.scrollDrag = false;
        if (down && optionsUi.scrollDrag && optionsUi.bindCapture < 0)
            optionsUi.kbScroll =
                ui::KeybindScrollbar(kl, optionsUi.kbScroll, guiW).ScrollFor(gy, optionsUi.scrollGrab);
        std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + "k" +
                                std::to_string(static_cast<int>(optionsUi.kbScroll));
        for (const ui::KeybindRow& r : rows)
            signature += "|" + r.value + (r.canReset ? "r" : "");
        const auto undoable = [&] {
            return std::any_of(optionsUi.bindUndo.begin(), optionsUi.bindUndo.end(),
                               [&](const OptionsMenu::BindUndo& u) {
                                   return u.device == optionsUi.bindDevice;
                               });
        };
        signature += undoable() ? "|u" : "|n";
        if (signature != optionsUi.signature || !hud.Overlay().HasOverlay()) {
            optionsUi.signature = signature;
            std::string error;
            if (!hud.Overlay().SetOverlay(
                    ui::BuildKeybindsScreen(
                        rows,
                        optionsUi.bindDevice == 1 ? std::string("Controller Binds")
                                                  : i18n::TrOr("controls.keybinds.title", "Key Binds"),
                        i18n::TrOr("gui.done", "Done"), i18n::TrOr("controls.reset", "Reset"),
                        optionsUi.kbScroll, guiW, guiH, i18n::TrOr("gui.undo", "Undo"), undoable()),
                    error))
                Log("ui", "keybinds screen: {}", error);
        }
        hud.Overlay().MouseMove(gx, gy);
        hud.UpdateOverlay(fbW, fbH, services.options.guiScale);
        if (optionsUi.bindCapture >= 0)
            return CaptureBinding(f);
        host.input.SetPadCapture(false);
        const auto inside = [&](float x, float y, float w, float h) {
            return gx >= x && gx < x + w && gy >= y && gy < y + h;
        };
        if (down && !this->leftDown && clickReady) {
            const ui::Scrollbar bar = ui::KeybindScrollbar(kl, optionsUi.kbScroll, guiW);
            if (bar.Contains(gx, gy)) {
                optionsUi.scrollDrag = true;
                optionsUi.scrollGrab = bar.Grab(gy);
                optionsUi.kbScroll = bar.ScrollFor(gy, optionsUi.scrollGrab);
            } else if (inside(kl.undoX, kl.doneY, kl.undoW, 20.0f) && undoable()) {
                UndoBinding();
            } else if (inside(kl.doneX, kl.doneY, kl.doneW, 20.0f)) {
                services.options.Save();
                optionsUi.page = panelSaved ? options_page::kMain : options_page::kControls;
                optionsUi.kbScroll = 0;
                optionsUi.signature.clear();
                hud.Overlay().ClearOverlay();
            } else if (gy >= kl.listTop && gy < kl.listBottom) {
                for (int i = 0; i < static_cast<int>(rows.size()); i++) {
                    const int action = rowAction[static_cast<size_t>(i)];
                    if (action < 0)
                        continue;
                    const float y = kl.RowY(i, optionsUi.kbScroll);
                    if (inside(kl.keyX, y, kl.keyW, 20.0f)) {
                        StartCapture(optionsUi.bindDevice, action);
                        break;
                    }
                    if (inside(kl.resetX, y, kl.resetW, 20.0f) && rows[static_cast<size_t>(i)].canReset) {
                        SetBindingOf(static_cast<Action>(action), defaults[static_cast<size_t>(action)]);
                        services.options.Save();
                        optionsUi.signature.clear();
                        break;
                    }
                }
            }
        }
        this->leftDown = down;
    }

    void PauseScreen::UpdateWardrobe(PauseFrame& f) {
        auto& [hud, live, fbW, fbH, now, preview, scale, guiW, guiH, mx, my, down, clickReady] = f;
        WardrobeFrame frame;
        frame.now = now;
        frame.gx = mx / static_cast<float>(scale);
        frame.gy = my / static_cast<float>(scale);
        frame.down = down;
        frame.click = down && !this->leftDown && clickReady;
        frame.scroll = host.inputManager.Scroll();
        frame.fbW = fbW;
        frame.fbH = fbH;
        frame.guiW = guiW;
        frame.guiH = guiH;
        WardrobeController controller(wardrobe, {services.options, services.activeAccountId,
                                                 services.setAccountSkin, services.openUrl, services.pickFile,
                                                 hud, services.uiAssets, live, optionsUi.signature,
                                                 services.activeJavaAuth, services.loadJavaWardrobe,
                                                 services.applyJavaWardrobe, services.runWardrobeTask});
        if (controller.Update(frame) == WardrobeController::Outcome::Done) {
            this->view = pause_view::kMenu;
            this->signature.clear();
            optionsUi.signature.clear();
            hud.Overlay().ClearOverlay();
        }
        this->leftDown = down;
    }
}
