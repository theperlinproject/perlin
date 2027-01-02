#include "client/screen/screens/forms/FormValues.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/screen/screens/forms/FormScreen.hpp"
#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/input/Input.hpp"
#include "client/ui/ChatLog.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "util/Env.hpp"
#include "util/FileIo.hpp"
#include "util/Strings.hpp"

#include "client/systems/text/FormatCodes.hpp"
#include "util/JsonValue.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/HudData.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/UiSprite.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/TextEdit.hpp"
#include "client/ui/AssetServices.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <unordered_set>
#include "network/http/Http.hpp"
#include "util/Log.hpp"
#include "util/TaskGroup.hpp"

namespace perlin::ui {
    std::string FormatFormNumber(double v) {
        char buf[48];
        if (v == std::floor(v) && std::fabs(v) < 1e12)
            std::snprintf(buf, sizeof(buf), "%.1f", v);
        else
            std::snprintf(buf, sizeof(buf), "%.6g", v);
        return buf;
    }

    std::string FormSliderText(double v) {
        // The shortest text that reads back as the same number. std::to_chars does this for float only
        // from iOS 16.3 and macOS 13.3 on.
        const float value = static_cast<float>(v);
        char buf[48];
        if (value == std::floor(value) && std::fabs(value) < 1e5f) {
            std::snprintf(buf, sizeof(buf), "%.0f", static_cast<double>(value));
            return buf;
        }
        for (int digits = 1; digits <= 9; ++digits) {
            std::snprintf(buf, sizeof(buf), "%.*g", digits, static_cast<double>(value));
            if (std::strtof(buf, nullptr) == value)
                break;
        }
        return buf;
    }

    namespace {
        // Form text is either a plain string or, from the Script API's server-ui module, a
        // RawMessage: {"rawtext":[{"text":..},{"translate":..,"with":[..] or {"rawtext":[..]}}]}.
        // Reading only plain strings left titles and every button label blank.
        std::string RawText(const json::Value* v, unsigned depth = 0) {
            if (!v || depth > 16)
                return {};
            if (v->IsString())
                return v->StringOrEmpty();
            if (v->IsNumber()) {
                char buf[32];
                std::snprintf(buf, sizeof buf, "%g", v->NumberOr());
                return buf;
            }
            if (v->IsArray()) {
                std::string out;
                for (const auto& item : v->ArrayOrEmpty())
                    out += RawText(&item, depth + 1);
                return out;
            }
            if (!v->IsObject())
                return {};
            if (const auto* parts = v->Find("rawtext"))
                return RawText(parts, depth + 1);
            if (const auto* text = v->Find("text"))
                return RawText(text, depth + 1);
            if (const auto* key = v->Find("translate"); key && key->IsString()) {
                std::vector<std::string> args;
                if (const auto* with = v->Find("with")) {
                    const json::Value* list = with->IsObject() ? with->Find("rawtext") : with;
                    if (list && list->IsArray())
                        for (const auto& item : list->ArrayOrEmpty())
                            args.push_back(RawText(&item, depth + 1));
                }
                return i18n::Tr(key->StringOrEmpty(), args);
            }
            if (const auto* score = v->Find("score"))
                return RawText(score->Find("value"), depth + 1);
            return {};
        }

        std::string Str(const json::Value* j) {
            return RawText(j);
        }

        bool Flag(const json::Value* v, bool fallback = false) {
            return v ? v->IsBool() ? v->BoolOr() : v->IsNumber() ? v->NumberOr() != 0 : fallback : fallback;
        }

        std::string JsonString(const std::string& s) {
            json::Value j(s);
            return j.Dump();
        }

        int LineCount(const std::string& text, int perLine) {
            int lines = 0;
            size_t start = 0;
            while (start <= text.size()) {
                size_t end = text.find('\n', start);
                if (end == std::string::npos)
                    end = text.size();
                const std::string line = StripFormatCodes(text.substr(start, end - start));
                lines += std::max(1, static_cast<int>((line.size() + perLine - 1) / std::max(1, perLine)));
                start = end + 1;
            }
            return lines;
        }

        void NormalizeFormText(std::string& text) {
            for (char& c : text)
                if (c == '\t')
                    c = '\n';
            std::string collapsed;
            collapsed.reserve(text.size());
            bool lastBreak = true;
            for (const char c : text) {
                if (c == '\n') {
                    if (lastBreak)
                        continue;
                    lastBreak = true;
                    collapsed += c;
                    continue;
                }
                if (c == ' ') {
                    collapsed += c;
                    lastBreak = false;
                    continue;
                }
                lastBreak = false;
                collapsed += c;
            }
            while (!collapsed.empty() && collapsed.back() == '\n')
                collapsed.pop_back();
            text = std::move(collapsed);
        }

