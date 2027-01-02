#include "client/screen/screens/EmoteScreen.hpp"

#include "client/screen/screens/ScreenSupport.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/ui/ChatLog.hpp"
#include "client/ui/TextEdit.hpp"
#include "client/ui/GuiViewport.hpp"
#include "util/Log.hpp"

#include <algorithm>

namespace perlin::screen {
    Claim EmoteScreen::Update(Frame& frame) {
        const bool opening = !IsOpen();
        if (opening && (!host.inputManager.Pressed(Action::Emotes) || host.input.TextMode()))
            return Claim::None;

        // Server forms, death, inventory and pause run first and can take over the overlay.
        if (host.screens.AnyOpen({Id::Form, Id::Death, Id::Inventory, Id::Pause, Id::Bed, Id::Asset}) ||
            host.chat.IsOpen()) {
            host.screens.Close(*this);
            return Claim::None;
        }
        auto& hud = frame.hud;
        auto* live = frame.live;
        const auto gui = ui::OverlayViewport(hud, frame.fbW, frame.fbH);
        if (!live || !live->CanPlayEmotes() || live->Player().Sleeping() ||
            host.hudState.mode == ui::GameMode::Spectator || gui.w < 176 || gui.h < 136) {
            if (!opening)
                CloseOverlay(host, hud, *this);
            return Claim::None;
        }
        using Part = ui::EmotePart;
        const bool resized = gui.w != wheel.width || gui.h != wheel.height || scale != gui.scale;
        if (opening || resized) {
            wheel = ui::EmoteWheel(gui.w, gui.h);
            scale = gui.scale;
            pressed = {};
            grab = -1;
            scrollRemainder = 0;
            menu.scroll = std::clamp(menu.scroll, 0, wheel.MaxScroll(menu));
        }
        if (opening) {
            menu.CloseGallery();
            menu.SyncPages(pages);
            host.screens.Open(*this);
            openedAt = SimClock::Now();
            host.input.SetTextMode(true);
            CenterCursorForGui(host);
        }

        auto& slots = pages[menu.page];
        const auto previous = menu.State();
        const auto oldSelection = menu.selected;
        bool cancel = false;
        ui::EmoteTarget action;
        for (const auto& key : host.inputManager.TakeTyped()) {
            if (!key.character && !key.repeat && IsEscape(key)) {
                if (menu.searching)
                    menu.searching = false;
                else if (menu.browsing)
                    action = {Part::Done};
                else
                    cancel = true;
                break;
            }
            if (!key.character && key.mouse < 0 && !menu.searching) {
                if (key.key == Key::Left || (!menu.browsing && key.key == Key::PageUp)) {
                    action = {Part::PrevPage};
                    continue;
                }
                if (key.key == Key::Right || (!menu.browsing && key.key == Key::PageDown)) {
                    action = {Part::NextPage};
                    continue;
                }
            }
            if (menu.browsing && !key.character && key.mouse < 0) {
                if (key.ctrl && key.key == 'F') {
                    menu.searching = true;
                    continue;
                }
                if (key.key == Key::Up || key.key == Key::Down || key.key == Key::PageUp ||
                    key.key == Key::PageDown) {
                    const int step = key.key == Key::Up || key.key == Key::Down ? 1 : wheel.visibleRows;
                    const int sign = key.key == Key::Up || key.key == Key::PageUp ? -1 : 1;
                    menu.Navigate(sign * step, wheel.visibleRows);
                    continue;
                }
            }
            if (menu.searching) {
                if (!key.character && (key.key == Key::Enter || key.key == Key::Tab)) {
                    menu.searching = false;
                    if (key.key == Key::Enter && menu.selected == emotes::Id::None)
                        action = {Part::Card, menu.scroll};
                    break;
                }
                const ui::TextLimits limits{.maxBytes = 48, .accept = [](uint32_t cp) {
                                                return cp >= 32 && cp <= 126;
                                            }};
                auto& edit = ui::TextEdit::Focused();
                const auto old = menu.query;
                if (edit.Apply(key, menu.query, limits)) {
                    edit.State(menu.query, menu.caret, menu.selectionStart, menu.selectionEnd);
                    if (old != menu.query) {
                        menu.Refilter();
                        pressed = {};
                        scrollRemainder = 0;
                    }
                }
                continue;
            }
            if (key.character || key.repeat)
                continue;
            if (MatchesBinding(host.options, key, Action::Emotes)) {
                cancel = true;
                break;
            }
            if (key.key >= '1' && key.key <= '8')
                action = {Part::Slot, key.key - '1'};
            else if (key.key > Key::Keypad0 && key.key <= Key::Keypad0 + 8)
                action = {Part::Slot, key.key - Key::Keypad0 - 1};
            else if (key.key == Key::Tab)
                action = {menu.browsing ? Part::Done : Part::Browse};
            else if (key.key == Key::Delete && menu.browsing)
                action = {Part::Clear};
            else if (key.key == Key::Enter) {
                if (menu.browsing)
                    action = {menu.selected == emotes::Id::None ? Part::Card : Part::Done, menu.scroll};
                else {
                    const auto first = std::ranges::find_if(slots, [](auto id) {
                        return id != emotes::Id::None;
                    });
                    if (first != slots.end())
                        action = {Part::Slot, static_cast<int>(first - slots.begin())};
                }
            }
        }
        const auto pointer = [&](float x, float y) {
            x = gui.ToGui(x);
            y = gui.ToGui(y);
            hud.Overlay().MapPanelPointer(x, y);
            return std::pair{x, y};
        };
        const auto hit = [&](float x, float y) {
            const auto [px, py] = pointer(x, y);
            return wheel.Hit(px, py, menu, pages[menu.page]);
        };
        for (const auto& event : host.inputManager.TakeGuiButtons()) {
            if (event.key != Mouse::Left)
                continue;
            if (event.type == InputEvent::MouseDown) {
                pressed = hit(event.x, event.y);
                if (pressed.part == Part::Scrollbar) {
                    const auto thumb = wheel.Thumb(menu);
                    const auto [x, y] = pointer(event.x, event.y);
                    grab = thumb.Contains(x, y) ? y - thumb.y : thumb.h * .5f;
                    menu.searching = false;
                } else if (pressed.part == Part::None)
                    menu.searching = false;
            } else if (event.type == InputEvent::MouseUp) {
                if (grab >= 0) {
                    menu.scroll = wheel.DragScroll(menu, pointer(event.x, event.y).second, grab);
                    grab = -1;
                } else if (action.part == Part::None && pressed == hit(event.x, event.y))
                    action = pressed;
                pressed = {};
            }
        }
        const auto before = slots;
        const auto play = cancel ? emotes::Id::None : menu.Activate(action, slots);
        if (action.part == Part::ResetSearch || action.part == Part::Browse || action.part == Part::Done) {
            ui::TextEdit::Focused().Reset();
            grab = -1;
            scrollRemainder = 0;
        }
        if (menu.browsing) {
            if (grab >= 0)
                menu.scroll =
                    wheel.DragScroll(menu, pointer(host.input.ScreenX(), host.input.ScreenY()).second, grab);
            else if (const float steps = host.inputManager.Scroll(); steps != 0.f) {
                scrollRemainder += steps;
                const int rows = static_cast<int>(scrollRemainder);
                scrollRemainder -= rows;
                menu.scroll = std::clamp(menu.scroll - rows, 0, wheel.MaxScroll(menu));
            }
            if (menu.selected != oldSelection && menu.selected != emotes::Id::None) {
                if (const int index = menu.Index(); index >= 0)
                    menu.scroll = std::clamp(menu.scroll, index - wheel.visibleRows + 1, index);
            }
        }
        if (!menu.browsing && action.part == Part::None && !cancel) {
            scrollRemainder += host.inputManager.Scroll();
            const int turns = static_cast<int>(scrollRemainder);
            scrollRemainder -= turns;
            if (turns)
                menu.TurnPage(-turns);
        }
        if (cancel || play != emotes::Id::None) {
            CloseOverlay(host, hud, *this);
            if (!cancel)
                live->PlayEmote(play);
            return Claim::Frame;
        }
        if (slots != before) {
            menu.SyncPages(pages);
            save();
        }
        if (previous != menu.State())
            pressed = {};
        const auto hover = hit(host.input.ScreenX(), host.input.ScreenY());
        if (opening || resized || previous != menu.State() || slots != before || hover != highlighted ||
            !hud.Overlay().HasOverlay()) {
            highlighted = hover;
            std::string error;
            if (!hud.Overlay().SetOverlay(wheel.Build(menu, pages[menu.page], hover), error)) {
                Log("ui", "emote screen: {}", error);
                CloseOverlay(host, hud, *this);
                return Claim::Frame;
            }
        }
        // The pointer drives the native buttons' hover look (Browse, arrows, Clear slot, Done); the
        // overlay only redraws when the hovered control changes.
        const auto [mx, my] = pointer(host.input.ScreenX(), host.input.ScreenY());
        hud.Overlay().MouseMove(mx, my);
        hud.UpdateOverlay(frame.fbW, frame.fbH, host.options.guiScale);
        return Claim::Frame;
    }

