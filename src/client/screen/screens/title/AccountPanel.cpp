#include "AccountPanel.hpp"
#include "client/ui/PanelText.hpp"
#include "client/ui/TextFieldRuns.hpp"
#include "client/ui/TextEdit.hpp"

namespace perlin::ui::account_panel {
    namespace {
        using panel_text::Fit;
        using panel_text::Text;

        void Panel(SceneBuilder& b, int x, int y, int w, int h) {
            kit::Rect(b, x, y, w, h, "#08090b");
            kit::Rect(b, x + 1, y + 1, w - 2, h - 2, "#414349");
            kit::Rect(b, x + 2, y + 2, w - 4, h - 4, "#181a20");
        }

        void Heading(SceneBuilder& b, int x, int y, int width, const std::string& label) {
            Text(b, x, y, width, label, "#ffffff", true);
            const auto face = draw::FaceFromFamily("minecraft-five", 8, false, false);
            const int start = draw::StringWidth(face, label) + 7;
            if (start < width)
                kit::Rect(b, x + start, y + 3, width - start, 1, "#393b40");
        }

        void Field(SceneBuilder& b, int x, int y, int width, const std::string& value, bool focus, bool caret,
                   bool search) {
            kit::Begin(b, x, y, width, 20, "clip", search ? kSearch : kAccountNameField, "5");
            kit::Rect(b, 0, 0, width, 20, focus ? "#ffffff" : "#484b52");
            kit::Rect(b, 1, 1, width - 2, 18, "#0c0e11");
            const int space = width - (search ? 65 : 12);
            if (value.empty() && !focus) {
                Text(b, 6, 6, space, space < 140 ? "Search accounts..." : "Search saved accounts...",
                     "#bfc2c9");
            } else if (!focus) {
                Text(b, 6, 6, space, value);
            } else {
                const auto face = draw::FaceFromFamily("minecraft", 8, false, false);
                size_t pos, first, last;
                TextEdit::Focused().State(value, pos, first, last);
                const int shift = std::max(0, draw::StringWidth(face, value.substr(0, pos)) + 6 - space);
                kit::Begin(b, 6, 6, space, 11, "clip");
                auto& label = kit::Label(b, -shift, 0, draw::StringWidth(face, value) + 12, "",
                                         TextFieldRuns(value, caret));
                label.kind = SceneNode::Text;
                label.family = "minecraft-shadow";
                label.h = 11;
                b.End();
            }
            if (search) {
                kit::Begin(b, width - 56, 0, 56, 20, "", value.empty() ? kSearch : kClear);
                Text(b, 0, 6, 50, value.empty() ? "Ctrl + F" : "Clear", "#b4b8c1", false, true);
                b.End();
            }
            b.End();
        }

        std::string Name(const AccountRow& a) {
            if (!a.name.empty())
                return a.name;
            return a.java ? "(profile not loaded)" : a.microsoft ? "(gamertag not known yet)" : "?";
        }

