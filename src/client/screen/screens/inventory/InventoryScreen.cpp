#include "client/screen/screens/inventory/InventoryScreen.hpp"

#include "client/screen/screens/ScreenSupport.hpp"
#include "client/screen/screens/books/BookLayout.hpp"
#include "client/screen/screens/inventory/windows/InventoryWindow.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/ChatLog.hpp"
#include "client/ui/GuiViewport.hpp"
#include "client/ui/Hud.hpp"
#include "client/ui/TextEdit.hpp"
#include "protocol/Types.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"
#include "util/Platform.hpp"

#include <algorithm>
#include <utility>

namespace perlin::screen {
    namespace {
        constexpr auto kChestWarmInterval = std::chrono::seconds(1);
        constexpr auto kMountOpenTimeout = std::chrono::milliseconds(450);
        constexpr auto kHintTime = std::chrono::milliseconds(1500);
        // Typed keys that opened the screen can still arrive for this long.
        constexpr auto kTypingDelay = std::chrono::milliseconds(150);

        // Preview only. The session distributes the actual stack on release.
        void PreviewDrag(ui::InventoryView& view, const SlotDrag& drag) {
            if (!drag.Active() || view.cursor.Empty())
                return;
            std::vector<ui::HudItem*> targets;
            for (const auto slot : drag.slots) {
                auto* item = slot.part == ui::SlotPart::Horse ? nullptr : ui::ItemAt(view, slot);
                if (item &&
                    (item->Empty() || (item->name == view.cursor.name && item->aux == view.cursor.aux)))
                    targets.push_back(item);
            }
            if (targets.size() < 2)
                return;
            const int each = drag.button == SlotDrag::Button::Right
                                 ? 1
                                 : std::max(1, view.cursor.count / static_cast<int>(targets.size()));
            for (auto* item : targets) {
                const int amount = std::min(each, view.cursor.count);
                if (amount <= 0)
                    break;
                if (item->Empty()) {
                    *item = view.cursor;
                    item->count = 0;
                }
                item->count += amount;
                view.cursor.count -= amount;
            }
            if (view.cursor.count <= 0)
                view.cursor = {};
        }

        void ReadDialFrames(ui::InventoryView& view) {
            const auto read = [&](const ui::HudItem& item) {
                if (const int frame = ui::DialFrame(item.name); frame >= 0)
                    view.dialFrames.push_back(frame);
            };
            const auto readAll = [&](const auto& items) {
                std::ranges::for_each(items, read);
            };
            readAll(view.slots);
            readAll(view.armor);
            readAll(view.craft);
            readAll(view.work);
            readAll(view.horseItems);
            readAll(view.chestItems);
            readAll(view.recipePreview);
            for (const auto& recipe : view.recipes)
                read(recipe.out);
            read(view.offhand);
            read(view.output);
            read(view.cursor);
        }
    }

    bool InventoryScreen::ShowsWorkbench() const {
        return window == &ui::workbenchWindow;
    }

    bool InventoryScreen::ShowsPlayer(bool creativeMode) {
        return !jsonPanel && window->ShowsPlayer() &&
               (!creativeMode || edition->Creative(*this).ShowsPlayer());
    }

    bool InventoryScreen::ShowsMount() const {
        return window == &ui::horseWindow;
    }

    const ui::HudItem* InventoryScreen::StandItem() const {
        if (!IsOpen() || jsonPanel || !drawn)
            return nullptr;
        const ui::InventoryView& view = drawn->view.view;
        return view.window->StandItem(view);
    }

