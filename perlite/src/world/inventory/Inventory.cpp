#include "world/actor/projectile/FireworkRules.hpp"
#include "world/container/ContainerKind.hpp"
#include "world/inventory/Inventory.hpp"

#include "world/inventory/ItemNbt.hpp"
#include "world/item/Items.hpp"

#include "world/level/block/BlockCatalog.hpp"

#include <algorithm>
#include <iterator>
#include <string>

namespace perlin::server {
    using Container = proto::ContainerSlotType;

    namespace {
        const items::ItemDefinition& Definition(int16_t networkId) {
            const CatalogItem* item = BlockCatalog::Instance().ItemById(networkId);
            return item ? items::find(item->name) : items::kPlainItem;
        }
    }

    int MaxStack(int16_t networkId) {
        const CatalogItem* item = BlockCatalog::Instance().ItemById(networkId);
        return item && item->maxStack > 0 ? item->maxStack : Definition(networkId).maxStack;
    }

    ItemStack* PlayerInventory::Resolve(Container type, int slot) {
        switch (type) {
        case Container::HotbarAndInventory:
            return slot >= 0 && slot < kMainSlots ? &main[static_cast<size_t>(slot)] : nullptr;
        case Container::Hotbar:
            return slot >= 0 && slot < kHotbar ? &main[static_cast<size_t>(slot)] : nullptr;
        case Container::Inventory:
            // Clients count these slots from the start of the hotbar.
            return slot >= kHotbar && slot < kMainSlots ? &main[static_cast<size_t>(slot)] : nullptr;
        case Container::Armor:
            return slot >= 0 && slot < 4 ? &armor[static_cast<size_t>(slot)] : nullptr;
        case Container::Offhand:
            return &offhand;
        case Container::Cursor:
            return &cursor;
        case Container::CreativeOutput:
            return &output;
        case Container::CraftingOutput:
            // Enchanting uses the common UI result in the stack-request protocol.
            return containerKind == -1 || containerKind == 5 || containerKind == 12 ? &output : nullptr;
        case Container::SmithingTableResult:
            return containerKind == 7 ? &output : nullptr;
        case Container::StonecutterResult:
            return containerKind == 6 ? &output : nullptr;
        case Container::AnvilResult:
            return containerKind == 11 ? &output : nullptr;
        case Container::GrindstoneResult:
            return containerKind == 8 ? &output : nullptr;
        case Container::LoomResult:
            return containerKind == 9 ? &output : nullptr;
        case Container::CartographyResult:
            return containerKind == 10 ? &output : nullptr;
        case Container::CraftingInput:
            return (containerKind == -1 && slot >= 28 && slot <= 31) ||
                           (containerKind == 5 && slot >= 32 && slot <= 40)
                       ? &craft[static_cast<size_t>(slot)]
                       : nullptr;
        case Container::StonecutterInput:
            return containerKind == 6 && slot >= 0 && slot < static_cast<int>(craft.size())
                       ? &craft[static_cast<size_t>(slot)]
                       : nullptr;
        case Container::SmithingTableInput:
            return containerKind == 7 && slot == 51 ? &craft[51] : nullptr;
        case Container::SmithingTableMaterial:
            return containerKind == 7 && slot == 52 ? &craft[52] : nullptr;
        case Container::SmithingTableTemplate:
            return containerKind == 7 && slot == 53 ? &craft[53] : nullptr;
        case Container::AnvilInput:
            return containerKind == 11 && slot == 1 ? &craft[1] : nullptr;
        case Container::AnvilMaterial:
            return containerKind == 11 && slot == 2 ? &craft[2] : nullptr;
        case Container::GrindstoneInput:
            return containerKind == 8 && slot == 16 ? &craft[16] : nullptr;
        case Container::GrindstoneAdditional:
            return containerKind == 8 && slot == 17 ? &craft[17] : nullptr;
        case Container::LoomInput:
            return containerKind == 9 && slot == 9 ? &craft[9] : nullptr;
        case Container::LoomDye:
            return containerKind == 9 && slot == 10 ? &craft[10] : nullptr;
        case Container::LoomMaterial:
            return containerKind == 9 && slot == 11 ? &craft[11] : nullptr;
        case Container::CartographyInput:
        case Container::CartographyAdditional:
            return containerKind == 10 && slot >= 0 && slot < static_cast<int>(craft.size())
                       ? &craft[static_cast<size_t>(slot)]
                       : nullptr;
        case Container::EnchantingInput:
            return containerKind == 12 && slot == 14 ? &craft[14] : nullptr;
        case Container::EnchantingLapis:
            return containerKind == 12 && slot == 15 ? &craft[15] : nullptr;
        case Container::BeaconPayment:
            return containerKind == container::Beacon && slot == 27 ? &craft[27] : nullptr;
        case Container::Crafter:
            return containerKind == container::Crafter && slot >= 0 && slot < 9 && container.size() == 9 &&
                           !(crafterDisabled & (1u << slot))
                       ? &container[static_cast<size_t>(slot)]
                       : nullptr;
        case Container::Container:
        case Container::Barrel:
        case Container::Shulker:
            if (containerKind == container::Crafter)
                return nullptr;
            return container::GeneralStorage(containerKind) && slot >= 0 &&
                           slot < static_cast<int>(container.size())
                       ? &container[static_cast<size_t>(slot)]
                       : nullptr;
        case Container::BrewingInput:
            return containerKind == 13 && container.size() == 5 ? &container[0] : nullptr;
        case Container::BrewingResult:
            return containerKind == 13 && container.size() == 5 && slot >= 1 && slot <= 3
                       ? &container[static_cast<size_t>(slot)]
                       : nullptr;
        case Container::BrewingFuel:
            return containerKind == 13 && container.size() == 5 ? &container[4] : nullptr;
        case Container::FurnaceIngredient:
        case Container::BlastFurnaceIngredient:
        case Container::SmokerIngredient:
            return containerKind >= 2 && containerKind <= 4 && container.size() == 3 ? &container[0]
                                                                                     : nullptr;
        case Container::FurnaceFuel:
            return containerKind >= 2 && container.size() == 3 ? &container[1] : nullptr;
        case Container::FurnaceOutput:
            return containerKind >= 2 && container.size() == 3 ? &container[2] : nullptr;
        default:
            return nullptr;
        }
    }

