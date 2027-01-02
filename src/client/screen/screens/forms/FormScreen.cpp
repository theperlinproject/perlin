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
#include "client/ui/ProfileImages.hpp"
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
#include "network/http/Http.hpp"
#include "util/Log.hpp"
#include "util/TaskGroup.hpp"

namespace perlin::screen {
    namespace {
        std::string FormDumpName(const std::string& title) {
            std::string name;
            for (const char c : str::StripFormatting(title))
                if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')
                    name += c;
                else if (!name.empty() && name.back() != '_')
                    name += '_';
            if (name.size() > 60)
                name.resize(60);
            return name;
        }
    }

    std::string FormScreen::TypedShortcut(const std::vector<InputManager::Typed>& typed) const {
        constexpr int hotbarKeys = 9;
        for (const auto& event : typed) {
            if (event.repeat)
                continue;
            for (int key = 0; key < hotbarKeys; ++key)
                if (MatchesBinding(host.options, event,
                                   static_cast<Action>(static_cast<int>(Action::Hotbar1) + key)))
                    if (std::string command = ui.HotbarShortcut(key + 1); !command.empty())
                        return command;
        }
        return {};
    }

    Claim FormScreen::Update(Frame& frame) {
        if (!UpdateBook(frame.hud, frame.live, frame.fbW, frame.fbH))
            UpdateForm(frame.hud, frame.live, frame.fbW, frame.fbH);
        return Claim::None;
    }

    void FormScreen::Respond(GameSession* live, const std::string* response) {
        if (live && ddui) {
            live->CloseDduiScreen(ddui->formId, "clientcanceled");
            ddui.reset();
        } else if (live && model.local)
            live->ServerUi().AnswerLocalForm(model.id, response);
        else if (live)
            live->SendFormResponse(model.id, response, false);
        else
            Log("form", "preview answer: {}", (response ? *response : std::string("closed")));
    }

    void FormScreen::Leave(GameSession* live) {
        queuedChoice.reset();
        saveDraft.reset();
        OverlayScreen::Leave(live);
        if (live && book)
            live->CloseBook(book->document.token);
        else if (live && (!live->ServerUi().TakeFormClosed() || ddui) && !answeredUntil)
            Respond(live, nullptr);
        answeredUntil.reset();
        book.reset();
        ddui.reset();
        closing = false;
        waitingDoc.reset();
        dragSlider = -1;
        scrollDrag = {};
    }