    void EmoteScreen::DrawPreview(entity::EntityRenderer& renderer, const entity::Entity& self, double time,
                                  float dt, const motion::Pose& pose) const {
        if (pose.alpha < .5f)
            return;
        const auto& slots = pages[menu.page];
        const auto now = SimClock::Now();
        const int first = menu.browsing ? menu.scroll : 0;
        const int end = menu.browsing ? std::min(menu.Count(), first + wheel.visibleRows)
                                      : static_cast<int>(slots.size());
        entity::Entity doll;
        doll.type = "minecraft:player";
        doll.isPlayer = doll.isSelf = doll.onGround = true;
        doll.javaEdition = self.javaEdition;
        doll.skin = self.skin;
        doll.moveSerial = 1;
        entity::EntityRenderer::FrameIn in;
        in.bedrockAnimations = host.options.BedrockAnimations();
        in.bedrockStyle = host.options.BedrockRendering();
        in.firstPerson = false;
        in.time = time;
        in.dt = dt;
        in.camera = doll.pos;
        for (int i = first; i < end; ++i) {
            const auto* animation = menu.browsing ? menu.At(i) : emotes::Find(slots[i]);
            if (!animation)
                continue;
            const auto preview = wheel.Preview(i, menu.browsing, menu.scroll);
            if (preview.w <= 0)
                continue; // scrolled out of the list
            const int size = static_cast<int>(std::lround(preview.w * scale));
            int clip[4] = {static_cast<int>(std::lround(preview.x * scale)),
                           static_cast<int>(std::lround(preview.y * scale)), size, size};
            float cx = clip[0] + size * .5f, feet = clip[1] + size * .96f, units = size * .37f;
            pose.Transform(cx, feet, units, clip);
            // Renderer views belong to visible cells, not to the hundreds of possible clips.
            doll.runtimeId = 0xFFFFFFFFFFFF0005ull + static_cast<uint64_t>(i - first);
            const auto cycle = std::chrono::milliseconds(animation->ticks * 50 + 200);
            doll.emote = {animation->id, now - ((now - openedAt) % cycle)};
            renderer.RenderDoll(doll, in, cx, feet, units, clip, 0.f);
        }
    }
}
