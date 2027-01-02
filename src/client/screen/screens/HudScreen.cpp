#include "network/java/JavaLegacyText.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/player/Interaction.hpp"
#include <algorithm>
#include <memory>
#include <tuple>
#include <utility>
#include "client/screen/screens/HudScreen.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/ui/ItemTooltip.hpp"
#include "client/systems/multiplayer/HudItemConvert.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/ui/HudFeed.hpp"
#include "client/ui/ProfileImages.hpp"
#include "client/ui/HudRenderers.hpp"
#include "client/systems/resources/AssetJobs.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "util/Resources.hpp"
#include <random>
#include "client/systems/hand/ScreenAnimation.hpp"
#include "client/systems/hud/EffectData.hpp"
#include "util/Clock.hpp"
#include "util/Paths.hpp"
#include "client/systems/sprites/ClientBadge.hpp"
#include "client/systems/resources/Brand.hpp"
#include "client/systems/player/LocalPlayer.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"
#include "util/Platform.hpp"

namespace perlin::screen {
    using detail::Clock;

    namespace {
        // The armour stand next to the slots of a smithing table. It holds what it cannot wear.
        entity::Entity StandWearing(const ui::HudItem& item, float yaw) {
            entity::Entity stand;
            stand.type = "minecraft:armor_stand";
            stand.runtimeId = 0xFFFFFFFFFFFF0004ull;
            stand.moveSerial = 1;
            stand.yaw = stand.headYaw = yaw;
            if (item.Empty())
                return stand;
            const auto slot = static_cast<int>(ServerBlocks::Instance().ItemRules(item.name).armorSlot);
            if (slot < 0) {
                stand.offHand = item.name;
                stand.offHandAux = item.aux;
                return stand;
            }
            stand.armor[slot] = item.name;
            stand.armorEnchanted[slot] = item.enchanted;
            stand.armorColor[slot] =
                item.hasColor ? static_cast<int64_t>(static_cast<uint32_t>(item.color) & 0xFFFFFFu) : -1;
            stand.armorTrim[slot] = item.trim;
            return stand;
        }

        bool NameLess(const session::TabPlayer& a, const session::TabPlayer& b) {
            const auto lower = [](unsigned char c) {
                return std::tolower(c);
            };
            return std::ranges::lexicographical_compare(a.name, b.name, {}, lower, lower);
        }

        using TabPlayers = std::vector<session::TabPlayer>;

        struct HudParts {
            TabPlayers (*tabPlayers)(GameSession& live, ui::HudState& s);
            std::string (*heldName)(int rarity, bool customNamed, const std::string& name);
            bool drawsBossBars;
            bool sidebarNeedsPack;
            bool showsHeldMap;
        };

        const HudParts bedrockParts{
            .tabPlayers =
                [](GameSession& live, ui::HudState&) {
                    auto players = live.ServerUi().PlayerList();
                    std::ranges::stable_sort(players, NameLess);
                    return players;
                },
            .heldName = ui::RarityItemName,
            .drawsBossBars = true,
            .sidebarNeedsPack = true,
            .showsHeldMap = false,
        };

        // The server layer draws the Java boss bars.
        const HudParts javaParts{
            .tabPlayers =
                [](GameSession& live, ui::HudState& s) {
                    std::tie(s.tabHeader, s.tabFooter) = java::Of(live).javaWorld.TabDecoration();
                    auto players = java::Of(live).javaWorld.TabPlayers();
                    if (players.size() > 80)
                        players.resize(80);
                    return players;
                },
            .heldName =
                [](int rarity, bool, const std::string& name) {
                    return java::LegacyDisplayText(ui::RarityItemName(rarity, false, name));
                },
            .drawsBossBars = false,
            .sidebarNeedsPack = false,
            .showsHeldMap = true,
        };

        const HudParts& PartsOf(ui::HudStyle style) {
            return style == ui::HudStyle::Java ? javaParts : bedrockParts;
        }

        void PreviewTabList(ui::UiAssets& assets, ui::HudState& s) {
            const char* tab = PERLIN_ENV("PERLIN_PREVIEW_TAB");
            if (!tab)
                return;
            s.tabOpen = true;
            s.tabEntries.clear();
            s.tabHeader.clear();
            s.tabFooter.clear();
            assets.SetHead("preview", ui::DefaultHeadTexture());
            for (int i = 0; i < std::atoi(tab); i++)
                s.tabEntries.push_back({.name = "Player" + std::to_string(i + 1), .headKey = "preview"});
        }

        void PreviewLocator(ui::HudState& s) {
            s.locator.clear();
            s.locatorActive = false;
            const char* loc = PERLIN_ENV("PERLIN_PREVIEW_LOCATOR");
            if (!loc)
                return;
            s.locatorActive = true;
            const int count = std::max(1, std::atoi(loc));
            for (int i = 0; i < count; i++) {
                ui::LocatorMarker m;
                m.angle = count == 1
                              ? 0.0f
                              : -55.0f + 110.0f * static_cast<float>(i) / static_cast<float>(count - 1);
                m.distance = static_cast<float>(i) * 400.0f / static_cast<float>(std::max(1, count - 1));
                m.pitch = i % 4 == 1 ? 1 : (i % 4 == 3 ? -1 : 0);
                std::array<uint8_t, 16> id{};
                id[0] = static_cast<uint8_t>(37 * (i + 3));
                id[9] = static_cast<uint8_t>(91 * (i + 1));
                m.color = ui::LocatorColorFor(id);
                s.locator.push_back(m);
            }
        }

        void PreviewEffects(ui::HudState& s) {
            s.effects.clear();
            if (!PERLIN_ENV("PERLIN_PREVIEW_EFFECTS"))
                return;
            s.effects.push_back({13, 0, 200, false});
            s.effects.push_back({1, 1, 3600, false});
            s.effects.push_back({10, 0, 1200, true});
            s.effects.push_back({19, 0, 600, false});
            s.effects.push_back({2, 2, 90, false});
        }
    }

    HudScreen::HudScreen(Deps d)
        : uiAssets(d.uiAssets), headUnderwater(d.headUnderwater), hudAnim(d.hudAnim), options(d.options),
          inputManager(d.inputManager), hud(d.hud), hudState(d.hudState), camera(d.camera), loop(d.loop),
          hudPartial(d.hudPartial), player(d.player), chat(d.chat), form(d.form), inventory(d.inventory),
          pause(d.pause), applyModSlotOverlays(std::move(d.applyModSlotOverlays)),
          applyModHud(std::move(d.applyModHud)), worldCovered(std::move(d.worldCovered)),
          replayHidesHud(std::move(d.replayHidesHud)), replayThroughEyes(std::move(d.replayThroughEyes)),
          renderer(d.renderer), levelRenderer(d.levelRenderer), entityRenderer(d.entityRenderer),
          dollSelf(d.dollSelf), screens(d.screens), replayCtl(d.replayCtl),
          drawModTint(std::move(d.drawModTint)), drawModGfx(std::move(d.drawModGfx)),
          describeOwnPlayer(std::move(d.describeOwnPlayer)), aimHit(d.aimHit),
          drawActivatedItem(std::move(d.drawActivatedItem)), drawModDolls(std::move(d.drawModDolls)),
          tunePaperDoll(std::move(d.tunePaperDoll)) {}

