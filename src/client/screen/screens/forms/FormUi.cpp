#include "client/screen/screens/forms/FormImages.hpp"
#include "client/screen/screens/forms/FormValues.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/screen/screens/forms/FormScreen.hpp"
#include "client/ui/FormRoutes.hpp"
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
#include "client/systems/text/TextTokens.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/TextEdit.hpp"
#include "client/ui/UiAnimation.hpp"
#include "client/ui/AssetServices.hpp"
#include "client/ui/ProfileImages.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/ui/UiPatches.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <functional>
#include <iterator>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include "network/http/Http.hpp"
#include "util/Log.hpp"
#include "util/TaskGroup.hpp"

namespace perlin::ui {
    namespace {
        std::mutex gImageMutex;
        std::map<std::string, std::string> gImages;
        PreparedFormImages gPreparedImages;
        std::set<std::string> gImagePending;
        std::atomic<uint32_t> gImageVersion{0};
        uint64_t gImageEpoch = 0;
    }
    namespace {
        enum class ImageState { Pending, Ready, Failed };
        ImageState EnsureFormImage(const std::string& url) {
            uint64_t epoch;
            {
                std::lock_guard lock(gImageMutex);
                if (const auto it = gImages.find(url); it != gImages.end()) {
                    if (it->second.empty())
                        return ImageState::Failed;
                    return ImageState::Ready;
                }
                if (!url.starts_with("http://") && !url.starts_with("https://"))
                    return ImageState::Failed;
                if (!gImagePending.insert(url).second)
                    return ImageState::Pending;
                epoch = gImageEpoch;
            }
            ProcessTasks().Run([url, epoch]() {
                // Button images persist on disk: the first form of a session shows its icons at once
                // instead of waiting for every download again.
                namespace fs = std::filesystem;
                char name[32];
                std::snprintf(name, sizeof(name), "%016llx.img",
                              static_cast<unsigned long long>(std::hash<std::string>{}(url)));
                const fs::path cached = fs::path(paths::DataDir()) / "cache" / "form_images" / name;
                std::error_code ec;
                std::string body, stale;
                if (const auto written = fs::last_write_time(cached, ec); !ec) {
                    std::ifstream in(cached, std::ios::binary);
                    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    const bool fresh = fs::file_time_type::clock::now() - written < std::chrono::hours(72);
                    (fresh ? body : stale) = std::move(bytes);
                }
                if (body.empty()) {
                    try {
                        const http::Response response = http::GetUrlSystemFirst(url, {}, 8);
                        if (response.status >= 200 && response.status < 300 && !response.body.empty() &&
                            response.body.size() < (8u << 20)) {
                            body = response.body;
                            fs::create_directories(cached.parent_path(), ec);
                            const fs::path partial = fs::path(cached).concat(".part");
                            if (std::ofstream out(partial, std::ios::binary | std::ios::trunc); out)
                                out.write(body.data(), static_cast<std::streamsize>(body.size()));
                            fs::rename(partial, cached, ec);
                        }
                    } catch (const std::exception& e) {
                        Log("form", "image fetch failed for {}: {}", url, e.what());
                    }
                    if (body.empty())
                        body = std::move(stale); // an old icon beats none while offline
                }
                auto prepared = PrepareFormImage(body);
                std::lock_guard lock(gImageMutex);
                if (epoch != gImageEpoch)
                    return;
                gImagePending.erase(url);
                gPreparedImages.Store(url, std::move(prepared));
                gImages[url] = std::move(body);
                gImageVersion++;
            });
            return ImageState::Pending;
        }
    }
    bool FormImageReady(const std::string& url) {
        return EnsureFormImage(url) == ImageState::Ready;
    }

