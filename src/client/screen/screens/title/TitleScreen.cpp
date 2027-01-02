#include "AccountPanel.hpp"
#include "client/screen/screens/title/TitleWidgets.hpp"
#include "client/screen/screens/title/TitleLayout.hpp"
#include "client/screen/screens/title/TitleScreen.hpp"
#include "network/java/JavaTarget.hpp"
#include "client/ui/TitleProtocolPicker.hpp"
#include "util/Resources.hpp"
#include "client/systems/sprites/UiAssets.hpp"

#include "client/systems/text/FormatCodes.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/TextEdit.hpp"
#include "client/screen/screens/title/WorldLibrary.hpp"

#include <algorithm>
#include "client/systems/resources/TexturePack.hpp"
#include "util/TextMetrics.hpp"
#include <cctype>
#include <iterator>
#include <string>
#include <utility>

namespace perlin::ui {
    using namespace title_layout;
    namespace {
        void Accounts(SceneBuilder& b, const TitleModel& m, int w, int h) {
            PanoramaFallback(b, m, w, h);
            Shade(b, w, h);
            const int pw = std::min(304, std::max(180, w - 16));
            const int rowH = 24;
            const int count = static_cast<int>(m.accounts.size());
            const int rows = std::max(1, std::min(count, TitleAccountRows(h)));
            const int scroll = std::clamp(m.accountScroll, 0, std::max(0, count - rows));
            const int ph = 46 + rows * rowH + 80;
            const int px = w / 2 - pw / 2, py = std::max(20, h / 2 - ph / 2 + 8);
            Panel(b, px, py, pw, ph);
            Fill(b, px + pw / 2 - 40, py - 16, 80, 16, "#e0e0e0", 11);
            Fill(b, px + pw / 2 - 39, py - 15, 78, 16, "#2b2b2b", 12);
            Plain(b, px + pw / 2 - 40, py - 11, 80, "Accounts", "ctr", 13);
            Fill(b, px + pw / 2 - 22, py - 1, 44, 1, "#ffffff", 13);
            const int labelX = m.accountHead.empty() ? 10 : 30;
            if (!m.accountHead.empty())
                Head(b, m.accountHead, px + 10, py + 11, 14, "13");
            Plain(b, px + labelX, py + 14, pw - labelX - 10, m.accountLabel, "dim", 13);
            Plain(b, px + 10, py + 24, pw - 20, "Select an account, then Link on the other edition.", "gray",
                  13);
            Fill(b, px + 2, py + 35, pw - 4, 1, "#555555", 12);
            int y = py + 41;
            const auto selected = std::ranges::find_if(m.accounts, [](const auto& a) {
                return a.active;
            });
            if (m.accounts.empty())
                Plain(b, px, y + 6, pw, "No accounts yet", "ctr gray", 13);
            for (int i = scroll; i < count && i < scroll + rows; i++, y += rowH) {
                const AccountRow& a = m.accounts[static_cast<size_t>(i)];
                const bool linked = !a.linkedId.empty();
                const bool canLink = !linked && a.microsoft && !a.name.empty() &&
                                     selected != m.accounts.end() && selected->microsoft &&
                                     !selected->name.empty() && selected->linkedId.empty() &&
                                     selected->java != a.java;
                const int rowWidth = pw - 36 - ((linked || canLink) ? 48 : 0);
                kit::Begin(b, static_cast<float>(px + 6), static_cast<float>(y), static_cast<float>(rowWidth),
                           static_cast<float>(rowH - 2), "acc",
                           std::string(kAccountRowPrefix) + std::to_string(i), "13");
                Fill(b, 0, 0, rowWidth, rowH - 2, "#ffffff20", 0).cls = "hl";
                if (a.active)
                    Fill(b, 0, 0, 2, rowH - 2, "#55ff55", 0);
                if (!a.headKey.empty()) {
                    Head(b, a.headKey, 5, 3, 16);
                } else {
                    const std::string initial =
                        a.name.empty()
                            ? "?"
                            : std::string(
                                  1, static_cast<char>(std::toupper(static_cast<unsigned char>(a.name[0]))));
                    Fill(b, 5, 3, 16, 16, a.microsoft ? "#3c8527" : "#5a5a5a", 0);
                    Plain(b, 5, 7, 16, initial, "ctr");
                }
                Txt(b, 26, 2, rowWidth - 30,
                    kit::Plain(a.name.empty() ? (a.java        ? "(profile not loaded)"
                                                 : a.microsoft ? "(gamertag not known yet)"
                                                               : "?")
                                              : a.name),
                    "", 4, true);
                const std::string kind =
                    std::string(linked   ? "Bedrock/Java Account"
                                : a.java ? "Java Account"
                                         : (a.microsoft ? "Bedrock Account" : "Offline Account")) +
                    (a.active ? " - in use" : "");
                Plain(b, 26, 12, rowWidth - 30, kind, a.active ? "green" : "gray");
                b.End();
                if (linked || canLink)
                    SmallBtn(b,
                             std::string(linked ? kAccountUnlinkPrefix : kAccountLinkPrefix) +
                                 std::to_string(i),
                             px + pw - 76, y + 1, 44, linked ? "Unlink" : "Link");
                if (!linked)
                    SmallBtn(b, std::string(kAccountRemovePrefix) + std::to_string(i), px + pw - 28, y + 1,
                             20, "x");
            }
            const int by = py + ph - 74;
            Fill(b, px + 2, by - 6, pw - 4, 1, "#555555", 12);
            const int half = (pw - 20) / 2;
            SmallBtn(b, kAccountAddMicrosoft, px + 8, by, half, "Add Bedrock Account");
            SmallBtn(b, kAccountAddJava, px + 12 + half, by, pw - 20 - half, "Add Java Account");
            SmallBtn(b, kAccountAddOffline, px + 8, by + 24, pw - 16, "Add Offline Account");
            SmallBtn(b, kAccountDone, px + 8, by + 48, pw - 16, "Done");
        }