    void HudScreen::FillHudChat(ui::HudState& s) {
        s.chatCloseButton = chat.IsOpen() && inputManager.Device() == InputDevice::Touch;
        ui::ChatLog::Layout layout = ui::ChatLayoutFor(options.chat);
        layout.heads = options.chat.heads;
        s.animateChat = options.betterUiAnimations;
        s.chatMotion = options.uiMotion.chat;
        const bool preview = pause.IsOpen() && pause.OnChatSettings();
        const bool animated = s.animateChat && s.chatMotion.enabled && !chat.IsOpen() && !preview;
        const auto& settings = s.chatMotion.values;
        if (animated) {
            // Preserve existing Chat preferences when animation layout controls are at their defaults.
            layout.scale *= settings[motion::Size] * .01f;
            layout.width = int(layout.width * settings[motion::Width] * .01f);
            layout.lineHeight += settings[motion::Spacing];
            layout.unfocusedLines = std::max(1, layout.unfocusedLines + settings[motion::Rows] - 10);
            layout.backgroundAlpha =
                std::min(1.f, layout.backgroundAlpha * settings[motion::Backdrop] * .02f);
        }
        if (lastGuiW > 0) {
            const float gutter = chat.IsOpen() ? ui::kChatGutter : 0.f;
            layout.width =
                std::min(layout.width,
                         std::max(1, static_cast<int>(lastGuiW - gutter -
                                                      (animated ? 2 * settings[motion::Inset] * layout.scale
                                                                : 8 * layout.scale))));
        }
        if (hud)
            chat.SetChatPresentation(hud->ChatVisibilityExpressions(), hud->ChatRows(chat.IsOpen()));
        else
            chat.SetChatPresentation({});
        const bool mobileTouchChat = perlin::platform::kMobile && inputManager.Device() == InputDevice::Touch;
        const float keyboardInset =
            (chat.IsOpen() && mobileTouchChat) ? std::clamp(inputManager.KeyboardInset(), 0.0f, 0.9f) : 0.0f;
        s.chatKeyboardLift =
            (lastGuiH > 0.0f && keyboardInset > 0.0f) ? std::round(lastGuiH * keyboardInset) : 0.0f;
        if (s.chatKeyboardLift > 0.0f) {
            const float roomH = std::max(0.0f, lastGuiH - 60.0f - s.chatKeyboardLift);
            const int fitLines =
                std::max(1, static_cast<int>(roomH / std::max(1.0f, layout.lineHeight * layout.scale)));
            layout.focusedLines = std::min(layout.focusedLines, fitLines);
        }
        chat.SetLayout(layout);
        s.chatAtTop = !options.chat.bottom && !chat.IsOpen();
        chat.Fill(s, hudAnim.ticks, detail::MsNow(), preview);
        // While typing, the full list stands above the input bar at the bottom as usual; top
        // chat is only for the messages shown during play.
        // Room for the paper doll whenever its option is on, not only while it shows (sprinting,
        // sneaking...), so the chat does not jump up and down; with the doll off, the very top.
        s.chatBelowDoll = options.paperDoll &&
                          ui::PaperDollMeetsTopChat(
                              lastGuiW, lastGuiH, options.paperDollScale, options.paperDollX,
                              options.paperDollY, static_cast<float>(layout.width) + 8 * layout.scale,
                              static_cast<float>(layout.unfocusedLines * layout.lineHeight) * layout.scale);
    }

    void HudScreen::FillPreviewHud(ui::HudState& s) {
        s.health = 20.0f;
        s.showHunger = true;
        s.food = 20;
        s.xpProgress = 0.55f;
        s.xpLevel = 7;
        FillHudInventory(s, nullptr);
        s.burning = PERLIN_ENV("PERLIN_PREVIEW_FIRE") != nullptr;
        PreviewTabList(uiAssets, s);
        if (const char* n = PERLIN_ENV("PERLIN_PREVIEW_ITEMNAME")) {
            s.itemName = n;
            s.itemNameAlpha = 1.0f;
        }
        s.displayHealth = s.health;
        PreviewEffects(s);
        PreviewLocator(s);
    }

    void HudScreen::FillHudVitals(ui::HudState& s, GameSession& live) {
        const auto vitals = live.Player().VitalsAt(live.Movement().LastAuthTick());
        s.mode = ui::GameModeFromProtocol(live.GameType());
        s.health = vitals.health;
        s.maxHealth = std::max(1.0f, vitals.maxHealth);
        s.absorption = vitals.absorption;
        s.betaWorld = live.World().betaWorld;
        s.showHunger = !s.betaWorld;
        s.food = static_cast<int>(std::lround(vitals.hunger));
        s.saturation = vitals.saturation;
        s.xpLevel = vitals.level;
        s.xpProgress = vitals.xpProgress;
        s.air = vitals.air;
        s.burning = vitals.onFire && s.mode != ui::GameMode::Spectator;
        s.maxAir = std::max(1, vitals.maxAir);
        s.poison = vitals.poison;
        s.hardcore = live.World().Hardcore();
        s.wither = vitals.wither;
        s.regeneration = vitals.regeneration;
        s.hungerEffect = vitals.hungerEffect;
        s.healthBlinkUntil = hudAnim.blinkUntil;
        s.displayHealth = static_cast<float>(hudAnim.displayHealth);
        s.effects.clear();
        for (const auto& e : live.Player().EffectsAt(live.Movement().LastAuthTick()))
            s.effects.push_back({e.id, e.amplifier, e.ticks, e.ambient});
    }

    void HudScreen::FillHudInventory(ui::HudState& s, GameSession* live) {
        const Equipment& equipment = player.Equipped();
        s.hotbarScale = options.hotbarScale;
        s.selectedSlot = equipment.selected;
        for (size_t i = 0; i < equipment.hotbar.size(); ++i) {
            const ui::HudItem& item = equipment.hotbar[i];
            s.hotbar[i] = item;
            s.hotbarCooldown[i] = live && !item.Empty() ? live->Cooldowns().Progress(item.name) : 0.0f;
        }
        const bool showsOffhand = options.hand.showOffhand || (live && live->CanUseOffhand());
        s.offhand = showsOffhand ? equipment.offhand : ui::HudItem{};
        // On touch screens the other end of the hotbar has the inventory button.
        s.offhandRight =
            inputManager.Device() == InputDevice::Touch ? options.touchLeftHanded : options.hand.leftHanded;
        int armor = 0;
        for (size_t i = 0; i < equipment.armor.size(); ++i) {
            s.armorItems[i] = equipment.armor[i];
            armor += ui::ArmorPoints(equipment.armor[i].name);
        }
        s.armor = std::min(20, armor);
    }

