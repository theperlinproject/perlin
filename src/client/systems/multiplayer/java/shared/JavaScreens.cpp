#include "network/Java1122Registry.hpp"
// Java 1.8.9 screens that the reference client drives itself: enchanting, anvil, beacon and
// villager containers, the creative inventory (C10 instead of window clicks), books, command
// blocks, the spectator teleport menu and server resource packs (S48 / C19).
#include "client/systems/multiplayer/GameSession.hpp"
#include "network/Http.hpp"
#include "network/JavaChat.hpp"
#include "network/JavaCreative189.hpp"
#include "network/JavaWindows.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <memory>
#include <map>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <thread>

namespace perlin {
    namespace fs = std::filesystem;
    namespace {
        constexpr uint32_t kJavaFormBase = 0xE0000000u;
        std::string LowerAscii(std::string s) {
            for (char& c : s)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }
        // Java's UUID.compareTo: most then least significant bits, compared as signed longs.
        std::pair<int64_t, int64_t> UuidBits(std::string_view text) {
            std::string hex;
            for (char c : text)
                if (std::isxdigit(static_cast<unsigned char>(c)))
                    hex += c;
            if (hex.size() != 32)
                return {0, 0};
            return {static_cast<int64_t>(std::stoull(hex.substr(0, 16), nullptr, 16)),
                    static_cast<int64_t>(std::stoull(hex.substr(16), nullptr, 16))};
        }
        // Java's String.hashCode and HashMap bucket order, for Scoreboard.getTeams().
        int32_t JavaHash(std::string_view s) {
            int32_t h = 0;
            for (char16_t c : java::Utf16(s))
                h = static_cast<int32_t>(31u * static_cast<uint32_t>(h) + c);
            return h;
        }
        std::vector<std::string> HashMapOrder(std::vector<std::string> keys) {
            size_t cap = 16;
            while (static_cast<double>(keys.size()) > cap * 0.75)
                cap *= 2;
            std::stable_sort(keys.begin(), keys.end(), [&](const std::string& a, const std::string& b) {
                const auto bucket = [&](const std::string& k) {
                    const uint32_t h = static_cast<uint32_t>(JavaHash(k));
                    return (h ^ (h >> 16)) & (cap - 1);
                };
                return bucket(a) < bucket(b);
            });
            return keys;
        }
        std::string ModesFile() {
            return (fs::path(paths::DataDir()) / "java-server-resource-packs.json").string();
        }
        std::string PackDir() {
            return (fs::path(paths::DataDir()) / "server-resource-packs").string();
        }
        json::Value LoadModes() {
            std::ifstream in(ModesFile());
            std::string text((std::istreambuf_iterator<char>(in)), {}), error;
            json::Value v;
            if (text.empty() || !json::Value::Parse(text, v, error) || !v.IsObject())
                v = json::Value::MakeObject();
            return v;
        }
        std::string FormButtons(const std::string& title, const std::string& content,
                                const std::vector<std::string>& buttons) {
            json::Value f = json::Value::MakeObject();
            f.Set("type", json::Value("form"));
            f.Set("title", json::Value(title));
            f.Set("content", json::Value(content));
            json::Value list = json::Value::MakeArray();
            for (const auto& b : buttons) {
                json::Value e = json::Value::MakeObject();
                e.Set("text", json::Value(b));
                list.Push(std::move(e));
            }
            f.Set("buttons", std::move(list));
            return f.Dump();
        }

    }