        void AccountName(SceneBuilder& b, const TitleModel& m, int w, int h) {
            PanoramaFallback(b, m, w, h);
            Shade(b, w, h);
            const int pw = 240, ph = 104;
            const int px = w / 2 - pw / 2, py = std::max(8, h / 2 - ph / 2);
            Panel(b, px, py, pw, ph);
            Plain(b, px, py + 10, pw, "Add Offline Account", "ctr", 13);
            Plain(b, px + 12, py + 28, pw - 24, "Username", "dim", 13);
            kit::Begin(b, 0, 0, 0, 0, {}, {}, "14");
            Field(b, kAccountNameField, px + 12, py + 40, pw - 24, m.accountName, m.typing, m.caret);
            b.End();
            SmallBtn(b, kAccountNameDone, px + 8, py + ph - 28, (pw - 20) / 2, "Add");
            SmallBtn(b, kAccountCancel, px + 12 + (pw - 20) / 2, py + ph - 28, (pw - 20) / 2, "Cancel");
        }

        void AccountSignIn(SceneBuilder& b, const TitleModel& m, int w, int h) {
            PanoramaFallback(b, m, w, h);
            Shade(b, w, h);
            const int pw = 260, ph = 120;
            const int px = w / 2 - pw / 2, py = std::max(8, h / 2 - ph / 2);
            Panel(b, px, py, pw, ph);
            const auto line = [&](int y, const std::string& text, const std::string& cls) {
                Plain(b, px, py + y, pw, text, "ctr " + cls, 13);
            };
            line(10, m.javaSignIn ? "Add Java Account" : "Add Bedrock Account", "");
            if (m.signInCode.empty()) {
                line(40, m.signInStatus.empty() ? "Contacting Microsoft..." : m.signInStatus, "gray");
            } else {
                line(30, "Open this page in your browser:", "dim");
                line(42, m.signInUrl, "yellow");
                line(58, "and enter the code:", "dim");
                line(70, m.signInCode, "green");
                if (!m.signInStatus.empty())
                    line(84, m.signInStatus, "gray");
            }
            SmallBtn(b, kAccountCancel, px + pw / 2 - 50, py + ph - 26, 100, "Cancel");
        }

        void Main(SceneBuilder& b, const TitleModel& m, int w, int h) {
            if (!m.nativePanorama)
                Panorama(b, w, h);
            const int cx = w / 2;
            const int logoY = std::max(28, h / 4 - 55);
            if (!m.logoSrc.empty()) {
                const int lw = std::clamp(m.logoW, 1, 256), lh = std::clamp(m.logoH, 1, 64);
                Sprite(b, cx - lw / 2, logoY + (64 - lh) / 2, lw, lh, m.logoSrc, {}, {}, "3");
            } else {
                Sprite(b, cx - 128, logoY, 256, 64, "mcres:ui_menu_logo.png", {}, {}, "3");
            }
            const int j = std::max(94, h / 4 + 28);
            Btn(b, kTitleSingle, cx - 100, j, 200, "Singleplayer", false, kSingleplayerTip);
            Btn(b, kTitleMulti, cx - 100, j + 24, 200, "Multiplayer");
            Btn(b, kTitleMods, cx - 100, j + 48, 200, "Mods");
            Btn(b, kTitleReplays, cx - 100, j + 72, 200, "Replays");
            Btn(b, kTitleOptions, cx - 100, j + 102, 98, "Options...");
            Btn(b, kTitleQuit, cx + 2, j + 102, 98, "Quit Game");
            const auto label = m.accountUser.empty() ? std::string("Accounts") : m.accountUser;
            const int room = std::max(40, w - 74);
            const int bw =
                std::clamp((m.accountHead.empty() ? 6 : 20) + text::DefaultTextWidth(label) + 7, 40, room);
            HeadBtn(b, kTitleAccounts, 4, 4, bw, label, m.accountHead);
            IconBtn(b, kTitleWardrobe, bw + 6, 4, "mcres:ui/wardrobe/skins.png");
            IconBtn(b, kTitleReport, bw + 28, 4, "mcres:ui/menus/report.png");
            IconBtn(b, kTitleScreenshots, bw + 50, 4, "mcres:ui/menus/camera.png");
            if (m.updateAction)
                Btn(b, kTitleUpdate, 2, h - 34,
                    std::clamp(text::DefaultTextWidth(m.updateText) + 12, 120, w / 2), m.updateText);
            else if (!m.updateText.empty())
                Text(b, 2, h - 20, w / 2, m.updateText);
            const int rightWidth =
                std::clamp(text::DefaultTextWidth(m.copyright) + 2, 1, std::max(1, w * 3 / 5));
            Text(b, 2, h - 10, std::max(1, w - rightWidth - 10), m.version, "footer ellipsis");
            Plain(b, w - rightWidth - 2, h - 10, rightWidth, m.copyright, "right footer ellipsis");
        }