    void InventoryScreen::ApplyServerOptions(GameSession& live) {
        const auto options = live.ServerUi().InventoryOptions();
        if (optionsSession != &live || (options.serial == 0 && optionsSerialSeen != 0)) {
            optionsSession = &live;
            optionsSerialSeen = 0;
            book.onlyCraftable = false;
            book.search.clear();
            book.tab.clear();
        }
        const bool workbench = ShowsWorkbench();
        if (options.serial == 0 || (options.serial == optionsSerialSeen && workbench == optionsWorkbench))
            return;
        optionsSerialSeen = options.serial;
        optionsWorkbench = workbench;
        book.onlyCraftable = options.filtering;
        using LeftTab = proto::SetPlayerInventoryOptionsPacketLeftTab;
        constexpr int firstTab = static_cast<int>(LeftTab::Construction);
        if (options.leftTab >= firstTab && options.leftTab <= static_cast<int>(LeftTab::Survival))
            creative.SelectTab(options.leftTab - firstTab);
        using Layout = proto::SetPlayerInventoryOptionsPacketLayout;
        const auto layout = static_cast<Layout>(workbench ? options.craftingLayout : options.layout);
        if (layout >= Layout::InventoryOnly && layout <= Layout::RecipeBookOnly) {
            book.open = layout != Layout::InventoryOnly;
            previewBookOpened = true;
        }
        book.TurnToFirstPage();
        book.Expire();
    }

    void InventoryScreen::Open(TimePoint now) {
        chestUi.ResetInteraction();
        host.screens.Open(*this);
        openedAt = now;
        jsonPanel = false;
        pointer.drag.Cancel();
        creative.Open();
        javaCreative.Open();
        leftDown = host.input.IsMouseDown(Mouse::Left);
        rightDown = host.input.IsMouseDown(Mouse::Right);
        middleDown = host.input.IsMouseDown(Mouse::Middle);
        host.inputManager.TakeGuiButtons();
        host.inputManager.TakeTyped();
        drawn.reset();
        host.input.SetTextMode(true);
        screen::CenterCursorForGui(host);
    }

    void InventoryScreen::Leave(GameSession* live) {
        OverlayScreen::Leave(live);
        // The next world may already have opened a window of its own.
        if (live && !live->Carried().ContainerJustOpened())
            live->Inventory().Close();
        pointer.hover = {};
    }

    void InventoryScreen::Close(ui::Hud& hud, GameSession* live) {
        Leave(live);
        hud.Overlay().ClearOverlay();
        host.screens.Close(*this);
        if (!host.chat.IsOpen() && !host.screens.IsOpen(Id::Death))
            host.input.SetTextMode(false);
    }

    void InventoryScreen::OpenWhenAsked(GameSession* live, TimePoint now) {
        const bool workbenchOpened = live && live->Carried().TakeWorkbenchOpened();
        const bool horseOpened = live && live->TakeHorseOpened();
        const bool containerOpened = live && live->Carried().TakeChestOpened();
        if (containerOpened)
            menuPage = 0;
        if (containerOpened || horseOpened || workbenchOpened)
            mountAsked.reset();
        const bool packs = live && edition->HasPackLayouts();
        if (packs && (now - lastWarm > kChestWarmInterval || containerOpened)) {
            lastWarm = now;
            chestUi.SetScreenFades(true);
            chestUi.Warm(host.serverPackDirectories());
        }
        const bool dead = host.screens.IsOpen(Id::Death);
        if (!dead && ((!IsOpen() && (workbenchOpened || horseOpened || containerOpened)) ||
                      (containerOpened && edition->RestartsForNewWindow())))
            Open(now);

        const bool canOpen = (live || preview) && !dead && !host.screens.IsOpen(Id::Form) &&
                             !host.screens.IsOpen(Id::Pause) && !host.chat.IsOpen() &&
                             host.hudState.mode != ui::GameMode::Spectator;
        // While riding, the server decides the window: wait for it instead of showing the
        // player inventory first when the mount is a chest boat.
        const bool mountAnswered = mountAsked && live && live->Carried().window.open;
        const bool opening = host.inputManager.Pressed(Action::Inventory) && !mountAsked;
        if (!IsOpen() && canOpen && (opening || mountAnswered || (preview && !previewOpened))) {
            previewOpened = true;
            if (opening && live && live->Movement().RidingUid() != 0 && live->Inventory().OpenMount()) {
                mountAsked = now;
            } else {
                mountAsked.reset();
                Open(now);
                // The mount already answered with its window; do not ask for the inventory again.
                if (live && !mountAnswered)
                    live->Inventory().Open();
            }
        }
        if (live && mountAsked && now - *mountAsked > kMountOpenTimeout) {
            mountAsked.reset();
            if (live->Movement().RidingUid() != 0 && !live->Carried().inventory.horseOpen &&
                !live->Carried().inventory.chestOpen)
                live->Inventory().Open();
            if (!IsOpen())
                Open(now);
        }
    }