    // ------------------------------------------------------------ container windows
    // Installed by S2D: Slot.canTakeStack of the anvil output and the client-side effects of
    // taking an anvil or villager result.
    void GameSession::JavaWindowOpenedLocked() {
        javaAnvil = {};
        javaTradeIndex = 0;
        javaTradeUsed = -1;
        javaTrades.clear();
        javaWindowSeen = {};
        javaBeaconBuilt = false;
        javaInventory.acceptsInput = [this](int slot, const java::Slot& stack) {
            return java::v763::AcceptsMenuItem(javaInventory.kind, slot, stack, javaPlay.book);
        };

        javaInventory.canTake = [this](int slot) {
            if (javaInventory.kind != java::WindowKind::Anvil || slot != 2)
                return true;
            const int cost = javaInventory.property[0];
            return (instabuild || vitals.level >= cost) && cost > 0 &&
                   !java::Empty(javaInventory.container[2]);
        };
        javaInventory.pickupHook = [this](int slot, const java::Slot&) {
            auto& c = javaInventory.container;
            if (javaInventory.kind == java::WindowKind::Anvil && slot == 2) {
                // ContainerRepair's output slot: the level cost, then both inputs (the material
                // count is only known to the server, which resends slot 1).
                if (!instabuild)
                    vitals.level = std::max(0, vitals.level - javaInventory.property[0]);
                c[0] = {};
                c[1] = {};
                javaInventory.property[0] = 0;
            } else if (javaInventory.kind == java::WindowKind::Villager && slot == 2 && javaTradeUsed >= 0 &&
                       javaTradeUsed < static_cast<int>(javaTrades.size())) {
                auto& r = javaTrades[static_cast<size_t>(javaTradeUsed)];
                if (java::DoTrade(r, c[0], c[1]) || java::DoTrade(r, c[1], c[0]))
                    ++r.uses; // NpcMerchant.useRecipe
            }
        };
    }
    // Container slot changes on the client: InventoryMerchant.resetRecipeAndSlots,
    // ContainerEnchantment.onCraftMatrixChanged, and GuiRepair.sendSlotContents through
    // ContainerRepair.detectAndSendChanges. `serverResult` is set by S30, whose result slot
    // value is applied after the inputs.
    void GameSession::JavaWindowChangedLocked(bool serverResult) {
        auto& c = javaInventory.container;
        if (c.size() < 2)
            return;
        const bool inputs = c[0] != javaWindowSeen[0] || c[1] != javaWindowSeen[1];
        switch (javaInventory.kind) {
        case java::WindowKind::Villager:
            if (inputs && !serverResult && c.size() >= 3)
                c[2] = java::MerchantResult(javaTrades, c[0], c[1], javaTradeIndex, javaTradeUsed);
            else if (inputs) {
                int used = -1;
                java::MerchantResult(javaTrades, c[0], c[1], javaTradeIndex, used);
                javaTradeUsed = used;
            }
            break;
        case java::WindowKind::Enchanting:
            if (inputs)
                java::ClearEnchantOffers(javaInventory);
            break;
        case java::WindowKind::Anvil:
            if (c[0] != javaAnvil.last) {
                javaAnvil.last = c[0];
                const bool has = !java::Empty(c[0]);
                const auto details = has ? java::DescribeSlot(c[0]) : java::SlotDetails{};
                javaAnvil.customName = has && !details.name.empty();
                javaAnvil.shown = !has                   ? std::string()
                                  : javaAnvil.customName ? details.name
                                                         : JavaDisplayName(c[0]);
                javaAnvil.text = javaAnvil.shown;
                javaAnvil.enabled = has;
                if (has)
                    SendJavaAnvilNameLocked();
            }
            break;
        default:
            break;
        }
        javaWindowSeen[0] = c[0];
        javaWindowSeen[1] = c[1];
    }
    void GameSession::SendJavaAnvilNameLocked() {
        java::Writer p;
        p.String("MC|ItemName");
        java::Writer body;
        body.String(java::AnvilPayloadName(javaAnvil, javaInventory.container.size() > 0 &&
                                                          !java::Empty(javaInventory.container[0])));
        p.Raw(body.bytes);
        SendJava(0x17, p);
    }
    std::string GameSession::JavaDisplayName(const java::Slot& s) const {
        if (const char* name = java::creative189::DisplayName(s.id, java::Damageable(s.id) ? 0 : s.damage))
            return name;
        return JavaItemViewName(s);
    }
    std::string GameSession::JavaItemViewName(const java::Slot& s) const {
        return IsJava1122() ? java::v1122::ItemName(s.id, s.damage) : java::ItemName(s.id, s.damage);
    }

    GameSession::JavaScreenView GameSession::GetJavaScreen() const {
        std::lock_guard lock(statusMutex);
        JavaScreenView v;
        const auto& inv = javaInventory;
        v.kind = static_cast<int>(inv.kind);
        v.window = inv.window;
        if (java::WorkstationFor(inv.kind)) {
            const auto mode = gameType.load();
            v.controls =
                java::v763::ReadMenuControls(inv, javaPlay.book, javaPlay.tags, mode == 0 || mode == 1);
        }

        std::copy(std::begin(inv.property), std::end(inv.property), v.property.begin());
        v.xpLevel = vitals.level;
        v.creative = instabuild;
        if (inv.kind == java::WindowKind::Enchanting)
            for (int k = 0; k < 3; ++k)
                v.enchantOk[static_cast<size_t>(k)] = java::CanEnchant(inv, k, vitals.level, instabuild);
        if (inv.kind == java::WindowKind::Anvil) {
            v.anvilText = javaAnvil.text;
            v.anvilEnabled = javaAnvil.enabled;
            v.anvilFocused = javaAnvil.focused;
            v.anvilCost = inv.property[0];
            v.anvilHasOutput = inv.container.size() > 2 && !java::Empty(inv.container[2]);
            v.anvilCanTake = inv.canTake ? inv.canTake(2) : true;
        }
        if (inv.kind == java::WindowKind::Beacon) {
            v.beacon = java::BeaconButtons(inv.property[0], inv.property[1], inv.property[2]);
            v.beaconConfirm = !inv.container.empty() && !java::Empty(inv.container[0]) && inv.property[1] > 0;
        }
        if (inv.kind == java::WindowKind::Villager) {
            for (const auto& t : javaTrades) {
                JavaTradeView tv;
                tv.buy = const_cast<GameSession*>(this)->JavaItemView(t.buy);
                tv.sell = const_cast<GameSession*>(this)->JavaItemView(t.sell);
                if (t.hasSecond)
                    tv.second = const_cast<GameSession*>(this)->JavaItemView(t.second);
                tv.hasSecond = t.hasSecond;
                tv.disabled = t.Disabled();
                v.trades.push_back(std::move(tv));
            }
            v.tradeIndex = javaTradeIndex;
        }
        if (inv.kind == java::WindowKind::Horse) {
            v.horseArmor = inv.horseArmor;
            v.horseChest = static_cast<int>(inv.container.size()) > 2;
        }
        return v;
    }
    void GameSession::JavaMenuButton(uint8_t window, int button, std::string_view choice) {
        std::lock_guard lock(statusMutex);
        if (!javaModern || !inventoryOpen || javaCloseWanted || javaInventory.window != window)
            return;

        const auto mode = gameType.load();
        const auto controls =
            java::v763::ReadMenuControls(javaInventory, javaPlay.book, javaPlay.tags, mode == 0 || mode == 1);
        java::Writer packet;
        if (!java::v763::WriteMenuButton(packet, javaInventory, controls, button, choice) ||
            !SendJava(0x11, packet))
            return;

        java::v763::SelectMenuChoice(javaInventory, javaPlay.book, button, choice);
        SyncJavaInventoryLocked();
    }

