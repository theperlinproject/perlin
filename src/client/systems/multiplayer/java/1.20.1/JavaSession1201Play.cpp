#include "client/systems/multiplayer/GameSession.hpp"

#include <algorithm>

namespace perlin {
    int java::PlayerActions::HornInstrument(std::string_view instrument) const {
        std::lock_guard lock(game.worldExtraMutex);
        return java::v763::HornInstrument(instrument, game.javaPlay.state1201.tags);
    }

    void java::PlayerActions::SetItemCooldown(std::string_view name, int ticks) {
        std::lock_guard lock(game.statusMutex);
        const std::string item(name);
        game.inventoryState.itemCooldownDefinitions[item] = {item, itemcooldown::Type::Use, ticks};
        game.inventoryState.itemCooldowns.Start(item, std::max(ticks, 0));
    }

    std::shared_ptr<const java::v763::AdvancementTree> java::Screens::AdvancementTree1201() {
        std::lock_guard lock(game.worldExtraMutex);
        if (!game.javaPlay.advancementTree)
            game.javaPlay.advancementTree =
                std::make_shared<java::v763::AdvancementTree>(game.javaPlay.state1201.BuildAdvancementTree());

        return game.javaPlay.advancementTree;
    }

    void java::Screens::SetAdvancementsOpen(bool open, const std::string& tab) {
        if (!game.javaPlay.modern || !game.loadProgress.Initialized() || !game.javaPlay.Transport())
            return;

        java::Writer packet;
        {
            std::lock_guard lock(game.worldExtraMutex);
            if (open && !tab.empty()) {
                const auto it = game.javaPlay.state1201.advancements.find(tab);
                if (it == game.javaPlay.state1201.advancements.end() || !it->second.parent.empty() ||
                    it->second.title.empty())
                    return;

                game.javaPlay.state1201.advancementTab = tab;
                game.javaPlay.advancementTree.reset();
            }
            if (!game.javaPlay.state1201.WriteAdvancementTab(packet, open))
                return;
        }

        game.javaPlay.Transport()->Send(0x25, packet.bytes);
    }

    std::vector<perlin::session::RecipeEntry> java::InventoryActions::Recipes(int side) const {
        std::lock_guard lock(game.statusMutex);
        std::vector<perlin::session::RecipeEntry> entries;
        const auto& book = game.javaPlay.state1201.book;

        std::vector<java::Slot> stacks;
        for (int i = 9; i < 45; ++i) {
            if (!java::Empty(game.javaPlay.inventory.player[i]))
                stacks.push_back(game.javaPlay.inventory.player[i]);
        }

        const int slots = game.javaPlay.inventory.kind == java::WindowKind::Workbench ? 9 : 4;
        if (!game.javaPlay.inventory.window || game.javaPlay.inventory.kind == java::WindowKind::Workbench) {
            for (int i = 1; i <= slots; ++i) {
                if (const auto* slot = game.javaPlay.inventory.At(i); slot && !java::Empty(*slot))
                    stacks.push_back(*slot);
            }
        }

        for (size_t i = 0; i < book.recipes.size(); ++i) {
            const auto& recipe = book.recipes[i];
            if (!recipe.Fits(side) || !book.unlocked.contains(recipe.id) || java::Empty(recipe.result))
                continue;

            entries.push_back(
                {static_cast<int>(i), recipe.Craftable(stacks), game.javaPlay.recipeOutputs[i]});
        }

        return entries;
    }

