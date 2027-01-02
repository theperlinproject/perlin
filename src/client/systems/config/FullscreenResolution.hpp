#pragma once

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::display {
    // Wayland never switches the monitor. There the game draws fewer pixels and the desktop enlarges them.
    constexpr bool CanSelectMode(std::string_view driver) {
        return !driver.empty() && driver != "dummy" && driver != "offscreen";
    }

    // Pixel dimensions and refresh rate, not a monitor-specific enumeration index.
    // All-zero selects the current desktop mode (borderless fullscreen).
    struct FullscreenMode {
        int width = 0;
        int height = 0;
        int refreshMilliHz = 0;

        constexpr bool Valid() const {
            return width > 0 && height > 0 && width <= 65535 && height <= 65535 && refreshMilliHz >= 0 &&
                   refreshMilliHz <= 1000000;
        }
        constexpr auto operator<=>(const FullscreenMode&) const = default;
    };

    constexpr FullscreenMode Normalize(FullscreenMode mode) {
        return mode.Valid() ? mode : FullscreenMode{};
    }

    inline FullscreenMode FromDisplayMode(int w, int h, double density, double hz) {
        if (!std::isfinite(density) || density <= 0 || !std::isfinite(hz) || hz < 0 || hz > 1000)
            return {};
        const double pw = std::round(w * density), ph = std::round(h * density);
        if (pw < 1 || ph < 1 || pw > 65535 || ph > 65535)
            return {};
        return {static_cast<int>(pw), static_cast<int>(ph), static_cast<int>(std::lround(hz * 1000))};
    }

    struct FullscreenModes {
        FullscreenMode desktop;
        std::vector<FullscreenMode> modes; // explicit modes only, no desktop sentinel

        void Canonicalize() {
            desktop = Normalize(desktop);
            std::erase_if(modes, [](auto mode) {
                return !mode.Valid();
            });
            std::sort(modes.begin(), modes.end());
            modes.erase(std::unique(modes.begin(), modes.end()), modes.end());
        }
        size_t Index(FullscreenMode mode) const {
            mode = Normalize(mode);
            // Avoid MSVC STL's vectorized std::find path for this three-int record.
            for (size_t i = 0; i < modes.size(); ++i) {
                if (modes[i] == mode)
                    return i + 1;
            }
            return 0;
        }
        FullscreenMode At(size_t index) const {
            return index > 0 && index <= modes.size() ? modes[index - 1] : FullscreenMode{};
        }
        float Fraction(FullscreenMode mode) const {
            return modes.empty() ? 0.0f : static_cast<float>(Index(mode)) / static_cast<float>(modes.size());
        }
        FullscreenMode FromSlider(float fraction) const {
            if (!std::isfinite(fraction) || modes.empty())
                return {};
            return At(static_cast<size_t>(std::llround(std::clamp(fraction, 0.0f, 1.0f) * modes.size())));
        }
    };

    inline std::string ModeLabel(FullscreenMode mode) {
        if (!mode.Valid())
            return "Current";
        std::string text = std::to_string(mode.width) + "x" + std::to_string(mode.height);
        if (mode.refreshMilliHz) {
            text += " @ " + std::to_string(mode.refreshMilliHz / 1000);
            if (const int remainder = mode.refreshMilliHz % 1000) {
                std::string decimals = std::to_string(1000 + remainder).substr(1);
                while (decimals.back() == '0')
                    decimals.pop_back();
                text += "." + decimals;
            }
            text += " Hz";
        }
        return text;
    }

    inline std::string SelectionLabel(const FullscreenModes& modes, FullscreenMode selected) {
        if (modes.Index(selected) != 0)
            return ModeLabel(selected);
        return modes.desktop.Valid() ? "Current (" + ModeLabel(modes.desktop) + ")" : "Current";
    }
}