        void SelectionFrame(SceneBuilder& b, int rowX, int y) {
            Fill(b, rowX - 2, y - 2, kRowW + 4, kRowH, "#ffffff", 2);
            Fill(b, rowX - 1, y - 1, kRowW + 2, kRowH - 2, "#000000", 2);
        }

        void Servers(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            const int listTop = TitleListTop(), listBottom = TitleListBottom(h);
            ListBand(b, m, w, listTop, listBottom);
            {
                static const struct {
                    ServerTab tab;
                    const char* label;
                } kTabs[] = {{ServerTab::Lan, "LAN"},
                             {ServerTab::Friends, "Friends"},
                             {ServerTab::Realms, "Realms"},
                             {ServerTab::Saved, "Servers"}};
                const int tabW = 70, gap = 2;
                const int x0 = cx - (4 * tabW + 3 * gap) / 2;
                for (int t = 0; t < 4; t++)
                    Btn(b, std::string(kServerTabPrefix) + std::to_string(static_cast<int>(kTabs[t].tab)),
                        x0 + t * (tabW + gap), 6, tabW, kTabs[t].label, m.tab == kTabs[t].tab);
            }
            const std::vector<ServerEntry>& list = m.Shown();
            const int rows = TitleVisibleRows(h);
            const int rowX = cx - kRowW / 2;
            int y = listTop + 4;
            for (int i = m.scroll; i < static_cast<int>(list.size()) && i < m.scroll + rows;
                 i++, y += kRowH) {
                const ServerEntry& s = list[static_cast<size_t>(i)];
                if (m.tab == ServerTab::Saved && m.friendsOpen[3] && m.savedOffset > 1 &&
                    i == m.savedOffset && i > m.scroll) {
                    constexpr int kGroupGap = 12;
                    if (y + kGroupGap + kRowH - 4 > listBottom)
                        break;
                    Fill(b, rowX, y + kGroupGap / 2 - 1, kRowW, 1, "#3a3a3a", 2);
                    y += kGroupGap;
                }
                if (i == m.selected)
                    SelectionFrame(b, rowX, y);
                const std::string rowZ = std::to_string(6 + rows - (i - m.scroll));
                const std::string rowId = std::string(kServerRowPrefix) + std::to_string(i);
                kit::Begin(b, static_cast<float>(rowX), static_cast<float>(y), kRowW, kRowH - 4, "row", rowId,
                           rowZ);
                if (s.kind == ServerEntry::Kind::Header) {
                    const bool open = m.friendsOpen[std::clamp<long long>(s.realmId, 0, 3)];
                    Sprite(b, 4, 11, 8, 8,
                           open ? "textures/ui/chevron_white_down.png" : "textures/ui/chevron_white_up.png");
                    Text(b, 18, 11, kRowW - 20, s.name,
                         s.realmId == 2 ? "gray" : (s.realmId == 3 ? "yellow" : "green"));
                    b.End();
                    continue;
                }
                Fill(b, 0, 0, 32, 32, "#3a2f26", 0);
                if (!s.icon.empty()) {
                    SceneNode& icon = Sprite(b, 0, 0, 32, 32, "mchead:" + s.icon);
                    if (s.offline)
                        icon.alpha = "0.5";
                }
                if (Joinable(s)) {
                    kit::Begin(b, 0, 0, 32, 32, "go", std::string(kServerJoinPrefix) + std::to_string(i));
                    Sprite(b, 0, 0, 32, 32, "mcres:ui_menu_join_hi.png");
                    b.End();
                }
                RowText(b, 35, 1, kRowW - 140, s.name.empty() ? "Minecraft Server" : s.name);
                using St = ServerEntry::Status;
                if (s.kind != ServerEntry::Kind::Server) {
                    const int labelRight = s.pingable ? 22 : 5;
                    Plain(b, kRowW - labelRight - 100, 1, 100,
                          s.pingable && s.status == ServerEntry::Status::Online
                              ? std::to_string(s.players) + "/" + std::to_string(s.maxPlayers)
                              : s.right,
                          std::string("right ") + (s.offline ? "dark" : "green"));
                    if (s.pingable)
                        PingBars(b, kRowW - 15, 1, s.status, s.pingMs, m.spinner);
                    RowText(b, 35, 12, kRowW - 40, s.motd.empty() ? " " : s.motd,
                            s.offline ? "dark" : "gray");
                    RowText(b, 35, 23, kRowW - 40, s.note, "dark");
                    b.End();
                    continue;
                }
                if (s.status == St::Online)
                    Plain(b, kRowW - 122, 1, 100,
                          std::to_string(s.players) + "/" + std::to_string(s.maxPlayers), "right gray");
                PingBars(b, kRowW - 15, 1, s.status, s.pingMs, m.spinner);
                if (s.status == St::Online) {
                    RowText(b, 35, 12, kRowW - 40, s.motd.empty() ? "A Minecraft Server" : s.motd, "gray");
                    RowText(b, 35, 23, kRowW - 40,
                            java::Address(s.address) + (s.version.empty() ? "" : "  -  " + s.version),
                            "dark");
                } else if (s.status == St::Offline) {
                    RowText(b, 35, 12, kRowW - 40, "Can't connect to server", "red");
                    RowText(b, 35, 23, kRowW - 40, java::Address(s.address), "dark");
                } else {
                    RowText(b, 35, 12, kRowW - 40, java::Address(s.address), "gray");
                }
                b.End();
            }
            if (list.empty() && m.tab != ServerTab::Saved) {
                std::string msg = m.tabMessage;
                const bool busy = msg.starts_with("Scanning") || msg.starts_with("Loading");
                if (busy) {
                    while (!msg.empty() && msg.back() == '.')
                        msg.pop_back();
                    msg += std::string(static_cast<size_t>(m.spinner & 3), '.');
                }
                Plain(b, 0, listTop + 28, w, msg, "ctr");
            } else if (list.empty()) {
                Plain(b, 0, listTop + 28, w,
                      "Scanning for games on your local network" +
                          std::string(static_cast<size_t>(m.spinner & 3), '.'),
                      "ctr");
                static const char* const kSpin[] = {"O o o", "o O o", "o o O", "o O o"};
                Plain(b, 0, listTop + 40, w, kSpin[m.spinner & 3], "ctr gray");
            }
            if (!m.joinMessage.empty())
                Plain(b, 0, h - 62, w, m.joinMessage, "ctr yellow");
            const bool has = m.selected >= 0 && m.selected < static_cast<int>(list.size()) &&
                             Joinable(list[static_cast<size_t>(m.selected)]);
            const bool hasRow = m.selected >= 0 && m.selected < static_cast<int>(list.size()) &&
                                (m.tab != ServerTab::Saved || m.SavedIndex() >= 0);
            const bool saved = m.tab == ServerTab::Saved;
            const int r1 = h - 52, r2 = h - 28;
            Btn(b, has ? kServerJoin : "", cx - 154, r1, 100,
                m.tab == ServerTab::Friends ? "Join Friend"
                                            : (m.tab == ServerTab::Realms ? "Join Realm" : "Join Server"),
                !has);
            Btn(b, kServerDirect, cx - 50, r1, 100, "Direct Connection");
            if (m.tab == ServerTab::Realms)
                Btn(b, kServerAddRealm, cx + 54, r1, 100, "Add Realm");
            else
                Btn(b, saved ? kServerAdd : "", cx + 54, r1, 100, "Add Server", !saved);
            Btn(b, hasRow && saved ? kServerEdit : "", cx - 154, r2, 72, "Edit", !(hasRow && saved));
            Btn(b, hasRow && saved ? kServerDelete : "", cx - 74, r2, 72, "Delete", !(hasRow && saved));
            Btn(b, kServerRefresh, cx + 4, r2, 72, "Refresh");
            Btn(b, kServerCancel, cx + 82, r2, 72, "Cancel");
        }

