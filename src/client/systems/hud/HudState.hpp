#pragma once
#include "client/systems/hud/Motion.hpp"
#include "world/level/GameMode.hpp"
#include "world/item/ArmorTrim.hpp"
#include "world/item/CrossbowState.hpp"
#include "client/systems/hud/DialFrames.hpp"
#include "client/systems/hud/EffectData.hpp"
#include "client/systems/hud/HudStyle.hpp"
#include "client/systems/hud/StoredItem.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perlin::ui {
    struct ChatImage {
        std::string texture;
        float x = 0, y = 0, width = 0, height = 0, alpha = 1;
    };

    // How a plugin shows a chat line. Moves and scales around the left side of its message.
    struct ChatLineView {
        float dx = 0, dy = 0, scale = 1, alpha = 1;
        uint32_t background = 0; // ARGB
        bool customBackground = false;
        bool operator==(const ChatLineView&) const = default;
    };

    struct HudItem {
        std::string name;
        int count = 0;
        int aux = 0;
        uint32_t blockRuntimeId = 0;
        int maxDamage = 0;
        bool enchanted = false;
        std::string customName;
        bool hasColor = false;
        int32_t color = 0;
        int nbtTags = 0;
        std::vector<std::pair<int, int>> enchants;
        std::vector<std::string> lore;
        std::vector<StoredItem> contents;
        std::vector<std::string> canDestroy;
        std::string headTexture;
        CrossbowState crossbow;
        std::optional<int64_t> mapId;
        std::vector<std::string> canPlaceOn;
        ArmorTrim trim;
        bool Empty() const {
            return name.empty() || count <= 0;
        }
        std::string Key() const {
            std::string k;
            AppendKey(k);
            return k;
        }
        void AppendKey(std::string& k) const {
            k.append(name).append(";").append(std::to_string(maxDamage > 0 ? 0 : aux));
            if (blockRuntimeId != 0)
                k.append("#").append(std::to_string(blockRuntimeId));
            if (hasColor)
                k.append("@").append(std::to_string(static_cast<uint32_t>(color) & 0xFFFFFFu));
            if (const int dial = DialFrame(name); dial >= 0)
                k.append("!d").append(std::to_string(dial));
            if (!trim.Empty())
                k.append("!trim=").append(TrimPalette(name, trim.material));
            if (crossbow.projectile != CrossbowState::Projectile::None)
                k.append(crossbow.projectile == CrossbowState::Projectile::Rocket ? "!loaded=rocket"
                                                                                  : "!loaded=arrow");
            if (!headTexture.empty())
                k.append("!head=").append(headTexture);
        }
        bool operator==(const HudItem& o) const {
            return name == o.name && count == o.count && aux == o.aux && blockRuntimeId == o.blockRuntimeId &&
                   maxDamage == o.maxDamage && enchanted == o.enchanted && customName == o.customName &&
                   hasColor == o.hasColor && color == o.color && nbtTags == o.nbtTags &&
                   enchants == o.enchants && lore == o.lore && contents == o.contents &&
                   canDestroy == o.canDestroy && canPlaceOn == o.canPlaceOn && headTexture == o.headTexture &&
                   crossbow == o.crossbow && mapId == o.mapId && trim == o.trim;
        }
    };

    using GameMode = ::perlin::session::GameMode;

    struct LocatorMarker {
        float angle = 0.0f;
        float distance = 0.0f;
        int pitch = 0;
        uint32_t color = 0xFFFFFFu;
    };

    struct HudSidebarRow {
        std::string name;
        int score = 0;
    };

    struct HudBossBar {
        std::string title;
        float progress = 1.0f;
        int color = 0, overlay = 0;
    };

    struct HudSlotOverlay {
        int slot = 0;
        std::string text;
        uint32_t textColor = 0xFFFFFFFFu;
        int corner = 3;
        uint32_t background = 0;
        float bar = -1.0f;
        uint32_t barColor = 0xFF55FF55u;
    };

    // Numbered as in the packet.
    enum class HudElement : uint32_t {
        PaperDoll,
        Armor,
        Tooltips,
        TouchControls,
        Crosshair,
        Hotbar,
        Health,
        ProgressBar,
        Hunger,
        AirBubbles,
        HorseHealth,
        StatusEffects,
        ItemText
    };

    struct HudState {
        HudStyle style = HudStyle::Bedrock;
        int fpsCounter = 0, hudOpacity = 100, hudTextBackground = 0;
        std::vector<std::string> hardwareLines; // below the frame counter
        bool hudContrast = false;
        bool actionBarBackground = false;
        bool pluginActionBar = false; // a plugin asks for that background
        bool animateChat = false;
        motion::Chat chatMotion{};
        bool chatInMotion = false;
        std::vector<HudSlotOverlay> slotOverlays;
        std::vector<HudBossBar> bossBars;

        bool sidebarVisible = false;
        std::string sidebarTitle;
        std::vector<HudSidebarRow> sidebar;
        bool locatorActive = false;
        std::vector<LocatorMarker> locator;
        bool visible = true;
        // The parts that the server hides, one bit for each HudElement.
        uint32_t hiddenParts = 0;
        bool Shows(HudElement part) const {
            return !(hiddenParts >> static_cast<uint32_t>(part) & 1u);
        }
        GameMode mode = GameMode::Survival;

        float health = 20.0f;
        float maxHealth = 20.0f;
        float absorption = 0.0f;
        int food = 20;
        bool showHunger = true;
        bool betaWorld = false;
        float saturation = 5.0f;
        int armor = 0;
        float xpProgress = 0.0f;
        int xpLevel = 0;
        bool burning = false;

        bool paperDoll = false;
        int javaAttackIndicator = -1; // Hidden, 0..16 filled pixels, or a ready marker.
        // Hotbar attack indicator: hidden (-1) or 0..18 filled pixel rows ((int)(strength * 19)).
        int javaHotbarAttack = -1;
        int air = 300;
        int maxAir = 300;
        bool inWater = false;
        bool poison = false, wither = false, freezing = false, regeneration = false, hungerEffect = false;
        bool hardcore = false;

        int selectedSlot = 0;
        float selectionOffset = 0, itemSlideY = 0, actionSlideY = 0;
        // A Java pack draws the selection for a place below the items, a Bedrock one for a place above them.
        bool selectionBelowItems = false;
        struct HotbarSelectionOverride {
            bool enabled = false;
            float slotPos = -1.0f;
            float dx = 0.0f;
            float dy = 0.0f;
            float scale = 1.0f;
            float alpha = 1.0f;
        } hotbarSelection;
        float hotbarScale = 1.f;
        HudItem hotbar[9];
        float hotbarCooldown[9]{};
        HudItem offhand;
        bool offhandRight = false;
        HudItem armorItems[4];

        uint64_t tick = 0;
        int healthBlinkUntil = 0;
        float displayHealth = 20.0f;

        std::string itemName;
        float itemNameAlpha = 0.0f;
        uint32_t itemNameSerial = 0;
        std::string actionBar;
        float actionBarAlpha = 0.0f;
        uint32_t actionBarSerial = 0;
        uint32_t actionBarEntrance = 0; // changes when the bar should slide in again
        double actionBarAge = 0.0;
        std::string tipText; // the last tip, kept after it fades
        bool tipVisible = false;
        uint32_t tipSerial = 0;
        double tipAge = 0.0;
        std::string jukeboxText; // the last jukebox popup, kept after it fades
        bool jukeboxVisible = false;
        uint32_t jukeboxSerial = 0;
        double jukeboxAge = 0.0;
        std::string title;
        std::string subtitle;
        float titleAlpha = 0.0f;
        std::shared_ptr<const std::vector<std::string>> recentTitles;
        uint32_t titleSerial = 0;
        double titleAge = 0.0;
        int titleFadeIn = 10, titleStay = 70, titleFadeOut = 20;

        struct ChatLine {
            std::string text;
            float alpha = 1.0f;
            // From 0, when the line appears, to 1, when it rests in its place.
            float arrived = 1.0f;
            int row = 0;
            struct Click {
                float x = 0, w = 0;
                std::string command;
            };
            std::vector<Click> clicks;
            ChatImage image;
            float textOffset = 0;
            // Colours of a plugin for parts of the text.
            struct Paint {
                size_t begin = 0, end = 0;
                uint32_t argb = 0;
                bool operator==(const Paint&) const = default;
            };
            std::vector<Paint> paints;
            ChatLineView view;
            std::string sender, headKey;
            uint64_t message = 0; // shared by the wrapped lines of a message
            motion::ChatPose pose{};
        };
        struct SubtitleLine {
            std::string text;
            int direction = 0;
            float brightness = 1.0f;
        };
        std::vector<SubtitleLine> subtitles;
        struct ChatSnapshot {
            uint64_t revision = 0, tick = 0;
            uint32_t metrics = 0;
            int scroll = 0, rows = 0, wrapWidth = 0;
            bool open = false, preview = false;
            size_t visible = 0, raw = 0;
            int lifetime = 0;
            bool operator==(const ChatSnapshot&) const = default;
        } chatSnapshot;
        std::vector<ChatLine> chatLines;
        struct RawChatMessage {
            std::string text;
            uint64_t id = 0;
            double age = 0;
        };
        std::vector<RawChatMessage> rawChat;
        bool aimsAtEntity = false;
        struct TabEntry {
            std::string name;
            std::string headKey;
            std::string badgeKey{};
            int latency = -1;
            bool spectator = false;
        };
        bool tabOpen = false;
        std::string tabHeader, tabFooter;
        std::vector<TabEntry> tabEntries;
        bool chatOpen = false;
        float chatKeyboardLift = 0.0f;
        bool chatScrolled = false;
        int chatTotalLines = 0, chatScroll = 0;
        float chatScrollPart = 0; // part of a line that a smooth scroll is past chatScroll
        float chatScale = 1.0f;
        int chatWrapWidth = 320;
        int chatLineHeight = 9;
        int chatPageLines = 20;
        float chatTextAlpha = 1.0f;
        float chatBackgroundAlpha = 0.5f;
        bool chatAtTop = false;     // "Bottom Chat" off: the lines hang from the top left, newest last
        bool chatBelowDoll = false; // top chat leaves room for the paper doll (its option is on)
        std::string chatTooltip;
        int chatTooltipX = 0, chatTooltipY = 0;
        std::string chatInput;
        int chatCaret = 0;
        int chatSelStart = 0, chatSelEnd = 0;
        bool chatCaretVisible = true;
        bool chatCloseButton = false; // for a finger, which has no Escape
        std::string chatColors;
        std::vector<std::string> chatSuggestions;
        int chatSuggestSelected = -1;
        int chatSuggestStart = 0;
        std::string chatGhost;
        bool chatSuggestMore[2] = {false, false};
        std::string chatHint;
        bool debug = false;
        std::vector<HudEffect> effects;
        std::vector<std::string> debugLeft, debugRight;
        float guiW = 0, guiH = 0;
        uint32_t profileImages = 0; // changes with the faces that packs show

        bool Survival() const {
            return mode == GameMode::Survival || mode == GameMode::Adventure;
        }
    };
}
