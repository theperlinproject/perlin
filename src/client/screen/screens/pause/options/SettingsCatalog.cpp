#include "client/systems/javashaders/GlslangBridge.hpp"
#include "client/screen/PauseNavigation.hpp"
#include "SettingsIcons.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/screen/screens/pause/PauseFrame.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "client/ui/SettingInfo.hpp"
#include "OptionsModel.hpp"
#include "UiMotionOptions.hpp"
#include "client/systems/resources/BundledShaderPack.hpp"
#include "util/Utf8.hpp"
#include "client/systems/javashaders/ShaderScreens.hpp"

namespace perlin::screen {
    using settings::Page;

    namespace {
        std::string CleanPackText(const std::string& raw) {
            std::string result;
            bool space = false;
            for (unsigned char c : ui::StripFormatCodes(EnsureUtf8(raw))) {
                if (c <= 32) {
                    space = !result.empty();
                    continue;
                }
                if (space)
                    result += ' ';
                result += char(c);
                space = false;
            }
            return result;
        }

        void OpenEditor(settings::State& panel, float& scroll, const std::string& name) {
            if (!panel.search.empty())
                panel.Open(Page::Shaders, scroll);
            panel.libraryScroll = scroll;
            scroll = 0;
            panel.shaderEditor = true;
            panel.editingShader = name;
            panel.shaderPath.clear();
            panel.shaderError.clear();
            panel.javaEditor.reset();
            panel.shaderOptions.clear();
            panel.shaderPresets.clear();
            const auto dir = paths::DataDir() + "/shaderpacks";
            const auto path = dir + "/" + name;
            if (IsBundledName(name) || !jshader::LooksLikeJavaPack(path)) {
                if (!ShaderPack::Inspect(dir, name, panel.shaderOptions, panel.shaderPresets,
                                         panel.shaderError) &&
                    panel.shaderError.empty())
                    panel.shaderError = "Could not read shader pack.";
                return;
            }
            std::shared_ptr<jshader::PackSource> source = jshader::OpenPack(path);
            if (!source) {
                panel.shaderError = "Could not open shader pack.";
                return;
            }
            auto values = panel.javaDrafts.contains(name) ? panel.javaDrafts.at(name)
                                                          : jshader::ReadJavaPackOptions(path);
            panel.javaBaseline = values;
            panel.javaEditor = std::make_shared<jshader::ShaderPackInstance>(
                source, values, jshader::EngineMacros(260300, false));
        }

        void JavaRows(OptionsModel& m, settings::State& panel, float& scroll) {
            const auto& pack = *panel.javaEditor;
            const auto& path = panel.shaderPath;
            const auto layout = jshader::BuildScreen(pack, path.empty() ? std::string{} : path.back().first);
            const auto& current = panel.javaDrafts.contains(panel.editingShader)
                                      ? panel.javaDrafts.at(panel.editingShader)
                                      : panel.javaBaseline;
            auto draft = [&panel]() -> jshader::OptionValues& {
                return panel.javaDrafts.try_emplace(panel.editingShader, panel.javaBaseline).first->second;
            };
            if (!path.empty())
                m.Header(jshader::ScreenTitle(pack, path.back().first));
            size_t start = m.rows.size();
            for (const auto& entry : layout.entries) {
                using Kind = jshader::ScreenEntry::Kind;
                if (entry.kind == Kind::Empty)
                    continue;
                if (entry.kind == Kind::Screen) {
                    m.rows.emplace_back(jshader::ScreenTitle(pack, entry.name), "Open", -1.f,
                                        [&panel, &scroll, name = entry.name](float, bool click) {
                                            if (!click)
                                                return;
                                            panel.shaderPath.emplace_back(name, scroll);
                                            scroll = 0;
                                        });
                    m.rows.back().action = true;
                    m.rows.back().description =
                        jshader::PackLabel(pack.Lang("screen." + entry.name + ".comment"));
                    continue;
                }
                if (entry.kind == Kind::Profile) {
                    auto profiles = jshader::Profiles(pack);
                    if (profiles.empty())
                        continue;
                    auto profile = jshader::MatchingProfile(pack, current);
                    m.rows.emplace_back("Profile",
                                        profile.empty() ? "Custom" : jshader::ProfileLabel(pack, profile),
                                        -1.f, nullptr);
                    auto& row = m.rows.back();
                    for (const auto& pair : profiles)
                        row.items.push_back(jshader::ProfileLabel(pack, pair.first));
                    row.choice = true;
                    row.select = [draft, profiles = std::move(profiles)](int i) {
                        auto& values = draft();
                        for (const auto& [key, v] : profiles.at(i).second)
                            values[key] = v;
                    };
                    continue;
                }
                auto opt = jshader::FindOption(pack, entry.name);
                if (!opt)
                    continue;
                auto label = jshader::OptionLabel(pack, opt->name);
                auto value = jshader::OptionValue(pack, *opt, current);
                auto shown = jshader::ValueLabel(pack, *opt, value);
                auto set = [draft, name = opt->name](const std::string& v) {
                    draft()[name] = v;
                };
                const auto& values = opt->values;
                if (opt->kind == jshader::ShaderOption::Kind::Toggle) {
                    bool on = value == "true";
                    m.rows.emplace_back(label, options_detail::OnOff(on), -1.f, [set, on](float, bool click) {
                        if (click)
                            set(on ? "false" : "true");
                    });
                    m.rows.back().toggle = true;
                } else if (values.size() > 1 && jshader::IsSlider(pack, opt->name)) {
                    int last = int(values.size()) - 1;
                    int at =
                        std::min(last, int(std::find(values.begin(), values.end(), value) - values.begin()));
                    m.Slider(label, shown, float(at) / last, [set, values, last](float f) {
                        set(values.at(std::lround(std::clamp(f, 0.f, 1.f) * last)));
                    });
                    m.rows.back().numericInput = false;
                } else {
                    m.rows.emplace_back(label, shown, -1.f, nullptr, false, values.size() < 2);
                    auto& row = m.rows.back();
                    row.choice = true;
                    for (const auto& v : values)
                        row.items.push_back(jshader::ValueLabel(pack, *opt, v));
                    row.select = [set, values](int i) {
                        set(values.at(i));
                    };
                }
                m.rows.back().description = jshader::OptionComment(pack, *opt);
            }
            if (m.rows.size() == start)
                m.rows.emplace_back("No options on this page", "", -1.f, nullptr, false, true);
            else if (path.empty()) {
                m.Header("Defaults");
                m.rows.emplace_back("Reset all options for this pack", "Reset", -1.f,
                                    [draft](float, bool click) {
                                        if (click)
                                            draft().clear();
                                    });
            }
        }
    }

