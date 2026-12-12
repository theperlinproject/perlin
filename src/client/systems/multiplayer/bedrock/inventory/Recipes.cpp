#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "world/movement/PerlinStatusEffect.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include <algorithm>
#include <iterator>
#include <array>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"

namespace perlin {
    using namespace proto;
    using namespace bedrock::actions;
    using inventory::SameRaw;
    using inventory::SameStack;
    namespace {
        bool TagMatches(const std::string& tag, const std::string& full) {
            const std::string t = tag.starts_with("minecraft:") ? tag.substr(10) : tag;
            const std::string n = full.starts_with("minecraft:") ? full.substr(10) : full;
            if (t == "planks")
                return n.ends_with("_planks");
            if (t == "logs" || t == "logs_that_burn" || t.contains("_logs"))
                return n.contains("_log") || n.ends_with("_stem") || n.ends_with("_wood") ||
                       n.ends_with("_hyphae");
            if (t == "coals")
                return n == "coal" || n == "charcoal";
            if (t == "stone_crafting_materials" || t == "stone_tool_materials")
                return n == "cobblestone" || n == "blackstone" || n == "cobbled_deepslate";
            if (t == "soul_fire_base_blocks")
                return n == "soul_sand" || n == "soul_soil";
            if (t == "wool")
                return n.ends_with("_wool");
            if (t == "wooden_slabs")
                return n.ends_with("_slab") && n.contains("planks") == false && !n.contains("stone") &&
                       !n.contains("brick");
            std::string base = t;
            if (!base.empty() && base.back() == 's')
                base.pop_back();
            return !base.empty() && n.contains(base.c_str());
        }

    }

    bool bedrock::InventoryState::RecipeIngredientInfo::Matches(const session::ItemStackInfo& item) const {
        if (empty)
            return item.Empty();
        if (item.Empty())
            return false;
        if (name.empty() && !tag.empty())
            return TagMatches(tag, item.name);
        if (name != item.name)
            return false;
        return meta == 0x7fff || meta < 0 || meta == item.aux || item.aux == 0;
    }

    void bedrock::InventoryState::RecomputeOutputLocked() {
        craftedRecipe = -1;
        game.inventory.output = session::ItemStackInfo{};
        extraRaw[inventory::kOutput - 36] = ItemV4{};
        const int side = game.inventoryWindow.workbenchOpen ? 3 : 2;
        const int cells = side * side;
        const auto cell = [&](int i) -> const session::ItemStackInfo& {
            return game.inventoryWindow.workbenchOpen ? game.inventory.work[i] : game.inventory.craft[i];
        };
        int filled = 0;
        for (int i = 0; i < cells; i++)
            filled += cell(i).Empty() ? 0 : 1;
        if (filled == 0)
            return;
        for (size_t ri = 0; ri < recipes.size(); ri++) {
            const RecipeInfo& r = recipes[ri];
            bool ok = false;
            if (r.shaped) {
                if (r.w > side || r.h > side)
                    continue;
                int x0 = side, y0 = side, x1 = -1, y1 = -1;
                for (int i = 0; i < cells; i++)
                    if (!cell(i).Empty()) {
                        x0 = std::min(x0, i % side);
                        x1 = std::max(x1, i % side);
                        y0 = std::min(y0, i / side);
                        y1 = std::max(y1, i / side);
                    }
                if (x1 - x0 + 1 != r.w || y1 - y0 + 1 != r.h)
                    continue;
                for (int mirror = 0; mirror < 2 && !ok; mirror++) {
                    bool good = true;
                    for (int y = 0; y < r.h && good; y++)
                        for (int x = 0; x < r.w && good; x++) {
                            const size_t idx = static_cast<size_t>(y * r.w + (mirror ? r.w - 1 - x : x));
                            if (idx >= r.in.size()) {
                                good = false;
                                break;
                            }
                            const auto& src = r.in[idx];
                            good = src.Matches(cell((y0 + y) * side + (x0 + x)));
                        }
                    ok = good;
                }
            } else {
                std::vector<const RecipeIngredientInfo*> need;
                for (const auto& i : r.in)
                    if (!i.empty)
                        need.push_back(&i);
                if (static_cast<int>(need.size()) != filled)
                    continue;
                std::array<bool, 9> used{};
                std::function<bool(size_t)> place = [&](size_t k) {
                    if (k == need.size())
                        return true;
                    for (int c = 0; c < cells; c++) {
                        if (used[static_cast<size_t>(c)] || cell(c).Empty() || !need[k]->Matches(cell(c)))
                            continue;
                        used[static_cast<size_t>(c)] = true;
                        if (place(k + 1))
                            return true;
                        used[static_cast<size_t>(c)] = false;
                    }
                    return false;
                };
                ok = place(0);
            }
            if (ok) {
                craftedRecipe = static_cast<int>(ri);
                game.inventory.output = r.outInfo;
                extraRaw[inventory::kOutput - 36] = r.out;
                return;
            }
        }
    }

