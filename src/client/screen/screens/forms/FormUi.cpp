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
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/TextEdit.hpp"
#include "client/ui/AssetServices.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <cctype>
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
#include "network/Http.hpp"
#include "util/Log.hpp"
#include "util/TaskGroup.hpp"

namespace perlin::ui {
    namespace {
        std::mutex gImageMutex;
        std::map<std::string, std::string> gImages;
        std::set<std::string> gImagePending;
        std::atomic<uint32_t> gImageVersion{0};
        uint64_t gImageEpoch = 0;
    }
    namespace {
        enum class ImageState { Pending, Ready, Failed };
        ImageState EnsureFormImage(const std::string& url, std::string* out = nullptr) {
            uint64_t epoch;
            {
                std::lock_guard lock(gImageMutex);
                if (const auto it = gImages.find(url); it != gImages.end()) {
                    if (it->second.empty())
                        return ImageState::Failed;
                    if (out)
                        *out = it->second;
                    return ImageState::Ready;
                }
                if (!url.starts_with("http://") && !url.starts_with("https://"))
                    return ImageState::Failed;
                if (!gImagePending.insert(url).second)
                    return ImageState::Pending;
                epoch = gImageEpoch;
            }
            ProcessTasks().Run([url, epoch]() {
                std::string body;
                try {
                    const http::Response response = http::GetUrl(url, {}, 20);
                    if (response.status >= 200 && response.status < 300 && response.body.size() < (8u << 20))
                        body = response.body;
                } catch (const std::exception& e) {
                    Log("form", "image fetch failed for {}: {}", url, e.what());
                }
                std::lock_guard lock(gImageMutex);
                if (epoch != gImageEpoch)
                    return;
                gImagePending.erase(url);
                gImages[url] = std::move(body);
                gImageVersion++;
            });
            return ImageState::Pending;
        }
    }
    bool FormImageBytes(const std::string& url, std::string& out) {
        return EnsureFormImage(url, &out) == ImageState::Ready;
    }

    uint32_t FormImageVersion() {
        return gImageVersion.load();
    }

    namespace {
        std::string ElementRowText(const FormElement& e, bool focused) {
            switch (e.kind) {
            case FormElement::Kind::Toggle:
                return e.text + ": " +
                       (e.flag ? "\xC2\xA7"
                                 "aON"
                               : "\xC2\xA7"
                                 "cOFF");
            case FormElement::Kind::Dropdown:
                return e.text + ": " + e.options[static_cast<size_t>(e.index)];
            case FormElement::Kind::Slider:
                return e.text + ": " + FormatFormNumber(e.number);
            case FormElement::Kind::StepSlider:
                return e.text + ": " + e.options[static_cast<size_t>(e.index)];
            case FormElement::Kind::Input: {
                const std::string shown = e.value.empty() && !focused ? "\xC2\xA7"
                                                                        "8" +
                                                                            e.placeholder
                                          : focused                   ? TextFieldPlain(e.value, true)
                                                                      : e.value;
                return e.text.empty() ? shown : e.text + ": " + shown;
            }
            default:
                return e.text;
            }
        }

        const char* ElementFactoryId(FormElement::Kind kind) {
            switch (kind) {
            case FormElement::Kind::Label:
                return "label";
            case FormElement::Kind::Header:
                return "header";
            case FormElement::Kind::Divider:
                return "divider";
            case FormElement::Kind::Input:
                return "input";
            case FormElement::Kind::Toggle:
                return "toggle";
            case FormElement::Kind::Slider:
                return "slider";
            case FormElement::Kind::StepSlider:
                return "step_slider";
            case FormElement::Kind::Dropdown:
                return "dropdown";
            }
            return "label";
        }

        class FormData final : public UiData {
        public:
            explicit FormData(const FormModel& f)
                : form(f), items(f.type == FormModel::Type::Modal ? modalItems : f.buttons) {
                if (form.type == FormModel::Type::Modal) {
                    FormButton a, b;
                    a.text = form.button1;
                    b.text = form.button2;
                    modalItems.push_back(std::move(a));
                    modalItems.push_back(std::move(b));
                }
            }