    bool LoadFormImage(const std::string& url, Texture& out) {
        if (!FormImageReady(url))
            return false;
        std::string bytes;
        {
            std::lock_guard lock(gImageMutex);
            if (gPreparedImages.Take(url, out))
                return true;
            const auto it = gImages.find(url);
            if (it == gImages.end() || it->second.empty())
                return false;
            bytes = it->second;
        }
        // Reloads and alternate sampling modes may request the same image again.
        return LoadTextureMemory(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), out);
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
                return e.text + ": " + FormSliderText(e.number);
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
            case FormElement::Kind::MultiSelect:
                return "multiselect";
            default:
                return "label";
            }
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
                    out = json::Value(static_cast<int64_t>(items.size()));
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
                return patches::Binding(name, out);
            }

            int CollectionSize(const std::string& collection) const override {
                if (collection == "form_buttons")
                    return static_cast<int>(items.size());
                if (collection == "custom_form")
                    return static_cast<int>(form.elements.size());
                if ((collection == "custom_dropdown" || collection == "custom_multiselect") &&
                    form.openDropdown >= 0 && static_cast<size_t>(form.openDropdown) < form.elements.size())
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
                    } else if (binding == "#custom_dropdown" || binding == "#custom_multiselect") {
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
                    } else if (binding == "#multiselect_option_text") {
                        std::string labels;
                        for (size_t i = 0; i < e.selected.size(); ++i) {
                            if (!e.selected[i])
                                continue;
                            if (!labels.empty())
                                labels += ", ";
                            labels += e.options[i];
                        }
                        out = json::Value(std::move(labels));
                    } else if (binding == "#custom_dropdown_length" ||
                               binding == "#custom_multiselect_length") {
                        out = json::Value(
                            static_cast<double>(form.openDropdown == index ? e.options.size() : 0));
                    } else {
                        return false;
                    }
                    return true;
                }

                if (collection == "custom_dropdown" || collection == "custom_multiselect") {
                    const int owner = form.openDropdown, option = index;
                    if (owner < 0 || static_cast<size_t>(owner) >= form.elements.size())
                        return false;
                    const FormElement& e = form.elements[static_cast<size_t>(owner)];
                    if (option < 0 || option >= static_cast<int>(e.options.size()))
                        return false;
                    if (binding == "#custom_radio_text" || binding == "#custom_multiselect_text")
                        out = json::Value(e.options[static_cast<size_t>(option)]);
                    else if (binding == "#custom_multiselect_toggled" &&
                             static_cast<size_t>(option) < e.selected.size())
                        out = json::Value(e.selected[static_cast<size_t>(option)] != 0);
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
                    const bool custom = form.type == FormModel::Type::Custom;
                    FactoryItem& item = result.emplace_back();
                    item.id = custom ? "custom_form" : "long_form";
                    item.properties.emplace("#title_text", json::Value(form.title));
                    if (!custom)
                        item.properties.emplace("#form_text", json::Value(form.content));
                    else if (!form.submit.empty())
                        item.properties.emplace("#submit_text", json::Value(form.submit));
                } else if (name == "buttons" && form.type == FormModel::Type::Custom) {
                    for (size_t i = 0; i < form.elements.size(); i++) {
                        if (!form.elements[i].visible)
                            continue;
                        result.push_back({ElementFactoryId(form.elements[i].kind),
                                          {},
                                          "custom_form",
                                          static_cast<int>(i)});
                    }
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
        services.hostWidgetAnimationState = true;
        services.cyclerPages = &cyclerPages;
        services.controlProperties = [this](std::string_view path) -> const Vars* {
            return !hoveredWidget.empty() && path == hoveredWidget ? &widgetInput : nullptr;
        };
        services.factoryTemplate = [this](DeferredFactory& factory) {
            if (factory.attempted)
                return factory.compiled;
            BuildReport report;
            auto node = CompileFactory(library, factory, report);
            for (const auto& missing : report.missingControls)
                Log("form", "missing control {}", missing);
            if (node)
                PrepareMenu(library, animCache, *node);
            return node;
        };
        factoryTemplates.Bind(
            services,
            [this]() -> UiLibrary& {
                return library;
            },
            [this](Node& node) {
                PrepareMenu(library, animCache, node);
            });
        services.animDef = [this](const std::string& ref, const std::string& ns) -> json::Value {
            if (screenFades && IsStockTransition(AnimationName(ref, ns)))
                return json::Value::MakeObject();
            return ResolveAnimation(library, animCache, ref, ns);
        };
        RegisterPlayerPreviews(emitter);
        emitter.Register("inventory_item_renderer", [this](const LNode& n, SceneWriter& w) {
            const auto* packed = n.bag.Find("#item_id_aux");
            if (!packed || !packed->IsNumber() || !shown)
                return;
            const auto* texture = n.bag.Find("#form_button_texture");
            // A slot without a picture is empty. The division in Chest-UI packs still gives it a number,
            // which would be read as the item with that id.
            if (texture && texture->IsString() && texture->StringOrEmpty().empty())
                return;
            const auto button = texture && texture->IsString()
                                    ? PackedNumber(texture->StringOrEmpty().c_str())
                                    : std::nullopt;
            const auto [id, aux, enchanted] =
                PackedItem::FromBinding(static_cast<int>(packed->NumberOr()), button);
            const auto name = shown->itemNames.find(id);
            if (name == shown->itemNames.end() || name->second.empty())
                return;
            HudItem item;
            item.name = name->second;
            item.aux = aux;
            w.Item(n.ax, n.ay, n.w, n.h, n.layer, item.Key(), n.alpha, enchanted);
        });
    }

    FormUi::~FormUi() {
        if (worker.joinable())
            worker.join();
    }

    void FormUi::Reset() {
        radioSelection.clear();
        cyclerPages.clear();
        packTabs = false;
        SetWidgetInput({}, false);
        ClearWidgets();
        if (worker.joinable())
            worker.join();
        state = 0;
        ++revision;
        key.clear();
        emitter.ClearScrollIndex();
        evalCache.Reset();
        lastBuildDigest = 0;
        tree.reset();
        modalTree.reset();
        library = UiLibrary{};
        anim = AnimHost{};
        buttonValidation = {};
        textValidation = {};
        animCache.clear();
        factoryTemplates.Clear();
        problem.clear();
        animStart = std::chrono::steady_clock::now();
        std::lock_guard lock(gImageMutex);
        ++gImageEpoch;
        gImages.clear();
        gPreparedImages.Clear();
        gImagePending.clear();
        gImageVersion++;
    }

    namespace {
        // A toggle that the pack added to a settings form, such as the button that opens its own list.
        bool PackToggle(const LNode& n, const UiData& data) {
            const auto name = n.Str("toggle_name");
            if (n.type != "toggle" || !n.src || name.starts_with("custom_"))
                return false;
            return std::ranges::none_of(n.src->bindings, [&](const json::Value& binding) {
                const auto* from = binding.Find("binding_name");
                const auto* target = binding.Find("binding_name_override");
                if (!from || (target ? target : from)->StringOrEmpty() != "#toggle_state")
                    return false;
                const std::string source(from->StringOrEmpty());
                json::Value value;
                return data.Global(source, value) ||
                       data.CollectionValue("custom_form", FormRow(n, "custom_form"), source, value);
            });
        }

        // A text box that the pack added to a settings form, such as a search field.
        bool PackTextBox(const LNode& n) {
            return n.type == "edit_box" && n.Str("text_box_name") != "custom_input" &&
                   !findNodeIf(n, [](const LNode& part) {
                       return part.src && std::ranges::any_of(part.src->bindings, [](const auto& binding) {
                                  const auto* from = binding.Find("binding_name");
                                  return from && from->StringOrEmpty() == "#custom_input_text";
                              });
                   });
        }

        constexpr const char* kOptionGroup = "custom_dropdown_radio_toggle";

        bool HasPackTabs(const LNode& root) {
            return findNodeIf(root, [](const LNode& n) {
                return n.type == "toggle" && n.Bool("radio_toggle_group", false) &&
                       !n.Str("toggle_name").starts_with("custom_");
            });
        }
    }

    // The game fills one list of options at a time, so a second list closes the first.
    void FormUi::OpenPackList(std::string_view command, FormModel& form) {
        const LNode* toggle = PackWidgets::find(*evalCache.Tree(), command);
        const int row = toggle && toggle->type == "toggle" ? toggle->CollectionIndex("custom_form") : -1;
        if (row < 0 || static_cast<size_t>(row) >= form.elements.size() ||
            form.elements[static_cast<size_t>(row)].options.empty())
            return;
        if (!packList.empty() && packList != command)
            widgets.turnOff(packList);
        form.packDropdown = widgets.isOn(command);
        form.openDropdown = form.packDropdown ? row : -1;
        packList = form.packDropdown ? command : std::string_view{};
    }

    bool FormUi::PressWidget(std::string_view command, FormModel& form) {
        if (!evalCache.Tree() || !widgets.press(*evalCache.Tree(), command))
            return false;
        OpenPackList(command, form);
        ShowWidgets();
        return true;
    }

    bool FormUi::Type(const InputManager::Typed& typed) {
        if (!widgets.editing())
            return false;
        if (TextEdit::Focused().Apply(typed, widgets.editedText(),
                                      TextLimits{.maxChars = widgets.editLimit()})) {
            widgets.applyEdit();
            ShowWidgets();
        }
        return true;
    }

    void FormUi::ShowWidgets() {
        lastBuildDigest = 0;
        if (widgets.changed() && widgets.bind(services))
            evalCache.Reset();
    }

    void FormUi::ClearWidgets() {
        widgets.clear();
        packList.clear();
        if (std::exchange(services.controlOverrides, nullptr))
            evalCache.Reset();
    }

    void FormUi::Warm(const std::vector<std::string>& packDirs, int scale) {
        if (ServerPacks::Instance().Mounting())
            return;
        const std::string wanted = WarmKey(packDirs);
        if (state.load() == 1)
            return;
        if (state.load() != 0 && wanted == key)
            return;
        if (worker.joinable())
            worker.join();
        emitter.ClearScrollIndex();
        evalCache.Reset();
        lastBuildDigest = 0;
        anim = AnimHost{};
        key = wanted;
        ++revision;
        state = 1;
        buttonValidation = {};
        textValidation = {};
        animCache.clear();
        factoryTemplates.Clear();
        std::vector<std::string> roots;
        for (size_t i = packDirs.size(); i-- > 0;)
            roots.push_back(packDirs[i] + "/ui");
        const std::string data = paths::DataDir();
        const auto vanilla = UiAssets::Instance().VanillaRoot();
        worker = std::thread([this, roots = std::move(roots), data, vanilla, scale]() mutable {
            const auto warmStart = std::chrono::steady_clock::now();
            const auto elapsed = [&] {
                return std::round(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                                            warmStart)
                                      .count() *
                                  10.0) /
                       10.0;
            };
            // Keep pack traversal, extraction and first-use font rasterization off the render thread.
            std::ranges::copy(ExtractPackUi(data, "pack_ui_form"), std::back_inserter(roots));
            roots.push_back(data + "/ui");
            roots.push_back(data + "/ui_defaults");
            roots.push_back(vanilla + "/ui");
            std::error_code ec;
            std::filesystem::remove(data + "/ui_defaults/perlin_form.json", ec);
            TenFont::PreparePage(std::clamp(scale, 1, 16));
            patches::AddRoots(roots);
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

            WarmFormFactories(library, *tree, report);
            PrepareMenu(library, animCache, *tree);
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
            if (modalTree)
                MarkHiddenPages(*modalTree);
            else
                Log("form", "modal tree is null");
            Log("form", "form ui ready in {} ms ({} files)", elapsed(), library.FileCount());
            state = 2;
        });
    }

    bool FormUi::WaitReady(int timeoutMs) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (state.load() == 1 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        return Ready();
    }

    bool FormUi::ScrollOnly(const FormModel& form, int guiW, int guiH, float scroll, SceneDoc& doc) {
        if (form.type != FormModel::Type::Simple || !buttonValidation.validated ||
            (!ServerStyled() && !textValidation.validated) || anim.animating || anim.replayNeeded ||
            !evalCache.Tree() || !emitter.ProjectScroll(scroll))
            return false;
        shown = &form;
        // The source tree stays in its original coordinates. Only paint and hit geometry move.
        frame::ProfileScope profile(frame::Profiler::FormScroll);
        emitter.SetCullScrolledText(true);
        doc = emitter.Emit(*evalCache.Tree(), float(guiW), float(guiH), EmitLayout::Screen);
        lastBuildUnchanged = false;
        lastBuildDigest = 0;
        return true;
    }

    bool FormUi::Build(const FormModel& form, int guiW, int guiH, float scroll, SceneDoc& doc,
                       float& contentHeight, float& viewHeight, bool reuseUnchanged) {
        lastBuildUnchanged = false;
        if (state.load() != 2 || !tree)
            return false;
        problem.clear();
        shown = &form;
        FormData data(form);
        const auto started = std::chrono::steady_clock::now();
        anim.now = std::chrono::duration<double>(started - animStart).count();
        const bool wantModal = form.type == FormModel::Type::Modal;
        if (wantModal && !modalTree) {
            problem = "modal tree unavailable";
            return false; // Built-in modal preserves both response buttons.
        }
        const Node& screen = wantModal ? *modalTree : *tree;
        const bool packForm = form.type == FormModel::Type::Simple;
        services.radioSelection = packForm || packTabs ? &radioSelection : nullptr;
        // The options of a list are a radio group too, but the form knows which one is chosen.
        if (const auto open = static_cast<size_t>(form.openDropdown);
            packTabs && form.openDropdown >= 0 && open < form.elements.size())
            radioSelection.insert_or_assign(kOptionGroup, form.elements[open].index);
        services.scrollOffset = scroll;
        services.contentGeneration = (i18n::Lang::Get().Version() << 32) ^ UiAssets::Instance().Generation() ^
                                     (uint64_t(McFont::Instance().Version()) + TenFont::Revision() +
                                      (uint64_t(TextTokenRevision() + patches::BindingRevision()) << 20))
                                         << 8;
        emitter.ClearScrollIndex();
        const LNode* root;
        {
            frame::ProfileScope profile(frame::Profiler::FormLayout);
            const auto evaluate = [&] {
                return EvaluateTree(screen, data, services, evalCache, static_cast<float>(guiW),
                                    static_cast<float>(guiH));
            };
            root = evaluate();
            if (!packForm && !packTabs && root && HasPackTabs(*root)) {
                packTabs = true;
                services.radioSelection = &radioSelection;
                evalCache.Reset();
                root = evaluate();
            }
            if (std::exchange(skipEntrance, false))
                if (const double rest = anim.TransitionRemaining("screen.entrance_push"); rest > 0) {
                    animStart -= std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                        std::chrono::duration<double>(rest));
                    anim.now += rest;
                    root = evaluate();
                }
        }
        if (!root) {
            Log("form", "evaluate failed for '{}'", form.title);
            return false;
        }
        if (reuseUnchanged && form.type == FormModel::Type::Simple && !anim.animating && !anim.replayNeeded &&
            !anim.events.contains("screen.exit_pop")) {
            frame::ProfileScope profile(frame::Profiler::FormLayout);
            emitter.IndexScroll(*root);
        }
        // Same layout and same edit fields (which the emitter reads from the model): the scene
        // last emitted is still exact, so skip emitting it and re-uploading its draw data.
        {
            uint64_t digest = CachedLayoutDigest(evalCache);
            const auto mix = [&](uint64_t v) {
                digest ^= v + 0x9e3779b97f4a7c15ull + (digest << 6) + (digest >> 2);
            };
            mix(static_cast<uint64_t>(guiW) << 32 | static_cast<uint32_t>(guiH));
            mix(static_cast<uint64_t>(form.focus + 1));
            mix(wantModal ? 1 : 0);
            mix(ProfileImages::Instance().Revision());
            for (const FormElement& e : form.elements) {
                mix(std::hash<std::string>{}(e.value));
                mix(std::hash<std::string>{}(e.placeholder));
            }
            lastBuildUnchanged = reuseUnchanged && digest == lastBuildDigest;
            if (lastBuildUnchanged) {
                contentHeight = emitter.ContentHeight();
                viewHeight = emitter.ViewportHeight();
                return true;
            }
            // Recorded once this build succeeds (validation can still reject it below).
            lastBuildDigest = 0;
            pendingDigest = digest;
        }
        if (packForm)
            emitter.SetWidgetNamer(&PackWidgets::command);
        else
            emitter.SetWidgetNamer([&data](const LNode& n) {
                return PackToggle(n, data) || PackTextBox(n) ? PackWidgets::command(n) : WidgetCommand(n);
            });
        emitter.SetEditText([this, &form, packForm](const LNode& n, std::string& text,
                                                    std::string& placeholder, bool& focused) {
            if (packForm || PackTextBox(n)) {
                widgets.readText(n, text, focused);
                return true;
            }
            const int index = FormRow(n, "custom_form");
            if (index < 0 || static_cast<size_t>(index) >= form.elements.size())
                return false;
            text = form.elements[static_cast<size_t>(index)].value;
            placeholder = form.elements[static_cast<size_t>(index)].placeholder;
            focused = form.focus == index;
            return true;
        });
        // Usually the first viewport already contains the required actions and text.
        // Only expand the entire form for validation if a required row is below the fold.
        const bool styled = ServerStyled();
        bool partial = emitter.HasScrollIndex();
        const auto paint = [&](bool cull) {
            frame::ProfileScope profile(frame::Profiler::FormScene);
            emitter.SetCullScrolledText(cull);
            doc = emitter.Emit(*root, static_cast<float>(guiW), static_cast<float>(guiH), EmitLayout::Screen);
        };
        paint(partial || (styled ? buttonValidation.validated : textValidation.validated));
        contentHeight = emitter.ContentHeight();
        viewHeight = emitter.ViewportHeight();
        for (size_t i = 0; i < form.elements.size(); i++)
            if (const auto track = emitter.SliderTracks().find("k:" + std::to_string(i));
                track != emitter.SliderTracks().end()) {
                form.elements[i].trackX = track->second.first;
                form.elements[i].trackW = track->second.second;
            }

        if (!styled && !textValidation.validated && !anim.events.contains("screen.exit_pop")) {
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
            auto textState = CheckFormText(*root, doc, anim, word);
            if (partial && textState != FormContentState::Present) {
                partial = false;
                paint(false);
                textState = CheckFormText(*root, doc, anim, word);
            }
            if (!textValidation.Accept(textState)) {
                problem = "the ui files drew none of the form's text";
                return false;
            }
        }
        // A pack which renders the settings without a way to send them needs the built-in layout.
        const bool custom = form.type == FormModel::Type::Custom;
        if (!buttonValidation.validated && !anim.events.contains("screen.exit_pop") &&
            (wantModal || (custom && !form.elements.empty()) ||
             std::ranges::any_of(form.buttons, SelectableFormRow))) {
            auto buttonState = CheckFormButtons(*root, doc, anim, custom);
            if (partial && buttonState != FormContentState::Present) {
                paint(false);
                buttonState = CheckFormButtons(*root, doc, anim, custom);
            }
            // Some pack-authored simple forms present the button rows as read-only cards, or replace
            // them with a page of their own.
            if (buttonState == FormContentState::Missing && styled && form.type == FormModel::Type::Simple &&
                (FormRowsAreInformational(doc, form.buttons) ||
                 FormIsPackPage(*root, doc, {form.title, form.content})))
                buttonState = FormContentState::Present;
            if (buttonValidation.Accept(buttonState)) {
                lastBuildDigest = pendingDigest;
                return true;
            }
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
        lastBuildDigest = pendingDigest;
        return true;
    }
}
