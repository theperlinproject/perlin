#pragma once
#include <algorithm>
#include <cmath>

namespace perlin::ui {
    struct Scrollbar {
        float x = 0, top = 0, w = 6, h = 0, thumbY = 0, thumbH = 0, maxScroll = 0;

        bool Contains(float gx, float gy) const {
            return maxScroll > 0.0f && h > thumbH && gx >= x && gx < x + w && gy >= top && gy < top + h;
        }
        bool OnThumb(float gy) const {
            return gy >= thumbY && gy < thumbY + thumbH;
        }
        // Where in the thumb a press holds it: pressing the track grabs the thumb's middle, so the
        // thumb jumps to the pointer and keeps following it.
        float Grab(float gy) const {
            return OnThumb(gy) ? gy - thumbY : thumbH / 2.0f;
        }
        float ScrollFor(float gy, float grab) const {
            const float travel = h - thumbH;
            if (travel <= 0.0f || maxScroll <= 0.0f)
                return 0.0f;
            return std::clamp((gy - grab - top) / travel, 0.0f, 1.0f) * maxScroll;
        }
    };

    inline Scrollbar MakeScrollbar(float x, float top, float h, float contentH, float scroll, float maxScroll,
                                   float minThumb = 16.0f, float width = 6.0f) {
        Scrollbar b;
        b.x = x;
        b.top = top;
        b.h = h = std::max(0.0f, h);
        b.w = width;
        b.maxScroll = std::max(0.0f, maxScroll);
        b.thumbH =
            contentH > 0.0f ? std::min(h, std::max(std::min(minThumb, h * 0.75f), h * h / contentH)) : h;
        const float at = b.maxScroll > 0.0f ? std::clamp(scroll, 0.0f, b.maxScroll) / b.maxScroll : 0.0f;
        b.thumbY = top + (h - b.thumbH) * at;
        return b;
    }

    inline Scrollbar ChatHistoryScrollbar(int total, int page, int scroll, float lineHeight, float scale,
                                          float bottom) {
        const int range = std::max(0, total - page);
        const float unit = std::max(0.0f, lineHeight * scale);
        const float height = page * unit;
        return MakeScrollbar(0, bottom - height, height, total * unit, static_cast<float>(range - scroll),
                             static_cast<float>(range), 8.0f, 4.0f);
    }

    // Capture belongs to the scrollbar, not to the current hover target. A
    // release after a drag is consumed even outside the track.
    struct ScrollbarDrag {
        bool active = false;
        float grab = 0;
        void Reset() {
            active = false;
            grab = 0;
        }
        bool Update(const Scrollbar& bar, float x, float y, bool pressed, bool down, float& scroll) {
            const bool wasActive = active;
            if (!down) {
                Reset();
                return wasActive;
            }
            if (bar.maxScroll <= 0 || bar.h <= bar.thumbH)
                return active;
            if (!active && pressed && bar.Contains(x, y)) {
                active = true;
                grab = bar.Grab(y);
            }
            if (!active)
                return false;
            scroll = bar.ScrollFor(y, std::clamp(grab, 0.0f, bar.thumbH));
            return true;
        }
        bool Update(const Scrollbar& bar, float x, float y, bool pressed, bool down, int& scroll) {
            float value = static_cast<float>(scroll);
            const bool consumed = Update(bar, x, y, pressed, down, value);
            scroll = static_cast<int>(std::lround(value));
            return consumed;
        }
    };

}