    void HudScreen::FillHudLocator(ui::HudState& s, GameSession& live) {
        s.locator.clear();
        s.locatorActive = false;
        const ui::LocatorView view{camera.x, camera.y, camera.z, camera.yaw, camera.pitch, camera.fov};
        std::unordered_set<int64_t> waypointActors;
        for (const session::LocatorWaypoint& wp : live.ServerUi().LocatorWaypoints()) {
            if (wp.hasActor)
                waypointActors.insert(wp.actorId);
            if (!wp.visible)
                continue;
            double tx = wp.x, ty = wp.y, tz = wp.z;
            bool known = wp.hasPosition;
            if (wp.hasActor) {
                entity::Entity target;
                if (live.Entities().FindUnique(wp.actorId, target)) {
                    if (target.isSelf)
                        continue;
                    tx = target.pos.x;
                    ty = target.pos.y + 1.0;
                    tz = target.pos.z;
                    known = true;
                }
            }
            if (!known)
                continue;
            s.locatorActive = true;
            if (auto marker = ui::ProjectLocator(view, tx, ty, tz)) {
                marker->color =
                    wp.hasColor ? (static_cast<uint32_t>(wp.color) & 0xFFFFFFu) : ui::LocatorColorFor(wp.id);
                s.locator.push_back(*marker);
            }
        }
        // The frame owns the session during HUD preparation. Only the projected
        // markers survive this pass, so neither the map nor the player list needs a copy.
        const auto& locations = live.ServerUi().trackedPlayerLocations;
        if (locations.empty())
            return;
        const auto& players = live.ServerUi().tabPlayers;
        for (const auto& [id, position] : locations) {
            if (!position || id == live.Movement().SelfUid() || waypointActors.contains(id))
                continue;
            s.locatorActive = true;
            auto marker = ui::ProjectLocator(view, position->x, position->y, position->z);
            if (!marker)
                continue;
            // Use a known player UUID for the existing locator color palette.
            // Location packets remain useful before the corresponding actor loads.
            marker->color = 0xFFFFFF;
            const auto player = std::ranges::find(players, id, &session::TabPlayer::uid);
            if (player != players.end() && player->uuid.size() == 32) {
                const auto hex = [](char c) -> uint8_t {
                    return static_cast<uint8_t>(c >= '0' && c <= '9' ? c - '0' : c - 'a' + 10);
                };
                std::array<uint8_t, 16> uuid{};
                for (size_t i = 0; i < uuid.size(); ++i)
                    uuid[i] =
                        static_cast<uint8_t>((hex(player->uuid[i * 2]) << 4) | hex(player->uuid[i * 2 + 1]));
                marker->color = ui::LocatorColorFor(uuid);
            }
            s.locator.push_back(*marker);
        }
    }

    void HudScreen::FillHudTabList(ui::HudState& s, GameSession& live) {
        if (!pause.IsOpen())
            pause.players = false;
        s.tabOpen = inputManager.IsDown(Action::PlayerList) && !inputManager.Blocked();
        s.tabEntries.clear();
        s.tabHeader.clear();
        s.tabFooter.clear();
        ui::UiAssets& assets = uiAssets;
        bool modelDrawn = false;
        const auto head = [&](const session::TabPlayer& p) {
            return ui::KeepHead(assets, p.uuid, p.skin.get(), &modelDrawn);
        };
        if (options.chat.heads) {
            const auto& players = live.ServerUi().tabPlayers;
            for (auto& line : s.chatLines) {
                if (line.sender.empty())
                    continue;
                const auto p = std::ranges::find(players, line.sender, &session::TabPlayer::uuid);
                // Who left the list keeps the head that the message came with.
                if (p != players.end())
                    line.headKey = head(*p);
                else if (!assets.HasHead(line.headKey))
                    line.headKey.clear();
                line.textOffset = line.headKey.empty() ? 0.f : 10.f;
            }
        }
        if (!s.tabOpen)
            return;
        std::string badgeKey;
        if (options.perlinBadges && ui::PerlinBadgeSource().width > 0) {
            badgeKey = "perlin:badge";
            if (!assets.HasHead(badgeKey))
                assets.SetHead(badgeKey, ui::PerlinBadgeSource());
        }
        for (const session::TabPlayer& p : PartsOf(s.style).tabPlayers(live, s)) {
            const auto key = head(p);
            const bool perlinUser = p.name == live.Connection().playerName
                                        ? options.showPerlinBadge
                                        : p.skin && brand::IsPerlinSkinId(p.skin->skinId);
            s.tabEntries.push_back({p.javaDisplayName.value_or(p.name), key,
                                    perlinUser ? badgeKey : std::string(), p.javaLatency,
                                    p.javaGameMode == 3});
        }
    }

    void HudScreen::FillHudHeldName(ui::HudState& s) {
        const ui::HudItem& held = s.hotbar[s.selectedSlot];
        if (held.Empty() || hudAnim.toolTimer <= 0 || s.mode == ui::GameMode::Spectator) {
            s.itemName.clear();
            s.itemNameAlpha = 0.0f;
            return;
        }
        const std::string_view shortName = held.name.starts_with("minecraft:")
                                               ? std::string_view(held.name).substr(10)
                                               : std::string_view(held.name);
        const bool customNamed = !held.customName.empty();
        const std::string display = customNamed ? held.customName : uiAssets.ItemName(held.name, held.aux);
        s.itemName =
            PartsOf(s.style).heldName(ui::ItemRarity(shortName, held.enchanted), customNamed, display);
        s.itemNameAlpha = ui::ItemNameAlpha(hudAnim.toolTimer);
        s.itemNameSerial = hudAnim.toolSerial;
    }

    void HudScreen::FillHudTitleText(ui::HudState& s, GameSession& live) {
        auto text = live.ServerUi().CurrentTitle();
        const auto now = TitleTextState::Clock::now();
        const double actionRemaining = text.ActionRemaining(now);
        const double titleRemaining = text.TitleRemaining(now);
        const int actionTicks = static_cast<int>(std::ceil(actionRemaining));
        const int titleTicks = static_cast<int>(std::ceil(titleRemaining));
        s.actionBar = actionTicks > 0 ? std::move(text.actionBar) : std::string{};
        s.actionBarSerial = text.actionSerial;
        s.actionBarEntrance = text.actionEntrance;
        s.actionBarAge = actionTicks > 0 ? TitleTextState::Elapsed(text.actionAt, now) / 20.0 : 0.0;
        s.actionBarAlpha = ui::ActionBarAlpha(actionTicks, static_cast<float>(actionTicks - actionRemaining));
        s.tipVisible = text.TipRemaining(now) > 0;
        s.tipText = std::move(text.tip);
        s.tipSerial = text.tipSerial;
        s.tipAge = s.tipVisible ? TitleTextState::Elapsed(text.tipAt, now) / 20.0 : 0.0;
        s.jukeboxVisible = text.JukeboxRemaining(now) > 0;
        s.jukeboxText = std::move(text.jukebox);
        s.jukeboxSerial = text.jukeboxSerial;
        s.jukeboxAge = s.jukeboxVisible ? TitleTextState::Elapsed(text.jukeboxAt, now) / 20.0 : 0.0;
        s.title = titleTicks > 0 ? std::move(text.title) : std::string{};
        s.recentTitles = std::move(text.recentTitles);
        const auto phase = text.ShownPhase();
        const double phaseRemaining = std::max(0.0, phase.Total() - TitleTextState::Elapsed(phase.at, now));
        const int phaseTicks = titleTicks > 0 ? static_cast<int>(std::ceil(phaseRemaining)) : 0;
        s.titleSerial = phase.serial;
        s.titleAge = titleTicks > 0 ? TitleTextState::Elapsed(phase.at, now) / 20.0 : 0.0;
        s.titleFadeIn = phase.fadeIn;
        s.titleStay = phase.stay;
        s.titleFadeOut = phase.fadeOut;
        s.subtitle = titleTicks > 0 ? std::move(text.subtitle) : std::string{};
        s.titleAlpha = ui::TitleAlpha({phaseTicks, phase.fadeIn, phase.stay, phase.fadeOut},
                                      static_cast<float>(phaseTicks - phaseRemaining));
    }

    void HudScreen::FillHudPickNotice(ui::HudState& s, GameSession& live) {
        if (live.ServerUi().PickItemFlash().at == GuiDataState::Clock::time_point{}) {
            pickNoticeTicks = 0;
            return;
        }
        if (live.ServerUi().guiData.TakeNotice(pickNotice)) {
            // Presentation uses Perlin's existing item-text animation. The
            // producer's two-second availability window is tracked separately.
            pickNoticeTicks = 40;
            ++hudAnim.toolSerial;
        }
        if (pickNoticeTicks <= 0)
            return;
        s.itemName = pickNotice.name + '\n' + pickNotice.effects;
        s.itemNameAlpha = ui::ItemNameAlpha(pickNoticeTicks);
        s.itemNameSerial = hudAnim.toolSerial;
    }

