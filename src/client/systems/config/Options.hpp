#pragma once
#include "client/systems/config/UiMotion.hpp"
#include "client/systems/config/ParticleDensity.hpp"
#include "client/systems/config/SafeArea.hpp"
#include "client/systems/bindings/KeyMapping.hpp"
#include "client/systems/actor/EmoteCatalog.hpp"
#include "client/systems/config/FullscreenResolution.hpp"
#include "client/systems/bindings/TouchState.hpp"
#include "client/systems/diagnostics/report/Report.hpp"
#include "util/Platform.hpp"

#include <array>
#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace perlin {
    struct ZoomSettings {
        float inSeconds = 0.2f;
        float outSeconds = 0.2f;
        std::string easing = "smooth";
        float level = 0.25f;
        float minLevel = 0.02f;
        float maxLevel = 1.0f;
        float scrollStep = 0.15f;
        bool resetOnPress = true;
        bool cinematic = true;
        float smoothing = 9.0f;
        bool scaleSensitivity = true;
        bool hideHand = false;
    };

    struct HandSettings {
        bool show = true;
        bool viewBobbing = true;
        bool bobCamera = true;
        bool bobHand = true;
        float bobStrength = 1.0f;
        bool swing = true;
        float swingSpeed = 1.0f;
        bool equipAnimation = true;
        bool sway = true;
        bool leftHanded = false;
        bool showOffhand = true;
        bool bedrockRig = true;
        bool attachables = true;
        float scale = 1.0f;
        float armX = 0, armY = 0, armZ = 0, armRotX = 0, armRotY = 0, armRotZ = 0, armScale = 1.0f;
        float itemX = 0, itemY = 0, itemZ = 0, itemRotX = 0, itemRotY = 0, itemRotZ = 0, itemScale = 1.0f;

        // Only plugins change what follows, and nothing of it is saved.
        std::array<float, 3> mainAxes{1.0f, 1.0f, 1.0f}, offAxes{1.0f, 1.0f, 1.0f};
        float swingAngle = 1.0f, handBob = 1.0f, swayStrength = 1.0f;
        struct HeldPose {
            enum class Kind : uint8_t { Default, SwordBlock, Eat, Bow, None };
            Kind kind = Kind::Default;
            // Shown without a use of the item.
            bool active = false;
        };
        HeldPose mainPose, offPose;
    };

    struct SoundSettings {
        float master = 1.0f, music = 1.0f, record = 1.0f, weather = 1.0f, block = 1.0f, hostile = 1.0f,
              neutral = 1.0f, player = 1.0f, ambient = 1.0f, voice = 1.0f;
        bool subtitles = false;
        bool directional = true, muteUnfocused = false;
    };

    inline constexpr float kChatMaxScale = 4.0f, kChatMaxWidth = (3840.0f - 40.0f) / 280.0f,
                           kChatMaxHeight = (2160.0f - 20.0f) / 160.0f;

    struct ChatSettings {
        float scale = 1.0f;
        float width = 1.0f;
        float focusedHeight = 1.0f;
        float unfocusedHeight = 0.44366196f;
        float textOpacity = 1.0f;
        float backgroundOpacity = 0.5f;
        float lineSpacing = 0.0f;
        // Chat above the hotbar at the bottom left (on). Off puts it at the top left, under the
        // paper doll, the way Bedrock shows it on phones and tablets, which is where it starts on
        // Android and iOS.
        bool bottom = !platform::kMobile;
        int scrollSpeed = 3;
        bool heads = false;
    };

    struct SkinParts {
        bool cape = true;
        bool jacket = true;
        bool leftSleeve = true;
        bool rightSleeve = true;
        bool leftPants = true;
        bool rightPants = true;
        bool hat = true;
    };

    struct HudPreferences {
        int opacity = 100;
        bool showFps = false;
        bool showHardware = false; // the graphics card and the memory in use
        int notificationSeconds = 6;
        bool highContrast = false;
        bool textBackground = false;
        int backgroundOpacity = 50;
        bool reduceMotion = false;
    };
    struct DeveloperSettings {
        bool liveRenderer = false;
        bool profiling = false;
        bool profileViews = false;
        bool frameStats = false;
        bool gpuMarkers = false;
        int statsSeconds = 5;
        bool operator==(const DeveloperSettings&) const = default;
    };

    struct Options {
        bool webTuned = false;
        static constexpr int kDefaultFpsCap =
            (platform::kDesktop || platform::kOs == platform::Os::Android) ? 0 : 120;
        static constexpr bool kDefaultVsync = !platform::kDesktop && platform::kOs != platform::Os::Android;
        int maxFps = kDefaultFpsCap;
        bool vsync = kDefaultVsync;
        bool fullscreen = false;
        bool borderlessFullscreen = false;
        bool backgroundMusic = false;
        bool providerElytra = true;
        std::string javaCapeProvider = "vanilla";
        display::FullscreenMode fullscreenMode;
        bool centerCursor = false;
        bool autoUpdate = true;
        bool versionMismatchNoAsk = false;
        bool sendCrashReports = false;
        report::Sharing reportSharing;
        bool discordPresence = true;
        bool discordShowServer = true;
        bool discordJoin = true;
        bool eulaAccepted = false;
        int renderDistance = 8;
        // Runtime only. The player's own values while a scene or an export overrides them.
        int savedSceneDistance = 0;
        std::optional<std::string> savedShaderPack;
        // Puts the player's own values back where plugins lay others over them.
        std::function<void(Options&)> restoreOwn;
        float fov = 70.0f;
        float gamma = 0.5f;
        std::string shaderPack;
        // Degrees per mouse count, as Java turns. Bedrock turns by the slider below.
        float mouseSensitivity = 0.15f;
        // The place of the slider, and the sensitivity it was set for. When that one has changed
        // since, or there is none yet, the slider is the one that turns as fast.
        float mouseLook = 0.0f;
        float mouseLookFor = 0.0f;
        static constexpr float kMinGuiScale = 0.5f, kMaxGuiScale = 6.0f;
        // 0 is automatic. Whole scales stay whole; anything between them is kept exactly.
        void SetGuiScale(float scale);
        std::string GuiScaleText() const;
        float MouseSlider(float windowWidth) const;
        void SetMouseSlider(float slider);
        bool invertMouse = false;
        bool mouseWheelHotbar = true;
        std::string server = "127.0.0.1:19132";
        std::string playerName = "Perlin";
        std::string skin;
        std::string cape;
        bool slimArms = false;
        bool onlineLogin = false;
        std::string resourcePackDir;
        std::string bedrockSamplesDir;
        bool fancyGraphics = true;
        bool fog = true;
        bool clouds = true;
        int cloudRange = 128;
        bool rgss = false; // legacy texture-filter option
        int antiAliasing = 0;
        float motionBlur = 0.0f;
        bool thirdPersonCrosshair = false;
        // Java 1.9+ attack indicator: "off", "crosshair" (vanilla default) or "hotbar".
        std::string attackIndicator = "crosshair";
        std::string glass = "normal";
        bool thirdPersonNametag = false;
        bool nametagBackground = true;
        bool nametagShadow = false;
        bool actionBarBackground = false;
        bool betterUiAnimations = false;
        bool perlinBadges = true;
        bool showPerlinBadge = true;
        int backgroundFps = 30;
        bool customSkies = true;
        std::string renderingStyle = "java";
        bool bedrockBetterGrass = false;
        bool useBetaVisuals = true;
        std::optional<int64_t> betaSeed;
        bool betaWorld = false; // runtime only
        bool betaAnimations = false;
        bool streamingMemoryGuard = true;
        bool betaTextures = true;
        bool betaStyleAnimations = true;
        bool AutoBeta() const {
            return betaWorld && useBetaVisuals;
        }
        bool BetaRendering() const {
            return AutoBeta() || renderingStyle == "beta-1.7.3";
        }
        bool BetaLighting() const {
            return BetaRendering();
        }
        bool BetaAnimations() const {
            return (BetaRendering() && betaStyleAnimations) || (betaAnimations && !bedrockAnimations);
        }
        bool BedrockAnimations() const {
            return !BetaAnimations() && bedrockAnimations;
        }
        enum class AnimationStyle { Java, Bedrock, Beta };
        AnimationStyle ShownAnimations() const {
            return BetaAnimations()    ? AnimationStyle::Beta
                   : bedrockAnimations ? AnimationStyle::Bedrock
                                       : AnimationStyle::Java;
        }
        void ChooseAnimations(AnimationStyle style) {
            bedrockAnimations = style == AnimationStyle::Bedrock;
            betaAnimations = style == AnimationStyle::Beta;
            // Beta rendering brings its own animations until the player picks others.
            if (BetaRendering())
                betaStyleAnimations = betaAnimations;
        }
        bool BedrockRendering() const {
            return !AutoBeta() && renderingStyle == "bedrock";
        }
        bool& ActiveBetterGrass() {
            return BedrockRendering() ? bedrockBetterGrass : betterGrass;
        }
        bool BedrockLighting() const {
            return BedrockRendering();
        }
        bool bedrockAnimations = false;
        bool fovEffects = true;
        // Join servers on an older Minecraft version with the protocol they speak.
        bool joinOlderServers = true;
        int damageTilt = 100;
        bool entityDamageTint = true;
        bool shadows = true;
        int heldLight = 0;
        int shadowDistance = 0;
        int shadowQuality = 2;
        bool shadowEntities = true;
        bool ProjectedEntityShadows() const {
            return shadows && shadowEntities;
        }
        float bloom = 0.5f;
        ZoomSettings zoom;
        HandSettings hand;
        ChatSettings chat;
        int guiScale = 0;
        float guiScaleExact = 0.0f; // a scale between the whole steps, 0 for guiScale alone
        SoundSettings sound;
        std::string dynamicLights = "off";
        int menuBlur = 5;
        std::string sprintMode = "hold";
        std::string sneakMode = "hold";
        std::string language = "en_US";
        bool showHud = true;
        std::string texturePack;
        std::vector<std::string> texturePacks;
        std::vector<std::string> disabledMods;
        std::vector<std::string> approvedMods;
        std::vector<std::string> favoriteMods;
        bool hotReload = true;
        bool betterGrass = false;
        bool cullInnerLeaves = false;
        std::string upscaler = "off";
        bool upscalerUserSelected = false;
        int EffectiveFpsCap() const {
            return maxFps;
        }
        std::string upscaleQuality = "quality";
        int upscaleSharpness = 50;
        int renderResolution = 100;
        bool androidAdaptive = true;
        bool jumpTilt = false;
        HudPreferences hudPreferences{};
        bool forceUnicode = false;
        int particleAmount = 100;
        particle::Rates particleRates = particle::NormalRates();
        bool packParticles = true;
        int upscaleTargetFps = 0;
        std::string frameGen = "off";
        bool skins3d = false;
        emotes::Pages emotePages{emotes::Slots{emotes::Id::Wave}};
        bool paperDoll = false;
        bool paperDollAlways = false;
        // Size of the HUD paper doll, 0.5x to 2.5x.
        float paperDollScale = 1.0f;
        float paperDollX = 0.f, paperDollY = 0.f;
        float hotbarScale = 1.f;
        int androidThermalThreshold = 0;
        int androidThermalFps = 45;
        motion::Settings uiMotion{};
        float glintSpeed = 1.0f, glintStrength = 1.0f;
        std::string renderer = "auto";
        DeveloperSettings developer;
        std::string capePhysics = "off";
        SkinParts skinParts;
        std::map<std::string, bool> skinSlim;
        std::map<std::string, double> shaderSettings;
        std::map<std::string, std::map<std::string, double>> inactiveShaderSettings{};
        std::map<std::string, std::string> wardrobeNames{};
        std::vector<std::string> wardrobeFavorites{};
        std::map<std::string, bool> wardrobeAuto{};
        KeyBindings keys = DefaultBindings();
        KeyBindings padKeys = DefaultPadBindings();
        AlternateBindings alternateKeys{};
        bool HasAlternate(Action action, const Binding& key) const {
            return std::ranges::contains(alternateKeys[static_cast<size_t>(action)], key);
        }
        // Times 170 degrees per second with the stick held all the way.
        float padSensitivity = 1.0f;
        // Zero takes the dead zones of the game.
        float padDeadzone = 0.0f;
        float PadSlider() const;
        void SetPadSlider(float slider);
        bool padInvertY = false;
        bool padVibration = true;
        static constexpr float kMinPadSensitivity = 0.02f;
        static constexpr float kMaxPadSensitivity = 10.5f;
        static constexpr float kMinMouseSensitivity = 0.005f;
        // The pointer that a gamepad moves in menus. What it points at is lit either way.
        bool padHideCursor = false;
        static constexpr float kMaxPadCursorSensitivity = 2.0f;
        float padCursorSensitivity = 1.0f;
        static constexpr float kMinTouchSensitivity = 0.1f, kMaxTouchSensitivity = 10.0f;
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
        SafeArea safeArea;
        int mobileTune = 0;
        std::map<std::string, TouchPlace> touchLayout;

        const Binding& GetKey(Action action) const {
            return keys[static_cast<size_t>(action)];
        }
        const Binding& GetPadKey(Action action) const {
            return padKeys[static_cast<size_t>(action)];
        }
        void SetPadKey(Action action, Binding binding) {
            padKeys[static_cast<size_t>(action)] = binding;
        }
        void SetKey(Action action, Binding binding) {
            keys[static_cast<size_t>(action)] = binding;
        }

        static Options Load();
        // Settings that the text leaves out keep the defaults of the platform.
        static std::optional<Options> FromJson(const std::string& text);
        std::string ToJson() const;
        void ApplyLowMemoryAndroidDefaults();
        void Save() const;
    };

    struct GraphicsSettings {
        bool ambientOcclusion = true;
        int biomeBlendRadius = 2;
        bool clouds = true;
        bool fancyClouds = true;
        int cloudRange = 128;
        int mipmapLevels = 4;
        bool cutoutLeaves = true;
        bool rgss = false;

        static GraphicsSettings From(const Options& options) {
            GraphicsSettings g;
            g.clouds = options.clouds;
            g.cloudRange = options.cloudRange;
            g.rgss = options.rgss;
            if (!options.fancyGraphics) {
                g.ambientOcclusion = false;
                g.biomeBlendRadius = 1;
                g.fancyClouds = false;
                g.cloudRange = 32;
                g.mipmapLevels = 2;
                g.cutoutLeaves = false;
                g.rgss = false;
            }
            return g;
        }
    };
}
