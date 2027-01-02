#include "client/features/mods/ModOptions.hpp"
#include "client/systems/config/AntiAliasing.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "util/Platform.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <tuple>
#include <utility>

namespace perlin::mods {
    std::vector<OptionAccess> OptionTable(Options& options, std::string_view requested) {
        std::vector<OptionAccess> t;
        const auto stored = [&]<class T>(T& ref) {
            t.back().own = [&ref] {
                return std::any(ref);
            };
            t.back().put = [&ref](const std::any& value) {
                ref = std::any_cast<const T&>(value);
            };
        };
        const auto boolean = [&](const char* key, bool& ref) {
            if (!requested.empty() && requested != key)
                return;
            t.push_back({key,
                         [&ref] {
                             return std::string(ref ? "true" : "false");
                         },
                         [&ref](const std::string& v) {
                             if (v != "true" && v != "false")
                                 return false;
                             ref = v == "true";
                             return true;
                         }});
            t.back().kind = abi::SettingKind::Toggle;
            stored(ref);
        };
        const auto integer = [&](const char* key, int& ref, int lo, int hi) {
            if (!requested.empty() && requested != key)
                return;
            t.push_back({key,
                         [&ref] {
                             return std::to_string(ref);
                         },
                         [&ref, lo, hi](const std::string& v) {
                             char* end = nullptr;
                             const long n = std::strtol(v.c_str(), &end, 10);
                             if (end != v.data() + v.size() || v.empty())
                                 return false;
                             ref = static_cast<int>(std::clamp<long>(n, lo, hi));
                             return true;
                         }});
            t.back().Range(abi::SettingKind::Integer, lo, hi, 1.0);
            stored(ref);
        };
        const auto real = [&](const char* key, float& ref, float lo, float hi) {
            if (!requested.empty() && requested != key)
                return;
            t.push_back({key,
                         [&ref] {
                             return std::to_string(ref);
                         },
                         [&ref, lo, hi](const std::string& v) {
                             char* end = nullptr;
                             const float n = std::strtof(v.c_str(), &end);
                             if (end != v.data() + v.size() || v.empty() || !std::isfinite(n))
                                 return false;
                             ref = std::clamp(n, lo, hi);
                             return true;
                         }});
            t.back().Range(abi::SettingKind::Number, lo, hi, 0.0);
            stored(ref);
        };
        const auto choice = [&](const char* key, std::string& ref, std::vector<std::string> allowed) {
            if (!requested.empty() && requested != key)
                return;
            t.push_back({key,
                         [&ref] {
                             return ref;
                         },
                         [&ref, allowed](const std::string& v) {
                             if (std::ranges::find(allowed, v) == allowed.end())
                                 return false;
                             ref = v;
                             return true;
                         }});
            t.back().choices = allowed;
            stored(ref);
        };
        boolean("centerCursor", options.centerCursor);
        boolean("mouseWheelHotbar", options.mouseWheelHotbar);
        boolean("clouds", options.clouds);
        boolean("nametagBackground", options.nametagBackground);
        boolean("nametagShadow", options.nametagShadow);
        boolean("customSkies", options.customSkies);
        boolean("bedrockAnimations", options.bedrockAnimations);
        boolean("shadowEntities", options.shadowEntities);
        boolean("jumpTilt", options.jumpTilt);
        boolean("cullInnerLeaves", options.cullInnerLeaves);
        boolean("forceUnicode", options.forceUnicode);
        boolean("packParticles", options.packParticles);
        boolean("skins3d", options.skins3d);
        boolean("paperDoll", options.paperDoll);
        boolean("paperDollAlways", options.paperDollAlways);
        boolean("padInvertY", options.padInvertY);
        boolean("padVibration", options.padVibration);
        boolean("padHideCursor", options.padHideCursor);
        boolean("touchDpad", options.touchDpad);
        boolean("touchAutoSprint", options.touchAutoSprint);
        boolean("touchFloatingStick", options.touchFloatingStick);
        boolean("touchDebugButtons", options.touchDebugButtons);
        boolean("touchLeftHanded", options.touchLeftHanded);
        boolean("touchInvertY", options.touchInvertY);
        boolean("touchCircle", options.touchCircle);
        boolean("hudPreferences.showFps", options.hudPreferences.showFps);
        boolean("hudPreferences.showHardware", options.hudPreferences.showHardware);
        boolean("hudPreferences.highContrast", options.hudPreferences.highContrast);
        boolean("hudPreferences.textBackground", options.hudPreferences.textBackground);
        boolean("hudPreferences.reduceMotion", options.hudPreferences.reduceMotion);
        boolean("sound.directional", options.sound.directional);
        boolean("sound.subtitles", options.sound.subtitles);
        boolean("sound.muteUnfocused", options.sound.muteUnfocused);
        boolean("chat.bottom", options.chat.bottom);
        boolean("hand.show", options.hand.show);
        boolean("hand.viewBobbing", options.hand.viewBobbing);
        boolean("hand.bobCamera", options.hand.bobCamera);
        boolean("hand.bobHand", options.hand.bobHand);
        boolean("hand.swing", options.hand.swing);
        boolean("hand.equipAnimation", options.hand.equipAnimation);
        boolean("hand.sway", options.hand.sway);
        boolean("hand.leftHanded", options.hand.leftHanded);
        boolean("hand.showOffhand", options.hand.showOffhand);
        boolean("hand.bedrockRig", options.hand.bedrockRig);
        boolean("hand.attachables", options.hand.attachables);
        boolean("zoom.resetOnPress", options.zoom.resetOnPress);
        boolean("zoom.cinematic", options.zoom.cinematic);
        boolean("zoom.scaleSensitivity", options.zoom.scaleSensitivity);
        boolean("zoom.hideHand", options.zoom.hideHand);
        integer("hudPreferences.notificationSeconds", options.hudPreferences.notificationSeconds, 2, 15);
        integer("hudPreferences.opacity", options.hudPreferences.opacity, 0, 100);
        integer("hudPreferences.backgroundOpacity", options.hudPreferences.backgroundOpacity, 0, 100);
        integer("upscaleSharpness", options.upscaleSharpness, 0, 100);
        integer("renderResolution", options.renderResolution, 25, 100);
        integer("backgroundFps", options.backgroundFps, 0, 240);
        integer("upscaleTargetFps", options.upscaleTargetFps, 0, 360);
        integer("shadowDistance", options.shadowDistance, 0, 256);
        integer("shadowQuality", options.shadowQuality, 0, 4);
        integer("particleAmount", options.particleAmount, 0, 200);
        real("glintSpeed", options.glintSpeed, 0.0f, 1.0f);
        real("glintStrength", options.glintStrength, 0.0f, 1.0f);
        real("bloom", options.bloom, 0.0f, 1.0f);
        real("chat.textOpacity", options.chat.textOpacity, 0.0f, 1.0f);
        real("chat.backgroundOpacity", options.chat.backgroundOpacity, 0.0f, 1.0f);
        real("chat.lineSpacing", options.chat.lineSpacing, 0.0f, 1.0f);
        real("sound.master", options.sound.master, 0.0f, 1.0f);
        real("sound.music", options.sound.music, 0.0f, 1.0f);
        real("sound.record", options.sound.record, 0.0f, 1.0f);
        real("sound.weather", options.sound.weather, 0.0f, 1.0f);
        real("sound.block", options.sound.block, 0.0f, 1.0f);
        real("sound.hostile", options.sound.hostile, 0.0f, 1.0f);
        real("sound.neutral", options.sound.neutral, 0.0f, 1.0f);
        real("sound.player", options.sound.player, 0.0f, 1.0f);
        real("sound.ambient", options.sound.ambient, 0.0f, 1.0f);
        real("sound.voice", options.sound.voice, 0.0f, 1.0f);
        real("paperDollScale", options.paperDollScale, 0.5f, 2.5f);
        real("chat.scale", options.chat.scale, 0.0f, kChatMaxScale);
        real("chat.width", options.chat.width, 0.0f, kChatMaxWidth);
        real("chat.focusedHeight", options.chat.focusedHeight, 0.0f, kChatMaxHeight);
        real("chat.unfocusedHeight", options.chat.unfocusedHeight, 0.0f, kChatMaxHeight);
        real("hand.bobStrength", options.hand.bobStrength, 0.0f, 3.0f);
        real("hand.swingSpeed", options.hand.swingSpeed, 0.1f, 5.0f);
        real("hand.scale", options.hand.scale, 0.25f, 2.0f);
        real("hand.armScale", options.hand.armScale, 0.1f, 4.0f);
        real("hand.itemScale", options.hand.itemScale, 0.1f, 4.0f);
        real("padSensitivity", options.padSensitivity, Options::kMinPadSensitivity,
             Options::kMaxPadSensitivity);
        real("touchSensitivity", options.touchSensitivity, Options::kMinTouchSensitivity,
             Options::kMaxTouchSensitivity);
        real("zoom.inSeconds", options.zoom.inSeconds, 0.0f, 5.0f);
        real("zoom.outSeconds", options.zoom.outSeconds, 0.0f, 5.0f);
        real("zoom.smoothing", options.zoom.smoothing, 0.0f, 100.0f);
        real("zoom.scrollStep", options.zoom.scrollStep, 0.0f, 0.9f);
        real("zoom.level", options.zoom.level, options.zoom.minLevel, options.zoom.maxLevel);
        real("padDeadzone", options.padDeadzone, 0.0f, 0.6f);
        real("padCursorSensitivity", options.padCursorSensitivity, 0.0f, Options::kMaxPadCursorSensitivity);
        real("touchScale", options.touchScale, 0.5f, 1.8f);
        real("touchOpacity", options.touchOpacity, 0.2f, 1.0f);
        real("touchCircleSize", options.touchCircleSize, 0.3f, 3.0f);
        real("touchHoldDelay", options.touchHoldDelay, 0.1f, 1.0f);
        real("touchDpadGap", options.touchDpadGap, 0.0f, 0.5f);
        choice("attackIndicator", options.attackIndicator, {"off", "crosshair", "hotbar"});
        integer("maxFps", options.maxFps, 0, platform::kOs == platform::Os::Android ? 300 : 260);
        boolean("vsync", options.vsync);
        integer("renderDistance", options.renderDistance, 2, platform::RenderDistanceLimit(256));
        real("fov", options.fov, 30.0f, 110.0f);
        real("gamma", options.gamma, 0.0f, 1.0f);
        real("mouseSensitivity", options.mouseSensitivity, 0.0f, 1.0f);
        boolean("invertMouse", options.invertMouse);
        boolean("fancyGraphics", options.fancyGraphics);
        integer("cloudRange", options.cloudRange, 0, 512);
        t.push_back({"guiScale",
                     [&options] {
                         return options.GuiScaleText();
                     },
                     [&options](const std::string& v) {
                         char* end = nullptr;
                         const float scale = std::strtof(v.c_str(), &end);
                         if (end != v.data() + v.size() || v.empty() || !std::isfinite(scale))
                             return false;
                         options.SetGuiScale(scale);
                         return true;
                     }});
        t.back().Range(abi::SettingKind::Number, 0, Options::kMaxGuiScale, 0.0);
        t.back().own = [&options] {
            return std::any(std::pair(options.guiScale, options.guiScaleExact));
        };
        t.back().put = [&options](const std::any& value) {
            std::tie(options.guiScale, options.guiScaleExact) =
                std::any_cast<const std::pair<int, float>&>(value);
        };
        boolean("shadows", options.shadows);
        boolean("fovEffects", options.fovEffects);
        real("motionBlur", options.motionBlur, 0.0f, 1.0f);
        integer("damageTilt", options.damageTilt, 0, 100);
        boolean("entityDamageTint", options.entityDamageTint);
        boolean("thirdPersonCrosshair", options.thirdPersonCrosshair);
        boolean("thirdPersonNametag", options.thirdPersonNametag);
        integer("menuBlur", options.menuBlur, 0, 10);
        boolean("betterGrass", options.ActiveBetterGrass());
        boolean("showHud", options.showHud);
        choice("glass", options.glass, {"normal", "connected", "connectedClear", "clear"});
        choice("dynamicLights", options.dynamicLights, {"off", "fast", "fancy"});
        choice("upscaler", options.upscaler, {"off", "bilinear", "bicubic", "fsr1", "temporal", "taa"});
        t.push_back({"antiAliasing",
                     [&options] {
                         return std::to_string(options.antiAliasing);
                     },
                     [&options](const std::string& v) {
                         const int quality = antialiasing::Parse(v);
                         if (quality < 0)
                             return false;
                         options.antiAliasing = quality;
                         return true;
                     }});
        t.back().Range(abi::SettingKind::Integer, 0, 16, 0.0);
        t.back().choices = {"0", "1", "2", "4", "8", "16"};
        stored(options.antiAliasing);
        choice("sprintMode", options.sprintMode, {"hold", "toggle"});
        choice("sneakMode", options.sneakMode, {"hold", "toggle"});
        choice("capePhysics", options.capePhysics, {"off", "noshoulder", "shoulder"});
        t.push_back({"renderer",
                     [&options] {
                         return options.renderer;
                     },
                     nullptr});
        t.push_back({"language",
                     [&options] {
                         return options.language;
                     },
                     [&options](const std::string& v) {
                         if (v.empty() || v.size() > 16)
                             return false;
                         options.language = v;
                         return true;
                     }});
        stored(options.language);
        t.push_back({"playerName",
                     [&options] {
                         return options.playerName;
                     },
                     nullptr});
        t.push_back({"server",
                     [&options] {
                         return options.server;
                     },
                     nullptr});
        t.push_back({"texturePack",
                     [&options] {
                         return options.texturePack;
                     },
                     nullptr});
        t.push_back({"shaderPack",
                     [&options] {
                         return options.shaderPack;
                     },
                     nullptr});
        if (!requested.empty() && !requested.starts_with("shader."))
            return t;
        for (const ShaderSetting& st : ShaderPack::Instance().Settings()) {
            t.push_back({"shader." + st.id,
                         [&options, st] {
                             const auto found = options.shaderSettings.find(st.id);
                             const double v = found == options.shaderSettings.end() ? st.def : found->second;
                             return std::to_string(v);
                         },
                         [&options, st](const std::string& v) {
                             char* end = nullptr;
                             const double d = std::strtod(v.c_str(), &end);
                             if (end != v.data() + v.size() || v.empty() || !std::isfinite(d))
                                 return false;
                             options.shaderSettings[st.id] = std::clamp(d, st.min, st.max);
                             return true;
                         }});
            t.back().Range(abi::SettingKind::Number, st.min, st.max, 0.0);
            t.back().own = [&options, st] {
                const auto found = options.shaderSettings.find(st.id);
                return std::any(found == options.shaderSettings.end() ? std::optional<double>()
                                                                      : std::optional(found->second));
            };
            t.back().put = [&options, st](const std::any& value) {
                if (const auto& number = std::any_cast<const std::optional<double>&>(value))
                    options.shaderSettings[st.id] = *number;
                else
                    options.shaderSettings.erase(st.id);
            };
        }
        return t;
    }