        void Edit(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            Plain(b, 0, 17, w, m.adding ? "Add Server" : "Edit Server Info", "ctr");
            const auto l = ServerProtocolLayout(w, h, true);
            Text(b, l.x, l.nameLabel, l.width, "Server Name", "dim");
            Field(b, kEditName, l.x, l.nameLabel + 12, l.width, m.name,
                  m.typing && m.focus == 0 && !m.protocolOpen, m.caret);
            Text(b, l.x, l.addressLabel, l.width, "Server Address", "dim");
            Field(b, kEditAddress, l.x, l.addressLabel + 12, l.width, m.address,
                  m.typing && m.focus == 1 && !m.protocolOpen, m.caret);
            Text(b, l.x, l.protocolLabel, l.width, "Protocol", "dim");
            if (m.serverProtocol == java::TargetProtocol::Bedrock) {
                Btn(b, kEditMechanics, l.x, l.action, l.width,
                    m.editBetaMechanics ? "Mechanics: Beta 1.7.3" : "Mechanics: Automatic");
                const int half = (l.width - 4) / 2;
                Btn(b, kEditDone, l.x, l.cancel, half, "Done");
                Btn(b, kEditCancel, l.x + half + 4, l.cancel, half, "Cancel");
            } else {
                Btn(b, kEditDone, l.x, l.action, l.width, "Done");
                Btn(b, kEditCancel, l.x, l.cancel, l.width, "Cancel");
            }
            BuildProtocolPicker(b, m, l);
        }

        void Direct(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            Plain(b, 0, 20, w, "Direct Connection", "ctr");
            const auto l = ServerProtocolLayout(w, h, false);
            if (!m.joinMessage.empty())
                Plain(b, 4, std::max(32, l.addressLabel - 16), w - 8, m.joinMessage, "ctr yellow");
            Text(b, l.x, l.addressLabel, l.width, "Server Address", "dim");
            Field(b, kEditAddress, l.x, l.addressLabel + 12, l.width, m.address,
                  m.typing && m.focus != 2 && !m.protocolOpen, m.caret);
            Text(b, l.x, l.protocolLabel, l.width, "Protocol", "dim");
            Btn(b, kEditDone, l.x, l.action, l.width, "Join Server");
            Btn(b, kEditCancel, l.x, l.cancel, l.width, "Cancel");
            BuildProtocolPicker(b, m, l);
        }

        void AddRealm(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            Plain(b, 0, 20, w, "Add Realm", "ctr");
            Text(b, cx - 100, 94, 200, "Realm invite code or link", "dim");
            Field(b, kEditAddress, cx - 100, 106, 200, m.address, m.typing, m.caret);
            if (!m.joinMessage.empty())
                Plain(b, 0, 132, w, m.joinMessage, "ctr yellow");
            Btn(b, kEditDone, cx - 100, h / 4 + 96 + 12, 200, "Add Realm");
            Btn(b, kEditCancel, cx - 100, h / 4 + 120 + 12, 200, "Cancel");
        }

