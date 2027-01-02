#include "network/session/Session.hpp"

#include <algorithm>
#include <random>

namespace perlin::server {
    void Session::SendInventory() {
        const auto content = [&](proto::WindowIDVarint window, proto::ContainerSlotType type,
                                 const ItemStack* stacks, size_t n) {
            proto::InventoryContentPacket p;
            p.windowId = window;
            p.container.containerId = type;
            for (size_t i = 0; i < n; i++)
                p.input.push_back(ToWire(stacks[i]));
            Send(p);
        };
        content(proto::WindowIDVarint::Inventory, proto::ContainerSlotType::HotbarAndInventory,
                inventory.main.data(), inventory.main.size());
        content(proto::WindowIDVarint::Armor, proto::ContainerSlotType::Armor, inventory.armor.data(),
                inventory.armor.size());
        content(proto::WindowIDVarint::Offhand, proto::ContainerSlotType::Offhand, &inventory.offhand, 1);
        SendHeldSelection();
    }

    void Session::SendSlot(int slot) {
        if (slot < 0 || slot >= PlayerInventory::kMainSlots)
            return;
        proto::InventorySlotPacket p;
        p.windowId = proto::WindowIDVarint::Inventory;
        p.slot = static_cast<uint32_t>(slot);
        proto::FullContainerName c;
        c.containerId = proto::ContainerSlotType::HotbarAndInventory;
        p.container = c;
        p.item = ToWire(inventory.main[static_cast<size_t>(slot)]);
        Send(p);
    }

    void Session::SendHeldSlot() {
        if (!inventory.offActive) {
            SendSlot(inventory.selected);
            return;
        }
        proto::InventorySlotPacket p;
        p.windowId = proto::WindowIDVarint::Offhand;
        p.slot = 0;
        p.container.emplace().containerId = proto::ContainerSlotType::Offhand;
        p.item = ToWire(inventory.offhand);
        Send(p);
    }

    void Session::SendHeldSelection() {
        proto::MobEquipmentPacket m;
        m.runtimeEntityId = runtimeId;
        m.item = ToWire(inventory.MainHeld());
        m.slot = static_cast<uint8_t>(inventory.selected);
        m.selectedSlot = static_cast<uint8_t>(inventory.selected);
        m.windowId = proto::WindowID::Inventory;
        Send(m);
    }

    void Session::SendArmorSlot(int slot) {
        proto::InventorySlotPacket p;
        p.windowId = proto::WindowIDVarint::Armor;
        p.slot = static_cast<uint32_t>(slot);
        proto::FullContainerName c;
        c.containerId = proto::ContainerSlotType::Armor;
        p.container = c;
        p.item = ToWire(inventory.armor[static_cast<size_t>(slot)]);
        Send(p);
    }

    void Session::ResyncStackWindows() {
        SendInventory();
        using C = proto::ContainerSlotType;
        const auto ui = [&](C type, int slot) {
            const ItemStack* stack = inventory.Resolve(type, slot);
            if (!stack)
                return;
            proto::InventorySlotPacket p;
            p.windowId = proto::WindowIDVarint::Ui;
            p.slot = static_cast<uint32_t>(slot);
            p.container.emplace().containerId = type;
            p.item = ToWire(*stack);
            Send(p);
        };
        ui(C::Cursor, 0);
        switch (inventory.containerKind) {
        case -1:
        case 5: {
            const int first = inventory.containerKind == 5 ? 32 : 28;
            const int count = inventory.containerKind == 5 ? 9 : 4;
            for (int i = 0; i < count; ++i)
                ui(C::CraftingInput, first + i);
            break;
        }
        case 6:
            ui(C::StonecutterInput, 3);
            break;
        case 7:
            ui(C::SmithingTableInput, 51);
            ui(C::SmithingTableMaterial, 52);
            ui(C::SmithingTableTemplate, 53);
            break;
        case 8:
            ui(C::GrindstoneInput, 16);
            ui(C::GrindstoneAdditional, 17);
            break;
        case 9:
            ui(C::LoomInput, 9);
            ui(C::LoomDye, 10);
            ui(C::LoomMaterial, 11);
            break;
        case 10:
            ui(C::CartographyInput, 12);
            ui(C::CartographyAdditional, 13);
            break;
        case 11:
            ui(C::AnvilInput, 1);
            ui(C::AnvilMaterial, 2);
            break;
        case 12:
            ui(C::EnchantingInput, 14);
            ui(C::EnchantingLapis, 15);
            SendEnchantOffers();
            break;
        default:
            break;
        }
        if (!inventory.container.empty() && openWindow >= 0) {
            C type = C::Container;
            switch (inventory.containerKind) {
            case 1:
                type = C::Barrel;
                break;
            case 2:
                type = C::FurnaceIngredient;
                break;
            case 3:
                type = C::BlastFurnaceIngredient;
                break;
            case 4:
                type = C::SmokerIngredient;
                break;
            case 13:
                type = C::BrewingInput;
                break;
            case 18:
                type = C::Shulker;
                break;
            case 20:
                type = C::Crafter;
                break;
            default:
                break;
            }
            SendWindowContents(type, inventory.container);
        }
    }