        std::string ImageSource(const FormButton& b) {
            if (b.imageData.empty())
                return {};
            if (b.imageType == "path") {
                std::string path = b.imageData;
                if (path.size() > 4 && path.compare(path.size() - 4, 4, ".png") == 0)
                    path.resize(path.size() - 4);
                return path;
            }
            if (b.imageType == "url") {
                if (FormImageReady(b.imageData))
                    return "mcurl:" + b.imageData;
            }
            return {};
        }

        float ButtonHeight(const std::string& label, float w, float h) {
            std::string shown = label;
            NormalizeFormText(shown);
            const int perLine = std::max(8, static_cast<int>(w / 5.2f));
            const int lines = std::max(1, LineCount(shown, perLine));
            return std::max(h, static_cast<float>(lines * 9 + 8));
        }

        SceneNode& Button(SceneBuilder& b, const std::string& id, const std::string& label, float x, float y,
                          float w, float h, const std::function<void()>& extra = {}) {
            std::string shown = label;
            NormalizeFormText(shown);
            const int perLine = std::max(8, static_cast<int>(w / 5.2f));
            const int lines = std::max(1, LineCount(shown, perLine));
            const float hh = ButtonHeight(label, w, h);
            SceneNode& box = kit::Begin(b, x, y, w, hh, "btn", id, "5");
            kit::Box(b, 1, 1, w - 3, hh - 4, "rim");
            kit::Box(b, 2, 2, w - 4, hh - 5, "face");
            kit::Box(b, 1, hh - 3, w - 2, 2, "shade");
            kit::Box(b, w - 2, 1, 1, hh - 4, "edge");
            SceneNode& lbl = kit::Label(b, 0, (hh - static_cast<float>(lines) * 9.0f) / 2.0f, w, "lbl",
                                        ParseFormatLines(shown, ""));
            lbl.h = static_cast<float>(lines * 9);
            if (extra)
                extra();
            b.End();
            return box;
        }
    }

    int FormSliderAt(const std::string& hoverId) {
        if (hoverId.size() < 3 || hoverId[0] != 'k' || hoverId[1] != ':')
            return -1;
        return std::atoi(hoverId.c_str() + 2);
    }

    bool FormDrag(FormModel& form, int index, float guiX) {
        if (index < 0 || static_cast<size_t>(index) >= form.elements.size())
            return false;
        FormElement& e = form.elements[static_cast<size_t>(index)];
        if (e.disabled || !e.visible || e.trackW <= 1.0f)
            return false;
        const double f = std::clamp(static_cast<double>((guiX - e.trackX) / e.trackW), 0.0, 1.0);
        if (e.kind == FormElement::Kind::Slider) {
            const double span = e.max - e.min;
            double v = e.min + f * span;
            v = e.min + std::round((v - e.min) / e.step) * e.step;
            v = std::clamp(v, e.min, e.max);
            if (v == e.number)
                return false;
            e.number = v;
            return true;
        }
        if (e.kind == FormElement::Kind::StepSlider) {
            const int last = static_cast<int>(e.options.size()) - 1;
            const int i = std::clamp(static_cast<int>(std::lround(f * last)), 0, std::max(0, last));
            if (i == e.index)
                return false;
            e.index = i;
            return true;
        }
        return false;
    }

