#include "client/systems/multiplayer/GameSession.hpp"

#include <algorithm>

namespace perlin {
    int GameSession::JavaHornInstrument(std::string_view instrument) const {
        std::lock_guard lock(worldExtraMutex);
        return java::v763::HornInstrument(instrument, javaPlay.state1201.tags);
    }

    void GameSession::SetJavaItemCooldown(std::string_view name, int ticks) {
        std::lock_guard lock(statusMutex);
        const std::string item(name);
        inventoryState.itemCooldownDefinitions[item] = {item, itemcooldown::Type::Use, ticks};
        inventoryState.itemCooldowns.Start(item, std::max(ticks, 0));
    }

    std::shared_ptr<const java::v763::AdvancementTree> GameSession::JavaAdvancementTree() {
        std::lock_guard lock(worldExtraMutex);
        if (!javaPlay.advancementTree)
            javaPlay.advancementTree =
                std::make_shared<java::v763::AdvancementTree>(javaPlay.state1201.BuildAdvancementTree());

        return javaPlay.advancementTree;
    }

    void GameSession::SetJavaAdvancementsOpen(bool open, const std::string& tab) {
        if (!javaPlay.modern || !Initialized() || !JavaTransport())
            return;

        java::Writer packet;
        {
            std::lock_guard lock(worldExtraMutex);
            if (open && !tab.empty()) {
                const auto it = javaPlay.state1201.advancements.find(tab);
                if (it == javaPlay.state1201.advancements.end() || !it->second.parent.empty() ||
                    it->second.title.empty())
                    return;

                javaPlay.state1201.advancementTab = tab;
                javaPlay.advancementTree.reset();
            }
            if (!javaPlay.state1201.WriteAdvancementTab(packet, open))
                return;
        }

        JavaTransport()->Send(0x25, packet.bytes);
    }

    std::vector<GameSession::RecipeEntry> GameSession::JavaRecipes(int side) const {
        std::lock_guard lock(statusMutex);
        std::vector<RecipeEntry> entries;
        const auto& book = javaPlay.state1201.book;

        std::vector<java::Slot> stacks;
        for (int i = 9; i < 45; ++i) {
            if (!java::Empty(javaPlay.inventory.player[i]))
                stacks.push_back(javaPlay.inventory.player[i]);
        }

        const int slots = javaPlay.inventory.kind == java::WindowKind::Workbench ? 9 : 4;
        if (!javaPlay.inventory.window || javaPlay.inventory.kind == java::WindowKind::Workbench) {
            for (int i = 1; i <= slots; ++i) {
                if (const auto* slot = javaPlay.inventory.At(i); slot && !java::Empty(*slot))
                    stacks.push_back(*slot);
            }
        }

        for (size_t i = 0; i < book.recipes.size(); ++i) {
            const auto& recipe = book.recipes[i];
            if (!recipe.Fits(side) || !book.unlocked.contains(recipe.id) || java::Empty(recipe.result))
                continue;

            entries.push_back({static_cast<int>(i), recipe.Craftable(stacks), javaPlay.recipeOutputs[i]});
        }

        return entries;
    }