    Claim InventoryScreen::Update(Frame& frame) {
        ui::Hud& hud = frame.hud;
        GameSession* live = frame.live;
        const auto now = Clock::now();
        if (live)
            live->PumpInventory();
        if (!IsOpen() || live != editionSession) {
            editionSession = live;
            edition = &InventoryEditionOf(live);
        }
        OpenWhenAsked(live, now);

        const auto viewport = ui::OverlayViewport(hud, frame.fbW, frame.fbH);
        if (!IsOpen()) {
            if (live && edition->HasPackLayouts() && viewport.scale > 0)
                chestUi.Prewarm(viewport.w, viewport.h);
            return Claim::None;
        }
        const auto events = host.inputManager.TakeGuiButtons();
        bool close = false;
        if constexpr (platform::kMobile) {
            // Handle taps before any slot, outside-drop or creative inventory action.
            const ui::InventoryCloseButton bounds(viewport.w);
            close = std::ranges::any_of(events, [&](const InputEvent& event) {
                float x = viewport.ToGui(event.x), y = viewport.ToGui(event.y);
                hud.Overlay().MapPanelPointer(x, y);
                return event.type == InputEvent::MouseDown && event.key == Mouse::Left &&
                       bounds.Contains(x, y);
            });
        }

        ui::InventoryView view;
        edition->Read(view, live, host);
        window = view.window;
        if (live)
            ApplyServerOptions(*live);
        if (preview && !previewBookOpened && PERLIN_ENV("PERLIN_PREVIEW_BOOK")) {
            previewBookOpened = true;
            book.open = true;
        }
        const bool creativeMode =
            ((live || preview) && host.hudState.mode == ui::GameMode::Creative && window->ShowsPlayer()) ||
            (preview && PERLIN_ENV("PERLIN_PREVIEW_CREATIVE") && !ShowsWorkbench());

        close |= std::exchange(closeClicked, false);
        close |= live && live->Inventory().TakeServerClose();
        close |= host.screens.IsOpen(Id::Death);
        if (HandleKeys(view, live, creativeMode, close)) {
            Close(hud, live);
            return Claim::None;
        }

        if (PERLIN_ENV("PERLIN_PREVIEW_ADV"))
            host.advancedTooltips = true;
        view.advancedTooltips = host.advancedTooltips;
        view.effects = ui::EffectRows(host.hudState.effects);
        InventoryFrame input = ReadPointer(hud, live, frame.fbW, frame.fbH);
        input.acceptsPointer = live && now - openedAt > edition->OpeningDelay();
        if (creativeMode) {
            ReadDialFrames(view);
            edition->Creative(*this).Update(input, view, pointer);
        } else {
            UpdateWindow(input, view, events);
        }
        return Claim::None;
    }