    void PauseScreen::CommitPanelPacks() {
        if (panel.changed.test(static_cast<size_t>(Page::Resources)) &&
            panel.pendingResources != services.options.texturePacks) {
            packUi.pending = panel.pendingResources;
            packUi.pendingInit = true;
            services.commitTexturePacks();
        }
        if (!panel.changed.test(static_cast<size_t>(Page::Shaders)))
            return;
        auto& opts = services.options;
        for (const auto& [name, values] : panel.javaDrafts) {
            const auto path = paths::DataDir() + "/shaderpacks/" + name;
            jshader::WriteJavaPackOptions(path, values);
            if (name == panel.editingShader)
                panel.javaBaseline = values;
            if (name == opts.shaderPack && name == panel.pendingShader)
                services.javaPackPending = path;
        }
        panel.javaDrafts.clear();
        if (opts.shaderPack != panel.pendingShader) {
            if (!opts.shaderPack.empty())
                opts.inactiveShaderSettings[opts.shaderPack] = std::move(opts.shaderSettings);
            opts.shaderPack = panel.pendingShader;
            opts.shaderSettings.clear();
            if (auto saved = opts.inactiveShaderSettings.extract(opts.shaderPack); saved)
                opts.shaderSettings = std::move(saved.mapped());
            services.applyShaderPack();
        }
    }

