#include "client/application/ClientApplication.hpp"
#include "client/features/mods/ModViews.hpp"
#include "client/screen/screens/inventory/RecipeBook.hpp"
#include "client/screen/screens/inventory/SlotAddress.hpp"
#include "client/screen/screens/pause/options/SettingsPanel.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

// The screens as plugins see them: their pages, slots and widgets.
namespace perlin {
    namespace {
        using screen::settings::Page;
        constexpr int kNoPanel = -1, kTitlePage = -1;

        // Statistics and advancements ask the server for their data when the player opens them, so plugins only
        // hear of them.
        enum class Where { Anywhere, World, Title, EventOnly };
        struct Route {
            const char* name;
            int view;
            int panel = kNoPanel;
            Where where = Where::Anywhere;
        };
        constexpr int Panel(Page page) {
            return static_cast<int>(page);
        }
        // The first route of a page is its name in events.
        constexpr std::array kRoutes{
            Route{"title", kTitlePage, kNoPanel, Where::Title},
            Route{"servers", kTitlePage, kNoPanel, Where::Title},
            Route{"worlds", kTitlePage, kNoPanel, Where::Title},
            Route{"replays", kTitlePage, kNoPanel, Where::Title},
            Route{"accounts", kTitlePage, kNoPanel, Where::Title},
            Route{"pause", pause_view::kMenu, kNoPanel, Where::World},
            Route{"mods", pause_view::kMods},
            Route{"skins", pause_view::kWardrobe},
            Route{"screenshots", pause_view::kScreenshots},
            Route{"safe-area", pause_view::kSafeArea},
            Route{"report", pause_view::kReport},
            Route{"statistics", pause_view::kJavaStatistics, kNoPanel, Where::EventOnly},
            Route{"advancements", pause_view::kJavaAdvancements, kNoPanel, Where::EventOnly},
            Route{"settings/video", pause_view::kOptions, Panel(Page::Video)},
            Route{"settings/quality", pause_view::kOptions, Panel(Page::Quality)},
            Route{"settings/animations", pause_view::kOptions, Panel(Page::Animations)},
            Route{"settings/particles", pause_view::kOptions, Panel(Page::Particles)},
            Route{"settings/hud", pause_view::kOptions, Panel(Page::Hud)},
            Route{"settings/chat", pause_view::kOptions, Panel(Page::Chat)},
            Route{"settings/language", pause_view::kOptions, Panel(Page::Language)},
            Route{"settings/mouse", pause_view::kOptions, Panel(Page::Mouse)},
            Route{"settings/controller", pause_view::kOptions, Panel(Page::Controller)},
            Route{"settings/touch", pause_view::kOptions, Panel(Page::Touch)},
            Route{"settings/audio", pause_view::kOptions, Panel(Page::Audio)},
            Route{"settings/appearance", pause_view::kOptions, Panel(Page::Appearance)},
            Route{"settings/world", pause_view::kOptions, Panel(Page::World)},
            Route{"settings/packs", pause_view::kOptions, Panel(Page::Resources)},
            Route{"settings/shaders", pause_view::kOptions, Panel(Page::Shaders)},
            Route{"settings/storage", pause_view::kOptions, Panel(Page::Storage)},
            Route{"settings/developer", pause_view::kOptions, Panel(Page::Developer)},
            Route{"settings/perlin", pause_view::kOptions, Panel(Page::Perlin)},
            Route{"settings/profiles", pause_view::kOptions, Panel(Page::Profiles)},
            Route{"settings", pause_view::kOptions},
            Route{"packs", pause_view::kOptions, Panel(Page::Resources)},
            Route{"shaders", pause_view::kOptions, Panel(Page::Shaders)},
        };

        const char* TitleRoute(ui::TitlePage page) {
            using enum ui::TitlePage;
            switch (page) {
            case Main:
                return "title";
            case Servers:
            case Edit:
            case Direct:
            case AddRealm:
                return "servers";
            case Accounts:
            case AccountName:
            case AccountSignIn:
                return "accounts";
            case Replays:
            case ReplayRename:
            case ReplayDelete:
                return "replays";
            default:
                return "worlds";
            }
        }

        bool HasClass(const ui::SceneNode& node, std::string_view wanted) {
            for (std::string_view rest = node.cls; !rest.empty();) {
                const size_t end = rest.find(' ');
                if (rest.substr(0, end) == wanted)
                    return true;
                rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
            }
            return false;
        }
        bool IsButton(const ui::SceneNode& node) {
            if (node.kind == ui::SceneNode::Button)
                return true;
            for (const char* cls : {"btn", "sbtn", "bt", "rbtn", "pg"})
                if (HasClass(node, cls))
                    return true;
            return false;
        }
        void AddText(const ui::SceneNode& node, std::string& out, int depth = 0) {
            for (const auto& run : node.runs)
                if (out.size() < 256)
                    out += run.text;
            if (depth < 4)
                for (const auto& child : node.children)
                    AddText(child, out, depth + 1);
        }