    // GuiEnchantment.mouseClicked: ContainerEnchantment.enchantItem, then C11.
    void GameSession::JavaEnchant(int option) {
        std::lock_guard lock(statusMutex);
        if (!java::CanEnchant(javaInventory, option, vitals.level, instabuild))
            return;
        java::Writer p;
        p.U8(javaInventory.window);
        p.U8(static_cast<uint8_t>(option));
        SendJava(0x11, p);
    }
    void GameSession::JavaAnvilFocus(bool focused) {
        std::lock_guard lock(statusMutex);
        javaAnvil.focused = focused;
    }
    // GuiRepair.keyTyped: a key the focused field handled renames (GuiTextField writes only
    // while enabled).
    void GameSession::JavaAnvilEdited(const std::string& text) {
        std::lock_guard lock(statusMutex);
        if (javaInventory.kind != java::WindowKind::Anvil || !javaAnvil.focused)
            return;
        if (javaAnvil.enabled) {
            std::u16string units = java::Utf16(java::FilterTyped(text, java::AnvilName::kMax));
            javaAnvil.text = java::Utf8(units);
        }
        SendJavaAnvilNameLocked();
    }
    // GuiBeacon.actionPerformed for a power button: the local field changes and the
    // buttons are rebuilt.
    void GameSession::JavaBeaconButton(int id) {
        std::lock_guard lock(statusMutex);
        if (javaInventory.kind != java::WindowKind::Beacon)
            return;
        for (const auto& b : java::BeaconButtons(javaInventory.property[0], javaInventory.property[1],
                                                 javaInventory.property[2])) {
            if (b.id != id || !b.enabled || b.selected)
                continue;
            if (b.tier < 3)
                javaInventory.property[1] = b.effect;
            else
                javaInventory.property[2] = b.effect;
            return;
        }
    }
    // The confirm and cancel buttons close the screen with displayGuiScreen(null): no C0D.
    void GameSession::JavaBeaconConfirm() {
        std::lock_guard lock(statusMutex);
        if (javaInventory.kind != java::WindowKind::Beacon)
            return;
        if (javaInventory.container.empty() || java::Empty(javaInventory.container[0]) ||
            javaInventory.property[1] <= 0)
            return;
        java::Writer p;
        p.String("MC|Beacon");
        p.Raw(java::BeaconPayload(javaInventory.property[1], javaInventory.property[2]));
        SendJava(0x17, p);
        ResetJavaWindowLocked();
        javaServerClosed = true;
    }
    void GameSession::JavaBeaconCancel() {
        std::lock_guard lock(statusMutex);
        if (javaInventory.kind != java::WindowKind::Beacon)
            return;
        ResetJavaWindowLocked();
        javaServerClosed = true;
    }
    // GuiMerchant.actionPerformed: next / previous recipe, then MC|TrSel.
    void GameSession::JavaTradeStep(int delta) {
        std::lock_guard lock(statusMutex);
        if (javaInventory.kind != java::WindowKind::Villager)
            return;
        const int size = static_cast<int>(javaTrades.size());
        if (delta > 0) {
            if (javaTradeIndex >= size - 1)
                return;
            ++javaTradeIndex;
            if (javaTradeIndex >= size)
                javaTradeIndex = size - 1;
        } else {
            if (javaTradeIndex <= 0)
                return;
            --javaTradeIndex;
            if (javaTradeIndex < 0)
                javaTradeIndex = 0;
        }
        auto& c = javaInventory.container;
        if (c.size() >= 3)
            c[2] = java::MerchantResult(javaTrades, c[0], c[1], javaTradeIndex, javaTradeUsed);
        java::Writer p;
        p.String("MC|TrSel");
        p.Raw(java::TradeSelectPayload(javaTradeIndex));
        SendJava(0x17, p);
        SyncJavaInventoryLocked();
    }
    // S3F channels with a vanilla consumer besides the brand.
    bool GameSession::JavaCustomPayload(const std::string& channel, java::Reader& in) {
        if (channel == "MC|TrList") {
            const int window = static_cast<int32_t>(in.U32());
            std::vector<java::Trade> trades;
            if (!java::ReadTrades(in, trades)) {
                Log("java", "Couldn't load trade info");
                return true;
            }
            std::lock_guard lock(statusMutex);
            if (javaInventory.kind == java::WindowKind::Villager && window == javaInventory.window)
                javaTrades = std::move(trades);
            return true;
        }
        if (channel == "MC|BOpen") {
            in.Raw(in.Remaining());
            if (JavaHeldStack().id == 387)
                OpenHeldBook();
            return true;
        }
        return true;
    }

