#include "client/systems/resources/PackPriority.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/config/LookSpeed.hpp"
#include "client/systems/config/RenderResolution.hpp"
#include "client/systems/config/AntiAliasing.hpp"
#include "util/Paths.hpp"
#include "util/AndroidDataPath.hpp"
#include "util/Platform.hpp"
#include <SDL3/SDL_locale.h>

#include <algorithm>
#include <cctype>
#include <string_view>
#include <cmath>
#include <filesystem>
#include <fstream>
#include "util/Json.hpp"
#include "util/FileIo.hpp"
#include "util/Strings.hpp"

#include <map>
#include <mutex>

namespace perlin {
    namespace {
        // The game language closest to the operating system's preferred languages, for a first start
        // with no language saved yet.
        std::string SystemLanguage() {
            static const char* const kLanguages[] = {
                "en_US", "en_GB", "de_DE", "es_ES", "es_MX", "fr_FR", "fr_CA", "it_IT", "ja_JP", "ko_KR",
                "pt_BR", "pt_PT", "ru_RU", "zh_CN", "zh_TW", "nl_NL", "bg_BG", "cs_CZ", "da_DK", "el_GR",
                "fi_FI", "hu_HU", "id_ID", "nb_NO", "pl_PL", "sk_SK", "sv_SE", "tr_TR", "uk_UA"};
            int count = 0;
            SDL_Locale** locales = SDL_GetPreferredLocales(&count);
            std::string found;
            for (int i = 0; locales && i < count && found.empty(); i++) {
                if (!locales[i] || !locales[i]->language)
                    continue;
                std::string language = locales[i]->language;
                for (char& c : language)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (language == "nn" || language == "no")
                    language = "nb";
                std::string country = locales[i]->country ? locales[i]->country : "";
                for (char& c : country)
                    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                // Chinese without a country: simplified unless the script says otherwise.
                if (language == "zh" && country.empty())
                    country = "CN";
                if (language == "zh" && (country == "HK" || country == "MO"))
                    country = "TW";
                for (const char* l : kLanguages)
                    if (language + "_" + country == l)
                        found = l;
                if (found.empty())
                    for (const char* l : kLanguages)
                        if (std::string_view(l).substr(0, 2) == language) {
                            found = l;
                            break;
                        }
            }
            SDL_free(locales);
            return found.empty() ? std::string("en_US") : found;
        }
    }

    namespace {
        constexpr int kOptionsVersion = 10;

