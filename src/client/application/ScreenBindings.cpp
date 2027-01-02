#include "client/application/ClientApplication.hpp"
#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/renderer/FrameLoop.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/ui/ServerLayer.hpp"
#include "util/Clock.hpp"
#include "util/Env.hpp"
#include "util/FileIo.hpp"
#include "util/Log.hpp"
#include "util/Strings.hpp"

#include <algorithm>
#include <chrono>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <utility>

namespace perlin {
    namespace {
        bool SameServerLayer(const ui::ServerLayerData& a, const ui::ServerLayerData& b) {
            using Bar = ui::ServerLayerData::Bar;
            return a.style == b.style && a.scoreboard == b.scoreboard && a.toast == b.toast &&
                   a.changes == b.changes && a.toastTitle == b.toastTitle &&
                   a.toastMessage == b.toastMessage &&
                   std::ranges::equal(a.bars, b.bars, [](const Bar& x, const Bar& y) {
                       return x.title == y.title && x.progress == y.progress && x.color == y.color &&
                              x.overlay == y.overlay && x.local == y.local;
                   });
        }
    }

    void ClientApplication::registerScreens() {
        using screen::Claim;
        using screen::Frame;
        const auto claim = [](bool took) {
            return took ? Claim::Frame : Claim::None;
        };
        const auto inGame = [](auto update) {
            return [update](Frame& f) {
                update(f);
                return Claim::None;
            };
        };

        titleScreen.update = [this, claim](Frame& f) {
            if (!titleScreen.active || titleScreen.options)
                assetController.Dismiss(f.hud);
            return claim(titleController.Update(f.hud, f.fbW, f.fbH));
        };
        disconnect.update = [this, claim](Frame& f) {
            return claim(disconnectController.Update(f.hud, f.fbW, f.fbH));
        };
        loading.update = [this, claim](Frame& f) {
            return claim(loadingController.Update(f.hud, f.fbW, f.fbH));
        };
        replayScreen.update = [this](Frame& f) {
            if (!replayCtl.Playing() || !f.live || !f.live->Observers().replayMode)
                return Claim::None;
            if (replayStudio.Exporting())
                replayStudio.ExportOverlay(f.hud, f.fbW, f.fbH);
            else
                replayStudio.UpdateScreen(f.hud, f.live, f.fbW, f.fbH);
            return Claim::Frame;
        };
        replayScreen.isOpen = [this] {
            return replayCtl.Playing();
        };
        chatScreen.update = inGame([this](Frame& f) {
            updateChatClicks(f.hud, f.live, f.fbW, f.fbH);
        });
        chatScreen.isOpen = [this] {
            return chat.IsOpen();
        };
        chatScreen.leave = [this] {
            chat.Close();
        };
    }

    void ClientApplication::updateServerLayer(ui::Hud& hud, GameSession* live, int fbW, int fbH) {
        const auto generation = connectGeneration.load();
        if (!live || generation != notificationGeneration)
            notifications.ResetServer();
        notificationGeneration = generation;
        const auto hide = [&] {
            if (!serverLayer.shown)
                return;
            hud.Overlay().ClearServerLayer();
            serverLayer = {};
        };
        if (!live || !options.showHud || !hudState.visible || death.IsOpen() || worldCovered())
            return hide();

        const auto now = Clock::now();
        if (!toast.text.empty() && now - toast.at > std::chrono::seconds(4))
            toast.text.clear();
        ui::ServerLayerData data;
        if (live->World().betaWorld && betaNoticeWorld != live->World().Serial() && !notifications.Full()) {
            betaNoticeWorld = live->World().Serial();
            notifications.Push("Beta 1.7.3 World",
                               options.useBetaVisuals
                                   ? "Beta visuals are on. Disable them in Settings > Perlin > Network."
                                   : "Enable automatic Beta visuals in Settings > Perlin > Network.",
                               ui::NoticeKind::Info);
        }
        session::ServerToast t;
        if (!notifications.Full() && live->ServerUi().TakeToast(t) &&
            !modHost.DispatchModToast(t.title, t.message))
            notifications.Push(std::move(t.title), std::move(t.message),
                               t.warning ? ui::NoticeKind::Warning : ui::NoticeKind::Info);
        if (!toast.text.empty()) {
            data.toast = true;
            data.toastTitle = toast.title;
            data.toastMessage = toast.message;
        }
        data.style = live->Rules().hud;
        const auto packDraws = [&](const char* screen) {
            return data.style == ui::HudStyle::Bedrock && hud.Ready() && hud.Overrides(screen);
        };
        if (!packDraws("hud"))
            for (const auto& b : live->BossBars())
                data.bars.push_back({b.title, b.progress, b.color, b.overlay});

        if (data.bars.size() > 8)
            data.bars.resize(8);
        modHost.TuneModServerLayer(data);
        std::shared_ptr<const session::ScoreboardView> scoreboard;
        if (data.style == ui::HudStyle::Bedrock && !pause.IsOpen() && !packDraws("scoreboard")) {
            scoreboard = live->ScoreboardSnapshot();
            data.scoreboard = scoreboard->visible;
        }
        if (data.Empty())
            return hide();

        const int w = static_cast<int>(hud.GuiWidth()), h = static_cast<int>(hud.GuiHeight());
        if (serverLayer.shown && w == serverLayer.width && h == serverLayer.height &&
            scoreboard == serverLayer.scoreboard && SameServerLayer(data, serverLayer.data))
            return;
        serverLayer.data = data;
        serverLayer.scoreboard = scoreboard;
        serverLayer.width = w;
        serverLayer.height = h;
        if (data.scoreboard) {
            data.scoreboardTitle = scoreboard->title;
            for (const auto& r : scoreboard->rows)
                data.rows.emplace_back(r.name, r.score);
        }
        std::string signature = ui::ServerLayerSignature(data, w, h);
        if (serverLayer.shown && signature == serverLayer.signature)
            return;
        serverLayer.signature = std::move(signature);
        std::string error;
        serverLayer.shown = hud.Overlay().SetServerLayer(ui::BuildServerLayer(data, w, h), error);
        if (!serverLayer.shown)
            Log("ui", "{}", error);
    }