            bool Global(const std::string& name, json::Value& out) const override {
                if (name == "#form_button_length") {
                    out = json::Value(static_cast<double>(items.size()));
                    return true;
                }
                if (name == "#title_text") {
                    out = json::Value(form.title);
                    return true;
                }
                if (name == "#form_text") {
                    out = json::Value(form.content);
                    return true;
                }
                if (name == "#custom_form_length") {
                    out = json::Value(static_cast<double>(form.elements.size()));
                    return true;
                }
                if (name == "#submit_text") {
                    out = json::Value(form.submit.empty() ? std::string("Submit") : form.submit);
                    return true;
                }
                if (name == "#submit_button_visible") {
                    out = json::Value(true);
                    return true;
                }
                if (name == "#is_using_gamepad") {
                    out = json::Value(false);
                    return true;
                }
                if (name == "#close_button_visible") {
                    out = json::Value(true);
                    return true;
                }
                if (name == "#form_button_contents") {
                    out = json::Value(static_cast<double>(items.size()));
                    return true;
                }
                if (form.type == FormModel::Type::Modal) {
                    if (name == "#modal_title_text") {
                        out = json::Value(form.title);
                        return true;
                    }
                    if (name == "#modal_label_text") {
                        out = json::Value(form.content);
                        return true;
                    }
                    if (name == "#modal_left_button_text") {
                        out = json::Value(form.button1);
                        return true;
                    }
                    if (name == "#modal_rightcancel_button_text") {
                        out = json::Value(form.button2);
                        return true;
                    }
                    if (name == "#modal_middle_button_text") {
                        out = json::Value(std::string());
                        return true;
                    }
                }
                return false;
            }

            int CollectionSize(const std::string& collection) const override {
                if (collection == "form_buttons")
                    return static_cast<int>(items.size());
                if (collection == "custom_form")
                    return static_cast<int>(form.elements.size());
                if (collection == "custom_dropdown" && form.openDropdown >= 0 &&
                    static_cast<size_t>(form.openDropdown) < form.elements.size())
                    return static_cast<int>(
                        form.elements[static_cast<size_t>(form.openDropdown)].options.size());
                return 0;
            }