    bool ParseForm(uint32_t id, const std::string& json, FormModel& out, bool local) {
        json::Value root;
        std::string error;
        if (!json::Value::Parse(json, root, error) || !root.IsObject())
            return false;
        out = FormModel{};
        out.id = id;
        out.title = Str(root.Find("title"));
        out.local = local;
        if (local) {
            out.showClose = Flag(root.Find("canClose"), true);
            out.packLayout = Flag(root.Find("packLayout"), true);
            if (const auto* rows = root.Find("rows"))
                out.slotRows = std::clamp(static_cast<int>(rows->NumberOr(0)), 0, 6);
        }
        const std::string type = Str(root.Find("type"));
        if (type == "modal") {
            out.type = FormModel::Type::Modal;
            out.content = Str(root.Find("content"));
            out.button1 = Str(root.Find("button1"));
            out.button2 = Str(root.Find("button2"));
            return true;
        }
        if (type == "custom_form") {
            out.type = FormModel::Type::Custom;
            out.submit = Str(root.Find("submit"));
            const json::Value* content = root.Find("content");
            if (content && content->IsArray()) {
                for (const json::Value& e : content->ArrayOrEmpty()) {
                    // The response is positional. Keep a slot even for a control we cannot draw.
                    FormElement& el = out.elements.emplace_back();
                    const std::string kind = Str(e.Find("type"));
                    el.text = Str(e.Find("text"));
                    if (kind == "label") {
                        el.kind = FormElement::Kind::Label;
                    } else if (kind == "header") {
                        el.kind = FormElement::Kind::Header;
                    } else if (kind == "divider") {
                        el.kind = FormElement::Kind::Divider;
                    } else if (kind == "input") {
                        el.kind = FormElement::Kind::Input;
                        el.placeholder = Str(e.Find("placeholder"));
                        el.value = Str(e.Find("default"));
                    } else if (kind == "toggle") {
                        el.kind = FormElement::Kind::Toggle;
                        el.flag = Flag(e.Find("default"));
                    } else if (kind == "slider") {
                        el.kind = FormElement::Kind::Slider;
                        el.min = e.Find("min") ? e.Find("min")->NumberOr(0) : 0;
                        el.max = e.Find("max") ? e.Find("max")->NumberOr(1) : 1;
                        el.step = e.Find("step") ? e.Find("step")->NumberOr(1) : 1;
                        el.max = std::max(el.max, el.min);
                        if (el.step <= 0)
                            el.step = 1;
                        el.number = e.Find("default") ? e.Find("default")->NumberOr(el.min) : el.min;
                    } else if (kind == "multiselect") {
                        el.kind = FormElement::Kind::MultiSelect;
                        if (const auto* options = e.Find("options"))
                            for (const auto& option : options->ArrayOrEmpty())
                                el.options.push_back(Str(&option));
                        el.selected.resize(el.options.size());
                        if (const auto* defaults = e.Find("default"))
                            for (const auto& option : defaults->ArrayOrEmpty()) {
                                const double index = option.NumberOr(-1);
                                if (index >= 0 && index < el.selected.size() && index == std::floor(index))
                                    el.selected[static_cast<size_t>(index)] = 1;
                            }
                    } else if (kind == "step_slider" || kind == "dropdown") {
                        el.kind =
                            kind == "dropdown" ? FormElement::Kind::Dropdown : FormElement::Kind::StepSlider;
                        const json::Value* list = e.Find(kind == "dropdown" ? "options" : "steps");
                        if (list && list->IsArray())
                            for (const json::Value& o : list->ArrayOrEmpty())
                                el.options.push_back(Str(&o));
                        if (const json::Value* d = e.Find("default"))
                            el.index = static_cast<int>(d->NumberOr(0));
                        if (el.options.empty())
                            el.options.push_back("");
                        el.index = std::clamp(el.index, 0, static_cast<int>(el.options.size()) - 1);
                    } else {
                        el.visible = false;
                        el.kind = FormElement::Kind::Spacer;
                        if (const auto* value = e.Find("default"))
                            el.value = value->Dump();
                    }
                }
            }
            return true;
        }
        out.type = FormModel::Type::Simple;
        out.content = Str(root.Find("content"));

        const json::Value* buttons = root.Find("buttons");
        // Only the newer elements list mixes buttons with non-selectable rows.
        const bool legacy = buttons && buttons->IsArray();
        if (!legacy)
            buttons = root.Find("elements");
        if (buttons && buttons->IsArray())
            for (const json::Value& b : buttons->ArrayOrEmpty()) {
                FormButton fb;
                fb.text = Str(b.Find("text"));
                fb.kind = legacy ? "button" : Str(b.Find("type"));
                if (const json::Value* img = b.Find("image")) {
                    fb.imageType = Str(img->Find("type"));
                    fb.imageData = Str(img->Find("data"));
                }
                out.buttons.push_back(std::move(fb));
            }
        return true;
    }

