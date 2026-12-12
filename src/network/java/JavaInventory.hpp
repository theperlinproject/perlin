#pragma once
#include <functional>
#include "network/java/JavaSlot.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace perlin::java {
    inline bool Empty(const Slot& s) {
        return s.id < 0 || s.count <= 0;
    }
    inline void WriteSlot(Writer& out, const Slot& s) {
        if (Empty(s)) {
            out.U16(0xffff);
            return;
        }
        out.U16(static_cast<uint16_t>(s.id));
        out.U8(static_cast<uint8_t>(s.count));
        out.U16(static_cast<uint16_t>(s.damage));
        if (s.encoded.size() > 5)
            out.Raw(std::span<const uint8_t>(s.encoded).subspan(5));
        else
            out.U8(0);
    }
    inline std::span<const uint8_t> SlotTag(const Slot& s) {
        return s.encoded.size() > 5 ? std::span<const uint8_t>(s.encoded).subspan(5)
                                    : std::span<const uint8_t>{};
    }
    // ItemStack.areItemStackTagsEqual: no tag only equals no tag.
    inline bool SameTag(const Slot& a, const Slot& b) {
        const auto x = SlotTag(a), y = SlotTag(b);
        if (x.size() <= 1 && y.size() <= 1)
            return true;
        return std::ranges::equal(x, y);
    }
    inline bool SameStack(const Slot& a, const Slot& b) {
        if (Empty(a) || Empty(b) || a.id != b.id || a.damage != b.damage)
            return false;
        return SameTag(a, b);
    }
    inline void Count(Slot& s, int count) {
        if (count <= 0)
            s = {};
        else {
            s.count = count;
            if (s.encoded.size() > 2)
                s.encoded[2] = static_cast<uint8_t>(count);
        }
    }
    // A copy of a stack with a different count, as ItemStack.splitStack produces.
    inline Slot WithCount(const Slot& s, int count) {
        Slot r = s;
        Count(r, count);
        return r;
    }
    inline Slot MakeStack(int id, int count, int damage) {
        Slot s;
        s.id = id;
        s.count = count;
        s.damage = damage;
        Writer w;
        w.U16(static_cast<uint16_t>(id));
        w.U8(static_cast<uint8_t>(count));
        w.U16(static_cast<uint16_t>(damage));
        w.U8(0);
        s.encoded = std::move(w.bytes);
        return s;
    }
    // ItemArmor.armorType: 0 helmet, 1 chestplate, 2 leggings, 3 boots.
    inline int ArmorType(int id) {
        if (id >= 298 && id <= 317)
            return (id - 298) % 4;
        if (id == 443) // elytra occupies the chest slot
            return 1;
        return -1;
    }
    // Player window slot accepting the item: ItemArmor by type, and pumpkins or skulls on the head.
    inline int ArmorSlot(int id) {
        if (const int type = ArmorType(id); type >= 0)
            return 5 + type;
        if (id == 86 || id == 397)
            return 5;
        return -1;
    }
    int StackLimit(int id);
    bool Damageable(int id);

    // ItemStack.isStackable.
    inline bool Stackable(const Slot& s) {
        return StackLimit(s.id) > 1 && (!Damageable(s.id) || s.damage == 0);
    }
    // ItemStack.isItemEqual: same item and same damage value.
    inline bool ItemEqual(const Slot& a, const Slot& b) {
        return !Empty(a) && !Empty(b) && a.id == b.id && a.damage == b.damage;
    }
    // Item.getHasSubtypes is false for damageable items; other legacy items compare metadata.
    inline bool SameKind(const Slot& a, const Slot& b) {
        return a.id == b.id && (Damageable(a.id) || a.damage == b.damage) && SameTag(a, b);
    }
    // TileEntityFurnace.getItemBurnTime > 0.
    inline bool FurnaceFuel(int id) {
        switch (id) {
        case 5:
        case 17:
        case 162:
        case 126:
        case 53:
        case 134:
        case 135:
        case 136:
        case 163:
        case 164:
        case 85:
        case 188:
        case 189:
        case 190:
        case 191:
        case 192:
        case 107:
        case 183:
        case 184:
        case 185:
        case 186:
        case 187:
        case 54:
        case 146:
        case 58:
        case 47:
        case 84:
        case 25:
        case 72:
        case 96:
        case 151:
        case 178:
        case 99:
        case 100:
        case 173:
        case 6:
        case 268:
        case 269:
        case 270:
        case 271:
        case 290:
        case 280:
        case 263:
        case 327:
        case 369:
            return true;
        default:
            return false;
        }
    }
    // FurnaceRecipes.getSmeltingResult != null.
    inline bool Smeltable(int id, int damage) {
        switch (id) {
        case 15:
        case 14:
        case 56:
        case 12:
        case 4:
        case 82:
        case 81:
        case 17:
        case 162:
        case 129:
        case 87:
        case 16:
        case 73:
        case 74:
        case 21:
        case 153:
        case 319:
        case 363:
        case 365:
        case 411:
        case 423:
        case 392:
        case 337:
            return true;
        case 98:
            return damage == 0;
        case 19:
            return damage == 1;
        case 349:
            return damage == 0 || damage == 1;
        default:
            return false;
        }
    }
    // Item.isPotionIngredient.
    inline bool PotionIngredient(int id, int damage) {
        switch (id) {
        case 372:
        case 370:
        case 348:
        case 331:
        case 376:
        case 378:
        case 353:
        case 382:
        case 375:
        case 289:
        case 377:
        case 396:
        case 414:
            return true;
        case 349:
            return damage == 3;
        default:
            return false;
        }
    }
    inline bool HoldsPotion(int id) {
        return id == 373 || id == 374;
    }
    enum class WindowKind {
        Player,
        Chest,
        Workbench,
        Furnace,
        Hopper,
        Dispenser,
        Brewing,
        Enchanting,
        Anvil,
        Beacon,
        Villager,
        Horse,
        Creative,
        Grindstone,
        Lectern,
        Loom,
        Smithing,
        Cartography,
        Stonecutter,
        Other
    };
    struct Workstation {
        WindowKind kind;
        std::string_view type;
        int slots;
        std::array<std::pair<int, int>, 4> positions;
    };

    const Workstation* WorkstationFor(WindowKind kind);
    const Workstation* WorkstationFor(std::string_view type);

    struct WindowSpec {
        WindowKind kind = WindowKind::Other;
        int slots = 0;
    };
    // NetHandlerPlayClient.handleOpenWindow. Any other type with slots is a generic container
    // shown as a chest; a type without slots opens no screen.
    inline std::optional<WindowSpec> DescribeWindow(std::string_view type, int advertised,
                                                    bool modern = false) {
        if (type == "minecraft:crafting_table")
            return WindowSpec{WindowKind::Workbench, 10};
        if (type == "minecraft:furnace")
            return WindowSpec{WindowKind::Furnace, 3};
        if (type == "minecraft:hopper")
            return WindowSpec{WindowKind::Hopper, 5};
        if (type == "minecraft:dispenser" || type == "minecraft:dropper")
            return WindowSpec{WindowKind::Dispenser, 9};
        if (type == "minecraft:brewing_stand")
            return WindowSpec{WindowKind::Brewing, modern ? 5 : 4};
        if (type == "minecraft:anvil")
            return WindowSpec{WindowKind::Anvil, 3};
        if (type == "minecraft:villager")
            return WindowSpec{WindowKind::Villager, 3};
        if (type == "minecraft:enchanting_table")
            return WindowSpec{WindowKind::Enchanting, 2};
        if (type == "minecraft:beacon")
            return WindowSpec{WindowKind::Beacon, 1};
        if (type == "EntityHorse")
            return advertised >= 2 && advertised <= 255
                       ? std::optional<WindowSpec>{WindowSpec{WindowKind::Horse, advertised}}
                       : std::nullopt;
        if (advertised < 1 || advertised > 255)
            return std::nullopt;
        return WindowSpec{WindowKind::Chest, advertised};
    }
    // Protocol 47 player window: output, 2x2 craft, armor, main, hotbar.
    // Other windows append the same 27 main and 9 hotbar slots after their own slots.
    struct Inventory {
        std::array<Slot, 46> player{};
        bool hasOffhand = false;
        int shieldId = 442;
        int PlayerSize() const;
        std::vector<Slot> container;
        Slot cursor;
        WindowKind kind = WindowKind::Player;
        uint8_t window = 0;
        uint16_t action = 0;
        int property[10]{};
        int dragEvent = 0, dragMode = 0;
        std::vector<int> dragSlots;
        // Each Container object counts its own transactions from 1. The player's own
        // container lives as long as the player entity, a new window starts again.
        uint16_t playerAction = 0;
        bool horseArmor = true;
        // Slot.canTakeStack overrides (the anvil output) and the client-side side effects of
        // taking an output (SlotMerchantResult, the anvil output slot), set by the session.
        std::function<bool(int)> canTake;
        std::function<bool(int, const Slot&)> acceptsInput;
        Slot TransferWorkstation(int index);
        void RefreshWorkstation(const Inventory& previous);
        std::function<void(int, const Slot&)> pickupHook;
        void (*takeCraftingResult)(Inventory&, const Slot&) = nullptr;
        bool CanTake(int slot) const;
        void Open(uint8_t id, WindowSpec spec);
        // EntityPlayer.closeScreen: the open container becomes the player's own container again.
        void Close();
        // A new player entity (respawn) has an empty inventory and a new player container.
        void ResetPlayer();
        int Size() const;
        int Own() const;
        int PlayerWire(int slot) const;
        Slot* At(int slot);
        const Slot* At(int slot) const;
        // Direct player-inventory indices: hotbar 0..8, main 9..35, armor 36..39 boots first.
        bool Set(int id, int slot, Slot value);
        bool SetAll(int id, std::vector<Slot> slots);
        bool SwapOffhand(int slot);
        // Container.putStacksInSlots: assigns as many slots as both sides have.
        void PutStacks(std::vector<Slot>& slots);

        // --- Slot behaviour of the open container (Slot subclasses in 1.8.9) ---
        bool CraftResult(int slot) const;
        bool Output(int slot) const;
        // InventoryCraftResult and InventoryMerchant's result give the whole stack on any decrStackSize.
        bool WholeTake(int slot) const;
        // Whether a slot belongs to the player's InventoryPlayer (main, hotbar and player-window armor).
        bool PlayerSlot(int slot) const;
        bool Valid(int slot, const Slot& stack) const;
        // Slot.getItemStackLimit.
        int Limit(int slot, const Slot& stack) const;
        // SlotCrafting.onPickupFromSlot consumes one item from each matrix slot. The result
        // is recomputed by CraftingManager; a filled pattern keeps the same recipe.
        void PickupCrafting(int slot, const Slot& result);
        void OnPickup(int slot, const Slot& taken);
        // ItemStack.splitStack on the slot (InventoryCraftResult returns the whole stack).
        Slot Decr(int slot, int amount);
        // Container.mergeItemStack (no slot validity or slot limit checks).
        bool MergeStack(Slot& stack, int start, int end, bool reverse);
        // Container.transferStackInSlot for each 1.8.9 container.
        Slot Transfer(int index);
        // InventoryPlayer index (hotbar 0..8, main 9..35) to window slot.
        int MainWire(int i) const;
        int FirstEmptyMain() const;
        // InventoryPlayer.addItemStackToInventory.
        bool AddToPlayer(Slot& stack, bool creative);
        // Container.canAddItemToSlot.
        bool CanAdd(int slot, const Slot& stack, bool sizeMatters) const;
        // Container.slotClick (1.8.9). The returned stack is the value sent in C0E and
        // compared by the server; it is not the post-click slot or cursor.
        Slot Click(int slot, int button, int mode, bool creative = false);
        void ResetDrag();
        Writer ClickPacket(int slot, int button, int mode, const Slot& clicked, uint16_t number) const;
    };
}