    void FormScreen::UpdateForm(ui::Hud& hud, GameSession* live, int fbW, int fbH) {
        const auto now = std::chrono::steady_clock::now();
        ui.SetScreenFades(true);

        const char* previewForm = live ? nullptr : PERLIN_ENV("PERLIN_PREVIEW_FORM");
        if (!live && !previewForm) {
            if (IsOpen())
                CloseOverlay(host, hud, *this);
            ddui.reset();
            hud.Overlay().ClearExitOverlay();
            closing = false;
            return;
        }
        const auto beginClose = [&] {
            queuedChoice.reset();
            answeredUntil.reset();
            if (closing)
                return;
            // Evaluate the actual exit event before moving the document. Never keep
            // a stale, fully opaque modal alive on a fallback timeout.
            model.focus = -1;
            if (engine && ui.Ready() && hud.Overlay().HasOverlay() && ui.BeginExit()) {
                const auto gui = ui::OverlayViewport(hud, fbW, fbH);
                ui::SceneDoc doc;
                std::string error;
                float ch = 0, vh = 0;
                if (ui.Build(model, gui.w, gui.h, scroll, doc, ch, vh) && ui.ExitAnimating() &&
                    ui.ExitDeadline() > std::chrono::steady_clock::now()) {
                    closing = hud.Overlay().DetachOverlay(ui.ExitDeadline()) &&
                              hud.Overlay().SetExitOverlay(doc, error);
                }
                if (!closing)
                    hud.Overlay().ClearExitOverlay();
                lastAnim = now;
            }
            // Input ownership ends at dismissal, not at the end of a visual effect.
            dragSlider = -1;
            scrollDrag = {};
            CloseOverlay(host, hud, *this);
        };
        const auto respondAndClose = [&](const std::string* response) {
            queuedChoice.reset();
            const bool canLead = live && response && !ddui;
            Respond(live, response);
            if (!canLead)
                return beginClose();
            // Time for the answer to arrive, for a tick or two of the server and for the next form.
            const float ping = live->Stats().transportPingMs.load(std::memory_order_relaxed);
            answeredUntil =
                now + std::chrono::milliseconds(100 + static_cast<int>(std::clamp(ping, 0.0f, 200.0f)));
            model.focus = -1;
            dragSlider = -1;
            scrollDrag = {};
        };
        if (now - lastWarm > std::chrono::seconds(2)) {
            lastWarm = now;
            ui.Warm(host.serverPackDirectories(), hud.OverlayScale());
        }
        if (live && live->ServerUi().TakeFormClosed() && IsOpen() && !ddui)
            beginClose();
        if (live && IsOpen() && !ddui && live->ServerUi().TakeClosedLocalForm(model.id)) {
            // The plugin may have closed it to show another one in its place.
            if (live->ServerUi().pendingForms.empty())
                beginClose();
            else
                answeredUntil = now + std::chrono::milliseconds(100);
        }
        if (closing) {
            // No modal registration, hit tests, or input handling for an outgoing form.
            // A newer overlay may supersede it; the backend also expires it if updates stop.
            if (!engine || !ui.Ready() || !hud.Overlay().HasExitOverlay() || host.screens.IsOpen(Id::Death) ||
                host.screens.IsOpen(Id::Inventory) || host.screens.IsOpen(Id::Pause) || host.chat.IsOpen()) {
                closing = false;
                hud.Overlay().ClearExitOverlay();
            } else if (now - lastAnim >= std::chrono::milliseconds(16)) {
                const auto gui = ui::OverlayViewport(hud, fbW, fbH);
                ui::SceneDoc doc;
                std::string error;
                float ch = 0, vh = 0;
                lastAnim = now;
                if (!ui.Build(model, gui.w, gui.h, scroll, doc, ch, vh) || !ui.ExitAnimating() ||
                    !hud.Overlay().SetExitOverlay(doc, error)) {
                    closing = false;
                    hud.Overlay().ClearExitOverlay();
                } else {
                    hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
                }
            }
        }
        if (live && ddui && !live->ServerUi().DduiScreenIsOpen(ddui->formId)) {
            if (IsOpen())
                CloseOverlay(host, hud, *this);
            ddui.reset();
        }
        if (live && IsOpen() && !answeredUntil) {
            ui::DduiScreen extra;
            while (live->ServerUi().TakeDduiScreen(extra))
                live->CloseDduiScreen(extra.formId, "userbusy");
        }
        if (uiRevision != ui.Revision()) {
            uiRevision = ui.Revision();
            engine = false;
            engineFailed = false;
            signature.clear();
            // A new resource stack can fix an earlier broken tree. Retain the
            // form model and its responses while its presentation is rebuilt.
            if (IsOpen() && !ddui)
                ui.BeginForm();
            engineFailed = !model.packLayout;
        }
        if (IsOpen() && !ddui && engine && !ui.Ready())
            engine = false;
        if (IsOpen() && !ddui && !engine && ui.Ready() && !engineFailed)
            engine = true;

        const bool covered = host.screens.IsOpen(Id::Death) || host.screens.IsOpen(Id::Inventory) ||
                             host.screens.IsOpen(Id::Pause) || host.chat.IsOpen();
        if (IsOpen() && answeredUntil) {
            const auto typed = host.inputManager.TakeTyped();
            if (covered) {
                // The other screen has the overlay and the pointer already.
                answeredUntil.reset();
                host.screens.Close(*this);
                signature.clear();
            } else if (now >= *answeredUntil || EscapeTyped(typed)) {
                beginClose();
            }
        }
        bool opening = false;
        auto parsedAt = now;
        if (!IsOpen() || answeredUntil) {
            const bool replaces = IsOpen();
            if (covered) {
                if (live) {
                    ui::DduiScreen extra;
                    while (live->ServerUi().TakeDduiScreen(extra))
                        live->CloseDduiScreen(extra.formId, "userbusy");
                }
                return;
            }
            session::ServerForm sf;
            ddui.reset();
            ui::FormModel answered = replaces ? model : ui::FormModel{};
            ui::DduiScreen incoming;
            if (live && live->ServerUi().TakeDduiScreen(incoming)) {
                json::Value root;
                dduiRevision = UINT64_MAX;
                model = {};
                if (!live->ServerUi().ReadDduiScreen(incoming, root, dduiRevision) ||
                    !ui::ParseDdui(incoming, root, model)) {
                    live->CloseDduiScreen(incoming.formId, "invalidform");
                    return;
                }
                ddui = incoming;
                sf.id = incoming.formId;
            } else if (live && !live->ServerUi().TakeServerForm(sf)) {
                if (replaces)
                    hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
                return;
            }
            if (!live) {
                if (previewOpened)
                    return;
                previewOpened = true;
                sf.id = 1;
                sf.json = file::Read(previewForm);
            }
            if (!ddui && !ui::ParseForm(sf.id, sf.json, model, sf.local)) {
                Log("form", "cannot parse form {}", sf.id);
                if (live)
                    live->SendFormResponse(sf.id, nullptr, false);
                return;
            }

            if (live)
                ui::NameFormItems(model, [&](int id) {
                    return live->ItemName(id);
                });
            ++formToken;
            if (live && !sf.local && !session::ServerUiState::IsSignForm(sf.id) && host.formShown &&
                host.formShown(formToken, sf.id, static_cast<uint32_t>(model.type), model.title)) {
                if (ddui)
                    live->CloseDduiScreen(sf.id, "clientcanceled");
                else
                    live->SendFormResponse(sf.id, nullptr, false);
                ddui.reset();
                model = std::move(answered);
                return;
            }
            queuedChoice.reset();
            opening = true;
            answeredUntil.reset();
            parsedAt = std::chrono::steady_clock::now();
            // A replacement form never waits for the old form's exit animation.
            closing = false;
            hud.Overlay().ClearExitOverlay();
            if (!live)
                if (const char* clicks = PERLIN_ENV("PERLIN_PREVIEW_FORM_CLICKS")) {
                    std::stringstream list(clicks);
                    std::string ignored;

                    for (std::string id; std::getline(list, id, ',');)
                        if (!ui::FormDismissDropdown(model, id == "-" ? std::string() : id))
                            ui::FormClick(model, id, ignored);
                }
            Log("form", "opened form {} '{}'", sf.id, model.title);
            if (!ddui) {
                if (PERLIN_ENV("PERLIN_UI_DUMP") || PERLIN_ENV("PERLIN_PREVIEW_FORM")) {
                    DumpGenerated("last_form.json", sf.json);
                    if (const std::string name = FormDumpName(model.title); !name.empty())
                        DumpGenerated("forms/" + name + ".json", sf.json);
                }
                ui.Warm(host.serverPackDirectories(), hud.OverlayScale());
                // Warm is asynchronous; never block the game thread on pack compilation.
            }
            closing = false;
            waitingDoc.reset();
            ui.BeginForm(replaces);
            animDelay = std::chrono::milliseconds(33);
            lastAnim = now;
            engineFailed = !model.packLayout;
            uiRevision = ui.Revision();
            engine = !ddui && !engineFailed && ui.Ready();
            if (!replaces)
                host.screens.Open(*this);
            scroll = 0.0f;
            contentH = viewH = 0.0f;
            dragSlider = -1;
            scrollDrag = {};
            signature.clear();
            openedAt = now;
            leftDown = true;
            host.input.SetTextMode(true);
            if (!replaces)
                CenterCursorForGui(host);
        }

        if (live && ddui) {
            json::Value root;
            const uint64_t before = dduiRevision;
            if (!live->ServerUi().ReadDduiScreen(*ddui, root, dduiRevision)) {
                live->CloseDduiScreen(ddui->formId, "invalidform");
                ddui.reset();
                CloseOverlay(host, hud, *this);
                return;
            }
            if (before != dduiRevision) {
                ++formToken;
                if (!ui::ParseDdui(*ddui, root, model))
                    return respondAndClose(nullptr);
                if (dragSlider >= 0 && static_cast<size_t>(dragSlider) >= model.elements.size())
                    dragSlider = -1;
                this->signature.clear();
            }
        }
        const auto typed = host.inputManager.TakeTyped();
        const bool down = host.input.MenuPrimaryDown();
        std::vector<json::Value> prior;
        if (ddui && (down || leftDown || !typed.empty()))
            for (const auto& e : model.elements)
                prior.push_back(ui::DduiControlValue(e));
        const auto flush = [&] {
            if (!live || !ddui)
                return;
            for (size_t i = 0; i < model.elements.size() && i < prior.size(); ++i) {
                const auto& e = model.elements[i];
                if (e.disabled || !e.visible || e.wirePath.empty())
                    continue;
                auto value = ui::DduiControlValue(e);
                if (!value.IsNull() && value.Dump() != prior[i].Dump()) {
                    if (!live->SendDduiUpdate(*ddui, e.wirePath, value))
                        dduiRevision = UINT64_MAX;
                    prior[i] = std::move(value);
                }
            }
        };
        bool cancel = false;
        for (const auto& t : typed) {
            if (IsEscape(t))
                cancel = true;
            else if ((engine && ui.Type(t)) || ui::FormEdit(model, t))
                this->signature.clear();
        }
        scroll = std::max(0.0f, scroll - host.inputManager.Scroll() * (engine ? ui.ScrollSpeed() : 20.f));
        if (cancel && model.showClose)
            return respondAndClose(nullptr);
        const bool acceptsInput = now - openedAt > std::chrono::milliseconds(200);
        if (acceptsInput && queuedChoice && live && !ddui && !answeredUntil) {
            const int row = *queuedChoice;
            queuedChoice.reset();
            if (row == -2 && model.type == ui::FormModel::Type::Custom) {
                const auto response = ui::FormCustomResponse(model);
                return respondAndClose(&response);
            }
            if (row == -1 && model.showClose)
                return respondAndClose(nullptr);
            if (row >= 0) {
                std::string response;
                if (ui::FormClick(model, "fb:" + std::to_string(row), response))
                    return respondAndClose(&response);
            }
        }
        if (engine && acceptsInput && model.focus < 0 && !ui.Editing()) {
            const std::string shortcut = TypedShortcut(typed);
            std::string response;
            if (shortcut == ui::kFormCloseId)
                return respondAndClose(nullptr);
            if (ui::FormClick(model, shortcut, response))
                return respondAndClose(&response);
        }
        flush();

        const ui::GuiViewport gui = ui::OverlayViewport(hud, fbW, fbH);
        scroll = std::clamp(scroll, 0.0f, std::max(0.0f, contentH - viewH));
        mouseX = gui.ToGui(host.input.ScreenX());
        mouseY = gui.ToGui(host.input.ScreenY());
        hud.Overlay().MapPanelPointer(mouseX, mouseY);
        // Apply capture before the layout key so dragging paints in this frame.
        const auto bar =
            engine ? ui.Thumb().Bar() : ui::FallbackFormScrollbar(gui.w, contentH, viewH, scroll);
        const bool consumedScroll =
            scrollDrag.Update(bar, engine && ui.Thumb().horizontal, viewH, mouseX, mouseY,
                              down && !leftDown && hud.Overlay().HasOverlay(), down, scroll);
        // Edits, slider changes and clicks invalidate the signature at their mutation sites.
        const FormStamp stamp{model.id,
                              model.focus,
                              model.openDropdown,
                              ui::FormImageVersion(),
                              ui::ProfileImages::Instance().Revision(),
                              i18n::Lang::Get().Version(),
                              ui::UiAssets::Instance().Generation(),
                              ui::McFont::Instance().Version(),
                              ui::TenFont::Revision(),
                              gui.w,
                              gui.h,
                              engine};

        // Native hit testing supplies the exact control instance, even for factory rows.
        // Rebuild on hover entry/exit as well as while an authored track is running.
        if (engine && ui.HasAnimatedWidgets() && hud.Overlay().HasOverlay()) {
            hud.Overlay().MouseMove(mouseX, mouseY);
            if (ui.SetWidgetInput(hud.Overlay().OverlayHoveredAnimatedWidget(), host.input.MenuPrimaryDown()))
                this->signature.clear();
        } else {
            ui.SetWidgetInput({}, false);
        }
        if (engine && ui.Animating() && now - lastAnim >= animDelay) {
            this->signature.clear();
            lastAnim = now;
        }
        if (waitingDoc) {
            if (pictures.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;
            pictures.get();
            std::string error;
            if (!hud.Overlay().SetOverlay(std::move(*waitingDoc), error)) {
                Log("form", "{}", error);
                engineFailed = engineFailed || engine;
                engine = false;
                signature.clear();
            }
            waitingDoc.reset();
        }
        const auto layoutAt = opening ? std::chrono::steady_clock::now() : now;
        const bool same = !signature.empty() && stamp == lastFormStamp && hud.Overlay().HasOverlay();
        if (!same || scroll != presentedScroll) {
            presentedScroll = scroll;
            lastFormStamp = stamp;
            signature = "form";
            ui::SceneDoc doc;
            std::string error;
            float contentH = 0.0f, viewH = 0.0f;
            const auto buildStart = std::chrono::steady_clock::now();
            const bool projected = engine && same && ui.ScrollOnly(model, gui.w, gui.h, scroll, doc);
            if (projected) {
                contentH = this->contentH;
                viewH = this->viewH;
            } else if (engine && !ui.Build(model, gui.w, gui.h, scroll, doc, contentH, viewH, true)) {
                Log("form", "json ui build failed: {}, using the built-in layout", ui.Problem());
                engine = false;
                engineFailed = true;
            }
            if (engine) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now() - buildStart)
                                         .count();
                // Target 60 Hz for inexpensive animations, with backpressure
                // on expensive layouts. Animation time remains wall-clock based.
                animDelay = std::chrono::milliseconds(std::clamp<int64_t>(elapsed * 2, 16, 66));
                lastAnim = now;
            }
            if (!engine)
                doc = ui::BuildFormScene(model, gui.w, gui.h, scroll, contentH, viewH);
            this->contentH = contentH;
            this->viewH = viewH;

            if (PERLIN_ENV("PERLIN_UI_DUMP") || PERLIN_ENV("PERLIN_PREVIEW_FORM"))
                DumpGenerated("last_form.txt", ui::DumpScene(doc));
            if (auto paths = opening && !pictures.valid() ? ui::PicturesOf(doc) : std::vector<std::string>();
                !paths.empty()) {
                waitingDoc = std::move(doc);
                auto& assets = ui::UiAssets::Instance();
                pictures = std::async(
                    std::launch::async, [&assets, vanilla = assets.VanillaRoot(), paths = std::move(paths)] {
                        constexpr auto patience = std::chrono::milliseconds(80);
                        assets.PrepareImages(vanilla, paths, std::chrono::steady_clock::now() + patience);
                    });
                return;
            }
            if (engine && ui.LastBuildUnchanged() && hud.Overlay().HasOverlay()) {
                // Nothing visible changed: the uploaded overlay is still exact.
            } else if (!hud.Overlay().SetOverlay(std::move(doc), error)) {
                Log("form", "{}", error);
                if (!engine)
                    return respondAndClose(nullptr);
                engine = false;
                engineFailed = true;
                this->signature.clear();
                return;
            }
        }
        const auto uploadAt = opening ? std::chrono::steady_clock::now() : now;
        hud.Overlay().MouseMove(mouseX, mouseY);
        hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
        if (opening) {
            const auto end = std::chrono::steady_clock::now();
            if (end - now > std::chrono::milliseconds(16)) {
                const auto ms = [](auto duration) {
                    return std::chrono::duration<double, std::milli>(duration).count();
                };
                Log("form", "slow open {}: receive/parse {} ms, setup {} ms, layout {} ms, overlay {} ms",
                    model.id, ms(parsedAt - now), ms(layoutAt - parsedAt), ms(uploadAt - layoutAt),
                    ms(end - uploadAt));
            }
        }