    void HudScreen::FillHudState(ui::HudState& s, GameSession* live, bool preview) {
        s.style = live ? live->Rules().hud : ui::HudStyle::Bedrock;
        s.betaWorld = false;
        s.javaAttackIndicator = -1;
        s.javaHotbarAttack = -1;
        applyModSlotOverlays(s);
        s.visible = options.showHud && (live || preview) && !(replayHidesHud()) && !form.IsOpen() &&
                    !inventory.IsOpen() && !worldCovered(); // the emote wheel shows the HUD, as chat does
        s.tick = preview ? static_cast<uint64_t>(
                               std::chrono::duration<double>(Clock::now().time_since_epoch()).count() * 20.0)
                         : hudAnim.ticks;
        s.inWater = headUnderwater;
        FillHudChat(s);
        if (worldCovered()) {
            s.chatLines.clear();
            s.chatOpen = false;
        }
        if (preview) {
            FillPreviewHud(s);
            return;
        }
        if (!live)
            return;
        FillHudVitals(s, *live);
        s.aimsAtEntity = aimHit && aimHit->kind == AimHit::Kind::Entity;
        ui::SetTooltipJavaProtocol(s.style == ui::HudStyle::Java ? live->Connection().Protocol() : 0);
        const bool attackIndicator = !s.betaWorld && live->Rules().attackCooldown;
        // GuiIngame.renderHotbar / Gui.renderHotbar: drawn with the hotbar in any perspective
        // while the strength (partial tick 0) is below 1.
        if (attackIndicator && options.attackIndicator == "hotbar" && s.visible &&
            s.mode != ui::GameMode::Spectator && !replayCtl.Playing()) {
            const float strength = java::Of(*live).javaPlayer.AttackStrength(0.f);
            if (strength < 1.f)
                s.javaHotbarAttack = std::clamp(static_cast<int>(strength * 19.f), 0, 18);
        }
        if (attackIndicator && options.attackIndicator == "crosshair" && s.visible &&
            s.mode != ui::GameMode::Spectator && camera.mode == PerspectiveMode::FirstPerson &&
            !screens.AnyCoveringOpen() && !replayCtl.Playing() && !inputManager.Raw().TouchInteract()) {
            bool slowAttack = false;
            const float strength = java::Of(*live).javaPlayer.AttackStrength(0.f, &slowAttack);
            bool living = false;
            if (slowAttack && strength >= 1.f && aimHit && aimHit->kind == AimHit::Kind::Entity) {
                entity::Entity target;
                if (live->Entities().Find(aimHit->entity, target)) {
                    living = !target.spectator && target.health != 0 &&
                             (target.isPlayer || target.health > 0 ||
                              target.attributes.contains("minecraft:health") ||
                              target.type == "minecraft:armor_stand");
                }
            }
            s.javaAttackIndicator = ui::AttackIndicator(strength, slowAttack, living);
        }
        FillHudInventory(s, live);
        FillHudLocator(s, *live);
        if (s.betaWorld) {
            s.locatorActive = false;
            s.inWater = s.air < s.maxAir;
        }
        s.hiddenParts = live->ServerUi().HiddenHud();
        FillHudTabList(s, *live);
        FillHudHeldName(s);
        FillHudPickNotice(s, *live);
        if (s.betaWorld) {
            s.itemName.clear();
            s.itemNameAlpha = 0;
        }
        FillHudTitleText(s, *live);
        s.paperDoll = !s.betaWorld && !replayCtl.Playing() && options.paperDoll &&
                      (PaperDollActive(*live) || options.paperDollAlways);
    }

    void HudScreen::TickHud() {
        if (pickNoticeTicks > 0)
            --pickNoticeTicks;
        ui::HudAnimation& a = hudAnim;
        a.ticks++;
        const int tick = static_cast<int>(a.ticks);
        ui::HudState& s = hudState;

        const int health = static_cast<int>(std::ceil(s.health));
        if (!a.haveHealth) {
            a.haveHealth = true;
            a.lastHealth = health;
            a.displayHealth = health;
            a.lastHealthTick = tick;
        }
        if (s.betaWorld && health != a.lastHealth) {
            a.displayHealth = a.lastHealth;
            if (health > a.lastHealth)
                a.blinkUntil = tick + 10;
        }
        if (health < a.lastHealth) {
            a.lastHurtTick = tick;
            a.lastHealthTick = tick;
            a.blinkUntil = tick + 20;
        }
        if (tick - a.lastHealthTick > 20 && (!s.betaWorld || tick >= a.blinkUntil)) {
            a.lastHealth = health;
            a.displayHealth = health;
            a.lastHealthTick = tick;
        }
        a.lastHealth = health;

        const ui::HudItem& held = s.hotbar[s.selectedSlot];
        if (held.Empty()) {
            a.toolTimer = 0;
        } else if (!a.lastTool.Empty() && a.lastTool.name == held.name &&
                   (held.maxDamage > 0 || a.lastTool.aux == held.aux)) {
            if (a.toolTimer > 0)
                a.toolTimer--;
        } else {
            a.toolTimer = 40;
            a.toolSerial++;
        }
        a.lastTool = held;
    }

    void HudScreen::FillFrameHud(FrameContext& f) {
        frame::ProfileScope profile(frame::Profiler::HudState);
        auto& live = f.live;
        auto& preview = loop->preview;
        FillHudState(hudState, live, preview);
        const HudParts& parts = PartsOf(hudState.style);
        // Without a pack for them, the server layer draws the bars.
        if (live && parts.drawsBossBars && hud && hud->Overrides("hud")) {
            // Legacy sessions can derive boss bars from nearby actors.
            auto bars = live->BossBars();
            hudState.bossBars.resize(std::min<size_t>(8, bars.size()));
            for (size_t i = 0; i < hudState.bossBars.size(); ++i) {
                auto& bar = bars[i];
                auto& dest = hudState.bossBars[i];
                dest.title = std::move(bar.title);
                dest.progress = bar.progress;
                dest.color = bar.color;
                dest.overlay = bar.overlay;
            }
        } else {
            hudState.bossBars.clear();
        }
        hudState.sidebarVisible = false;
        if (!live)
            hudState.sidebar.clear();
        if (live) {
            const auto snapshot = live->ScoreboardSnapshot();
            const auto& sb = *snapshot;
            hudState.sidebarVisible = sb.visible && !pause.IsOpen() && hud &&
                                      (!parts.sidebarNeedsPack || hud->Overrides("scoreboard"));
            hudState.sidebarTitle = sb.title;
            hudState.sidebar.resize(sb.rows.size());
            const size_t logLimit = PERLIN_ENV("PERLIN_SCOREBOARD_DEBUG") ? 512 : 16;
            size_t row = 0;
            for (const auto& r : sb.rows) {
                if (logged.size() < logLimit && logged.insert(r.name).second) {
                    std::string shown;
                    for (unsigned char c : r.name)
                        if (c >= 0x20 && c < 0x7F)
                            shown += static_cast<char>(c);
                        else {
                            char hex[8];
                            std::snprintf(hex, sizeof(hex), "\\x%02X", c);
                            shown += hex;
                        }
                    Log("scoreboard", "sidebar row \"{}\" score {}", shown, r.score);
                }
                auto& dest = hudState.sidebar[row++];
                dest.name = r.name;
                dest.score = r.score;
            }
        }
        applyModHud(hudState);
        const auto& effects = options.uiMotion.hud;
        const bool active = options.betterUiAnimations && hudState.visible && live && !preview;
        const double nowMs =
            std::chrono::duration<double, std::milli>(f.frameStart.time_since_epoch()).count();
        const bool smooth = active && effects.hotbar && !hudState.hotbarSelection.enabled;
        const float slot = selection.Sample(hudState.selectedSlot, nowMs, effects, smooth);
        hudState.selectionOffset = slot - hudState.selectedSlot;
        hudState.selectionBelowItems = uiAssets.FromJavaPack("textures/ui/selected_hotbar_slot");
        hudState.itemSlideY = itemSlide.Sample(hudState.itemNameSerial, nowMs, hudState.itemNameAlpha,
                                               effects, active && effects.item && !hudState.itemName.empty());
        hudState.actionSlideY =
            actionSlide.Sample(hudState.actionBarEntrance, nowMs, hudState.actionBarAlpha, effects,
                               active && effects.action && !hudState.actionBar.empty());
    }