    void PauseScreen::BuildSettingsPanel(OptionsModel& out, PauseFrame& frame) {
        auto& opts = services.options;
        if (!panelSaved) {
            panelSaved = std::make_unique<Options>(opts);
            for (int i = 0; i < settings::count; ++i)
                services.uiAssets.SetHead("settings:" + std::to_string(i), settings::Icon(i));
            panel.pendingResources = opts.texturePacks;
            panel.pendingShader = opts.shaderPack;
            optionsUi.scroll = 0;
            optionsUi.signature.clear();
        }
        if (!panel.changed.test(static_cast<size_t>(Page::Shaders)))
            panel.pendingShader = opts.shaderPack;
        if (!panel.changed.test(static_cast<size_t>(Page::Resources)))
            panel.pendingResources = opts.texturePacks;
        if (opts.language != panel.language) {
            panel.language = opts.language;
            panel.descriptions.clear();
        }
        const auto query = settings::Fold(panel.search);
        const auto wants = [&](Page page) {
            return !query.empty() || panel.page == page;
        };
        OptionsModel m;
        m.panel = true;
        m.navigate = out.navigate;
        if (wants(Page::Video) || wants(Page::Quality) || wants(Page::Animations) || wants(Page::Hud) ||
            wants(Page::Perlin)) {
            m.Group(Page::Video, "Display");
            BuildVideoOptions(m, frame);
        }
        if (wants(Page::Video)) {
            m.Group(Page::Video, "World & Camera");
            OptionsModel main;
            BuildMainOptions(main, frame);
            m.rows.push_back(std::move(main.rows.front()));
            m.rows.back().keywords = "field of view camera";
        }
        if (wants(Page::Perlin) || wants(Page::Video) || wants(Page::Developer)) {
            m.Group(Page::Video, "Rendering & Performance");
            BuildPerlinOptions(m, frame);
        }
        if (wants(Page::Audio)) {
            m.Group(Page::Audio, "Volume");
            BuildSoundOptions(m, frame);
            m.Toggle("Directional Sound Indicators", opts.sound.directional);
            m.rows.back().description = "Show direction arrows beside subtitles.";
            m.Toggle("Mute When Unfocused", opts.sound.muteUnfocused);
        }
        if (wants(Page::Chat)) {
            m.Group(Page::Chat, "Appearance");
            BuildChatOptions(m, frame);
        }
        if (wants(Page::Appearance) || wants(Page::Hud) || wants(Page::Animations)) {
            m.Group(Page::Appearance, "Player");
            m.rows.emplace_back("Arm Model", opts.slimArms ? "Slim" : "Classic", -1.f, nullptr);
            m.rows.back().items = {"Classic", "Slim"};
            m.rows.back().choice = true;
            m.rows.back().description = "Applies to the current skin on the next join.";
            if (frame.live && opts.slimArms != panelSaved->slimArms)
                m.rows.back().note = "Applies on the next join.";
            m.rows.back().select = [&opts](int i) {
                opts.slimArms = i == 1;
                opts.skinSlim[opts.skin] = opts.slimArms;
            };
            BuildSkinOptions(m, frame);
        }
        if (wants(Page::Hud)) {
            m.Group(Page::Hud, "Visibility");
            m.Toggle("Show HUD", opts.showHud);
            auto& prefs = opts.hudPreferences;
            auto percent = [&m](const char* label, int& ref) {
                m.Slider(label, std::to_string(ref) + "%", ref / 100.f, [&ref](float t) {
                    ref = int(std::lround(t * 100));
                });
            };
            percent("HUD Opacity", prefs.opacity);
            m.Toggle("Show FPS", prefs.showFps);
            m.Toggle("Show GPU and Memory", prefs.showHardware);
            m.rows.back().description = "Show the graphics card, its time per frame and the memory in use.";
            AddMotionOptions(m, opts, panel, !query.empty());
            m.Group(Page::Hud, "Menus");
            m.Slider("Notification Duration", std::to_string(prefs.notificationSeconds) + " s",
                     (prefs.notificationSeconds - 2) / 13.f, [&prefs](float t) {
                         prefs.notificationSeconds = 2 + int(std::lround(t * 13));
                     });
            m.Group(Page::Hud, "Readability");
            m.Toggle("High Contrast", prefs.highContrast);
            m.rows.back().description = "Use white HUD text on dark backgrounds.";
            m.Toggle("Text Background", prefs.textBackground);
            percent("Text Background Opacity", prefs.backgroundOpacity);
            m.Toggle("Reduce Menu Motion", prefs.reduceMotion);
            m.rows.back().description = "Show notifications without sliding them in or out.";
        }
        const int savedTab = optionsUi.controlsTab;
        for (int i = 0; i < 3; ++i) {
            const Page page = std::array{Page::Mouse, Page::Controller, Page::Touch}[i];
            if (!wants(page))
                continue;
            optionsUi.controlsTab = i;
            m.Group(page, i == 0 ? "Mouse" : i == 1 ? "Gamepad" : "Touch Controls");
            BuildControlsOptions(m, frame);
        }
        optionsUi.controlsTab = savedTab;
        if (wants(Page::Particles)) {
            m.Group(Page::Particles, "Density");
            auto density = [&m](const char* label, int& amount) {
                std::string value = std::to_string(amount / 100) + "." + (amount % 100 < 10 ? "0" : "") +
                                    std::to_string(amount % 100) + "x";
                m.Slider(label, value, amount / 200.f, [&amount](float t) {
                    amount = 5 * int(std::lround(std::clamp(t, 0.f, 1.f) * 40));
                });
                m.rows.back().keywords = "amount density multiplier rate";
            };
            density("Particle Amount", opts.particleAmount);
            m.rows.back().description =
                "Scale all effects, including resource pack particles. 1x uses the original amount.";
            m.Toggle("Resource Pack Particles", opts.packParticles);
            using K = particle::Kind;
            const std::pair<K, const char*> kinds[] = {{K::Terrain, "Block Breaking"},
                                                       {K::Smoke, "Smoke"},
                                                       {K::LargeSmoke, "Large Smoke"},
                                                       {K::Flame, "Flames"},
                                                       {K::Lava, "Lava"},
                                                       {K::Heart, "Hearts"},
                                                       {K::Angry, "Angry Villager"},
                                                       {K::Happy, "Happy Villager"},
                                                       {K::Note, "Note Blocks"},
                                                       {K::Bubble, "Bubbles"},
                                                       {K::Splash, "Water Splashes"},
                                                       {K::Poof, "Poof"},
                                                       {K::Crit, "Critical Hits"},
                                                       {K::Dust, "Dust"},
                                                       {K::Drip, "Drips"},
                                                       {K::Totem, "Totem"}};
            m.Group(Page::Particles, "Individual Effects");
            for (auto [kind, label] : kinds)
                density(label, opts.particleRates[static_cast<size_t>(kind)]);
        }
        if (wants(Page::Language)) {
            m.Group(Page::Language, "Translation");
            m.Toggle("Force Unicode Font", opts.forceUnicode);
            m.rows.back().description = "Prefer Unicode glyphs when available.";
            m.Group(Page::Language, "Game Language");
            for (const auto& lang : i18n::Lang::Get().Languages()) {
                m.rows.emplace_back(lang.name.empty() ? lang.code : lang.name,
                                    opts.language == lang.code ? "Selected" : "Select", -1.f,
                                    [this, code = lang.code](float, bool click) {
                                        if (!click)
                                            return;
                                        services.options.language = code;
                                        i18n::Lang::Get().Configure(services.uiAssets.VanillaRoot(),
                                                                    paths::DataDir(), code);
                                        signature.clear();
                                    });
                m.rows.back().selection = true;
                m.rows.back().selected = opts.language == lang.code;
                m.rows.back().keywords = lang.code + " locale translation";
            }
            if (m.rows.back().header)
                m.Nav("Language...", options_page::kLanguage);
        }
        const int savedDevice = optionsUi.bindDevice;
        const int capture = optionsUi.bindCapture;
        for (int device : {0, 1}) {
            if (!wants(device ? Page::Controller : Page::Mouse))
                continue;
            optionsUi.bindCapture = device == savedDevice ? capture : -1;
            optionsUi.bindDevice = device;
            UpdateKeybindPage(frame, &m);
        }
        optionsUi.bindDevice = savedDevice;
        optionsUi.bindCapture = capture;
        // The original pack browser shares one directory cache. Keep separate snapshots
        // here so a global query never alternates disk scans on each frame.
        const auto scan = [&](bool resource) {
            auto& deadline = resource ? panel.scanResources : panel.scanShaders;
            const auto dir = paths::DataDir() + (resource ? "/texturepacks" : "/shaderpacks");
            if (frame.now >= deadline) {
                if (resource) {
                    const auto prefix = dir + "/";
                    std::erase_if(panel.descriptions, [&](const auto& pair) {
                        return pair.first.starts_with(prefix);
                    });
                }
                ListPacks(frame.now, dir, resource);
                (resource ? panel.resources : panel.shaders) = packUi.foundCache;
                if (resource)
                    programmerart::PinLast(panel.resources);
                deadline = frame.now + std::chrono::seconds(1);
            }
            m.rows.emplace_back("Pack Folder", "Open", -1.f, [this, dir](float, bool) {
                OpenPackFolder(dir);
            });
            m.rows.back().action = true;
            m.rows.back().keywords = "import install files";
            return dir;
        };
        if (panel.shaderEditor && panel.page == Page::Shaders && query.empty()) {
            m.Group(Page::Shaders, panel.editingShader.c_str());
            auto parent = panel.shaderPath.empty() ? std::string("Shader Packs") : panel.editingShader;
            if (panel.shaderPath.size() > 1)
                parent = jshader::ScreenTitle(*panel.javaEditor,
                                              panel.shaderPath[panel.shaderPath.size() - 2].first);
            m.rows.emplace_back(parent, "Back", -1.f, [this](float, bool click) {
                if (click)
                    panel.Back(optionsUi.scroll);
            });
            m.rows.back().action = true;
            OptionsModel editor;
            editor.panel = true;
            if (!panel.shaderError.empty()) {
                editor.rows.emplace_back("Unable to load settings", "", -1.f, nullptr, false, true);
                editor.rows.back().description = editor.rows.back().note = panel.shaderError;
                editor.rows.back().alert = true;
            } else if (panel.javaEditor)
                JavaRows(editor, panel, optionsUi.scroll);
            else
                BuildShaderSettingsOptions(editor, frame);
            for (size_t i = 0; i < editor.rows.size(); ++i) {
                auto& row = editor.rows[i];
                row.label = ui::StripFormatCodes(row.label);
                row.value = ui::StripFormatCodes(row.value);
                row.description = CleanPackText(row.description);
                row.note = CleanPackText(row.note);
                for (auto& item : row.items)
                    item = ui::StripFormatCodes(item);
                if (row.header && i + 1 == editor.rows.size()) {
                    row.header = false;
                    row.locked = true;
                }
                m.rows.push_back(std::move(row));
            }
        } else if (wants(Page::Shaders)) {
            m.Group(Page::Shaders, "Shader Library");
            scan(false);
            if (!services.javaPackPending.empty()) {
                m.rows.emplace_back(frame.live ? "Loading block textures..." : "Loads when you join a world",
                                    "", -1.f, nullptr, false, true);
            } else if (services.renderer) {
                const auto load = services.renderer->JavaShaderPackLoad();
                if (load.active)
                    m.rows.emplace_back("Compiling shaders",
                                        std::to_string(load.done) + "/" + std::to_string(load.total), -1.f,
                                        nullptr, false, true);
                else if (!services.renderer->JavaShaderPackError().empty() && !opts.shaderPack.empty()) {
                    m.rows.emplace_back("Shader error", "", -1.f, nullptr, false, true);
                    m.rows.back().description = services.renderer->JavaShaderPackError();
                    m.rows.back().note = CleanPackText(m.rows.back().description);
                    m.rows.back().alert = true;
                }
            }
            auto shader = [&](std::string name) {
                m.rows.emplace_back(name.empty() ? std::string("No Shaders") : name,
                                    name == panel.pendingShader ? "Selected" : "Select", -1.f,
                                    [this, name](float, bool) {
                                        panel.pendingShader = name;
                                    });
                m.rows.back().selection = true;
                m.rows.back().selected = name == panel.pendingShader;
                m.rows.back().keywords = "shader pack java graphics";
                if (name.empty())
                    return;
                m.rows.back().keywords += " settings configure";
                m.rows.back().configure = [this, name] {
                    OpenEditor(panel, optionsUi.scroll, name);
                };
                if (!query.empty() && name == opts.shaderPack) {
                    auto& terms = m.rows.back().keywords;
                    if (services.renderer && services.renderer->JavaShaderPackActive()) {
                        if (auto pack = services.renderer->JavaShaderPackInstance())
                            for (const auto& option : pack->Options())
                                terms += " " + option.name + " " + jshader::OptionLabel(*pack, option.name);
                    } else {
                        for (const auto& option : services.packCache.Settings(opts.shaderPack))
                            terms += " " + option.id + " " + option.label + " " + option.group;
                        for (const auto& preset : services.packCache.Presets(opts.shaderPack))
                            terms += " " + preset.name;
                    }
                }
            };
            shader({});
            shader(kBundledPackName);
            shader(kPathTracingPackName);
            for (const auto& name : panel.shaders)
                if (name != kBundledPackName && name != kPathTracingPackName)
                    shader(name);
        }
        if (wants(Page::Resources)) {
            m.Group(Page::Resources, "Texture Library");
            const auto dir = scan(true);
            auto& active = panel.pendingResources;
            programmerart::PinLast(active);
            m.Group(Page::Resources, "Active (highest priority first)");
            auto packRow = [&](const std::string& name, bool enabled, size_t index) {
                auto& cache = panel.descriptions;
                const auto id = dir + "/" + name;
                if (!cache.contains(id)) {
                    const auto& meta = PackMetaFor(dir, name);
                    cache[id] = CleanPackText(meta.name);
                    if (cache[id].empty())
                        cache[id] = CleanPackText(name);
                    cache[id + "/description"] = CleanPackText(meta.description);
                    cache[id + "/icon"] = meta.hasIcon ? "mchead:pack:" + id : "textures/blocks/stone";
                }
                m.rows.emplace_back(
                    cache.at(id), enabled ? "Active" : "Enable", -1.f, [this, name](float, bool) {
                        auto& list = panel.pendingResources;
                        list.insert(name == programmerart::kFileName ? list.end() : list.begin(), name);
                    });
                auto& row = m.rows.back();
                row.description = cache.at(id + "/description");
                row.icon = cache.at(id + "/icon");
                row.keywords = name + " texture pack";
                if (services.packChoices && PackMetaFor(dir, name).options.Adjustable()) {
                    row.keywords += " settings configure subpack";
                    row.configure = [this, name] {
                        OpenPackSettings(name);
                    };
                }
                if (enabled) {
                    row.packIndex = int(index);
                    row.value = "Disable";
                    row.apply = [this, index](float, bool click) {
                        if (click)
                            panel.pendingResources.erase(panel.pendingResources.begin() + index);
                    };
                }
            };
            for (size_t i = 0; i < active.size(); ++i)
                packRow(active[i], true, i);
            m.rows.emplace_back("Default Resources", "Built-in", -1.f, nullptr, false, true);
            m.rows.back().icon = "mchead:settings:" + std::to_string(int(Page::Perlin));
            m.Group(Page::Resources, "Available");
            for (const auto& name : panel.resources)
                if (std::find(active.begin(), active.end(), name) == active.end())
                    packRow(name, false, 0);
            m.Group(Page::Resources, "Reloading");
            m.Toggle("Hot Reload On Save", opts.hotReload);
        }
        if (wants(Page::Storage)) {
            if (panel.ShowsStorage())
                UpdateStoragePage(frame, {}, &m);
            else {
                m.Group(Page::Storage, "Local Data");
                m.rows.emplace_back("Cached files", "Storage", -1.f, [this](float, bool click) {
                    if (click)
                        panel.Open(Page::Storage, optionsUi.scroll);
                });
                m.rows.back().action = true;
                m.rows.back().keywords = "cache worlds delete downloads size disk clean";
            }
        }
        if (panel.page != Page::Profiles || !query.empty())
            panel.profiles.StopNaming();
        if (wants(Page::Profiles))
            BuildProfilesPage(m, frame);
        if (wants(Page::World)) {
            m.Group(Page::World, "Game");
            if (frame.live && frame.live->Rules().worldOptions)
                BuildWorldOptions(m, frame);
            else
                m.rows.emplace_back("Available in a Bedrock world", "", -1.f, nullptr, false, true);
        }

        Page page = Page::Video;
        std::string section;
        std::array<std::vector<OptRow>, settings::count> pages;
        for (auto& row : m.rows) {
            if (row.header) {
                if (!row.section.empty())
                    page = row.category;
                section = row.label;
                continue;
            }
            if (row.tab || !wants(page) || row.label.empty())
                continue;
            row.category = page;
            row.section = section;
            if (row.description.empty() && page != Page::Resources && page != Page::Language && !row.action &&
                !row.selection) {
                auto [cached, inserted] = panel.descriptions.try_emplace(row.label);
                if (inserted) {
                    ui::SettingInfo info;
                    if (ui::FindSettingInfo(row.label, info))
                        cached->second = std::move(info.description);
                }
                row.description = cached->second;
            }
            if (row.clearKey)
                row.keywords += " button";
            if (row.label == "Max Framerate" || row.label == "Max Real Framerate")
                row.keywords += " fps limit frame rate";
            if (page == Page::Video && row.label == "Upscaler")
                row.items = {"OFF", "Bilinear", "Bicubic", "FSR 1.0", "Temporal"};
            if (page == Page::Video && row.label == "Frame Generation")
                row.items = {options_detail::OnOff(false), "Up to 2x", "Up to 3x", "Up to 4x"};
            if (page == Page::Quality && row.label == "Anti-aliasing")
                row.items = {"OFF", "1", "2", "4", "8", "16"};
            if ((page == Page::Quality ||
                 (page == Page::Shaders && !panel.javaEditor && section == "Shared Rendering")) &&
                row.label == "Shadow Quality")
                row.items = {"Off", "Low", "Medium", "High", "Ultra"};
            if (!row.items.empty() && row.fraction >= 0) {
                row.select = [set = std::move(row.apply), last = float(row.items.size() - 1)](int i) {
                    set(i / last, true);
                };
                row.fraction = -1;
                row.choice = true;
                row.numericInput = false;
            }
            if (!query.empty())
                for (const auto& item : row.items)
                    row.keywords += " " + item;
            if (page == Page::Video && row.label == "Renderer") {
                row.label = "Graphics API";
                row.keywords += " renderer graphics api backend gpu";

                row.description = opts.developer.liveRenderer ? "Reloads the graphics device in game."
                                                              : "Changes take effect on restart.";
                if (!opts.developer.liveRenderer && opts.renderer != services.runningRenderer)
                    row.note = "Restart to apply.";
                row.numericInput = false;
            }
            if (page == Page::Video && row.keywords == "field of view camera") {
                row.label = i18n::TrOr("perlin.options.fieldOfView", "Field of View");
                row.keywords += " fov";
            }
            if (page == Page::Hud && frame.live && opts.showPerlinBadge != panelSaved->showPerlinBadge &&
                row.label == i18n::TrOr("perlin.options.showPerlinBadge", "Show Me as a Perlin Player"))
                row.note = "Applies on the next join.";
            if (row.label == "VSync")
                row.keywords = "vertical sync tearing";
            if (row.label == "Anti-aliasing")
                row.keywords += " aa msaa antialiasing";
            if (row.label == "Jump Tilt")
                row.description = "Tilt the camera when jumping and landing.";
            if (opts.AutoBeta() && row.label == "Rendering Style")
                row.note = "Beta visuals are active for this world. Change this in Network settings.";
            if (row.label == "Internal Render Scale")
                row.keywords = "resolution";
            const auto index = static_cast<size_t>(page);
            if (!row.Matches(query))
                continue;
            pages[index].push_back(std::move(row));
        }
        for (auto& rows : pages) {
            // Keep each section contiguous even when controls come from different builders.
            std::vector<std::string> order;
            for (const auto& row : rows)
                if (std::find(order.begin(), order.end(), row.section) == order.end())
                    order.push_back(row.section);
            if (!rows.empty() && rows.front().category == Page::Animations) {
                order = {"Camera", "Hands & Items", "Enchantment Glint", "Zoom"};
            }
            std::stable_sort(rows.begin(), rows.end(), [&](const auto& a, const auto& b) {
                return std::find(order.begin(), order.end(), a.section) <
                       std::find(order.begin(), order.end(), b.section);
            });
            std::string previous;
            for (auto& row : rows) {
                if (previous != row.section) {
                    previous = row.section;
                    out.Header(query.empty()
                                   ? previous
                                   : std::string(settings::categories[static_cast<int>(row.category)].name) +
                                         " / " + previous);
                }
                out.rows.push_back(std::move(row));
            }
        }
    }

