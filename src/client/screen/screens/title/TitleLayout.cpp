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
    int TitleWorldListTop() {
        return 48;
    }
    int TitleWorldListBottom(int guiH) {
        return guiH - 60;
    }
    int TitleWorldRows(int guiH) {
        return std::max(1, (TitleWorldListBottom(guiH) - TitleWorldListTop() - 4) / kRowH);
    }

    int TitleRowHeight() {
        return kRowH;
    }
    int TitleListTop() {
        return 32;
    }
    int TitleListBottom(int guiH) {
        return guiH - 64;
    }
    int TitleVisibleRows(int guiH) {
        return std::max(1, (TitleListBottom(guiH) - TitleListTop() - 4) / kRowH);
    }

    Scrollbar TitleListScrollbar(const TitleModel& m, int w, int h) {
        int count = 0, rows = TitleVisibleRows(h), scroll = 0;
        float x = std::clamp(float(w / 2 + kRowW / 2 + 8), 0.0f, std::max(0.0f, float(w - 7)));
        float top = TitleListTop(), height = TitleListBottom(h) - top;
        switch (m.page) {
        case TitlePage::Servers:
            count = static_cast<int>(m.Shown().size());
            scroll = m.scroll;
            break;
        case TitlePage::Replays:
            count = static_cast<int>(m.replays.size());
            scroll = m.replayScroll;
            break;
        case TitlePage::Worlds:
            count = static_cast<int>(m.worlds.size());
            rows = TitleWorldRows(h);
            scroll = m.worldScroll;
            x = std::clamp(float(w / 2 + kWorldRowW / 2 + 8), 0.0f, std::max(0.0f, float(w - 7)));
            top = TitleWorldListTop();
            height = TitleWorldListBottom(h) - top;
            break;
        case TitlePage::Accounts: {
            count = static_cast<int>(m.accounts.size());
            rows = std::max(1, std::min(count, TitleAccountRows(h)));
            scroll = m.accountScroll;
            const int ph = 46 + rows * 24 + 80;
            const int pw = std::min(304, std::max(180, w - 16));
            x = std::clamp(float(w / 2 + pw / 2 - 10), 0.0f, std::max(0.0f, float(w - 7)));
            top = std::max(20, h / 2 - ph / 2 + 8) + 41;
            height = rows * 24 - 2;
            break;
        }
        default:
            return {};
        }
        return MakeScrollbar(x, top, height, std::max(0.0f, height) * count / std::max(1, rows),
                             static_cast<float>(scroll), static_cast<float>(std::max(0, count - rows)));
    }

    int TitleAccountRows(int guiH) {
        return std::max(1, (guiH - 20 - 6 - 126) / 24);
    }

}