    namespace {
        double Number(const json::Value* v, double fallback) {
            return v && v->IsNumber() && std::isfinite(v->NumberOr()) ? v->NumberOr() : fallback;
        }
        std::string DduiText(const json::Value* v, unsigned depth = 0) {
            if (!v || depth > 16)
                return {};
            if (v->IsString())
                return v->StringOrEmpty();
            if (const auto* t = v->Find("text"))
                return DduiText(t, depth + 1);
            if (const auto* t = v->Find("translate"); t && t->IsString()) {
                std::vector<std::string> args;
                if (const auto* with = v->Find("with")) {
                    for (const auto& item : with->ArrayOrEmpty())
                        args.push_back(DduiText(&item, depth + 1));
                    for (const auto& item : with->ObjectOrEmpty())
                        args.push_back(DduiText(&item.second, depth + 1));
                }
                return i18n::Tr(t->StringOrEmpty(), args);
            }
            const auto* parts = v->Find("rawtext");
            if (!parts)
                parts = v;
            std::string result;
            for (const auto& item : parts->ArrayOrEmpty())
                result += DduiText(&item, depth + 1);
            if (parts != v)
                for (const auto& item : parts->ObjectOrEmpty())
                    result += DduiText(&item.second, depth + 1);
            return result;
        }
        std::string FieldPath(const json::Value& root, const std::string& base, const char* key) {
            const std::string path = base.empty() ? key : base + "." + key;
            return DduiState::At(root, path) ? path : std::string{};
        }
    }
    // Decode the built-in modalForm data contract, not arbitrary Ore UI compositions.
    bool ParseDdui(const DduiScreen& screen, const json::Value& root, FormModel& model) {
        if (screen.StoreName().empty() || !root.IsObject())
            return false;
        FormModel out;
        out.id = screen.formId;
        out.ddui = true;
        out.type = FormModel::Type::Custom;
        out.title = DduiText(root.Find("title"));
        out.showClose = Flag(root.Find("top_close_button_visible"), Flag(root.Find("closeButton"), true));
        auto addButton = [&](const json::Value& row, const std::string& base) {
            FormElement e;
            e.kind = FormElement::Kind::Button;
            e.text = DduiText(row.Find("label"));
            if (e.text.empty())
                e.text = DduiText(row.Find("text"));
            e.visible = Flag(row.Find("visible"), true);
            e.description = DduiText(row.Find("description"));
            e.wirePath = FieldPath(root, base, "onClick");
            const auto* click = DduiState::At(root, e.wirePath);
            e.countsClicks = click && click->IsNumber();
            e.number = e.countsClicks ? click->NumberOr() : 0;
            e.disabled = Flag(row.Find("disabled")) || !click || !(click->IsBool() || click->IsNumber());
            out.elements.push_back(std::move(e));
        };
        const auto count = [](const json::Value& holder) {
            const auto* layout = holder.Find("layout");
            const size_t listed = !layout             ? 0
                                  : layout->IsArray() ? layout->ArrayOrEmpty().size()
                                                      : layout->ObjectOrEmpty().size();
            const auto* length = holder.Find("length");
            if (!length && layout)
                length = layout->Find("length");
            return static_cast<int>(std::clamp(Number(length, static_cast<double>(listed)), 0.0, 2048.0));
        };
        if (screen.screenId == "minecraft:message_box") {
            FormElement body;
            body.text = DduiText(root.Find("body"));
            out.elements.push_back(std::move(body));
            for (const char* key : {"button1", "button2", "button3"})
                if (const auto* row = root.Find(key); row && row->IsObject())
                    addButton(*row, key);
        } else {
            for (int i = 0, rows = count(root); i < rows; ++i) {
                const std::string base = "layout[" + std::to_string(i) + "]";
                const auto* row = DduiState::At(root, base);
                if (!row || !row->IsObject())
                    continue;
                FormElement e;
                e.text = DduiText(row->Find("label"));
                if (e.text.empty())
                    e.text = DduiText(row->Find("text"));
                e.visible = Flag(row->Find("visible"), true);
                e.disabled = Flag(row->Find("disabled"));
                e.description = DduiText(row->Find("description"));
                const char* field = nullptr;
                if (Flag(row->Find("toggle_visible"))) {
                    e.kind = FormElement::Kind::Toggle;
                    field = "toggled";
                    e.flag = Flag(row->Find(field));
                } else if (Flag(row->Find("slider_visible"))) {
                    e.kind = FormElement::Kind::Slider;
                    field = "value";
                    e.min = Number(row->Find("minValue"), 0);
                    e.max = std::max(e.min, Number(row->Find("maxValue"), 1));
                    e.step = Number(row->Find("step"), 1);
                    if (e.step <= 0)
                        e.step = 1;
                    e.number = std::clamp(Number(row->Find(field), e.min), e.min, e.max);
                } else if (Flag(row->Find("textfield_visible"))) {
                    e.kind = FormElement::Kind::Input;
                    field = "value";
                    if (!row->Find(field) || !row->Find(field)->IsString())
                        field = "text";
                    e.value = Str(row->Find(field));
                    e.placeholder = DduiText(row->Find("placeholder"));
                } else if (Flag(row->Find("dropdown_visible"))) {
                    e.kind = FormElement::Kind::Dropdown;
                    field = "value";
                    if (const auto* items = row->Find("items")) {
                        for (const auto& option : ReadDduiOptions(*items)) {
                            e.options.push_back(DduiText(&option.label));
                            e.optionValues.push_back(option.value);
                        }
                    }
                    if (e.options.empty()) {
                        e.options.push_back("");
                        e.optionValues.push_back(0);
                        e.disabled = true;
                    }
                    e.number = Number(row->Find(field), e.optionValues.front());
                    e.index = DduiOptionIndex(e.optionValues, e.number);
                    if (e.index < 0) {
                        e.index = 0;
                        e.disabled = true;
                    }
                } else if (Flag(row->Find("header_visible")))
                    e.kind = FormElement::Kind::Header;
                else if (Flag(row->Find("divider_visible")))
                    e.kind = FormElement::Kind::Divider;
                else if (Flag(row->Find("spacer_visible")))
                    e.kind = FormElement::Kind::Spacer;
                else if (Flag(row->Find("button_visible")) ||
                         (Flag(row->Find("row_visible")) && row->Find("onClick"))) {
                    addButton(*row, base);
                    continue;
                } else if (Flag(row->Find("row_visible"))) {
                    // Several buttons that the game puts side by side.
                    for (int k = 0, cells = count(*row); e.visible && k < cells; ++k) {
                        const std::string cell = base + ".layout[" + std::to_string(k) + "]";
                        if (const auto* button = DduiState::At(root, cell); button && button->IsObject())
                            addButton(*button, cell);
                    }
                    continue;
                } else if (Flag(row->Find("image_visible")) && Flag(row->Find("image_clickable"))) {
                    e.kind = FormElement::Kind::Button;
                    e.text = DduiText(row->Find("image_tooltip"));
                    e.wirePath = FieldPath(root, base, "image_onClick");
                    const auto* click = DduiState::At(root, e.wirePath);
                    e.countsClicks = click && click->IsNumber();
                    e.number = e.countsClicks ? click->NumberOr() : 0;
                    e.disabled = e.disabled || !click;
                } else if (Flag(row->Find("label_visible")))
                    e.kind = FormElement::Kind::Label;
                else {
                    e.visible = false;
                }
                if (field) {
                    e.wirePath = FieldPath(root, base, field);
                    const auto* value = DduiState::At(root, e.wirePath);
                    const bool compatible =
                        value && (e.kind == FormElement::Kind::Toggle  ? value->IsBool()
                                  : e.kind == FormElement::Kind::Input ? value->IsString()
                                                                       : value->IsNumber());
                    e.disabled = e.disabled || e.wirePath.empty() || !compatible;
                }
                out.elements.push_back(std::move(e));
            }
            if (const auto* close = root.Find("closeButton");
                close && close->IsObject() && Flag(close->Find("visible")))
                addButton(*close, "closeButton");
        }
        // Preserve edit focus only if the same writable control still exists.
        auto remap = [&](int old) {
            if (old < 0 || static_cast<size_t>(old) >= model.elements.size())
                return -1;
            const auto& key = model.elements[old].wirePath;
            if (key.empty())
                return -1;
            for (size_t i = 0; i < out.elements.size(); ++i)
                if (out.elements[i].wirePath == key && out.elements[i].visible && !out.elements[i].disabled)
                    return static_cast<int>(i);
            return -1;
        };
        out.focus = remap(model.focus);
        out.openDropdown = remap(model.openDropdown);
        out.packDropdown = model.packDropdown;
        model = std::move(out);
        return true;
    }
    json::Value DduiClickValue(const FormElement& button) {
        return button.countsClicks ? json::Value(button.number + 1) : json::Value(true);
    }
    json::Value DduiControlValue(const FormElement& e) {
        switch (e.kind) {
        case FormElement::Kind::Input:
            return json::Value(e.value);
        case FormElement::Kind::Toggle:
            return json::Value(e.flag);
        case FormElement::Kind::Slider:
            return json::Value(e.number);
        case FormElement::Kind::Dropdown:
            return json::Value(e.index >= 0 && static_cast<size_t>(e.index) < e.optionValues.size() &&
                                       !e.disabled
                                   ? e.optionValues[e.index]
                                   : e.number);
        default:
            return {};
        }
    }