        if (!down) {
            dragSlider = -1;
        } else {
            const int hoverSlider = ui::FormSliderAt(hud.Overlay().OverlayHover());
            if (!consumedScroll && dragSlider < 0 && hoverSlider >= 0 && !leftDown)
                dragSlider = hoverSlider;
            if (dragSlider >= 0 && ui::FormDrag(model, dragSlider, mouseX))
                this->signature.clear();
        }
        if (!consumedScroll && !down && leftDown && acceptsInput) {
            const std::string hover = hud.Overlay().OverlayHover();
            if (hover == ui::kFormCloseId)
                return respondAndClose(nullptr);
            if (ui::FormDismissDropdown(model, hover)) {
                leftDown = down;
                flush();
                return;
            }
            std::string response;
            if (live && ddui && hover.starts_with("a:")) {
                const int index = std::atoi(hover.c_str() + 2);
                if (index >= 0 && static_cast<size_t>(index) < model.elements.size()) {
                    const auto& e = model.elements[index];
                    if (e.kind == ui::FormElement::Kind::Button && !e.disabled && e.visible)
                        live->SendDduiUpdate(*ddui, e.wirePath, ui::DduiClickValue(e));
                }
            }
            if (!hover.empty()) {
                this->signature.clear();
                ui.StopEditing();
                const bool localSelection =
                    engine && (ui.SelectTab(hover) || ui.TurnPages(hover) || ui.PressWidget(hover, model));
                if (!localSelection && ui::FormClick(model, hover, response))
                    return respondAndClose(&response);
            }

            if (hover.empty() && ui.StopEditing())
                this->signature.clear();
            if (!hover.empty() && !hover.starts_with("i:"))
                model.focus = -1;
        }
        flush();
        leftDown = down;
    }
}
