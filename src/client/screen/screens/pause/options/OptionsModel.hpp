#pragma once

#include "client/systems/i18n/Lang.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace perlin::screen {
    namespace options_detail {
        inline std::string Percent(float v) {
            return std::to_string(static_cast<int>(std::lround(v * 100.0f))) + "%";
        }
        inline std::string OnOff(bool on) {
            return on ? i18n::TrOr("options.on", "ON") : i18n::TrOr("options.off", "OFF");
        }
        inline float Snap(float f, float steps) {
            return std::round(std::clamp(f, 0.0f, 1.0f) * steps) / steps;
        }
        inline constexpr int kGuiScales[] = {0, 1, 2, 3, 4};
    }

    struct OptRow {
        OptRow(std::string label, std::string value, float fraction, std::function<void(float, bool)> apply,
               bool header = false, bool locked = false, bool wide = false, int tab = 0,
               std::string icon = {}, bool formatted = false)
            : label(std::move(label)), value(std::move(value)), fraction(fraction), apply(std::move(apply)),
              header(header), locked(locked), wide(wide), tab(tab), icon(std::move(icon)),
              formatted(formatted) {}

        std::string label, value;
        float fraction;
        std::function<void(float, bool)> apply;
        bool header;
        bool locked;
        bool wide;
        int tab;
        std::string icon;
        bool formatted;
        bool numericInput = true;
    };

    struct OptionsModel {
        std::vector<OptRow> rows;
        int columns = 2;
        std::string title = i18n::TrOr("options.title", "Options");
        std::function<void(int)> navigate;

        void Header(const std::string& label) {
            OptRow row{label, "", -1.0f, [](float, bool) {}};
            row.header = true;
            rows.push_back(std::move(row));
        }
        void Nav(const std::string& label, int page) {
            rows.push_back({label, "", -1.0f, [go = navigate, page](float, bool click) {
                                if (click)
                                    go(page);
                            }});
        }
        void Toggle(const std::string& label, bool& ref) {
            rows.push_back({label, options_detail::OnOff(ref), -1.0f, [&ref](float, bool click) {
                                if (click)
                                    ref = !ref;
                            }});
        }
        void Slider(const std::string& label, const std::string& value, float fraction,
                    std::function<void(float)> set) {
            rows.push_back({label, value, fraction, [set = std::move(set)](float f, bool) {
                                set(f);
                            }});
        }
        void Choice(const std::string& label, std::string& ref,
                    std::vector<std::pair<std::string, std::string>> values) {
            std::string shown = ref;
            for (const auto& [id, name] : values)
                if (id == ref)
                    shown = name;
            rows.push_back({label, shown, -1.0f, [&ref, values](float, bool click) {
                                if (!click)
                                    return;
                                size_t at = 0;
                                for (size_t i = 0; i < values.size(); i++)
                                    if (values[i].first == ref)
                                        at = i;
                                ref = values[(at + 1) % values.size()].first;
                            }});
        }
        void Volume(const char* key, const char* fallback, float& ref) {
            Slider(i18n::TrOr(key, fallback),
                   ref <= 0.001f ? i18n::TrOr("options.off", "OFF") : options_detail::Percent(ref), ref,
                   [&ref](float f) {
                       ref = options_detail::Snap(f, 100.0f);
                   });
        }
    };

}