    bool bedrock::InventoryState::RecipeBookUsesUnlocks() const {
        const session::WorldSettings settings = game.worldState.Settings();
        const int rawMode = game.playerState.gameType.load();
        const int mode = rawMode == 5 ? settings.worldGameMode : rawMode;
        const auto rule = settings.rules.find("recipesunlock");
        return mode != 1 && mode != 6 && (rule == settings.rules.end() || rule->second != 0);
    }

    bool bedrock::InventoryState::RecipeOutputUnlockedLocked(const RecipeInfo& recipe) const {
        return std::ranges::any_of(recipes, [&](const RecipeInfo& candidate) {
            return candidate.outInfo.name == recipe.outInfo.name &&
                   candidate.outInfo.aux == recipe.outInfo.aux &&
                   candidate.outInfo.blockRuntimeId == recipe.outInfo.blockRuntimeId &&
                   candidate.outInfo.count == recipe.outInfo.count &&
                   recipeUnlocks.Allows(candidate.id, candidate.alwaysUnlocked);
        });
    }

    void bedrock::InventoryState::FillRecipe(int index) {
        const bool filterLocked = RecipeBookUsesUnlocks();
        bool big;
        RecipeInfo recipe;
        {
            std::lock_guard lock(game.statusMutex);
            if (index < 0 || index >= static_cast<int>(recipes.size()))
                return;
            recipe = recipes[static_cast<size_t>(index)];
            if (filterLocked && !RecipeOutputUnlockedLocked(recipe))
                return;
            big = game.inventoryWindow.workbenchOpen;
        }
        const int side = big ? 3 : 2;
        for (int c = 0; c < side * side; c++) {
            const int addr = big ? inventory::kWork0 + c : inventory::kCraft0 + c;
            Enqueue([this, addr](ItemStackRequest& r) {
                InventoryMover mover{*this, r};
                if (InfoLocked(addr).Empty())
                    return false;
                const bool ok = mover.QuickMove(addr, {{0, 8}, {9, 35}});
                RecomputeOutputLocked();
                return ok;
            });
        }
        const int w = recipe.shaped ? recipe.w : side;
        std::vector<int> usedSources;
        for (size_t k = 0; k < recipe.in.size(); k++) {
            const auto& src = recipe.in[k];
            if (src.empty)
                continue;
            const int cx = recipe.shaped ? static_cast<int>(k) % w : static_cast<int>(k) % side;
            const int cy = recipe.shaped ? static_cast<int>(k) / w : static_cast<int>(k) / side;
            const int addr = big ? inventory::kWork0 + cy * side + cx : inventory::kCraft0 + cy * side + cx;
            Enqueue([this, src, addr](ItemStackRequest& r) {
                InventoryMover mover{*this, r};
                for (int i = 0; i < 36; i++) {
                    const session::ItemStackInfo& it = InfoLocked(i);
                    if (it.Empty() || !src.Matches(it))
                        continue;
                    mover.Move(i, addr, 1);
                    RecomputeOutputLocked();
                    return true;
                }
                return false;
            });
        }
    }
}
