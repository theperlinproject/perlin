#include "network/java/1.12.2/Java1122Registry.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaCreative.hpp"
#include "network/java/1.8.9/JavaCreative189.hpp"
#include "network/java/JavaWindows.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <memory>
#include <map>
#include <cctype>

namespace perlin {
    java::Screens::Screens(GameSession& owner) : game(owner) {}

    // Installed by S2D: Slot.canTakeStack of the anvil output and the client-side effects of
    // taking an anvil or villager result.
    void java::Screens::WindowOpenedLocked() {
        anvil = {};
        tradeIndex = 0;
        tradeUsed = -1;
        trades.clear();
        windowSeen = {};
        beaconBuilt = false;
        game.javaPlay.inventory.acceptsInput = [this](int slot, const java::Slot& stack) {
            return java::v763::AcceptsMenuItem(game.javaPlay.inventory.kind, slot, stack,
                                               game.javaPlay.state1201.book);
        };

        game.javaPlay.inventory.canTake = [this](int slot) {
            if (game.javaPlay.inventory.kind != java::WindowKind::Anvil || slot != 2)
                return true;
            const int cost = game.javaPlay.inventory.property[0];
            return (game.playerState.instabuild || game.playerState.vitals.level >= cost) && cost > 0 &&
                   !java::Empty(game.javaPlay.inventory.container[2]);
        };
        game.javaPlay.inventory.pickupHook = [this](int slot, const java::Slot&) {
            auto& c = game.javaPlay.inventory.container;
            if (game.javaPlay.inventory.kind == java::WindowKind::Anvil && slot == 2) {
                // ContainerRepair's output slot: the level cost, then both inputs (the material
                // count is only known to the server, which resends slot 1).
                if (!game.playerState.instabuild)
                    game.playerState.vitals.level =
                        std::max(0, game.playerState.vitals.level - game.javaPlay.inventory.property[0]);
                c[0] = {};
                c[1] = {};
                game.javaPlay.inventory.property[0] = 0;
            } else if (game.javaPlay.inventory.kind == java::WindowKind::Villager && slot == 2 &&
                       tradeUsed >= 0 && tradeUsed < static_cast<int>(trades.size())) {
                auto& r = trades[static_cast<size_t>(tradeUsed)];
                if (java::DoTrade(r, c[0], c[1]) || java::DoTrade(r, c[1], c[0]))
                    ++r.uses; // NpcMerchant.useRecipe
            }
        };
    }

    // Container slot changes on the client: InventoryMerchant.resetRecipeAndSlots,
    // ContainerEnchantment.onCraftMatrixChanged, and GuiRepair.sendSlotContents through
    // ContainerRepair.detectAndSendChanges. `serverResult` is set by S30, whose result slot
    // value is applied after the inputs.
    void java::Screens::WindowChangedLocked(bool serverResult) {
        auto& window = game.javaPlay.inventory;

        auto& contents = window.container;
        if (contents.size() < 2)
            return;
        const bool inputs = contents[0] != windowSeen[0] || contents[1] != windowSeen[1];
        switch (window.kind) {
        case java::WindowKind::Villager:
            if (inputs && !serverResult && contents.size() >= 3)
                contents[2] = java::MerchantResult(trades, contents[0], contents[1], tradeIndex, tradeUsed);
            else if (inputs) {
                int used = -1;
                java::MerchantResult(trades, contents[0], contents[1], tradeIndex, used);
                tradeUsed = used;
            }
            break;
        case java::WindowKind::Enchanting:
            if (inputs)
                java::ClearEnchantOffers(window);
            break;
        case java::WindowKind::Anvil:
            if (contents[0] != anvil.last) {
                anvil.last = contents[0];
                const bool has = !java::Empty(contents[0]);
                const auto details = has ? java::DescribeSlot(contents[0]) : java::SlotDetails{};
                anvil.customName = has && !details.name.empty();
                if (!has)
                    anvil.shown.clear();
                else
                    anvil.shown = anvil.customName ? details.name : DisplayName(contents[0]);
                anvil.text = anvil.shown;
                anvil.enabled = has;
                if (has)
                    SendAnvilNameLocked();
            }
            break;
        default:
            break;
        }
        windowSeen[0] = contents[0];
        windowSeen[1] = contents[1];
    }

    void java::Screens::SendAnvilNameLocked() {
        java::Writer p;
        p.String("MC|ItemName");
        java::Writer body;
        body.String(java::AnvilPayloadName(anvil, game.javaPlay.inventory.container.size() > 0 &&
                                                      !java::Empty(game.javaPlay.inventory.container[0])));
        p.Raw(body.bytes);
        game.javaPackets.Send(0x17, p);
    }