    ItemStack PlayerInventory::MakeStack(int16_t networkId, int count) {
        ItemStack s;
        s.networkId = networkId;
        s.count = static_cast<uint16_t>(count);
        s.stackId = NewStackId();
        return s;
    }

    ItemStack PlayerInventory::MakeCreativeStack(uint32_t entryId) {
        const auto entry = BlockCatalog::Instance().CreativeEntry(entryId);
        if (!entry)
            return {};
        ItemStack stack = MakeStack(entry->networkId, MaxStack(entry->networkId));
        stack.meta = entry->meta;
        if (const auto* item = BlockCatalog::Instance().ItemById(stack.networkId))
            stack.extraNbt = fireworks::CreativeTag(item->name);
        return stack;
    }

    int PlayerInventory::Give(int16_t networkId, int count) {
        if (networkId == 0 || count <= 0)
            return std::max(0, count);
        ItemStack stack;
        stack.networkId = networkId;
        int remaining = count;
        while (remaining > 0) {
            stack.count = static_cast<uint16_t>(std::min(remaining, 65535));
            const int left = Give(stack);
            remaining -= stack.count - left;
            if (left != 0)
                break;
        }
        return remaining;
    }

    int PlayerInventory::Give(const ItemStack& stack) {
        if (stack.Empty())
            return 0;
        int left = stack.count;
        const int limit = MaxStack(stack.networkId);
        for (ItemStack& s : main) {
            if (left <= 0)
                break;
            if (!s.Empty() && s.Same(stack) && s.count < limit) {
                const int add = std::min<int>(left, limit - s.count);
                s.count = static_cast<uint16_t>(s.count + add);
                if (s.stackId <= 0)
                    s.stackId = NewStackId();
                left -= add;
            }
        }
        for (ItemStack& s : main) {
            if (left <= 0)
                break;
            if (s.Empty()) {
                s = stack;
                const int add = std::min(left, limit);
                s.count = static_cast<uint16_t>(add);
                s.stackId = NewStackId();
                left -= add;
            }
        }
        return left;
    }

    bool PlayerInventory::TakeHeld(int count) {
        ItemStack& s = HeldRef();
        if (count <= 0 || s.Empty() || s.count < count)
            return false;
        s.count = static_cast<uint16_t>(s.count - count);
        if (s.count == 0)
            s = ItemStack{};
        // A count-only mutation does not replace the surviving stack. Keep its ID
        // so another in-flight action for the same stack is not rejected as stale.
        else if (s.stackId <= 0)
            s.stackId = NewStackId();
        return true;
    }