        enum WidgetKind : int32_t { Other = 0, Button = 1, Slider = 2, Slot = 3, Control = 4 };

        std::optional<abi::ScreenWidgetRect> WidgetOf(const ui::UiBackend::ScreenNode& shown) {
            const auto& node = *shown.node;
            abi::ScreenWidgetRect out;
            if (const auto slot = ui::SlotOf(node.target)) {
                out.id = "slot:" + std::to_string(*ui::SlotAddress(*slot));
                out.kind = Slot;
            } else if (const auto* control = std::get_if<ui::ControlRef>(&node.target)) {
                out.id = "control:" + std::to_string(static_cast<int>(control->kind)) + ":" +
                         std::to_string(control->index);
                out.kind = Control;
            } else {
                if (node.id.empty() || node.id == "tip" || node.id == "dim" || node.id == "cursor" ||
                    !shown.takesPointer)
                    return std::nullopt;
                out.id = node.id;
                out.kind = node.kind == ui::SceneNode::Slider ? Slider : IsButton(node) ? Button : Other;
            }
            if (out.kind == Button || out.kind == Slider)
                AddText(node, out.text);
            out.x = shown.rect.x;
            out.y = shown.rect.y;
            out.width = shown.rect.w;
            out.height = shown.rect.h;
            out.enabled = !HasClass(node, "off");
            out.hovered = shown.hovered;
            out.focused = HasClass(node, "focus");
            return out;
        }
    }

    const char* ClientApplication::screenRoute() const {
        using screen::Id;
        if (death.IsOpen())
            return "death";
        if (inventory.IsOpen())
            return inventory.ShowsWorkbench() ? "workbench" : "inventory";
        if (pause.IsOpen()) {
            const bool settings = pause.view == pause_view::kOptions;
            for (const Route& route : kRoutes)
                if (route.view == pause.view && route.view != kTitlePage &&
                    (!settings || route.panel == static_cast<int>(pause.panel.page)))
                    return route.name;
            return "pause";
        }
        if (form.IsOpen())
            return form.book ? "book" : "form";
        if (chat.IsOpen())
            return "chat";
        constexpr std::pair<Id, const char*> kOthers[]{
            {Id::Disconnect, "disconnect"}, {Id::Loading, "loading"},
            {Id::Credits, "credits"},       {Id::Bed, "bed"},
            {Id::Emotes, "emotes"},         {Id::Replay, "replay"}};
        for (const auto& [id, name] : kOthers)
            if (screens.IsOpen(id))
                return name;
        return titleScreen.active ? TitleRoute(title.page) : "";
    }

    bool ClientApplication::serverScreen() const {
        if (form.IsOpen())
            return !form.model.local; // plugins have forms of their own
        const auto* live = OwnedSession();
        return inventory.IsOpen() && live &&
               (live->Carried().inventory.chestOpen || live->Carried().inventory.horseOpen ||
                live->Carried().window.workbenchOpen);
    }

    bool ClientApplication::screenTypes() const {
        using Page = ui::TitlePage;
        if (chat.IsOpen() || emoteScreen.WantsKeyboard())
            return true;
        if (form.IsOpen())
            return form.WantsKeyboard() || form.model.focus >= 0;
        if (inventory.IsOpen())
            return inventory.wantsKeyboard || inventory.creative.tab == ui::kCreativeSearchTab;
        if (pause.IsOpen())
            return pause.WantsKeyboard() || pause.optionsUi.bindCapture >= 0;
        return titleScreen.active && title.page != Page::Main;
    }

    bool ClientApplication::openScreenRoute(std::string_view name) {
        const auto route = std::ranges::find_if(kRoutes, [&](const Route& known) {
            return name == known.name;
        });
        auto* live = OwnedSession();
        const bool atTitle = titleScreen.active && !session;
        const bool inWorld = live && !live->Observers().replayMode;
        if (route == kRoutes.end() || (!atTitle && !inWorld))
            return false;
        if ((route->where == Where::Title && !atTitle) || (route->where == Where::World && !inWorld) ||
            route->where == Where::EventOnly)
            return false;
        if (route->view == kTitlePage)
            return !pause.IsOpen() && titleController.OpenRoute(name, Clock::now());

        using screen::Id;
        // The menu only comes up over the game itself, as with its key.
        for (const Id id : {Id::Death, Id::Form, Id::Inventory, Id::Bed, Id::Chat, Id::Loading,
                            Id::Disconnect, Id::Credits, Id::Emotes, Id::Asset})
            if (inWorld && screens.IsOpen(id))
                return false;
        modUi.settingsFor.clear();
        modUi.openPage = options_page::kMain;
        modUi.openPanel = route->panel;
        if (atTitle && !pause.IsOpen()) {
            titleScreen.openView = route->view;
            titleScreen.options = true;
        } else {
            modUi.openView = route->view;
        }
        return true;
    }