            bool CollectionValue(const std::string& collection, int index, const std::string& binding,
                                 json::Value& out) const override {
                if (collection == "custom_form") {
                    if (index < 0 || static_cast<size_t>(index) >= form.elements.size())
                        return false;
                    const FormElement& e = form.elements[static_cast<size_t>(index)];
                    if (binding == "#custom_text") {
                        out = json::Value(e.text);
                    } else if (binding == "#custom_row_text") {
                        out = json::Value(ElementRowText(e, form.focus == index));
                    } else if (binding == "#custom_placeholder_text") {
                        out = json::Value(e.placeholder);
                    } else if (binding == "#custom_input_text") {
                        out = json::Value(e.value);
                    } else if (binding == "#custom_toggle_state") {
                        out = json::Value(e.flag);
                    } else if (binding == "#custom_dropdown") {
                        out = json::Value(form.openDropdown == index);
                    } else if (binding == "#custom_slider_value") {

                        const double span = e.max - e.min;
                        out = json::Value(span > 0 ? std::clamp((e.number - e.min) / span, 0.0, 1.0) : 0.0);
                    } else if (binding == "#custom_slider_step_value") {
                        out = json::Value(static_cast<double>(e.index));
                    } else if (binding == "#custom_slider_steps") {
                        out = json::Value(static_cast<double>(std::max<size_t>(e.options.size(), 1)));
                    } else if (binding == "#custom_slider_text" || binding == "#custom_slider_step_text" ||
                               binding == "#custom_slider_text_value" ||
                               binding == "#custom_slider_step_text_value") {
                        out = json::Value(ElementRowText(e, false));
                    } else if (binding == "#custom_tooltip_text") {
                        out = json::Value(std::string());
                    } else if (binding == "#custom_input_enabled" || binding == "#custom_toggle_enabled" ||
                               binding == "#custom_slider_enabled") {
                        out = json::Value(true);
                    } else if (binding == "#dropdown_option_text") {
                        out = json::Value(e.options.empty() ? std::string()
                                                            : e.options[static_cast<size_t>(e.index)]);
                    } else if (binding == "#custom_dropdown_length") {
                        out = json::Value(
                            static_cast<double>(form.openDropdown == index ? e.options.size() : 0));
                    } else {
                        return false;
                    }
                    return true;
                }

                if (collection == "custom_dropdown") {
                    const int owner = form.openDropdown, option = index;
                    if (owner < 0 || static_cast<size_t>(owner) >= form.elements.size())
                        return false;
                    const FormElement& e = form.elements[static_cast<size_t>(owner)];
                    if (option < 0 || option >= static_cast<int>(e.options.size()))
                        return false;
                    if (binding == "#custom_radio_text")
                        out = json::Value(e.options[static_cast<size_t>(option)]);
                    else if (binding == "#custom_radio_toggled")
                        out = json::Value(option == e.index);
                    else
                        return false;
                    return true;
                }
                if (collection != "form_buttons")
                    return false;
                if (index < 0 || static_cast<size_t>(index) >= items.size()) {
                    // Explicit placeholder slots are common in resource-pack grids.
                    // Their empty string is not a null value in Bedrock view expressions.
                    if (binding == "#form_button_text" || binding == "#form_button_texture" ||
                        binding == "#form_button_texture_file_system") {
                        out = json::Value(std::string());
                        return true;
                    }
                    return false;
                }
                const FormButton& b = items[static_cast<size_t>(index)];
                if (binding == "#form_button_text") {
                    out = json::Value(b.text);
                    return true;
                }
                if (binding == "#form_button_texture") {

                    if (b.imageType == "url") {
                        const auto state = EnsureFormImage(b.imageData);
                        out = json::Value(state == ImageState::Ready     ? "mcurl:" + b.imageData
                                          : state == ImageState::Pending ? std::string("loading")
                                                                         : std::string());
                    } else {
                        out = json::Value(b.imageType == "path" ? b.imageData : std::string());
                    }
                    return true;
                }
                if (binding == "#form_button_texture_file_system") {
                    out = json::Value(std::string(b.imageType == "url"    ? "Url"
                                                  : b.imageType == "path" ? "InUserPackage"
                                                                          : ""));
                    return true;
                }
                if (binding == "#form_button_contents") {
                    out = json::Value(static_cast<double>(items.size()));
                    return true;
                }
                return false;
            }

            std::vector<FactoryItem> Factory(const std::string& name) const override {
                std::vector<FactoryItem> result;
                if (name == "server_form_factory") {
                    result.push_back(
                        {form.type == FormModel::Type::Custom ? "custom_form" : "long_form", {}, {}, -1});
                } else if (name == "buttons" && form.type == FormModel::Type::Custom) {
                    for (size_t i = 0; i < form.elements.size(); i++)
                        result.push_back({ElementFactoryId(form.elements[i].kind),
                                          {},
                                          "custom_form",
                                          static_cast<int>(i)});
                } else if (form.type != FormModel::Type::Custom && !name.empty()) {
                    for (size_t i = 0; i < items.size(); i++) {
                        const std::string& k = items[i].kind;
                        const std::string id = k == "label" || k == "header" || k == "divider" ? k : "button";
                        result.push_back({id, {}, "form_buttons", static_cast<int>(i)});
                    }
                }
                return result;
            }

        private:
            const FormModel& form;
            std::vector<FormButton> modalItems;
            const std::vector<FormButton>& items;
        };
    }

    FormUi::FormUi() {
        BindAssetServices(services);
        services.anim = &anim;
        services.factoryTemplate = [this](DeferredFactory& factory) {
            BuildReport report;
            auto node = CompileFactory(library, factory, report);
            for (const auto& missing : report.missingControls)
                Log("form", "missing control {}", missing);
            return node;
        };
        services.animDef = [this](const std::string& ref, const std::string& ns) -> json::Value {
            std::string full = ref;
            if (!full.empty() && full[0] == '@')
                full.erase(0, 1);
            if (!full.contains('.'))
                full = ns + "." + full;
            if (auto cached = animCache.find(full); cached != animCache.end())
                return cached->second;
            BuildReport report;
            json::Value props = json::Value::MakeObject();
            if (auto node = BuildTree(library, full, EngineRootVariables(), report))
                props = node->props;
            animCache[full] = props;
            return props;
        };
    }