        // Version 7 moved four buttons to where the game has them. A player who moved one keeps them all.
        void TakeNewPadDefaults(KeyBindings& bindings) {
            const auto of = [&](Action action) -> Binding& {
                return bindings[static_cast<size_t>(action)];
            };
            if (of(Action::Drop) != Binding::PadButton(Pad::X) ||
                of(Action::SwapOffhand) != Binding::PadButton(Pad::DpadDown) ||
                of(Action::Command) != Binding::PadButton(Pad::DpadLeft) || of(Action::Emotes) != Binding{})
                return;
            const KeyBindings defaults = DefaultPadBindings();
            for (const Action action : {Action::Drop, Action::SwapOffhand, Action::Command, Action::Emotes})
                of(action) = defaults[static_cast<size_t>(action)];
        }
    }
    namespace stored {
        // Keep wardrobe additions below Glaze's aggregate member limit.
        struct LegacyWardrobe {
            std::vector<std::string> wardrobeFavorites;
            std::map<std::string, bool> wardrobeAuto;
        };
        struct WardrobePreferences {
            std::map<std::string, std::string> names;
            std::vector<std::string> favorites;
            std::map<std::string, bool> autoModels;
        };
        // The same object in the file. One struct can have no more than 128 members for Glaze.
        struct StoredExtra {
            bool fog = true;
            bool borderlessFullscreen = false;
            bool backgroundMusic = false;
            bool providerElytra = true;
            std::string javaCapeProvider = "vanilla";
            int androidThermalThreshold = 0;
            int androidThermalFps = 45;
            motion::Settings uiMotion{};
            float touchSensitivity = 1.0f;
            float touchScale = 1.0f;
            float touchOpacity = 0.85f;
            bool touchDpad = true;
            bool touchAutoSprint = true;
            bool touchFloatingStick = false;
            int touchInteraction = 0;
            float touchCircleSize = 1.0f;
            float touchHoldDelay = 0.4f;
            float touchDpadGap = 0.12f;
            bool touchDebugButtons = true;
            bool touchLeftHanded = false;
            bool touchInvertY = false;
            bool touchCircle = true;
            SafeArea safeArea{};
            std::map<std::string, TouchPlace> touchLayout{};
            float mouseLook = 0.0f;
            float mouseLookFor = 0.0f;
        };
        struct Stored {
            int maxFps = Options::kDefaultFpsCap;
            bool vsync = Options::kDefaultVsync;
            bool eulaAccepted = false;
            int renderDistance = 0;
            float fov = 0;
            float gamma = 0;
            std::string shaderPack;
            float mouseSensitivity = 0;
            bool invertMouse = false;
            std::string server;
            std::string playerName;
            std::string resourcePackDir;
            std::string bedrockSamplesDir;
            std::string graphics = "fancy";
            int cloudRange = 128;
            bool rgss = false;
            bool fovEffects = true;
            float motionBlur = 0.0f;
            bool thirdPersonCrosshair = false;
            std::string glass = "normal";
            bool thirdPersonNametag = false;
            int damageTilt = 100;
            bool entityDamageTint = true;
            std::string texturePack;
            bool shadows = true;
            int heldLight = 0;
            int shadowDistance = 0;
            ZoomSettings zoom;
            int version = 0;
            std::map<std::string, std::string> keys;
            std::string skin;
            std::string cape;
            bool slimArms = false;
            bool onlineLogin = false;
            HandSettings hand;
            int guiScale = 0;
            float guiScaleExact = 0.0f;
            SoundSettings sound;
            std::string language; // empty: the system language
            std::string dynamicLights = "off";
            int menuBlur = 5;
            std::string sprintMode = "hold";
            std::string sneakMode = "hold";
            std::vector<std::string> texturePacks;
            std::vector<std::string> disabledMods;
            std::vector<std::string> approvedMods;
            std::vector<std::string> favoriteMods;
            bool hotReload = true;
            bool betterGrass = false;
            bool cullInnerLeaves = false;
            bool skins3d = false;
            bool paperDoll = false;
            bool paperDollAlways = false;
            std::string upscaler = "off";
            std::string upscaleQuality = "quality";
            int upscaleSharpness = 50;
            int upscaleCustom = 70;
            int upscaleTargetFps = 0;
            std::string frameGen = "off";
            SkinParts skinParts;
            std::map<std::string, bool> skinSlim;
            std::map<std::string, double> shaderSettings;
            int shadowQuality = 2;
            bool shadowEntities = true;
            float bloom = 0.5f;
            std::string renderer = "auto";
            std::string capePhysics = "off";
            DeveloperSettings developer{};
            bool webTuned = false;
            std::map<std::string, std::string> padKeys{};
            std::map<std::string, std::vector<std::string>> alternateKeys{};
            float padSensitivity = 1.0f;
            float padDeadzone = 0.15f;
            bool padInvertY = false;
            bool padVibration = true;
            bool padHideCursor = false;
            float padCursorSensitivity = 1.0f;
            int mobileTune = 0;
            bool fullscreen = false;
            bool centerCursor = false;
            bool autoUpdate = true;
            bool versionMismatchNoAsk = false;
            bool sendCrashReports = false;
            report::Sharing reportSharing{};
            bool discordPresence = true;
            bool discordShowServer = true;
            bool discordJoin = true;
            bool nametagBackground = true;
            bool nametagShadow = false;
            bool actionBarBackground = false;
            bool betterUiAnimations = false;
            bool customSkies = true;
            std::string renderingStyle = "java";
            bool bedrockBetterGrass = false;
            bool clouds = true;
            bool perlinBadges = true;
            bool showPerlinBadge = true;
            int backgroundFps = 30;
            ChatSettings chat{};
            float paperDollScale = 1.0f;
            float glintSpeed = 1.0f, glintStrength = 1.0f;
            bool mouseWheelHotbar = true;
            bool upscalerUserSelected = false;
            int antiAliasing = -1; // absent in older options files
            bool joinOlderServers = true;
            bool androidAdaptive = true;
            int renderResolution = -1; // migrate the old upscaler-only scale
            bool jumpTilt = false;
            unsigned hiddenParticleKinds = 0;
            HudPreferences hudPreferences{};
            bool forceUnicode = false;
            int particleAmount = 100;
            particle::Rates particleRates = particle::NormalRates();
            bool packParticles = true;
            display::FullscreenMode fullscreenMode{};
            bool bedrockAnimations = false;
            bool betaAnimations = false;
            bool betaTextures = true;
            bool streamingMemoryGuard = true;
            bool betaStyleAnimations = true;
            bool useBetaVisuals = true;
            std::string attackIndicator = "crosshair";
            std::vector<std::string> emoteSlots{"wave"};
            std::map<std::string, std::map<std::string, double>> inactiveShaderSettings{};
            WardrobePreferences wardrobe{};
            float paperDollX = 0.f, paperDollY = 0.f;
            float hotbarScale = 1.f;
        };
    }

    using stored::Stored;
    using stored::StoredExtra;

    namespace {
        std::mutex settingsMutex;

        std::string SettingsPath() {
            return paths::DataDir() + "/options.json";
        }
    }

    namespace {
        [[maybe_unused]] void TuneForWeb(Options& o) {
            o.renderDistance = 6;
            o.shadows = false;
            o.shadowQuality = 0;
            o.shadowEntities = false;
            o.bloom = 0.0f;
            o.motionBlur = 0.0f;
            o.rgss = false;
            o.fancyGraphics = false;
            o.cloudRange = 32;
            o.menuBlur = 0;
            o.dynamicLights = "off";
            o.webTuned = true;
        }

        [[maybe_unused]] void TuneForMobile(Options& o) {
            o.renderDistance = 8;
            o.maxFps = 0;
            o.shadows = false;
            o.shadowQuality = 1;
            o.shadowEntities = false;
            o.bloom = 0.0f;
            o.motionBlur = 0.0f;
            o.rgss = false;
            o.cloudRange = 64;
            o.menuBlur = 0;
            o.dynamicLights = "off";
            if (!o.upscalerUserSelected)
                o.upscaler = "off";
            o.mobileTune = 5;
            o.webTuned = true;
        }
    }