    Scrollbar FallbackFormScrollbar(int guiW, float contentHeight, float viewHeight, float scroll) {
        const float panelW = static_cast<float>(std::min(guiW - 16, 260));
        return MakeScrollbar((guiW + panelW) / 2.0f - 8.0f, 30.0f, std::min(contentHeight, viewHeight),
                             contentHeight, scroll, contentHeight - viewHeight);
    }

    // A form of slots on the chest window's artwork, without the player's inventory.
    static SceneDoc BuildChestForm(const FormModel& form, int guiW, int guiH) {
        constexpr int panelW = 176, slotSize = 18, slotsTop = 17, rim = 7;
        const int slotsBottom = slotsTop + form.slotRows * slotSize;
        const int panelH = slotsBottom + rim;
        SceneDoc doc;
        doc.scene.theme = Theme::Form;
        SceneBuilder b(doc.scene.nodes);
        kit::Box(b, 0, 0, static_cast<float>(guiW), static_cast<float>(guiH), "bg", "bg", "1");
        kit::Begin(b, static_cast<float>((guiW - panelW) / 2), static_cast<float>((guiH - panelH) / 2),
                   panelW, static_cast<float>(panelH), {}, {}, "2");
        AddSprite(b, "ui_chest.png", 0, 0, panelW, slotsBottom, 0, 0);
        AddSprite(b, "ui_chest.png", 0, 222 - rim, panelW, rim, 0, slotsBottom);
        kit::Label(b, 8, 6, panelW - 16, "ink", ParseFormatLines(form.title, "#404040"), "4").h = 9;
        const size_t slots = std::min(form.buttons.size(), static_cast<size_t>(form.slotRows) * 9);
        for (size_t i = 0; i < slots; ++i) {
            const FormButton& cell = form.buttons[i];
            const bool filled = !cell.imageData.empty() || !cell.text.empty();
            kit::Begin(b, static_cast<float>(8 + i % 9 * slotSize),
                       static_cast<float>(slotsTop + 1 + i / 9 * slotSize), 16, 16, "slot",
                       filled ? "b:" + std::to_string(i) : std::string(), "5");
            if (cell.imageType == "item")
                kit::Item(b, 0, 0, 16, 16, cell.imageData, "6");
            else if (const std::string src = ImageSource(cell); !src.empty())
                kit::Image(b, 0, 0, 16, 16, src, "6");
            if (!cell.text.empty())
                kit::Label(b, 0, 9, 17, "t r", ParseFormatLines(cell.text, ""), "7").h = 9;
            b.End();
        }
        b.End();
        return doc;
    }