    // ------------------------------------------------------------ creative inventory
    const std::vector<java::Slot>& GameSession::JavaCreativeStacks(int tab) {
        static std::array<std::vector<java::Slot>, 12> cache;
        tab = std::clamp(tab, 0, 11);
        auto& list = cache[static_cast<size_t>(tab)];
        const auto& t = java::creative189::kTabs[tab];
        if (list.empty() && t.count)
            for (int i = 0; i < t.count; ++i)
                list.push_back(JavaCatalogSlot(t.first + i));
        return list;
    }
    java::Slot GameSession::JavaCatalogSlot(int index) {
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
    std::vector<GameSession::ItemStackInfo> GameSession::JavaCreativeItems(int tab) {
        std::vector<ItemStackInfo> out;
        for (const auto& s : JavaCreativeStacks(tab))
            out.push_back(JavaItemView(s));
        return out;
    }
    GameSession::ItemStackInfo GameSession::JavaCreativeIcon(int tab) {
        const auto& e = java::creative189::kTabs[std::clamp(tab, 0, 11)].icon;
        return JavaItemView(java::EncodeSlot(e.id, 1, e.meta, nullptr));
    }
    // Container.detectAndSendChanges on the player container with CreativeCrafting listening:
    // C10 for every slot that differs from the container's own copy.
    void GameSession::JavaCreativeSyncLocked() {
        for (int i = 0; i < (IsJava1122() ? 46 : 45); ++i) {
            const auto& now = javaInventory.player[static_cast<size_t>(i)];
            auto& seen = javaCreativeSnapshot[static_cast<size_t>(i)];
            const bool same = (java::Empty(now) && java::Empty(seen)) || now == seen;
            if (same)
                continue;
            seen = now;
            if (gameType == 1)
                SendJavaCreativeSlotRaw(i, now);
        }
    }
    bool GameSession::SendJavaCreativeSlotRaw(int slot, const java::Slot& item) {
        java::Writer p;
        p.U16(static_cast<uint16_t>(slot));
        java::WriteSlot(p, item);
        return SendJava(0x10, p);
    }
    // PlayerControllerMP.sendPacketDropItem.
    void GameSession::JavaCreativeDropLocked(const java::Slot& stack) {
        if (gameType == 1 && !java::Empty(stack))
            SendJavaCreativeSlotRaw(-1, stack);
    }
    void GameSession::JavaCreativeOpened() {
        std::lock_guard lock(statusMutex);
        if (gameType != 1)
            return;
        JavaCreativeSyncLocked(); // onCraftGuiOpened
    }
    // GuiContainerCreative.handleMouseClick. `target`: 0 empty panel (slot -1), 1 outside
    // (-999), 2 tab item (index in the tab list), 3 hotbar slot of an item tab (0..8),
    // 4 player container slot of the inventory tab (0..44), 5 the destroy slot.
    void GameSession::JavaCreativeClick(int tab, int target, int index, int button, int clickType) {
        std::lock_guard lock(statusMutex);
        if (gameType != 1)
            return;
        const bool inventoryTab = tab == 11;
        const bool shift = clickType == 1;
        const int slotId = target == 1 ? -999 : target == 0 ? -1 : index;
        if (slotId == -999 && clickType == 0)
            clickType = 4;
        auto& cursor = javaInventory.cursor;
        const bool hasSlot = target >= 2;
        if (!hasSlot && !inventoryTab && clickType != 5) {
            if (!java::Empty(cursor)) {
                if (button == 0) {
                    JavaCreativeDropLocked(cursor);
                    cursor = {};
                }
                if (button == 1) {
                    JavaCreativeDropLocked(java::WithCount(cursor, 1));
                    java::Count(cursor, cursor.count - 1);
                    if (cursor.count <= 0)
                        cursor = {};
                }
            }
        } else if (target == 5 && shift) {
            for (int j = 0; j < 45; ++j)
                SendJavaCreativeSlotRaw(j, {});
        } else if (inventoryTab) {
            if (target == 5)
                cursor = {};
            else if (clickType == 4 && target == 4 &&
                     !java::Empty(javaInventory.player[static_cast<size_t>(index)])) {
                auto& s = javaInventory.player[static_cast<size_t>(index)];
                const int n = std::min(s.count, button == 0 ? 1 : java::StackLimit(s.id));
                const java::Slot taken = java::WithCount(s, n);
                java::Count(s, s.count - n);
                if (s.count <= 0)
                    s = {};
                JavaCreativeDropLocked(taken);
            } else if (clickType == 4 && !java::Empty(cursor)) {
                JavaCreativeDropLocked(cursor);
                cursor = {};
            } else {
                javaInventory.Click(hasSlot ? index : slotId, button, clickType, true);
                JavaCreativeSyncLocked();
            }
        } else if (clickType != 5 && target == 2) {
            const auto& list = JavaCreativeStacks(tab);
            const java::Slot s = index >= 0 && index < static_cast<int>(list.size())
                                     ? list[static_cast<size_t>(index)]
                                     : java::Slot{};
            const int max = java::Empty(s) ? 64 : java::StackLimit(s.id);
            if (clickType == 2) {
                if (!java::Empty(s) && button >= 0 && button < 9) {
                    javaInventory.player[static_cast<size_t>(36 + button)] = java::WithCount(s, max);
                    JavaCreativeSyncLocked();
                }
            } else if (clickType == 3) {
                if (java::Empty(cursor) && !java::Empty(s))
                    cursor = java::WithCount(s, max);
            } else if (clickType == 4) {
                if (!java::Empty(s))
                    JavaCreativeDropLocked(java::WithCount(s, button == 0 ? 1 : max));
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
            menu.player = javaInventory.player;
            menu.cursor = cursor;
            menu.dragEvent = javaCreativeDrag.first;
            menu.dragMode = javaCreativeDrag.second;
            menu.dragSlots = javaCreativeDragSlots;
            const int wire = target == 3 ? 45 + 27 + index : slotId; // hotbar follows the 27 main slots
            menu.Click(wire, button, clickType, true);
            javaCreativeDrag = {menu.dragEvent, menu.dragMode};
            javaCreativeDragSlots = menu.dragSlots;
            for (int k = 0; k < 9; ++k)
                javaInventory.player[static_cast<size_t>(36 + k)] = menu.player[static_cast<size_t>(36 + k)];
            cursor = menu.cursor;
            if (clickType == 5 && (button & 3) == 2) {
                for (int j = 0; j < 9; ++j)
                    SendJavaCreativeSlotRaw(36 + j, javaInventory.player[static_cast<size_t>(36 + j)]);
            } else if (target == 3) {
                SendJavaCreativeSlotRaw(36 + index, javaInventory.player[static_cast<size_t>(36 + index)]);
            }
        }
        SyncJavaInventoryLocked();
    }
    // GuiContainer.mouseReleased for a drag across slots: the -999/slots/-999 sequence.
    void GameSession::JavaCreativeDrag(int tab, const std::vector<int>& slots, int button) {
        const int limit = button == 3 ? 2 : button == 2 ? 1 : 0; // 1 left, 2 right, 3 middle
        const bool inventoryTab = tab == 11;
        const int target = inventoryTab ? 4 : 3;
        JavaCreativeClick(tab, 1, 0, (limit & 3) << 2, 5);
        for (int s : slots)
            JavaCreativeClick(tab, target, s, 1 | (limit & 3) << 2, 5);
        JavaCreativeClick(tab, 1, 0, 2 | (limit & 3) << 2, 5);
    }

    // ------------------------------------------------------------ books, command blocks, spectators
    uint32_t GameSession::PushJavaFormLocked(JavaLocalForm form, const std::string& json) {
        const uint32_t id = kJavaFormBase + (javaFormSerial++ & 0x0FFFFFFFu);
        javaForms[id] = std::move(form);
        pendingForms.push_back({id, json});
        while (pendingForms.size() > 16) {
            javaForms.erase(pendingForms.front().id);
            pendingForms.pop_front();
        }
        return id;
    }
    void GameSession::JavaShowCommandBlock(java::CommandBlockEdit edit) {
        json::Value form = json::Value::MakeObject();
        form.Set("type", json::Value("custom_form"));
        form.Set("title", json::Value("Set Console Command for Block"));
        json::Value content = json::Value::MakeArray();
        json::Value cmd = json::Value::MakeObject();
        cmd.Set("type", json::Value("input"));
        cmd.Set("text", json::Value("Console Command"));
        cmd.Set("placeholder", json::Value(""));
        cmd.Set("default", json::Value(edit.command));
        content.Push(std::move(cmd));
        json::Value out = json::Value::MakeObject();
        out.Set("type", json::Value("label"));
        out.Set("text",
                json::Value("Previous Output: " + (edit.trackOutput ? edit.lastOutput : std::string("-"))));
        content.Push(std::move(out));
        json::Value track = json::Value::MakeObject();
        track.Set("type", json::Value("toggle"));
        track.Set("text", json::Value("Track Output"));
        track.Set("default", json::Value(edit.trackOutput));
        content.Push(std::move(track));
        form.Set("content", std::move(content));
        JavaLocalForm f;
        f.kind = JavaLocalForm::Kind::Command;
        f.command = std::move(edit);
        std::lock_guard lk(serverUiMutex);
        PushJavaFormLocked(std::move(f), form.Dump());
    }
    // CommandBlockLogic.tryOpenEditCommandBlock for a block (GuiCommandBlock).
    void GameSession::JavaOpenCommandBlock(int x, int y, int z) {
        if (!instabuild)
            return;
        java::CommandBlockEdit e;
        e.x = x;
        e.y = y;
        e.z = z;
        BlockEntity be;
        if (blockEntities.Get(x, y, z, be)) {
            json::Value nbt;
            std::string error;
            if (json::Value::Parse(be.nbt, nbt, error)) {
                if (const auto* v = nbt.Find("Command"); v && v->IsString())
                    e.command = v->string;
                if (const auto* v = nbt.Find("LastOutput"); v && v->IsString())
                    e.lastOutput = java::ChatText(v->string);
                if (const auto* v = nbt.Find("TrackOutput"); v && v->IsNumber())
                    e.trackOutput = v->number != 0;
            }
        }
        JavaShowCommandBlock(std::move(e));
    }
    void GameSession::JavaOpenCommandMinecart(uint64_t eid) {
        if (!instabuild)
            return;
        java::CommandBlockEdit e;
        e.minecart = true;
        e.entity = static_cast<int>(eid);
        {
            std::lock_guard lock(worldExtraMutex);
            if (auto it = javaCommandMinecarts.find(eid); it != javaCommandMinecarts.end()) {
                e.command = it->second.first;
                e.lastOutput = java::ChatText(it->second.second);
            }
        }
        JavaShowCommandBlock(std::move(e));
    }
    // GuiSpectator / SpectatorMenu: a hotbar key opens the root menu of TeleportToPlayer and
    // TeleportToTeam; choosing a player sends C18 with the player's profile id.
    void GameSession::JavaSpectatorMenu() {
        if (GameType() != 6)
            return;
        JavaLocalForm f;
        f.kind = JavaLocalForm::Kind::SpectatorRoot;
        std::lock_guard lk(serverUiMutex);
        PushJavaFormLocked(std::move(f),
                           FormButtons("Spectator", "", {"Teleport to Player", "Teleport to Team Member"}));
    }
    void GameSession::JavaSpectatorPlayers(const std::vector<std::string>& names) {
        auto players = PlayerList();
        std::erase_if(players, [&](const TabPlayer& p) {
            return p.javaGameMode == 3 || (!names.empty() && std::ranges::find(names, p.name) == names.end());
        });
        std::ranges::sort(players, [](const TabPlayer& a, const TabPlayer& b) {
            return UuidBits(a.uuid) < UuidBits(b.uuid);
        });
        JavaLocalForm f;
        f.kind = JavaLocalForm::Kind::SpectatorPlayers;
        std::vector<std::string> buttons;
        for (const auto& p : players) {
            buttons.push_back(p.name);
            f.actions.push_back(p.uuid);
        }
        std::lock_guard lk(serverUiMutex);
        PushJavaFormLocked(std::move(f), FormButtons("Teleport to Player", "", buttons));
    }
    void GameSession::JavaSpectatorTeams() {
        std::vector<std::string> ids;
        std::map<std::string, std::vector<std::string>> members;
        {
            std::lock_guard lk(serverUiMutex);
            for (const auto& [name, team] : javaTeams.membership)
                members[team].push_back(name);
            for (const auto& [id, team] : javaTeams.teams)
                ids.push_back(id);
        }
        const auto online = PlayerList();
        JavaLocalForm f;
        f.kind = JavaLocalForm::Kind::SpectatorTeams;
        std::vector<std::string> buttons;
        for (const auto& id : HashMapOrder(ids)) {
            auto& list = members[id];
            std::erase_if(list, [&](const std::string& n) {
                return std::ranges::none_of(online, [&](const TabPlayer& p) { return p.name == n; });
            });
            if (list.empty())
                continue; // TeamSelectionObject without players is disabled
            buttons.push_back(id);
            std::string joined;
            for (const auto& n : list)
                joined += n + "\n";
            f.actions.push_back(joined);
        }
        std::lock_guard lk(serverUiMutex);
        PushJavaFormLocked(std::move(f), FormButtons("Teleport to Team Member", "", buttons));
    }

    // ------------------------------------------------------------ server resource packs
    void GameSession::JavaPackStatus(const std::string& hash, java::v763::PackStatus status) {
        if (javaModern) {
            if (auto* connection = JavaTransport())
                connection->Send(0x24, java::v763::PackResponse(status).bytes);
            return;
        }

        java::Writer packet;
        packet.String(hash);
        packet.Var(static_cast<uint32_t>(status));
        SendJava(0x19, packet);
    }

    void GameSession::JavaCancelPack() {
        std::lock_guard lock(javaPackMutex);
        ++javaPackSerial;
        if (javaPackJob)
            javaPackJob->cancel = true;
        javaPackJob.reset();
    }

    void GameSession::JavaResourcePack(const std::string& url, const std::string& hash, bool required,
                                       const std::string& prompt) {
        using java::v763::PackStatus;
        if (javaModern) {
            JavaCancelPack();
            java::v763::PackUrl target;
            if (!java::v763::ParsePackUrl(url, target)) {
                JavaPackStatus(hash, PackStatus::Failed);
                return;
            }
        } else if (url.starts_with("level://")) {
            const fs::path file = fs::path(paths::DataDir()) / "saves" / url.substr(8);
            std::error_code ec;
            if (fs::is_regular_file(file, ec)) {
                JavaPackStatus(hash, PackStatus::Accepted);
                std::lock_guard lock(javaPackMutex);
                javaPackJob = std::make_shared<JavaPackJob>();
                javaPackJob->hash = hash;
                javaPackJob->path = file.string();
                javaPackJob->done = true;
            } else
                JavaPackStatus(hash, PackStatus::Failed);
            return;
        }
        const std::string key = LowerAscii(serverAddress);
        const json::Value modes = LoadModes();
        const auto* mode = modes.Find(key);
        const std::string m = mode && mode->IsString() ? mode->string : "prompt";
        if (m == "enabled") {
            JavaPackStatus(hash, PackStatus::Accepted);
            JavaDownloadPack(url, hash);
            return;
        }
        if (m == "disabled" && !required) {
            JavaPackStatus(hash, PackStatus::Declined);
            return;
        }
        JavaLocalForm f;
        f.kind = JavaLocalForm::Kind::PackPrompt;
        f.actions = {url, hash};
        f.packSerial = javaPackSerial.load();
        f.required = required;
        json::Value form = json::Value::MakeObject();
        form.Set("type", json::Value("modal"));
        form.Set("title", json::Value("Server Resource Pack"));
        std::string message = required
                                  ? "This server requires a resource pack. Declining will disconnect you."
                                  : "This server offers a resource pack. Download and apply it?";
        if (!prompt.empty())
            message += "\n\n" + java::ChatText(prompt);

        form.Set("content", json::Value(message));
        form.Set("button1", json::Value("Yes"));
        form.Set("button2", json::Value(required ? "Disconnect" : "No"));
        std::lock_guard lk(serverUiMutex);
        PushJavaFormLocked(std::move(f), form.Dump());
    }

    // ResourcePackRepository.downloadResourcePack and HttpUtil.downloadResourcePack.
    void GameSession::JavaDownloadPack(const std::string& url, const std::string& hash) {
        auto job = std::make_shared<JavaPackJob>();
        job->hash = hash;
        if (javaModern) {
            job->path = (fs::path(PackDir()) / "763" / java::v763::PackDigest(url)).string();
            {
                std::lock_guard lock(javaPackMutex);
                javaPackJob = job;
            }

            std::string uuid = JavaTransport() ? JavaTransport()->UUID() : std::string();
            std::erase(uuid, '-');
            std::thread(JavaDownload1201Pack, job, url, playerName, std::move(uuid)).detach();
            return;
        }

        bool hex = hash.size() == 40 && std::ranges::all_of(hash, [](char c) {
                       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                   });
        job->path = (fs::path(PackDir()) / (hex ? hash : std::string("legacy"))).string();
        std::map<std::string, std::string> headers = {
            {"X-Minecraft-Username", playerName},
            {"X-Minecraft-UUID",
             [&] {
                 std::string u = JavaTransport() ? JavaTransport()->UUID() : std::string();
                 std::erase(u, '-');
                 return u;
             }()},
            {"X-Minecraft-Version", "1.8.9"},
            {"User-Agent", "Java/1.8.0_51"},
        };
        {
            std::lock_guard lock(javaPackMutex);
            if (javaPackJob)
                javaPackJob->cancel = true;
            javaPackJob = job;
        }
        std::thread([job, url, headers, hex] {
            std::error_code ec;
            fs::create_directories(fs::path(job->path).parent_path(), ec);
            const auto readFile = [](const std::string& p, std::string& out) {
                std::ifstream in(p, std::ios::binary);
                if (!in)
                    return false;
                out.assign((std::istreambuf_iterator<char>(in)), {});
                return true;
            };
            std::string existing;
            const bool have = readFile(job->path, existing);
            if (have && job->hash.size() == 40) {
                const std::string sum = java::Sha1Hex(std::span<const uint8_t>(
                    reinterpret_cast<const uint8_t*>(existing.data()), existing.size()));
                if (sum == job->hash) {
                    job->done = true;
                    return;
                }
                Log("java", "File {} had wrong hash (expected {}, found {}). Deleting it.", job->path,
                    job->hash, sum);
                fs::remove(job->path, ec);
            }
            (void)hex;
            // HttpURLConnection follows same-protocol redirects.
            std::string at = url;
            http::Response r;
            for (int hop = 0; hop < 6 && !job->cancel; ++hop) {
                const bool tls = at.starts_with("https://");
                if (!tls && !at.starts_with("http://"))
                    break;
                size_t start = at.find("://") + 3;
                const size_t slash = at.find('/', start);
                std::string host =
                    at.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
                const std::string path = slash == std::string::npos ? "/" : at.substr(slash);
                uint16_t port = tls ? 443 : 80;
                if (const size_t colon = host.rfind(':');
                    colon != std::string::npos && host.find(']') == std::string::npos) {
                    port = static_cast<uint16_t>(std::atoi(host.c_str() + colon + 1));
                    host.resize(colon);
                }
                r = http::Request(host, port, tls, "GET", path, {}, {}, headers, 60);
                if (r.status >= 300 && r.status < 400) {
                    std::string next;
                    for (const auto& [k, v] : r.headers)
                        if (LowerAscii(k) == "location")
                            next = v;
                    if (next.empty() || next.starts_with("https://") != tls)
                        break;
                    at = next;
                    continue;
                }
                break;
            }
            constexpr size_t kMax = 52428800;
            if (!job->cancel && r.status >= 200 && r.status < 300 && r.body.size() <= kMax) {
                std::string current;
                if (!(readFile(job->path, current) && current.size() == r.body.size())) {
                    std::ofstream out(job->path, std::ios::binary | std::ios::trunc);
                    out.write(r.body.data(), static_cast<std::streamsize>(r.body.size()));
                }
            } else {
                Log("java", "resource pack download failed ({} {})", r.status, r.error);
            }
            // deleteOldServerResourcesPacks: keep the ten newest files.
            std::vector<fs::directory_entry> files;
            for (const auto& e : fs::directory_iterator(fs::path(job->path).parent_path(), ec))
                if (e.is_regular_file(ec))
                    files.push_back(e);
            std::ranges::sort(files, [&](const auto& a, const auto& b) {
                return a.last_write_time(ec) > b.last_write_time(ec);
            });
            for (size_t i = 10; i < files.size(); ++i)
                fs::remove(files[i].path(), ec);
            // HttpUtil swallows failures, so the pack is applied (and reported loaded) anyway.
            job->done = true;
        }).detach();
    }
    bool GameSession::TakeJavaPackApply(std::string& path) {
        {
            std::lock_guard lock(javaPackMutex);
            if (!javaPackJob || !javaPackJob->done || javaPackJob->taken || javaPackJob->cancel)
                return false;

            javaPackJob->taken = true;
            if (javaPackJob->valid) {
                path = javaPackJob->path;
                return true;
            }
        }

        JavaPackApplied(false);
        return false;
    }

    void GameSession::JavaPackApplied(bool loaded) {
        std::string hash;
        {
            std::lock_guard lock(javaPackMutex);
            if (!javaPackJob || !javaPackJob->taken || javaPackJob->cancel)
                return;

            hash = javaPackJob->hash;
            javaPackJob.reset();
        }

        using java::v763::PackStatus;
        JavaPackStatus(hash, loaded || !javaModern ? PackStatus::Loaded : PackStatus::Failed);
    }

    // ------------------------------------------------------------ local form answers
    bool GameSession::JavaLocalFormResponse(uint32_t id, const std::string* data) {
        JavaLocalForm f;
        {
            std::lock_guard lk(serverUiMutex);
            auto it = javaForms.find(id);
            if (it == javaForms.end())
                return false;
            f = std::move(it->second);
            javaForms.erase(it);
        }
        json::Value answer;
        std::string error;
        const bool answered = data && json::Value::Parse(*data, answer, error) && !answer.IsNull();
        switch (f.kind) {
        case JavaLocalForm::Kind::Command: {
            if (!answered || !answer.IsArray() || answer.array.size() < 3)
                return true; // Cancel
            const std::string command =
                answer.array[0].IsString() ? answer.array[0].string : f.command.command;
            const bool track = answer.array[2].IsBool() ? answer.array[2].boolean : f.command.trackOutput;
            java::Writer p;
            p.String("MC|AdvCdm");
            p.Raw(java::CommandBlockPayload(f.command, command, track));
            SendJava(0x17, p);
            return true;
        }
        case JavaLocalForm::Kind::SpectatorRoot:
            if (!answered || !answer.IsNumber())
                return true;
            if (answer.number == 0)
                JavaSpectatorPlayers({});
            else
                JavaSpectatorTeams();
            return true;
        case JavaLocalForm::Kind::SpectatorTeams: {
            if (!answered || !answer.IsNumber())
                return true;
            const size_t pick = static_cast<size_t>(answer.number);
            if (pick >= f.actions.size())
                return true;
            std::vector<std::string> names;
            std::string_view all = f.actions[pick];
            for (size_t at = 0; at < all.size();) {
                const size_t nl = all.find('\n', at);
                names.emplace_back(all.substr(at, nl - at));
                at = nl + 1;
            }
            JavaSpectatorPlayers(names);
            return true;
        }
        case JavaLocalForm::Kind::SpectatorPlayers: {
            if (!answered || !answer.IsNumber())
                return true;
            const size_t pick = static_cast<size_t>(answer.number);
            if (pick >= f.actions.size() || GameType() != 6)
                return true;
            const auto [most, least] = UuidBits(f.actions[pick]);
            java::Writer p;
            p.U64(static_cast<uint64_t>(most));
            p.U64(static_cast<uint64_t>(least));
            SendJava(0x18, p);
            return true;
        }
        case JavaLocalForm::Kind::PackPrompt: {
            if (f.actions.size() < 2 || f.packSerial != javaPackSerial.load())
                return true;
            if (!javaModern && (!answered || !answer.IsBool()))
                return true;

            const bool accepted = answered && answer.IsBool() && answer.boolean;
            const auto& url = f.actions[0];
            const auto& hash = f.actions[1];
            if (accepted || !f.required) {
                json::Value modes = LoadModes();
                modes.Set(LowerAscii(serverAddress), json::Value(accepted ? "enabled" : "disabled"));
                std::ofstream(ModesFile()) << modes.Dump(2);
            }

            using java::v763::PackStatus;
            JavaPackStatus(hash, accepted ? PackStatus::Accepted : PackStatus::Declined);
            if (accepted) {
                JavaDownloadPack(url, hash);
            } else if (f.required) {
                const std::string reason = "The server requires its resource pack.";
                SetDisconnectInfo(-1, reason, false);
                FailConnect(reason);
                if (auto* connection = JavaTransport())
                    connection->Close();
            }
            return true;
        }
        }
        return true;
    }
}
