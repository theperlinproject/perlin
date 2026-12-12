#include "client/systems/multiplayer/GameSession.hpp"

#include <algorithm>

namespace perlin {
    std::vector<std::string> GameSession::PlayerNames() const {
        std::lock_guard lock(tabMutex);
        std::vector<std::string> names;
        names.reserve(tabPlayers.size() + javaPlay.completions.size());

        for (const auto& player : tabPlayers)
            names.push_back(player.name);

        names.insert(names.end(), javaPlay.completions.begin(), javaPlay.completions.end());
        return names;
    }

    std::shared_ptr<const java::v763::AdvancementTree> GameSession::JavaAdvancementTree() {
        std::lock_guard lock(worldExtraMutex);
        if (!javaAdvancementTree)
            javaAdvancementTree =
                std::make_shared<java::v763::AdvancementTree>(javaPlay.BuildAdvancementTree());

        return javaAdvancementTree;
    }

    void GameSession::SetJavaAdvancementsOpen(bool open, const std::string& tab) {
        if (!javaModern || !Initialized() || !JavaTransport())
            return;

        java::Writer packet;
        {
            std::lock_guard lock(worldExtraMutex);
            if (open && !tab.empty()) {
                const auto it = javaPlay.advancements.find(tab);
                if (it == javaPlay.advancements.end() || !it->second.parent.empty() ||
                    it->second.title.empty())
                    return;

                javaPlay.advancementTab = tab;
                javaAdvancementTree.reset();
            }
            if (!javaPlay.WriteAdvancementTab(packet, open))
                return;
        }

        JavaTransport()->Send(0x25, packet.bytes);
    }

    std::vector<GameSession::RecipeEntry> GameSession::JavaRecipes(int side) const {
        std::lock_guard lock(statusMutex);
        std::vector<RecipeEntry> entries;
        const auto& book = javaPlay.book;

        std::vector<java::Slot> stacks;
        for (int i = 9; i < 45; ++i) {
            if (!java::Empty(javaInventory.player[i]))
                stacks.push_back(javaInventory.player[i]);
        }

        const int slots = javaInventory.kind == java::WindowKind::Workbench ? 9 : 4;
        if (!javaInventory.window || javaInventory.kind == java::WindowKind::Workbench) {
            for (int i = 1; i <= slots; ++i) {
                if (const auto* slot = javaInventory.At(i); slot && !java::Empty(*slot))
                    stacks.push_back(*slot);
            }
        }

        for (size_t i = 0; i < book.recipes.size(); ++i) {
            const auto& recipe = book.recipes[i];
            if (!recipe.Fits(side) || !book.unlocked.contains(recipe.id) || java::Empty(recipe.result))
                continue;

            entries.push_back({static_cast<int>(i), recipe.Craftable(stacks), javaRecipeOutputs[i]});
        }

        return entries;
    }