    SceneDoc BuildFormScene(const FormModel& form, int guiW, int guiH, float scroll, float& contentHeight,
                            float& viewHeight) {
        if (form.slotRows) {
            contentHeight = viewHeight = 0.0f;
            return BuildChestForm(form, guiW, guiH);
        }
        const float panelW = static_cast<float>(std::min(guiW - 16, 260));
        const float inner = panelW - 20;
        const int perLine = std::max(8, static_cast<int>(inner / 5.2f));
        const float panelX = (guiW - panelW) / 2.0f;
        const float viewTop = 30.0f;
        viewHeight = static_cast<float>(std::max(60, guiH - 60));
        std::vector<SceneNode> body;
        SceneBuilder b(body);
        float y = 0.0f;
        const auto text = [&](const std::string& t, bool center) {
            std::string shown = t;
            NormalizeFormText(shown);
            const int lines = LineCount(shown, perLine);
            const float h = static_cast<float>(lines * 9);
            SceneNode& node = kit::Label(b, 10, y, inner, center ? "t c" : "t", ParseFormatLines(shown, ""));
            node.h = h;
            y += h + 4.0f;
        };
        if (!form.content.empty() && form.type != FormModel::Type::Custom)
            text(form.content, false);
        if (form.type == FormModel::Type::Simple) {
            for (size_t i = 0; i < form.buttons.size(); i++) {
                const FormButton& row = form.buttons[i];
                if (!SelectableFormRow(row)) {
                    if (row.kind == "divider") {
                        kit::Rect(b, 10, y + 2, inner, 1, "#707070");
                        y += 6.0f;
                    } else if (!row.text.empty()) {
                        text(row.text, row.kind == "header");
                    }
                    continue;
                }
                const std::string src = ImageSource(row);
                float h = src.empty() ? 20.0f : 32.0f;
                h = ButtonHeight(form.buttons[i].text, inner, h);
                Button(b, "b:" + std::to_string(i), form.buttons[i].text, 10, y, inner, h, [&] {
                    if (!src.empty())
                        kit::Image(b, 4, 4, 24, 24, src, "8");
                });
                y += h + 4.0f;
            }
        } else if (form.type == FormModel::Type::Modal) {
            const float half = (inner - 4) / 2;
            Button(b, "m:1", form.button1, 10, y, half, 20);
            Button(b, "m:2", form.button2, 10 + half + 4, y, half, 20);
            y += 24.0f;
        } else {
            for (size_t i = 0; i < form.elements.size(); i++) {
                const FormElement& e = form.elements[i];
                if (!e.visible)
                    continue;
                const std::string n = std::to_string(i);
                const auto action = [&](const std::string& id) {
                    return e.disabled ? std::string{} : id;
                };
                switch (e.kind) {
                case FormElement::Kind::Button:
                    Button(b, action("a:" + n),
                           (e.disabled ? "\xC2\xA7"
                                         "8"
                                       : "") +
                               e.text,
                           10, y, inner, 20);
                    y += 24;
                    break;
                case FormElement::Kind::Spacer:
                    y += 8;
                    break;
                case FormElement::Kind::Label:
                    text(e.text, false);
                    break;
                case FormElement::Kind::Header:
                    text(e.text, true);
                    break;
                case FormElement::Kind::Divider:
                    kit::Rect(b, 10, y + 2, inner, 1, "#707070");
                    y += 6.0f;
                    break;
                case FormElement::Kind::Input: {
                    if (!e.text.empty())
                        text(e.text, false);
                    const bool focus = form.focus == static_cast<int>(i);
                    const std::string shown = e.value.empty() && !focus ? "\xC2\xA7"
                                                                          "8" +
                                                                              e.placeholder
                                              : focus                   ? TextFieldPlain(e.value, true)
                                                                        : e.value;
                    kit::Begin(b, 10, y, inner, 20, focus ? "field focus" : "field", action("i:" + n), "5");
                    kit::Box(b, 1, 1, inner - 2, 18, "in");
                    SceneNode& txt = kit::Label(b, 4, 5, inner - 8, "txt", ParseFormatLines(shown, ""));
                    txt.h = 9;
                    b.End();
                    y += 24.0f;
                    break;
                }
                case FormElement::Kind::Toggle:
                    Button(b, action("t:" + n),
                           e.text + ": " +
                               (e.flag ? "\xC2\xA7"
                                         "aON"
                                       : "\xC2\xA7"
                                         "cOFF"),
                           10, y, inner, 20);
                    y += 24.0f;
                    break;
                case FormElement::Kind::MultiSelect:
                case FormElement::Kind::Dropdown: {
                    const bool multi = e.kind == FormElement::Kind::MultiSelect;
                    const auto label =
                        multi ? e.text : e.text + ": " + e.options[static_cast<size_t>(e.index)];
                    Button(b, action("d:" + n), label, 10, y, inner, 20);
                    y += 24.0f;
                    if (!e.disabled && form.openDropdown == static_cast<int>(i)) {
                        for (size_t j = 0; j < e.options.size(); ++j) {
                            const auto prefix = multi ? (e.selected[j] ? "[x] " : "[ ] ") : "";
                            Button(b, "r:" + std::to_string(j), prefix + e.options[j], 14, y, inner - 8, 20);
                            y += 24.0f;
                        }
                    }
                    break;
                }
                case FormElement::Kind::Slider:
                case FormElement::Kind::StepSlider: {
                    const bool plain = e.kind == FormElement::Kind::Slider;
                    double frac = 0.0;
                    if (plain)
                        frac = e.max > e.min ? (e.number - e.min) / (e.max - e.min) : 0.0;
                    else
                        frac = e.options.size() > 1
                                   ? static_cast<double>(e.index) / static_cast<double>(e.options.size() - 1)
                                   : 0.0;
                    frac = std::clamp(frac, 0.0, 1.0);
                    e.trackX = panelX + 10.0f + 4.0f;
                    e.trackW = inner - 8.0f;
                    const float knobX = 10.0f + 1.0f + static_cast<float>(frac) * (inner - 10.0f);
                    Button(b, action("k:" + n),
                           e.text + ": " +
                               (plain ? FormSliderText(e.number) : e.options[static_cast<size_t>(e.index)]),
                           10, y, inner, 20, [&] {
                               kit::Begin(b, knobX - 10.0f, 0, 8, 20, "knob", {}, "7");
                               kit::Rect(b, 0, 0, 8, 20, "#000000");
                               kit::Rect(b, 1, 1, 6, 18, "#c6c6c6");
                               kit::Rect(b, 1, 1, 5, 17, "#ffffff");
                               kit::Rect(b, 2, 2, 4, 16, "#8b8b8b");
                               b.End();
                           });
                    y += 24.0f;
                    break;
                }
                }
                if (form.ddui && !e.description.empty())
                    text(e.description, false);
            }
            if (!form.ddui) {
                Button(b, "submit", form.submit.empty() ? "Submit" : form.submit, 10, y, inner, 20);
                y += 24.0f;
            }
        }
        contentHeight = y + 6.0f;
        const float maxScroll = std::max(0.0f, contentHeight - viewHeight);
        const float s = std::clamp(scroll, 0.0f, maxScroll);
        const float visible = std::min(contentHeight, viewHeight);

        SceneDoc doc;
        doc.scene.theme = Theme::Form;
        SceneBuilder top(doc.scene.nodes);
        kit::Box(top, 0, 0, static_cast<float>(guiW), static_cast<float>(guiH), "bg", "bg", "1");
        kit::Box(top, panelX, viewTop - 18, panelW, visible + 24, "panel", "panel", "2");
        SceneNode& title =
            kit::Label(top, panelX, viewTop - 13, panelW, "t c", ParseFormatLines(form.title, ""), "4");
        title.h = 9;
        if (form.showClose)
            Button(top, kFormCloseId, "x", panelX + panelW - 14, viewTop - 16, 12, 12);
        SceneNode& clip = kit::Begin(top, panelX, viewTop, panelW, visible, "clip", "clip", "3");
        SceneNode& content = kit::Box(top, 0, -s, panelW, contentHeight);
        content.children = std::move(body);
        top.End();
        (void)clip;
        const auto bar = FallbackFormScrollbar(guiW, contentHeight, viewHeight, s);
        if (bar.maxScroll > 0) {
            kit::Rect(top, bar.x, bar.top, bar.w, bar.h, "#191919", "20");
            kit::Rect(top, bar.x, bar.thumbY, bar.w, bar.thumbH, "#b0b0b0", "21");
        }
        return doc;
    }