    void HudScreen::EnsureUi(FrameContext& f) {
        auto& frameStart = f.frameStart;
        auto& startedAt = loop->startedAt;
        const double nowSeconds = std::chrono::duration<double>(frameStart - startedAt).count();
        if (nowSeconds >= hudRetry && (!hud || hudBootstrap)) {
            const std::string vanillaRoot = options.bedrockSamplesDir + "/repo/resource_pack";
            hudRetry = nowSeconds + 2.0;
            const bool vanillaUi = std::filesystem::exists(vanillaRoot + "/ui/hud_screen.json") &&
                                   !assets::Busy(assets::Samples());
            if (hud && vanillaUi) {
                uiAssets.Configure(vanillaRoot, &levelRenderer->Blocks());
                hud->RequestReload();
                hudBootstrap = false;
            } else if (!hud) {
                if (vanillaUi)
                    uiAssets.Configure(vanillaRoot, &levelRenderer->Blocks());
                auto candidate = std::make_unique<ui::Hud>();
                if (candidate->Initialize(*renderer, vanillaRoot, paths::DataDir(), !vanillaUi)) {
                    candidate->Overlay().SetImageSource(ui::LoadFormImage);
                    hudBootstrap = !candidate->HasLevelUi();
                    hud = std::move(candidate);
                } else {
                    candidate->Shutdown();
                }
            }
        }
    }

    bool HudScreen::PaperDollActive(GameSession& live) {
        if (!dollSelf) {
            paperDollTimer = {};
            return false;
        }
        const entity::Entity& self = *dollSelf;
        uint64_t armor = 1469598103934665603ull;
        for (const auto& piece : player.Equipped().armor) {
            for (const char c : piece.name)
                armor = (armor ^ static_cast<uint8_t>(c)) * 1099511628211ull;
            armor =
                (armor ^ static_cast<uint64_t>(piece.maxDamage > 0 ? 1 : piece.aux + 1)) * 1099511628211ull;
        }
        const auto now = std::chrono::steady_clock::now();
        const double elapsed =
            paperDollTimer.started ? std::chrono::duration<double>(now - paperDollTimer.last).count() : 0.0;
        paperDollTimer.last = now;
        const bool sneaking = self.Has(entity::flag::Sneaking);
        const bool swimming = self.Has(entity::flag::Swimming);
        const bool sprinting = self.Has(entity::flag::Sprinting) && !headUnderwater;
        if (sneaking || swimming || sprinting)
            paperDollTimer.remaining = 1.0;
        else if (live.Player().IsFlying() || self.Has(entity::flag::Gliding))
            paperDollTimer.remaining = 0.35;
        else if (!paperDollTimer.started || paperDollTimer.armor != armor)
            paperDollTimer.remaining = 3.0;
        else
            paperDollTimer.remaining = std::max(0.0, paperDollTimer.remaining - elapsed);
        paperDollTimer.started = true;
        paperDollTimer.armor = armor;
        return paperDollTimer.remaining > 0.0;
    }

    entity::EntityRenderer::FrameIn HudScreen::dollFrame(const FrameContext& f,
                                                         const glm::dvec3& camera) const {
        entity::EntityRenderer::FrameIn in;
        in.bedrockAnimations = options.BedrockAnimations();
        in.bedrockStyle = options.BedrockRendering();
        in.damageTint = options.entityDamageTint;
        in.time = std::chrono::duration<double>(f.frameStart - loop->startedAt).count();
        in.dt = f.dt;
        in.firstPerson = false;
        in.capePhysics = options.capePhysics == "shoulder" ? 2 : options.capePhysics == "off" ? 0 : 1;
        in.ownLeftHanded = options.hand.leftHanded;
        in.camera = camera;
        if (!anim::ClassicThirdPerson(options.BedrockAnimations()) && describeOwnPlayer)
            describeOwnPlayer(f, in);
        return in;
    }

    float HudScreen::dollLift(const entity::Entity& doll) const {
        const bool lying = doll.Has(entity::flag::Swimming) && !doll.Has(entity::flag::Gliding);
        return lying && !anim::ClassicThirdPerson(options.BedrockAnimations()) ? 20.0f : 0.0f;
    }

    void HudScreen::DrawScreenDoll(const entity::EntityRenderer::FrameIn& in, const entity::Entity& actor,
                                   float x, float y, float scale, std::array<int, 4> clip) {
        if ((options.betterUiAnimations || hud->Overlay().ScreenTravels()) && !replayingDolls)
            screenDolls.emplace_back(actor, x, y, scale, clip);
        hud->Overlay().PanelPose().Transform(x, y, scale, clip.data());
        const frame::NoteScope note("player in a menu");
        entityRenderer.RenderDoll(actor, in, x, y, scale, clip.data());
    }

    void HudScreen::DrawPaperDoll(FrameContext& f, int fbW, int fbH) {
        if (!hudState.visible || !dollSelf || !hud || screens.AnyCoveringOpen() || pause.IsOpen() ||
            hudState.mode == ui::GameMode::Spectator)
            return;
        // The paper doll follows its own options only: emoting never brings it up (in first
        // person it used to appear to preview the emote, even with the paper doll turned off).
        if (!hudState.paperDoll)
            return;
        const PaperDollTune tune = tunePaperDoll ? tunePaperDoll() : PaperDollTune{};
        if (tune.hidden)
            return;
        const auto [scale, guiW, guiH] = ui::OverlayViewport(*hud, fbW, fbH);
        const auto placement = ui::PlacePaperDoll(guiW, guiH, scale, options.paperDollScale,
                                                  options.paperDollX, options.paperDollY);
        const entity::Entity& doll = *dollSelf;
        const auto din = dollFrame(f, doll.pos);
        const int clip[4] = {0, 0, fbW, fbH};
        entityRenderer.RenderDoll(doll, din, placement.centerX + tune.dx * scale,
                                  placement.feetY + tune.dy * scale, placement.pixelsPerBlock * tune.scale,
                                  clip, 22.5f + tune.yaw, entity::EntityRenderer::DollTarget::PaperDoll);
    }

