#include "client/application/ClientApplication.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/bindings/TouchState.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/screen/PauseNavigation.hpp"
#include "client/systems/player/InteractionRules.hpp"
#include "client/systems/renderer/CustomSky.hpp"
#include "client/systems/renderer/FrameContext.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/systems/resources/AssetJobs.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/text/TextTokens.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/ui/ProfileImages.hpp"
#include "client/ui/ServerLayer.hpp"
#include "util/Clock.hpp"
#include "util/FileIo.hpp"
#include "util/Log.hpp"
#include "util/Platform.hpp"
#include "util/Strings.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_set>

namespace perlin {
    void ClientApplication::updateProfileImages(const GameSession* live) {
        auto& images = ui::ProfileImages::Instance();
        if (live) {
            // The recorded player is in the recorded list. The one who watches has nothing to do with it.
            const bool own = !replayCtl.Playing() && dollSelf;
            images.Update(live->ServerUi().tabPlayers,
                          own ? std::string_view(live->Connection().onlineCreds.xuid) : std::string_view(),
                          own ? dollSelf->skin : nullptr);
        } else {
            images.Update({}, {}, nullptr);
        }
        images.Release([this](const std::string& source) {
            return hud->Overlay().ReleaseImage(source);
        });
        hudState.profileImages = images.Revision();
    }

    // Leaves the edges of the screen free that the player asked for. The sizes become those of the interface.
    void ClientApplication::PlaceInterface(int& fbW, int& fbH) {
        const auto& wanted = options.safeArea;
        const UiArea chosen = wanted.In(fbW, fbH);
        input.SetChosenInsets(wanted.chosen ? std::optional(Input::Insets{
                                                  static_cast<float>(chosen.x), static_cast<float>(chosen.y),
                                                  static_cast<float>(fbW - chosen.x - chosen.w),
                                                  static_cast<float>(fbH - chosen.y - chosen.h)})
                                            : std::nullopt);
        // The replay studio draws its picture between its own controls and keeps to the edges by itself.
        // The page that sets the area shows all of the screen.
        const bool whole = replayCtl.Playing() || replayStudio.Exporting() ||
                           (pause.IsOpen() && pause.view == pause_view::kSafeArea);
        const UiArea area = whole ? UiArea{} : chosen;
        const bool full = !area.w || !area.h || (area.w == fbW && area.h == fbH);
        uiArea = full ? UiArea{} : area;
        renderer->SetUiArea(uiArea);
        input.SetAreaCorner(uiArea.x, uiArea.y);
        if (!full) {
            fbW = area.w;
            fbH = area.h;
        }
    }