        void PlayGlyph(SceneBuilder& b) {
            for (int i = 0; i < 12; i++) {
                const int w = i < 6 ? i + 1 : 12 - i;
                Fill(b, 11, 10 + i, w * 2, 1, "#ffffff", 3);
            }
        }

        void Replays(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            const int listTop = TitleListTop(), listBottom = TitleListBottom(h);
            ListBand(b, m, w, listTop, listBottom);
            Plain(b, 0, 12, w, "Select Replay", "ctr");
            const int rows = TitleVisibleRows(h);
            const int rowX = cx - kRowW / 2;
            int y = listTop + 4;
            const int count = static_cast<int>(m.replays.size());
            for (int i = m.replayScroll; i < count && i < m.replayScroll + rows; i++, y += kRowH) {
                const ReplayEntry& r = m.replays[static_cast<size_t>(i)];
                if (i == m.replaySelected)
                    SelectionFrame(b, rowX, y);
                kit::Begin(b, static_cast<float>(rowX), static_cast<float>(y), kRowW, kRowH - 4, "row",
                           std::string(kReplayRowPrefix) + std::to_string(i),
                           std::to_string(6 + rows - (i - m.replayScroll)));
                Fill(b, 0, 0, 32, 32, r.broken ? "#5a2a2a" : "#2a3d4f", 0);
                if (!r.broken)
                    PlayGlyph(b);
                Text(b, 35, 1, kRowW - 40, r.name.empty() ? r.file : r.name);
                Text(b, 35, 12, kRowW - 40, r.line1, r.broken ? "red" : "gray");
                Text(b, 35, 23, kRowW - 40, r.line2, "dark");
                b.End();
            }
            if (m.replays.empty()) {
                Plain(b, 0, listTop + 28, w, "No replays yet", "ctr");
                Plain(
                    b, 0, listTop + 42, w,
                    "Use Start Replay in the pause menu while playing, or drop a .perlinreplay file on this window",
                    "ctr gray");
            }
            if (!m.replayMessage.empty())
                Plain(b, 0, h - 62, w, m.replayMessage, "ctr yellow");
            const bool has = m.replaySelected >= 0 && m.replaySelected < count;
            const bool playable = has && !m.replays[static_cast<size_t>(m.replaySelected)].broken;
            static const char* const kSort[] = {"Created", "Name", "Server", "Duration", "Size"};
            const int r1 = h - 52, r2 = h - 28;
            Btn(b, playable ? kReplayPlay : "", cx - 154, r1, 100, "Open Replay", !playable);
            Btn(b, kReplayFolder, cx - 50, r1, 100, "Open Folder");
            Btn(b, kReplaySort, cx + 54, r1, 100,
                std::string("Sort: ") + kSort[std::clamp(m.replaySort, 0, 4)]);
            Btn(b, has ? kReplayRename : "", cx - 154, r2, 72, "Rename", !has);
            Btn(b, has ? kReplayDelete : "", cx - 74, r2, 72, "Delete", !has);
            Btn(b, kReplayDirection, cx + 4, r2, 72, m.replaySortDesc ? "Newest" : "Oldest");
            Btn(b, kReplayDone, cx + 82, r2, 72, "Done");
        }

        void ReplayRename(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            Plain(b, 0, 17, w, "Edit Replay", "ctr");
            Text(b, cx - 100, 53, 200, "Replay Name", "dim");
            Field(b, kReplayNameField, cx - 100, 66, 200, m.replayName, m.typing, m.caret);
            Btn(b, kReplayRenameOk, cx - 100, h / 4 + 96 + 18, 200, "Save Changes");
            Btn(b, kReplayDialogCancel, cx - 100, h / 4 + 120 + 18, 200, "Cancel");
        }

        void ReplayDelete(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            const std::string name =
                m.replaySelected >= 0 && m.replaySelected < static_cast<int>(m.replays.size())
                    ? m.replays[static_cast<size_t>(m.replaySelected)].name
                    : std::string();
            Plain(b, 0, 40, w, "Are you sure you want to delete this replay?", "ctr");
            Plain(b, 0, 56, w, name, "ctr yellow");
            Plain(b, 0, 70, w, "You won't be able to recover it", "ctr gray");
            Btn(b, kReplayDeleteOk, cx - 100, h / 4 + 96 + 18, 200, "Delete");
            Btn(b, kReplayDialogCancel, cx - 100, h / 4 + 120 + 18, 200, "Cancel");
        }
        // ---- Singleplayer worlds, laid out as Java Edition's Select World / Create New World / Edit World ----
        constexpr const char* kWorldGray = "#808080";

        void HintField(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& value,
                       bool focused, bool caret, const std::string& hint) {
            Field(b, id, x, y, w, value, focused, caret);
            if (value.empty() && !focused)
                Txt(b, x + 4, y + 6, w - 8, kit::Plain(hint, "#707070"), "", 6, true);
        }

        void Separator(SceneBuilder& b, int w, int y, bool header) {
            Fill(b, 0, y, w, 1, header ? "#000000bf" : "#ffffff33", 3);
            Fill(b, 0, y + 1, w, 1, header ? "#ffffff33" : "#000000bf", 3);
            SceneNode& art = Sprite(
                b, 0, y, w, 2, header ? "mcres:ui_menu_header.png" : "mcres:ui_menu_footer.png", {}, {}, "3");
            art.tiled = "1";
        }