    std::string java::Screens::DisplayName(const java::Slot& s) const {
        if (const char* name = java::creative189::DisplayName(s.id, java::Damageable(s.id) ? 0 : s.damage))
            return name;
        return ItemName(s);
    }

    std::string java::Screens::ItemName(const java::Slot& s) const {
        return game.IsJava1122() ? java::v1122::ItemName(s.id, s.damage) : java::ItemName(s.id, s.damage);
    }

    perlin::session::JavaScreenView java::Screens::Snapshot() const {
        auto& items = game.javaInventory;
        auto& player = game.playerState;

        std::lock_guard lock(game.statusMutex);
        perlin::session::JavaScreenView v;
        const auto& inv = game.javaPlay.inventory;
        v.kind = static_cast<int>(inv.kind);
        v.window = inv.window;
        if (java::WorkstationFor(inv.kind)) {
            const auto mode = player.gameType.load();
            v.controls = java::v763::ReadMenuControls(inv, game.javaPlay.state1201.book,
                                                      game.javaPlay.state1201.tags, mode == 0 || mode == 1);
        }

        std::copy(std::begin(inv.property), std::end(inv.property), v.property.begin());
        v.xpLevel = player.vitals.level;
        v.creative = player.instabuild;
        if (inv.kind == java::WindowKind::Enchanting)
            for (int k = 0; k < 3; ++k)
                v.enchantOk[static_cast<size_t>(k)] =
                    java::CanEnchant(inv, k, player.vitals.level, player.instabuild);
        if (inv.kind == java::WindowKind::Anvil) {
            v.anvilText = anvil.text;
            v.anvilEnabled = anvil.enabled;
            v.anvilFocused = anvil.focused;
            v.anvilCost = inv.property[0];
            v.anvilHasOutput = inv.container.size() > 2 && !java::Empty(inv.container[2]);
            v.anvilCanTake = inv.canTake ? inv.canTake(2) : true;
        }
        if (inv.kind == java::WindowKind::Beacon) {
            v.beacon = java::BeaconButtons(inv.property[0], inv.property[1], inv.property[2]);
            v.beaconConfirm = !inv.container.empty() && !java::Empty(inv.container[0]) && inv.property[1] > 0;
        }
        if (inv.kind == java::WindowKind::Villager) {
            for (const auto& t : trades) {
                perlin::session::JavaTradeView tv;
                tv.buy = items.DescribeItem(t.buy);
                tv.sell = items.DescribeItem(t.sell);
                if (t.hasSecond)
                    tv.second = items.DescribeItem(t.second);
                tv.hasSecond = t.hasSecond;
                tv.disabled = t.Disabled();
                v.trades.push_back(std::move(tv));
            }
            v.tradeIndex = tradeIndex;
        }
        if (inv.kind == java::WindowKind::Horse) {
            v.horseArmor = inv.horseArmor;
            v.horseChest = static_cast<int>(inv.container.size()) > 2;
        }
        return v;
    }

    // GuiEnchantment.mouseClicked: ContainerEnchantment.enchantItem, then C11.
    void java::Screens::Enchant(int option) {
        std::lock_guard lock(game.statusMutex);
        if (!java::CanEnchant(game.javaPlay.inventory, option, game.playerState.vitals.level,
                              game.playerState.instabuild))
            return;
        java::Writer p;
        p.U8(game.javaPlay.inventory.window);
        p.U8(static_cast<uint8_t>(option));
        game.javaPackets.Send(0x11, p);
    }

    void java::Screens::SetAnvilFocus(bool focused) {
        std::lock_guard lock(game.statusMutex);
        anvil.focused = focused;
    }

    // GuiRepair.keyTyped: a key the focused field handled renames (GuiTextField writes only
    // while enabled).
    void java::Screens::EditAnvilName(const std::string& text) {
        std::lock_guard lock(game.statusMutex);
        if (game.javaPlay.inventory.kind != java::WindowKind::Anvil || !anvil.focused)
            return;
        if (anvil.enabled) {
            std::u16string units = java::Utf16(java::FilterTyped(text, java::AnvilName::kMax));
            anvil.text = java::Utf8(units);
        }
        SendAnvilNameLocked();
    }