    namespace {
        Options PlatformDefaults() {
            Options o;
#ifdef __EMSCRIPTEN__
            TuneForWeb(o);
#elif defined(PERLIN_MOBILE)
            TuneForMobile(o);
#endif
            const std::string dir = paths::DataDir();
            o.resourcePackDir = dir + "/resourcepacks";
            o.bedrockSamplesDir = dir + "/bedrock-samples";
            return o;
        }
    }

    namespace {
        constexpr float kPadDegreesPerSecond = 170.0f;
    }

    void Options::SetGuiScale(float scale) {
        guiScaleExact = 0.0f;
        guiScale = 0;
        if (!(scale > 0.0f))
            return;
        scale = std::clamp(scale, kMinGuiScale, kMaxGuiScale);
        guiScale = std::max(1, static_cast<int>(std::lround(scale)));
        if (scale != std::round(scale))
            guiScaleExact = scale;
    }

    std::string Options::GuiScaleText() const {
        if (guiScaleExact <= 0.0f)
            return std::to_string(guiScale);
        const auto hundredths = std::lround(guiScaleExact * 100.0f);
        std::string text = str::Cat(hundredths / 100, ".", hundredths / 10 % 10, hundredths % 10);
        if (text.back() == '0')
            text.pop_back();
        return text;
    }

    float Options::MouseSlider(float windowWidth) const {
        if (mouseLookFor > 0.0f && std::fabs(mouseLookFor - mouseSensitivity) < 1e-5f)
            return mouseLook;
        return look::MouseSlider(mouseSensitivity, std::max(windowWidth, 1.0f));
    }

    void Options::SetMouseSlider(float slider) {
        mouseLook = slider;
        mouseSensitivity = mouseLookFor = look::JavaMouseStep(slider);
    }

    float Options::PadSlider() const {
        return look::StickSlider(padSensitivity * kPadDegreesPerSecond);
    }

    void Options::SetPadSlider(float slider) {
        padSensitivity = look::StickSpeed(slider) / kPadDegreesPerSecond;
    }

    Options Options::Load() {
        paths::EnsureDir(paths::DataDir());
        {
            std::lock_guard lock(settingsMutex);
            for (const auto& path : {SettingsPath(), SettingsPath() + ".tmp"}) {
                std::string text;
                if (!file::Read(path, text))
                    continue;
                if (auto loaded = FromJson(text))
                    return std::move(*loaded);
            }
        }
        Options o = PlatformDefaults();
        o.language = SystemLanguage();
        return o;
    }