        void Worlds(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            const int listTop = TitleWorldListTop(), listBottom = TitleWorldListBottom(h);
            ListBand(b, m, w, listTop, listBottom);
            Plain(b, 0, 8, w, "Select World", "ctr");
            HintField(b, kWorldSearch, cx - 100, 22, 200, m.worldSearch, m.worldSearchFocus, m.caret,
                      "Search...");
            const int rows = TitleWorldRows(h);
            const int rowX = cx - kWorldRowW / 2;
            const int count = static_cast<int>(m.worlds.size());
            int y = listTop + 4;
            for (int i = m.worldScroll; i < count && i < m.worldScroll + rows; i++, y += kRowH) {
                const WorldEntry& e = m.worlds[static_cast<size_t>(i)];
                if (i == m.worldSelected) {
                    Fill(b, rowX - 2, y - 2, kWorldRowW + 4, kRowH, "#ffffff", 2);
                    Fill(b, rowX - 1, y - 1, kWorldRowW + 2, kRowH - 2, "#000000", 2);
                }
                kit::Begin(b, static_cast<float>(rowX), static_cast<float>(y), kWorldRowW, kRowH - 4, "row",
                           std::string(kWorldRowPrefix) + std::to_string(i),
                           std::to_string(6 + rows - (i - m.worldScroll)));
                Fill(b, 0, 0, 32, 32, "#3a2f26", 0);
                Sprite(b, 0, 0, 32, 32,
                       e.icon.empty() ? std::string("mcres:ui_menu_unknown_world.png") : e.icon);
                kit::Begin(b, 0, 0, 32, 32, "go", std::string(kWorldPlayPrefix) + std::to_string(i));
                Fill(b, 0, 0, 32, 32, "#90909090", 0);
                Sprite(b, 0, 0, 32, 32, "mcres:ui_menu_join_hi.png");
                b.End();
                Txt(b, 35, 1, kWorldRowW - 37, kit::Plain(Fit(e.name, kWorldRowW - 37)), "", 4, true);
                Txt(b, 35, 12, kWorldRowW - 37, kit::Plain(Fit(e.line2, kWorldRowW - 37), kWorldGray), "", 4,
                    true);
                Txt(b, 35, 23, kWorldRowW - 37, kit::Plain(Fit(e.line3, kWorldRowW - 37), kWorldGray), "", 4,
                    true);
                b.End();
            }
            if (!m.worldMessage.empty())
                Plain(b, 0, listBottom - 14, w, m.worldMessage, m.worldImporting ? "ctr yellow" : "ctr red");
            const bool has = m.worldSelected >= 0 && m.worldSelected < count;
            const int r1 = h - 52, r2 = h - 28;
            Btn(b, has ? kWorldPlay : "", cx - 154, r1, 150, "Play Selected World", !has);
            Btn(b, kWorldCreate, cx + 4, r1, 150, "Create New World");
            Btn(b, has ? kWorldEdit : "", cx - 154, r2, 60, "Edit", !has);
            Btn(b, has ? kWorldDelete : "", cx - 92, r2, 60, "Delete", !has);
            Btn(b, has ? kWorldRecreate : "", cx - 30, r2, 60, "Re-Create", !has);
            Btn(b, kWorldImport, cx + 32, r2, 60, "Import");
            Btn(b, kWorldBack, cx + 94, r2, 60, "Back");
        }

        void Cycle(SceneBuilder& b, const std::string& id, int x, int y, int w, const std::string& label,
                   const std::string& value, const std::string& tip = {}, bool off = false) {
            Btn(b, off ? std::string() : id, x, y, w, label + ": " + value, off, tip);
        }

