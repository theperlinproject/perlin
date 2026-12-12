#include "client/ui/GuiViewport.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/application/PerlinFrame.hpp"
#include "client/systems/renderer/CustomSky.hpp"
#include "client/systems/resources/AssetJobs.hpp"
#include "util/Log.hpp"
#include "util/Platform.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>

namespace perlin {
    void Perlin::UpdateHudAndScreens(FrameContext& f) {
        auto& live = f.live;
        hudScreen.EnsureUi(f);
        if (hud) {
            int fbW = 0, fbH = 0;
            renderer->FramebufferSize(fbW, fbH);
            frame::ProfileScope hudScope(frame::Profiler::Hud);
            hud->Update(hudState, fbW, fbH, replayStudio.GuiScaleOption(fbW, fbH));
            if (pause.optionsUi.touchEditing) {
                if (!pause.optionsUi.touchEditHidden) {
                    pause.optionsUi.touchEditHidden = true;
                    hud->Overlay().ClearOverlay();
                }
            } else {
                pause.optionsUi.touchEditHidden = false;
                bool replaced = false;
                UpdateServerLayer(*hud, live, fbW, fbH);
                screen::Frame frame{*hud, live, fbW, fbH};
                screens.Update(frame, [&](screen::Id id) {
                    if (!modHost.ReplaceScreen(static_cast<abi::ScreenRoute>(id),
                                               static_cast<int>(hud->GuiWidth()),
                                               static_cast<int>(hud->GuiHeight())))
                        return false;
                    if (hud->Overlay().HasOverlay())
                        hud->Overlay().ClearOverlay();
                    replaced = true;
                    return true;
                });
                modHost.UpdateModLayer(*hud, replaced);
            }
            const bool titleUp = !pause.optionsUi.touchEditing && screens.TookFrame(screen::Id::Title);
            {
                {
                    bool keyboard = chat.IsOpen() || (form.IsOpen() && form.WantsBookKeyboard());
                    if (titleUp) {
                        using Page = ui::TitlePage;
                        const bool server = title.page == Page::Edit || title.page == Page::Direct;
                        const bool serverText =
                            !perlin::platform::kMobile || (!title.protocolOpen && title.focus != 2);
                        keyboard = keyboard || (server && serverText) || title.page == Page::AddRealm ||
                                   title.page == Page::AccountName || title.page == Page::ReplayRename;
#ifdef PERLIN_MOBILE
                        const bool creating = title.page == Page::CreateWorld &&
                                              (title.createTab == 0 || title.createTab == 1) &&
                                              title.createFocus == title.createTab;
                        keyboard = keyboard || creating ||
                                   (title.page == Page::Worlds && title.worldSearchFocus) ||
                                   title.page == Page::EditWorld || title.page == Page::SuperflatWorld;
#endif
                    }
                    if (form.IsOpen() && form.model.focus >= 0 &&
                        static_cast<size_t>(form.model.focus) < form.model.elements.size())
                        keyboard =
                            keyboard || form.model.elements[static_cast<size_t>(form.model.focus)].kind ==
                                            ui::FormElement::Kind::Input;
#ifdef PERLIN_MOBILE
                    if (inventory.IsOpen() && inventory.wantsKeyboard)
                        keyboard = true;
                    if (pause.IsOpen() && pause.optionsUi.bindCapture < 0 && pause.optionsUi.typingRow >= 0)
                        keyboard = true;
#else
                    if (inventory.IsOpen() && inventory.creative.tab == ui::kCreativeSearchTab)
                        keyboard = true;
#endif
                    this->input.SetKeyboard(keyboard);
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
        }
        if (!replayCtl.Playing() && !replayStudio.EditorVisible() && !replayStudio.Exporting()) {
            const bool gameplay = live && !WorldCovered() && !screens.AnyCoveringOpen() && !chat.IsOpen() &&
                                  !screens.IsOpen(screen::Id::Bed) && !input.TextMode() &&
                                  !input.FreeCursor();
            if (!gameplay)
                input.TakeFocusPause();
            CaptureCursor(gameplay);
        }
    }

    void Perlin::UpdateTouch(FrameContext& f) {
        auto& width = f.width;
        auto& height = f.height;
        auto& live = f.live;
        auto& preview = loop->preview;
        TouchState touchState;
        touchState.flying = player.Flying();
        touchState.inWater = player.InWater() && !player.State().onGround;
        touchState.riding = live && live->Movement().RidingUid() != 0;
        touchState.editing =
            pause.optionsUi.touchEditing || PERLIN_ENV("PERLIN_PREVIEW_TOUCH_EDIT") != nullptr;
        touchState.hudScale = hud ? hud->Scale() : 0;
        touchState.scale = options.touchScale;
        touchState.opacity = options.touchOpacity;
        touchState.dpad = PERLIN_ENV("PERLIN_PREVIEW_JOYSTICK") ? false : options.touchDpad;
        touchState.interaction = options.touchInteraction;
        if (const char* m = PERLIN_ENV("PERLIN_PREVIEW_INTERACTION"))
            touchState.interaction = std::clamp(std::atoi(m), 0, 1);
        touchState.circleSize = options.touchCircleSize;
        touchState.holdDelay = options.touchHoldDelay;
        touchState.dpadGap = options.touchDpadGap;
        touchState.debugButtons = options.touchDebugButtons;
        touchState.leftHanded = options.touchLeftHanded;
        touchState.invertY = options.touchInvertY;
        touchState.circle = options.touchCircle;
        touchState.sensitivity = options.touchSensitivity;
        touchState.layout = options.touchLayout;
        for (size_t a = 0; a < kActionCount; a++)
            touchState.bindings[a] = options.GetKey(static_cast<Action>(a));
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
        const bool previewTouch = preview && PERLIN_ENV("PERLIN_PREVIEW_TOUCH");
        if (previewTouch) {
            static TouchControls previewControls;
            previewControls.SetViewport(width, height);
            previewControls.SetState(touchState);
            if (PERLIN_ENV("PERLIN_PREVIEW_CIRCLE")) {
                static Input previewInput;
                static bool pressed = false;
                if (!pressed) {
                    pressed = true;
                    previewInput.SetCaptured(true);
                    previewControls.Update(previewInput);
                    previewControls.FingerDown(previewInput, 1, static_cast<float>(width) * 0.62f,
                                               static_cast<float>(height) * 0.45f);
                }
                previewControls.Update(previewInput);
            }
            previewControls.Draw(*renderer, true);
        } else if (pause.optionsUi.touchEditing ||
                   (live && hud && !asset.IsOpen() && !death.IsOpen() && !pause.IsOpen() &&
                    !inventory.IsOpen() && !WorldCovered())) {
            platform->DrawTouchOverlay(*renderer);
        }
        platform->DrawPointerOverlay(*renderer);
    }
}