    void HudScreen::DrawPackPlayer(FrameContext& f, int fbW, int fbH) {
        const bool container = inventory.IsOpen() && inventory.jsonPanel;
        const bool overlay = form.IsOpen() || container;
        if (!overlay && (!hudState.visible || !f.live))
            return;
        auto& backend = hud->Overlay();
        const auto previews = overlay ? backend.OverlayModels() : backend.HudModels();
        auto local = previews.end();
        if (overlay)
            local = std::ranges::find_if(previews, [](const auto& model) {
                return !model.actorId;
            });
        if (local == previews.end() || !local->turnsWithDrag)
            previewTurn = {};
        if (previews.empty())
            return;
        const auto [scale, guiW, guiH] = ui::OverlayViewport(*hud, fbW, fbH);
        const auto pixels = [scale](float units) {
            return static_cast<int>(std::lround(units * scale));
        };
        const auto clipRect = [&](const ui::UiBackend::ModelPreview& model) {
            return std::array{pixels(model.clipLeft), pixels(model.clipTop),
                              pixels(model.clipRight - model.clipLeft),
                              pixels(model.clipBottom - model.clipTop)};
        };
        const auto din = dollFrame(f, {0, 0, 0});
        const auto target = overlay ? entity::EntityRenderer::DollTarget::Overlay
                                    : entity::EntityRenderer::DollTarget::HudActor;
        constexpr float eyesToFeet = 1.42f;
        const float mouseX = container ? inventory.mouseX : form.mouseX,
                    mouseY = container ? inventory.mouseY : form.mouseY;
        // A live model looks 20 or 40 degrees per unit of angle towards the pointer.
        const auto lookAtPointer = [&](entity::Entity& actor, const ui::UiBackend::ModelPreview& model) {
            constexpr float lookDistance = 40.0f, bodyDegrees = 20.0f, headDegrees = 40.0f;
            const float turn = std::atan((model.x + model.w * 0.5f - mouseX) / lookDistance);
            actor.yaw = turn * bodyDegrees;
            actor.headYaw = turn * headDegrees;
            actor.pitch = -std::atan((model.y + model.h * 0.5f - mouseY) / lookDistance) * bodyDegrees;
        };
        for (const auto& model : previews) {
            if (!model.actorId || !f.live)
                continue;
            entity::Entity actor;
            // The local player has a separate presentation and is not in the remote actor list.
            if (dollSelf && *model.actorId != 0 && *model.actorId == f.live->Movement().SelfUid())
                actor = *dollSelf;
            else if (!f.live->Entities().FindUnique(*model.actorId, actor))
                continue;
            const auto clip = clipRect(model);
            if (model.w <= 0 || model.h <= 0 || clip[2] <= 0 || clip[3] <= 0)
                continue;
            if (overlay && model.followsCursor)
                lookAtPointer(actor, model);
            // The server provides the pose, and the facing of a model that does not follow the pointer.
            // Use screen-space placement independently of its position in the world.
            const float unitsPerBlock = std::min(model.w, model.h);
            const float feetY =
                actor.isPlayer ? model.y + model.h * 0.5f + eyesToFeet * unitsPerBlock : model.y + model.h;
            const float centerX = (model.x + model.w * 0.5f) * scale;
            if (overlay)
                DrawScreenDoll(din, actor, centerX, feetY * scale, unitsPerBlock * scale, clip);
            else
                entityRenderer.RenderDoll(actor, din, centerX, feetY * scale, unitsPerBlock * scale,
                                          clip.data(), std::nullopt, target);
        }
        if (local == previews.end() || !dollSelf)
            return;
        const auto& preview = *local;
        const bool held = container ? inventory.leftDown : form.leftDown;
        // The live model is as many units per block as its control is wide and stands with its eyes
        // near the centre. A paper doll fills its control's height and turns slowly instead.
        constexpr float dollBlocksPerHeight = 2.6f, degreesPerSecond = 45.0f;
        constexpr float degreesPerUnit = 2.0f;
        const float centerX = preview.x + preview.w * 0.5f, centerY = preview.y + preview.h * 0.5f;
        const float unitsPerBlock =
            preview.followsCursor ? std::min(preview.w, preview.h) : preview.h / dollBlocksPerHeight;
        const auto clip = clipRect(preview);
        if (unitsPerBlock <= 0 || clip[2] <= 0 || clip[3] <= 0)
            return;
        const double time = std::chrono::duration<double>(f.frameStart - loop->startedAt).count();
        entity::Entity doll = *dollSelf;
        doll.runtimeId = 0xFFFFFFFFFFFF0010ull;
        doll.pos = {0.0, 0.0, 0.0};
        doll.vehicleUid = 0;
        doll.moveSerial = 1;
        doll.isSelf = true;
        doll.flags &= ~(entity::flag::Riding | entity::flag::Sneaking);
        if (preview.followsCursor) {
            lookAtPointer(doll, preview);
        } else if (preview.turnsWithDrag) {
            auto& turn = previewTurn;
            const bool inside = std::abs(mouseX - centerX) <= preview.w * 0.5f &&
                                std::abs(mouseY - centerY) <= preview.h * 0.5f;
            turn.turning = held && (turn.turning || (inside && !turn.held));
            if (turn.turning && turn.held)
                turn.yaw = std::fmod(turn.yaw - (mouseX - turn.lastX) * degreesPerUnit, 360.0f);
            turn.held = held;
            turn.lastX = mouseX;
            doll.yaw = doll.headYaw = turn.yaw;
            doll.pitch = 0.0f;
        } else {
            doll.yaw = doll.headYaw = static_cast<float>(std::fmod(time * degreesPerSecond, 360.0));
            doll.pitch = 0.0f;
        }
        DrawScreenDoll(din, doll, centerX * scale,
                       (centerY + eyesToFeet * unitsPerBlock - dollLift(doll)) * scale, unitsPerBlock * scale,
                       clip);
    }

    bool HudScreen::HeldMap::Shows(const session::MapView& map, float x, float y, float scale) const {
        const auto same = [](const java::MapIcon& a, const java::MapIcon& b) {
            return a.type == b.type && a.rotation == b.rotation && a.x == b.x && a.z == b.z;
        };
        return !vertices.empty() && left == x && top == y && pixel == scale && pixels == map.pixels &&
               std::ranges::equal(icons, map.javaIcons, same);
    }

    void HudScreen::DrawJavaMap(GameSession& live, int fbW, int fbH) {
        if (!renderer || !PartsOf(hudState.style).showsHeldMap ||
            camera.mode != PerspectiveMode::FirstPerson || screens.AnyCoveringOpen() || worldCovered() ||
            replayHidesHud())
            return;
        const auto& held = hudState.hotbar[hudState.selectedSlot];
        if (held.name != "minecraft:filled_map" || held.Empty()) {
            heldMap = {};
            return;
        }
        auto map = live.ServerUi().Map(held.aux);
        if (!map || map->pixels.size() != 16384)
            return;
        // Show the live map in first person. This is a GUI plane until the Java hand/map model is ported.
        const float size = std::min(fbW * .40f, fbH * .44f), pixel = size / 128.f;
        if (size < 16)
            return;
        const float left = (fbW - size) * .5f, top = fbH - size - std::max(42.f, fbH * .09f);
        auto& vertices = heldMap.vertices;
        auto quad = [&](float x0, float y0, float x1, float y1, uint32_t argb) {
            const uint32_t color =
                (argb & 0xff00ff00u) | ((argb & 0x00ff0000u) >> 16) | ((argb & 0x000000ffu) << 16);
            vertices.push_back({x0, y0, 0, color, 0, 0});
            vertices.push_back({x1, y0, 0, color, 0, 0});
            vertices.push_back({x1, y1, 0, color, 0, 0});
            vertices.push_back({x0, y1, 0, color, 0, 0});
        };
        if (!heldMap.Shows(*map, left, top, pixel)) {
            heldMap.left = left;
            heldMap.top = top;
            heldMap.pixel = pixel;
            heldMap.pixels = map->pixels;
            heldMap.icons = map->javaIcons;
            heldMap.sphere = {};
            vertices.clear();
            quad(left - 4, top - 4, left + size + 4, top + size + 4, 0xffd9c19cu);
            for (int y = 0; y < 128; y++)
                for (int x = 0; x < 128;) {
                    const uint32_t c = map->pixels[y * 128 + x];
                    int end = x + 1;
                    while (end < 128 && map->pixels[y * 128 + end] == c)
                        ++end;
                    if (c >> 24)
                        quad(left + x * pixel, top + y * pixel, left + end * pixel, top + (y + 1) * pixel, c);
                    x = end;
                }
            // Vanilla map icons have signed half-pixel coordinates around the map centre.
            for (const auto& icon : map->javaIcons) {
                const float x = left + (64.f + icon.x * .5f) * pixel, y = top + (64.f + icon.z * .5f) * pixel;
                const float angle = icon.rotation * 6.28318530718f / 16.f;
                const float dx = std::sin(angle) * 3 * pixel, dy = -std::cos(angle) * 3 * pixel;
                const uint32_t c = icon.type == 0 ? 0xfff6f6f6u : icon.type == 1 ? 0xff5599ffu : 0xffe64a3bu;
                quad(x - pixel, y - pixel, x + pixel, y + pixel, c);
                quad(x + dx - pixel * .65f, y + dy - pixel * .65f, x + dx + pixel * .65f,
                     y + dy + pixel * .65f, c);
            }
        }
        auto mesh = renderer->UiCreateFrameQuadMesh(vertices.data(), static_cast<uint32_t>(vertices.size()),
                                                    &heldMap.sphere);
        if (mesh) {
            UiDraw draw;
            draw.mesh = mesh;
            draw.premultiplied = false;
            renderer->UiSubmit(UiLayer::Gui, draw);
            renderer->UiDestroyMesh(mesh);
        }
    }