        void CreateWorld(SceneBuilder& b, const TitleModel& m, int w, int h) {
            namespace creation = world_creation;
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            const int top = 24, bottom = h - 36;
            ListBand(b, m, w, top + 2, bottom);
            // tab strip: three equal tabs across at most 400 pixels, the chosen one raised and underlined
            static const char* const kTabs[] = {"Game", "World", "More"};
            const int tabW = std::max(40, (std::min(400, w) - 28) / 3 / 2 * 2);
            const int tabsX = cx - tabW * 3 / 2;
            for (int t = 0; t < 3; t++) {
                const bool on = m.createTab == t;
                const int tx = tabsX + t * tabW;
                kit::Begin(b, static_cast<float>(tx), on ? 0.0f : 2.0f, static_cast<float>(tabW),
                           on ? 24.0f : 22.0f, "btn bevel", std::string(kCreateTabPrefix) + std::to_string(t),
                           "5");
                Txt(b, 0, on ? 8 : 7, tabW, kit::Plain(kTabs[t], on ? "#ffffff" : "#a0a0a0"), "ctr", 0);
                if (on)
                    Fill(b, tabW / 2 - text::DefaultTextWidth(kTabs[t]) / 2 - 1, 18,
                         text::DefaultTextWidth(kTabs[t]) + 1, 1, "#ffffff", 0);
                b.End();
            }
            Separator(b, w, top, true);
            Separator(b, w, bottom, false);
            const int area = bottom - top - 2;
            if (m.createTab == creation::kGameTab) {
                const int contentH = 13 + 20 + 3 * (8 + 20);
                int y = top + 2 + (area - contentH) / 6;
                Plain(b, cx - 104, y, 208, "World Name", "");
                Field(b, kCreateName, cx - 104, y + 13, 208, m.createName,
                      m.typing && m.createFocus == creation::kNameField, m.caret);
                // the save folder shows while the pointer is over the name, as the game's tooltip does
                kit::Begin(b, static_cast<float>(cx - 104), static_cast<float>(y + 13), 208, 20, "btn",
                           kCreateName, "7");
                Tip(b, 208, "Save folder: " + m.createFolder);
                b.End();
                y += 13 + 20 + 8;
                static const char* const kModes[] = {"Survival", "Creative", "Adventure", "Hardcore"};
                const int mode = std::clamp(m.createMode, creation::kSurvival, creation::kHardcore);
                const bool hardcore = mode == creation::kHardcore;
                Cycle(b, kCreateMode, cx - 105, y, 210, "Game Mode", kModes[mode]);
                static const char* const kDiff[] = {"Peaceful", "Easy", "Normal", "Hard"};
                const int diff = std::clamp(m.createDifficulty, creation::kPeaceful, creation::kHard);
                // Hardcore is played on Hard without cheats, as the game sets it.
                Cycle(b, kCreateDifficulty, cx - 105, y + 28, 210, "Difficulty",
                      hardcore ? "Hard" : kDiff[diff], {}, hardcore);
                Cycle(b, kCreateCheats, cx - 105, y + 56, 210, "Allow Cheats",
                      hardcore ? "OFF" : (m.createCheats ? "ON" : "OFF"), {}, hardcore);
            } else if (m.createTab == creation::kWorldTab) {
                const int contentH = 20 + 8 + 13 + 20 + 8 + 2 * 24;
                const int y = top + 2 + (area - contentH) / 6;
                Cycle(b, kCreateType, cx - 155, y, 150, "Generator",
                      worldgen::kGenerators[m.createType].label);
                Btn(b, kCreateFlat, cx + 5, y, 150, m.createFlat ? "Superflat: ON" : "Superflat: OFF");
                Plain(b, cx - 154, y + 28, 308, "Seed for the world generator", "");
                HintField(b, kCreateSeed, cx - 154, y + 41, 308, m.createSeed,
                          m.typing && m.createFocus == creation::kSeedField, m.caret,
                          "Leave blank for a random seed");
                const auto toggle = [&](int row, const std::string& id, const std::string& label, bool on,
                                        const std::string& info) {
                    const int ry = y + 69 + row * 24;
                    Plain(b, cx - 155, ry + 6, 260, label, "");
                    (void)info;
                    Btn(b, id, cx + 111, ry, 44, on ? "ON" : "OFF");
                };
                if (m.createFlat)
                    Btn(b, kCreateCustomize, cx - 155, y + 69, 310, "Customize Superflat Layers");
                else
                    toggle(0, kCreateStructures, "Generate Structures", m.createStructures,
                           "Villages, Shipwrecks, etc.");
                toggle(1, kCreateBonus, "Bonus Chest", m.createBonus, "");
            } else {
                const int y = top + 2 + (area - 48) / 6;
                Btn(b, "", cx - 105, y, 210, "Game Rules", true);
                Btn(b, "", cx - 105, y + 28, 210, "Experiments", true);
                Btn(b, kWorldImport, cx - 105, y + 56, 210, "Import World");
            }
            Btn(b, kCreateDone, cx - 154, h - 28, 150, "Create New World");
            Btn(b, kCreateCancel, cx + 4, h - 28, 150, "Cancel");
        }

        void EditWorld(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            const bool icon = m.worldSelected >= 0 && m.worldSelected < static_cast<int>(m.worlds.size()) &&
                              !m.worlds[static_cast<size_t>(m.worldSelected)].icon.empty();
            const int contentH = 9 + 5 + 13 + 20 + 4 * 25 + 5 + 20;
            int y = std::max(4, (h - contentH) / 2);
            Plain(b, 0, y, w, "Edit World", "ctr");
            if (!m.editWorldMessage.empty())
                Plain(b, 0, std::max(2, y - 14), w, m.editWorldMessage, "ctr yellow");
            y += 14;
            Plain(b, cx - 100, y, 200, "World Name", "");
            Field(b, kEditWorldName, cx - 100, y + 13, 200, m.editWorldName, m.typing, m.caret);
            y += 13 + 20 + 5;
            Btn(b, icon ? kEditWorldResetIcon : "", cx - 100, y, 200, "Reset Icon", !icon);
            Btn(b, kEditWorldFolder, cx - 100, y + 25, 200, "Open World Folder");
            Btn(b, kEditWorldBackup, cx - 100, y + 50, 200, "Make Backup");
            Btn(b, kEditWorldBackupFolder, cx - 100, y + 75, 200, "Open Backups Folder");
            y += 100 + 5;
            Btn(b, kEditWorldSave, cx - 100, y, 98, "Save");
            Btn(b, kEditWorldCancel, cx + 2, y, 98, "Cancel");
        }