    void Session::OpenWindow(int window, proto::WindowType type, int x, int y, int z, int64_t entityId) {
        openWindow = window;
        openType = type;
        proto::ContainerOpenPacket open;
        open.windowId = static_cast<proto::WindowID>(window);
        open.windowType = type;
        open.coordinates = {x, y, z};
        open.runtimeEntityId = entityId;
        Send(open);
    }

    void Session::SendWindowContents(proto::ContainerSlotType type, const std::vector<ItemStack>& slots) {
        if (openWindow < 0)
            return;
        proto::InventoryContentPacket p;
        p.windowId = static_cast<proto::WindowIDVarint>(openWindow);
        p.container.containerId = type;
        for (const ItemStack& s : slots)
            p.input.push_back(ToWire(s));
        Send(p);
    }

    void Session::SendWindowData(int property, int value) {
        if (openWindow < 0)
            return;
        proto::ContainerSetDataPacket p;
        p.windowId = static_cast<proto::WindowID>(openWindow);
        p.property = property;
        p.value = value;
        Send(p);
    }

    void Session::CloseWindowFromServer() {
        if (openWindow < 0)
            return;
        proto::ContainerClosePacket p;
        p.windowId = static_cast<proto::WindowID>(openWindow);
        p.windowType = openType;
        p.server = true;
        Send(p);
        openWindow = -1;
    }

    // The enchanting table's three offers for the item in it (the game's costs and enchantments).
    void Session::SendEnchantOffers() {
        if (inventory.enchantSeed == 0)
            inventory.enchantSeed = static_cast<uint32_t>(std::random_device{}()) | 1u;
        inventory.enchantOffers =
            EnchantOffers(inventory.craft[14], inventory.bookshelves, inventory.enchantSeed);
        proto::PlayerEnchantOptionsPacket p;
        static const char* const kWords[] = {
            "the",      "elder", "scrolls", "klaatu", "berata", "niktu", "xyzzy", "bless", "curse", "light",
            "darkness", "fire",  "air",     "earth",  "water",  "hot",   "dry",   "cold",  "wet",   "ignite"};
        for (size_t i = 0; i < inventory.enchantOffers.size(); i++) {
            const PlayerInventory::EnchantOffer& o = inventory.enchantOffers[i];
            proto::EnchantOption e;
            e.cost = static_cast<uint8_t>(std::min(o.cost, 255));
            e.slotFlags = 0;
            for (const auto& [id, level] : o.enchants)
                e.selfEnchants.push_back({static_cast<uint8_t>(id), static_cast<uint8_t>(level)});
            e.name = std::string(kWords[(inventory.enchantSeed + i) % 20]) + " " +
                     kWords[(inventory.enchantSeed / 7 + i * 3) % 20];
            e.optionId = o.optionId;
            p.options.push_back(std::move(e));
        }
        Send(p);
    }
}