    bool InventoryScreen::HandleKeys(const ui::InventoryView& view, GameSession* live, bool creativeMode,
                                     bool closing) {
        CreativePage* page = creativeMode ? &edition->Creative(*this) : nullptr;
        const bool searching = page && page->Searching();
        const bool windowTyping = live && window->Typing(view);
        const bool packTyping = jsonPanel && chestUi.Editing();
        wantsKeyboard = searching || windowTyping || packTyping;
        bool close = closing;
        for (const auto& typed : host.inputManager.TakeTyped()) {
            if (close || Clock::now() - openedAt < kTypingDelay)
                continue;
            if (!typed.character && typed.key == Key::Escape) {
                close = true;
            } else if (packTyping) {
                ui::TextEdit::Focused().Apply(typed, chestUi.EditedText(),
                                              ui::TextLimits{.maxChars = chestUi.EditLimit()});
                chestUi.ApplyEdit();
            } else if (page && page->Key(typed, view, live, host)) {
                continue;
            } else if (windowTyping) {
                if (!window->Type(typed, view, *live) && MatchesBinding(typed, Action::Inventory))
                    close = true;
            } else if (searching) {
                if (!ui::TextEdit::Focused().Apply(typed, page->search, ui::TextLimits{.maxBytes = 50}) &&
                    live)
                    HandleSlotKey(typed, *live);
            } else if (MatchesBinding(typed, Action::Inventory)) {
                close = true;
            } else if (live) {
                HandleSlotKey(typed, *live);
            }
        }
        return close;
    }

    void InventoryScreen::HandleSlotKey(const InputManager::Typed& typed, GameSession& live) {
        const auto slot = pointer.Slot();
        if (!slot || (jsonPanel && !chestUi.AllowsSlotTransfer(pointer.hover)))
            return;
        const int address = ui::SlotAddress(*slot).value();
        if (MatchesBinding(typed, Action::Drop)) {
            live.Inventory().DropSlot(address, typed.ctrl);
        } else if (MatchesBinding(typed, Action::SwapOffhand)) {
            live.Inventory().SwapOffhand(address);
        } else {
            for (int key = 0; key < inventory::kHotbarCount; ++key) {
                if (!MatchesBinding(typed, static_cast<Action>(static_cast<int>(Action::Hotbar1) + key)))
                    continue;
                live.Inventory().HotbarKey(address, key);
                return;
            }
        }
    }

    InventoryFrame InventoryScreen::ReadPointer(ui::Hud& hud, GameSession* live, int fbW, int fbH) {
        const auto viewport = ui::OverlayViewport(hud, fbW, fbH);
        const auto button = [&](int key, bool& wasDown) {
            const bool down = host.input.IsMouseDown(key), before = std::exchange(wasDown, down);
            return InventoryFrame::Button{down, down && !before};
        };
        glm::vec2 position = screen::PointerOrPreview(host.input) / static_cast<float>(viewport.scale);
        hud.Overlay().MapPanelPointer(position.x, position.y);
        mouseX = position.x;
        mouseY = position.y;
        return {.host = host,
                .hud = hud,
                .live = live,
                .fbW = fbW,
                .fbH = fbH,
                .scale = viewport.scale,
                .guiW = viewport.w,
                .guiH = viewport.h,
                .pointer = position,
                .left = button(Mouse::Left, leftDown),
                .right = button(Mouse::Right, rightDown),
                .middle = button(Mouse::Middle, middleDown),
                .shift = host.input.IsKeyDown(Key::Shift)};
    }

    void InventoryScreen::ReadLecternPage(ui::InventoryView& view) const {
        const auto& text = view.java.controls.page;
        if (text.empty())
            return;
        book::Page page;
        page.text = text;
        const auto measure = [this](const std::string& run, bool bold) {
            return host.bookFont ? host.bookFont->Width(run, 1.f, bold) : 6.f;
        };
        constexpr int lineWidth = 148;
        for (const auto& line : ui::booklayout::Wrap(page, lineWidth, measure).lines)
            view.lecternLines.push_back(page.text.substr(line.begin, line.end - line.begin));
    }