    std::string FormCustomResponse(const FormModel& form) {
        std::string out = "[";
        for (size_t i = 0; i < form.elements.size(); i++) {
            const FormElement& e = form.elements[i];
            if (i)
                out += ",";
            switch (e.kind) {
            case FormElement::Kind::Input:
                out += JsonString(e.value);
                break;
            case FormElement::Kind::Toggle:
                out += e.flag ? "true" : "false";
                break;
            case FormElement::Kind::MultiSelect:
                out += '[';
                for (size_t option = 0; option < e.selected.size(); ++option) {
                    if (!e.selected[option])
                        continue;
                    if (out.back() != '[')
                        out += ',';
                    out += std::to_string(option);
                }
                out += ']';
                break;
            case FormElement::Kind::Spacer:
                out += e.value.empty() ? "null" : e.value;
                break;
            case FormElement::Kind::Slider:
                out += FormatFormNumber(e.number);
                break;
            case FormElement::Kind::StepSlider:
            case FormElement::Kind::Dropdown:
                out += std::to_string(e.index);
                break;
            default:
                out += "null";
                break;
            }
        }
        out += "]";
        return out;
    }

    bool FormDismissDropdown(FormModel& form, const std::string& hoverId) {
        if (form.openDropdown < 0 || form.packDropdown || hoverId.starts_with("r:") || hoverId.starts_with("d:"))
            return false;
        form.openDropdown = -1;
        return hoverId != "submit";
    }