    std::vector<GameSession::ItemStackInfo> GameSession::JavaRecipePreview(size_t cycle) {
        std::scoped_lock lock(statusMutex, worldExtraMutex);
        const auto& book = javaPlay.book;
        if (javaInventory.window && javaInventory.kind != java::WindowKind::Workbench)
            return {};

        if (book.ghost.empty()) {
            // CraftingMenu only updates the result on the server. Keep a local
            // preview out of the slot changes reported by container clicks.
            const std::span<const java::Slot> slots =
                javaInventory.window ? std::span<const java::Slot>(javaInventory.container)
                                     : std::span<const java::Slot>(javaInventory.player);
            const size_t count = javaInventory.window ? 9 : 4;
            if (slots.size() <= count || !java::Empty(slots[0]))
                return {};

            const auto grid = slots.subspan(1, count);
            bool expandable = false;
            if (count == 9 && java::v763::SlotName(grid[4]) == "minecraft:filled_map") {
                const auto id = java::v763::DescribeItem(grid[4]).map;
                if (const auto map = maps.find(id); map != maps.end()) {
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

        const unsigned side = javaInventory.window ? 3 : 2;
        const auto slots = recipe->Preview(side, cycle);
        std::vector<ItemStackInfo> preview;
        preview.reserve(1 + side * side);
        for (unsigned i = 0; i <= side * side; ++i)
            preview.push_back(JavaItemView(slots[i]));

        return preview;
    }

    void GameSession::JavaSetRecipeBookOpen(bool open) {
        std::lock_guard lock(statusMutex);
        if (!javaModern || !JavaTransport())
            return;

        auto& settings = javaPlay.book.settings;
        java::Writer packet;
        packet.Var(0); // Crafting book.
        packet.U8(open);
        packet.U8(settings[1]);
        if (JavaTransport()->Send(0x21, packet.bytes))
            settings[0] = open;
    }

    void GameSession::JavaFillRecipe(int index) {
        std::lock_guard lock(statusMutex);
        auto& book = javaPlay.book;
        if (!JavaTransport() || index < 0 || size_t(index) >= book.recipes.size())
            return;

        if (javaInventory.window && javaInventory.kind != java::WindowKind::Workbench)
            return;

        const auto& recipe = book.recipes[index];
        if (!recipe.Fits(javaInventory.window ? 3 : 2) || !book.unlocked.contains(recipe.id))
            return;

        if (book.highlighted.contains(recipe.id)) {
            java::Writer seen;
            seen.String(recipe.id);
            if (JavaTransport()->Send(0x22, seen.bytes))
                book.highlighted.erase(recipe.id);
        }

        java::Writer request;
        request.U8(javaInventory.window);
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
                javaStatistics[key] = value;

            return true;
        }

        case 0x10: {
            std::lock_guard lock(javaChatMutex);
            return javaPlay.commands.Read(in);
        }

        case 0x15: {
            const auto name = modern::ItemName(in.Var());
            const auto ticks = int32_t(in.Var());
            if (!in.ok || name.empty())
                return false;

            std::lock_guard lock(statusMutex);
            const std::string item(name);
            itemCooldownDefinitions[item] = {item, itemcooldown::Type::Use, ticks};
            itemCooldowns.Start(item, std::max(ticks, 0));
            return true;
        }

        case 0x16: {
            const auto mode = in.Var();
            std::set<std::string> names;
            if (mode > 2 || !modern::ReadNames(in, names))
                return false;

            std::lock_guard lock(tabMutex);
            if (mode == 2) {
                javaPlay.completions = std::move(names);
            } else if (mode == 0) {
                javaPlay.completions.insert(names.begin(), names.end());
            } else {
                for (const auto& name : names)
                    javaPlay.completions.erase(name);
            }

            return true;
        }

        case 0x17: {
            const auto name = in.String();
            std::lock_guard lock(worldExtraMutex);
            if (name == "minecraft:brand")
                return javaPlugins.Read("MC|Brand", in);

            if (name == "minecraft:register")
                return javaPlugins.Read("REGISTER", in);

            if (name == "minecraft:unregister")
                return javaPlugins.Read("UNREGISTER", in);

            in.Raw(in.Remaining());
            return in.ok;
        }

        case 0x33: {
            const auto window = in.U8();
            auto recipe = in.String();
            if (!in.ok)
                return false;

            std::lock_guard lock(statusMutex);
            if (window == javaInventory.window)
                javaPlay.book.ghost = std::move(recipe);

            return true;
        }

        case 0x36:
            javaPlay.combatDuration = in.Var();
            javaPlay.inCombat = false;
            return in.ok;

        case 0x37:
            javaPlay.combatDuration = 0;
            javaPlay.inCombat = true;
            return true;

        case 0x3d: {
            bool open;
            bool filtering;
            {
                std::lock_guard lock(statusMutex);
                if (!javaPlay.book.Update(in))
                    return false;

                open = javaPlay.book.settings[0] != 0;
                filtering = javaPlay.book.settings[1] != 0;
            }

            std::lock_guard lock(serverUiMutex);
            inventoryUiOptions.layout = open ? 2 : 1;
            inventoryUiOptions.craftingLayout = inventoryUiOptions.layout;
            inventoryUiOptions.filtering = filtering;
            ++inventoryUiOptions.serial;
            return true;
        }

        case 0x44: {
            auto tab = in.U8() ? in.String() : std::string{};
            if (!in.ok || in.Remaining())
                return false;

            std::lock_guard lock(worldExtraMutex);
            javaPlay.advancementTab = std::move(tab);
            javaAdvancementTree.reset();
            return true;
        }

        case 0x69: {
            std::vector<java::v763::AdvancementNotice> notices;
            {
                std::lock_guard lock(worldExtraMutex);
                if (!javaPlay.ReadAdvancements(in, &notices))
                    return false;

                javaAdvancementTree.reset();
            }

            using java::v763::AdvancementFrame;
            std::lock_guard lock(serverUiMutex);
            for (auto& notice : notices) {
                std::string title = "Advancement Made!";
                if (notice.frame == AdvancementFrame::Challenge)
                    title = "Challenge Complete!";
                else if (notice.frame == AdvancementFrame::Goal)
                    title = "Goal Reached!";

                toasts.push_back({std::move(title), std::move(notice.title)});
                if (toasts.size() > 8)
                    toasts.pop_front();
            }

            return true;
        }

        case 0x6b:
            return modern::ReadNames(in, javaPlay.features);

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
            javaRecipeOutputs = std::move(outputs);
            javaPlay.book.recipes = std::move(next.recipes);
            javaPlay.book.ghost.clear();
            return true;
        }

        case 0x6e: {
            std::scoped_lock lock(statusMutex, worldExtraMutex);
            return javaPlay.ReadTags(in);
        }

        default:
            return false;
        }
    }
}
