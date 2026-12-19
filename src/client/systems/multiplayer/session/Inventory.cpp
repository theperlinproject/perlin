#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include <algorithm>
#include <mutex>
#include <utility>

namespace perlin {
    using proto::ItemV4;

    namespace {
        bool IsChargedCrossbow(const GameSession::ItemStackInfo& item,
                               const std::map<int, std::string>& registry) {
            if (item.Empty() || item.name != "minecraft:crossbow" || item.chargedItemCount <= 0 ||
                item.chargedItemName.empty() || item.chargedItemName == "minecraft:air")
                return false;
            // Native loaded-state detection checks a resolved non-null item,
            // without restricting it to the vanilla projectile whitelist.
            return std::ranges::any_of(registry, [&](const auto& entry) {
                return entry.first != 0 && entry.second == item.chargedItemName;
            });
        }

    }

    session::InventoryActions& GameSession::Inventory() {
        if (IsJava())
            return javaInventory;
        return inventoryState;
    }

    void GameSession::PumpInventory() {
        // Keep queued clicks until resume. The network pump can still accept an outstanding reply.
        if (!worldState.IsEmbeddedPaused())
            Inventory().Pump();
    }

    bool GameSession::DropInventorySlot(int slot, bool whole) {
        if (slot < 0 || slot > 35)
            return false;
        return Inventory().SendDropRequest(slot, whole ? 0 : 1);
    }

    bool GameSession::TakeChestOpened() {
        std::lock_guard lock(statusMutex);
        return std::exchange(inventoryWindow.chestJustOpened, false);
    }

    bool GameSession::TakeWorkbenchOpened() {
        std::lock_guard lock(statusMutex);
        return std::exchange(inventoryWindow.workbenchJustOpened, false);
    }

    GameSession::CreativeCatalog GameSession::Creative() const {
        std::lock_guard lock(statusMutex);
        return creative;
    }

    uint32_t GameSession::CreativeVersion() const {
        std::lock_guard lock(statusMutex);
        return creative.version;
    }

    bool GameSession::TakeHorseOpened() {
        std::lock_guard lock(statusMutex);
        return std::exchange(inventoryState.horseJustOpened, false);
    }