        void Row(SceneBuilder& b, const TitleModel& m, int index, int x, int y, int w, int h) {
            const auto& a = m.accounts[index];
            const auto& p = m.accountPanel;
            const bool linked = !a.linkedId.empty();
            const auto id = std::to_string(index);
            const int head = h - 10, left = head + 12, by = (h - 20) / 2;
            kit::Begin(b, x, y, w, h, "acc", a.active ? "" : kAccountRowPrefix + id, "4");
            kit::Rect(b, 0, 0, w, h, a.active ? "#404448" : "#212327");
            kit::Rect(b, 1, 1, w - 2, h - 2, a.active ? "#24282c" : "#101115");
            if (a.active)
                kit::Rect(b, 0, 0, 2, h, "#92de80");
            else
                kit::Rect(b, 1, 1, w - 2, h - 2, "#303338", "auto", "hl");
            kit::Rect(b, 5, 4, head + 2, head + 2, "#08090b");
            if (!a.headKey.empty())
                kit::Image(b, 6, 5, head, head, "mchead:" + a.headKey);
            else {
                kit::Rect(b, 6, 5, head, head, a.microsoft ? "#396b41" : "#505359");
                const auto initial = !a.name.empty() && static_cast<unsigned char>(a.name[0]) < 128
                                         ? a.name.substr(0, 1)
                                         : "?";
                Text(b, 6 + head / 2 - 3, h / 2 - 4, 10, initial);
            }
            int right = w - 6;
            const auto action = [&](const char* prefix, int width, const char* label) -> SceneNode& {
                right -= width + 4;
                return kit::Button(b, prefix + id, right + 4, by, width, kit::Plain(label));
            };
            if (linked)
                action(kAccountUnlinkPrefix, 51, "Unlink");
            else {
                auto& trash = action(kAccountRemovePrefix, 21, "");
                trash.cls += " danger";
                SceneBuilder icon(trash.children);
                kit::Image(icon, 5, 3, 12, 12, "mcres:ui/wardrobe/trash.png");
                if (p.active >= 0 && CanLink(m.accounts[p.active], a))
                    action(kAccountLinkPrefix, 38, "Link");
            }
            if (!a.active)
                action(kAccountRowPrefix, 36, "Use");
            Text(b, left, by, right - left - 2, Name(a));
            const char* color = a.active ? "#a2e797" : "#b8bbc3";
            Text(b, left, by + 12, right - left, Edition(a), color);
            if (linked) {
                auto& chain = kit::Image(b, left + 45, by + 12, 12, 7, "mcres:ui/accounts/link.png");
                chain.tint = color;
                Text(b, left + 61, by + 12, right - left - 61, "Java", color);
            }
            b.End();
        }
    }

