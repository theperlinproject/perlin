#include "AccountPanel.hpp"
#include "client/screen/PauseNavigation.hpp"
#include "client/screen/screens/title/TitleController.hpp"
#include "network/java/JavaTarget.hpp"
#include "client/ui/TitleProtocolPicker.hpp"

#include "client/screen/screens/ScreenSupport.hpp"
#include "client/screen/screens/title/TitleSupport.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/ui/TextEdit.hpp"
#include "util/Env.hpp"
#include "util/BuildTitle.hpp"
#include "util/Log.hpp"
#include "util/Version.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace perlin::screen {
    TitleController::TitleController(Deps d)
        : titleScreen(d.titleScreen), title(d.title), options(d.options), input(d.input),
          inputManager(d.inputManager), panorama(d.panorama), screens(d.screens), chat(d.chat),
          replayLibrary(d.replayLibrary), worldLibrary(d.worldLibrary), uiAssets(d.uiAssets),
          jsonScreens(d.jsonScreens), ports(d.ports) {}

    bool TitleController::Update(ui::Hud& hud, int fbW, int fbH) {
        const auto now = Clock::now();
        if (!titleScreen.active || titleScreen.options) {
            listDrag.Reset();
            HideOverlay(hud);
            if (titleScreen.active)
                panorama.Draw(fbW, fbH, true);
            else
                titleScreen.leftDown = false;
            return false;
        }
        if (ports.UpdateAssetScreen(hud, fbW, fbH)) {
            listDrag.Reset();
            return true;
        }
        if (!titleScreen.IsOpen())
            Show(now);

        const auto [scale, guiW, guiH] = ui::OverlayViewport(hud, fbW, fbH);
        const int previousSelected = title.selected;
        const int previousWorld = title.worldSelected, previousReplay = title.replaySelected;
        HandleTitleTyping();
        if (title.page == ui::TitlePage::Worlds && previousWorld != title.worldSelected)
            title::ScrollList(title.worldScroll, title.worldSelected, static_cast<int>(title.worlds.size()),
                              ui::TitleWorldRows(guiH), 0);
        if (title.page == ui::TitlePage::Replays && previousReplay != title.replaySelected)
            title::ScrollList(title.replayScroll, title.replaySelected,
                              static_cast<int>(title.replays.size()), ui::TitleVisibleRows(guiH), 0);
        if (title.page == ui::TitlePage::Servers && previousSelected != title.selected)
            title::ScrollList(title.scroll, title.selected, static_cast<int>(title.Shown().size()),
                              ui::TitleVisibleRows(guiH), 0);
        if (!titleScreen.active)
            return false;
        ScrollTitleLists(guiH);
        worldLibrary.Poll();

        ports.ReleaseIdleServerPacks();
        panorama.Draw(fbW, fbH,
                      !(title.page == ui::TitlePage::Main || title.page == ui::TitlePage::Accounts ||
                        title.page == ui::TitlePage::AccountName ||
                        title.page == ui::TitlePage::AccountSignIn));

        SyncTitleAccounts();
        if (title.page == ui::TitlePage::Accounts || title.page == ui::TitlePage::AccountName ||
            title.page == ui::TitlePage::AccountSignIn) {
            ui::account_panel::Refresh(title);
            const auto& p = title.accountPanel;
            if (title.page == ui::TitlePage::Accounts && p.dialog == ui::AccountDialog::None)
                title::ScrollList(title.accountScroll, -1, int(p.saved.size()),
                                  ui::account_panel::Layout(title, guiW, guiH).rows, inputManager.Scroll());
        }
        SyncTitleServers();
        LoadTitleLogo(now);
        const glm::vec2 pointer = screen::PointerOrPreview(input);
        const bool down = input.MenuPrimaryDown();
        if (dragPage != title.page) {
            listDrag.Reset();
            dragPage = title.page;
        }
        const auto bar = ui::TitleListScrollbar(title, guiW, guiH);
        int* scroll = nullptr;
        switch (title.page) {
        case ui::TitlePage::Servers:
            scroll = &title.scroll;
            break;
        case ui::TitlePage::Worlds:
            scroll = &title.worldScroll;
            break;
        case ui::TitlePage::Replays:
            scroll = &title.replayScroll;
            break;
        case ui::TitlePage::Accounts:
            scroll = &title.accountScroll;
            break;
        default:
            listDrag.Reset();
            break;
        }
        const bool consumed =
            scroll && listDrag.Update(bar, pointer.x / scale, pointer.y / scale,
                                      down && !titleScreen.leftDown &&
                                          now - titleScreen.openedAt > std::chrono::milliseconds(150),
                                      down, *scroll);
        hud.Overlay().SetPrimaryDown(down);
        RefreshTitleOverlay(hud, guiW, guiH);
        hud.Overlay().MouseMove(pointer.x / static_cast<float>(scale), pointer.y / static_cast<float>(scale));
        hud.UpdateOverlay(fbW, fbH, options.guiScale);

        if (!consumed && !down && titleScreen.leftDown &&
            now - titleScreen.openedAt > std::chrono::milliseconds(150))
            HandleTitleClick(hud.Overlay().OverlayHover(), now);
        else if (title.page == ui::TitlePage::Main && !titleScreen.options && AsksForSafeArea())
            OpenTitleOptions(pause_view::kSafeArea);
        else if (title.page == ui::TitlePage::Main && !titleScreen.options && ports.TakeReportNews())
            OpenTitleOptions(pause_view::kMyReports);
        titleScreen.leftDown = down;
        return titleScreen.active || titleScreen.IsOpen();
    }

    // The game asks once at the first start, when the device has edges that are not fully visible. Every
    // iPhone of the last years has round corners.
    bool TitleController::AsksForSafeArea() const {
        if (!platform::kMobile || options.safeArea.chosen)
            return false;
        const auto edges = input.DeviceInsets();
        return platform::kOs == platform::Os::Ios || edges.left > 0 || edges.top > 0 || edges.right > 0 ||
               edges.bottom > 0;
    }

    void TitleController::HideOverlay(ui::Hud& hud) {
        if (!titleScreen.IsOpen())
            return;
        hud.Overlay().ClearOverlay();
        screens.Close(titleScreen);
        titleScreen.signature.clear();
        if (!titleScreen.active && !chat.IsOpen())
            input.SetTextMode(false);
    }

    void TitleController::Show(TimePoint now) {
        titleScreen.clickRow = -1;
        screens.Open(titleScreen);
        titleScreen.openedAt = now;
        titleScreen.leftDown = true;
        titleScreen.signature.clear();
        title.page = ui::TitlePage::Main;
        title.selected = -1;
        title.scroll = 0;
        title::LoadServers(title.servers, options.server);
        title.version = build::WindowTitle(kVersion, PERLIN_BUILD_CHANNEL, PERLIN_TITLE_COMMIT);
        title.copyright = "Not affiliated with Mojang AB.";
        if (titleScreen.returnToServers) {
            titleScreen.returnToServers = false;
            title.page = ui::TitlePage::Servers;
            title.tab = ui::ServerTab::Saved;
            for (size_t i = 0; i < title.servers.size(); i++)
                if (title.servers[i].address == options.server)
                    title.selected = static_cast<int>(i) + title.savedOffset;
        }
        if (titleScreen.returnToWorlds) {
            titleScreen.returnToWorlds = false;
            worldLibrary.Open();
        }
        if (titleScreen.returnToReplays) {
            titleScreen.returnToReplays = false;
            title.page = ui::TitlePage::Replays;
            title.replaySelected = -1;
            title.replayScroll = 0;
            replayLibrary.Refresh();
        }
        if (const char* preview = PERLIN_ENV("PERLIN_PREVIEW_TITLE"))
            ApplyTitlePreview(preview);
        input.SetTextMode(true);
    }

    void TitleController::ApplyTitlePreview(const std::string& page) {
        if (page == "servers" || page == "edit" || page == "direct") {
            if (title.servers.empty())
                title.servers = {{.name = "Fozzy Minecraft Server", .address = "23.109.60.29:25565"},
                                 {.name = "Minecraft Server", .address = "play.example.net:19132"}};
            title.page = page == "servers" ? ui::TitlePage::Servers
                         : page == "edit"  ? ui::TitlePage::Edit
                                           : ui::TitlePage::Direct;
            title.tab = ui::ServerTab::Saved;
            title.selected = 0;
            title.name = title.servers[0].name;
            title.address = title.servers[0].address;
            title.focus = 1;
        } else if (page == "worlds" || page == "create" || page == "create-world" || page == "create-more" ||
                   page == "edit-world" || page == "delete-world") {
            worldLibrary.Open();
            if (page == "worlds" && !title.worlds.empty())
                title.worldSelected = 0;
            if (page.starts_with("create")) {
                worldLibrary.Click(ui::kWorldCreate);
                title.page = ui::TitlePage::CreateWorld;
                if (page == "create-world")
                    title.createTab = ui::world_creation::kWorldTab;
                else if (page == "create-more")
                    title.createTab = ui::world_creation::kMoreTab;
                else
                    title.createTab = ui::world_creation::kGameTab;
            }
            if ((page == "edit-world" || page == "delete-world") && !title.worlds.empty()) {
                title.worldSelected = 0;
                worldLibrary.Click(page == "edit-world" ? ui::kWorldEdit : ui::kWorldDelete);
            }
        } else if (page == "replays") {
            title.page = ui::TitlePage::Replays;
            title.replaySelected = -1;
            title.replayScroll = 0;
            replayLibrary.Refresh();
        } else if (page == "accounts") {
            if (ports.AccountsEmpty())
                ports.AddPreviewAccounts();
            title.page = ui::TitlePage::Accounts;
        } else if (page == "screenshots" || page == "report") {
            OpenTitleOptions(page == "screenshots" ? pause_view::kScreenshots : pause_view::kReport);
        } else if (page == "mods" || page == "wardrobe") {
            titleScreen.openView = page == "mods" ? pause_view::kMods : pause_view::kWardrobe;
            titleScreen.options = true;
        }
    }

    void TitleController::TitleCommit() {
        if (title.protocolOpen && ui::ProtocolPickerPage(title.page))
            return;
        if (title.address.empty())
            return;
        if (title.page == ui::TitlePage::Direct) {
            ports.JoinServer(java::Target(title.address, title.serverProtocol));
            return;
        }
        if (title.page == ui::TitlePage::AddRealm) {
            ports.AddRealm(title.address);
            return;
        }
        const ui::ServerEntry entry{.name = title.name.empty() ? "Minecraft Server" : title.name,
                                    .address = java::Target(title.address, title.serverProtocol),
                                    .betaMechanics = title.serverProtocol == java::TargetProtocol::Bedrock &&
                                                     title.editBetaMechanics};
        if (title.adding || title.SavedIndex() < 0) {
            title.servers.push_back(entry);
            title.selected = static_cast<int>(title.servers.size()) - 1 + title.savedOffset;
        } else {
            title.servers[static_cast<size_t>(title.SavedIndex())] = entry;
        }
        title::SaveServers(title.servers);
        title.page = ui::TitlePage::Servers;
        title.tab = ui::ServerTab::Saved;
        ports.ForgetPing(entry.address);
        ports.Ping({entry.address});
    }

    void TitleController::TitleJoinRow(int row) {
        titleScreen.clickRow = -1;
        const std::vector<ui::ServerEntry>& list = title.Shown();
        if (row < 0 || row >= static_cast<int>(list.size()))
            return;
        const ui::ServerEntry& e = list[static_cast<size_t>(row)];
        switch (e.kind) {
        case ui::ServerEntry::Kind::Header:
            break;
        case ui::ServerEntry::Kind::Realm:
            ports.JoinRealm(e.realmId);
            break;
        case ui::ServerEntry::Kind::Friend:
            ports.JoinFriend(e);
            break;
        case ui::ServerEntry::Kind::Lan:
            if (e.xuid.starts_with("lan:"))
                ports.JoinLanGame(e);
            else
                ports.JoinServer(e.address);
            break;
        default:
            ports.JoinServer(e.address);
            break;
        }
    }

    void TitleController::TitleBack() {
        if (title.protocolOpen && ui::ProtocolPickerPage(title.page)) {
            title.protocolOpen = false;
            return;
        }
        if (title.page == ui::TitlePage::Accounts) {
            auto& p = title.accountPanel;
            if (p.dialog != ui::AccountDialog::None) {
                p.Dismiss();
                return;
            }
            if (p.focused || !p.search.empty()) {
                p.focused = false;
                p.search.clear();
                title.accountScroll = 0;
                return;
            }
        }
        if (title.page == ui::TitlePage::AccountSignIn)
            ports.CancelSignIn();
        title.page = title::ParentPage(title.page);
    }

    void TitleController::TitleAddOffline() {
        std::string name = title.accountName;
        while (!name.empty() && name.back() == ' ')
            name.pop_back();
        if (name.empty())
            return;
        ports.AddOfflineAccount(name);
        ports.ApplyActiveAccount();
        title.page = ui::TitlePage::Accounts;
    }

    void TitleController::TitleEditServer(bool adding) {
        title.adding = adding;
        title.editBetaMechanics = false;
        title.page = ui::TitlePage::Edit;
        title.focus = 0;
        title.protocolOpen = false;
        title.serverProtocol = java::ProtocolForTarget(options.server);
        if (adding) {
            title.name = "Minecraft Server";
            title.address.clear();
            return;
        }
        const ui::ServerEntry& s = title.servers[static_cast<size_t>(std::max(0, title.SavedIndex()))];
        title.name = s.name;
        title.editBetaMechanics = s.betaMechanics;
        title.address = java::Address(s.address);
        title.serverProtocol = java::ProtocolForTarget(s.address);
    }

    void TitleController::HandleTitleTyping() {
        const ui::TitlePage before = title.page;
        for (const auto& t : inputManager.TakeTyped()) {
            if (!titleScreen.active)
                break;
            const bool special = !t.character;
            if (title.protocolOpen && ui::ProtocolPickerPage(title.page)) {
                if (special && t.key == Key::Escape)
                    title.protocolOpen = false;
                else if (special && t.key == Key::Up)
                    ui::MoveProtocolHighlight(title, -1);
                else if (special && t.key == Key::Down)
                    ui::MoveProtocolHighlight(title, 1);
                else if (special && (t.key == Key::Enter || t.key == Key::Space))
                    ui::SelectProtocol(title, title.protocolHighlight);
                else if (special && t.key == Key::Tab) {
                    title.protocolOpen = false;
                    title.focus = title.page == ui::TitlePage::Edit ? 0 : 1;
                }
                continue;
            }
            if (special && t.key == Key::Escape) {
                TitleBack();
            } else if (title.page == ui::TitlePage::Accounts) {
                auto& p = title.accountPanel;
                if (p.dialog == ui::AccountDialog::Editions) {
                    if (special && (t.key == Key::Up || t.key == Key::Down))
                        p.edition = (p.edition + (t.key == Key::Up ? 2 : 1)) % 3;
                    if (special && t.key == Key::Enter)
                        p.Dismiss();
                } else if (p.dialog == ui::AccountDialog::None) {
                    if (special && t.ctrl && t.key == 'F')
                        p.focused = true;
                    else if (special && t.key == Key::Enter)
                        p.focused = false;
                    else if (p.focused &&
                             ui::TextEdit::Focused().Apply(t, p.search, ui::TextLimits{.maxBytes = 96}))
                        title.accountScroll = 0;
                }
            } else if (title::IsReplayPage(title.page)) {
                replayLibrary.Typed(t);
            } else if (title::IsWorldPage(title.page)) {
                worldLibrary.Typed(t);
            } else if (title.page == ui::TitlePage::AccountName) {
                ui::TextLimits limits{16};
                limits.accept = [](uint32_t cp) {
                    return cp != ' ';
                };
                if (special && t.key == Key::Enter)
                    TitleAddOffline();
                else
                    ui::TextEdit::Focused().Apply(t, title.accountName, limits);
            } else if (title::IsServerFieldPage(title.page)) {
                const bool editingAddress = title.page != ui::TitlePage::Edit || title.focus == 1;
                std::string& field = editingAddress ? title.address : title.name;
                const bool picker = ui::ProtocolPickerPage(title.page);
                if (special && t.key == Key::Tab && picker)
                    title.focus = title.page == ui::TitlePage::Edit ? (title.focus + 1) % 3
                                                                    : (title.focus == 2 ? 1 : 2);
                else if (picker && title.focus == 2) {
                    if (special && (t.key == Key::Enter || t.key == Key::Space || t.key == Key::Down ||
                                    t.key == Key::Up))
                        ui::OpenProtocolPicker(title);
                } else if (special && t.key == Key::Tab && title.page == ui::TitlePage::Edit)
                    title.focus ^= 1;
                else if (special && t.key == Key::Enter)
                    TitleCommit();
                else
                    ui::TextEdit::Focused().Apply(t, field, ui::TextLimits{.maxBytes = 120});
            } else if (title.page == ui::TitlePage::Servers) {
                const int count = static_cast<int>(title.Shown().size());
                if (special && t.key == Key::Enter)
                    TitleJoinRow(title.selected);
                else if (special && t.key == Key::Down && count)
                    title.selected = std::min(count - 1, title.selected + 1);
                else if (special && t.key == Key::Up && count)
                    title.selected = std::max(0, title.selected - 1);
            }
        }
        if (title.page != before)
            title.typing = !platform::kMobile;
    }

    void TitleController::ScrollTitleLists(int guiH) {
        switch (title.page) {
        case ui::TitlePage::Servers:
            title::ScrollList(title.scroll, -1, static_cast<int>(title.Shown().size()),
                              ui::TitleVisibleRows(guiH), inputManager.Scroll());
            break;
        case ui::TitlePage::Replays:
            title::ScrollList(title.replayScroll, -1, static_cast<int>(title.replays.size()),
                              ui::TitleVisibleRows(guiH), inputManager.Scroll());
            break;
        case ui::TitlePage::Worlds:
            title::ScrollList(title.worldScroll, -1, static_cast<int>(title.worlds.size()),
                              ui::TitleWorldRows(guiH), inputManager.Scroll());
            break;
        default:
            break;
        }
    }

    void TitleController::SyncTitleAccounts() {
        if (ports.PollAccounts()) {
            ports.ApplyActiveAccount();
            if (title.page == ui::TitlePage::AccountSignIn)
                title.page = ui::TitlePage::Accounts;
        }
        const TitlePorts::SignInInfo progress = ports.SignInProgress();
        title.signInUrl = progress.url;
        title.signInCode = progress.code;
        title.signInStatus = progress.status;
        title.accounts.clear();
        const TitlePorts::AccountSnapshot snapshot = ports.Accounts();
        for (const TitlePorts::AccountInfo& e : snapshot.entries) {
            const auto partner = std::ranges::find_if(snapshot.entries, [&](const auto& other) {
                return !e.linkedId.empty() && other.id == e.linkedId && other.linkedId == e.id &&
                       other.java != e.java;
            });
            const bool linked = partner != snapshot.entries.end();
            if (linked && e.java)
                continue;
            const bool active = e.active || (linked && partner->active);
            const std::string& skin =
                linked && partner->active && partner->skinKnown ? partner->skin : e.skin;
            const std::string head =
                title::SkinHeadKey(uiAssets, !skin.empty() ? skin : (active ? options.skin : std::string()));
            const std::string name = linked && !partner->name.empty() && partner->name != e.name
                                         ? (e.name.empty() ? partner->name : e.name + " / " + partner->name)
                                         : e.name;
            title.accounts.push_back(
                {e.id, name, e.microsoft, active, head, e.java, linked ? e.linkedId : std::string{}});
        }
        title.accountHead = title::SkinHeadKey(uiAssets, options.skin);
        if (snapshot.hasActive)
            title.accountUser = snapshot.activeName;
        if (snapshot.hasActive && title.accountUser.empty()) {
            const auto it = std::ranges::find_if(snapshot.entries, [](const auto& a) {
                return a.active;
            });
            title.accountUser = it != snapshot.entries.end() && it->java ? "Java Account" : "Bedrock Account";
        } else if (!snapshot.hasActive)
            title.accountUser = options.playerName;
        title.accountLabel = "Logged in as " + title.accountUser;
        title.playerName = title.accountUser;
        if (title.page == ui::TitlePage::Accounts && titleScreen.lastPage != ui::TitlePage::Accounts &&
            !PERLIN_ENV("PERLIN_PREVIEW"))
            ports.BackfillGamertags(Clock::now());
    }

    void TitleController::SyncTitleServers() {
        const bool enteredServers =
            title.page == ui::TitlePage::Servers && titleScreen.lastPage != ui::TitlePage::Servers &&
            titleScreen.lastPage != ui::TitlePage::Edit && titleScreen.lastPage != ui::TitlePage::Direct &&
            titleScreen.lastPage != ui::TitlePage::AddRealm;
        if (enteredServers) {
            std::vector<std::string> addresses;
            addresses.reserve(title.servers.size());
            for (const ui::ServerEntry& e : title.servers)
                addresses.push_back(e.address);
            ports.Ping(addresses);
            if (!PERLIN_ENV("PERLIN_PREVIEW"))
                ports.RefreshFeatured(false);
        }
        titleScreen.lastPage = title.page;
        ports.PollServers(title);
        if (ports.TakeFeaturedPing()) {
            std::vector<std::string> addresses;
            for (const ui::ServerEntry& e : title.featured)
                if (e.pingable)
                    addresses.push_back(e.address);
            if (!addresses.empty())
                ports.Ping(addresses);
        }
        for (ui::ServerEntry& e : title.servers)
            title::ApplyPingResult(e, ports.PingResult(e.address), true);
        for (ui::ServerEntry& e : title.featured)
            if (e.pingable)
                title::ApplyPingResult(e, ports.PingResult(e.address), false);
        RebuildSavedView();
    }

    void TitleController::RebuildSavedView() {
        title.savedView.clear();
        if (!title.featured.empty()) {
            title.savedView.push_back(title::SectionHeader("Featured Servers", title.featured.size(), 3));
            if (title.friendsOpen[3])
                title.savedView.insert(title.savedView.end(), title.featured.begin(), title.featured.end());
        }
        const int offset = static_cast<int>(title.savedView.size());
        if (offset != title.savedOffset) {
            if (title.tab == ui::ServerTab::Saved && title.selected >= title.savedOffset)
                title.selected += offset - title.savedOffset;
            title.savedOffset = offset;
        }
        title.savedView.insert(title.savedView.end(), title.servers.begin(), title.servers.end());
    }

    void TitleController::LoadTitleLogo(TimePoint now) {
        title.nativePanorama = panorama.Ready();
        if (logoBedrock || now < logoRetryAt)
            return;
        logoRetryAt = now + std::chrono::seconds(2);
        constexpr const char* kLogoPath = "textures/ui/title";
        Texture t;
        if (!uiAssets.Image(kLogoPath, t) || t.width <= 0 || t.height <= 0)
            return;
        logoBedrock = true;
        title.logoSrc = kLogoPath;
        title.logoW = 256;
        title.logoH = std::max(1, static_cast<int>(256.0 * t.height / t.width + 0.5));
        if (title.logoH > 64) {
            title.logoW = std::max(1, static_cast<int>(64.0 * t.width / t.height + 0.5));
            title.logoH = 64;
        }
    }

    std::string TitleController::TitleSignature(int guiW, int guiH) {
        const int64_t ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
        title.caret = (ms / 500) % 2 == 0;
        title.spinner = static_cast<int>(ms / 250);
        const char* caret = title.caret ? "c" : "n";

        const TitlePorts::UpdateInfo u = ports.UpdateStatus();
        title.updateAction = u.action;
        title.updateText = u.text;

        std::string signature = std::to_string(guiW) + "x" + std::to_string(guiH) + "|" +
                                std::to_string(static_cast<int>(title.page)) + "|" +
                                std::to_string(title.selected) + "|" + std::to_string(title.scroll) + "|" +
                                std::to_string(title.focus) + (title.nativePanorama ? "|np" : "|sp") + "|" +
                                title.logoSrc;
        signature += title.typing ? "|t" : "|-";
        signature += "|" + title.updateText + (title.updateAction ? "!" : "");
        signature += "|" + title.accountLabel + "|" + title.accountUser + "|" + title.accountHead;
        signature += "|" + std::to_string(title.accountScroll);
        if (title.page == ui::TitlePage::Accounts) {
            {
                const auto& p = title.accountPanel;
                signature += "|" + p.search + "|" + std::to_string(int(p.dialog)) + "|" + p.target + "|" +
                             p.partner + "|" + std::to_string(p.edition) + (p.focused ? caret : "-");
            }
            for (const ui::AccountRow& a : title.accounts)
                signature += "|" + a.id + a.name + (a.active ? "*" : "") +
                             (a.java        ? "j"
                              : a.microsoft ? "b"
                                            : "o") +
                             a.headKey + "|" + a.linkedId;
        } else if (title.page == ui::TitlePage::AccountName)
            signature += "|" + title.accountName + caret;
        else if (title.page == ui::TitlePage::AccountSignIn)
            signature += "|" + title.signInUrl + "|" + title.signInCode + "|" + title.signInStatus +
                         (title.javaSignIn ? "j" : "b");
        if (title::IsReplayPage(title.page)) {
            signature += "|r" + std::to_string(title.replaySelected) + "|" +
                         std::to_string(title.replayScroll) + "|" + std::to_string(title.replaySort) +
                         (title.replaySortDesc ? "d" : "a") + "|" + title.replayMessage + "|" +
                         title.replayName + caret + "|" + std::to_string(title.replays.size());
            for (const ui::ReplayEntry& r : title.replays)
                signature += "|" + r.file + r.name + r.line1;
        }
        if (title::IsWorldPage(title.page))
            signature += worldLibrary.Signature() + caret;
        if (title::IsServerFieldPage(title.page)) {
            signature +=
                "|" + title.joinMessage + "|" + title.name + "|" + title.address + "|" + caret +
                (title.adding ? "a" : "e") + (title.editBetaMechanics ? "b" : "n") +
                std::to_string(static_cast<uint32_t>(title.serverProtocol)) +
                (title.protocolOpen ? "o" + std::to_string(static_cast<uint32_t>(title.protocolHighlight))
                                    : "c");
        } else if (title.page == ui::TitlePage::Servers) {
            signature += "|t" + std::to_string(static_cast<int>(title.tab)) + "|" + title.tabMessage + "|" +
                         title.joinMessage;
            signature += "|" + std::to_string(title.Shown().size()) + (title.friendsOpen[0] ? "H" : "h") +
                         (title.friendsOpen[1] ? "O" : "o") + (title.friendsOpen[2] ? "F" : "f") +
                         (title.friendsOpen[3] ? "S" : "s");
            for (const ui::ServerEntry& s : title.Shown())
                signature += "|" + s.name + "|" + s.address + "|" +
                             std::to_string(static_cast<int>(s.status)) + s.motd + "|" +
                             std::to_string(s.players) + "/" + std::to_string(s.maxPlayers) + "|" +
                             std::to_string(s.pingMs) + s.right + s.note + (s.offline ? "o" : "") +
                             (s.status == ui::ServerEntry::Status::Pinging ? std::to_string(title.spinner & 3)
                                                                           : std::string());
            if (title.Shown().empty())
                signature += "|" + std::to_string(title.spinner & 3);
        }
        return signature;
    }

    void TitleController::RefreshTitleOverlay(ui::Hud& hud, int guiW, int guiH) {
        std::string signature = TitleSignature(guiW, guiH);
        const char* forcedScreen = PERLIN_ENV("PERLIN_SHOW_SCREEN");
        ui::ScreenData forcedData;
        if (forcedScreen) {

            jsonScreens.Warm(ports.ServerPackDirectories());
            jsonScreens.WaitReady(5000);
            forcedData = title::ForcedScreenData(forcedScreen, options.playerName);
            float testYaw = 0.0f, testPitch = 0.0f;
            if (const char* head = PERLIN_ENV("PERLIN_DOLL_HEAD"))
                std::sscanf(head, "%f,%f", &testYaw, &testPitch);
            jsonScreens.SetPaperDoll(title::SkinDollKey(uiAssets, options.skin, options.cape,
                                                        options.skinParts.cape, testYaw, testPitch,
                                                        dollKeyLast));
            signature = "forced:" + std::string(forcedScreen) + std::to_string(jsonScreens.Generation()) +
                        forcedData.Signature();
        }
        if (signature == titleScreen.signature && hud.Overlay().HasOverlay())
            return;
        titleScreen.signature = signature;
        std::string error;
        ui::SceneDoc forced;
        if (forcedScreen) {
            if (!jsonScreens.Build(forcedScreen, forcedData, guiW, guiH, 0.0f, forced) ||
                !hud.Overlay().SetOverlay(forced, error))
                Log("screens", "forced {} failed: {}", forcedScreen, error);
        } else if (!hud.Overlay().SetOverlay(ui::BuildTitleScene(title, guiW, guiH), error)) {
            Log("ui", "title screen: {}", error);
        }
    }

    void TitleController::OpenTitleOptions(int view) {
        titleScreen.openView = view;
        titleScreen.options = true;
    }

    void TitleController::OpenServerTab(ui::ServerTab tab) {
        titleScreen.clickRow = -1;
        title.tab = tab;
        title.selected = -1;
        title.scroll = 0;
        ports.SetJoinMessage({});
        ports.RefreshTab(tab);
    }

    void TitleController::RefreshSavedServers() {
        titleScreen.clickRow = -1;
        ports.RefreshFeatured(true);
        title::LoadServers(title.servers, options.server);
        title.selected = -1;
        std::vector<std::string> addresses;
        for (const ui::ServerEntry& e : title.servers)
            addresses.push_back(e.address);
        ports.Ping(addresses);
    }

    void TitleController::ClickServerRow(int row, TimePoint now) {
        const std::vector<ui::ServerEntry>& shown = title.Shown();
        if (row < 0 || row >= static_cast<int>(shown.size())) {
            titleScreen.clickRow = -1;
            return;
        }
        const ui::ServerEntry& entry = shown[static_cast<size_t>(row)];
        if (entry.kind == ui::ServerEntry::Kind::Header) {
            title.friendsOpen[std::clamp<long long>(entry.realmId, 0, 3)] ^= true;
            title.selected = -1;
            titleScreen.clickRow = -1;
            return;
        }
        const bool doubleClick = row == titleScreen.clickRow && row == title.selected &&
                                 now >= titleScreen.clickAt &&
                                 now - titleScreen.clickAt < std::chrono::milliseconds(400);
        title.selected = row;
        if (doubleClick) {
            TitleJoinRow(row);
        } else {
            titleScreen.clickRow = row;
            titleScreen.clickAt = now;
        }
    }

    void TitleController::Activate(const std::string& hover, TimePoint now) {
        HandleTitleClick(hover, now);
    }

    bool TitleController::OpenRoute(std::string_view route, TimePoint now) {
        if (title.page == ui::TitlePage::AccountSignIn)
            ports.CancelSignIn();
        title.protocolOpen = false;
        const auto press = [&](const char* element) {
            title.page = ui::TitlePage::Main;
            HandleTitleClick(element, now);
            return true;
        };
        if (route == "title") {
            title.page = ui::TitlePage::Main;
            return true;
        }
        if (route == "servers")
            return press(ui::kTitleMulti);
        if (route == "replays")
            return press(ui::kTitleReplays);
        if (route == "accounts")
            return press(ui::kTitleAccounts);
        if (route == "worlds") {
            worldLibrary.Open();
            return true;
        }
        return false;
    }

    void TitleController::HandleTitleClick(const std::string& element, TimePoint now) {
        title.typing = !platform::kMobile || title::IsTextBox(element);
        const bool panel = title.page == ui::TitlePage::Accounts;
        const std::string hover = panel ? ui::account_panel::Route(title, element) : element;
        if (panel && hover.empty())
            return;
        const auto rowOf = [&](const char* prefix) {
            const std::string p = prefix;
            return hover.starts_with(p) ? std::atoi(hover.c_str() + p.size()) : -1;
        };
        if (rowOf(ui::kServerRowPrefix) < 0)
            titleScreen.clickRow = -1;
        const auto showPage = [&](ui::TitlePage page) {
            title.protocolOpen = false;
            title.page = page;
        };
        if (title.protocolOpen && ui::ProtocolPickerPage(title.page)) {
            for (const auto& choice : ui::kServerProtocols) {
                if (hover == choice.button) {
                    ui::SelectProtocol(title, choice.protocol);
                    return;
                }
            }
            title.protocolOpen = false;
            return;
        }
        // A pending Android installer session only prevents a second install.
        if (hover == ui::kTitleUpdate && ports.InstallPending())
            return;
        if (worldLibrary.Click(hover)) {
        } else if (replayLibrary.Click(hover)) {
        } else if (hover == ui::kTitleAccounts) {
            title.accountPanel = {};
            title.accountScroll = 0;
            showPage(ui::TitlePage::Accounts);
        } else if (hover == ui::kAccountDone) {
            showPage(ui::TitlePage::Main);
        } else if (hover == ui::kAccountAddOffline) {
            title.accountName.clear();
            showPage(ui::TitlePage::AccountName);
        } else if (hover == ui::kAccountAddJava) {
            title.javaSignIn = true;
            ports.BeginJavaSignIn();
            showPage(ui::TitlePage::AccountSignIn);
        } else if (hover == ui::kAccountAddMicrosoft) {
            title.javaSignIn = false;
            ports.BeginSignIn();
            showPage(ui::TitlePage::AccountSignIn);
        } else if (hover == ui::kAccountNameDone) {
            TitleAddOffline();
        } else if (hover == ui::kAccountCancel || hover == ui::kServerCancel || hover == ui::kEditCancel) {
            TitleBack();
        } else if (const int link = rowOf(ui::kAccountLinkPrefix); link >= 0) {
            if (link < static_cast<int>(title.accounts.size()))
                ports.LinkAccount(title.accounts[static_cast<size_t>(link)].id);
        } else if (const int unlink = rowOf(ui::kAccountUnlinkPrefix); unlink >= 0) {
            if (unlink < static_cast<int>(title.accounts.size()))
                ports.UnlinkAccount(title.accounts[static_cast<size_t>(unlink)].id);
        } else if (const int rm = rowOf(ui::kAccountRemovePrefix); rm >= 0) {
            if (rm < static_cast<int>(title.accounts.size())) {
                ports.RemoveAccount(title.accounts[static_cast<size_t>(rm)].id);
                ports.ApplyActiveAccount();
            }
        } else if (const int acc = rowOf(ui::kAccountRowPrefix); acc >= 0) {
            if (acc < static_cast<int>(title.accounts.size()) &&
                ports.SetActiveAccount(title.accounts[static_cast<size_t>(acc)].id))
                ports.ApplyActiveAccount();
        } else if (hover == ui::kTitleSingle) {
            ports.JoinSingleplayer();
        } else if (hover == ui::kTitleUpdate) {
            if (ports.ActOnUpdate())
                ports.Quit();
        } else if (hover == ui::kTitleMulti) {
            showPage(ui::TitlePage::Servers);
            OpenServerTab(ui::ServerTab::Lan);
        } else if (hover == ui::kTitleReport) {
            OpenTitleOptions(pause_view::kReport);
        } else if (hover == ui::kTitleScreenshots) {
            OpenTitleOptions(pause_view::kScreenshots);
        } else if (hover == ui::kTitleOptions) {
            OpenTitleOptions(pause_view::kOptions);
        } else if (hover == ui::kTitleMods) {
            OpenTitleOptions(pause_view::kMods);
        } else if (hover == ui::kTitleWardrobe) {
            OpenTitleOptions(pause_view::kWardrobe);
        } else if (hover == ui::kTitleQuit) {
            ports.Quit();
        } else if (hover == ui::kServerJoin) {
            TitleJoinRow(title.selected);
        } else if (hover == ui::kServerDirect) {
            showPage(ui::TitlePage::Direct);
            title.address = java::Address(options.server);
            title.focus = 1;
            title.serverProtocol = java::ProtocolForTarget(options.server);
            title.protocolOpen = false;
        } else if (hover == ui::kProtocolDropdown) {
            title.focus = 2;
            ui::OpenProtocolPicker(title);
        } else if (hover == ui::kServerAddRealm) {
            showPage(ui::TitlePage::AddRealm);
            title.address.clear();
            ports.SetJoinMessage({});
        } else if (hover == ui::kServerAdd) {
            TitleEditServer(true);
        } else if (hover == ui::kServerEdit) {
            TitleEditServer(false);
        } else if (hover == ui::kServerDelete) {
            if (title.SavedIndex() >= 0) {
                title.servers.erase(title.servers.begin() + title.SavedIndex());
                title.selected = -1;
                title::SaveServers(title.servers);
            }
        } else if (const int tab = rowOf(ui::kServerTabPrefix); tab >= 0 && tab < 4) {
            OpenServerTab(static_cast<ui::ServerTab>(tab));
        } else if (hover == ui::kServerRefresh) {
            if (title.tab == ui::ServerTab::Saved) {
                RefreshSavedServers();
            } else {
                ports.SetJoinMessage({});
                ports.RefreshTab(title.tab);
            }
        } else if (hover == ui::kEditName) {
            title.focus = 0;
        } else if (hover == ui::kEditAddress) {
            title.focus = 1;
        } else if (hover == ui::kEditMechanics) {
            title.editBetaMechanics = !title.editBetaMechanics;
        } else if (hover == ui::kEditDone) {
            TitleCommit();
        } else if (const int go = rowOf(ui::kServerJoinPrefix); go >= 0) {
            TitleJoinRow(go);
        } else if (const int row = rowOf(ui::kServerRowPrefix); row >= 0) {
            ClickServerRow(row, now);
        }
    }
}