    bool PlayerInventory::ConsumeHeldTotem() {
        const auto* def = BlockCatalog::Instance().ItemByName("minecraft:totem_of_undying");
        if (!def)
            return false;
        for (ItemStack* hand : {&main[static_cast<size_t>(selected)], &offhand}) {
            if (hand->Empty() || hand->networkId != def->networkId)
                continue;
            if (--hand->count == 0)
                *hand = {};
            return true;
        }
        return false;
    }

    bool PlayerInventory::MatchesHeld(const proto::ItemV4& quoted) const {
        const ItemStack& held = Held();
        // Legacy/synthetic item-use packets may omit the snapshot entirely.
        if (quoted.networkId == 0 && quoted.count == 0 && !quoted.stackId)
            return true;
        return !held.Empty() && quoted.networkId == held.networkId && quoted.metadata == held.meta &&
               (!quoted.stackId || *quoted.stackId <= 0 || *quoted.stackId == held.stackId);
    }

    int ArmorSlotFor(int16_t networkId) {
        const CatalogItem* item = BlockCatalog::Instance().ItemById(networkId);
        return item ? static_cast<int>(items::byName(item->name).armorSlot) : -1;
    }

    proto::ItemV4 ToWire(const ItemStack& stack) {
        proto::ItemV4 out;
        if (stack.Empty())
            return out;
        out.networkId = stack.networkId;
        out.count = stack.count;
        out.hasStackId = true;
        out.stackId = stack.stackId;
        if (const CatalogItem* item = BlockCatalog::Instance().ItemById(stack.networkId); item && item->block)
            out.blockRuntimeId =
                static_cast<uint32_t>(BlockCatalog::Instance().BlockHashForItem(*item, stack.meta));
        out.metadata = stack.meta;
        nbt::Value tag = ItemTag(stack);
        if (!tag.compound.empty()) {
            std::vector<uint8_t> nbt;
            nbt::Write(tag, nbt::Encoding::LittleEndian, nbt);
            const auto fill = [&](auto& extra) {
                extra.hasNbt = decltype(extra.hasNbt)::True;
                auto& tag = extra.nbt.emplace();
                tag.version = 1;
                tag.nbt.bytes = nbt;
            };
            if (out.networkId == net::context::ShieldItemID())
                fill(out.extra.emplace<1>());
            else
                fill(out.extra.emplace<2>());
        }
        return out;
    }

    std::string ItemNameOf(int16_t networkId) {
        const CatalogItem* item = BlockCatalog::Instance().ItemById(networkId);
        return item ? item->name : std::string();
    }

    int EnchantId(const std::string& name) {
        static const char* const kNames[] = {"protection",
                                             "fire_protection",
                                             "feather_falling",
                                             "blast_protection",
                                             "projectile_protection",
                                             "thorns",
                                             "respiration",
                                             "depth_strider",
                                             "aqua_affinity",
                                             "sharpness",
                                             "smite",
                                             "bane_of_arthropods",
                                             "knockback",
                                             "fire_aspect",
                                             "looting",
                                             "efficiency",
                                             "silk_touch",
                                             "unbreaking",
                                             "fortune",
                                             "power",
                                             "punch",
                                             "flame",
                                             "infinity",
                                             "luck_of_the_sea",
                                             "lure",
                                             "frost_walker",
                                             "mending",
                                             "binding",
                                             "vanishing",
                                             "impaling",
                                             "riptide",
                                             "loyalty",
                                             "channeling",
                                             "multishot",
                                             "piercing",
                                             "quick_charge",
                                             "soul_speed",
                                             "swift_sneak",
                                             "wind_burst",
                                             "density",
                                             "breach"};
        const std::string n = name.starts_with("minecraft:") ? name.substr(10) : name;
        for (int i = 0; i < static_cast<int>(std::size(kNames)); i++)
            if (n == kNames[i])
                return i;
        return -1;
    }

    int MaxDurability(int16_t networkId) {
        const CatalogItem* item = BlockCatalog::Instance().ItemById(networkId);
        return item && !item->block ? std::max(0, item->maxDurability) : 0;
    }

    int ArmorPoints(int16_t networkId) {
        return Definition(networkId).armorPoints;
    }

    float KnockbackResistance(int16_t networkId) {
        const auto& armor = Definition(networkId);
        return armor.armorPoints > 0 && armor.material == items::Material::Netherite ? 0.1f : 0.0f;
    }
}