    void Draw(SceneBuilder& b, const TitleModel& m, int w, int h) {
        const auto& p = m.accountPanel;
        const Layout l(m, w, h);
        const int x = l.x, y = l.y, width = l.width, menuX = x + width - 104;
        const int inner = width - 18, count = int(p.saved.size());
        kit::Begin(b, 0, 0, w, h, "clip", "account_panel", "12");
        Field(b, x, y, width - 109, p.search, p.focused, m.caret, true);
        auto& select = kit::Button(b, kEditions, menuX, y, 79, kit::Plain(kLabels[p.edition]));
        if (p.dialog == AccountDialog::Editions)
            select.cls += " latched";
        SceneBuilder arrow(select.children);
        for (int i = 0; i < 4; ++i)
            kit::Rect(arrow, 66 + i, 8 + i, 7 - 2 * i, 1, "#ffffff");
        auto& add = kit::Button(b, kAdd, x + width - 20, y, 20, {});
        SceneBuilder plus(add.children);
        kit::Image(plus, 5, 4, 10, 10, "mcres:ui/accounts/plus.png");
        Panel(b, x, y + 25, width, l.height - 50);
        if (p.active >= 0) {
            Heading(b, x + 9, y + 33, inner, "IN USE");
            Row(b, m, p.active, x + 8, y + 47, inner, l.row - 2);
        }
        Heading(b, x + 9, l.listY - 14, inner,
                (p.search.empty() ? "SAVED ACCOUNTS (" : "RESULTS (") + std::to_string(count) + ")");
        if (!count)
            Text(b, x + 10, l.listY + 9, inner,
                 !p.search.empty() ? "No matching saved accounts."
                 : p.active >= 0   ? "No other accounts saved."
                                   : "Add an account to get started.",
                 "#b8bbc3");
        for (int i = 0; i < l.rows && l.scroll + i < count; ++i)
            Row(b, m, p.saved[l.scroll + i], x + 8, l.listY + i * l.row, inner, l.row - 2);
        kit::Button(b, kAccountDone, x, y + l.height - 20, width, kit::Plain("Done"));
        b.End();

        if (p.dialog == AccountDialog::Editions) {
            kit::Begin(b, 0, 0, w, h, "clip", kCancel, "30");
            Panel(b, menuX, y + 19, 79, 58);
            for (int i = 0; i < 3; ++i) {
                kit::Begin(b, menuX + 2, y + 21 + 18 * i, 75, 18, "acc", kOptions[i], "2");
                kit::Rect(b, 0, 0, 75, 18, i == p.edition ? "#35383e" : "#15171c");
                kit::Rect(b, 0, 0, 75, 18, "#474b53", "auto", "hl");
                Text(b, 5, 5, 65, kLabels[i]);
                b.End();
            }
            b.End();
            return;
        }
        const bool offline = m.page == TitlePage::AccountName, login = m.page == TitlePage::AccountSignIn;
        const auto* target = Target(m);
        if (!offline && !login && !target)
            return;
        const int dw = std::min(w - 16, login ? 300 : 264), dh = login ? 134 : offline ? 97 : 104;
        const int dx = (w - dw) / 2, dy = (h - dh) / 2;
        kit::Begin(b, 0, 0, w, h, "clip", "account_modal", "30");
        kit::Rect(b, 0, 0, w, h, "#03040abc");
        Panel(b, dx, dy, dw, dh);
        kit::Begin(b, dx + 10, dy + 10, dw - 20, dh - 20, "clip", "", "2");
        const int full = dw - 20, half = (full - 4) / 2, bottom = dh - 40;
        if (login) {
            Heading(b, 0, 0, full, m.javaSignIn ? "ADD JAVA ACCOUNT" : "ADD BEDROCK ACCOUNT");
            if (!m.signInCode.empty()) {
                Text(b, 0, 17, full, "Open this page in your browser", "#b8bbc3");
                kit::Label(b, 0, 30, full, "", kit::Plain(m.signInUrl, "#ffe28a"));
                Text(b, 0, 54, full, "Enter code  " + m.signInCode, "#a2e797");
            }
            kit::Label(b, 0, m.signInCode.empty() ? 24 : 69, full, "",
                       kit::Plain(m.signInStatus.empty() && m.signInCode.empty() ? "Contacting Microsoft..."
                                                                                 : m.signInStatus,
                                  "#b8bbc3"));
            kit::Button(b, kAccountCancel, 0, bottom, full, kit::Plain("Cancel"));
        } else {
            kit::Button(b, offline ? kAccountCancel : kCancel, 0, bottom, half, kit::Plain("Cancel"));
            if (offline) {
                Heading(b, 0, 0, full, "ADD OFFLINE ACCOUNT");
                Text(b, 0, 15, full, "Player name", "#b8bbc3");
                Field(b, 0, 27, full, m.accountName, m.typing, m.caret, false);
                kit::Button(b, kAccountNameDone, half + 4, bottom, half, kit::Plain("Add"),
                            m.accountName.empty());
            } else {
                const bool remove = p.dialog == AccountDialog::Remove, link = p.dialog == AccountDialog::Link;
                Heading(b, 0, 0, full,
                        remove ? "REMOVE ACCOUNT"
                        : link ? "LINK ACCOUNTS"
                               : "UNLINK ACCOUNTS");
                Text(b, 0, 17, full, Name(*target));
                if (link)
                    Text(b, 0, 32, full, "Link with " + Name(m.accounts[p.active]) + "?");
                else
                    kit::Label(b, 0, 32, full, "",
                               kit::Plain(remove ? "Remove this account from this device?"
                                                 : "Keep both profiles saved as separate accounts?",
                                          "#b8bbc3"));
                auto& ok = kit::Button(b, kConfirm, half + 4, bottom, half,
                                       kit::Plain(remove ? "Remove"
                                                  : link ? "Link"
                                                         : "Unlink"));
                if (remove)
                    ok.cls += " danger";
            }
        }
        b.End();
        b.End();
    }
}
