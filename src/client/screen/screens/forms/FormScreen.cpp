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
#include "network/Http.hpp"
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

    Claim FormScreen::Update(Frame& frame) {
        if (!UpdateBook(frame.hud, frame.live, frame.fbW, frame.fbH))
            UpdateForm(frame.hud, frame.live, frame.fbW, frame.fbH);
        return Claim::None;
    }

    void FormScreen::UpdateForm(ui::Hud& hud, GameSession* live, int fbW, int fbH) {
        const auto now = std::chrono::steady_clock::now();

        const char* previewForm = live ? nullptr : PERLIN_ENV("PERLIN_PREVIEW_FORM");
        if (!live && !previewForm) {
            if (IsOpen())
                CloseOverlay(host, hud, *this);
            ddui.reset();
            hud.Overlay().ClearExitOverlay();
            closing = false;
            return;
        }
        const auto respond = [&](const std::string* response) {
            if (live && ddui) {
                live->CloseDduiScreen(ddui->formId, "ClientCanceled");
                ddui.reset();
            } else if (live)
                live->SendFormResponse(model.id, response, false);
            else
                Log("form", "preview answer: {}", (response ? *response : std::string("closed")));
        };
        const auto beginClose = [&] {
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
            dragScroll = false;
            CloseOverlay(host, hud, *this);
        };
        const auto respondAndClose = [&](const std::string* response) {
            respond(response);
            beginClose();
        };
        if (now - lastWarm > std::chrono::seconds(2)) {
            lastWarm = now;
            ui.Warm(host.serverPackDirectories());
        }
        if (live && live->TakeFormClosed() && IsOpen() && !ddui)
            beginClose();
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
        if (live && IsOpen()) {
            ui::DduiScreen extra;
            while (live->TakeDduiScreen(extra))
                live->CloseDduiScreen(extra.formId, "UserBusy");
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
        }
        if (IsOpen() && !ddui && engine && !ui.Ready())
            engine = false;
        if (IsOpen() && !ddui && !engine && ui.Ready() && !engineFailed)
            engine = true;

        if (!IsOpen()) {
            if (host.screens.IsOpen(Id::Death) || host.screens.IsOpen(Id::Inventory) ||
                host.screens.IsOpen(Id::Pause) || host.chat.IsOpen()) {
                if (live) {
                    ui::DduiScreen extra;
                    while (live->TakeDduiScreen(extra))
                        live->CloseDduiScreen(extra.formId, "UserBusy");
                }
                return;
            }
            GameSession::ServerForm sf;
            ddui.reset();
            ui::DduiScreen incoming;
            if (live && live->TakeDduiScreen(incoming)) {
                json::Value root;
                dduiRevision = UINT64_MAX;
                model = {};
                if (!live->ServerUi().ReadDduiScreen(incoming, root, dduiRevision) ||
                    !ui::ParseDdui(incoming, root, model)) {
                    live->CloseDduiScreen(incoming.formId, "InvalidForm");
                    return;
                }
                ddui = incoming;
                sf.id = incoming.formId;
            } else if (live && !live->TakeServerForm(sf))
                return;
            if (!live) {
                if (previewOpened)
                    return;
                previewOpened = true;
                sf.id = 1;
                sf.json = file::Read(previewForm);
            }
            if (!ddui && !ui::ParseForm(sf.id, sf.json, model)) {
                Log("form", "cannot parse form {}", sf.id);
                if (live)
                    live->SendFormResponse(sf.id, nullptr, false);
                return;
            }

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
                DumpGenerated("last_form.json", sf.json);
                if (const std::string name = FormDumpName(model.title); !name.empty())
                    DumpGenerated("forms/" + name + ".json", sf.json);
                ui.Warm(host.serverPackDirectories());
                // Warm is asynchronous; never block the game thread on pack compilation.
            }
            closing = false;
            ui.BeginForm();
            animDelay = std::chrono::milliseconds(33);
            lastAnim = now;
            engineFailed = false;
            uiRevision = ui.Revision();
            engine = !ddui && ui.Ready();
            host.screens.Open(*this);
            scroll = 0.0f;
            contentH = viewH = 0.0f;
            dragSlider = -1;
            dragScroll = false;
            signature.clear();
            openedAt = now;
            leftDown = true;
            host.input.SetTextMode(true);
            CenterCursorForGui(host);
        }

        if (live && ddui) {
            json::Value root;
            const uint64_t before = dduiRevision;
            if (!live->ServerUi().ReadDduiScreen(*ddui, root, dduiRevision)) {
                live->CloseDduiScreen(ddui->formId, "InvalidForm");
                ddui.reset();
                CloseOverlay(host, hud, *this);
                return;
            }
            if (before != dduiRevision) {
                if (!ui::ParseDdui(*ddui, root, model))
                    return respondAndClose(nullptr);
                if (dragSlider >= 0 && static_cast<size_t>(dragSlider) >= model.elements.size())
                    dragSlider = -1;
                this->signature.clear();
            }
        }
        std::vector<json::Value> prior;
        if (ddui)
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
        for (const auto& t : host.inputManager.TakeTyped()) {
            if (IsEscape(t))
                cancel = true;
            else
                ui::FormEdit(model, t);
        }
        scroll = std::max(0.0f, scroll - host.inputManager.Scroll() * 20.0f);
        if (cancel && model.showClose)
            return respondAndClose(nullptr);
        flush();

        const ui::GuiViewport gui = ui::OverlayViewport(hud, fbW, fbH);
        scroll = std::clamp(scroll, 0.0f, std::max(0.0f, contentH - viewH));
        const std::string signature = str::Key(
            model.id, model.focus, model.openDropdown, ui::FormCustomResponse(model), ui::FormImageVersion(),
            str::Cat(gui.w, "x", gui.h), static_cast<int>(scroll), engine ? "e" : "b");

        if (engine && ui.Animating() && now - lastAnim >= animDelay) {
            this->signature.clear();
            lastAnim = now;
        }
        if (signature != this->signature || !hud.Overlay().HasOverlay()) {
            this->signature = signature;
            ui::SceneDoc doc;
            std::string error;
            float contentH = 0.0f, viewH = 0.0f;
            const auto buildStart = std::chrono::steady_clock::now();
            if (engine && !ui.Build(model, gui.w, gui.h, scroll, doc, contentH, viewH)) {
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
            if (!hud.Overlay().SetOverlay(doc, error)) {
                Log("form", "{}", error);
                if (!engine)
                    return respondAndClose(nullptr);
                engine = false;
                engineFailed = true;
                this->signature.clear();
                return;
            }
        }
        hud.Overlay().MouseMove(gui.ToGui(host.input.MouseX()), gui.ToGui(host.input.MouseY()));
        hud.UpdateOverlay(fbW, fbH, host.options.guiScale);

        const bool down = host.input.IsMouseDown(0);
        const bool releasedScroll = !down && dragScroll;
        if (!down) {
            dragSlider = -1;
            dragScroll = false;
        } else {
            const auto bar =
                engine ? ui.Thumb().Bar() : ui::FallbackFormScrollbar(gui.w, contentH, viewH, scroll);
            const float gx = gui.ToGui(host.input.MouseX()), gy = gui.ToGui(host.input.MouseY());
            if (!leftDown && bar.Contains(gx, gy)) {
                dragScroll = true;
                dragScrollOffset = bar.Grab(gy);
            }
            if (dragScroll && bar.maxScroll > 0)
                scroll = bar.ScrollFor(gy, std::clamp(dragScrollOffset, 0.0f, bar.thumbH));
            const int hoverSlider = ui::FormSliderAt(hud.Overlay().OverlayHover());
            if (!dragScroll && dragSlider < 0 && hoverSlider >= 0 && !leftDown)
                dragSlider = hoverSlider;
            if (dragSlider >= 0)
                ui::FormDrag(model, dragSlider, gui.ToGui(host.input.MouseX()));
        }
        if (!releasedScroll && !down && leftDown && now - openedAt > std::chrono::milliseconds(200)) {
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
                        live->SendDduiUpdate(*ddui, e.wirePath, json::Value(true));
                }
            }
            if (!hover.empty() && ui::FormClick(model, hover, response))
                return respondAndClose(&response);

            if (!hover.empty() && !hover.starts_with("i:"))
                model.focus = -1;
        }
        flush();
        leftDown = down;
    }
}
