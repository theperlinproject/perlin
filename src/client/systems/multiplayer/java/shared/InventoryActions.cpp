#include "client/systems/multiplayer/GameSession.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "util/Log.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iterator>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace perlin {
    java::InventoryActions::InventoryActions(GameSession& owner) : game(owner) {}

    bool java::InventoryActions::SendCreativeSlot(int slot, const java::Slot& item) {
        java::Writer p;
        p.U16(static_cast<uint16_t>(slot));
        java::WriteSlot(p, item);
        return game.javaPackets.Send(0x10, p);
    }

    void java::InventoryActions::AdjustHeldCount(int delta, bool offhand) {
        std::lock_guard lock(game.statusMutex);
        auto& slot = game.javaPlay.inventory.player[offhand && game.javaPlay.inventory.hasOffhand
                                                        ? 45
                                                        : 36 + std::clamp(game.inventory.selected, 0, 8)];
        if (java::Empty(slot))
            return;
        java::Count(slot, slot.count + delta);
        SyncInventoryLocked();
    }

    java::Slot java::InventoryActions::HeldStack() const {
        std::lock_guard lock(game.statusMutex);
        return game.javaPlay.inventory.player[36 + std::clamp(game.inventory.selected, 0, 8)];
    }

    java::Slot java::InventoryActions::PlayerStack(int playerSlot) const {
        std::lock_guard lock(game.statusMutex);
        return playerSlot >= 0 && playerSlot < game.javaPlay.inventory.PlayerSize()
                   ? game.javaPlay.inventory.player[playerSlot]
                   : java::Slot{};
    }

    namespace {
        // Block.getItem and Block.getDamageValue for Minecraft.middleClickMouse.
        std::optional<std::pair<int, int>> PickedItem(uint16_t state) {
            const int id = state >> 4, meta = state & 15;
            switch (id) {
            case 0:
            case 8:
            case 9:
            case 10:
            case 11:
            case 36:
            case 51:
            case 90:
            case 119:
                return std::nullopt;
            case 26:
                return std::pair{355, 0};
            case 64:
                return std::pair{324, 0};
            case 71:
                return std::pair{330, 0};
            case 193:
            case 194:
            case 195:
            case 196:
            case 197:
                return std::pair{427 + id - 193, 0};
            case 55:
                return std::pair{331, 0};
            case 93:
            case 94:
                return std::pair{356, 0};
            case 149:
            case 150:
                return std::pair{404, 0};
            case 63:
            case 68:
                return std::pair{323, 0};
            case 117:
                return std::pair{379, 0};
            case 118:
                return std::pair{380, 0};
            case 140:
                return std::pair{390, 0};
            case 144:
                return std::pair{397, 0};
            case 83:
                return std::pair{338, 0};
            case 92:
                return std::pair{354, 0};
            case 132:
                return std::pair{287, 0};
            case 59:
                return std::pair{295, 0};
            case 141:
                return std::pair{391, 0};
            case 142:
                return std::pair{392, 0};
            case 115:
                return std::pair{372, 0};
            case 104:
                return std::pair{361, 0};
            case 105:
                return std::pair{362, 0};
            case 127:
                return std::pair{351, 3};
            case 62:
                return std::pair{61, 0};
            case 124:
                return std::pair{123, 0};
            case 74:
                return std::pair{73, 0};
            case 75:
                return std::pair{76, 0};
            case 43:
                return std::pair{44, meta & 7};
            case 125:
                return std::pair{126, meta & 7};
            case 181:
                return std::pair{182, meta & 7};
            case 44:
            case 126:
            case 182:
                return std::pair{id, meta & 7};
            case 34:
                return std::pair{(meta & 8) ? 29 : 33, 0};
            case 176:
            case 177:
                return std::pair{425, 0};
            case 178:
                return std::pair{151, 0};
            case 60:
                return std::pair{3, 0};
            case 1:
            case 5:
            case 12:
            case 19:
            case 24:
            case 179:
            case 35:
            case 159:
            case 95:
            case 160:
            case 171:
            case 38:
            case 97:
            case 98:
            case 139:
            case 168:
            case 31:
                return std::pair{id, meta};
            case 3:
                return std::pair{3, meta == 2 ? 0 : meta};
            case 6:
                return std::pair{6, meta & 7};
            case 17:
            case 162:
            case 18:
            case 161:
                return std::pair{id, meta & 3};
            case 145:
                return std::pair{145, meta >> 2};
            case 155:
                return std::pair{155, meta >= 2 ? 2 : meta};
            case 175:
                return std::pair{175, meta & 7};
            default:
                return std::pair{id, 0};
            }
        }
        bool HasSubtypes(int item) {
            switch (item) {
            case 1:
            case 3:
            case 5:
            case 6:
            case 12:
            case 17:
            case 162:
            case 18:
            case 161:
            case 19:
            case 24:
            case 179:
            case 35:
            case 159:
            case 95:
            case 160:
            case 171:
            case 38:
            case 44:
            case 126:
            case 182:
            case 97:
            case 98:
            case 139:
            case 145:
            case 155:
            case 168:
            case 31:
            case 175:
            case 263:
            case 322:
            case 349:
            case 350:
            case 351:
            case 373:
            case 383:
            case 397:
            case 425:
                return true;
            default:
                return false;
            }
        }
    }

    // Minecraft.middleClickMouse with InventoryPlayer.setCurrentItem. Creative players get the
    // stack in the selected hotbar slot and send it with C10.
    bool java::InventoryActions::PickBlock(int x, int y, int z) {
        const auto raw = game.netLevel.GetJavaBlock(x, y, z);
        if (!raw)
            return false;
        const auto picked = PickedItem(*raw);
        if (!picked)
            return false;
        return PickItem(picked->first, picked->second);
    }

    bool java::InventoryActions::PickEntity(uint64_t target) {
        if (game.GameType() != 1)
            return false;
        entity::Entity e;
        if (!game.entities.Find(target, e))
            return false;
        static constexpr std::pair<std::string_view, int> objects[] = {{"minecraft:painting", 321},
                                                                       {"minecraft:leash_knot", 420},
                                                                       {"minecraft:item_frame", 389},
                                                                       {"minecraft:boat", 333},
                                                                       {"minecraft:minecart", 328}};
        for (const auto& [type, item] : objects)
            if (e.type == type)
                return PickItem(item == 328 && e.variant > 0 && e.variant <= 6
                                    ? std::array{328, 342, 343, 407, 328, 408, 422}[e.variant]
                                    : item,
                                0);
        static constexpr std::pair<std::string_view, int> mobs[] = {
            {"minecraft:creeper", 50},     {"minecraft:skeleton", 51},      {"minecraft:spider", 52},
            {"minecraft:giant", 53},       {"minecraft:zombie", 54},        {"minecraft:slime", 55},
            {"minecraft:ghast", 56},       {"minecraft:zombie_pigman", 57}, {"minecraft:enderman", 58},
            {"minecraft:cave_spider", 59}, {"minecraft:silverfish", 60},    {"minecraft:blaze", 61},
            {"minecraft:magma_cube", 62},  {"minecraft:bat", 65},           {"minecraft:witch", 66},
            {"minecraft:endermite", 67},   {"minecraft:guardian", 68},      {"minecraft:pig", 90},
            {"minecraft:sheep", 91},       {"minecraft:cow", 92},           {"minecraft:chicken", 93},
            {"minecraft:squid", 94},       {"minecraft:wolf", 95},          {"minecraft:mooshroom", 96},
            {"minecraft:ocelot", 98},      {"minecraft:horse", 100},        {"minecraft:rabbit", 101},
            {"minecraft:villager", 120}};
        for (const auto& [type, id] : mobs)
            if (e.type == type)
                return PickItem(383, id);
        return false;
    }

    bool java::InventoryActions::PickItem(int item, int damage) {
        auto& window = game.javaPlay.inventory;
        auto& slots = game.inventory;

        const bool creative = game.GameType() == 1;
        const bool subtypes = HasSubtypes(item);
        std::optional<java::Slot> send;
        int sendSlot = 0;
        {
            std::lock_guard lock(game.statusMutex);
            auto matches = [&](const java::Slot& s) {
                return !java::Empty(s) && s.id == item && (!subtypes || s.damage == damage);
            };
            int found = -1;
            for (int i = 0; i < 36 && found < 0; ++i)
                if (matches(window.player[i < 9 ? 36 + i : i]))
                    found = i;
            if (found >= 0 && found < 9)
                slots.selected = found;
            else if (creative) {
                for (int i = 0; i < 9; ++i)
                    if (java::Empty(window.player[36 + i])) {
                        slots.selected = i;
                        break;
                    }
                const int count = found >= 0 ? window.player[found].count : 1;
                window.player[36 + slots.selected] = java::MakeStack(item, count, damage);
                send = window.player[36 + slots.selected];
                sendSlot = 36 + slots.selected;
                SyncInventoryLocked();
            } else
                return false;
        }
        if (send)
            return SendCreativeSlot(sendSlot, *send);
        return true;
    }

    perlin::session::ItemStackInfo java::InventoryActions::DescribeItem(const java::Slot& item) {
        perlin::session::ItemStackInfo view;
        if (java::Empty(item))
            return view;
        if (game.javaPlay.modern && item.id >= 4096)
            view.name = java::v763::ItemName(item.id - 4096);
        else
            view.name = game.IsJava1122() ? java::v1122::ItemName(item.id, item.damage)
                                          : java::ItemName(item.id, item.damage);

        view.count = item.count;
        view.aux = item.damage;
        view.damage = item.damage;
        view.networkId = item.id;
        if (item.id == 355 && !game.IsJava1122())
            view.aux = 14; // Java 1.8 beds are red; preserve wire slot metadata separately.
        if (item.id > 0 && item.id <= (game.IsJava1122() ? 255 : 197))
            view.blockRuntimeId = static_cast<uint32_t>(game.blockPalette.RuntimeId(
                game.javaWorld.ResolveBlock(static_cast<uint16_t>((item.id << 4) | (item.damage & 15)))));
        java::SlotDetails details;
        if (game.javaPlay.modern) {
            auto info = java::v763::DescribeItem(item);
            view.nbtTags = info.tags;
            view.enchanted = info.enchanted;
            view.damage = info.damage;
            if (item.id == 358 && info.map >= 0)
                view.aux = info.map;

            details = std::move(info.display);
        } else {
            details = java::DescribeSlot(item);
            details.name = java::LegacyDisplayText(details.name);
            for (auto& line : details.lore)
                line = java::LegacyDisplayText(line);

            view.enchanted = !details.enchants.empty();
        }

        view.customName = std::move(details.name);
        view.lore = std::move(details.lore);
        view.enchants = std::move(details.enchants);
        view.canDestroy = std::move(details.canDestroy);
        view.hasColor = details.color >= 0;
        view.color = details.color;
        return view;
    }

    void java::InventoryActions::SyncInventoryLocked() {
        auto& window = game.javaPlay.inventory;
        auto& panel = game.inventoryWindow;
        auto& slots = game.inventory;

        size_t index = 0;
        const java::Slot empty;
        auto sync = [&](perlin::session::ItemStackInfo& dst, const java::Slot& slot) {
            auto& cached = game.javaPlay.slotViewCache[index++];
            if (!cached || *cached != slot) {
                dst = DescribeItem(slot);
                cached = slot;
            }
        };
        for (int i = 0; i < 9; i++)
            sync(slots.hotbar[i], window.player[36 + i]);
        for (int i = 0; i < 27; i++)
            sync(slots.main[i], window.player[9 + i]);
        for (int i = 0; i < 4; i++) {
            sync(slots.armor[i], window.player[5 + i]);
            sync(slots.craft[i], window.player[1 + i]);
        }
        sync(slots.offhand, window.hasOffhand ? window.player[45] : empty);
        sync(slots.cursor, window.cursor);
        sync(slots.output,
             panel.workbenchOpen && !window.container.empty() ? window.container[0] : window.player[0]);
        for (int i = 0; i < 9; i++)
            sync(slots.work[i], panel.workbenchOpen && i + 1 < static_cast<int>(window.container.size())
                                    ? window.container[i + 1]
                                    : empty);
        for (int i = 0; i < 54; i++)
            sync(slots.chest[i], !panel.workbenchOpen && i < static_cast<int>(window.container.size())
                                     ? window.container[i]
                                     : empty);
    }

    int java::InventoryActions::WireSlotLocked(int addr) const {
        auto& window = game.javaPlay.inventory;
        auto& panel = game.inventoryWindow;

        if (addr >= 0 && addr < 9)
            return window.PlayerWire(36 + addr);
        if (addr >= 9 && addr < 36)
            return window.PlayerWire(addr);
        if (addr >= inventory::kArmor0 && addr < inventory::kArmor0 + 4)
            return window.PlayerWire(5 + addr - inventory::kArmor0);
        if (addr == inventory::kOffhand && window.hasOffhand)
            return window.PlayerWire(45);
        if (addr >= inventory::kCraft0 && addr < inventory::kOutput)
            return window.PlayerWire(1 + addr - inventory::kCraft0);
        if (addr == inventory::kOutput)
            return panel.workbenchOpen ? 0 : window.PlayerWire(0);
        if (addr >= inventory::kWork0 && addr < inventory::kPlayerSlots && panel.workbenchOpen)
            return 1 + addr - inventory::kWork0;
        if (addr >= inventory::kChest0 && addr < inventory::kTotal && !panel.workbenchOpen && window.window &&
            addr - inventory::kChest0 < static_cast<int>(window.container.size()))
            return addr - inventory::kChest0;
        return -1;
    }

    bool java::InventoryActions::ClickLocked(int slot, int button, int mode) {
        if (game.javaPlay.inventory.kind == java::WindowKind::Lectern)
            return false;

        if (!game.inventoryWindow.open || closeWanted || awaitWindowSync || awaitCursorSync ||
            clicks.size() >= 128 || (slot != -999 && !game.javaPlay.inventory.At(slot)))
            return false;
        clicks.push_back({slot, button, mode});
        return true;
    }

    bool java::InventoryActions::Click(int addr, int button, int mode) {
        bool queued;
        {
            std::lock_guard lock(game.statusMutex);
            queued = ClickLocked(addr == -999 ? -999 : WireSlotLocked(addr), button, mode);
        }
        if (queued)
            Pump();
        return queued;
    }

    void java::InventoryActions::ResetWindowLocked() {
        auto& panel = game.inventoryWindow;
        auto& slots = game.inventory;

        game.javaPlay.inventory.Close();
        if (game.javaPlay.modern)
            game.javaPlay.state1201.book.ghost.clear();

        clicks.clear();
        pendingClicks.clear();
        awaitWindowSync = awaitCursorSync = false;
        closeWanted = false;
        panel = {};
        slots.chestOpen = slots.horseOpen = false;
        slots.chestSlots = 0;
        slots.furnaceKind = -1;
        for (int i = 0; i < 5; i++)
            game.javaPlay.inventory.player[i] = {};
        SyncInventoryLocked();
    }

    // Minecraft.runTick inventory key: C16 OPEN_INVENTORY_ACHIEVEMENT, then GuiInventory.
    // While riding a horse the key sends C0B OPEN_INVENTORY instead (OpenMountInventory).
    bool java::InventoryActions::Open() {
        {
            std::lock_guard lock(game.statusMutex);
            if (game.javaPlay.inventory.window || game.inventoryWindow.open)
                return true;
        }
        if (!game.javaPlayer.RidingHorse() && !game.IsJava1122() && !game.javaPlay.modern) {
            java::Writer p;
            p.Var(2);
            game.javaPackets.Send(0x16, p);
        }
        std::lock_guard lock(game.statusMutex);
        game.inventoryWindow.open = true;
        game.javaPlay.serverClosed = false;
        return true;
    }

    bool java::InventoryActions::Close() {
        {
            std::lock_guard lock(game.statusMutex);
            if (game.javaPlay.serverClosed) {
                game.javaPlay.serverClosed = false;
                return true;
            }
            if (!game.inventoryWindow.open)
                return true;
            closeWanted = true;
        }
        Pump();
        return true;
    }

    void java::InventoryActions::Pump() {
        auto& play = game.javaPlay;

        std::lock_guard lock(game.statusMutex);
        const bool waiting = awaitWindowSync || awaitCursorSync;
        const auto now = std::chrono::steady_clock::now();
        if ((waiting || !pendingClicks.empty()) && now - clickAt >= std::chrono::seconds(5)) {
            Log("java", "game.inventory confirmation timed out in window {}", play.inventory.window);
            clicks.clear();
            closeWanted = true;
        }
        // Vanilla sends close immediately and does not wait for a transaction round trip.
        if (closeWanted) {
            java::Writer p;
            p.U8(play.inventory.window);
            game.javaPackets.Send(0x0d, p);
            ResetWindowLocked();
            return;
        }
        if (waiting)
            return;
        bool changed = false;
        while (!clicks.empty() && pendingClicks.size() < 32) {
            const auto click = clicks.front();
            clicks.pop_front();
            if (play.modern) {
                auto predicted = play.inventory;
                if (click.mode == 2 && click.button == 40) {
                    if (!predicted.SwapOffhand(click.slot))
                        continue;
                } else {
                    predicted.Click(click.slot, click.button, click.mode, game.playerState.instabuild);
                }

                predicted.RefreshWorkstation(play.inventory);
                if (predicted.kind == java::WindowKind::Smithing && predicted.container.size() == 4 &&
                    predicted.container != play.inventory.container) {
                    const auto inputs = std::span<const java::Slot>(predicted.container).first(3);
                    std::span<const uint32_t> trimmable;
                    const auto items = play.state1201.tags.find("minecraft:item");
                    if (items != play.state1201.tags.end()) {
                        const auto armor = items->second.find("minecraft:trimmable_armor");
                        if (armor != items->second.end())
                            trimmable = armor->second;
                    }

                    predicted.container[3] =
                        play.state1201.book.SmithingResult(inputs, play.trims, trimmable);
                }

                java::Writer packet;
                packet.U8(play.inventory.window);
                packet.Var(play.inventory.window ? play.menuState : play.playerState);
                packet.U16(click.slot);
                packet.U8(click.button);
                packet.Var(click.mode);

                std::vector<int> changes;
                for (int i = 0; i < predicted.Size(); ++i) {
                    if (*predicted.At(i) != *play.inventory.At(i))
                        changes.push_back(i);
                }

                packet.Var(changes.size());
                for (int index : changes) {
                    packet.U16(index);
                    if (!java::v763::WriteItem(packet, *predicted.At(index)))
                        return;
                }

                if (!java::v763::WriteItem(packet, predicted.cursor))
                    return;

                if (!play.Transport()->Send(0x0b, packet.bytes))
                    return;

                play.inventory = std::move(predicted);
                if (click.slot >= 0 && click.slot <= (play.inventory.window ? 9 : 4))
                    play.state1201.book.ghost.clear();
                changed = true;
                continue;
            }

            auto clicked =
                play.inventory.Click(click.slot, click.button, click.mode, game.playerState.instabuild);
            const uint16_t action = static_cast<uint16_t>(play.inventory.action + 1);
            auto p = play.inventory.ClickPacket(click.slot, click.button, click.mode, clicked, action);
            if (!game.javaPackets.Send(0x0e, p)) {
                clicks.clear();
                closeWanted = true;
                break;
            }
            play.inventory.action = action;
            if (pendingClicks.empty())
                clickAt = now;
            pendingClicks.push_back(action);
            changed = true;
        }
        if (changed) {
            if (play.inventory.window)
                game.javaScreens.WindowChangedLocked();
            SyncInventoryLocked();
        }
    }

    bool java::InventoryActions::HandleWindowPacket(uint32_t id, java::Reader& in) {
        auto& panel = game.inventoryWindow;
        auto& screens = game.javaScreens;
        auto& play = game.javaPlay;

        if (id == 0x2d) { // S2D: every type opens a screen and takes the server's window id.
            auto window = in.U8();
            auto type = in.String(32 * 4);
            auto title = java::ChatText(in.String());
            int count = in.U8();
            int horse = -1;
            if (type == "EntityHorse")
                horse = static_cast<int32_t>(in.U32());
            if (!in.ok)
                return false;
            auto spec = java::DescribeWindow(type, count, play.modern || game.IsJava1122());
            if (play.modern) {
                if (const auto* menu = java::WorkstationFor(type))
                    spec = java::WindowSpec{menu->kind, menu->slots};
            }

            if (spec && horse >= 0) {
                entity::Entity e;
                if (!game.entities.Find(static_cast<uint64_t>(horse), e) || e.type != "minecraft:horse")
                    spec.reset();
            }
            if (!spec)
                return true;
            std::lock_guard lock(game.statusMutex);
            ResetWindowLocked();
            play.inventory.Open(window, *spec);
            screens.WindowOpenedLocked();
            panel.open = true;
            play.serverClosed = false;
            panel.workbenchOpen = spec->kind == java::WindowKind::Workbench;
            panel.workbenchJustOpened = panel.workbenchOpen;
            game.inventory.chestOpen = !panel.workbenchOpen;
            game.inventory.chestFitRows = true;
            game.inventory.chestSlots = panel.workbenchOpen ? 0 : spec->slots;
            game.inventory.chestTitle = std::move(title);
            game.inventory.furnaceKind = spec->kind == java::WindowKind::Furnace ? 0 : -1;
            panel.chestJustOpened = !panel.workbenchOpen;
            SyncInventoryLocked();
            return true;
        }
        // S2E: EntityPlayerSP.closeScreenAndDropStack ignores the window id and closes any screen.
        if (id == 0x2e) {
            in.U8();
            if (!in.ok)
                return false;
            std::lock_guard lock(game.statusMutex);
            const bool open = panel.open || play.inventory.window;
            ResetWindowLocked();
            if (open)
                play.serverClosed = true;
            return true;
        }
        if (id == 0x2f) { // S2F: the window id is a signed byte.
            const int window = static_cast<int8_t>(in.U8());
            const auto revision = play.modern ? in.Var() : 0;
            const int slot = static_cast<int16_t>(in.U16());
            java::Slot item;
            if (!(play.modern ? java::v763::ReadItem(in, item) : java::ReadSlot(in, item)))
                return false;
            std::lock_guard lock(game.statusMutex);
            if (play.modern && window == play.inventory.window) {
                (window ? play.menuState : play.playerState) = revision;
                if (slot >= 0 && slot <= (window ? 9 : 4))
                    play.state1201.book.ghost.clear();
            }

            bool changed = false;
            if (play.inventory.hasOffhand && (window == -2 || window == 0)) {
                changed = play.inventory.Set(window, slot, std::move(item));
            } else if (window == -1) {
                play.inventory.cursor = std::move(item);
                awaitCursorSync = false;
                changed = true;
            } else if (window == 0 && slot >= 36 && slot < play.inventory.PlayerSize()) {
                play.inventory.player[slot] = std::move(item);
                changed = true;
            } else if (window == play.inventory.window) {
                if (auto* target = play.inventory.window ? play.inventory.At(slot)
                                                         : (slot >= 0 && slot < play.inventory.PlayerSize()
                                                                ? &play.inventory.player[slot]
                                                                : nullptr)) {
                    *target = std::move(item);
                    changed = true;
                }
                if (changed && play.inventory.window)
                    screens.WindowChangedLocked();
            }
            if (changed)
                SyncInventoryLocked();
            return true;
        }
        if (id == 0x30) { // S30: putStacksInSlots for the player container or the open window.
            uint8_t window = in.U8();
            const auto revision = play.modern ? in.Var() : 0;
            const auto count = play.modern ? in.Var() : in.U16();
            if (count > 1024 || count > in.Remaining() / (play.modern ? 1 : 2))
                return false;
            std::vector<java::Slot> slots(count);
            for (auto& item : slots)
                if (!(play.modern ? java::v763::ReadItem(in, item) : java::ReadSlot(in, item)))
                    return false;
            java::Slot cursor;
            if (play.modern && !java::v763::ReadItem(in, cursor))
                return false;

            std::lock_guard lock(game.statusMutex);
            if (play.modern && window == play.inventory.window) {
                (window ? play.menuState : play.playerState) = revision;
                play.inventory.cursor = std::move(cursor);
                play.state1201.book.ghost.clear();
            }

            if (window == 0) {
                if (play.modern) {
                    if (!play.inventory.SetAll(0, std::move(slots)))
                        return false;
                } else {
                    const size_t n = std::min<size_t>(slots.size(), play.inventory.PlayerSize());
                    for (size_t i = 0; i < n; ++i)
                        play.inventory.player[i] = std::move(slots[i]);
                }

                if (play.inventory.window == 0)
                    awaitWindowSync = false;
                SyncInventoryLocked();
            } else if (window == play.inventory.window) {
                play.inventory.PutStacks(slots);
                screens.WindowChangedLocked(true);
                awaitWindowSync = false;
                SyncInventoryLocked();
            }
            return true;
        }
        if (id == 0x31) {
            auto window = in.U8();
            auto key = static_cast<int16_t>(in.U16());
            auto value = static_cast<int16_t>(in.U16());
            if (!in.ok)
                return false;
            std::lock_guard lock(game.statusMutex);
            if (window == play.inventory.window && key >= 0 &&
                key < static_cast<int>(std::size(play.inventory.property)))
                play.inventory.property[key] = value;
            return true;
        }
        if (id == 0x32) { // S32: reply to a rejected action of the player container (0) or the open window.
            auto window = in.U8();
            auto action = in.U16();
            bool accepted = in.U8() != 0;
            if (!in.ok)
                return false;
            std::lock_guard lock(game.statusMutex);
            if (window != 0 && window != play.inventory.window)
                return true;
            const bool ours = window == play.inventory.window &&
                              std::ranges::find(pendingClicks, action) != pendingClicks.end();
            if (!accepted) {
                java::Writer ack;
                ack.U8(window);
                ack.U16(action);
                ack.U8(1);
                if (!game.javaPackets.Send(0x0f, ack))
                    return false;
                // A rejected click of ours is followed by S30 and the cursor S2F; the server
                // ignores further clicks until this reply. Other ids (for example latency
                // probes) only need the reply.
                if (ours) {
                    clicks.clear();
                    pendingClicks.clear();
                    awaitWindowSync = awaitCursorSync = true;
                    clickAt = std::chrono::steady_clock::now();
                }
            } else if (ours && std::erase(pendingClicks, action))
                clickAt = std::chrono::steady_clock::now();
            return true;
        }
        return true;
    }

    bool java::InventoryActions::Busy() const {
        std::lock_guard lock(game.statusMutex);
        return !pendingClicks.empty() || !clicks.empty() || awaitWindowSync || awaitCursorSync;
    }

    void java::InventoryActions::CreativeClone(int addr) {
        if (game.playerState.gameType == 1)
            Click(addr, 2, 3);
    }

    bool java::InventoryActions::SwapSlots(int a, int b) {
        if (b >= 0 && b < 9)
            return Click(a, b, 2);
        if (a >= 0 && a < 9)
            return Click(b, a, 2);
        return false;
    }

    perlin::session::FurnaceProgress java::InventoryActions::Furnace() const {
        std::lock_guard lock(game.statusMutex);
        perlin::session::FurnaceProgress out;
        if (game.javaPlay.inventory.kind != java::WindowKind::Furnace)
            return out;
        const auto& p = game.javaPlay.inventory.property;
        out.burn = p[1] > 0 ? std::clamp(float(p[0]) / p[1], 0.f, 1.f) : 0;
        out.cook = p[3] > 0 ? std::clamp(float(p[2]) / p[3], 0.f, 1.f) : 0;
        return out;
    }

    void java::InventoryActions::ClickSlot(int addr, bool right) {
        // GuiContainer: a second left click on the same slot within 250 ms while holding
        // a stack is sent as PICKUP_ALL (mode 6) instead of a normal click.
        const auto now = std::chrono::steady_clock::now();
        bool collect = false;
        {
            std::lock_guard lock(game.statusMutex);
            const int wire = WireSlotLocked(addr);
            collect = !right && addr == lastClickAddr && now - lastClickAt < std::chrono::milliseconds(250) &&
                      !java::Empty(game.javaPlay.inventory.cursor) && wire >= 0 &&
                      !game.javaPlay.inventory.CraftResult(wire);
        }
        if (collect) {
            lastClickAddr = -1;
            Click(addr, 0, 6);
            return;
        }
        lastClickAddr = right ? -1 : addr;
        lastClickAt = now;
        Click(addr, right ? 1 : 0, 0);
    }

    bool java::InventoryActions::SelectHotbarSlot(int slot) {
        if (slot < 0 || slot > 8)
            return false;
        // The next tick or interaction synchronizes the selected item with the server.
        std::lock_guard lock(game.statusMutex);
        game.inventory.selected = slot;
        return true;
    }

    void java::InventoryActions::HotbarKey(int addr, int hotbar) {
        if (hotbar >= 0 && hotbar <= 8)
            Click(addr, hotbar, 2);
    }

    void java::InventoryActions::SwapOffhand() {
        if (game.IsJava1122() || game.javaPlay.modern) {
            // CPacketPlayerDigging.SWAP_HELD_ITEMS, origin and DOWN. The server swaps stacks.
            game.javaPlayer.SendDigging(6, 0, 0, 0, 0);
        }
    }

    void java::InventoryActions::Spread(const std::vector<int>& slots, int mode) {
        {
            std::lock_guard lock(game.statusMutex);
            if (!game.inventoryWindow.open || closeWanted || awaitWindowSync || awaitCursorSync ||
                java::Empty(game.javaPlay.inventory.cursor))
                return;
            std::vector<int> wire;
            for (int addr : slots) {
                const int at = WireSlotLocked(addr);
                if (at >= 0 && game.javaPlay.inventory.At(at) && std::ranges::find(wire, at) == wire.end())
                    wire.push_back(at);
            }
            if (wire.empty() || clicks.size() + wire.size() + 2 > 128)
                return;
            const int button = mode == 1 ? 4 : 0;
            clicks.push_back({-999, button, 5});
            for (int at : wire)
                clicks.push_back({at, button + 1, 5});
            clicks.push_back({-999, button + 2, 5});
        }
        Pump();
    }

    bool java::InventoryActions::OpenMount() {
        if (!game.javaPlayer.RidingHorse())
            return false;
        java::Writer p;
        p.Var(static_cast<uint32_t>(game.motionState.runtimeId));
        p.Var(6);
        p.Var(0);
        return game.javaPackets.Send(0x0b, p);
    }

    bool java::InventoryActions::TakeServerClose() {
        std::lock_guard lock(game.statusMutex);
        return std::exchange(game.javaPlay.serverClosed, false);
    }

    void java::InventoryActions::CreativePlace(int address) {
        Click(address, 0, 0);
    }

    void java::InventoryActions::ShiftClick(int address) {
        Click(address, 0, 1);
    }

    void java::InventoryActions::DestroyCursor() {
        DropCursor(true);
    }

    void java::InventoryActions::DropCursor(bool whole) {
        Click(-999, whole ? 0 : 1, 0);
    }

    void java::InventoryActions::DropSlot(int address, bool whole) {
        Click(address, whole ? 1 : 0, 4);
    }

    bool java::InventoryActions::SendDropRequest(int slot, int count) {
        return Click(slot, count <= 0 ? 1 : 0, 4);
    }

    // These are Bedrock stack requests. Java screens send their own creative and recipe clicks.
    void java::InventoryActions::CreativeTake(uint32_t, int) {}

    void java::InventoryActions::SwapOffhand(int addr) {
        if (game.javaPlay.modern && addr != inventory::kOffhand)
            Click(addr, 40, 2);
    }

    bool java::InventoryActions::CloseRequestedLocked() const {
        return closeWanted;
    }
}
