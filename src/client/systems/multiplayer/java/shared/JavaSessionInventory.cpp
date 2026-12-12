#include "client/systems/multiplayer/GameSession.hpp"
#include "network/Java1122Registry.hpp"
#include "network/JavaChat.hpp"
#include "network/JavaLegacyBlocks.hpp"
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
    bool GameSession::SendJavaCreativeSlot(int slot, const java::Slot& item) {
        java::Writer p;
        p.U16(static_cast<uint16_t>(slot));
        java::WriteSlot(p, item);
        return SendJava(0x10, p);
    }
    void GameSession::JavaAdjustHeld(int delta, bool offhand) {
        std::lock_guard lock(statusMutex);
        auto& slot = javaInventory.player[offhand && javaInventory.hasOffhand ? 45 : 36 + std::clamp(inventory.selected, 0, 8)];
        if (java::Empty(slot))
            return;
        java::Count(slot, slot.count + delta);
        SyncJavaInventoryLocked();
    }
    java::Slot GameSession::JavaHeldStack() const {
        std::lock_guard lock(statusMutex);
        return javaInventory.player[36 + std::clamp(inventory.selected, 0, 8)];
    }
    java::Slot GameSession::JavaInventoryStack(int playerSlot) const {
        std::lock_guard lock(statusMutex);
        return playerSlot >= 0 && playerSlot < javaInventory.PlayerSize() ? javaInventory.player[playerSlot] : java::Slot{};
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
    bool GameSession::JavaPickBlock(int x, int y, int z) {
        const auto raw = netLevel.GetJavaBlock(x, y, z);
        if (!raw)
            return false;
        const auto picked = PickedItem(*raw);
        if (!picked)
            return false;
        return JavaPickItem(picked->first, picked->second);
    }
    bool GameSession::JavaPickEntity(uint64_t target) {
        if (GameType() != 1)
            return false;
        entity::Entity e;
        if (!entities.Find(target, e))
            return false;
        static constexpr std::pair<std::string_view, int> objects[] = {{"minecraft:painting", 321},
                                                                       {"minecraft:leash_knot", 420},
                                                                       {"minecraft:item_frame", 389},
                                                                       {"minecraft:boat", 333},
                                                                       {"minecraft:minecart", 328}};
        for (const auto& [type, item] : objects)
            if (e.type == type)
                return JavaPickItem(item == 328 && e.variant > 0 && e.variant <= 6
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
                return JavaPickItem(383, id);
        return false;
    }
    bool GameSession::JavaPickItem(int item, int damage) {
        const bool creative = GameType() == 1;
        const bool subtypes = HasSubtypes(item);
        std::optional<java::Slot> send;
        int sendSlot = 0;
        {
            std::lock_guard lock(statusMutex);
            auto matches = [&](const java::Slot& s) {
                return !java::Empty(s) && s.id == item && (!subtypes || s.damage == damage);
            };
            int found = -1;
            for (int i = 0; i < 36 && found < 0; ++i)
                if (matches(javaInventory.player[i < 9 ? 36 + i : i]))
                    found = i;
            if (found >= 0 && found < 9)
                inventory.selected = found;
            else if (creative) {
                for (int i = 0; i < 9; ++i)
                    if (java::Empty(javaInventory.player[36 + i])) {
                        inventory.selected = i;
                        break;
                    }
                const int count = found >= 0 ? javaInventory.player[found].count : 1;
                javaInventory.player[36 + inventory.selected] = java::MakeStack(item, count, damage);
                send = javaInventory.player[36 + inventory.selected];
                sendSlot = 36 + inventory.selected;
                SyncJavaInventoryLocked();
            } else
                return false;
        }
        if (send)
            return SendJavaCreativeSlot(sendSlot, *send);
        return true;
    }
    GameSession::ItemStackInfo GameSession::JavaItemView(const java::Slot& item) {
        ItemStackInfo view;
        if (java::Empty(item))
            return view;
        if (javaModern && item.id >= 4096)
            view.name = java::v763::ItemName(item.id - 4096);
        else
            view.name = IsJava1122() ? java::v1122::ItemName(item.id, item.damage) : java::ItemName(item.id, item.damage);

        view.count = item.count;
        view.aux = item.damage;
        view.damage = item.damage;
        view.networkId = item.id;
        if (item.id == 355 && !IsJava1122())
            view.aux = 14; // Java 1.8 beds are red; preserve wire slot metadata separately.
        if (item.id > 0 && item.id <= (IsJava1122() ? 255 : 197))
            view.blockRuntimeId = static_cast<uint32_t>(blockPalette.RuntimeId(
                JavaBlock(static_cast<uint16_t>((item.id << 4) | (item.damage & 15)))));
        java::SlotDetails details;
        if (javaModern) {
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
    void GameSession::SyncJavaInventoryLocked() {
        size_t index = 0;
        const java::Slot empty;
        auto sync = [&](ItemStackInfo& dst, const java::Slot& slot) {
            auto& cached = javaSlotViewCache[index++];
            if (!cached || *cached != slot) {
                dst = JavaItemView(slot);
                cached = slot;
            }
        };
        for (int i = 0; i < 9; i++)
            sync(inventory.hotbar[i], javaInventory.player[36 + i]);
        for (int i = 0; i < 27; i++)
            sync(inventory.main[i], javaInventory.player[9 + i]);
        for (int i = 0; i < 4; i++) {
            sync(inventory.armor[i], javaInventory.player[5 + i]);
            sync(inventory.craft[i], javaInventory.player[1 + i]);
        }
        sync(inventory.offhand, javaInventory.hasOffhand ? javaInventory.player[45] : empty);
        sync(inventory.cursor, javaInventory.cursor);
        sync(inventory.output, workbenchOpen && !javaInventory.container.empty() ? javaInventory.container[0]
                                                                                 : javaInventory.player[0]);
        for (int i = 0; i < 9; i++)
            sync(inventory.work[i], workbenchOpen && i + 1 < static_cast<int>(javaInventory.container.size())
                                        ? javaInventory.container[i + 1]
                                        : empty);
        for (int i = 0; i < 54; i++)
            sync(inventory.chest[i], !workbenchOpen && i < static_cast<int>(javaInventory.container.size())
                                         ? javaInventory.container[i]
                                         : empty);
    }
    int GameSession::JavaWireSlotLocked(int addr) const {
        if (addr >= 0 && addr < 9)
            return javaInventory.PlayerWire(36 + addr);
        if (addr >= 9 && addr < 36)
            return javaInventory.PlayerWire(addr);
        if (addr >= kInvArmor0 && addr < kInvArmor0 + 4)
            return javaInventory.PlayerWire(5 + addr - kInvArmor0);
        if (addr == kInvOffhand && javaInventory.hasOffhand)
            return javaInventory.PlayerWire(45);
        if (addr >= kInvCraft0 && addr < kInvOutput)
            return javaInventory.PlayerWire(1 + addr - kInvCraft0);
        if (addr == kInvOutput)
            return workbenchOpen ? 0 : javaInventory.PlayerWire(0);
        if (addr >= kInvWork0 && addr < kInvSlots && workbenchOpen)
            return 1 + addr - kInvWork0;
        if (addr >= kInvChest0 && addr < kInvTotal && !workbenchOpen && javaInventory.window &&
            addr - kInvChest0 < static_cast<int>(javaInventory.container.size()))
            return addr - kInvChest0;
        return -1;
    }
    bool GameSession::JavaClickLocked(int slot, int button, int mode) {
        if (javaInventory.kind == java::WindowKind::Lectern)
            return false;

        if (!inventoryOpen || javaCloseWanted || javaAwaitWindowSync || javaAwaitCursorSync ||
            javaClicks.size() >= 128 || (slot != -999 && !javaInventory.At(slot)))
            return false;
        javaClicks.push_back({slot, button, mode});
        return true;
    }
    bool GameSession::JavaClick(int addr, int button, int mode) {
        bool queued;
        {
            std::lock_guard lock(statusMutex);
            queued = JavaClickLocked(addr == -999 ? -999 : JavaWireSlotLocked(addr), button, mode);
        }
        if (queued)
            JavaInventoryPump();
        return queued;
    }
    void GameSession::ResetJavaWindowLocked() {
        javaInventory.Close();
        if (javaModern)
            javaPlay.book.ghost.clear();

        javaClicks.clear();
        javaPendingClicks.clear();
        javaAwaitWindowSync = javaAwaitCursorSync = false;
        javaCloseWanted = false;
        inventoryOpen = false;
        workbenchOpen = workbenchJustOpened = chestJustOpened = false;
        inventory.chestOpen = inventory.horseOpen = false;
        inventory.chestSlots = 0;
        inventory.furnaceKind = -1;
        chestWindow = -1;
        inventoryWindow = 0;
        inventoryWindowType = proto::WindowType::Inventory;
        for (int i = 0; i < 5; i++)
            javaInventory.player[i] = {};
        SyncJavaInventoryLocked();
    }
    // Minecraft.runTick inventory key: C16 OPEN_INVENTORY_ACHIEVEMENT, then GuiInventory.
    // While riding a horse the key sends C0B OPEN_INVENTORY instead (OpenMountInventory).
    bool GameSession::OpenJavaInventory() {
        {
            std::lock_guard lock(statusMutex);
            if (javaInventory.window || inventoryOpen)
                return true;
        }
        if (!JavaRidingHorse() && !IsJava1122() && !javaModern) {
            java::Writer p;
            p.Var(2);
            SendJava(0x16, p);
        }
        std::lock_guard lock(statusMutex);
        inventoryOpen = true;
        javaServerClosed = false;
        return true;
    }
    bool GameSession::CloseJavaInventory() {
        {
            std::lock_guard lock(statusMutex);
            if (javaServerClosed) {
                javaServerClosed = false;
                return true;
            }
            if (!inventoryOpen)
                return true;
            javaCloseWanted = true;
        }
        JavaInventoryPump();
        return true;
    }
    void GameSession::JavaInventoryPump() {
        std::lock_guard lock(statusMutex);
        const bool waiting = javaAwaitWindowSync || javaAwaitCursorSync;
        const auto now = std::chrono::steady_clock::now();
        if ((waiting || !javaPendingClicks.empty()) && now - javaClickAt >= std::chrono::seconds(5)) {
            Log("java", "inventory confirmation timed out in window {}", javaInventory.window);
            javaClicks.clear();
            javaCloseWanted = true;
        }
        // Vanilla sends close immediately and does not wait for a transaction round trip.
        if (javaCloseWanted) {
            java::Writer p;
            p.U8(javaInventory.window);
            SendJava(0x0d, p);
            ResetJavaWindowLocked();
            return;
        }
        if (waiting)
            return;
        bool changed = false;
        while (!javaClicks.empty() && javaPendingClicks.size() < 32) {
            const auto click = javaClicks.front();
            javaClicks.pop_front();
            if (javaModern) {
                auto predicted = javaInventory;
                if (click.mode == 2 && click.button == 40) {
                    if (!predicted.SwapOffhand(click.slot))
                        continue;
                } else {
                    predicted.Click(click.slot, click.button, click.mode, instabuild);
                }

                predicted.RefreshWorkstation(javaInventory);
                if (predicted.kind == java::WindowKind::Smithing && predicted.container.size() == 4 &&
                    predicted.container != javaInventory.container) {
                    const auto inputs = std::span<const java::Slot>(predicted.container).first(3);
                    std::span<const uint32_t> trimmable;
                    const auto items = javaPlay.tags.find("minecraft:item");
                    if (items != javaPlay.tags.end()) {
                        const auto armor = items->second.find("minecraft:trimmable_armor");
                        if (armor != items->second.end())
                            trimmable = armor->second;
                    }

                    predicted.container[3] = javaPlay.book.SmithingResult(inputs, javaTrims, trimmable);
                }

                java::Writer packet;
                packet.U8(javaInventory.window);
                packet.Var(javaInventory.window ? javaMenuState : javaPlayerState);
                packet.U16(click.slot);
                packet.U8(click.button);
                packet.Var(click.mode);

                std::vector<int> changes;
                for (int i = 0; i < predicted.Size(); ++i) {
                    if (*predicted.At(i) != *javaInventory.At(i))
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

                if (!JavaTransport()->Send(0x0b, packet.bytes))
                    return;

                javaInventory = std::move(predicted);
                if (click.slot >= 0 && click.slot <= (javaInventory.window ? 9 : 4))
                    javaPlay.book.ghost.clear();
                changed = true;
                continue;
            }

            auto clicked = javaInventory.Click(click.slot, click.button, click.mode, instabuild);
            const uint16_t action = static_cast<uint16_t>(javaInventory.action + 1);
            auto p = javaInventory.ClickPacket(click.slot, click.button, click.mode, clicked, action);
            if (!SendJava(0x0e, p)) {
                javaClicks.clear();
                javaCloseWanted = true;
                break;
            }
            javaInventory.action = action;
            if (javaPendingClicks.empty())
                javaClickAt = now;
            javaPendingClicks.push_back(action);
            changed = true;
        }
        if (changed) {
            if (javaInventory.window)
                JavaWindowChangedLocked();
            SyncJavaInventoryLocked();
        }
    }
    bool GameSession::JavaWindowPacket(uint32_t id, java::Reader& in) {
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
            auto spec = java::DescribeWindow(type, count, javaModern || IsJava1122());
            if (javaModern) {
                if (const auto* menu = java::WorkstationFor(type))
                    spec = java::WindowSpec{menu->kind, menu->slots};
            }

            if (spec && horse >= 0) {
                entity::Entity e;
                if (!entities.Find(static_cast<uint64_t>(horse), e) || e.type != "minecraft:horse")
                    spec.reset();
            }
            if (!spec)
                return true;
            std::lock_guard lock(statusMutex);
            ResetJavaWindowLocked();
            javaInventory.Open(window, *spec);
            JavaWindowOpenedLocked();
            inventoryOpen = true;
            javaServerClosed = false;
            inventoryWindow = window;
            workbenchOpen = spec->kind == java::WindowKind::Workbench;
            workbenchJustOpened = workbenchOpen;
            inventory.chestOpen = !workbenchOpen;
            inventory.chestFitRows = true;
            inventory.chestSlots = workbenchOpen ? 0 : spec->slots;
            inventory.chestTitle = std::move(title);
            inventory.furnaceKind = spec->kind == java::WindowKind::Furnace ? 0 : -1;
            chestWindow = workbenchOpen ? -1 : window;
            chestJustOpened = !workbenchOpen;
            inventoryWindowType = workbenchOpen                ? proto::WindowType::Workbench
                                  : inventory.furnaceKind >= 0 ? proto::WindowType::Furnace
                                                               : proto::WindowType::Container;
            SyncJavaInventoryLocked();
            return true;
        }
        // S2E: EntityPlayerSP.closeScreenAndDropStack ignores the window id and closes any screen.
        if (id == 0x2e) {
            in.U8();
            if (!in.ok)
                return false;
            std::lock_guard lock(statusMutex);
            const bool open = inventoryOpen || javaInventory.window;
            ResetJavaWindowLocked();
            if (open)
                javaServerClosed = true;
            return true;
        }
        if (id == 0x2f) { // S2F: the window id is a signed byte.
            const int window = static_cast<int8_t>(in.U8());
            const auto revision = javaModern ? in.Var() : 0;
            const int slot = static_cast<int16_t>(in.U16());
            java::Slot item;
            if (!(javaModern ? java::v763::ReadItem(in, item) : java::ReadSlot(in, item)))
                return false;
            std::lock_guard lock(statusMutex);
            if (javaModern && window == javaInventory.window) {
                (window ? javaMenuState : javaPlayerState) = revision;
                if (slot >= 0 && slot <= (window ? 9 : 4))
                    javaPlay.book.ghost.clear();
            }

            bool changed = false;
            if ((javaModern && (window == -2 || window == 0)) || (window == -2 && IsJava1122())) {
                changed = javaInventory.Set(window, slot, std::move(item));
            } else if (window == -1) {
                javaInventory.cursor = std::move(item);
                javaAwaitCursorSync = false;
                changed = true;
            } else if (window == 0 && slot >= 36 && slot < javaInventory.PlayerSize()) {
                javaInventory.player[slot] = std::move(item);
                changed = true;
            } else if (window == javaInventory.window) {
                if (auto* target = javaInventory.window
                                       ? javaInventory.At(slot)
                                       : (slot >= 0 && slot < javaInventory.PlayerSize() ? &javaInventory.player[slot] : nullptr)) {
                    *target = std::move(item);
                    changed = true;
                }
                if (changed && javaInventory.window)
                    JavaWindowChangedLocked();
            }
            if (changed)
                SyncJavaInventoryLocked();
            return true;
        }
        if (id == 0x30) { // S30: putStacksInSlots for the player container or the open window.
            uint8_t window = in.U8();
            const auto revision = javaModern ? in.Var() : 0;
            const auto count = javaModern ? in.Var() : in.U16();
            if (count > 1024 || count > in.Remaining() / (javaModern ? 1 : 2))
                return false;
            std::vector<java::Slot> slots(count);
            for (auto& item : slots)
                if (!(javaModern ? java::v763::ReadItem(in, item) : java::ReadSlot(in, item)))
                    return false;
            java::Slot cursor;
            if (javaModern && !java::v763::ReadItem(in, cursor))
                return false;

            std::lock_guard lock(statusMutex);
            if (javaModern && window == javaInventory.window) {
                (window ? javaMenuState : javaPlayerState) = revision;
                javaInventory.cursor = std::move(cursor);
                javaPlay.book.ghost.clear();
            }

            if (window == 0) {
                if (javaModern) {
                    if (!javaInventory.SetAll(0, std::move(slots)))
                        return false;
                } else {
                    const size_t n = std::min<size_t>(slots.size(), javaInventory.PlayerSize());
                    for (size_t i = 0; i < n; ++i)
                        javaInventory.player[i] = std::move(slots[i]);
                }

                if (javaInventory.window == 0)
                    javaAwaitWindowSync = false;
                SyncJavaInventoryLocked();
            } else if (window == javaInventory.window) {
                javaInventory.PutStacks(slots);
                JavaWindowChangedLocked(true);
                javaAwaitWindowSync = false;
                SyncJavaInventoryLocked();
            }
            return true;
        }
        if (id == 0x31) {
            auto window = in.U8();
            auto key = static_cast<int16_t>(in.U16());
            auto value = static_cast<int16_t>(in.U16());
            if (!in.ok)
                return false;
            std::lock_guard lock(statusMutex);
            if (window == javaInventory.window && key >= 0 &&
                key < static_cast<int>(std::size(javaInventory.property)))
                javaInventory.property[key] = value;
            return true;
        }
        if (id == 0x32) { // S32: reply to a rejected action of the player container (0) or the open window.
            auto window = in.U8();
            auto action = in.U16();
            bool accepted = in.U8() != 0;
            if (!in.ok)
                return false;
            std::lock_guard lock(statusMutex);
            if (window != 0 && window != javaInventory.window)
                return true;
            const bool ours = window == javaInventory.window &&
                              std::ranges::find(javaPendingClicks, action) != javaPendingClicks.end();
            if (!accepted) {
                java::Writer ack;
                ack.U8(window);
                ack.U16(action);
                ack.U8(1);
                if (!SendJava(0x0f, ack))
                    return false;
                // A rejected click of ours is followed by S30 and the cursor S2F; the server
                // ignores further clicks until this reply. Other ids (for example latency
                // probes) only need the reply.
                if (ours) {
                    javaClicks.clear();
                    javaPendingClicks.clear();
                    javaAwaitWindowSync = javaAwaitCursorSync = true;
                    javaClickAt = std::chrono::steady_clock::now();
                }
            } else if (ours && std::erase(javaPendingClicks, action))
                javaClickAt = std::chrono::steady_clock::now();
            return true;
        }
        return true;
    }
}
