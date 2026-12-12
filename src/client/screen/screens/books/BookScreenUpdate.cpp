#include "client/screen/screens/forms/FormScreen.hpp"
#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/input/Input.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/ui/ChatLog.hpp"
#include "util/Log.hpp"
#include <charconv>
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/sprites/UiAssets.hpp"

namespace perlin::screen {
    bool FormScreen::UpdateBook(ui::Hud& hud, GameSession* live, int fbW, int fbH) {
        const auto close = [&] {
            if (book && live)
                live->CancelBook(book->document.token);
            book.reset();
            if (IsOpen())
                CloseOverlay(host, hud, *this);
        };
        if (!host.bookAssets || !host.bookFont || !host.bookPack || !host.bookServerPacks)
            return false;
        if (book && (!IsOpen() || !live || !live->BookOpen(book->document.token))) {
            close();
            return false;
        }
        if (!book) {
            if (!live || IsOpen() || host.screens.IsOpen(Id::Death) || host.screens.IsOpen(Id::Inventory) ||
                host.screens.IsOpen(Id::Pause) || host.chat.IsOpen())
                return false;
            perlin::book::Document incoming;
            if (!live->TakeBook(incoming))
                return false;
            book.emplace();
            book->document = std::move(incoming);
            if (book->document.editable)
                book->document.author = live->PlayerName();
            if (book->document.editable && book->document.edition == perlin::book::Edition::Java)
                book->Focus(0);
            model = {};
            ddui.reset();
            closing = false;
            hud.Overlay().ClearExitOverlay();
            host.screens.Open(*this);
            signature.clear();
            openedAt = std::chrono::steady_clock::now();
            leftDown = true;
            host.input.SetTextMode(true);
            CenterCursorForGui(host);
        }
        if (host.screens.IsOpen(Id::Death)) {
            close();
            return true;
        }
        const auto now = std::chrono::steady_clock::now();
        const auto gui = ui::OverlayViewport(hud, fbW, fbH);
        const auto finish = [&](bool sign) {
            if (!book->document.editable) {
                close();
                return;
            }
            if (sign && !perlin::book::ValidTitle(book->document.title, book->document.edition))
                return;
            if (!live->FinishBook(book->document, sign)) {
                if (live->BookOpen(book->document.token)) {
                    book->error = "Book changed or could not be saved";
                    signature.clear();
                    return;
                }
            }
            close();
        };
        for (const auto& t : host.inputManager.TakeTyped()) {
            if (IsEscape(t)) {
                if (book->signing || !book->pendingUrl.empty())
                    book->Click("book:back", 0, 0);
                else if (book->document.edition == perlin::book::Edition::Bedrock &&
                         book->document.editable) {
                    finish(false);
                    return true;
                } else {
                    close();
                    return true;
                }
            } else if (!book->Edit(t) && !t.character && !book->signing && book->pendingUrl.empty()) {
                if (t.key == Key::Left && book->focus == -1)
                    book->Step(-1);
                if (t.key == Key::Right && book->focus == -1)
                    book->Step(1);
            }
            signature.clear();
        }
        const float wheel = host.inputManager.Scroll();
        if (wheel != 0 && !book->signing && book->pendingUrl.empty()) {
            size_t side = book->spread && gui.ToGui(host.input.MouseX()) >= gui.w / 2.f ? 1 : 0;
            auto& scroll = book->scroll[side];
            if (wheel > 0)
                scroll = scroll > 0 ? scroll - 1 : 0;
            else
                ++scroll;
            book->autoScroll = false;
            signature.clear();
        }
        // The retained scene changes only on input, resource reload, resize or caret blink.
        const auto blink =
            std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() / 500;
        const std::string key = std::to_string(gui.w) + ":" + std::to_string(gui.h) + ":" +
                                std::to_string(book->WantsKeyboard() ? blink : 0) + ":" +
                                std::to_string(host.bookPack->Generation()) + ":" +
                                std::to_string(host.bookServerPacks->Generation()) + ":" +
                                std::to_string(ui::UiAssets::RootGeneration().load());
        if (signature != key || !hud.Overlay().HasOverlay()) {
            auto doc = book->Build(gui.w, gui.h, blink % 2 == 0, *host.bookAssets, *host.bookFont,
                                   *host.bookPack, *host.bookServerPacks);
            std::string error;
            if (!hud.Overlay().SetOverlay(doc, error)) {
                Log("book", "could not build screen: {}", error);
                close();
                return true;
            }
            signature = key;
        }
        const float x = gui.ToGui(host.input.MouseX()), y = gui.ToGui(host.input.MouseY());
        hud.Overlay().MouseMove(x, y);
        hud.UpdateOverlay(fbW, fbH, host.options.guiScale);
        const bool down = host.input.IsMouseDown(0);
        if (!down && leftDown && now - openedAt > std::chrono::milliseconds(150)) {
            leftDown = down;
            const std::string id = hud.Overlay().OverlayHover();
            if (id == "book:done" || id == "book:finalize") {
                finish(id == "book:finalize");
                return true;
            }
            if (id == "book:open-url" && !book->pendingUrl.empty()) {
                if (host.openUrl)
                    host.openUrl(book->pendingUrl);
                book->pendingUrl.clear();
            } else if (id.starts_with("book:action:") && !book->document.editable &&
                       book->pendingUrl.empty()) {
                const std::string_view rest = std::string_view(id).substr(12);
                const size_t colon = rest.find(':');
                size_t p = 0, a = 0;
                if (colon != std::string_view::npos) {
                    const auto [pp, pe] = std::from_chars(rest.data(), rest.data() + colon, p);
                    const auto [ap, ae] =
                        std::from_chars(rest.data() + colon + 1, rest.data() + rest.size(), a);
                    if (pe == std::errc{} && ae == std::errc{} && pp == rest.data() + colon &&
                        ap == rest.data() + rest.size() && p < book->document.pages.size() &&
                        a < book->document.pages[p].actions.size()) {
                        const auto& action = book->document.pages[p].actions[a].value;
                        if (action.starts_with("java:run:")) {
                            live->RunBookCommand(book->document.token, p, a);
                            close();
                            return true;
                        }
                        if (action.starts_with("java:page:")) {
                            size_t target = 0;
                            const auto value = std::string_view(action).substr(10);
                            const auto [end, ec] =
                                std::from_chars(value.data(), value.data() + value.size(), target);
                            if (ec == std::errc{} && end == value.data() + value.size() && target > 0 &&
                                target <= book->document.pages.size()) {
                                book->page = target - 1;
                                book->scroll = {};
                            }
                        } else if (action.starts_with("url:https://") || action.starts_with("url:http://")) {
                            book->pendingUrl = action.substr(4);
                            book->Focus(-1);
                        }
                    }
                }
            } else if (book->pendingUrl.empty() || id == "book:back")
                book->Click(id, x, y);
            signature.clear();
        }
        leftDown = down;
        return true;
    }
}