    abi::Status ClientApplication::pluginScreenOp(abi::Op op, abi::Reader& r, abi::Writer& w) {
        using abi::Op;
        using abi::Status;
        ui::UiBackend* overlay = hud && hud->Overlay().HasOverlay() ? &hud->Overlay() : nullptr;
        const auto shownItem = [&](int address) {
            const auto* live = OwnedSession();
            const auto* stack = live ? session::StackAt(live->Carried().inventory, address) : nullptr;
            return stack ? mods::ToItem(*stack) : abi::Item{};
        };
        switch (op) {
        case Op::PointerSlotGet: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            abi::PointerSlot out;
            if (overlay && inventory.IsOpen())
                for (const auto& node : overlay->OverlayNodes())
                    if (const auto slot = ui::SlotOf(node.node->target); slot && node.hovered) {
                        out.found = true;
                        out.slot = *ui::SlotAddress(*slot);
                        out.x = node.rect.x;
                        out.y = node.rect.y;
                        out.width = node.rect.w;
                        out.height = node.rect.h;
                        out.item = shownItem(out.slot);
                        break;
                    }
            w.write(out);
            return Status::Ok;
        }
        case Op::SlotRectsGet: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            abi::SlotRectsGetResponse out;
            std::unordered_set<int> seen;
            if (overlay && inventory.IsOpen())
                for (const auto& node : overlay->OverlayNodes())
                    if (const auto slot = ui::SlotOf(node.node->target)) {
                        const int address = *ui::SlotAddress(*slot);
                        // Scrolled out of its list, or a part of the same slot.
                        if (node.rect.w <= 0 || node.rect.h <= 0 || !seen.insert(address).second)
                            continue;
                        out.slots.push_back({address, node.rect.x, node.rect.y, node.rect.w, node.rect.h,
                                             shownItem(address)});
                    }
            std::ranges::sort(out.slots, {}, &abi::SlotRect::slot);
            w.write(out);
            return Status::Ok;
        }
        case Op::ScreenWidgetsGet: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            // Names and codes of accounts are not for plugins.
            if (inputManager.PrivateScreen())
                return Status::Denied;
            if (!overlay)
                return Status::Unavailable;
            abi::ScreenWidgetsGetResponse out;
            std::unordered_set<std::string> seen;
            for (const auto& node : overlay->OverlayNodes())
                if (node.rect.w > 0 && node.rect.h > 0 && out.widgets.size() < 1024)
                    if (auto widget = WidgetOf(node); widget && seen.insert(widget->id).second)
                        out.widgets.push_back(std::move(*widget));
            w.write(out);
            return Status::Ok;
        }
        case Op::RecipeBookGet: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            const auto& book = inventory.book;
            w.write(abi::RecipeBookGetResponse{inventory.HasRecipeBook(), book.open, book.tab, book.search,
                                               book.onlyCraftable});
            return Status::Ok;
        }
        case Op::RecipeBookSet: {
            auto in = r.read<abi::RecipeBookSetRequest>();
            if (!r.Ok() || r.Remaining() || in.search.size() > 128 || !ui::RecipeBook::ValidTab(in.tab))
                return Status::BadArguments;
            auto* live = OwnedSession();
            if (!live || live->Observers().replayMode || !inventory.HasRecipeBook())
                return Status::Unavailable;
            inventory.SetRecipeBook(*live, in.open, std::move(in.tab), std::move(in.search),
                                    in.craftableOnly);
            return Status::Ok;
        }
        case Op::ScreenRoutes: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            abi::ScreenRoutesResponse out;
            for (const Route& route : kRoutes)
                if (route.where != Where::EventOnly)
                    out.routes.emplace_back(route.name);
            w.write(out);
            return Status::Ok;
        }
        case Op::ScreenRouteOpen: {
            const auto in = r.read<abi::ScreenRouteOpenRequest>();
            if (!r.Ok() || r.Remaining() || in.route.empty())
                return Status::BadArguments;
            if (std::ranges::none_of(kRoutes, [&](const Route& route) {
                    return in.route == route.name && route.where != Where::EventOnly;
                }))
                return Status::NotFound;
            w.write(abi::ScreenRouteOpenResponse{openScreenRoute(in.route)});
            return Status::Ok;
        }
        case Op::ScreenClose: {
            if (!r.Ok() || r.Remaining())
                return Status::BadArguments;
            using screen::Id;
            bool closes = titleScreen.active && title.page != ui::TitlePage::Main;
            for (const Id id :
                 {Id::Inventory, Id::Pause, Id::Form, Id::Chat, Id::Bed, Id::Emotes, Id::Credits})
                closes = closes || screens.IsOpen(id);
            for (const Id id : {Id::Death, Id::Loading, Id::Disconnect, Id::Replay})
                closes = closes && !screens.IsOpen(id);
            if (!closes)
                return Status::Unavailable;
            input.OnKeyDown(Key::Escape);
            input.OnKeyUp(Key::Escape);
            return Status::Ok;
        }
        default:
            return Status::UnknownOp;
        }
    }
}