    // GuiBeacon.actionPerformed for a power button: the local field changes and the
    // buttons are rebuilt.
    void java::Screens::SelectBeaconEffect(int id) {
        auto& window = game.javaPlay.inventory;

        std::lock_guard lock(game.statusMutex);
        if (window.kind != java::WindowKind::Beacon)
            return;
        const auto& properties = window.property;
        const auto buttons = java::BeaconButtons(properties[0], properties[1], properties[2]);
        for (const auto& button : buttons) {
            if (button.id != id || !button.enabled || button.selected)
                continue;
            if (button.tier < 3)
                window.property[1] = button.effect;
            else
                window.property[2] = button.effect;
            return;
        }
    }

    // The confirm and cancel buttons close the screen with displayGuiScreen(null): no C0D.
    void java::Screens::ConfirmBeacon() {
        auto& play = game.javaPlay;

        std::lock_guard lock(game.statusMutex);
        if (play.inventory.kind != java::WindowKind::Beacon)
            return;
        if (play.inventory.container.empty() || java::Empty(play.inventory.container[0]) ||
            play.inventory.property[1] <= 0)
            return;
        java::Writer p;
        p.String("MC|Beacon");
        p.Raw(java::BeaconPayload(play.inventory.property[1], play.inventory.property[2]));
        game.javaPackets.Send(0x17, p);
        game.javaInventory.ResetWindowLocked();
        play.serverClosed = true;
    }

    void java::Screens::CancelBeacon() {
        std::lock_guard lock(game.statusMutex);
        if (game.javaPlay.inventory.kind != java::WindowKind::Beacon)
            return;
        game.javaInventory.ResetWindowLocked();
        game.javaPlay.serverClosed = true;
    }

    // GuiMerchant.actionPerformed: next / previous recipe, then MC|TrSel.
    void java::Screens::ChangeTrade(int delta) {
        std::lock_guard lock(game.statusMutex);
        if (game.javaPlay.inventory.kind != java::WindowKind::Villager)
            return;
        const int size = static_cast<int>(trades.size());
        if (delta > 0) {
            if (tradeIndex >= size - 1)
                return;
            ++tradeIndex;
            if (tradeIndex >= size)
                tradeIndex = size - 1;
        } else {
            if (tradeIndex <= 0)
                return;
            --tradeIndex;
            if (tradeIndex < 0)
                tradeIndex = 0;
        }
        auto& contents = game.javaPlay.inventory.container;
        if (contents.size() >= 3)
            contents[2] = java::MerchantResult(trades, contents[0], contents[1], tradeIndex, tradeUsed);
        java::Writer p;
        p.String("MC|TrSel");
        p.Raw(java::TradeSelectPayload(tradeIndex));
        game.javaPackets.Send(0x17, p);
        game.javaInventory.SyncInventoryLocked();
    }

    // S3F channels with a vanilla consumer besides the brand.
    bool java::Screens::HandleCustomPayload(const std::string& channel, java::Reader& in) {
        if (channel == "MC|TrList") {
            const int window = static_cast<int32_t>(in.U32());
            std::vector<java::Trade> trades;
            if (!java::ReadTrades(in, trades)) {
                Log("java", "Couldn't load trade info");
                return true;
            }
            std::lock_guard lock(game.statusMutex);
            if (game.javaPlay.inventory.kind == java::WindowKind::Villager &&
                window == game.javaPlay.inventory.window)
                trades = std::move(trades);
            return true;
        }
        if (channel == "MC|BOpen") {
            in.Raw(in.Remaining());
            if (game.javaInventory.HeldStack().id == 387)
                game.OpenHeldBook();
            return true;
        }
        return true;
    }

    const std::vector<java::Slot>& java::Screens::CreativeStacks(int tab) {
        tab = std::clamp(tab, 0, 11);
        auto& list = game.javaPlay.creativeTabs[static_cast<size_t>(tab)];
        if (list.empty())
            list = java::BuildCreativeTab(
                tab, game.javaPlay.inventory.hasOffhand ? game.javaPlay.inventory.shieldId : -1);

        return list;
    }

    java::Slot java::Screens::CatalogSlot(int index) {
        const auto& e = java::creative189::kEntries[index];
        if (e.ench == 255)
            return java::EncodeSlot(e.id, 1, e.meta, nullptr);
        java::Nbt tag = java::Nbt::MakeCompound(), list = java::Nbt::MakeList(java::Nbt::Compound),
                  one = java::Nbt::MakeCompound();
        one.Set("lvl", java::Nbt::MakeShort(e.level));
        one.Set("id", java::Nbt::MakeShort(e.ench));
        list.list.push_back(std::move(one));
        tag.Set("StoredEnchantments", std::move(list));
        return java::EncodeSlot(e.id, 1, e.meta, &tag);
    }