    bool FormClick(FormModel& form, const std::string& id, std::string& response) {
        if (id.size() < 2)
            return false;
        if (id.starts_with("fb:") || id.starts_with("b:")) {
            const bool authored = id.starts_with("fb:");
            const auto index = ParseFormIndex(std::string_view(id).substr(authored ? 3 : 2));
            if (!index)
                return false;
            if (authored && form.type == FormModel::Type::Modal && *index <= 1) {
                response = *index == 0 ? "true" : "false";
                return true;
            }
            if (form.type != FormModel::Type::Simple)
                return false;
            const auto button = FormButtonResponse(form.buttons, *index);
            if (!button)
                return false;
            response = std::to_string(*button);
            return true;
        }
        const char kind = id[0];
        if (id == "submit" && form.type == FormModel::Type::Custom) {
            response = FormCustomResponse(form);
            return true;
        }
        if (id[1] != ':')
            return false;
        const std::string rest = id.substr(2);
        const size_t colon = rest.find(':');
        const auto parsedIndex = ParseFormIndex(std::string_view(rest).substr(0, colon));
        if (!parsedIndex)
            return false;
        const int index = *parsedIndex;
        if (kind == 'm') {
            if (form.type != FormModel::Type::Modal || (index != 1 && index != 2))
                return false;
            response = index == 1 ? "true" : "false";
            return true;
        }
        if (kind == 'r') {
            const int owner = form.openDropdown, option = index;
            if (owner >= 0 && static_cast<size_t>(owner) < form.elements.size() &&
                !form.elements[static_cast<size_t>(owner)].disabled && option >= 0 &&
                option < static_cast<int>(form.elements[static_cast<size_t>(owner)].options.size())) {
                auto& field = form.elements[static_cast<size_t>(owner)];
                if (field.kind == FormElement::Kind::MultiSelect) {
                    field.selected[option] ^= 1;
                    return false;
                }
                field.index = option;
            }
            if (!form.packDropdown)
                form.openDropdown = -1;
            return false;
        }
        if (index < 0 || static_cast<size_t>(index) >= form.elements.size())
            return false;
        FormElement& e = form.elements[static_cast<size_t>(index)];
        if (e.disabled || !e.visible)
            return false;
        if (kind == 'i') {
            form.focus = index;
        } else if (kind == 't') {
            e.flag = !e.flag;
        } else if (kind == 'd') {
            form.openDropdown = form.openDropdown == index ? -1 : index;
            form.packDropdown = false;
        } else if (kind == 's') {
            const bool plus = colon != std::string::npos && rest[colon + 1] == '+';
            if (e.kind == FormElement::Kind::Slider)
                e.number = std::clamp(e.number + (plus ? e.step : -e.step), e.min, e.max);
            else
                e.index = std::clamp(e.index + (plus ? 1 : -1), 0, static_cast<int>(e.options.size()) - 1);
        }
        return false;
    }

    std::optional<int> PackedNumber(std::string_view text) {
        int packed = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), packed);
        if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
            return {};
        return packed;
    }

    void NameFormItems(FormModel& form, const std::function<std::string(int id)>& nameOf) {
        for (const FormButton& button : form.buttons) {
            const auto packed = PackedNumber(button.imageData);
            if (!packed)
                continue;
            const int id = PackedItem::FromBinding(*packed, {}).id;
            if (!form.itemNames.contains(id))
                form.itemNames.emplace(id, nameOf(id));
        }
    }

    bool FormEdit(FormModel& form, const InputManager::Typed& t) {
        if (form.focus < 0 || static_cast<size_t>(form.focus) >= form.elements.size())
            return false;
        FormElement& e = form.elements[static_cast<size_t>(form.focus)];
        if (e.disabled || !e.visible || e.kind != FormElement::Kind::Input)
            return false;
        TextLimits limits;
        limits.maxBytes = 500;
        return TextEdit::Focused().Apply(t, e.value, limits);
    }

    std::vector<std::string> PicturesOf(const SceneDoc& doc) {
        std::vector<std::string> pictures;
        std::unordered_set<std::string_view> known;
        const auto walk = [&](const auto& self, const std::vector<SceneNode>& nodes) -> void {
            for (const SceneNode& node : nodes) {
                if (node.src.starts_with("textures/") && known.insert(node.src).second)
                    pictures.push_back(node.src);
                self(self, node.children);
            }
        };
        walk(walk, doc.scene.nodes);
        for (const auto& [name, nodes] : doc.scene.lists)
            walk(walk, nodes);
        return pictures;
    }

}