    void ClientApplication::updateHudAndScreens(FrameContext& f) {
        auto& live = f.live;
        if (f.bedrockSleepTime) {
            const float opacity = entity::bedrock::SleepingFade(*f.bedrockSleepTime);
            const auto alpha = static_cast<uint32_t>(std::lround(255.0f * opacity));
            if (alpha != 0) {
                const auto color = (alpha << 24) | 0x201010u;
                int fbW = 0, fbH = 0;
                renderer->FramebufferSize(fbW, fbH);
                const float w = static_cast<float>(fbW), h = static_cast<float>(fbH);
                const UiVertex vertices[] = {{0, 0, 0, color, 0, 0},
                                             {w, 0, 0, color, 0, 0},
                                             {w, h, 0, color, 0, 0},
                                             {0, h, 0, color, 0, 0}};
                UiDraw draw;
                draw.mesh = renderer->UiCreateFrameQuadMesh(vertices, 4);
                draw.premultiplied = false;
                draw.blend = 1;
                draw.wholeScreen = true;
                renderer->UiSubmit(UiLayer::Gui, draw);
            }
        }
        notifications.dismiss = {};
        hudScreen.EnsureUi(f);
        if (hud) {
            int fbW = 0, fbH = 0;
            renderer->FramebufferSize(fbW, fbH);
            PlaceInterface(fbW, fbH);
            hud->SetExactScale(replayStudio.ExactGuiScale());
            frame::ProfileScope hudScope(frame::Profiler::Hud);
            const bool pointerUi = !input.Captured() || input.TextMode() || input.FreeCursor() || !live ||
                                   screens.AnyCoveringOpen();
            hud->Overlay().SetPrimaryDown(pointerUi && input.MenuPrimaryDown());
            {
                const auto& prefs = options.hudPreferences;
                uiFont.PreferUnicode(options.forceUnicode);
                hudState.fpsCounter =
                    prefs.showFps && live && !debugOverlay.state.on ? debugOverlay.state.fps : 0;
                hudState.hardwareLines = prefs.showHardware && live && !debugOverlay.state.on
                                             ? debugOverlay.HardwareLines()
                                             : std::vector<std::string>{};
                hudState.hudOpacity = prefs.opacity;
                hudState.hudTextBackground = prefs.textBackground ? prefs.backgroundOpacity : 0;
                hudState.hudContrast = prefs.highContrast;
                hudState.actionBarBackground = options.actionBarBackground;
                hudState.animateChat = options.betterUiAnimations;
                const bool animateMenus = options.betterUiAnimations && !prefs.reduceMotion;
                hud->Overlay().SetScreenFades(animateMenus);
                if (animateMenus)
                    hud->Overlay().SetPanelMotion(options.uiMotion.AllPanels());
            }
            updateProfileImages(live);
            {
                const frame::NoteScope note("hud update");
                hud->Update(hudState, fbW, fbH, replayStudio.GuiScaleOption(fbW, fbH));
            }
            if (pause.optionsUi.touchEditing) {
                if (!pause.optionsUi.touchEditHidden) {
                    pause.optionsUi.touchEditHidden = true;
                    hud->Overlay().ClearOverlay();
                }
            } else {
                pause.optionsUi.touchEditHidden = false;
                bool replaced = false;
                updateServerLayer(*hud, live, fbW, fbH);
                screen::Frame frame{*hud, live, fbW, fbH};
                const auto canReplace = [this](screen::Id id) {
                    return id != screen::Id::Emotes &&
                           modHost.hasScreenReplacement(static_cast<abi::ScreenRoute>(id));
                };
                {
                    frame::NoteScope note("screens");
                    screens.Update(frame, canReplace, [&](screen::Id id) {
                        if (!modHost.ReplaceScreen(static_cast<abi::ScreenRoute>(id),
                                                   static_cast<int>(hud->GuiWidth()),
                                                   static_cast<int>(hud->GuiHeight())))
                            return false;
                        if (hud->Overlay().HasOverlay())
                            hud->Overlay().ClearOverlay();
                        replaced = true;
                        return true;
                    });
                    if (const auto shown = screens.FrameOwner())
                        note.Rename(screen::Name(*shown));
                }
                if (emoteScreen.IsOpen() && !screens.TookFrame(screen::Id::Emotes))
                    screens.Close(emoteScreen);
                const frame::NoteScope note("mod layer");
                modHost.UpdateModLayer(*hud, replaced);
            }
            const bool titleUp =
                !pause.optionsUi.touchEditing && !asset.IsOpen() && screens.TookFrame(screen::Id::Title);
            {
                {
                    bool keyboard = chat.IsOpen() || emoteScreen.WantsKeyboard() || pause.WantsKeyboard() ||
                                    replayStudio.WantsKeyboard() || (form.IsOpen() && form.WantsKeyboard());
                    if (titleUp) {
                        using Page = ui::TitlePage;
                        const bool server = title.page == Page::Edit || title.page == Page::Direct;
                        const bool serverText =
                            !perlin::platform::kMobile || (!title.protocolOpen && title.focus != 2);
                        bool box = (server && serverText) || title.page == Page::AddRealm ||
                                   title.page == Page::AccountName || title.page == Page::ReplayRename;
#ifdef PERLIN_MOBILE
                        const bool creating = title.page == Page::CreateWorld &&
                                              (title.createTab == ui::world_creation::kGameTab ||
                                               title.createTab == ui::world_creation::kWorldTab) &&
                                              title.createFocus == title.createTab;
                        box = box || creating || title.page == Page::EditWorld ||
                              title.page == Page::SuperflatWorld ||
                              (title.page == Page::Worlds && title.worldSearchFocus);
#endif
                        keyboard = keyboard || (box && title.typing) ||
                                   (title.page == Page::Accounts && title.accountPanel.focused);
                    }
                    if (form.IsOpen() && form.model.focus >= 0 &&
                        static_cast<size_t>(form.model.focus) < form.model.elements.size())
                        keyboard =
                            keyboard || form.model.elements[static_cast<size_t>(form.model.focus)].kind ==
                                            ui::FormElement::Kind::Input;
#ifdef PERLIN_MOBILE
                    if (inventory.IsOpen() && inventory.wantsKeyboard)
                        keyboard = true;
#else
                    if (inventory.IsOpen() && inventory.creative.tab == ui::kCreativeSearchTab)
                        keyboard = true;
#endif
                    this->input.SetKeyboard(keyboard || modHost.WantsTextInput());
                    this->input.SetTextAtBottom(chat.IsOpen());
                    inputManager.SetPrivateScreen(titleUp && (title.page == ui::TitlePage::Accounts ||
                                                              title.page == ui::TitlePage::AccountName ||
                                                              title.page == ui::TitlePage::AccountSignIn));
                }
                const bool pressed = this->input.IsMouseDown(0);
                std::string clickName;
                float clickVolume = 1.0f, clickPitch = 1.0f;
                if (pressed && !uiClickWasDown && !chat.IsOpen() &&
                    hud->Overlay().OverlayHoverClickSound(clickName, clickVolume, clickPitch))
                    sounds.PlayNamed(clickName, {camera.x, camera.y, camera.z}, clickVolume, clickPitch,
                                     false);
                uiClickWasDown = pressed;
            }
            hudScreen.Present(f, fbW, fbH);
            replayStudio.DrawFilmTexts(*hud);
            {
                ui::NoticeScope scope{};
                if (!notifications.Empty()) {
                    using screen::Id;
                    scope.screenId = screens.notificationTarget();
                    if (scope.screenId == Id::Title) {
                        scope.page = static_cast<int>(title.page);
                        if (title.page == ui::TitlePage::Servers)
                            scope.detail = static_cast<uint32_t>(title.tab);
                    } else if (scope.screenId == Id::Pause) {
                        scope.page = pause.view;
                        if (pause.view == pause_view::kOptions)
                            scope.detail = pause.optionsUi.page == options_page::kMain
                                               ? 100u + static_cast<uint32_t>(pause.panel.page)
                                               : pause.optionsUi.page;
                    } else if (scope.screenId == Id::Form)
                        scope.detail = form.model.id;
                    scope.inWorld = live && !scope.Hud() && !titleScreen.active;
                }
                const bool visible =
                    !pause.optionsUi.touchEditing && !replayStudio.Exporting() &&
                    (!scope.Hud() || (live && options.showHud && hudState.visible && !worldCovered()));
                auto card = notifications.Tick(ui::Notifications::Clock::now(), scope, visible,
                                               options.hudPreferences.notificationSeconds * 1000);
                if (!options.betterUiAnimations || options.hudPreferences.reduceMotion)
                    card.offset = 0;
                notifications.dismiss = hud->Overlay().RenderNotification(
                    card, !scope.Hud(), pointerUi ? input.MouseX() : -1.f, pointerUi ? input.MouseY() : -1.f,
                    titleUp && title.page == ui::TitlePage::Main);
            }
            if (dollSelf && (emoteScreen.IsOpen() || hud->Overlay().ExitingEmoteWheel()))
                emoteScreen.DrawPreview(entityRenderer, *dollSelf,
                                        std::chrono::duration<double>(f.frameStart - loop->startedAt).count(),
                                        f.dt, hud->Overlay().PanelPose());
        }
        if (!replayCtl.Playing() && !replayStudio.EditorVisible() && !replayStudio.Exporting()) {
            const bool gameplay = live && !worldCovered() && !screens.AnyCoveringOpen() && !chat.IsOpen() &&
                                  !screens.IsOpen(screen::Id::Bed) && !input.TextMode() &&
                                  !input.FreeCursor();
            if (!gameplay)
                input.TakeFocusPause();
            captureCursor(gameplay);
        }
    }