    std::vector<perlin::session::ItemStackInfo> java::Screens::CreativeItems(int tab) {
        std::vector<perlin::session::ItemStackInfo> out;
        for (const auto& s : CreativeStacks(tab))
            out.push_back(game.javaInventory.DescribeItem(s));
        return out;
    }

    perlin::session::ItemStackInfo java::Screens::CreativeIcon(int tab) {
        const auto& e = java::creative189::kTabs[std::clamp(tab, 0, 11)].icon;
        return game.javaInventory.DescribeItem(java::EncodeSlot(e.id, 1, e.meta, nullptr));
    }

    // Container.detectAndSendChanges on the player container with CreativeCrafting listening:
    // C10 for every slot that differs from the container's own copy.
    void java::Screens::SyncCreativeLocked() {
        for (int i = 0; i < game.javaPlay.inventory.PlayerSize(); ++i) {
            const auto& now = game.javaPlay.inventory.player[static_cast<size_t>(i)];
            auto& seen = game.javaPlay.creativeSnapshot[static_cast<size_t>(i)];
            const bool same = (java::Empty(now) && java::Empty(seen)) || now == seen;
            if (same)
                continue;
            seen = now;
            if (game.playerState.gameType == 1)
                SendCreativeSlotRaw(i, now);
        }
    }

    bool java::Screens::SendCreativeSlotRaw(int slot, const java::Slot& item) {
        java::Writer p;
        p.U16(static_cast<uint16_t>(slot));
        java::WriteSlot(p, item);
        return game.javaPackets.Send(0x10, p);
    }

    // PlayerControllerMP.sendPacketDropItem.
    void java::Screens::DropCreativeLocked(const java::Slot& stack) {
        if (game.playerState.gameType == 1 && !java::Empty(stack))
            SendCreativeSlotRaw(-1, stack);
    }

    void java::Screens::OpenCreative() {
        std::lock_guard lock(game.statusMutex);
        if (game.playerState.gameType != 1)
            return;
        SyncCreativeLocked(); // onCraftGuiOpened
    }

