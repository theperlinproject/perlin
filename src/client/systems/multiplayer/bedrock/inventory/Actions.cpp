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
    namespace bedrock::actions {
        int ArmorSlotOf(const std::string& full) {
            CustomItemDef custom;
            if (ServerBlocks::Instance().Item(full, custom) && custom.armorSlot >= 0)
                return custom.armorSlot;
            if (full.contains(':') && !full.starts_with("minecraft:"))
                return -1;
            const std::string n = full.starts_with("minecraft:") ? full.substr(10) : full;
            if (n.ends_with("_helmet") || n == "carved_pumpkin" || n.ends_with("_head") ||
                n.ends_with("_skull"))
                return 0;
            if (n.ends_with("_chestplate") || n == "elytra")
                return 1;
            if (n.ends_with("_leggings"))
                return 2;
            if (n.ends_with("_boots"))
                return 3;

            return -1;
        }

        bool OffhandAllowed(const std::string& full) {
            if (OffhandExperiment())
                return true;
            const std::string n = full.starts_with("minecraft:") ? full.substr(10) : full;
            static const char* const kAllowed[] = {"shield",         "totem_of_undying", "arrow",
                                                   "spectral_arrow", "tipped_arrow",     "firework_rocket",
                                                   "filled_map",     "empty_map",        "map"};
            for (const char* a : kAllowed)
                if (n == a)
                    return true;
            return false;
        }

        const std::vector<uint8_t>* NbtOf(const ItemV4& item) {
            if (const auto* with = std::get_if<ItemExtraDataWithBlockingTick>(&item.extra))
                return with->nbt ? &with->nbt->nbt.bytes : nullptr;
            if (const auto* without = std::get_if<ItemExtraDataWithoutBlockingTick>(&item.extra))
                return without->nbt ? &without->nbt->nbt.bytes : nullptr;
            return nullptr;
        }

        bool LockedInSlot(const ItemV4& raw) {
            const auto* nbt = NbtOf(raw);
            return nbt && ParseItemNbt(*nbt).lockedInSlot;
        }

        uint8_t LegacyActionId(ItemStackRequestActionsEntryTypeId id) {
            const uint32_t v = static_cast<uint32_t>(id);
            return static_cast<uint8_t>(v >= 7 ? v + 2 : v);
        }

        int CraftGridAddress(bool workbench, int cell) {
            return (workbench ? inventory::kWork0 : inventory::kCraft0) + cell;
        }

    }

    void bedrock::InventoryState::StackAddress(StackRequestSlotInfo& s, int a, const ItemV4& raw) {
        auto& slots = game.inventory;

        using C = ContainerSlotType;
        C type = C::HotbarAndInventory;
        int slot = a;
        if (a >= inventory::kArmor0 && a < inventory::kOffhand) {
            type = C::Armor;
            slot = a - inventory::kArmor0;
        } else if (a == inventory::kOffhand) {
            type = C::Offhand;
            slot = 1;
        } else if (a >= inventory::kCraft0 && a < inventory::kOutput) {
            type = C::CraftingInput;
            slot = 28 + a - inventory::kCraft0;
        } else if (a >= inventory::kWork0 && a < inventory::kPlayerSlots) {
            type = C::CraftingInput;
            slot = 32 + a - inventory::kWork0;
        } else if (a == inventory::kOutput) {
            type = C::CreativeOutput;
            slot = 50;
        } else if (a == inventory::kCursor) {
            type = C::Cursor;
            slot = 0;
        } else if (a >= inventory::kChest0 && a < inventory::kChest0 + 3 && slots.furnaceKind >= 0) {
            const int f = a - inventory::kChest0;
            type = f == 1                   ? C::FurnaceFuel
                   : f == 2                 ? C::FurnaceOutput
                   : slots.furnaceKind == 1 ? C::BlastFurnaceIngredient
                   : slots.furnaceKind == 2 ? C::SmokerIngredient
                                            : C::FurnaceIngredient;
            slot = f == 0 ? 0 : f == 1 ? 1 : 2;
        } else if (a >= inventory::kChest0 && a < inventory::kTotal) {
            type = chestSlotType;
            slot = a - inventory::kChest0;
        } else if (a >= inventory::kHorse0 && a < inventory::kChest0) {
            const int h = a - inventory::kHorse0;
            if (h < 2) {
                type = C::HorseEquip;
                slot = h;
            } else {
                type = C::Container;
                slot = h - 2;
            }
        }
        s.slotType.containerId = type;
        s.slotType.dynamicContainerId.reset();
        s.slot = static_cast<uint8_t>(slot);
        s.stackId = raw.stackId.value_or(0);
    }

    bool bedrock::InventoryState::InventoryMover::Move(int src, int dst, int n) {
        if (src == dst)
            return false;
        auto& sourceInfo = items.InfoLocked(src);
        auto& destinationInfo = items.InfoLocked(dst);
        auto& sourceRaw = items.RawLocked(src);
        auto& destinationRaw = items.RawLocked(dst);
        if (sourceInfo.Empty() || sourceRaw.networkId == 0 || sourceRaw.count != sourceInfo.count ||
            destinationRaw.count != destinationInfo.count ||
            (destinationInfo.Empty() != (destinationRaw.networkId == 0)) || LockedInSlot(sourceRaw) ||
            LockedInSlot(destinationRaw) ||
            (!destinationInfo.Empty() && !SameStack(sourceRaw, destinationRaw)))
            return false;
        n = inventory::TransferCount(
            n, sourceInfo.count, destinationInfo.count,
            inventory::SlotCapacity(dst, inventory::VanillaStackLimit(sourceInfo.name)));
        if (n == 0)
            return false;
        ItemStackRequestActionsEntry a;
        const ItemStackRequestActionsEntryTypeId type = dst == inventory::kCursor
                                                            ? ItemStackRequestActionsEntryTypeId::Take
                                                            : ItemStackRequestActionsEntryTypeId::Place;
        a.typeId = type;
        a.legacyTypeId = LegacyActionId(type);
        a.count = static_cast<uint8_t>(n);
        items.StackAddress(a.source, src, sourceRaw);
        items.StackAddress(a.destination, dst, destinationRaw);
        request.actions.push_back(a);
        if (destinationInfo.Empty()) {
            destinationInfo = sourceInfo;
            destinationRaw = sourceRaw;
            destinationInfo.count = n;
            destinationRaw.count = static_cast<uint16_t>(n);
            if (n != sourceInfo.count) {
                destinationRaw.stackId = request.requestId;
                destinationRaw.hasStackId = true;
            }
        } else {
            destinationInfo.count += n;
            destinationRaw.count = static_cast<uint16_t>(destinationRaw.count + n);
        }
        sourceInfo.count -= n;
        sourceRaw.count = static_cast<uint16_t>(sourceRaw.count - n);
        if (sourceInfo.count <= 0) {
            sourceInfo = GameSession::ItemStackInfo{};
            sourceRaw = ItemV4{};
        }
        return true;
    }

    bool bedrock::InventoryState::InventoryMover::Swap(int a, int b) {
        if (a == b || items.RawLocked(a).count != items.InfoLocked(a).count ||
            items.RawLocked(b).count != items.InfoLocked(b).count || LockedInSlot(items.RawLocked(a)) ||
            LockedInSlot(items.RawLocked(b)) ||
            items.InfoLocked(a).count >
                inventory::SlotCapacity(b, inventory::VanillaStackLimit(items.InfoLocked(a).name)) ||
            items.InfoLocked(b).count >
                inventory::SlotCapacity(a, inventory::VanillaStackLimit(items.InfoLocked(b).name)))
            return false;
        ItemStackRequestActionsEntry act;
        act.typeId = ItemStackRequestActionsEntryTypeId::Swap;
        act.legacyTypeId = LegacyActionId(act.typeId);
        items.StackAddress(act.source, a, items.RawLocked(a));
        items.StackAddress(act.destination, b, items.RawLocked(b));
        request.actions.push_back(act);
        std::swap(items.InfoLocked(a), items.InfoLocked(b));
        std::swap(items.RawLocked(a), items.RawLocked(b));
        return true;
    }

    bool bedrock::InventoryState::InventoryMover::QuickMove(int src,
                                                            const std::vector<std::pair<int, int>>& ranges) {
        auto& sourceInfo = items.InfoLocked(src);
        if (sourceInfo.Empty())
            return false;
        const int max = inventory::VanillaStackLimit(sourceInfo.name);
        bool moved = false;
        for (int pass = 0; pass < 2 && !sourceInfo.Empty(); pass++)
            for (const auto& [from, to] : ranges)
                for (int d = from; d <= to && !sourceInfo.Empty(); d++) {
                    if (d == src)
                        continue;
                    auto& destinationInfo = items.InfoLocked(d);
                    if (pass == 0) {
                        if (destinationInfo.Empty() || !SameStack(items.RawLocked(d), items.RawLocked(src)) ||
                            destinationInfo.count >= max)
                            continue;
                        moved |= Move(src, d, std::min(sourceInfo.count, max - destinationInfo.count));
                    } else if (destinationInfo.Empty()) {
                        moved |= Move(src, d, std::min(sourceInfo.count, max));
                    }
                }
        return moved;
    }

    void bedrock::InventoryState::InventoryMover::CraftPrelude(GameSession::ItemStackInfo outInfo,
                                                               const ItemV4& outRaw, uint32_t recipeId,
                                                               bool workbench, uint8_t crafts) {
        ItemStackRequestActionsEntry craft;
        craft.typeId = ItemStackRequestActionsEntryTypeId::CraftRecipe;
        craft.legacyTypeId = LegacyActionId(craft.typeId);
        craft.recipeNetworkId = recipeId;
        craft.timesCrafted = crafts;
        request.actions.push_back(craft);
        ItemStackRequestActionsEntry res;
        res.typeId = ItemStackRequestActionsEntryTypeId::ResultsDeprecated;
        res.legacyTypeId = LegacyActionId(res.typeId);
        ItemStackRequestInstanceDescriptor d;
        d.type = ItemStackRequestInstanceDescriptorType::Name;
        d.legacyType = 1;
        d.name = outInfo.name;
        d.metadata = static_cast<int32_t>(outRaw.metadata);
        d.count = static_cast<int16_t>(outInfo.count);
        d.blockRuntimeId = outRaw.blockRuntimeId;
        res.resultItems.push_back(d);
        res.timesCrafted = crafts;
        request.actions.push_back(res);
        for (int i = 0; i < (workbench ? 9 : 4); ++i) {
            const int a = CraftGridAddress(workbench, i);
            if (items.InfoLocked(a).Empty())
                continue;
            ItemStackRequestActionsEntry c;
            c.typeId = ItemStackRequestActionsEntryTypeId::Consume;
            c.legacyTypeId = LegacyActionId(c.typeId);
            c.count = crafts;
            items.StackAddress(c.source, a, items.RawLocked(a));
            request.actions.push_back(c);
            auto& inf = items.InfoLocked(a);
            auto& rw = items.RawLocked(a);
            inf.count -= crafts;
            rw.count = static_cast<uint16_t>(rw.count - crafts);
            if (inf.count <= 0) {
                inf = GameSession::ItemStackInfo{};
                rw = ItemV4{};
            }
        }
    }

}