    std::vector<GameSession::RecipeEntry> GameSession::GetRecipes(int side) const {
        if (javaPlay.modern)
            return javaInventory.Recipes(side);

        const bool filterLocked = inventoryState.RecipeBookUsesUnlocks();
        std::lock_guard lock(statusMutex);
        std::vector<RecipeEntry> out;
        std::vector<bool> unlocked;
        std::map<std::string, size_t> byKey;
        for (size_t ri = 0; ri < inventoryState.recipes.size(); ri++) {
            const auto& r = inventoryState.recipes[ri];
            if (r.shaped ? (r.w > side || r.h > side) : (static_cast<int>(r.in.size()) > side * side))
                continue;
            int counts[36];
            for (int i = 0; i < 36; i++)
                counts[i] = (i < 9 ? inventory.hotbar[i] : inventory.main[i - 9]).count;
            bool craftable = true;
            for (const auto& src : r.in) {
                if (src.empty)
                    continue;
                bool found = false;
                for (int i = 0; i < 36 && !found; i++) {
                    const ItemStackInfo& it = i < 9 ? inventory.hotbar[i] : inventory.main[i - 9];
                    if (counts[i] > 0 && !it.Empty() && src.Matches(it)) {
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

    bool GameSession::IsCraftAddr(int a) {
        return (a >= inventory::kCraft0 && a < inventory::kOutput) ||
               (a >= inventory::kWork0 && a < inventory::kPlayerSlots);
    }

    EquipmentSnapshot<GameSession::ItemStackInfo> GameSession::GetEquipment() const {
        std::lock_guard lock(statusMutex);
        return CopyEquipment<ItemStackInfo>(inventory);
    }

    std::array<GameSession::ItemStackInfo, 4> GameSession::GetArmor() const {
        std::lock_guard lock(statusMutex);
        return CopyArmor<ItemStackInfo>(inventory);
    }

    GameSession::ItemStackInfo GameSession::GetArmorItem(unsigned slot) const {
        std::lock_guard lock(statusMutex);
        return slot < 4 ? inventory.armor[slot] : ItemStackInfo{};
    }

    int64_t GameSession::InventoryHorseEntity() const {
        std::lock_guard lock(statusMutex);
        return inventory.horseEntity;
    }

    void GameSession::SetUseOffhand(bool v) {
        useOffhand = v;
    }

    bool GameSession::UsingOffhand() const {
        return useOffhand.load();
    }

    void GameSession::SetAttackOffhand(bool v) {
        attackOffhand = v;
    }

    bool GameSession::WorkbenchOpen() const {
        std::lock_guard lock(statusMutex);
        return inventoryWindow.workbenchOpen;
    }

    bool GameSession::ChestOpen() const {
        std::lock_guard lock(statusMutex);
        return inventory.chestOpen || inventory.furnaceKind >= 0;
    }

    bool GameSession::HorseOpen() const {
        std::lock_guard lock(statusMutex);
        return inventory.horseOpen;
    }

    bool GameSession::InventoryIsOpen() const {
        std::lock_guard lock(statusMutex);
        return inventoryWindow.open;
    }

    std::vector<std::string> GameSession::ItemNameList() {
        std::lock_guard<std::mutex> lk(statusMutex);
        std::vector<std::string> out;
        out.reserve(inventoryState.itemNames.size());
        for (const auto& [id, name] : inventoryState.itemNames)
            out.push_back(name);
        return out;
    }

    void GameSession::ResetSessionItemsLocked() {
        previewOffhand = false;
        inventoryState.ResetRevisions();
        inventoryState.itemCooldowns.Clear();
        inventoryState.ResetContainerStateLocked();
        inventoryState.ForgetInventoryRequestsLocked(false);
    }

    void GameSession::ResetCreativeCatalogLocked() {
        inventoryState.recipeUnlocks.Clear();
        creative.groups.clear();
        creative.items.clear();
        ++creative.version;
        inventoryState.creativeRaw.clear();
    }

    GameSession::InventoryView GameSession::GetInventory() const {
        std::lock_guard lock(statusMutex);
        return inventory;
    }

    void GameSession::TickItemCooldowns() {
        std::lock_guard lock(statusMutex);
        inventoryState.itemCooldowns.Tick();
        for (auto it = javaPlay.cooldowns1122.begin(); it != javaPlay.cooldowns1122.end();) {
            if (--it->second <= 0)
                it = javaPlay.cooldowns1122.erase(it);
            else
                ++it;
        }
    }

    int32_t GameSession::ItemCooldownTicks(std::string_view itemName) const {
        std::lock_guard lock(statusMutex);
        if (IsJava1122()) {
            for (const auto& [id, ticks] : javaPlay.cooldowns1122)
                if (java::v1122::ItemName(id, 0) == itemName)
                    return ticks;
            return 0;
        }
        const auto it = inventoryState.itemCooldownDefinitions.find(itemName);
        return it == inventoryState.itemCooldownDefinitions.end()
                   ? 0
                   : inventoryState.itemCooldowns.Remaining(it->second.category);
    }

    float GameSession::ItemCooldownProgress(std::string_view itemName) const {
        if (IsJava1122())
            return 0.0f; // seems that java 1.12.2 does not expose progress and instead sends remaining ticks
        std::lock_guard lock(statusMutex);
        const auto it = inventoryState.itemCooldownDefinitions.find(itemName);
        if (it == inventoryState.itemCooldownDefinitions.end())
            return 0.0f;
        return inventoryState.itemCooldowns.Progress(it->second.category);
    }

    bool GameSession::ItemUseOnCooldown(std::string_view itemName) const {
        if (IsJava1122())
            return ItemCooldownTicks(itemName) > 0;
        std::lock_guard lock(statusMutex);
        const auto it = inventoryState.itemCooldownDefinitions.find(itemName);
        return it != inventoryState.itemCooldownDefinitions.end() &&
               it->second.type == itemcooldown::Type::Use &&
               inventoryState.itemCooldowns.Active(it->second.category);
    }

    bool GameSession::ItemAttackOnCooldown(std::string_view itemName) const {
        std::lock_guard lock(statusMutex);
        const auto it = inventoryState.itemCooldownDefinitions.find(itemName);
        return it != inventoryState.itemCooldownDefinitions.end() &&
               it->second.type == itemcooldown::Type::Attack &&
               inventoryState.itemCooldowns.Active(it->second.category);
    }

    bool GameSession::HeldItemUseOnCooldown() const {
        if (IsJava1122()) {
            std::lock_guard lock(statusMutex);
            return javaPlay.cooldowns1122.contains(
                javaPlay.inventory.player[useOffhand ? 45 : 36 + std::clamp(inventory.selected, 0, 8)].id);
        }
        std::lock_guard lock(statusMutex);
        const int selected = std::clamp(inventory.selected, 0, 8);
        if (IsJava()) {
            const auto& item = useOffhand ? inventory.offhand : inventory.hotbar[selected];
            return javaPlay.modern && inventoryState.itemCooldowns.Active(item.name);
        }

        const ItemV4& item = useOffhand ? inventoryState.extraRaw[inventory::kOffhand - inventory::kArmor0]
                                        : inventoryState.inventoryRaw[selected];
        return inventoryState.ItemOnCooldownLocked(item, itemcooldown::Type::Use);
    }

    bool GameSession::HeldItemIsChargedCrossbow() const {
        std::lock_guard lock(statusMutex);
        const auto& item =
            useOffhand ? inventory.offhand : inventory.hotbar[std::clamp(inventory.selected, 0, 8)];
        return IsChargedCrossbow(item, inventoryState.itemNames);
    }

    bool GameSession::CanStartUsingHeldItem(bool inWaterOrRain) const {
        std::lock_guard lock(statusMutex);
        const int selected = std::clamp(inventory.selected, 0, 8);
        const auto& item = useOffhand ? inventory.offhand : inventory.hotbar[selected];
        if (item.Empty())
            return false;
        if (item.name == "minecraft:crossbow")
            return !IsChargedCrossbow(item, inventoryState.itemNames);
        if (item.name != "minecraft:trident" && !item.name.ends_with("_spear"))
            return true;
        const ItemV4& raw = useOffhand ? inventoryState.extraRaw[inventory::kOffhand - inventory::kArmor0]
                                       : inventoryState.inventoryRaw[selected];
        const auto* nbt = bedrock::actions::NbtOf(raw);
        if (!nbt)
            return true;
        const ItemNbtInfo parsed = ParseItemNbt(*nbt);
        if (!parsed.ok)
            return true;
        // TridentItem::use reads the low signed short of the root IntTag.
        // The matched builtin is registered with maximum damage 250.
        const int16_t damage =
            parsed.damageTagType == 3 ? std::bit_cast<int16_t>(static_cast<uint16_t>(parsed.damage)) : 0;
        if (damage >= 250)
            return false;
        // EnchantUtils::getEnchantLevel uses the active "ench" list, not
        // StoredEnchantments, and selects the first matching enchantment.
        for (const auto& [id, level] : parsed.activeEnchants)
            if (id == 30)
                return level == 0 || inWaterOrRain;
        return true;
    }

    int GameSession::HeldItemEnchantLevel(int id) const {
        std::lock_guard lock(statusMutex);
        const int selected = std::clamp(inventory.selected, 0, 8);
        if (IsJava()) {
            for (const auto& [enchant, level] : inventory.hotbar[selected].enchants)
                if (enchant == id)
                    return level;
            return 0;
        }
        const ItemV4& raw = useOffhand ? inventoryState.extraRaw[inventory::kOffhand - inventory::kArmor0]
                                       : inventoryState.inventoryRaw[selected];
        if (raw.networkId == 0 || raw.count == 0)
            return 0;
        const auto* nbt = bedrock::actions::NbtOf(raw);
        if (!nbt)
            return 0;
        const ItemNbtInfo parsed = ParseItemNbt(*nbt);
        if (parsed.ok)
            for (const auto& [enchant, level] : parsed.activeEnchants)
                if (enchant == id)
                    return level;
        return 0;
    }

    int GameSession::WaterWalkSpeedEnchant() const {
        std::lock_guard lock(statusMutex);
        int level = 0;
        const int enchantment = IsJava() ? 8 : 7;
        for (const auto& item : inventory.armor)
            for (const auto& [id, enchantLevel] : item.enchants)
                if (id == enchantment)
                    level = std::max(level, enchantLevel);
        return level;
    }

    int GameSession::SoulSpeedEnchant() const {
        std::lock_guard lock(statusMutex);
        int level = 0;

        for (const auto& [id, enchantLevel] : inventory.armor[3].enchants)
            if (id == 36)
                level = std::max(level, enchantLevel);
        return level;
    }

    int GameSession::SwiftSneakEnchant() const {
        std::lock_guard lock(statusMutex);
        int level = 0;

        for (const auto& [id, enchantLevel] : inventory.armor[2].enchants)
            if (id == 37)
                level = std::max(level, enchantLevel);
        return level;
    }

}