    std::optional<Options> Options::FromJson(const std::string& text) {
        if (text.empty())
            return std::nullopt;
        Options o = PlatformDefaults();
        [[maybe_unused]] const std::string dir = paths::DataDir();

        o.language.clear(); // a settings file without a language takes the system's
        Stored stored{o.maxFps,
                      o.vsync,
                      o.eulaAccepted,
                      o.renderDistance,
                      o.fov,
                      o.gamma,
                      o.shaderPack,
                      o.mouseSensitivity,
                      o.invertMouse,
                      o.server,
                      o.playerName,
                      o.resourcePackDir,
                      o.bedrockSamplesDir,
                      "fancy",
                      o.cloudRange,
                      o.rgss,
                      o.fovEffects,
                      o.motionBlur,
                      o.thirdPersonCrosshair,
                      o.glass,
                      o.thirdPersonNametag,
                      o.damageTilt,
                      o.entityDamageTint,
                      o.texturePack,
                      o.shadows,
                      o.heldLight,
                      o.shadowDistance,
                      o.zoom,
                      0,
                      {},
                      o.skin,
                      o.cape,
                      o.slimArms,
                      o.onlineLogin,
                      o.hand,
                      o.guiScale,
                      o.guiScaleExact,
                      o.sound,
                      o.language,
                      o.dynamicLights,
                      o.menuBlur,
                      o.sprintMode,
                      o.sneakMode,
                      o.texturePacks,
                      o.disabledMods,
                      o.approvedMods,
                      o.favoriteMods,
                      o.hotReload,
                      o.betterGrass,
                      o.cullInnerLeaves,
                      o.skins3d,
                      o.paperDoll,
                      o.paperDollAlways,
                      o.upscaler,
                      o.upscaleQuality,
                      o.upscaleSharpness,
                      o.renderResolution,
                      o.upscaleTargetFps,
                      o.frameGen,
                      o.skinParts,
                      o.skinSlim,
                      o.shaderSettings,
                      o.shadowQuality,
                      o.shadowEntities,
                      o.bloom,
                      o.renderer,
                      o.capePhysics,
                      o.developer};
        StoredExtra extra;
        if (glz::read<glz::opts{.error_on_unknown_keys = false}>(stored, text) ||
            glz::read<glz::opts{.error_on_unknown_keys = false}>(extra, text))
            return std::nullopt;
        if (text.find("\"wardrobeFavorites\"") != std::string::npos ||
            text.find("\"wardrobeAuto\"") != std::string::npos) {
            stored::LegacyWardrobe legacy;
            if (!glz::read<glz::opts{.error_on_unknown_keys = false}>(legacy, text)) {
                stored.wardrobe.favorites = std::move(legacy.wardrobeFavorites);
                stored.wardrobe.autoModels = std::move(legacy.wardrobeAuto);
            }
        }

        o.maxFps = stored.maxFps;
        o.vsync = stored.vsync;
        o.eulaAccepted = stored.eulaAccepted;
        o.renderDistance = std::clamp(stored.renderDistance, 2, platform::RenderDistanceLimit(128));
        o.fov = std::clamp(stored.fov, 30.0f, 110.0f);
        o.gamma = std::clamp(stored.gamma, 0.0f, 1.0f);
        o.shaderPack = stored.shaderPack;
        o.mouseSensitivity = std::clamp(stored.mouseSensitivity, kMinMouseSensitivity, 2.0f);
        o.mouseLook =
            std::isfinite(extra.mouseLook) ? std::clamp(extra.mouseLook, 0.0f, look::kFastest) : 0.0f;
        o.mouseLookFor = std::isfinite(extra.mouseLookFor) ? extra.mouseLookFor : 0.0f;
        o.invertMouse = stored.invertMouse;
        o.mouseWheelHotbar = stored.mouseWheelHotbar;
        o.server = stored.server;
        o.playerName = stored.playerName;
        o.skin = stored.skin;
        o.cape = stored.cape;
        o.slimArms = stored.slimArms;
        o.onlineLogin = stored.onlineLogin;
#ifndef PERLIN_MOBILE
        o.resourcePackDir = stored.resourcePackDir;
        o.bedrockSamplesDir = stored.bedrockSamplesDir;
#endif
        o.fog = extra.fog;
        o.fancyGraphics = stored.graphics != "fast";
        o.cloudRange = std::clamp(stored.cloudRange, 2, 128);
        o.rgss = false; // migrate the old supersampling toggle to independent edge AA
        o.antiAliasing = antialiasing::FromStored(stored.antiAliasing, stored.rgss);
        o.fovEffects = stored.fovEffects;
        o.motionBlur = std::clamp(stored.motionBlur, 0.0f, 1.0f);
        o.thirdPersonCrosshair = stored.thirdPersonCrosshair;
        o.glass = (stored.glass == "connected" || stored.glass == "connectedClear" || stored.glass == "clear")
                      ? stored.glass
                      : std::string("normal");
        o.thirdPersonNametag = stored.thirdPersonNametag;
        o.damageTilt = std::clamp(stored.damageTilt, 0, 100);
        o.entityDamageTint = stored.entityDamageTint;
        o.texturePack = stored.texturePack;
        o.texturePacks = stored.texturePacks;
        if (o.texturePacks.empty() && !stored.texturePack.empty())
            o.texturePacks.push_back(stored.texturePack);
        programmerart::PinLast(o.texturePacks);
        o.disabledMods = stored.disabledMods;
        o.approvedMods = stored.approvedMods;
        o.favoriteMods = stored.favoriteMods;
        o.hotReload = stored.hotReload;
        o.betterGrass = stored.betterGrass;
        o.cullInnerLeaves = stored.cullInnerLeaves;
        o.skins3d = stored.skins3d;
        o.emotePages = emotes::LoadPages(stored.emoteSlots);
        o.paperDoll = stored.paperDoll;
        o.paperDollAlways = stored.paperDollAlways;
        o.androidAdaptive = stored.androidAdaptive;
        o.upscalerUserSelected = stored.upscalerUserSelected;
        o.upscaler = o.upscalerUserSelected ? stored.upscaler : "off";
        o.upscaleQuality = stored.upscaleQuality;
        o.upscaleSharpness = std::clamp(stored.upscaleSharpness, 0, 100);
        o.renderResolution =
            resolution::FromStored(stored.renderResolution, stored.upscaleCustom, o.upscaler != "off");
        o.jumpTilt = stored.jumpTilt;
        o.hudPreferences = stored.hudPreferences;
        o.hudPreferences.notificationSeconds = std::clamp(o.hudPreferences.notificationSeconds, 2, 15);
        o.hudPreferences.opacity = std::clamp(o.hudPreferences.opacity, 0, 100);
        o.hudPreferences.backgroundOpacity = std::clamp(o.hudPreferences.backgroundOpacity, 0, 100);
        o.forceUnicode = stored.forceUnicode;
        o.particleAmount = std::clamp(stored.particleAmount, 0, 200);
        for (size_t i = 0; i < o.particleRates.size(); ++i)
            o.particleRates[i] =
                (stored.hiddenParticleKinds & (1u << i)) ? 0 : std::clamp(stored.particleRates[i], 0, 200);
        o.packParticles = stored.packParticles;
        o.upscaleTargetFps = std::clamp(stored.upscaleTargetFps, 0, 360);
        if (o.upscaler == "taa") {
            o.upscaler = "temporal";
            if (stored.renderResolution < 0)
                o.renderResolution = 100;
            o.upscaleSharpness = 0;
            o.upscaleTargetFps = 0;
        }
        if (o.upscaler != "off" && o.upscaler != "bilinear" && o.upscaler != "bicubic" &&
            o.upscaler != "fsr1" && o.upscaler != "temporal")
            o.upscaler = "off";
        o.frameGen = stored.frameGen == "2x" || stored.frameGen == "3x" || stored.frameGen == "4x"
                         ? stored.frameGen
                         : "off";
        o.skinParts = stored.skinParts;
        o.skinSlim = stored.skinSlim;
#ifdef PERLIN_MOBILE
#ifdef PERLIN_IOS
        const auto relocate = paths::RelocateIosDataPath;
#else
        const auto relocate = paths::RelocateAndroidDataPath;
#endif
        o.skin = relocate(o.skin, dir);
        o.cape = relocate(o.cape, dir);
        o.skinSlim.clear();
        for (const auto& [path, slim] : stored.skinSlim)
            o.skinSlim[relocate(path, dir)] = slim;
#endif
        o.shaderSettings = stored.shaderSettings;
        o.inactiveShaderSettings = stored.inactiveShaderSettings;
        o.wardrobeNames = stored.wardrobe.names;
        o.wardrobeFavorites = stored.wardrobe.favorites;
        o.wardrobeAuto = stored.wardrobe.autoModels;
        o.shadowQuality = std::clamp(stored.shadowQuality, 0, 4);
        o.shadowEntities = stored.shadowEntities;
        o.bloom = std::clamp(stored.bloom, 0.0f, 1.0f);
        o.shadows = stored.shadows;
        o.heldLight = std::clamp(stored.heldLight, 0, 15);
        o.shadowDistance = std::clamp(stored.shadowDistance, 0, 256);
        o.hand = stored.hand;
        o.hand.bobStrength = std::clamp(o.hand.bobStrength, 0.0f, 3.0f);
        o.hand.swingSpeed = std::clamp(o.hand.swingSpeed, 0.1f, 5.0f);
        o.hand.scale = std::clamp(o.hand.scale, 0.25f, 2.0f);
        o.hand.armScale = std::clamp(o.hand.armScale, 0.1f, 4.0f);
        o.hand.itemScale = std::clamp(o.hand.itemScale, 0.1f, 4.0f);
        o.guiScale = std::clamp(stored.guiScale, 0, 16);
        if (std::isfinite(stored.guiScaleExact) && stored.guiScaleExact > 0.0f)
            o.SetGuiScale(stored.guiScaleExact);
        o.sound = stored.sound;
        o.menuBlur = std::clamp(stored.menuBlur, 0, 10);
        o.developer = stored.developer;
        o.developer.statsSeconds = std::clamp(o.developer.statsSeconds, 1, 300);
        o.renderer = stored.renderer == "d3d12" || stored.renderer == "d3d11" ||
                             stored.renderer == "vulkan" || stored.renderer == "metal" ||
                             stored.renderer == "webgpu"
#if !defined(_WIN32)
                             || stored.renderer == "gles"
#endif
#if !defined(__APPLE__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
                             || stored.renderer == "opengl" // desktop OpenGL 4.1+ core
#endif
                         ? stored.renderer
                         : std::string("auto");
        if constexpr (platform::kAndroidArm32) {
            if (o.renderer != "auto" && o.renderer != "gles")
                o.renderer = "auto";
        }
        o.capePhysics = stored.capePhysics == "off" || stored.capePhysics == "shoulder" ? stored.capePhysics
                                                                                        : std::string("off");
        o.sprintMode = stored.sprintMode == "toggle" ? "toggle" : "hold";
        o.sneakMode = stored.sneakMode == "toggle" ? "toggle" : "hold";
        o.dynamicLights =
            stored.dynamicLights == "fast" || stored.dynamicLights == "fancy" ? stored.dynamicLights : "off";
        o.language = stored.language.empty() ? SystemLanguage() : stored.language;
        for (float* v :
             {&o.sound.master, &o.sound.music, &o.sound.record, &o.sound.weather, &o.sound.block,
              &o.sound.hostile, &o.sound.neutral, &o.sound.player, &o.sound.ambient, &o.sound.voice})
            *v = std::clamp(*v, 0.0f, 1.0f);
        o.zoom = stored.zoom;
        // Version 8 stopped hiding the hand by default. Older files hold the old default, not a choice.
        if (stored.version < 8)
            o.zoom.hideHand = false;
        o.zoom.inSeconds = std::clamp(o.zoom.inSeconds, 0.0f, 5.0f);
        o.zoom.outSeconds = std::clamp(o.zoom.outSeconds, 0.0f, 5.0f);
        o.zoom.minLevel = std::clamp(o.zoom.minLevel, 0.005f, 1.0f);
        o.zoom.maxLevel = std::clamp(o.zoom.maxLevel, o.zoom.minLevel, 1.0f);
        o.zoom.level = std::clamp(o.zoom.level, o.zoom.minLevel, o.zoom.maxLevel);
        o.zoom.scrollStep = std::clamp(o.zoom.scrollStep, 0.0f, 0.9f);
        o.zoom.smoothing = std::clamp(o.zoom.smoothing, 0.0f, 100.0f);
        if (stored.version < 6) {
            o.betterGrass = Options().betterGrass;
            o.skins3d = Options().skins3d;
            o.capePhysics = Options().capePhysics;
            o.centerCursor = Options().centerCursor;
        }

        for (size_t i = 0; i < kActionCount; i++) {
            const auto it = stored.keys.find(ActionId(static_cast<Action>(i)));
            if (it == stored.keys.end())
                continue;
            const Binding binding = Binding::Parse(it->second);
            if (binding.device != Binding::Device::None || it->second.empty())
                o.keys[i] = binding;
        }
        for (size_t i = 0; i < kActionCount; i++) {
            const auto id = ActionId(static_cast<Action>(i));
            if (auto alt = stored.alternateKeys.find(id); alt != stored.alternateKeys.end()) {
                auto& dest = o.alternateKeys[i];
                for (const auto& name : alt->second) {
                    if (dest.size() >= kMaxAlternates)
                        break;
                    if (name.empty() || name.size() > 128)
                        continue;
                    const auto b = Binding::Parse(name);
                    if (b.device != Binding::Device::None && b.Serialize() == name &&
                        !std::ranges::contains(dest, b))
                        dest.push_back(b);
                }
            }
            const auto it = stored.padKeys.find(ActionId(static_cast<Action>(i)));
            if (it == stored.padKeys.end())
                continue;
            const Binding binding = Binding::Parse(it->second);
            if (binding.device == Binding::Device::Gamepad || it->second.empty())
                o.padKeys[i] = binding;
        }
        if (stored.version < 7)
            TakeNewPadDefaults(o.padKeys);
#ifdef __EMSCRIPTEN__
        if (!stored.webTuned)
            TuneForWeb(o);
        else
            o.webTuned = true;
#elif defined(PERLIN_MOBILE)
        if (!stored.webTuned)
            TuneForMobile(o);
        else
            o.webTuned = true;
        o.mobileTune = stored.mobileTune;
        if (o.mobileTune == 2 || o.mobileTune == 3)
            o.fancyGraphics = true;
        if (o.mobileTune < 5 && o.maxFps == 60)
            o.maxFps = 0;
        o.mobileTune = std::max(o.mobileTune, 5);
#endif
        o.padSensitivity = std::clamp(stored.padSensitivity, kMinPadSensitivity, kMaxPadSensitivity);
        // Version 9 took over the dead zones of the game. Older files hold the old default, not a choice.
        if (stored.version < 9)
            stored.padDeadzone = stored.padDeadzone == 0.15f ? 0.0f : std::max(stored.padDeadzone, 0.01f);
        o.padDeadzone = std::clamp(stored.padDeadzone, 0.0f, 0.6f);
        o.padInvertY = stored.padInvertY;
        o.padVibration = stored.padVibration;
        o.padHideCursor = stored.padHideCursor;
        o.padCursorSensitivity = std::clamp(stored.padCursorSensitivity, 0.0f, kMaxPadCursorSensitivity);
        o.touchSensitivity = std::clamp(extra.touchSensitivity, kMinTouchSensitivity, kMaxTouchSensitivity);
        o.touchScale = std::clamp(extra.touchScale, 0.5f, 1.8f);
        o.touchOpacity = std::clamp(extra.touchOpacity, 0.2f, 1.0f);
        o.safeArea = extra.safeArea.Checked();
        o.touchDpad = extra.touchDpad;
        o.touchAutoSprint = extra.touchAutoSprint;
        o.touchFloatingStick = extra.touchFloatingStick;
        o.touchInteraction = extra.touchInteraction == 1 ? 1 : 0;
        if (extra.touchInteraction == 2)
            o.touchDpad = true;
        o.touchCircleSize =
            std::isfinite(extra.touchCircleSize) ? std::clamp(extra.touchCircleSize, 0.3f, 3.0f) : 1.0f;
        o.touchHoldDelay =
            std::isfinite(extra.touchHoldDelay) ? std::clamp(extra.touchHoldDelay, 0.1f, 1.0f) : 0.4f;
        // Version 10 took the time of the game. Older files hold the old default, not a choice.
        if (stored.version < 10 && o.touchHoldDelay == 0.3f)
            o.touchHoldDelay = 0.4f;
        o.touchDpadGap =
            std::isfinite(extra.touchDpadGap) ? std::clamp(extra.touchDpadGap, 0.0f, 0.5f) : 0.12f;
        o.touchDebugButtons = extra.touchDebugButtons;
        o.touchLeftHanded = extra.touchLeftHanded;
        o.touchInvertY = extra.touchInvertY;
        o.touchCircle = extra.touchCircle;
        o.touchLayout = extra.touchLayout;
        o.borderlessFullscreen = extra.borderlessFullscreen;
        o.backgroundMusic = extra.backgroundMusic;
        o.providerElytra = extra.providerElytra;
        if (extra.javaCapeProvider == "optifine" || extra.javaCapeProvider == "labymod" ||
            extra.javaCapeProvider == "minecraftcapes" || extra.javaCapeProvider == "all")
            o.javaCapeProvider = extra.javaCapeProvider;
        o.fullscreen = stored.fullscreen;
        o.fullscreenMode = display::Normalize(stored.fullscreenMode);
        o.chat = stored.chat;
        for (float* v : {&o.chat.textOpacity, &o.chat.backgroundOpacity, &o.chat.lineSpacing})
            *v = std::isfinite(*v) ? std::clamp(*v, 0.0f, 1.0f) : 0.0f;
        const auto limit = [](float& v, float hi) {
            v = std::isfinite(v) ? std::clamp(v, 0.0f, hi) : 0.0f;
        };
        limit(o.chat.scale, kChatMaxScale);
        limit(o.chat.width, kChatMaxWidth);
        limit(o.chat.focusedHeight, kChatMaxHeight);
        limit(o.chat.unfocusedHeight, kChatMaxHeight);
        o.centerCursor = stored.centerCursor;
        o.autoUpdate = stored.autoUpdate;
        o.versionMismatchNoAsk = stored.versionMismatchNoAsk;
        o.sendCrashReports = stored.sendCrashReports;
        o.reportSharing = stored.reportSharing;
        o.discordPresence = stored.discordPresence;
        o.discordShowServer = stored.discordShowServer;
        o.discordJoin = stored.discordJoin;
        o.nametagBackground = stored.nametagBackground;
        o.nametagShadow = stored.nametagShadow;
        o.actionBarBackground = stored.actionBarBackground;
        o.betterUiAnimations = stored.betterUiAnimations;
        o.uiMotion = extra.uiMotion;
        o.uiMotion.Validate();
        o.androidThermalFps = std::clamp(extra.androidThermalFps, 15, 120);
        o.customSkies = stored.customSkies;
        o.renderingStyle = stored.renderingStyle == "beta-1.7.3" ? "beta-1.7.3"
                           : stored.renderingStyle == "bedrock"  ? "bedrock"
                                                                 : "java";
        o.bedrockBetterGrass = stored.bedrockBetterGrass;
        o.bedrockAnimations = stored.bedrockAnimations;
        o.betaAnimations = stored.betaAnimations;
        o.betaTextures = stored.betaTextures;
        o.streamingMemoryGuard = stored.streamingMemoryGuard;
        o.betaStyleAnimations = stored.betaStyleAnimations;
        o.useBetaVisuals = stored.useBetaVisuals;
        o.attackIndicator = stored.attackIndicator == "off" || stored.attackIndicator == "hotbar"
                                ? stored.attackIndicator
                                : std::string("crosshair");
        o.clouds = stored.clouds;
        o.perlinBadges = stored.perlinBadges;
        o.showPerlinBadge = stored.showPerlinBadge;
        o.joinOlderServers = stored.joinOlderServers;
        o.backgroundFps = std::clamp(stored.backgroundFps, 0, 240);
        o.paperDollX = std::clamp(stored.paperDollX, 0.f, 1.f);
        o.paperDollY = std::clamp(stored.paperDollY, 0.f, 1.f);
        o.androidThermalThreshold = std::clamp(extra.androidThermalThreshold, 0, 3);
        o.hotbarScale = std::clamp(stored.hotbarScale, .5f, 2.f);
        o.chat.scrollSpeed = std::clamp(o.chat.scrollSpeed, 1, 12);
        o.paperDollScale = std::clamp(stored.paperDollScale, 0.5f, 2.5f);
        o.glintSpeed = std::clamp(stored.glintSpeed, 0.0f, 1.0f);
        o.glintStrength = std::clamp(stored.glintStrength, 0.0f, 1.0f);
        return o;
    }