    FormUi::~FormUi() {
        if (worker.joinable())
            worker.join();
    }

    void FormUi::Reset() {
        if (worker.joinable())
            worker.join();
        state = 0;
        ++revision;
        key.clear();
        tree.reset();
        modalTree.reset();
        library = UiLibrary{};
        anim = AnimHost{};
        buttonValidation = {};
        textValidation = {};
        animCache.clear();
        problem.clear();
        animStart = std::chrono::steady_clock::now();
        std::lock_guard lock(gImageMutex);
        ++gImageEpoch;
        gImages.clear();
        gImagePending.clear();
        gImageVersion++;
    }

    void FormUi::Warm(const std::vector<std::string>& packDirs) {
        if (ServerPacks::Instance().Mounting())
            return;
        const std::string wanted = WarmKey(packDirs);
        if (state.load() == 1)
            return;
        if (state.load() != 0 && wanted == key)
            return;
        if (worker.joinable())
            worker.join();
        key = wanted;
        ++revision;
        state = 1;
        buttonValidation = {};
        textValidation = {};
        animCache.clear();
        std::vector<std::string> roots;
        for (size_t i = packDirs.size(); i-- > 0;)
            roots.push_back(packDirs[i] + "/ui");
        const std::string data = paths::DataDir();
        if (const std::string packUi = ExtractPackUi(data, "pack_ui_form"); !packUi.empty())
            roots.push_back(packUi + "/ui");
        roots.push_back(data + "/ui");
        roots.push_back(data + "/ui_defaults");
        roots.push_back(UiAssets::Instance().VanillaRoot() + "/ui");
        {

            std::error_code ec;
            std::filesystem::remove(data + "/ui_defaults/perlin_form.json", ec);
        }
        worker = std::thread([this, roots]() {
            library.SetRoots(roots);
            tree.reset();
            modalTree.reset();
            problem.clear();
            if (!library.Scan()) {
                problem = "no ui folder";
                state = 3;
                return;
            }
            BuildReport report;
            tree = BuildTree(library, "server_form.third_party_server_screen", EngineRootVariables(), report,
                             true);
            if (!tree) {
                problem = "server_form.third_party_server_screen could not be built";
                state = 3;
                return;
            }

            Vars modalVars = EngineRootVariables();
            for (const char* flag :
                 {"$no_buttons_visible", "$single_button_visible", "$single_button_checkbox_visible",
                  "$two_buttons_checkbox_visible", "$destructive_two_buttons_visible",
                  "$three_buttons_visible", "$destructive_three_buttons_visible", "$show_close_button"})
                modalVars[flag] = json::Value(false);
            modalVars["$two_buttons_visible"] = json::Value(true);
            modalVars["$button_text_binding_type"] = json::Value("global");
            BuildReport modalReport;
            modalTree = BuildTree(library, "popup_dialog.modal_dialog_popup", modalVars, modalReport, true);
            for (const std::string& missing : report.missingControls)
                Log("form", "missing control {}", missing);
            for (const std::string& missing : modalReport.missingControls)
                Log("form", "modal missing control {}", missing);
            if (!modalTree)
                Log("form", "modal tree is null");
            state = 2;
        });
    }

    bool FormUi::WaitReady(int timeoutMs) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (state.load() == 1 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return Ready();
    }