    void PauseScreen::RestorePanelPage(Page page, const Options& saved, PauseFrame& frame) {
        auto& o = services.options;
        // Restrict restores to editable fields. Never roll back the session, accounts or pack state.
        switch (page) {
        case Page::Resources:
            panel.pendingResources = saved.texturePacks;
            o.hotReload = saved.hotReload;
            break;
        case Page::Shaders:
            panel.pendingShader = saved.shaderPack;
            o.shaderSettings = saved.shaderSettings;
            o.inactiveShaderSettings = saved.inactiveShaderSettings;
            panel.javaDrafts.clear();
            panel.javaEditor.reset();
            panel.shaderPath.clear();
            o.shadowQuality = saved.shadowQuality;
            o.shadowDistance = saved.shadowDistance;
            o.shadowEntities = saved.shadowEntities;
            o.bloom = saved.bloom;
            panel.shaderEditor = false;
            break;
        case Page::Video:
            o.renderer = saved.renderer;
            o.renderResolution = saved.renderResolution;

            o.androidAdaptive = saved.androidAdaptive;
            o.androidThermalThreshold = saved.androidThermalThreshold;
            o.androidThermalFps = saved.androidThermalFps;
            o.upscalerUserSelected = saved.upscalerUserSelected;
            o.upscaler = saved.upscaler;
            o.upscaleTargetFps = saved.upscaleTargetFps;
            o.upscaleSharpness = saved.upscaleSharpness;
            o.frameGen = saved.frameGen;
            o.fullscreenMode = saved.fullscreenMode;
            o.fullscreen = saved.fullscreen;
            o.borderlessFullscreen = saved.borderlessFullscreen;
            panel.pendingLimits = {saved.vsync, saved.maxFps, saved.backgroundFps};
            o.guiScale = saved.guiScale;
            o.guiScaleExact = saved.guiScaleExact;
            o.gamma = saved.gamma;
            o.fov = saved.fov;
            panel.pendingRenderDistance = saved.renderDistance;
            break;
        case Page::Quality:
            o.antiAliasing = saved.antiAliasing;
            o.motionBlur = saved.motionBlur;
            o.fancyGraphics = saved.fancyGraphics;
            o.betterGrass = saved.betterGrass;
            o.cullInnerLeaves = saved.cullInnerLeaves;
            o.customSkies = saved.customSkies;
            o.glass = saved.glass;
            o.clouds = saved.clouds;
            o.cloudRange = saved.cloudRange;
            o.renderingStyle = saved.renderingStyle;
            o.streamingMemoryGuard = saved.streamingMemoryGuard;
            o.betaTextures = saved.betaTextures;
            o.betaStyleAnimations = saved.betaStyleAnimations;
            o.bedrockBetterGrass = saved.bedrockBetterGrass;
            o.shadowQuality = saved.shadowQuality;
            o.shadowDistance = saved.shadowDistance;
            o.shadowEntities = saved.shadowEntities;
            o.shadows = saved.shadows;
            o.bloom = saved.bloom;
            o.heldLight = saved.heldLight;
            o.dynamicLights = saved.dynamicLights;
            break;
        case Page::Animations:
            o.glintSpeed = saved.glintSpeed;
            o.glintStrength = saved.glintStrength;
            o.bedrockAnimations = saved.bedrockAnimations;
            o.betaAnimations = saved.betaAnimations;
            o.betaStyleAnimations = saved.betaStyleAnimations;
            o.hand.viewBobbing = saved.hand.viewBobbing;
            o.hand.bobCamera = saved.hand.bobCamera;
            o.zoom = saved.zoom;
            o.hand.swing = saved.hand.swing;
            o.hand.swingSpeed = saved.hand.swingSpeed;
            o.hand.equipAnimation = saved.hand.equipAnimation;
            o.hand.sway = saved.hand.sway;
            o.jumpTilt = saved.jumpTilt;

            o.fovEffects = saved.fovEffects;
            o.damageTilt = saved.damageTilt;
            o.entityDamageTint = saved.entityDamageTint;
            break;
        case Page::Particles:
            o.particleAmount = saved.particleAmount;
            o.particleRates = saved.particleRates;
            o.packParticles = saved.packParticles;
            break;
        case Page::Hud:
            o.menuBlur = saved.menuBlur;
            o.thirdPersonCrosshair = saved.thirdPersonCrosshair;
            o.attackIndicator = saved.attackIndicator;
            o.thirdPersonNametag = saved.thirdPersonNametag;
            o.nametagBackground = saved.nametagBackground;
            o.nametagShadow = saved.nametagShadow;
            o.actionBarBackground = saved.actionBarBackground;
            o.betterUiAnimations = saved.betterUiAnimations;
            o.uiMotion = saved.uiMotion;
            o.perlinBadges = saved.perlinBadges;
            o.showPerlinBadge = saved.showPerlinBadge;
            o.paperDoll = saved.paperDoll;
            o.paperDollAlways = saved.paperDollAlways;
            o.hotbarScale = saved.hotbarScale;
            o.paperDollScale = saved.paperDollScale;
            o.paperDollY = saved.paperDollY;
            o.paperDollX = saved.paperDollX;
            o.hudPreferences = saved.hudPreferences;
            o.showHud = saved.showHud;
            break;
        case Page::Chat:
            o.chat = saved.chat;
            break;
        case Page::Language:
            o.forceUnicode = saved.forceUnicode;
            o.language = saved.language;
            i18n::Lang::Get().Configure(services.uiAssets.VanillaRoot(), paths::DataDir(), o.language);
            break;
        case Page::Mouse: {
            std::erase_if(optionsUi.bindUndo, [](const auto& change) {
                return change.device == 0 && change.target >= 0;
            });
            o.keys = saved.keys;
            for (size_t i = 0; i < kActionCount; ++i)
                ReplaceAlternates(o.alternateKeys[i], saved.alternateKeys[i], false);
            o.mouseSensitivity = saved.mouseSensitivity;
            o.mouseLook = saved.mouseLook;
            o.mouseLookFor = saved.mouseLookFor;
            o.invertMouse = saved.invertMouse;
            o.mouseWheelHotbar = saved.mouseWheelHotbar;
            o.centerCursor = saved.centerCursor;
            o.sprintMode = saved.sprintMode;
            o.sneakMode = saved.sneakMode;
            break;
        }
        case Page::Controller:
            std::erase_if(optionsUi.bindUndo, [](const auto& change) {
                return change.device == 1;
            });
            o.padKeys = saved.padKeys;
            for (size_t i = 0; i < kActionCount; ++i)
                ReplaceAlternates(o.alternateKeys[i], saved.alternateKeys[i], true);
            o.padSensitivity = saved.padSensitivity;
            o.padDeadzone = saved.padDeadzone;
            o.padInvertY = saved.padInvertY;
            o.padVibration = saved.padVibration;
            o.padHideCursor = saved.padHideCursor;
            o.padCursorSensitivity = saved.padCursorSensitivity;
            break;
        case Page::Touch:
            o.touchSensitivity = saved.touchSensitivity;
            o.touchScale = saved.touchScale;
            o.touchOpacity = saved.touchOpacity;
            o.touchInteraction = saved.touchInteraction;
            o.touchDpad = saved.touchDpad;
            o.touchAutoSprint = saved.touchAutoSprint;
            o.touchFloatingStick = saved.touchFloatingStick;
            o.touchCircle = saved.touchCircle;
            o.touchCircleSize = saved.touchCircleSize;
            o.touchHoldDelay = saved.touchHoldDelay;
            o.touchDpadGap = saved.touchDpadGap;
            o.touchDebugButtons = saved.touchDebugButtons;
            o.touchLeftHanded = saved.touchLeftHanded;
            o.touchInvertY = saved.touchInvertY;
            o.touchLayout = saved.touchLayout;
            break;
        case Page::Audio:
            o.sound.subtitles = saved.sound.subtitles;
            o.sound.directional = saved.sound.directional;
            o.sound.muteUnfocused = saved.sound.muteUnfocused;
            o.sound.master = saved.sound.master;
            o.sound.music = saved.sound.music;
            o.backgroundMusic = saved.backgroundMusic;
            o.sound.record = saved.sound.record;
            o.sound.weather = saved.sound.weather;
            o.sound.block = saved.sound.block;
            o.sound.hostile = saved.sound.hostile;
            o.sound.neutral = saved.sound.neutral;
            o.sound.player = saved.sound.player;
            o.sound.ambient = saved.sound.ambient;
            o.sound.voice = saved.sound.voice;
            break;
        case Page::Appearance:
            if (o.skin == saved.skin) {
                o.slimArms = saved.slimArms;
                if (auto it = saved.skinSlim.find(o.skin); it != saved.skinSlim.end())
                    o.skinSlim[o.skin] = it->second;
                else
                    o.skinSlim.erase(o.skin);
            }
            o.skinParts = saved.skinParts;
            o.capePhysics = saved.capePhysics;
            o.javaCapeProvider = saved.javaCapeProvider;
            o.providerElytra = saved.providerElytra;
            o.skins3d = saved.skins3d;
            o.hand.show = saved.hand.show;
            o.hand.bobHand = saved.hand.bobHand;

            o.hand.leftHanded = saved.hand.leftHanded;
            o.hand.showOffhand = saved.hand.showOffhand;
            o.hand.scale = saved.hand.scale;
            o.hand.armX = saved.hand.armX;
            o.hand.armY = saved.hand.armY;
            o.hand.armZ = saved.hand.armZ;
            o.hand.armRotX = saved.hand.armRotX;
            o.hand.armRotY = saved.hand.armRotY;
            o.hand.armRotZ = saved.hand.armRotZ;
            o.hand.armScale = saved.hand.armScale;
            o.hand.itemX = saved.hand.itemX;
            o.hand.itemY = saved.hand.itemY;
            o.hand.itemZ = saved.hand.itemZ;
            o.hand.itemRotX = saved.hand.itemRotX;
            o.hand.itemRotY = saved.hand.itemRotY;
            o.hand.itemRotZ = saved.hand.itemRotZ;
            o.hand.itemScale = saved.hand.itemScale;
            break;
        case Page::Developer:
            o.developer = saved.developer;
            o.renderer = saved.renderer;
            break;
        case Page::Perlin:
            o.joinOlderServers = saved.joinOlderServers;
            o.useBetaVisuals = saved.useBetaVisuals;
            o.versionMismatchNoAsk = saved.versionMismatchNoAsk;
            o.discordPresence = saved.discordPresence;
            o.discordShowServer = saved.discordShowServer;
            o.discordJoin = saved.discordJoin;
            o.autoUpdate = saved.autoUpdate;
            o.sendCrashReports = saved.sendCrashReports;

            services.setVersionMismatchNoAsk(o.versionMismatchNoAsk);
            if (frame.live)
                frame.live->Connection().joinOlderServers = o.joinOlderServers;
            break;
        default:
            break;
        }
    }
}