        // The Customize page of a superflat world: the layers top down, the preset text and the presets.
        void SuperflatWorld(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            Plain(b, 0, 8, w, "Superflat Customization", "ctr");
            const auto layers = screen::ParseFlatLayers(m.flatEdit);
            const int top = 24;
            const int bottom = h - 84;
            const int rows = std::max(1, (bottom - top) / 12);
            Plain(b, cx - 150, top - 2, 150, "Layer Material", "");
            Plain(b, cx, top - 2, 150, "Height", "");
            int y = top + 10;
            int shown = 0;
            int height = 0;
            for (const screen::FlatLayerRow& l : layers)
                height += l.count;
            for (auto it = layers.rbegin(); it != layers.rend() && shown < rows - 1; ++it, ++shown) {
                std::string name = it->block.starts_with("minecraft:") ? it->block.substr(10) : it->block;
                for (char& c : name)
                    if (c == '_')
                        c = ' ';
                if (!name.empty())
                    name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                Plain(b, cx - 150, y, 150, name, "");
                Plain(b, cx, y, 150,
                      std::to_string(it->count) +
                          (shown == 0 ? " - Top" : (std::next(it) == layers.rend() ? " - Bottom" : "")),
                      "");
                y += 12;
            }
            if (layers.empty())
                Plain(b, 0, top + 20, w, "Invalid layers: use block or count*block, separated by commas",
                      "ctr yellow");
            else
                Plain(b, 0, bottom + 2, w, "Total height: " + std::to_string(height) + " of 384", "ctr");
            Field(b, kFlatField, cx - 155, h - 70, 310, m.flatEdit, m.typing, m.caret);
            const int preset = screen::FlatPresetIndex(m.flatEdit);
            Btn(b, kFlatPreset, cx - 155, h - 46, 310,
                std::string("Preset: ") + (preset < 0 ? "Custom" : screen::kFlatPresets[preset].name));
            Btn(b, layers.empty() ? "" : kFlatDone, cx - 155, h - 22, 150, "Done", layers.empty());
            Btn(b, kFlatCancel, cx + 5, h - 22, 150, "Cancel");
        }

        void DeleteWorld(SceneBuilder& b, const TitleModel& m, int w, int h) {
            Backdrop(b, m, w, h);
            const int cx = w / 2;
            const std::string name =
                m.worldSelected >= 0 && m.worldSelected < static_cast<int>(m.worlds.size())
                    ? m.worlds[static_cast<size_t>(m.worldSelected)].name
                    : std::string();
            const int y = std::max(20, h / 2 - 40);
            Plain(b, 0, y, w, "Are you sure you want to delete this world?", "ctr");
            Plain(b, 0, y + 20, w, "'" + name + "' will be lost forever! (A long time!)", "ctr");
            Btn(b, kDeleteWorldOk, cx - 154, y + 44, 150, "Delete");
            Btn(b, kDeleteWorldCancel, cx + 4, y + 44, 150, "Cancel");
        }
    }

    SceneDoc BuildTitleScene(const TitleModel& m, int guiW, int guiH) {
        SceneDoc doc;
        doc.scene.theme = Theme::Title;
        doc.scene.panoSpan = static_cast<float>(std::max(guiH * 5 / 4, 64) * 4);
        SceneBuilder b(doc.scene.nodes);
        if (m.page == TitlePage::Accounts || m.page == TitlePage::AccountName ||
            m.page == TitlePage::AccountSignIn) {
            PanoramaFallback(b, m, guiW, guiH);
            Shade(b, guiW, guiH);
            account_panel::Draw(b, m, guiW, guiH);
            const auto bar = TitleListScrollbar(m, guiW, guiH);
            if (bar.maxScroll > 0)
                kit::Rect(b, bar.x, bar.thumbY, bar.w - 2, bar.thumbH, "#858a92", "19");
            return doc;
        }
        switch (m.page) {
        case TitlePage::Main:
            Main(b, m, guiW, guiH);
            break;
        case TitlePage::Servers:
            Servers(b, m, guiW, guiH);
            break;
        case TitlePage::Edit:
            Edit(b, m, guiW, guiH);
            break;
        case TitlePage::Direct:
            Direct(b, m, guiW, guiH);
            break;
        case TitlePage::AddRealm:
            AddRealm(b, m, guiW, guiH);
            break;
        case TitlePage::Accounts:
            Accounts(b, m, guiW, guiH);
            break;
        case TitlePage::AccountName:
            AccountName(b, m, guiW, guiH);
            break;
        case TitlePage::AccountSignIn:
            AccountSignIn(b, m, guiW, guiH);
            break;
        case TitlePage::Replays:
            Replays(b, m, guiW, guiH);
            break;
        case TitlePage::ReplayRename:
            ReplayRename(b, m, guiW, guiH);
            break;
        case TitlePage::ReplayDelete:
            ReplayDelete(b, m, guiW, guiH);
            break;
        case TitlePage::Worlds:
            Worlds(b, m, guiW, guiH);
            break;
        case TitlePage::CreateWorld:
            CreateWorld(b, m, guiW, guiH);
            break;
        case TitlePage::EditWorld:
            EditWorld(b, m, guiW, guiH);
            break;
        case TitlePage::DeleteWorld:
            DeleteWorld(b, m, guiW, guiH);
            break;
        case TitlePage::SuperflatWorld:
            SuperflatWorld(b, m, guiW, guiH);
            break;
        }
        const auto bar = TitleListScrollbar(m, guiW, guiH);
        if (bar.maxScroll > 0 && bar.h > 0) {
            kit::Rect(b, bar.x, bar.top, bar.w, bar.h, "#181818", "18");
            kit::Rect(b, bar.x, bar.thumbY, bar.w, bar.thumbH, "#b0b0b0", "19");
        }
        return doc;
    }

}
