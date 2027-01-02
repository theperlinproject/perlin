#include "client/ui/Hud.hpp"
#include "PauseFrame.hpp"
#include "PauseScreen.hpp"

#include <utility>

namespace perlin::screen {
    // The page is as large as the screen, so that its marks can show the area on it.
    void PauseScreen::UpdateSafeArea(PauseFrame& f) {
        auto& area = services.options.safeArea;
        if (!area.chosen) {
            const auto edges = host.input.DeviceInsets();
            area = SafeArea::FromEdges(edges.left, edges.top, edges.right, edges.bottom, f.fbW, f.fbH);
            area.chosen = true;
            services.options.Save();
        }
        auto& overlay = f.hud.Overlay();
        const safe_area::Page page(f.guiW, f.guiH);
        const float x = f.mx / f.scale, y = f.my / f.scale;
        if (!f.down) {
            if (safeAreaDrag >= 0)
                services.options.Save();
            safeAreaDrag = -1;
        } else if (!leftDown && f.clickReady) {
            safeAreaDrag = page.RowAt(x, y);
        }
        if (safeAreaDrag >= 0)
            safe_area::Set(area, safeAreaDrag, page.ValueAt(x));
        SubmitPackOverlay(f.hud, page.Draw(area, page.RowAt(x, y), safeAreaDrag), "safe area");
        overlay.MouseMove(x, y);
        f.hud.UpdateOverlay(f.fbW, f.fbH, services.options.guiScale);
        const bool clicked = !f.down && leftDown && f.clickReady && safeAreaReady;
        safeAreaReady |= !f.down;
        leftDown = f.down;
        if (clicked && overlay.OverlayHover() == safe_area::Page::kConfirm)
            CloseSafeArea(f.hud);
    }

    void PauseScreen::OpenSafeArea() {
        safeAreaBack = view;
        view = pause_view::kSafeArea;
        safeAreaDrag = -1;
        safeAreaReady = false;
        optionsUi.signature.clear();
    }

    void PauseScreen::CloseSafeArea(ui::Hud& hud) {
        services.options.Save();
        view = std::exchange(safeAreaBack, pause_view::kMenu);
        safeAreaDrag = -1;
        safeAreaReady = false;
        signature.clear();
        optionsUi.signature.clear();
        hud.Overlay().ClearOverlay();
    }
}