    void HudScreen::TakeScreenAnimation(GameSession* live) {
        session::ScreenAnimation next;
        if (live)
            next = live->World().TakeScreenAnimation();
        else if (const char* preview = PERLIN_ENV("PERLIN_PREVIEW_SCREENANIM"); !preview)
            screenAnimation = {};
        else if (screenAnimation.effect < 0)
            next = {std::string_view(preview) == "totem" ? session::ScreenAnimation::kTotem
                                                         : std::atoi(preview),
                    Clock::now()};
        if (next.effect < 0)
            return;
        screenAnimation = next;
        if (!activationIcon.texture)
            activationIcon.effect = -1;
        static constexpr const char* kTotemName = "minecraft:totem_of_undying";
        const Equipment& equipment = player.Equipped();
        const ui::HudItem& held = equipment.hotbar[static_cast<size_t>(std::clamp(equipment.selected, 0, 8))];
        activation.item = held.name == kTotemName ? held
                          : equipment.offhand.name == kTotemName
                              ? equipment.offhand
                              : ui::HudItem{.name = kTotemName, .count = 1};
        static thread_local std::mt19937 rng{std::random_device{}()};
        std::uniform_real_distribution<float> random(-1.0f, 1.0f);
        activation.drift.x = random(rng);
        activation.drift.y = random(rng);
    }

    uint32_t HudScreen::ActivationIcon(int effect) {
        if (activationIcon.effect == effect && activationIcon.assets == uiAssets.Generation() &&
            (!activationIcon.texture ||
             renderer->UiTextureState(activationIcon.texture) != RenderContext::UiTextureStatus::Missing))
            return activationIcon.texture;
        if (activationIcon.texture)
            renderer->UiDestroyTexture(activationIcon.texture);
        activationIcon = {effect, uiAssets.Generation(), 0};
        Texture icon;
        ui::EffectInfo info;
        const auto effectIcon = [&] {
            if (!ui::GetEffectInfo(effect, info))
                return false;
            const std::string name = info.texture, extracted = "effect_" + name + ".png";
            std::string bytes;
            return uiAssets.PackImage("textures/ui/" + name + "_effect", icon) ||
                   (resources::Read(extracted, bytes) &&
                    LoadTextureMemory(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(),
                                      icon));
        };
        const bool found = effect == session::ScreenAnimation::kTotem
                               ? uiAssets.ItemIcon("minecraft:totem_of_undying;0", icon)
                               : effectIcon();
        if (found && icon.width > 0 && icon.height > 0)
            activationIcon.texture =
                renderer->UiCreateTexture(icon.width, icon.height, icon.pixels.data(), false);
        return activationIcon.texture;
    }