    bool FormUi::Build(const FormModel& form, int guiW, int guiH, float scroll, SceneDoc& doc,
                       float& contentHeight, float& viewHeight) {
        if (state.load() != 2 || !tree)
            return false;
        problem.clear();
        FormData data(form);
        const auto started = std::chrono::steady_clock::now();
        anim.now = std::chrono::duration<double>(started - animStart).count();
        const bool wantModal = form.type == FormModel::Type::Modal;
        if (wantModal && !modalTree) {
            problem = "modal tree unavailable";
            return false; // Built-in modal preserves both response buttons.
        }
        const Node& screen = wantModal ? *modalTree : *tree;
        services.scrollOffset = scroll;
        const std::unique_ptr<LNode> root =
            EvaluateTree(screen, data, services, static_cast<float>(guiW), static_cast<float>(guiH));
        if (!root) {
            Log("form", "evaluate failed for '{}'", form.title);
            return false;
        }
        emitter.SetEditText(
            [&form](const LNode& n, std::string& text, std::string& placeholder, bool& focused) {
                if (n.index < 0 || static_cast<size_t>(n.index) >= form.elements.size())
                    return false;
                text = form.elements[static_cast<size_t>(n.index)].value;
                placeholder = form.elements[static_cast<size_t>(n.index)].placeholder;
                focused = form.focus == n.index;
                return true;
            });
        emitter.SetScroll(scroll);
        doc = emitter.Emit(*root, static_cast<float>(guiW), static_cast<float>(guiH), EmitLayout::Screen);
        contentHeight = emitter.ContentHeight();
        viewHeight = emitter.ViewportHeight();
        for (size_t i = 0; i < form.elements.size(); i++)
            if (const auto track = emitter.SliderTracks().find("k:" + std::to_string(i));
                track != emitter.SliderTracks().end()) {
                form.elements[i].trackX = track->second.first;
                form.elements[i].trackW = track->second.second;
            }

        if (!ServerStyled() && !textValidation.validated && !anim.events.contains("screen.exit_pop")) {
            std::vector<std::string> samples;
            if (form.type == FormModel::Type::Modal) {
                samples.push_back(form.button1);
                samples.push_back(form.button2);
                samples.push_back(form.content);
            } else if (form.type == FormModel::Type::Custom) {
                for (const FormElement& e : form.elements)
                    samples.push_back(e.text);
            } else {
                for (const FormButton& b : form.buttons)
                    samples.push_back(b.text);
                samples.push_back(form.content);
            }
            std::string word;
            for (const std::string& raw : samples) {
                const std::string plain = StripFormatCodes(raw);
                std::string current;
                for (const char c : plain) {
                    if (std::isalnum(static_cast<unsigned char>(c))) {
                        current += c;
                    } else {
                        if (current.size() >= 3 && word.empty())
                            word = current;
                        current.clear();
                    }
                }
                if (current.size() >= 3 && word.empty())
                    word = current;
                if (!word.empty())
                    break;
            }
            if (!textValidation.Accept(CheckFormText(*root, doc, anim, word))) {
                problem = "the ui files drew none of the form's text";
                return false;
            }
        }
        // Labels, headers and dividers are not expected to produce a button action.
        const size_t buttons = form.type == FormModel::Type::Modal ? 2
                               : form.type == FormModel::Type::Custom
                                   ? 0
                                   : std::ranges::count_if(form.buttons, [](const FormButton& b) {
                                         return b.kind.empty() || b.kind == "button";
                                     });

        if (buttons > 0 && !buttonValidation.validated && !anim.events.contains("screen.exit_pop")) {
            auto buttonState = CheckFormButtons(*root, doc, anim);
            // Some pack-authored simple forms present the button rows as read-only cards.
            if (buttonState == FormContentState::Missing && ServerStyled() &&
                form.type == FormModel::Type::Simple && FormRowsAreInformational(doc, form.buttons))
                buttonState = FormContentState::Present;
            if (buttonValidation.Accept(buttonState))
                return true;
            problem = "form buttons were not produced by the ui files";
            Log("form", "no buttons in the scene for '{}' (modal={} hasModalTree={})", form.title, wantModal,
                (modalTree != nullptr));
            {
                std::error_code ec;
                std::filesystem::create_directories(paths::DataDir() + "/ui_generated", ec);
                std::ofstream(paths::DataDir() + "/ui_generated/last_form_json_failed.txt",
                              std::ios::binary | std::ios::trunc)
                    << DumpScene(doc);
            }
            return false;
        }
        return true;
    }
}
