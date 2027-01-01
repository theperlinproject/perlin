#include "client/systems/multiplayer/java/GameSession.hpp"
#include "client/systems/multiplayer/java/VersionActions.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "util/Log.hpp"
#include "world/item/Items.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iterator>
#include <optional>
#include <string_view>
#include <random>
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
        auto& slot =
            game.javaPlay.inventory.player[offhand && game.javaPlay.inventory.hasOffhand
                                               ? 45
                                               : 36 + std::clamp(game.Carried().inventory.selected, 0, 8)];
        if (java::Empty(slot))
            return;
        java::Count(slot, slot.count + delta);
        SyncInventory();
    }

    void java::InventoryActions::SetItemInUse(uint64_t object) {
        game.javaPlay.itemInUse = object;
    }

    bool java::InventoryActions::OwnInventoryOpen() const {
        return game.Carried().window.open && game.javaPlay.inventory.window == 0;
    }

    namespace {
        // ItemFood.getHealAmount. Fish depend on metadata.
        int HealAmount(int id, int damage) {
            switch (id) {
            case 392:
                return 1;
            case 349:
                return damage == 2 || damage == 3 ? 1 : 2;
            case 357:
            case 360:
            case 365:
            case 375:
            case 394:
            case 423:
                return 2;
            case 319:
            case 363:
            case 391:
            case 411:
                return 3;
            case 260:
            case 322:
            case 367:
                return 4;
            case 350:
                return damage == 1 ? 6 : damage == 2 || damage == 3 ? 1 : 5;
            case 297:
            case 393:
            case 412:
                return 5;
            case 282:
            case 366:
            case 396:
            case 424:
                return 6;
            case 320:
            case 364:
            case 400:
                return 8;
            case 413:
                return 10;
            default:
                return 0;
            }
        }
    }

    void java::InventoryActions::FinishItemUse() {
        const uint64_t object = std::exchange(game.javaPlay.itemInUse, 0);
        auto& inventory = game.javaPlay.inventory;
        auto& held = inventory.player[36 + std::clamp(game.Carried().inventory.selected, 0, 8)];
        if (!object || held.object != object || java::Empty(held))
            return;
        const int id = held.id;
        const bool creative = game.Player().instabuild;
        if (const int heal = HealAmount(id, held.damage)) {
            // Item.onItemUseFinish also feeds the local FoodStats, which gate sprinting and eating.
            auto& vitals = game.Player().vitals;
            vitals.hunger = std::min(vitals.hunger + static_cast<float>(heal), 20.0f);
            if (id == 282 || id == 413)
                held = java::MakeStack(281, 1, 0); // ItemSoup returns the bowl.
            else
                java::Count(held, held.count - 1);
        } else if ((id == 373 || id == 335) && !creative) {
            const int empty = id == 373 ? 374 : 325;
            java::Count(held, held.count - 1);
            if (java::Empty(held)) {
                held = java::MakeStack(empty, 1, 0);
            } else if (id == 373) {
                java::Slot bottle = java::MakeStack(empty, 1, 0);
                inventory.AddToPlayer(bottle, false);
            }
        }
        SyncInventory();
    }

    namespace {
        // Item.getMaxDamage for swords, tools, bows, shears, fishing rods and flint and steel.
        int MaxDamage(int id) {
            switch (id) {
            case 268:
            case 269:
            case 270:
            case 271:
            case 290:
                return 59;
            case 272:
            case 273:
            case 274:
            case 275:
            case 291:
                return 131;
            case 256:
            case 257:
            case 258:
            case 267:
            case 292:
                return 250;
            case 283:
            case 284:
            case 285:
            case 286:
            case 294:
                return 32;
            case 276:
            case 277:
            case 278:
            case 279:
            case 293:
                return 1561;
            case 261:
                return 384;
            case 359:
                return 238;
            case 346:
            case 259:
                return 64;
            default:
                return 0;
            }
        }
    }

    void java::InventoryActions::DamageHeld(int amount) {
        auto& held = game.javaPlay.inventory.player[36 + std::clamp(game.Carried().inventory.selected, 0, 8)];
        const int limit = java::Empty(held) ? 0 : MaxDamage(held.id);
        if (!limit || amount <= 0 || game.Player().instabuild)
            return;
        // EnchantmentDurability.negateDamage draws from the player's random generator.
        int unbreaking = 0;
        for (const auto& [id, level] : java::DescribeSlot(held).enchants)
            if (id == 34)
                unbreaking = level;
        if (unbreaking > 0) {
            static thread_local std::mt19937 random{std::random_device{}()};
            int kept = 0;
            for (int i = 0; i < amount; ++i)
                kept += std::uniform_int_distribution<int>(0, unbreaking)(random) == 0;
            amount = kept;
            if (!amount)
                return;
        }
        held.damage += amount;
        if (held.damage > limit) {
            held = {};
        } else if (held.encoded.size() > 4) {
            held.encoded[3] = static_cast<uint8_t>(held.damage >> 8);
            held.encoded[4] = static_cast<uint8_t>(held.damage);
        }
        SyncInventory();
    }

    void java::InventoryActions::ReleaseBow(int ticks) {
        const bool creative = game.Player().instabuild;
        const java::Slot bow = HeldStack();
        bool infinite = creative;
        for (const auto& [id, level] : java::DescribeSlot(bow).enchants)
            infinite = infinite || (id == 51 && level > 0);
        // InventoryPlayer.consumeInventoryItem searches the hotbar, then the main slots.
        const auto arrow = [&]() -> java::Slot* {
            auto& inventory = game.javaPlay.inventory;
            for (int i = 0; i < 36; ++i)
                if (auto& slot = inventory.player[i < 9 ? 36 + i : i]; slot.id == 262 && slot.count > 0)
                    return &slot;
            return nullptr;
        };
        float power = static_cast<float>(ticks) / 20.0f;
        power = (power * power + power * 2.0f) / 3.0f;
        if (static_cast<double>(power) < 0.1)
            return;
        auto* slot = arrow();
        if (!slot && !infinite)
            return;
        if (!infinite) {
            java::Count(*slot, slot->count - 1);
            SyncInventory();
        }
        DamageHeld(1);
    }

    java::Slot java::InventoryActions::HeldStack() const {
        return game.javaPlay.inventory.player[36 + std::clamp(game.Carried().inventory.selected, 0, 8)];
    }

    java::Slot java::InventoryActions::PlayerStack(int playerSlot) const {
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
        const auto raw = game.NetLevel().GetJavaBlock(x, y, z);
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
        if (!game.Entities().Find(target, e))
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
        auto& slots = game.Carried().inventory;

        const bool creative = game.GameType() == 1;
        const bool subtypes = HasSubtypes(item);
        std::optional<java::Slot> send;
        int sendSlot = 0;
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
            SyncInventory();
        } else
            return false;
        if (send)
            return SendCreativeSlot(sendSlot, *send);
        return true;
    }

    perlin::session::ItemStackInfo java::InventoryActions::DescribeItem(const java::Slot& item) {
        perlin::session::ItemStackInfo view;
        if (java::Empty(item))
            return view;
        const auto& rules = game.javaSession->Rules();
        view.name = rules.itemName(item);
        view.count = item.count;
        view.aux = item.damage;
        view.networkId = item.id;
        if (item.id == 355)
            view.aux = rules.bedColor.value_or(item.damage);
        if (item.id > 0 && item.id <= rules.lastBlockItem)
            view.blockRuntimeId = static_cast<uint32_t>(game.Palette().RuntimeId(
                game.javaWorld.ResolveBlock(static_cast<uint16_t>((item.id << 4) | (item.damage & 15)))));
        auto info = rules.describeItem(item);
        auto& details = info.display;
        view.nbtTags = info.tags;
        view.enchanted = info.enchanted;
        view.damage = info.damage;
        view.maxDamage = game.Rules().maxDurability(items::find(view.name));
        if (item.id == 358 && info.map >= 0)
            view.aux = info.map;

        view.customName = std::move(details.name);
        if (view.name == "minecraft:player_head")
            view.headTexture = std::move(details.headTexture);
        view.lore = std::move(details.lore);
        for (auto& stack : details.contents)
            view.contents.push_back({std::move(stack.id), stack.damage, stack.count, std::move(stack.name)});
        view.enchants = std::move(details.enchants);
        view.canDestroy = std::move(details.canDestroy);
        view.hasColor = details.color >= 0;
        view.color = details.color;
        view.trim = {std::string(WithoutMinecraft(details.trimMaterial)),
                     std::string(WithoutMinecraft(details.trimPattern))};
        return view;
    }

    void java::InventoryActions::KeepActorItem(uint64_t actor, int slot, const java::Slot& item) {
        if (perlin::session::ActorItems::Keep())
            game.ActorItems().Set(actor, slot, DescribeItem(item), java::TagOf(item));
    }

    void java::InventoryActions::SyncInventory() {
        auto& window = game.javaPlay.inventory;
        auto& panel = game.Carried().window;
        auto& slots = game.Carried().inventory;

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

    int java::InventoryActions::WireSlot(int addr) const {
        auto& window = game.javaPlay.inventory;
        auto& panel = game.Carried().window;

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

    bool java::InventoryActions::ClickWireSlot(int slot, int button, int mode) {
        if (game.javaPlay.inventory.kind == java::WindowKind::Lectern)
            return false;

        if (!game.Carried().window.open || closeWanted || awaitWindowSync || awaitCursorSync ||
            clicks.size() >= 128 || (slot != -999 && !game.javaPlay.inventory.At(slot)))
            return false;
        clicks.push_back({slot, button, mode});
        return true;
    }

    bool java::InventoryActions::Click(int addr, int button, int mode) {
        bool queued;
        queued = ClickWireSlot(addr == -999 ? -999 : WireSlot(addr), button, mode);
        if (queued)
            Pump();
        return queued;
    }

    void java::InventoryActions::ResetWindow() {
        auto& panel = game.Carried().window;
        auto& slots = game.Carried().inventory;

        game.javaPlay.inventory.Close();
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
        SyncInventory();
    }

    // Minecraft.runTick inventory key: C16 OPEN_INVENTORY_ACHIEVEMENT, then GuiInventory.
    // While riding a horse the key sends C0B OPEN_INVENTORY instead (OpenMountInventory).
    bool java::InventoryActions::Open() {
        if (game.javaPlay.inventory.window || game.Carried().window.open)
            return true;
        if (game.javaSession->Rules().reportsInventory && !game.javaPlayer.RidingHorse()) {
            // The tick reports the held slot before it reads the inventory key.
            game.javaPlayer.SyncHeldItem();
            java::Writer p;
            p.Var(2);
            game.javaPackets.Send(0x16, p);
        }
        game.Carried().window.open = true;
        game.javaPlay.serverClosed = false;
        return true;
    }

    bool java::InventoryActions::Close() {
        if (game.javaPlay.serverClosed) {
            game.javaPlay.serverClosed = false;
            return true;
        }
        if (!game.Carried().window.open)
            return true;
        closeWanted = true;
        Pump();
        return true;
    }

    bool java::InventoryActions::SendNumberedClick(const ClickRequest& click) {
        auto& window = game.javaPlay.inventory;
        const auto clicked = window.Click(click.slot, click.button, click.mode, game.Player().instabuild);
        const uint16_t action = static_cast<uint16_t>(window.action + 1);
        const auto packet = window.ClickPacket(click.slot, click.button, click.mode, clicked, action);
        if (!game.javaPackets.Send(0x0e, packet)) {
            clicks.clear();
            closeWanted = true;
            return false;
        }
        window.action = action;
        if (pendingClicks.empty())
            clickAt = std::chrono::steady_clock::now();
        pendingClicks.push_back(action);
        return true;
    }

    void java::InventoryActions::Pump() {
        auto& play = game.javaPlay;

        const bool waiting = awaitWindowSync || awaitCursorSync;
        const auto now = std::chrono::steady_clock::now();
        if ((waiting || !pendingClicks.empty()) && now - clickAt >= std::chrono::seconds(5)) {
            Log("java", "game.Carried().inventory confirmation timed out in window {}",
                play.inventory.window);
            clicks.clear();
            closeWanted = true;
        }
        // Vanilla sends close immediately and does not wait for a transaction round trip.
        if (closeWanted) {
            java::Writer p;
            p.U8(play.inventory.window);
            game.javaPackets.Send(0x0d, p);
            ResetWindow();
            return;
        }
        if (waiting)
            return;
        bool changed = false;
        while (!clicks.empty() && pendingClicks.size() < 32) {
            const auto click = clicks.front();
            clicks.pop_front();
            if ((this->*play.actions->sendClick)(click))
                changed = true;
        }
        if (changed) {
            if (play.inventory.window)
                game.javaScreens.WindowChanged();
            SyncInventory();
        }
    }

    bool java::InventoryActions::HandleWindowPacket(uint32_t id, java::Reader& in) {
        auto& panel = game.Carried().window;
        auto& screens = game.javaScreens;
        auto& play = game.javaPlay;
        const auto& rules = game.javaSession->Rules();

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
            auto spec = rules.window(type, count);
            auto kind = type.substr(type.find(':') == std::string::npos ? 0 : type.find(':') + 1);
            if (spec && horse >= 0) {
                entity::Entity e;
                if (!game.Entities().Find(static_cast<uint64_t>(horse), e) || e.type != "minecraft:horse")
                    spec.reset();
            }
            if (!spec)
                return true;
            ResetWindow();
            play.inventory.Open(window, *spec);
            screens.WindowOpened();
            panel.open = true;
            play.serverClosed = false;
            panel.workbenchOpen = spec->kind == java::WindowKind::Workbench;
            panel.workbenchJustOpened = panel.workbenchOpen;
            game.Carried().inventory.chestOpen = !panel.workbenchOpen;
            game.Carried().inventory.chestFitRows = true;
            game.Carried().inventory.chestSlots = panel.workbenchOpen ? 0 : spec->slots;
            game.Carried().inventory.chestTitle = std::move(title);
            game.Carried().inventory.furnaceKind = spec->kind == java::WindowKind::Furnace ? 0 : -1;
            panel.chestJustOpened = !panel.workbenchOpen;
            game.Carried().contents.type = std::move(kind);
            game.Carried().contents.block.reset();
            SyncInventory();
            return true;
        }
        // S2E: EntityPlayerSP.closeScreenAndDropStack ignores the window id and closes any screen.
        if (id == 0x2e) {
            in.U8();
            if (!in.ok)
                return false;
            const bool open = panel.open || play.inventory.window;
            ResetWindow();
            if (open)
                play.serverClosed = true;
            return true;
        }
        if (id == 0x2f) { // S2F: the window id is a signed byte.
            java::WindowSlot update;
            if (!rules.readSlot(in, update))
                return false;
            const auto window = update.window;
            const auto slot = update.slot;
            auto& item = update.item;
            if (window == play.inventory.window) {
                (window ? play.menuState : play.playerState) = update.revision;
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
                    screens.WindowChanged();
            }
            if (changed)
                SyncInventory();
            return true;
        }
        if (id == 0x30) { // S30: putStacksInSlots for the player container or the open window.
            java::WindowContents contents;
            if (!rules.readContents(in, contents))
                return false;
            const auto window = contents.window;
            auto& slots = contents.slots;

            if (window == play.inventory.window) {
                (window ? play.menuState : play.playerState) = contents.revision;
                if (contents.cursor)
                    play.inventory.cursor = std::move(*contents.cursor);
                play.state1201.book.ghost.clear();
            }

            if (window == 0) {
                const size_t n = std::min<size_t>(slots.size(), play.inventory.PlayerSize());
                for (size_t i = 0; i < n; ++i)
                    play.inventory.player[i] = std::move(slots[i]);

                if (play.inventory.window == 0)
                    awaitWindowSync = false;
                SyncInventory();
            } else if (window == play.inventory.window) {
                play.inventory.PutStacks(slots);
                screens.WindowChanged(true);
                awaitWindowSync = false;
                SyncInventory();
                if (!panel.workbenchOpen)
                    ++game.Carried().contents.serial;
            }
            return true;
        }
        if (id == 0x31) {
            auto window = in.U8();
            auto key = static_cast<int16_t>(in.U16());
            auto value = static_cast<int16_t>(in.U16());
            if (!in.ok)
                return false;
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
            if (window != 0 && window != play.inventory.window)
                return true;
            game.Carried().RecordReceipt(action, window, accepted, accepted ? 0 : 1);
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
        return !pendingClicks.empty() || !clicks.empty() || awaitWindowSync || awaitCursorSync;
    }

    void java::InventoryActions::CreativeClone(int addr) {
        if (game.Player().gameType == 1)
            Click(addr, 2, 3);
    }

    bool java::InventoryActions::SwapSlots(int a, int b) {
        if (b >= 0 && b < 9)
            return Click(a, b, 2);
        if (a >= 0 && a < 9)
            return Click(b, a, 2);
        return false;
    }

    void java::InventoryActions::SelectBeaconEffect(int button) {
        game.javaScreens.SelectBeaconEffect(button);
    }

    // These two close the screen themselves.
    bool java::InventoryActions::ConfirmBeacon() {
        game.javaScreens.ConfirmBeacon();
        return false;
    }

    bool java::InventoryActions::CancelBeacon() {
        game.javaScreens.CancelBeacon();
        return false;
    }

    perlin::session::FurnaceProgress java::InventoryActions::Furnace() const {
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
        const int wire = WireSlot(addr);
        collect = !right && addr == lastClickAddr && now - lastClickAt < std::chrono::milliseconds(250) &&
                  !java::Empty(game.javaPlay.inventory.cursor) && wire >= 0 &&
                  !game.javaPlay.inventory.CraftResult(wire);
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
        game.Carried().inventory.selected = slot;
        return true;
    }

    void java::InventoryActions::HotbarKey(int addr, int hotbar) {
        if (hotbar >= 0 && hotbar <= 8)
            Click(addr, hotbar, 2);
    }

    void java::InventoryActions::SwapOffhand() {
        if (game.javaPlay.inventory.hasOffhand) {
            // CPacketPlayerDigging.SWAP_HELD_ITEMS, origin and DOWN. The server swaps stacks.
            game.javaPlayer.SendDigging(6, 0, 0, 0, 0);
        }
    }

    void java::InventoryActions::Spread(const std::vector<int>& slots, int mode) {
        if (!game.Carried().window.open || closeWanted || awaitWindowSync || awaitCursorSync ||
            java::Empty(game.javaPlay.inventory.cursor))
            return;
        std::vector<int> wire;
        for (int addr : slots) {
            const int at = WireSlot(addr);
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
        Pump();
    }

    bool java::InventoryActions::OpenMount() {
        if (!game.javaPlayer.RidingHorse())
            return false;
        java::Writer p;
        p.Var(static_cast<uint32_t>(game.Movement().runtimeId));
        p.Var(6);
        p.Var(0);
        return game.javaPackets.Send(0x0b, p);
    }

    bool java::InventoryActions::TakeServerClose() {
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
        if (game.javaSession->Rules().swapsOffhandInWindows && addr != inventory::kOffhand)
            Click(addr, 40, 2);
    }

    bool java::InventoryActions::CloseRequested() const {
        return closeWanted;
    }
}