    std::string Options::ToJson() const {
        if (restoreOwn) {
            Options own = *this;
            own.restoreOwn = nullptr;
            restoreOwn(own);
            return own.ToJson();
        }
        Stored stored{maxFps,
                      vsync,
                      eulaAccepted,
                      savedSceneDistance ? savedSceneDistance : renderDistance,
                      fov,
                      gamma,
                      savedShaderPack.value_or(shaderPack),
                      mouseSensitivity,
                      invertMouse,
                      server,
                      playerName,
                      resourcePackDir,
                      bedrockSamplesDir,
                      fancyGraphics ? "fancy" : "fast",
                      cloudRange,
                      rgss,
                      fovEffects,
                      motionBlur,
                      thirdPersonCrosshair,
                      glass,
                      thirdPersonNametag,
                      damageTilt,
                      entityDamageTint,
                      texturePack,
                      shadows,
                      heldLight,
                      shadowDistance,
                      zoom,
                      kOptionsVersion,
                      {},
                      skin,
                      cape,
                      slimArms,
                      onlineLogin,
                      hand,
                      guiScale,
                      guiScaleExact,
                      sound,
                      language,
                      dynamicLights,
                      menuBlur,
                      sprintMode,
                      sneakMode,
                      texturePacks,
                      disabledMods,
                      approvedMods,
                      favoriteMods,
                      hotReload,
                      betterGrass,
                      cullInnerLeaves,
                      skins3d,
                      paperDoll,
                      paperDollAlways,
                      upscaler,
                      upscaleQuality,
                      upscaleSharpness,
                      renderResolution,
                      upscaleTargetFps,
                      frameGen,
                      skinParts,
                      skinSlim,
                      shaderSettings,
                      shadowQuality,
                      shadowEntities,
                      bloom,
                      renderer,
                      capePhysics,
                      developer};
        for (size_t i = 0; i < kActionCount; i++)
            stored.keys[ActionId(static_cast<Action>(i))] = keys[i].Serialize();
        for (size_t i = 0; i < kActionCount; i++)
            stored.padKeys[ActionId(static_cast<Action>(i))] = padKeys[i].Serialize();
        for (size_t i = 0; i < kActionCount; ++i)
            for (const auto& key : alternateKeys[i])
                stored.alternateKeys[ActionId(static_cast<Action>(i))].push_back(key.Serialize());
        stored.webTuned = webTuned;
        stored.padSensitivity = padSensitivity;
        stored.padDeadzone = padDeadzone;
        stored.padInvertY = padInvertY;
        stored.padVibration = padVibration;
        stored.padHideCursor = padHideCursor;
        stored.padCursorSensitivity = padCursorSensitivity;
        StoredExtra extra;
        extra.fog = fog;
        extra.mouseLook = mouseLook;
        extra.mouseLookFor = mouseLookFor;
        extra.touchSensitivity = touchSensitivity;
        extra.touchScale = touchScale;
        extra.touchOpacity = touchOpacity;
        extra.touchDpad = touchDpad;
        extra.touchAutoSprint = touchAutoSprint;
        extra.touchFloatingStick = touchFloatingStick;
        extra.touchInteraction = touchInteraction;
        extra.touchCircleSize = touchCircleSize;
        extra.touchHoldDelay = touchHoldDelay;
        extra.touchDpadGap = touchDpadGap;
        extra.touchDebugButtons = touchDebugButtons;
        extra.touchLeftHanded = touchLeftHanded;
        extra.touchInvertY = touchInvertY;
        extra.touchCircle = touchCircle;
        extra.safeArea = safeArea;
        stored.mobileTune = mobileTune;
        extra.touchLayout = touchLayout;
        extra.borderlessFullscreen = borderlessFullscreen;
        extra.backgroundMusic = backgroundMusic;
        extra.providerElytra = providerElytra;
        extra.javaCapeProvider = javaCapeProvider;
        stored.fullscreen = fullscreen;
        stored.fullscreenMode = display::Normalize(fullscreenMode);
        stored.centerCursor = centerCursor;
        stored.chat = chat;
        stored.autoUpdate = autoUpdate;
        stored.versionMismatchNoAsk = versionMismatchNoAsk;
        stored.sendCrashReports = sendCrashReports;
        stored.reportSharing = reportSharing;
        stored.discordPresence = discordPresence;
        stored.discordShowServer = discordShowServer;
        stored.discordJoin = discordJoin;
        stored.nametagBackground = nametagBackground;
        stored.nametagShadow = nametagShadow;
        stored.actionBarBackground = actionBarBackground;
        stored.betterUiAnimations = betterUiAnimations;
        extra.uiMotion = uiMotion;
        extra.androidThermalFps = androidThermalFps;
        stored.customSkies = customSkies;
        stored.renderingStyle = renderingStyle;
        stored.bedrockBetterGrass = bedrockBetterGrass;
        stored.bedrockAnimations = bedrockAnimations;
        stored.betaAnimations = betaAnimations;
        stored.betaTextures = betaTextures;
        stored.streamingMemoryGuard = streamingMemoryGuard;
        stored.betaStyleAnimations = betaStyleAnimations;
        stored.useBetaVisuals = useBetaVisuals;
        stored.attackIndicator = attackIndicator;
        stored.clouds = clouds;
        stored.perlinBadges = perlinBadges;
        stored.showPerlinBadge = showPerlinBadge;
        stored.joinOlderServers = joinOlderServers;
        stored.backgroundFps = backgroundFps;
        stored.emoteSlots = emotes::SavePages(emotePages);
        stored.paperDollX = paperDollX;
        stored.paperDollY = paperDollY;
        extra.androidThermalThreshold = androidThermalThreshold;
        stored.hotbarScale = hotbarScale;
        stored.paperDollScale = paperDollScale;
        stored.glintSpeed = glintSpeed;
        stored.glintStrength = glintStrength;
        stored.mouseWheelHotbar = mouseWheelHotbar;
        stored.antiAliasing = antialiasing::Clamp(antiAliasing);
        stored.upscalerUserSelected = upscalerUserSelected;
        stored.androidAdaptive = androidAdaptive;
        stored.renderResolution = renderResolution;
        stored.jumpTilt = jumpTilt;
        stored.hudPreferences = hudPreferences;
        stored.forceUnicode = forceUnicode;
        stored.particleAmount = particleAmount;
        stored.inactiveShaderSettings = inactiveShaderSettings;
        stored.wardrobe.names = wardrobeNames;
        stored.wardrobe.favorites = wardrobeFavorites;
        stored.wardrobe.autoModels = wardrobeAuto;
        stored.particleRates = particleRates;
        stored.packParticles = packParticles;

        std::string out;
        if (glz::write<glz::opts{.prettify = true}>(glz::merge{stored, extra}, out))
            return {};
        return out;
    }

    void Options::Save() const {
        const std::string out = ToJson();
        if (out.empty())
            return;
        paths::EnsureDir(paths::DataDir());
        std::lock_guard lock(settingsMutex);
        const std::string path = SettingsPath();
        const std::string tmp = path + ".tmp";
        std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
        if (!file)
            return;
        file << out;
        file.close();
        std::error_code ec;
        if (file) {
            std::filesystem::rename(tmp, path, ec);
            if (!ec)
                return;
        }
        // Never unlink the committed settings to retry a failed replacement.
        std::filesystem::remove(tmp, ec);
    }
}