    void InventoryScreen::ReadRecipes(ui::InventoryView& view, GameSession* live, TimePoint now) {
        const int grid = window->CraftingGrid();
        if (grid == 0)
            return;
        if (live)
            edition->ReadRecipePreview(view, *live,
                                       std::chrono::duration_cast<std::chrono::milliseconds>(now - openedAt));
        view.bookOpen = book.open;
        if (!book.open)
            return;
        if (book.NeedsRecipes(now))
            book.SetRecipes(edition->Recipes(live, grid), now, live);
        book.Show(view);
    }

    bool InventoryScreen::HasRecipeBook() const {
        return IsOpen() && window && !jsonPanel && window->CraftingGrid() > 0;
    }

    void InventoryScreen::SetRecipeBook(GameSession& live, bool open, std::string tab, std::string search,
                                        bool craftableOnly) {
        if (book.open != open) {
            book.open = open;
            edition->RecipeBookToggled(live, open);
        }
        if (book.tab != tab || book.search != search || book.onlyCraftable != craftableOnly)
            book.TurnToFirstPage();
        book.tab = std::move(tab);
        book.search = std::move(search);
        book.onlyCraftable = craftableOnly;
        book.Expire();
    }

    void InventoryScreen::UpdateWindow(InventoryFrame& frame, ui::InventoryView& view,
                                       const std::vector<InputEvent>& events) {
        menuPage = std::clamp(menuPage, 0, window->MenuPages(view) - 1);
        view.menuPage = menuPage;
        if (window->CyclesHints())
            view.hintStep = static_cast<int>((Clock::now() - openedAt) / kHintTime);
        ReadLecternPage(view);
        PreviewDrag(view, pointer.drag);
        ReadRecipes(view, frame.live, Clock::now());
        ReadDialFrames(view);

        bool scrolling = false;
        if (jsonPanel) {
            const auto at = frame.pointer;
            chestUi.Scroll(host.inputManager.Scroll(), at.x, at.y);
            scrolling = chestUi.ScrollPointer(at.x, at.y, frame.left.pressed && !pointer.drag.Active(),
                                              frame.left.down);
        }
        if (frame.hud.Overlay().HasOverlay())
            pointer.hover = frame.HitAt(frame.pointer);
        view.hovered = pointer.hover;
        if (view.chestRows > 0 && edition->HasPackLayouts())
            chestUi.Warm(host.serverPackDirectories());
        Draw(frame, view, edition->PackScreen(view, chestUi));
        frame.FollowPointer();

        if (!frame.live)
            return;
        if (edition->HandlesEveryPress(view))
            HandleEvents(frame, view, events, scrolling);
        else if (!scrolling)
            HandleButtons(frame, view);
    }

    void InventoryScreen::Draw(InventoryFrame& frame, const ui::InventoryView& view,
                               const std::string& packScreen) {
        const bool packLayout = !packScreen.empty() && chestUi.CanBuild(packScreen);
        const std::string shownScreen = packLayout ? packScreen : std::string();
        const unsigned revision = packLayout ? chestUi.InteractionRevision() : 0;
        auto& overlay = frame.hud.Overlay();
        const auto at = frame.pointer;
        const bool current = drawn && drawn->guiW == frame.guiW && drawn->guiH == frame.guiH &&
                             drawn->tooltip == ui::TooltipRevision() &&
                             drawn->view.packScreen == shownScreen && drawn->view.packRevision == revision &&
                             drawn->view.view == view;
        if (current && overlay.HasOverlay() && !(packLayout && chestUi.NeedsAnimationFrame(at.x, at.y)))
            return;
        // Until the menu is compiled, the page before it stays.
        if (packLayout && !chestUi.Prepare(packScreen, view.title))
            return;
        drawn = Drawn<ShownWindow>{{view, shownScreen, revision}, frame.guiW, frame.guiH};

        std::string error;
        ui::SceneDoc doc;
        jsonPanel = packLayout && chestUi.Build(view, packScreen, at, frame.guiW, frame.guiH, doc, panel);
        if (packLayout && !jsonPanel && chestUi.Problem() != packProblem) {
            packProblem = chestUi.Problem();
            if (!packProblem.empty())
                Log("chest", "json ui: {}, using the built-in layout", packProblem);
        }
        if (jsonPanel && view.window->ShowsPlayer())
            doc.scene.motionTheme = ui::Theme::Inventory;
        if (jsonPanel && !overlay.SetOverlay(ui::WithInventoryClose(std::move(doc), frame.guiW), error)) {
            Log("chest", "{}, using the built-in layout", error);
            jsonPanel = false;
        }
        if (!jsonPanel)
            overlay.SetOverlay(ui::WithInventoryClose(
                                   ui::BuildInventoryScreen(view, at, frame.guiW, frame.guiH), frame.guiW),
                               error);
        pointer.hover = frame.HitAt(at);
    }

