#pragma once
#include "options/Spacing.hpp"
#include "options/RowHint.hpp"
#include <algorithm>
#include <string>
#include <unordered_map>

namespace perlin::screen::mod_panel {
    enum Tab { Settings, Details, Permissions };
    enum Popup { None, Sort, Approve, Revoke, Reset, Remove };
    struct Rect {
        int x, y, w, h = 20;
        bool Has(float a, float b) const {
            return a >= x && b >= y && a < x + w && b < y + h;
        }
    };
    struct State {
        int filter = 0, sort = 0, tab = Settings, drag = -1, dropdown = -1, first = 0;
        float dragX = -1;
        bool focused = false, reveal = true;
        std::string measured;
        int measuredWidth = 0, measuredHeight = 0;
        Popup popup = None;
        Rect held{};
        std::string heldMod;
        bool ButtonClick(Rect button, const std::string& id, bool press, bool down) {
            if (press) {
                held = button;
                heldMod = id;
                return !button.w;
            }
            if (down || !held.w)
                return false;
            const bool match =
                heldMod == id && held.x == button.x && held.y == button.y && held.w == button.w;
            held = {};
            return match;
        }
        std::string editing, target, control;
        settings::RowHint hint;
        // Values when the editor opened, of settings that need a reload.
        std::unordered_map<std::string, std::string> opened;
        unsigned requested = 0;
        std::string failure;
        void Dismiss() {
            held = {};
            popup = None;
            drag = dropdown = -1;
            control.clear();
            target.clear();
            failure.clear();
        }
        void Select(int next) {
            Dismiss();
            tab = next;
            focused = false;
        }
    };
    struct Layout {
        int margin, top, bottom, left, right, width, end, list, body, footer, button;
        int gap, search, pad, row;
        Layout(int w, int h) {
            const settings::Spacing mix(w, h);
            margin = mix(5, 14);
            gap = mix(4, 8);
            search = mix(20, 24);
            pad = mix(4, 8);
            row = mix(39, 46);
            top = margin + search + gap;
            footer = h - margin - 20;
            bottom = footer - gap;
            end = w - margin;
            left = std::max(125, (w - 2 * margin - gap) * 36 / 100);
            right = margin + left + gap;
            width = end - right;
            list = top + mix(47, 58);
            body = top + (h < 235 ? 57 : mix(68, 80));
            button = std::min(110, (w - 2 * margin - 16) / 5);
        }
        Rect Filter(int i) const {
            int n = (left - 2 * pad + 2) / 3;
            return {margin + pad + i * n, top + pad, n - 2};
        }
        Rect Category(int i) const {
            int n = (width - 2 * pad + 2) / 3;
            return {right + pad + i * n, body - 23, n - 2};
        }
        Rect Action(int i) const {
            return {i == 0 ? margin : end - button - (3 - i) * (button + 4), footer, button};
        }
        Rect RemoveButton() const {
            return {end - button - 3 * (button + 4), footer, button};
        }
        Rect SortBox() const {
            return {margin + left - std::min(89, left / 2) - pad, list - 21, std::min(89, left / 2)};
        }
        Rect Orders(int step) const {
            return {margin + 4, std::min(list - 1, bottom - 4 * step), left - 8, 4 * step};
        }
        Rect SwitchBox() const {
            return {end - pad - 38, top + (body - top - 22) / 2 - 10, 38};
        }
    };
    inline bool Before(int sort, bool aFav, bool bFav, bool aEnabled, bool bEnabled, const std::string& a,
                       const std::string& b) {
        if (sort == 0 && aFav != bFav)
            return aFav;
        if (sort == 2 && aEnabled != bEnabled)
            return aEnabled;
        return sort == 1 ? a > b : a < b;
    }
}