    std::vector<perlin::session::ItemStackInfo> java::Screens::RecipePreview(size_t cycle) {
        std::scoped_lock lock(game.statusMutex, game.worldExtraMutex);
        const auto& book = game.javaPlay.state1201.book;
        if (game.javaPlay.inventory.window && game.javaPlay.inventory.kind != java::WindowKind::Workbench)
            return {};

        if (book.ghost.empty()) {
            // CraftingMenu only updates the result on the server. Keep a local
            // preview out of the slot changes reported by container clicks.
            const std::span<const java::Slot> slots =
                game.javaPlay.inventory.window
                    ? std::span<const java::Slot>(game.javaPlay.inventory.container)
                    : std::span<const java::Slot>(game.javaPlay.inventory.player);
            const size_t count = game.javaPlay.inventory.window ? 9 : 4;
            if (slots.size() <= count || !java::Empty(slots[0]))
                return {};

            const auto grid = slots.subspan(1, count);
            bool expandable = false;
            if (count == 9 && java::v763::SlotName(grid[4]) == "minecraft:filled_map") {
                const auto id = java::v763::DescribeItem(grid[4]).map;
                if (const auto map = game.serverUi.maps.find(id); map != game.serverUi.maps.end()) {
                    expandable = map->second.javaScale < 4;
                    for (const auto& icon : map->second.javaIcons) {
                        if (icon.type == 8 || icon.type == 9)
                            expandable = false;
                    }
                }
            }

            const auto result = book.SpecialResult(grid, expandable);
            if (java::Empty(result))
                return {};

            return {game.javaInventory.DescribeItem(result)};
        }

        const auto recipe = std::ranges::find(book.recipes, book.ghost, &java::v763::Recipe::id);
        if (recipe == book.recipes.end())
            return {};

        const unsigned side = game.javaPlay.inventory.window ? 3 : 2;
        const auto slots = recipe->Preview(side, cycle);
        std::vector<perlin::session::ItemStackInfo> preview;
        preview.reserve(1 + side * side);
        for (unsigned i = 0; i <= side * side; ++i)
            preview.push_back(game.javaInventory.DescribeItem(slots[i]));

        return preview;
    }

    void java::Screens::SetRecipeBookOpen(bool open) {
        std::lock_guard lock(game.statusMutex);
        if (!game.javaPlay.modern || !game.javaPlay.Transport())
            return;

        auto& settings = game.javaPlay.state1201.book.settings;
        java::Writer packet;
        packet.Var(0); // Crafting book.
        packet.U8(open);
        packet.U8(settings[1]);
        if (game.javaPlay.Transport()->Send(0x21, packet.bytes))
            settings[0] = open;
    }

    void java::InventoryActions::FillRecipe(int index) {
        std::lock_guard lock(game.statusMutex);
        auto& book = game.javaPlay.state1201.book;
        if (!game.javaPlay.Transport() || index < 0 || size_t(index) >= book.recipes.size())
            return;

        if (game.javaPlay.inventory.window && game.javaPlay.inventory.kind != java::WindowKind::Workbench)
            return;

        const auto& recipe = book.recipes[index];
        if (!recipe.Fits(game.javaPlay.inventory.window ? 3 : 2) || !book.unlocked.contains(recipe.id))
            return;

        if (book.highlighted.contains(recipe.id)) {
            java::Writer seen;
            seen.String(recipe.id);
            if (game.javaPlay.Transport()->Send(0x22, seen.bytes))
                book.highlighted.erase(recipe.id);
        }

        java::Writer request;
        request.U8(game.javaPlay.inventory.window);
        request.String(recipe.id);
        request.U8(0);
        if (game.javaPlay.Transport()->Send(0x1b, request.bytes))
            book.ghost.clear();
    }