    void ClientApplication::updateChatClicks(ui::Hud& hud, GameSession* live, int fbW, int fbH) {
        if (!chat.IsOpen() || (!live && !PERLIN_ENV("PERLIN_PREVIEW_MOUSE"))) {
            chat.CancelHistoryDrag();
            return;
        }
        const ui::GuiViewport gui = ui::OverlayViewport(hud, fbW, fbH);
        glm::vec2 pointer = screen::PointerOrPreview(input);
        bool pressed = false, shift = false, rightPressed = false;
        // A complete click can occur between two frames. Use the press position,
        // even when the pointer has already moved away by the time we render.
        for (const auto& event : inputManager.TakeGuiButtons()) {
            if (event.type == InputEvent::MouseDown && event.key == Mouse::Left) {
                pointer = {event.x, event.y};
                pressed = true;
                shift = event.shift;
                break;
            }
            if (event.type == InputEvent::MouseDown && event.key == Mouse::Right) {
                pointer = {event.x, event.y};
                rightPressed = true;
            }
        }
        hud.Overlay().MouseMove(gui.ToGui(pointer.x), gui.ToGui(pointer.y));
        hud.UpdateOverlay(fbW, fbH, options.guiScale);
        const bool down = input.IsMouseDown(0);
        const bool scrollConsumed =
            chat.DragHistory(static_cast<float>(gui.h) - hudState.chatKeyboardLift, gui.ToGui(pointer.x),
                             gui.ToGui(pointer.y), pressed, down);
        if (rightPressed && !pressed && !scrollConsumed)
            if (const std::string link = hud.Overlay().HoverLink(); link.starts_with("link:mod:"))
                modHost.ClickModChat(link.substr(9), true, live);
        if (scrollConsumed || !pressed)
            return;
        const auto* hovered = shift ? chat.HoveredAction() : nullptr;
        if (hovered && !hovered->insertion.empty()) {
            chat.Insert(hovered->insertion);
        } else {
            const std::string link = hud.Overlay().HoverLink();
            if (link == "link:close") {
                chat.Close();
                input.SetTextMode(false);
            } else if (link.starts_with("link:suggest:") && link.size() == 14 && link.back() >= '0' &&
                link.back() <= '9') {
                chat.ChooseVisibleSuggestion(static_cast<size_t>(link.back() - '0'));
            } else if (link.starts_with("link:url:")) {
                const std::string url = link.substr(9);
                if (url.starts_with("https://") && platform)
                    platform->OpenUrl(url);
                else if (url.starts_with("http://") && platform)
                    platform->OpenUrl(url);
            } else if (link.starts_with("link:java:suggest:") && live) {
                chat.Open(link.substr(18), detail::MsNow());
            } else if (link.starts_with("link:mod:")) {
                modHost.ClickModChat(link.substr(9), false, live);
            } else if (link.starts_with("link:java:copy:") && platform) {
                platform->SetClipboard(link.substr(15));
            } else if (link.starts_with("link:java:run:") && live &&
                       live->gameEdition() == SessionEdition::Java) {
                // GuiChat stays open after a RUN_COMMAND click.
                java::Of(*live).javaScreens.RunChatCommand(link.substr(14));
            } else if (link.size() > 6 && link[5] == '/' && live) {
                live->SendCommand(link.substr(6));
                chat.Close();
                input.SetTextMode(false);
            }
        }
    }
}