    std::string OptionLabel(std::string_view key) {
        const size_t dot = key.rfind('.');
        if (dot != std::string_view::npos)
            key.remove_prefix(dot + 1);
        std::string label;
        for (const char c : key) {
            const bool upper = c >= 'A' && c <= 'Z';
            if (label.empty())
                label += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
            else if (c == '_' || c == '-')
                label += ' ';
            else {
                if (upper && label.back() >= 'a' && label.back() <= 'z')
                    label += ' ';
                label += c;
            }
        }
        return label;
    }

    bool OptionOverrides::Show(OptionAccess& option, Entry& entry) {
        if (option.get() != entry.shown)
            return false;
        while (!entry.layers.empty()) {
            if (option.set(entry.layers.back().value)) {
                entry.shown = option.get();
                return true;
            }
            entry.layers.pop_back();
        }
        option.put(entry.own);
        return false;
    }

    abi::Status OptionOverrides::Set(Options& options, const std::string& plugin, const std::string& key,
                                     const std::string& value, TimePoint until) {
        auto table = OptionTable(options, key);
        const auto option = std::ranges::find(table, key, &OptionAccess::key);
        if (option == table.end())
            return abi::Status::NotFound;
        if (!option->set || !option->put)
            return abi::Status::Denied;
        auto found = entries.find(key);
        if (found != entries.end() && option->get() != found->second.shown) {
            entries.erase(found);
            found = entries.end();
        }
        if (value.empty()) {
            if (found == entries.end())
                return abi::Status::Ok;
            std::erase_if(found->second.layers, [&](const Layer& layer) {
                return layer.plugin == plugin;
            });
            if (!Show(*option, found->second))
                entries.erase(found);
            return abi::Status::Ok;
        }
        const std::any before = option->own();
        if (!option->set(value))
            return abi::Status::BadArguments;
        if (found == entries.end())
            found = entries.emplace(key, Entry{before, {}, {}}).first;
        Entry& entry = found->second;
        entry.shown = option->get();
        std::erase_if(entry.layers, [&](const Layer& layer) {
            return layer.plugin == plugin;
        });
        entry.layers.push_back({plugin, value, until});
        return abi::Status::Ok;
    }

    template <class Gone> void OptionOverrides::Remove(Options& options, Gone&& gone) {
        std::erase_if(entries, [&](auto& item) {
            auto& [key, entry] = item;
            const size_t count = std::erase_if(entry.layers, gone);
            auto table = OptionTable(options, key);
            const auto option = std::ranges::find(table, key, &OptionAccess::key);
            // The settings of a shader pack go with the pack.
            if (option == table.end())
                return true;
            if (!count)
                return option->get() != entry.shown;
            return !Show(*option, entry);
        });
    }

    void OptionOverrides::Drop(Options& options, const std::string& plugin) {
        Remove(options, [&](const Layer& layer) {
            return layer.plugin == plugin;
        });
    }

    void OptionOverrides::Expire(Options& options, TimePoint now) {
        Remove(options, [&](const Layer& layer) {
            return layer.until <= now;
        });
    }

    void OptionOverrides::RestoreOwn(Options& copy) const {
        for (const auto& [key, entry] : entries)
            for (const OptionAccess& option : OptionTable(copy, key))
                if (option.key == key && option.get() == entry.shown)
                    option.put(entry.own);
    }
}