    // GuiContainerCreative.handleMouseClick. `target`: 0 empty panel (slot -1), 1 outside
    // (-999), 2 tab item (index in the tab list), 3 hotbar slot of an item tab (0..8),
    // 4 player container slot of the inventory tab (0..44), 5 the destroy slot.
    void java::Screens::ClickCreative(int tab, int target, int index, int button, int clickType) {
        auto& window = game.javaPlay.inventory;

        std::lock_guard lock(game.statusMutex);
        if (game.playerState.gameType != 1)
            return;
        if (target == 4 && (index < 0 || index >= window.PlayerSize()))
            return;

        const bool inventoryTab = tab == 11;
        const bool shift = clickType == 1;
        const int slotId = target == 1 ? -999 : target == 0 ? -1 : index;
        if (slotId == -999 && clickType == 0)
            clickType = 4;
        auto& cursor = window.cursor;
        const bool hasSlot = target >= 2;
        if (!hasSlot && !inventoryTab && clickType != 5) {
            if (!java::Empty(cursor)) {
                if (button == 0) {
                    DropCreativeLocked(cursor);
                    cursor = {};
                }
                if (button == 1) {
                    DropCreativeLocked(java::WithCount(cursor, 1));
                    java::Count(cursor, cursor.count - 1);
                    if (cursor.count <= 0)
                        cursor = {};
                }
            }
        } else if (target == 5 && shift) {
            for (int j = 0; j < window.PlayerSize(); ++j)
                SendCreativeSlotRaw(j, {});
        } else if (inventoryTab) {
            if (target == 5)
                cursor = {};
            else if (clickType == 4 && target == 4 &&
                     !java::Empty(window.player[static_cast<size_t>(index)])) {
                auto& s = window.player[static_cast<size_t>(index)];
                const int n = std::min(s.count, button == 0 ? 1 : java::StackLimit(s.id));
                const java::Slot taken = java::WithCount(s, n);
                java::Count(s, s.count - n);
                if (s.count <= 0)
                    s = {};
                DropCreativeLocked(taken);
            } else if (clickType == 4 && !java::Empty(cursor)) {
                DropCreativeLocked(cursor);
                cursor = {};
            } else {
                window.Click(hasSlot ? index : slotId, button, clickType, true);
                SyncCreativeLocked();
            }
        } else if (clickType != 5 && target == 2) {
            const auto& list = CreativeStacks(tab);
            const java::Slot s = index >= 0 && index < static_cast<int>(list.size())
                                     ? list[static_cast<size_t>(index)]
                                     : java::Slot{};
            const int max = java::Empty(s) ? 64 : java::StackLimit(s.id);
            if (clickType == 2) {
                if (!java::Empty(s) && button >= 0 && button < 9) {
                    window.player[static_cast<size_t>(36 + button)] = java::WithCount(s, max);
                    SyncCreativeLocked();
                }
            } else if (clickType == 3) {
                if (java::Empty(cursor) && !java::Empty(s))
                    cursor = java::WithCount(s, max);
            } else if (clickType == 4) {
                if (!java::Empty(s))
                    DropCreativeLocked(java::WithCount(s, button == 0 ? 1 : max));
            } else if (!java::Empty(cursor) && !java::Empty(s) && cursor.id == s.id &&
                       cursor.damage == s.damage) {
                const int cmax = java::StackLimit(cursor.id);
                if (button == 0) {
                    if (shift)
                        java::Count(cursor, cmax);
                    else if (cursor.count < cmax)
                        java::Count(cursor, cursor.count + 1);
                } else if (cursor.count <= 1)
                    cursor = {};
                else
                    java::Count(cursor, cursor.count - 1);
            } else if (!java::Empty(s) && java::Empty(cursor)) {
                cursor = s;
                if (shift)
                    java::Count(cursor, max);
            } else
                cursor = {};
        } else {
            // ContainerCreative.slotClick: 45 tab slots, then the hotbar.
            java::Inventory menu;
            menu.Open(255, {java::WindowKind::Creative, 45});
            menu.player = window.player;
            menu.cursor = cursor;
            menu.dragEvent = creativeDrag.first;
            menu.dragMode = creativeDrag.second;
            menu.dragSlots = creativeDragSlots;
            const int wire = target == 3 ? 45 + 27 + index : slotId; // hotbar follows the 27 main slots
            menu.Click(wire, button, clickType, true);
            creativeDrag = {menu.dragEvent, menu.dragMode};
            creativeDragSlots = menu.dragSlots;
            for (int k = 0; k < 9; ++k)
                window.player[static_cast<size_t>(36 + k)] = menu.player[static_cast<size_t>(36 + k)];
            cursor = menu.cursor;
            if (clickType == 5 && (button & 3) == 2) {
                for (int j = 0; j < 9; ++j)
                    SendCreativeSlotRaw(36 + j, window.player[static_cast<size_t>(36 + j)]);
            } else if (target == 3) {
                SendCreativeSlotRaw(36 + index, window.player[static_cast<size_t>(36 + index)]);
            }
        }
        game.javaInventory.SyncInventoryLocked();
    }

    // GuiContainer.mouseReleased for a drag across slots: the -999/slots/-999 sequence.
    void java::Screens::DragCreative(int tab, const std::vector<int>& slots, int button) {
        const int limit = button == 3 ? 2 : button == 2 ? 1 : 0; // 1 left, 2 right, 3 middle
        const bool inventoryTab = tab == 11;
        const int target = inventoryTab ? 4 : 3;
        ClickCreative(tab, 1, 0, (limit & 3) << 2, 5);
        for (int s : slots)
            ClickCreative(tab, target, s, 1 | (limit & 3) << 2, 5);
        ClickCreative(tab, 1, 0, 2 | (limit & 3) << 2, 5);
    }

    void java::Screens::SetOffersLocked(std::vector<java::Trade> offers) {
        trades = std::move(offers);
    }

    void java::Screens::MenuButton(uint8_t window, int button, std::string_view choice) {
        std::lock_guard lock(game.statusMutex);
        if (!game.javaPlay.modern || !game.inventoryWindow.open ||
            game.javaInventory.CloseRequestedLocked() || game.javaPlay.inventory.window != window)
            return;

        const auto mode = game.playerState.gameType.load();
        const auto controls =
            java::v763::ReadMenuControls(game.javaPlay.inventory, game.javaPlay.state1201.book,
                                         game.javaPlay.state1201.tags, mode == 0 || mode == 1);
        java::Writer packet;
        if (!java::v763::WriteMenuButton(packet, game.javaPlay.inventory, controls, button, choice) ||
            !game.javaPackets.Send(0x11, packet))
            return;

        java::v763::SelectMenuChoice(game.javaPlay.inventory, game.javaPlay.state1201.book, button, choice);
        game.javaInventory.SyncInventoryLocked();
    }
}