    bool InventoryScreen::OutsidePanel(glm::vec2 at, const ui::InventoryView& view,
                                       const InventoryFrame& frame) const {
        if (jsonPanel)
            return at.x < panel[0] || at.y < panel[1] || at.x > panel[0] + panel[2] ||
                   at.y > panel[1] + panel[3];
        return !ui::InventoryPanel(view, frame.guiW, frame.guiH).Contains(at.x, at.y);
    }

    bool InventoryScreen::TakesClicks(ui::SlotRef slot, const ui::InventoryView& view) const {
        switch (slot.part) {
        case ui::SlotPart::Inventory:
            return true;
        case ui::SlotPart::Armor:
        case ui::SlotPart::Offhand:
            return jsonPanel;
        case ui::SlotPart::Container:
            return ui::ItemAt(view, slot) != nullptr;
        default:
            return false;
        }
    }

    void InventoryScreen::HandleEvents(InventoryFrame& frame, const ui::InventoryView& view,
                                       const std::vector<InputEvent>& events, bool scrolling) {
        auto& drag = pointer.drag;
        const auto visit = [&](const ui::SceneHit& hit) {
            if (jsonPanel && !chestUi.AllowsSlotTransfer(hit))
                return;
            if (const auto slot = ui::SlotOf(hit.target); slot && TakesClicks(*slot, view))
                drag.Visit(*slot);
        };
        for (const auto& event : events) {
            glm::vec2 at = glm::vec2(event.x, event.y) / static_cast<float>(frame.scale);
            frame.hud.Overlay().MapPanelPointer(at.x, at.y);
            const bool pressed = event.type == InputEvent::MouseDown;
            if (event.type != InputEvent::MouseMove && event.key == Mouse::Left && jsonPanel &&
                (scrolling || chestUi.ScrollPointer(at.x, at.y, pressed, pressed)))
                continue;
            const auto hit = frame.HitAt(at);
            const bool secondary = event.key == Mouse::Right;
            const auto button = secondary ? SlotDrag::Button::Right : SlotDrag::Button::Left;
            if (event.type == InputEvent::MouseMove) {
                if (drag.Active())
                    visit(hit);
            } else if (pressed) {
                if (!drag.Active())
                    PressInMenu(frame, view, event, at, hit);
                if (closeClicked)
                    break;
            } else if (drag.button == button) {
                // A press and a release in one frame remain a click on the pressed slot.
                if (const auto slot = drag.Release(*frame.live))
                    frame.ClickSlot(*slot, secondary, false);
            }
        }
        pointer.hover = frame.HitAt(frame.pointer);
        if (!drag.Active())
            return;
        // Losing the focus releases the button without an event, which abandons the drag.
        if (drag.Held(frame))
            visit(pointer.hover);
        else
            drag.Cancel();
    }