    bool java::PlayPackets::DecodePlayState(uint32_t id, java::Reader& in) {
        namespace modern = java::v763;

        switch (id) {
        case 0x05: {
            std::map<std::string, int32_t> changes;
            if (!modern::ReadStatistics(in, changes))
                return false;

            std::lock_guard lock(game.worldExtraMutex);
            for (const auto& [key, value] : changes)
                game.javaPlay.statistics[key] = value;

            return true;
        }

        case 0x10: {
            std::lock_guard lock(game.javaPlay.chatMutex);
            return game.javaPlay.state1201.commands.Read(in);
        }

        case 0x15: {
            const auto name = modern::ItemName(in.Var());
            const auto ticks = int32_t(in.Var());
            if (!in.ok || name.empty())
                return false;

            game.javaPlayer.SetItemCooldown(name, ticks);
            return true;
        }

        case 0x16: {
            const auto mode = in.Var();
            std::set<std::string> names;
            if (mode > 2 || !modern::ReadNames(in, names))
                return false;

            std::lock_guard lock(game.serverUi.tabMutex);
            if (mode == 2) {
                game.serverUi.chatCompletions = std::move(names);
            } else if (mode == 0) {
                game.serverUi.chatCompletions.insert(names.begin(), names.end());
            } else {
                for (const auto& name : names)
                    game.serverUi.chatCompletions.erase(name);
            }

            return true;
        }

        case 0x17: {
            const auto name = in.String();
            std::lock_guard lock(game.worldExtraMutex);
            if (name == "minecraft:brand")
                return game.javaPlay.plugins.Read("MC|Brand", in);

            if (name == "minecraft:register")
                return game.javaPlay.plugins.Read("REGISTER", in);

            if (name == "minecraft:unregister")
                return game.javaPlay.plugins.Read("UNREGISTER", in);

            in.Raw(in.Remaining());
            return in.ok;
        }

        case 0x33: {
            const auto window = in.U8();
            auto recipe = in.String();
            if (!in.ok)
                return false;

            std::lock_guard lock(game.statusMutex);
            if (window == game.javaPlay.inventory.window)
                game.javaPlay.state1201.book.ghost = std::move(recipe);

            return true;
        }

        case 0x36:
            game.javaPlay.state1201.combatDuration = in.Var();
            game.javaPlay.state1201.inCombat = false;
            return in.ok;

        case 0x37:
            game.javaPlay.state1201.combatDuration = 0;
            game.javaPlay.state1201.inCombat = true;
            return true;

        case 0x3d: {
            bool open;
            bool filtering;
            {
                std::lock_guard lock(game.statusMutex);
                if (!game.javaPlay.state1201.book.Update(in))
                    return false;

                open = game.javaPlay.state1201.book.settings[0] != 0;
                filtering = game.javaPlay.state1201.book.settings[1] != 0;
            }

            std::lock_guard lock(game.serverUi.mutex);
            game.serverUi.inventoryUiOptions.layout = open ? 2 : 1;
            game.serverUi.inventoryUiOptions.craftingLayout = game.serverUi.inventoryUiOptions.layout;
            game.serverUi.inventoryUiOptions.filtering = filtering;
            ++game.serverUi.inventoryUiOptions.serial;
            return true;
        }

        case 0x44: {
            auto tab = in.U8() ? in.String() : std::string{};
            if (!in.ok || in.Remaining())
                return false;

            std::lock_guard lock(game.worldExtraMutex);
            game.javaPlay.state1201.advancementTab = std::move(tab);
            game.javaPlay.advancementTree.reset();
            return true;
        }

        case 0x69: {
            std::vector<java::v763::AdvancementNotice> notices;
            {
                std::lock_guard lock(game.worldExtraMutex);
                if (!game.javaPlay.state1201.ReadAdvancements(in, &notices))
                    return false;

                game.javaPlay.advancementTree.reset();
            }

            using java::v763::AdvancementFrame;
            std::lock_guard lock(game.serverUi.mutex);
            for (auto& notice : notices) {
                std::string title = "Advancement Made!";
                if (notice.frame == AdvancementFrame::Challenge)
                    title = "Challenge Complete!";
                else if (notice.frame == AdvancementFrame::Goal)
                    title = "Goal Reached!";

                game.serverUi.toasts.push_back({std::move(title), std::move(notice.title)});
                if (game.serverUi.toasts.size() > 8)
                    game.serverUi.toasts.pop_front();
            }

            return true;
        }

        case 0x6b:
            return modern::ReadNames(in, game.javaPlay.state1201.features);

        case 0x6d: {
            modern::RecipeBook next;
            if (!next.Replace(in)) {
                // A custom serializer has no length prefix. Keep the prior complete recipe set.
                if (!in.ok)
                    return false;

                in.Raw(in.Remaining());
                return true;
            }

            std::vector<perlin::session::ItemStackInfo> outputs;
            outputs.reserve(next.recipes.size());
            for (const auto& recipe : next.recipes)
                outputs.push_back(game.javaInventory.DescribeItem(recipe.result));

            std::lock_guard lock(game.statusMutex);
            game.javaPlay.recipeOutputs = std::move(outputs);
            game.javaPlay.state1201.book.recipes = std::move(next.recipes);
            game.javaPlay.state1201.book.ghost.clear();
            return true;
        }

        case 0x6e: {
            std::scoped_lock lock(game.statusMutex, game.worldExtraMutex);
            return game.javaPlay.state1201.ReadTags(in);
        }

        default:
            return false;
        }
    }
}
