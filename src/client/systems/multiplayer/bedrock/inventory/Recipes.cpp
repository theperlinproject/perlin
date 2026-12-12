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
    namespace {
        struct Ing {
            bool empty = true;
            std::string name, tag;
            int meta = 0;
        };
        bool IngMatches(const Ing& ing, const GameSession::ItemStackInfo& it) {
            if (ing.empty)
                return it.Empty();
            if (it.Empty())
                return false;
            if (ing.name.empty() && !ing.tag.empty())
                return TagMatches(ing.tag, it.name);
            if (ing.name != it.name)
                return false;
            return ing.meta == 0x7fff || ing.meta < 0 || ing.meta == it.aux || it.aux == 0;
        }
    }

    void GameSession::InvRecomputeOutputLocked() {
        inventoryState.craftedRecipe = -1;
        inventory.output = ItemStackInfo{};
        inventoryState.extraRaw[kInvOutput - 36] = ItemV4{};
        const int side = inventoryState.workbenchOpen ? 3 : 2;
        const int cells = side * side;
        const auto cell = [&](int i) -> const ItemStackInfo& {
            return inventoryState.workbenchOpen ? inventory.work[i] : inventory.craft[i];
        };
        int filled = 0;
        for (int i = 0; i < cells; i++)
            filled += cell(i).Empty() ? 0 : 1;
        if (filled == 0)
            return;
        for (size_t ri = 0; ri < inventoryState.recipes.size(); ri++) {
            const RecipeInfo& r = inventoryState.recipes[ri];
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
                            Ing ing{src.empty, src.name, src.tag, src.meta};
                            good = IngMatches(ing, cell((y0 + y) * side + (x0 + x)));
                        }
                    ok = good;
                }
            } else {
                std::vector<Ing> need;
                for (const auto& i : r.in)
                    if (!i.empty)
                        need.push_back(Ing{i.empty, i.name, i.tag, i.meta});
                if (static_cast<int>(need.size()) != filled)
                    continue;
                std::array<bool, 9> used{};
                std::function<bool(size_t)> place = [&](size_t k) {
                    if (k == need.size())
                        return true;
                    for (int c = 0; c < cells; c++) {
                        if (used[static_cast<size_t>(c)] || cell(c).Empty() || !IngMatches(need[k], cell(c)))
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
                inventoryState.craftedRecipe = static_cast<int>(ri);
                inventory.output = r.outInfo;
                inventoryState.extraRaw[kInvOutput - 36] = r.out;
                return;
            }
        }
    }

    bool GameSession::RecipeBookUsesUnlocks() const {
        const WorldSettings settings = World();
        const int rawMode = playerState.gameType.load();
        const int mode = rawMode == 5 ? settings.worldGameMode : rawMode;
        const auto rule = settings.rules.find("recipesunlock");
        return mode != 1 && mode != 6 && (rule == settings.rules.end() || rule->second != 0);
    }

    bool GameSession::RecipeOutputUnlockedLocked(const RecipeInfo& recipe) const {
        return std::ranges::any_of(inventoryState.recipes, [&](const RecipeInfo& candidate) {
            return candidate.outInfo.name == recipe.outInfo.name &&
                   candidate.outInfo.aux == recipe.outInfo.aux &&
                   candidate.outInfo.blockRuntimeId == recipe.outInfo.blockRuntimeId &&
                   candidate.outInfo.count == recipe.outInfo.count &&
                   inventoryState.recipeUnlocks.Allows(candidate.id, candidate.alwaysUnlocked);
        });
    }

    std::vector<GameSession::RecipeEntry> GameSession::GetRecipes(int side) const {
        if (javaPlay.modern)
            return JavaRecipes(side);

        const bool filterLocked = RecipeBookUsesUnlocks();
        std::lock_guard lock(statusMutex);
        std::vector<RecipeEntry> out;
        std::vector<bool> unlocked;
        std::map<std::string, size_t> byKey;
        for (size_t ri = 0; ri < inventoryState.recipes.size(); ri++) {
            const RecipeInfo& r = inventoryState.recipes[ri];
            if (r.shaped ? (r.w > side || r.h > side) : (static_cast<int>(r.in.size()) > side * side))
                continue;
            int counts[36];
            for (int i = 0; i < 36; i++)
                counts[i] = (i < 9 ? inventory.hotbar[i] : inventory.main[i - 9]).count;
            bool craftable = true;
            for (const auto& src : r.in) {
                if (src.empty)
                    continue;
                const Ing ing{src.empty, src.name, src.tag, src.meta};
                bool found = false;
                for (int i = 0; i < 36 && !found; i++) {
                    const ItemStackInfo& it = i < 9 ? inventory.hotbar[i] : inventory.main[i - 9];
                    if (counts[i] > 0 && !it.Empty() && IngMatches(ing, it)) {
                        counts[i]--;
                        found = true;
                    }
                }
                if (!found) {
                    craftable = false;
                    break;
                }
            }
            const std::string key = r.outInfo.name + ";" + std::to_string(r.outInfo.aux) + ";" +
                                    std::to_string(r.outInfo.blockRuntimeId) + ";" +
                                    std::to_string(r.outInfo.count);
            if (const auto seen = byKey.find(key); seen != byKey.end()) {
                unlocked[seen->second] =
                    unlocked[seen->second] || inventoryState.recipeUnlocks.Allows(r.id, r.alwaysUnlocked);
                RecipeEntry& prev = out[seen->second];
                if (craftable && !prev.craftable) {
                    prev.craftable = true;
                    prev.index = static_cast<int>(ri);
                }
                continue;
            }
            byKey[key] = out.size();
            RecipeEntry e;
            e.index = static_cast<int>(ri);
            e.craftable = craftable;
            e.out = r.outInfo;
            out.push_back(std::move(e));
            unlocked.push_back(inventoryState.recipeUnlocks.Allows(r.id, r.alwaysUnlocked));
        }
        if (filterLocked) {
            std::vector<RecipeEntry> visible;
            for (size_t i = 0; i < out.size(); i++)
                if (unlocked[i])
                    visible.push_back(std::move(out[i]));
            return visible;
        }
        return out;
    }

    void GameSession::BedrockInvFillRecipe(int index) {
        const bool filterLocked = RecipeBookUsesUnlocks();
        bool big;
        RecipeInfo recipe;
        {
            std::lock_guard lock(statusMutex);
            if (index < 0 || index >= static_cast<int>(inventoryState.recipes.size()))
                return;
            recipe = inventoryState.recipes[static_cast<size_t>(index)];
            if (filterLocked && !RecipeOutputUnlockedLocked(recipe))
                return;
            big = inventoryState.workbenchOpen;
        }
        const int side = big ? 3 : 2;
        for (int c = 0; c < side * side; c++) {
            const int addr = big ? kInvWork0 + c : kInvCraft0 + c;
            InvEnqueue([this, addr](ItemStackRequest& r) {
                InventoryMover mover{*this, r};
                if (InvInfoLocked(addr).Empty())
                    return false;
                const bool ok = mover.QuickMove(addr, {{0, 8}, {9, 35}});
                InvRecomputeOutputLocked();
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
            const int addr = big ? kInvWork0 + cy * side + cx : kInvCraft0 + cy * side + cx;
            InvEnqueue([this, src, addr](ItemStackRequest& r) {
                InventoryMover mover{*this, r};
                const Ing ing{src.empty, src.name, src.tag, src.meta};
                for (int i = 0; i < 36; i++) {
                    const ItemStackInfo& it = InvInfoLocked(i);
                    if (it.Empty() || !IngMatches(ing, it))
                        continue;
                    mover.Move(i, addr, 1);
                    InvRecomputeOutputLocked();
                    return true;
                }
                return false;
            });
        }
    }
}

namespace perlin {}