    void InventoryScreen::PressInMenu(InventoryFrame& frame, const ui::InventoryView& view,
                                      const InputEvent& event, glm::vec2 at, const ui::SceneHit& hit) {
        auto& actions = frame.live->Inventory();
        const bool secondary = event.key == Mouse::Right;
        const auto address = [](ui::SlotRef slot) {
            return ui::SlotAddress(slot).value();
        };
        const auto pointed = ui::SlotOf(hit.target);
        const auto slot = pointed && TakesClicks(*pointed, view) ? pointed : std::nullopt;
        // Only a physical press on an open container cell can drop its stack. Never let pack
        // mappings turn a player inventory or hotbar click into a drop.
        if (jsonPanel && chestUi.PointerAction(hit, secondary) == "button.drop_all" && slot &&
            slot->part == ui::SlotPart::Container) {
            if (!host.dispatchSlotClick(address(*slot), secondary, event.shift))
                actions.DropSlot(address(*slot), true);
            return;
        }
        if (hit.id == "close") {
            closeClicked = true;
            return;
        }
        if (jsonPanel && !secondary && chestUi.PressWidget(hit.id))
            return;
        if (const auto* control = std::get_if<ui::ControlRef>(&hit.target);
            control && control->kind == ui::ControlKind::PlaceOne && jsonPanel && !secondary) {
            const ui::SlotRef source{ui::SlotPart::Container, control->index};
            if (TakesClicks(source, view) && !host.dispatchSlotClick(address(source), false, false))
                actions.AutoPlaceOne(address(source));
            return;
        }
        if (slot) {
            if (jsonPanel && !chestUi.AllowsSlotTransfer(hit))
                return;
            // A held stack can start to be spread, which is decided on release.
            if (!frame.live->Carried().inventory.cursor.Empty() && !event.shift)
                pointer.drag.Start(secondary, *slot);
            else
                frame.ClickSlot(*slot, secondary, event.shift);
        } else if (!pointed && OutsidePanel(at, view, frame)) {
            actions.DropCursor(!secondary);
        }
    }

    void InventoryScreen::HandleButtons(InventoryFrame& frame, const ui::InventoryView& view) {
        auto& drag = pointer.drag;
        if (!frame.acceptsPointer) {
            if (!frame.left.down && !frame.right.down)
                drag.Cancel();
            return;
        }
        const auto target = pointer.DropSlot();
        if (frame.left.pressed || frame.right.pressed) {
            const bool secondary = !frame.left.pressed;
            if (jsonPanel && !drag.Active())
                chestUi.PointerAction(pointer.hover, secondary);
            if (!drag.Active() && !view.cursor.Empty() && target && !frame.shift)
                drag.Start(secondary, *target);
            else
                Press(frame, view, secondary);
        }
        if (!drag.Active())
            return;
        if (drag.Held(frame)) {
            if (target)
                drag.Visit(*target);
            return;
        }
        const bool secondary = drag.button == SlotDrag::Button::Right;
        if (const auto slot = drag.Release(*frame.live))
            frame.live->Inventory().ClickSlot(ui::SlotAddress(*slot).value(), secondary);
    }

    void InventoryScreen::Press(InventoryFrame& frame, const ui::InventoryView& view, bool secondary) {
        GameSession& live = *frame.live;
        const ui::SceneHit& hit = pointer.hover;
        window->PressAnywhere(hit.target, live);
        if (hit.id == "close") {
            closeClicked = true;
        } else if (jsonPanel && !secondary && chestUi.PressWidget(hit.id)) {
            return;
        } else if (const auto* control = std::get_if<ui::ControlRef>(&hit.target)) {
            if (control->kind == ui::ControlKind::RecipeBook) {
                book.open = !book.open;
                edition->RecipeBookToggled(live, book.open);
                book.Expire();
            } else if (!book.Press(*control, view, live)) {
                window->Press(*control, {live, view, !secondary, menuPage});
            }
        } else if (const auto slot = pointer.Slot()) {
            frame.ClickSlot(*slot, secondary, frame.shift);
        } else if (OutsidePanel(frame.pointer, view, frame) &&
                   !ui::OverRecipeBook(view, frame.pointer.x, frame.guiW)) {
            live.Inventory().DropCursor(!secondary);
        }
    }
}