    void ClientApplication::updateTouch(FrameContext& f) {
        auto& width = f.width;
        auto& height = f.height;
        auto& live = f.live;
        TouchState& touchState = frameLocals.touchState;
        touchState.bindings = options.keys;
        ui::SetTextTokenInput(
            {!live || live->hasBedrockContent(), input.ActiveDevice(), options.keys, options.padKeys});
        touchState.cameraOnly = replayCtl.Playing();
        touchState.flying = player.Flying() || touchState.cameraOnly;
        touchState.inWater = player.InWater() && !player.State().onGround;
        touchState.riding = live && live->Movement().RidingUid() != 0;
        touchState.editing = pause.optionsUi.touchEditing;
        touchState.hotbarScale = options.hotbarScale;
        touchState.hudScale = hud ? hud->Unit() : 0;
        touchState.area = uiArea;
        touchState.keepsToArea = options.safeArea.chosen;
        if (hud)
            touchState.slotButtons = hud->SlotButtons();
        touchState.scale = options.touchScale;
        touchState.opacity = options.touchOpacity;
        touchState.dpad = options.touchDpad;
        touchState.autoSprint = options.touchAutoSprint;
        touchState.floatingStick = options.touchFloatingStick;
        touchState.interaction = options.touchInteraction;
        touchState.circleSize = options.touchCircleSize;
        touchState.holdDelay = options.touchHoldDelay;
        const auto breaking = localBreak();
        touchState.breaking = breaking.active ? breaking.progress : 0;
        touchState.aimsAtNothing = interaction.aimHit.kind == AimHit::Kind::None;
        touchState.dpadGap = options.touchDpadGap;
        touchState.debugButtons = options.touchDebugButtons;
        touchState.hudHidden = !options.showHud || !hudState.Shows(ui::HudElement::TouchControls);
        touchState.leftHanded = options.touchLeftHanded;
        touchState.invertY = options.touchInvertY;
        touchState.circle = options.touchCircle;
        touchState.sensitivity = options.touchSensitivity;
        if (touchState.layout != options.touchLayout)
            touchState.layout = options.touchLayout;
        platform->SetTouchState(touchState);
        std::map<std::string, TouchPlace> edited;
        if (platform->TakeTouchLayout(edited)) {
            options.touchLayout = edited;
            options.Save();
            pause.optionsUi.touchEditing = false;
            pause.optionsUi.touchEditSeen = false;
            pause.optionsUi.signature.clear();
        } else if (pause.optionsUi.touchEditing) {
            if (platform->TouchEditing()) {
                pause.optionsUi.touchEditSeen = true;
            } else if (pause.optionsUi.touchEditSeen) {
                pause.optionsUi.touchEditing = false;
                pause.optionsUi.touchEditSeen = false;
                pause.optionsUi.signature.clear();
            }
        }
        if (previewScene.showsTouch(*loop)) {
            previewScene.drawTouch(touchState, width, height, *renderer);
        } else if (pause.optionsUi.touchEditing ||
                   (live && hud && !asset.IsOpen() && !death.IsOpen() && !pause.IsOpen() &&
                    !inventory.IsOpen() && !emoteScreen.IsOpen() && !worldCovered())) {
            platform->DrawTouchOverlay(*renderer);
        }
        platform->DrawPointerOverlay(*renderer);
    }
}