    void HudScreen::DrawScreenAnimation(GameSession* live, int fbW, int fbH) {
        TakeScreenAnimation(live);
        if (screenAnimation.effect < 0)
            return;
        const float t = std::chrono::duration<float>(Clock::now() - screenAnimation.started).count() /
                        ui::kScreenAnimationSeconds;
        if (t >= 1.0f) {
            screenAnimation = {};
            return;
        }
        if (!renderer || !options.showHud || worldCovered() || replayHidesHud())
            return;
        if (drawActivatedItem &&
            !ui::FlatScreenAnimation(screenAnimation.effect == session::ScreenAnimation::kTotem,
                                     options.BedrockAnimations())) {
            const auto gui = ui::OverlayViewport(*hud, fbW, fbH);
            drawActivatedItem(activation.item, glm::scale(glm::mat4(1.0f), glm::vec3(gui.scale)) *
                                                   ui::JavaActivationPose(t, gui.w, gui.h, activation.drift));
            return;
        }
        const auto pose = ui::BedrockActivation(t, static_cast<float>(fbW), static_cast<float>(fbH));
        const uint32_t texture = pose.light > 0.0f ? ActivationIcon(screenAnimation.effect) : 0;
        if (!texture)
            return;
        const uint32_t color = PackColor(pose.light, pose.light, pose.light);
        constexpr glm::vec2 uv[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        UiVertex corners[4];
        for (size_t i = 0; i < 4; i++)
            corners[i] = {pose.corners[i].x, pose.corners[i].y, 0, color, uv[i].x, uv[i].y};
        UiDraw draw;
        draw.mesh = renderer->UiCreateFrameQuadMesh(corners, 4, nullptr);
        if (!draw.mesh)
            return;
        draw.texture = texture;
        draw.premultiplied = false;
        draw.blend = 1;
        draw.alphaCutoff = 0.1f;
        renderer->UiSubmit(UiLayer::Gui, draw);
        renderer->UiDestroyMesh(draw.mesh);
    }

    void HudScreen::RenderInterface(FrameContext& f, int fbW, int fbH) {
        static const BlockEntityStore noBlockEntities;
        Level* level = f.live ? &f.live->NetLevel() : loop->previewLevel.get();
        std::unique_ptr<WorldVolumeView::Frame> frame;
        const auto paint = [&](const ui::UiBackend::VolumeDraw& draw) {
            if (!level || !renderer || !levelRenderer)
                return;
            if (!frame) {
                auto actorFrame = dollFrame(f, {0, 0, 0});
                actorFrame.partialTick = player.PartialTick();
                frame.reset(new WorldVolumeView::Frame{
                    .renderer = *renderer,
                    .levelRenderer = *levelRenderer,
                    .entityRenderer = entityRenderer,
                    .level = *level,
                    .blockEntities = f.live ? f.live->BlockEntities() : noBlockEntities,
                    .shulkerLid = f.live ? f.live->Rules().shulkerLid : physics::ShulkerLidRules{},
                    .actors = loop->frameEntities,
                    .self = dollSelf ? &*dollSelf : nullptr,
                    .lightmap = f.params.lightmap,
                    .actorFrame = std::move(actorFrame),
                    .now = f.frameStart,
                    .width = fbW,
                    .height = fbH});
            }
            worldVolumes.Paint(*frame, draw);
        };
        hud->Overlay().SetVolumePainter(paint);
        {
            const frame::NoteScope note("interface drawing");
            hud->Render();
        }
        hud->Overlay().SetVolumePainter({});
        if (renderer)
            worldVolumes.EndFrame(*renderer, f.frameStart);
    }

    void HudScreen::Present(FrameContext& f, int fbW, int fbH) {
        auto& live = f.live;
        const auto viewport = ui::OverlayViewport(*hud, fbW, fbH);
        lastGuiW = viewport.w;
        lastGuiH = viewport.h;
        drawModTint(fbW, fbH);
        // This model belongs to the HUD player-renderer control. Render its
        // 3-D part first, then compose the normal 2-D HUD controls and debug
        // overlay at their normal layers. It does not become a world entity.
        DrawPaperDoll(f, fbW, fbH);
        drawModGfx(fbW, fbH, true);
        if (live)
            DrawJavaMap(*live, fbW, fbH);
        DrawScreenAnimation(live, fbW, fbH);
        RenderInterface(f, fbW, fbH);
        drawModGfx(fbW, fbH, false);
        if (hud->Overlay().ScreenFadesOut()) {
            replayingDolls = true;
            for (const ScreenDoll& doll : screenDolls)
                DrawScreenDoll(dollFrame(f, {0, 0, 0}), doll.entity, doll.centerX, doll.feetY,
                               doll.pixelsPerBlock, doll.clip);
            replayingDolls = false;
        } else
            screenDolls.clear();
        DrawPackPlayer(f, fbW, fbH);
        if (live && drawModDolls)
            drawModDolls(dollFrame(f, {0, 0, 0}), fbW, fbH);
        const bool creativeUi =
            hudState.mode == ui::GameMode::Creative || PERLIN_ENV("PERLIN_PREVIEW_CREATIVE");
        if (inventory.IsOpen() && dollSelf && inventory.ShowsPlayer(creativeUi)) {
            const auto [scale, guiW, guiH] = ui::OverlayViewport(*hud, fbW, fbH);
            const bool creativeDoll = creativeUi;
            const float px =
                            static_cast<float>(creativeDoll ? (guiW - ui::kCreativeW) / 2
                                                            : (guiW - ui::kInvPanelW) / 2 +
                                                                  (inventory.book.open ? ui::kBookShift : 0)),
                        py = static_cast<float>(creativeDoll ? (guiH - ui::kCreativeH) / 2
                                                             : (guiH - ui::kInvPanelH) / 2);
            const float centerX = creativeDoll ? px + 89.0f : px + 51.0f,
                        centerY = creativeDoll ? py + 27.5f : py + 43.0f;
            const auto din = dollFrame(f, {0, 0, 0});
            const float f = std::atan((centerX - inventory.mouseX) / 40.0f),
                        g = std::atan((centerY - inventory.mouseY) / 40.0f);
            entity::Entity doll = *dollSelf;
            doll.runtimeId = 0xFFFFFFFFFFFF0002ull;
            doll.pos = {0.0, 0.0, 0.0};
            doll.yaw = f * 20.0f * 1.0f;
            doll.headYaw = f * 40.0f;
            doll.pitch = -g * 20.0f;
            doll.moveSerial = 1;
            doll.isSelf = true;
            doll.flags &= ~entity::flag::Sneaking;
            const float dollScale = creativeDoll ? 20.0f : 30.0f;
            const std::array clip = {static_cast<int>((creativeDoll ? px + 73 : px + 26) * scale),
                                     static_cast<int>((creativeDoll ? py + 6 : py + 8) * scale),
                                     static_cast<int>((creativeDoll ? 32 : 49) * scale),
                                     static_cast<int>((creativeDoll ? 43 : 70) * scale)};
            DrawScreenDoll(din, doll, (creativeDoll ? px + 89.0f : px + 50.5f) * scale,
                           (centerY + (1.8f / 2.0f + 0.0625f) * dollScale - dollLift(doll)) * scale,
                           dollScale * scale, clip);
        }
        if (inventory.IsOpen() && inventory.ShowsMount() && live) {
            const int64_t mountRuntime = live->Carried().inventory.horseEntity;
            const int64_t riding = live->Movement().RidingUid();
            entity::Entity doll;
            if (live->Entities().Find(static_cast<uint64_t>(mountRuntime), doll) ||
                (riding != 0 && live->Entities().FindUnique(riding, doll))) {
                const auto [scale, guiW, guiH] = ui::OverlayViewport(*hud, fbW, fbH);
                const float px = static_cast<float>((guiW - ui::kInvPanelW) / 2),
                            py = static_cast<float>((guiH - ui::kInvPanelH) / 2);
                doll.runtimeId = 0xFFFFFFFFFFFF0003ull;
                doll.pos = {0.0, 0.0, 0.0};
                doll.vehicleUid = 0;
                doll.flags &= ~(entity::flag::Riding | entity::flag::Sneaking);
                const auto din = dollFrame(f, {0, 0, 0});
                const float f = std::atan((px + 52.0f - inventory.mouseX) / 40.0f),
                            g = std::atan((py + 43.0f - inventory.mouseY) / 40.0f);
                doll.yaw = 0.0f + f * 20.0f;
                doll.headYaw = f * 40.0f;
                doll.pitch = -g * 20.0f;
                doll.moveSerial = 1;
                const std::array clip = {static_cast<int>((px + 26) * scale),
                                         static_cast<int>((py + 17) * scale), static_cast<int>(52 * scale),
                                         static_cast<int>(53 * scale)};
                DrawScreenDoll(din, doll, (px + 52.0f) * scale, (py + 65.0f) * scale, 22.0f * scale, clip);
            }
        }
        if (const ui::HudItem* shown = inventory.StandItem()) {
            const auto [scale, guiW, guiH] = ui::OverlayViewport(*hud, fbW, fbH);
            const float px = static_cast<float>((guiW - ui::kInvPanelW) / 2),
                        py = static_cast<float>((guiH - ui::kInvPanelH) / 2);
            constexpr float pixelsPerBlock = 25.0f, turn = 30.0f;
            const std::array clip = {static_cast<int>((px + 115) * scale),
                                     static_cast<int>((py + 14) * scale), static_cast<int>(54 * scale),
                                     static_cast<int>(66 * scale)};
            DrawScreenDoll(dollFrame(f, {0, 0, 0}), StandWearing(*shown, turn), (px + 141.0f) * scale,
                           (py + 75.0f) * scale, pixelsPerBlock * scale, clip);
        }
        ui::CursorLayers cursor;
        // A replay only aims through the eyes of the player who recorded it.
        const bool aims = !replayCtl.Playing() || (replayThroughEyes() && !replayHidesHud());
        if (options.showHud && aims && !screens.AnyCoveringOpen() && !hud->Overlay().ExitOverlayVisible() &&
            !worldCovered() &&
            (camera.mode == PerspectiveMode::FirstPerson || options.thirdPersonCrosshair) &&
            hudState.mode != ui::GameMode::Spectator && !inputManager.Raw().TouchInteract() &&
            // A Java pack's 15x15 crosshair keeps its own placement on Bedrock servers too.
            hud->Cursor(hudState.betaWorld || hudState.style == ui::HudStyle::Java ||
                            (levelRenderer && levelRenderer->JavaCrosshair()),
                        hudState.javaAttackIndicator, cursor)) {
            // It marks where the player aims, so it stays in the middle of the screen, not of the interface.
            int width = 0, height = 0;
            renderer->FramebufferSize(width, height);
            for (ui::CursorQuad& quad : cursor.quads) {
                quad.x += static_cast<float>(std::max(0, width - fbW)) * 0.5f;
                quad.y += static_cast<float>(std::max(0, height - fbH)) * 0.5f;
            }
            renderer->DrawHudCursor(cursor);
        }
    }
}