    std::vector<GameSession::ItemStackInfo> GameSession::JavaRecipePreview(size_t cycle) {
        std::scoped_lock lock(statusMutex, worldExtraMutex);
        const auto& book = javaPlay.state1201.book;
        if (javaPlay.inventory.window && javaPlay.inventory.kind != java::WindowKind::Workbench)
            return {};

        if (book.ghost.empty()) {
            // CraftingMenu only updates the result on the server. Keep a local
            // preview out of the slot changes reported by container clicks.
            const std::span<const java::Slot> slots =
                javaPlay.inventory.window ? std::span<const java::Slot>(javaPlay.inventory.container)
                                          : std::span<const java::Slot>(javaPlay.inventory.player);
            const size_t count = javaPlay.inventory.window ? 9 : 4;
            if (slots.size() <= count || !java::Empty(slots[0]))
                return {};

            const auto grid = slots.subspan(1, count);
            bool expandable = false;
            if (count == 9 && java::v763::SlotName(grid[4]) == "minecraft:filled_map") {
                const auto id = java::v763::DescribeItem(grid[4]).map;
                if (const auto map = serverUi.maps.find(id); map != serverUi.maps.end()) {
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

            return {JavaItemView(result)};
        }

        const auto recipe = std::ranges::find(book.recipes, book.ghost, &java::v763::Recipe::id);
        if (recipe == book.recipes.end())
            return {};

        const unsigned side = javaPlay.inventory.window ? 3 : 2;
        const auto slots = recipe->Preview(side, cycle);
        std::vector<ItemStackInfo> preview;
        preview.reserve(1 + side * side);
        for (unsigned i = 0; i <= side * side; ++i)
            preview.push_back(JavaItemView(slots[i]));

        return preview;
    }

    void GameSession::JavaSetRecipeBookOpen(bool open) {
        std::lock_guard lock(statusMutex);
        if (!javaPlay.modern || !JavaTransport())
            return;

        auto& settings = javaPlay.state1201.book.settings;
        java::Writer packet;
        packet.Var(0); // Crafting book.
        packet.U8(open);
        packet.U8(settings[1]);
        if (JavaTransport()->Send(0x21, packet.bytes))
            settings[0] = open;
    }

    void GameSession::JavaFillRecipe(int index) {
        std::lock_guard lock(statusMutex);
        auto& book = javaPlay.state1201.book;
        if (!JavaTransport() || index < 0 || size_t(index) >= book.recipes.size())
            return;

        if (javaPlay.inventory.window && javaPlay.inventory.kind != java::WindowKind::Workbench)
            return;

        const auto& recipe = book.recipes[index];
        if (!recipe.Fits(javaPlay.inventory.window ? 3 : 2) || !book.unlocked.contains(recipe.id))
            return;

        if (book.highlighted.contains(recipe.id)) {
            java::Writer seen;
            seen.String(recipe.id);
            if (JavaTransport()->Send(0x22, seen.bytes))
                book.highlighted.erase(recipe.id);
        }

        java::Writer request;
        request.U8(javaPlay.inventory.window);
        request.String(recipe.id);
        request.U8(0);
        if (JavaTransport()->Send(0x1b, request.bytes))
            book.ghost.clear();
    }

    bool GameSession::DecodeJavaPlayState(uint32_t id, java::Reader& in) {
        namespace modern = java::v763;

        switch (id) {
        case 0x05: {
            std::map<std::string, int32_t> changes;
            if (!modern::ReadStatistics(in, changes))
                return false;

            std::lock_guard lock(worldExtraMutex);
            for (const auto& [key, value] : changes)
                javaPlay.statistics[key] = value;

            return true;
        }

        case 0x10: {
            std::lock_guard lock(javaPlay.chatMutex);
            return javaPlay.state1201.commands.Read(in);
        }

        case 0x15: {
            const auto name = modern::ItemName(in.Var());
            const auto ticks = int32_t(in.Var());
            if (!in.ok || name.empty())
                return false;

            SetJavaItemCooldown(name, ticks);
            return true;
        }

        case 0x16: {
            const auto mode = in.Var();
            std::set<std::string> names;
            if (mode > 2 || !modern::ReadNames(in, names))
                return false;

            std::lock_guard lock(serverUi.tabMutex);
            if (mode == 2) {
                javaPlay.state1201.completions = std::move(names);
            } else if (mode == 0) {
                javaPlay.state1201.completions.insert(names.begin(), names.end());
            } else {
                for (const auto& name : names)
                    javaPlay.state1201.completions.erase(name);
            }

            return true;
        }

        case 0x17: {
            const auto name = in.String();
            std::lock_guard lock(worldExtraMutex);
            if (name == "minecraft:brand")
                return javaPlay.plugins.Read("MC|Brand", in);

            if (name == "minecraft:register")
                return javaPlay.plugins.Read("REGISTER", in);

            if (name == "minecraft:unregister")
                return javaPlay.plugins.Read("UNREGISTER", in);

            in.Raw(in.Remaining());
            return in.ok;
        }

        case 0x33: {
            const auto window = in.U8();
            auto recipe = in.String();
            if (!in.ok)
                return false;

            std::lock_guard lock(statusMutex);
            if (window == javaPlay.inventory.window)
                javaPlay.state1201.book.ghost = std::move(recipe);

            return true;
        }

        case 0x36:
            javaPlay.state1201.combatDuration = in.Var();
            javaPlay.state1201.inCombat = false;
            return in.ok;

        case 0x37:
            javaPlay.state1201.combatDuration = 0;
            javaPlay.state1201.inCombat = true;
            return true;

        case 0x3d: {
            bool open;
            bool filtering;
            {
                std::lock_guard lock(statusMutex);
                if (!javaPlay.state1201.book.Update(in))
                    return false;

                open = javaPlay.state1201.book.settings[0] != 0;
                filtering = javaPlay.state1201.book.settings[1] != 0;
            }

            std::lock_guard lock(serverUi.mutex);
            serverUi.inventoryUiOptions.layout = open ? 2 : 1;
            serverUi.inventoryUiOptions.craftingLayout = serverUi.inventoryUiOptions.layout;
            serverUi.inventoryUiOptions.filtering = filtering;
            ++serverUi.inventoryUiOptions.serial;
            return true;
        }

        case 0x44: {
            auto tab = in.U8() ? in.String() : std::string{};
            if (!in.ok || in.Remaining())
                return false;

            std::lock_guard lock(worldExtraMutex);
            javaPlay.state1201.advancementTab = std::move(tab);
            javaPlay.advancementTree.reset();
            return true;
        }

        case 0x69: {
            std::vector<java::v763::AdvancementNotice> notices;
            {
                std::lock_guard lock(worldExtraMutex);
                if (!javaPlay.state1201.ReadAdvancements(in, &notices))
                    return false;

                javaPlay.advancementTree.reset();
            }

            using java::v763::AdvancementFrame;
            std::lock_guard lock(serverUi.mutex);
            for (auto& notice : notices) {
                std::string title = "Advancement Made!";
                if (notice.frame == AdvancementFrame::Challenge)
                    title = "Challenge Complete!";
                else if (notice.frame == AdvancementFrame::Goal)
                    title = "Goal Reached!";

                serverUi.toasts.push_back({std::move(title), std::move(notice.title)});
                if (serverUi.toasts.size() > 8)
                    serverUi.toasts.pop_front();
            }

            return true;
        }

        case 0x6b:
            return modern::ReadNames(in, javaPlay.state1201.features);

        case 0x6d: {
            modern::RecipeBook next;
            if (!next.Replace(in)) {
                // A custom serializer has no length prefix. Keep the prior complete recipe set.
                if (!in.ok)
                    return false;

                in.Raw(in.Remaining());
                return true;
            }

            std::vector<ItemStackInfo> outputs;
            outputs.reserve(next.recipes.size());
            for (const auto& recipe : next.recipes)
                outputs.push_back(JavaItemView(recipe.result));

            std::lock_guard lock(statusMutex);
            javaPlay.recipeOutputs = std::move(outputs);
            javaPlay.state1201.book.recipes = std::move(next.recipes);
            javaPlay.state1201.book.ghost.clear();
            return true;
        }

        case 0x6e: {
            std::scoped_lock lock(statusMutex, worldExtraMutex);
            return javaPlay.state1201.ReadTags(in);
        }

        default:
            return false;
        }
    }
}
