#include "client/systems/multiplayer/bedrock/handlers/Handlers.hpp"
#include "client/systems/text/ChatFormat.hpp"
#include <set>
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "client/systems/multiplayer/ItemDamage.hpp"
#include <array>
#include "util/Env.hpp"
#include <cstdlib>
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "world/movement/PlayerPhysics.hpp"
#include "world/movement/StatusEffect.hpp"
#include "world/level/block/Blocks.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iostream>
#include <span>
#include <string_view>
#include <unordered_set>
#include "util/Log.hpp"

namespace perlin {
    using namespace proto;

    void bedrock::InventoryState::ApplyPendingWindow() {
        auto held = pendingWindows.extract(chestWindow);
        if (held.empty())
            return;
        const auto& pending = held.mapped();
        if (std::chrono::steady_clock::now() - pending.at >= std::chrono::seconds(5))
            return;
        auto& slots = game.Carried().inventory;
        const int size = inventory::PendingSlotCount(
            slots.chestSlots, pending.size, pending.whole && !slots.virtualContainer, slots.furnaceKind >= 0);
        SetChestSize(size);
        for (const auto& [c, raw] : pending.slots) {
            if (c >= size)
                continue;
            slots.chest[c] = ConvertItemStack(raw);
            chestRaw[c] = raw;
            ++itemSlotRevisions[inventory::kChest0 + c];
        }
        if (pending.whole)
            ++game.Carried().contents.serial;
    }

    void bedrock::InventoryState::StoreInventoryItems(WindowIDVarint window,
                                                      const std::optional<FullContainerName>& container,
                                                      int firstSlot, std::span<const ItemV4> items,
                                                      bool whole) {
        if (firstSlot < 0 || firstSlot >= inventory::kMaxContainerSlots)
            return;
        const ContainerSlotType type =
            container ? container->containerId : ContainerSlotType::HotbarAndInventory;
        const bool offhand = window == WindowIDVarint::Offhand || type == ContainerSlotType::Offhand;
        const bool armor = window == WindowIDVarint::Armor || type == ContainerSlotType::Armor;
        const bool playerInventory =
            window == WindowIDVarint::Inventory || window == WindowIDVarint::Hotbar ||
            window == WindowIDVarint::FixedInventory ||
            (container && (type == ContainerSlotType::Hotbar || type == ContainerSlotType::Inventory ||
                           type == ContainerSlotType::HotbarAndInventory));
        static const bool debug = PERLIN_ENV("PERLIN_INV_DEBUG") != nullptr;
        if (debug)
            Log("inv", "window {} container {} first {} n {}{}", static_cast<uint32_t>(window),
                static_cast<int>(type), firstSlot, items.size(), (whole ? " (content)" : " (slot)"));
        const bool mainOnly =
            type == ContainerSlotType::Inventory && whole && items.size() == inventory::kMainCount;
        const bool uiWindow =
            window == WindowIDVarint::Ui || type == ContainerSlotType::Cursor ||
            type == ContainerSlotType::CraftingInput || type == ContainerSlotType::CraftingOutput ||
            type == ContainerSlotType::CreativeOutput || type == ContainerSlotType::SmithingTableTemplate ||
            type == ContainerSlotType::SmithingTableInput || type == ContainerSlotType::SmithingTableMaterial;
        const bool explicitPlayer =
            container &&
            (type == ContainerSlotType::Hotbar || type == ContainerSlotType::Inventory ||
             type == ContainerSlotType::HotbarAndInventory || type == ContainerSlotType::Offhand ||
             type == ContainerSlotType::Armor || type == ContainerSlotType::Cursor ||
             type == ContainerSlotType::CraftingInput || type == ContainerSlotType::CraftingOutput ||
             type == ContainerSlotType::CreativeOutput);
        const bool horseWin = !explicitPlayer && game.Carried().inventory.horseOpen && horseWindow > 0 &&
                              static_cast<int>(window) == horseWindow;
        const bool chestWin =
            !explicitPlayer &&
            (game.Carried().inventory.chestOpen || game.Carried().inventory.furnaceKind >= 0) &&
            chestWindow >= 0 && static_cast<int>(window) == chestWindow;
        // A container window (1..99) that is not open yet: keep its items for the coming open.
        const int windowNumber = static_cast<int>(window);
        if (!chestWin && !horseWin && !uiWindow && !offhand && !armor && !playerInventory &&
            windowNumber > 0 && windowNumber < 100) {
            PendingWindow& pending = pendingWindows[windowNumber];
            const auto now = std::chrono::steady_clock::now();
            if (whole || now - pending.at > std::chrono::seconds(5)) {
                pending.slots.clear();
                pending.size = 0;
                pending.whole = whole;
            }
            if (whole)
                pending.size =
                    static_cast<int>(std::min(items.size(), size_t{inventory::kMaxContainerSlots}));
            for (size_t i = 0; i < std::min(items.size(), size_t{inventory::kMaxContainerSlots}); i++) {
                const int c = firstSlot + static_cast<int>(i);
                if (c < inventory::kMaxContainerSlots) {
                    pending.slots[c] = items[i];
                    pending.size = std::max(pending.size, c + 1);
                }
            }
            pending.at = now;
            if (debug)
                Log("inv", "held {} item(s) for window {} until it opens", items.size(), windowNumber);
            return;
        }
        if (chestWin && whole && game.Carried().inventory.furnaceKind < 0) {
            SetChestSize(static_cast<int>(std::min(items.size(), size_t{inventory::kMaxContainerSlots})));
            int filled = 0;
            for (const ItemV4& it : items)
                filled += it.networkId != 0 ? 1 : 0;
            Log("inventory", "window {} content: {} slots, {} filled", chestWindow, items.size(), filled);
        } else if (chestWin && game.Carried().inventory.furnaceKind < 0 && !items.empty()) {
            const auto end = std::min(static_cast<size_t>(firstSlot) + items.size(),
                                      size_t{inventory::kMaxContainerSlots});
            SetChestSize(std::max(game.Carried().inventory.chestSlots, static_cast<int>(end)));
        }
        if (whole && (chestWin || horseWin))
            ++game.Carried().contents.serial;
        for (size_t i = 0; i < std::min(items.size(), size_t{inventory::kMaxContainerSlots}); i++) {
            if (chestWin) {
                const int c = firstSlot + static_cast<int>(i);
                if (c < game.Carried().inventory.chestSlots) {
                    game.Carried().inventory.chest[c] = ConvertItemStack(items[i]);
                    chestRaw[c] = items[i];
                    ++itemSlotRevisions[inventory::kChest0 + c];
                }
                continue;
            }
            if (horseWin) {
                const int rawSlot = firstSlot + static_cast<int>(i);
                const int h = type == ContainerSlotType::HorseEquip ? rawSlot
                              : type == ContainerSlotType::Container
                                  ? rawSlot + inventory::kHorseEquipmentCount
                                  : rawSlot;
                if (h >= 0 && h < inventory::kHorseCount) {
                    game.Carried().inventory.horse[h] = ConvertItemStack(items[i]);
                    horseRaw[h] = items[i];
                    ++itemSlotRevisions[inventory::kHorse0 + h];
                    if (h >= inventory::kHorseEquipmentCount)
                        game.Carried().inventory.horseChestSlots =
                            std::max(game.Carried().inventory.horseChestSlots,
                                     h - inventory::kHorseEquipmentCount + 1);
                }
                continue;
            }
            const int slot =
                firstSlot + static_cast<int>(i) +
                (type == ContainerSlotType::Inventory && !whole && firstSlot < inventory::kMainCount
                     ? inventory::kHotbarCount
                     : 0);
            const session::ItemStackInfo info = ConvertItemStack(items[i]);
            if (uiWindow) {
                int addr = -1;
                // In a slot update of this window only the number counts. CubeCraft names the container wrongly.
                if (type == ContainerSlotType::Cursor ||
                    (window == WindowIDVarint::Ui && !whole && slot == 0))
                    addr = inventory::kCursor;
                else if (const int input = inventory::CraftingInputAddress(slot);
                         input >= 0 &&
                         (type == ContainerSlotType::CraftingInput || window == WindowIDVarint::Ui))
                    addr = input;
                else if (const int input = inventory::SmithingInputAddress(slot);
                         input >= 0 && game.Carried().inventory.smithingOpen)
                    addr = input;
                else if (slot == inventory::kBeaconUiSlot && game.Carried().inventory.beaconOpen)
                    addr = inventory::kChest0;
                else if (type == ContainerSlotType::CraftingOutput ||
                         type == ContainerSlotType::CreativeOutput)
                    addr = inventory::kOutput;
                if (addr >= 0) {
                    Info(addr) = info;
                    Raw(addr) = items[i];
                    ++itemSlotRevisions[addr];
                    if (FeedsOutput(addr))
                        RecomputeOutput();
                }
            } else if (offhand) {
                if (slot == 0 || (container && type == ContainerSlotType::Offhand && slot == 1)) {
                    game.Carried().inventory.offhand = info;
                    extraRaw[inventory::kOffhand - inventory::kInventoryCount] = items[i];
                    ++itemSlotRevisions[inventory::kOffhand];
                }
            } else if (armor) {
                if (slot >= 0 && slot < 4) {
                    game.Carried().inventory.armor[slot] = info;
                    extraRaw[slot] = items[i];
                    ++itemSlotRevisions[inventory::kArmor0 + slot];
                }
            } else if (playerInventory && window != WindowIDVarint::Ui) {
                const auto stamp = std::chrono::steady_clock::now();
                if (mainOnly) {
                    if (slot >= 0 && slot < inventory::kMainCount) {
                        game.Carried().inventory.main[slot] = info;
                        inventoryRaw[slot + inventory::kHotbarCount] = items[i];
                        serverAt[slot + inventory::kHotbarCount] = stamp;
                        ++itemSlotRevisions[slot + inventory::kHotbarCount];
                    }
                } else if (slot >= 0 && slot < inventory::kHotbarCount) {
                    if (lastDrop.slot == slot && stamp - lastDrop.at < std::chrono::seconds(2)) {
                        lastDrop.slot = -1;
                        Log("inventory", "dropped {} of {}, {} ms later the server put {} into slot {}",
                            lastDrop.dropped, lastDrop.held,
                            std::chrono::duration_cast<std::chrono::milliseconds>(stamp - lastDrop.at)
                                .count(),
                            info.count, slot);
                    }
                    game.Carried().inventory.hotbar[slot] = info;
                    inventoryRaw[slot] = items[i];
                    serverAt[slot] = stamp;
                    ++itemSlotRevisions[slot];
                } else if (slot >= inventory::kHotbarCount && slot < inventory::kInventoryCount) {
                    game.Carried().inventory.main[slot - inventory::kHotbarCount] = info;
                    inventoryRaw[slot] = items[i];
                    serverAt[slot] = stamp;
                    ++itemSlotRevisions[slot];
                }
            }
        }
    }

    void bedrock::Handlers::BindInventory(GameSession& game) {
        game.On<InventoryContentPacket>([&game](const InventoryContentPacket& p) {
            game.inventoryState.StoreInventoryItems(p.windowId, p.container, 0, p.input, true);
        });
        game.On<InventorySlotPacket>([&game](const InventorySlotPacket& p) {
            game.inventoryState.StoreInventoryItems(p.windowId, p.container, static_cast<int>(p.slot),
                                                    {&p.item, 1}, false);
        });

        game.On<InventoryTransactionPacket>([&game](const InventoryTransactionPacket& p) {
            static int logged = 0;
            if (logged < 12) {
                logged++;
                std::cout << "[inventory] server transaction type "
                          << static_cast<int>(p.transaction.transactionType) << " actions "
                          << p.transaction.actions.size();
                for (const TransactionActionsEntry& a : p.transaction.actions)
                    std::cout << " (src " << static_cast<uint32_t>(a.sourceType) << " win "
                              << (a.windowId ? static_cast<int>(*a.windowId) : -1) << " slot " << a.slot
                              << " new " << a.newItem.networkId << "x" << a.newItem.count << ")";
                std::cout << std::endl;
            }
            if (p.transaction.transactionType != TransactionTransactionType::Normal)
                return;
            for (const TransactionActionsEntry& a : p.transaction.actions) {
                if (a.sourceType != TransactionActionsEntrySourceType::Container)
                    continue;
                const int window = a.windowId ? static_cast<int>(*a.windowId) : 0;
                WindowIDVarint w;
                switch (window) {
                case 0:
                    w = WindowIDVarint::Inventory;
                    break;
                case 119:
                    w = WindowIDVarint::Offhand;
                    break;
                case 120:
                    w = WindowIDVarint::Armor;
                    break;
                case 122:
                    w = WindowIDVarint::Hotbar;
                    break;
                case 123:
                    w = WindowIDVarint::FixedInventory;
                    break;
                default:
                    continue;
                }
                game.inventoryState.StoreInventoryItems(w, std::nullopt, static_cast<int>(a.slot),
                                                        {&a.newItem, 1}, false);
            }
        });

        game.On<ItemStackResponsePacket>([&game](const ItemStackResponsePacket& p) {
            auto& items = game.inventoryState;
            auto& slots = game.Carried().inventory;

            static const bool debug = PERLIN_ENV("PERLIN_INV_DEBUG") != nullptr;
            for (const ItemStackResponsesEntry& r : p.responses) {
                if (r.requestId >= 0 || (static_cast<uint32_t>(r.requestId) & 1u) == 0)
                    continue;
                const auto snapshot = items.snapshots.find(r.requestId);
                const bedrock::InventoryState::InvSnapshot* before =
                    snapshot == items.snapshots.end() ? nullptr : &snapshot->second;
                // Retired requests must not write into a newly opened window.
                // Preserve authoritative unsolicited corrections when idle.
                const bool retired = r.requestId <= bedrock::InventoryState::kFirstStackRequestId &&
                                     r.requestId > items.nextStackRequestId;
                if (!before && (retired || !items.inFlight.empty()))
                    continue;
                game.Carried().RecordReceipt(r.requestId, -1, r.status == ItemStackResponsesEntryStatus::Ok,
                                             static_cast<int>(r.status));
                if (r.status != ItemStackResponsesEntryStatus::Ok) {
                    if (before) {
                        const uint64_t failedGeneration = before->containerGeneration;
                        items.RollbackRequests(r.requestId);
                        std::erase_if(items.queue, [failedGeneration](const auto& action) {
                            return action.containerGeneration == failedGeneration;
                        });
                    }
                    Log("inventory", "request {} rejected, status {}", r.requestId,
                        static_cast<int>(r.status));
                } else {
                    std::bitset<inventory::kTotal> listed;
                    bool resolved = true;
                    std::span<const ItemStackResponsesEntryContainersEntry> containers;
                    if (r.containers)
                        containers = *r.containers;
                    for (const auto& c : containers) {
                        for (const auto& s : c.slots) {
                            const int slot = bedrock::InventoryState::AnsweredSlot(
                                before, perlin::inventory::ResponseAddress(
                                            c.slotType.containerId, s.slot,
                                            {slots.chestOpen, slots.horseOpen, slots.furnaceKind,
                                             slots.chestSlots, slots.smithingOpen, slots.beaconOpen}));
                            if (slot < 0) {
                                resolved = false;
                                continue;
                            }
                            listed.set(static_cast<size_t>(slot));
                            if (before)
                                items.ConfirmForLater(r.requestId, slot, s.count, s.itemStackId);
                            if (before && (before->stateRevision != items.itemStateRevision ||
                                           items.OfClosedWindow(*before, slot) ||
                                           before->journal.revision[slot] != items.itemSlotRevisions[slot]))
                                continue;
                            auto& info = items.Info(slot);
                            auto& raw = items.Raw(slot);
                            if (s.count == 0) {
                                info = {};
                                raw = {};
                            } else {
                                // Older versions send 0 where newer ones leave the ID out.
                                const bool named = s.itemStackId.value_or(0) != 0;
                                // A response carries counts and IDs, not an item descriptor.
                                // Never fabricate an item of unknown type from it.
                                if (raw.networkId == 0 && before) {
                                    const auto& old = before->Raw(slot);
                                    if (old.networkId && named && old.stackId == s.itemStackId) {
                                        raw = old;
                                        info = before->Info(slot);
                                    }
                                }
                                if (raw.networkId == 0)
                                    continue;
                                info.count = s.count;
                                raw.count = s.count;
                                if (named) {
                                    raw.stackId = s.itemStackId;
                                    raw.hasStackId = true;
                                }
                            }
                            ++items.itemSlotRevisions[slot];
                        }
                    }
                    if (before && resolved && (before->journal.changed & listed).none())
                        Log("inventory", "request {} accepted, but the server changed nothing", r.requestId);
                    if (resolved)
                        items.DropUnlistedPredictions(r.requestId, listed);
                    items.RecomputeOutput();
                }
                if (debug && r.status == ItemStackResponsesEntryStatus::Ok)
                    Log("inventory", "request {} ok", r.requestId);
                items.snapshots.erase(r.requestId);
                items.inFlight.erase(r.requestId);
                items.summaries.erase(r.requestId);
            }
            game.PumpInventory();
        });

        game.On<CreativeContentPacket>([&game](const CreativeContentPacket& p) {
            auto& items = game.inventoryState;

            const auto stack = [](const ItemLegacy& o) {
                ItemV4 r;
                if (o.networkId != 0) {
                    r.networkId = static_cast<int16_t>(o.networkId);
                    r.count = static_cast<uint16_t>(std::max<int>(1, o.count));
                    r.metadata = o.metadata;
                    r.blockRuntimeId = static_cast<uint32_t>(o.blockRuntimeId);
                    r.extra = o.extra;
                }
                return r;
            };
            session::CreativeCatalog next;
            items.creativeRaw.clear();
            for (const auto& g : p.groups) {
                session::CreativeGroup group;
                group.category = static_cast<int>(g.category);
                group.name = g.name;
                group.icon = items.ConvertItemStack(stack(g.iconItem));
                next.groups.push_back(std::move(group));
            }
            for (const auto& i : p.items) {
                session::CreativeItem item;
                item.entryId = i.entryId;
                ItemV4 raw = stack(i.item);
                item.info = items.ConvertItemStack(raw);
                item.group = i.groupIndex < p.groups.size() ? static_cast<int>(i.groupIndex) : -1;
                if (item.info.name.empty())
                    continue;
                items.creativeRaw[i.entryId] = std::move(raw);
                next.items.push_back(std::move(item));
            }
            next.version = game.Carried().creative.version + 1;
            game.Carried().creative = std::move(next);
        });

        game.On<CraftingDataPacket>([&game](const CraftingDataPacket& p) {
            auto& items = game.inventoryState;

            const auto ingredient = [](const RecipeIngredient& in) {
                bedrock::InventoryState::RecipeIngredientInfo r;
                if (in.type == RecipeIngredientType::Valid &&
                    (in.descriptorType == "name" || in.descriptorType == "item_tag")) {
                    r.empty = false;
                    r.name = in.name;
                    r.tag = in.tag;
                    r.meta = in.metadata;
                }
                return r;
            };
            std::vector<bedrock::InventoryState::RecipeInfo> list;
            const auto outRaw = [](const ItemLegacy& o) {
                ItemV4 raw;
                raw.networkId = static_cast<int16_t>(o.networkId);
                raw.count = o.count;
                raw.metadata = o.metadata;
                raw.blockRuntimeId = static_cast<uint32_t>(o.blockRuntimeId);
                raw.extra = o.extra;
                return raw;
            };
            for (const ShapedRecipe& r : p.shapedRecipes) {
                if (r.block != "crafting_table" || r.width > 3 || r.height > 3 || r.output.empty())
                    continue;
                bedrock::InventoryState::RecipeInfo ri;
                ri.shaped = true;
                ri.id = r.recipeId;
                ri.alwaysUnlocked =
                    !r.unlockingRequirement ||
                    r.unlockingRequirement->context == RecipeUnlockingRequirementContext::AlwaysUnlocked;
                ri.w = r.width;
                ri.h = r.height;
                for (const auto& in : r.input)
                    ri.in.push_back(ingredient(in));
                ri.out = outRaw(r.output[0]);
                ri.outInfo = items.ConvertItemStack(ri.out);
                ri.netId = r.networkId;
                list.push_back(std::move(ri));
            }
            for (const ShapelessRecipe& r : p.shapelessRecipes) {
                if (r.block != "crafting_table" || r.input.size() > 9 || r.output.empty())
                    continue;
                bedrock::InventoryState::RecipeInfo ri;
                ri.id = r.recipeId;
                ri.alwaysUnlocked =
                    !r.unlockingRequirement ||
                    r.unlockingRequirement->context == RecipeUnlockingRequirementContext::AlwaysUnlocked;
                for (const auto& in : r.input)
                    ri.in.push_back(ingredient(in));
                ri.out = outRaw(r.output[0]);
                ri.outInfo = items.ConvertItemStack(ri.out);
                ri.netId = r.networkId;
                list.push_back(std::move(ri));
            }
            std::vector<bedrock::InventoryState::SmithingRecipe> smithing;
            for (const SmithingTransformRecipe& r : p.smithingTransformRecipes)
                if (r.tag == "smithing_table")
                    smithing.push_back({false,
                                        {ingredient(r.template_), ingredient(r.base), ingredient(r.addition)},
                                        outRaw(r.result),
                                        r.networkId});
            for (const SmithingTrimRecipe& r : p.smithingTrimRecipes)
                if (r.block == "smithing_table")
                    smithing.push_back(
                        {true,
                         {ingredient(r.template_), ingredient(r.input), ingredient(r.addition)},
                         {},
                         r.networkId});
            if (p.clearRecipes) {
                items.recipes.clear();
                items.smithingRecipes.clear();
            }
            std::ranges::move(smithing, std::back_inserter(items.smithingRecipes));
            for (auto& r : list)
                items.recipes.push_back(std::move(r));
            items.RecomputeOutput();
            Log("inventory", "{} crafting-table and {} smithing recipes", items.recipes.size(),
                items.smithingRecipes.size());
        });
        game.On<TrimDataPacket>([&game](const TrimDataPacket& p) {
            auto& items = game.inventoryState;
            items.trimPatterns.clear();
            items.trimMaterials.clear();
            for (const auto& pattern : p.patterns)
                items.trimPatterns.emplace(pattern.itemName, pattern.pattern);
            for (const auto& material : p.materials)
                items.trimMaterials.emplace(material.itemName, material.material);
        });

        game.On<UnlockedRecipesPacket>([&game](const UnlockedRecipesPacket& p) {
            if (game.Movement().runtimeId == 0)
                return;
            std::unordered_set<std::string_view> known;
            for (const auto& recipe : game.inventoryState.recipes)
                known.insert(recipe.id);
            game.inventoryState.recipeUnlocks.Apply(static_cast<uint32_t>(p.unlockType), p.recipes,
                                                    [&](const std::string& id) {
                                                        return known.contains(id);
                                                    });
        });
    }

    namespace {
        const char* WindowName(WindowType type) {
            switch (type) {
            case WindowType::Furnace:
                return "furnace";
            case WindowType::BlastFurnace:
                return "blast_furnace";
            case WindowType::Smoker:
                return "smoker";
            case WindowType::Hopper:
                return "hopper";
            case WindowType::Dropper:
                return "dropper";
            case WindowType::Dispenser:
                return "dispenser";
            case WindowType::MinecartChest:
                return "chest_minecart";
            case WindowType::ChestBoat:
                return "chest_boat";
            case WindowType::Horse:
                return "horse";
            case WindowType::SmithingTable:
                return "smithing_table";
            case WindowType::Beacon:
                return "beacon";
            default:
                return "chest";
            }
        }
    }

    void bedrock::Handlers::BindContainer(GameSession& game) {
        game.On<ContainerOpenPacket>([&game](const ContainerOpenPacket& p) {
            auto& items = game.inventoryState;
            auto& slots = game.Carried().inventory;

            if (game.Movement().runtimeId == 0)
                return;
            Log("bedrock", "container open window {} type {}", static_cast<int>(p.windowId),
                static_cast<int>(p.windowType));
            if (p.windowType == WindowType::Lectern) {
                items.ResetContainerState();
                game.OpenLectern(p);
                return;
            }
            game.ClearLectern();
            // Window-scoped UI actions cannot be replayed in another container.
            ++items.containerGeneration;
            items.queue.clear();
            items.closeWanted = false;
            for (int a = inventory::kCraft0; a < inventory::kTotal; ++a)
                ++items.itemSlotRevisions[a];
            items.inventoryWindow = static_cast<int>(p.windowId);
            items.inventoryWindowType = p.windowType;
            items.virtualContainerSession.reset();
            items.virtualCloseRequested = false;
            items.serverClosedInventory = false;
            items.serverCloseWindowType = WindowType::None;
            game.Carried().window.open = true;
            game.Carried().window.workbenchOpen = p.windowType == WindowType::Workbench;
            if (p.windowType == WindowType::Horse) {
                slots.horseOpen = true;
                slots.horseChestSlots = 0;
                slots.horseEntity = p.runtimeEntityId;
                items.horseWindow = static_cast<int>(p.windowId);
                items.horseJustOpened = true;
                for (int h = 0; h < inventory::kHorseCount; h++) {
                    slots.horse[h] = session::ItemStackInfo{};
                    items.horseRaw[h] = ItemV4{};
                }
            } else {
                slots.horseOpen = false;
            }
            auto& contents = game.Carried().contents;
            contents.type = WindowName(p.windowType);
            contents.block.reset();
            slots.chestOpen = false;
            slots.virtualContainer = false;
            slots.chestFitRows = false;
            slots.chestCustomName.clear();
            slots.furnaceKind = -1;
            slots.smithingOpen = p.windowType == WindowType::SmithingTable;
            slots.beaconOpen = p.windowType == WindowType::Beacon;
            items.chestWindow = -1;
            if (slots.beaconOpen) {
                contents.block = {p.coordinates.x, p.coordinates.y, p.coordinates.z};
                items.OpenBeacon(p.coordinates.x, p.coordinates.y, p.coordinates.z);
            }
            if (slots.smithingOpen) {
                slots.chestTitle = "container.smithing_table";
                contents.block = {p.coordinates.x, p.coordinates.y, p.coordinates.z};
                items.SetChestSize(inventory::kSmithingSlots);
                game.Carried().window.chestJustOpened = true;
                std::ranges::fill(slots.chest, session::ItemStackInfo{});
                std::ranges::fill(items.chestRaw, ItemV4{});
            }
            if (p.windowType == WindowType::Furnace || p.windowType == WindowType::BlastFurnace ||
                p.windowType == WindowType::Smoker) {
                slots.furnaceKind = p.windowType == WindowType::Furnace        ? 0
                                    : p.windowType == WindowType::BlastFurnace ? 1
                                                                               : 2;
                contents.block = {p.coordinates.x, p.coordinates.y, p.coordinates.z};
                items.SetChestSize(3);
                items.chestWindow = static_cast<int>(p.windowId);
                game.Carried().window.chestJustOpened = true;
                for (int c = 0; c < 3; c++) {
                    slots.chest[c] = session::ItemStackInfo{};
                    items.chestRaw[c] = ItemV4{};
                }
                items.ApplyPendingWindow();
                game.ServerUi().windowData.erase(items.chestWindow);
            }

            const auto wt = p.windowType;

            const auto requested = std::exchange(items.ownInventoryAskedAt, std::nullopt);
            const bool unwanted = std::exchange(items.ownInventoryUnwanted, false);
            // A change of the world can hold back the window of a screen that it closed.
            const auto patience = std::chrono::seconds(unwanted ? 30 : 3);
            const bool ownInventory = wt == WindowType::Inventory && requested &&
                                      std::chrono::steady_clock::now() - *requested < patience;

            const bool actorInventory =
                wt == WindowType::Inventory && static_cast<int>(p.windowId) != 0 && !ownInventory;

            const bool actorOwned = actorInventory || (wt == WindowType::Container &&
                                                       p.runtimeEntityId != -1 && p.runtimeEntityId != 0);
            const bool plainContainer = wt == WindowType::Container || wt == WindowType::MinecartChest ||
                                        wt == WindowType::ChestBoat || wt == WindowType::Hopper ||
                                        wt == WindowType::Dropper || wt == WindowType::Dispenser ||
                                        actorInventory;
            if (!plainContainer && !ownInventory && wt != WindowType::Horse && wt != WindowType::Workbench &&
                slots.furnaceKind < 0 && !slots.smithingOpen && !slots.beaconOpen)
                Log("bedrock", "container open window {} type {} (unhandled)", static_cast<int>(p.windowId),
                    static_cast<int>(wt));
            if (plainContainer) {
                bool loaded = false;

                const std::string name =
                    actorOwned ? std::string()
                               : BlockRegistry::Instance().Name(game.NetLevel().GetBlock(
                                     p.coordinates.x, p.coordinates.y, p.coordinates.z, loaded));
                const auto has = [&](const char* s) {
                    return name.contains(s);
                };
                items.chestSlotType = has("shulker_box") ? ContainerSlotType::Shulker
                                      : has("barrel")    ? ContainerSlotType::Barrel
                                                         : ContainerSlotType::Container;
                if (wt == WindowType::Container) {
                    if (has("ender_chest"))
                        contents.type = "ender_chest";
                    else if (has("shulker_box"))
                        contents.type = "shulker_box";
                    else if (has("barrel"))
                        contents.type = "barrel";
                    else if (has("hopper"))
                        contents.type = "hopper";
                    else if (has("dropper"))
                        contents.type = "dropper";
                    else if (has("dispenser"))
                        contents.type = "dispenser";
                }
                const auto& type = contents.type;
                if (type == "hopper" || type == "dropper" || type == "dispenser" || type == "barrel")
                    slots.chestTitle = "container." + type;
                else if (type == "ender_chest")
                    slots.chestTitle = "container.enderchest";
                else if (type == "shulker_box")
                    slots.chestTitle = "container.shulkerbox";
                else
                    slots.chestTitle = "container.chest";
                if (!actorOwned && wt != WindowType::MinecartChest && wt != WindowType::ChestBoat)
                    contents.block = {p.coordinates.x, p.coordinates.y, p.coordinates.z};
                slots.chestFitRows = actorOwned;
                if (actorOwned) {

                    entity::Entity holder;
                    if ((game.Entities().FindUnique(p.runtimeEntityId, holder) ||
                         game.Entities().Find(static_cast<uint64_t>(p.runtimeEntityId), holder)) &&
                        !holder.nameTag.empty())
                        slots.chestTitle = holder.nameTag.substr(0, holder.nameTag.find('\n'));
                } else if (wt != WindowType::MinecartChest && wt != WindowType::ChestBoat) {
                    BlockEntity block;
                    if (game.BlockEntities().Get(p.coordinates.x, p.coordinates.y, p.coordinates.z, block))
                        slots.chestCustomName = std::move(block.customName);
                }
                slots.chestOpen = true;
                items.SetChestSize(27);
                items.chestWindow = static_cast<int>(p.windowId);
                game.Carried().window.chestJustOpened = true;
                std::ranges::fill(slots.chest, session::ItemStackInfo{});
                std::ranges::fill(items.chestRaw, ItemV4{});
                // Contents that came before this open (some servers send them first).
                items.ApplyPendingWindow();
            }
            if (game.Carried().window.workbenchOpen) {
                game.Carried().window.workbenchJustOpened = true;
                for (int i = 0; i < 9; ++i) {
                    slots.work[i] = {};
                    items.extraRaw[inventory::kWork0 - 36 + i] = {};
                }
            }
            items.RecomputeOutput();
            items.FinishOffhandSwap(ownInventory);
            if (ownInventory && unwanted)
                items.Close();
        });
        // 26.70 virtual containers: a chest-like window with no block or entity behind it
        // (server menus such as shops). Its contents come with the open packet.
        game.On<VirtualContainerOpenPacket>([&game](const VirtualContainerOpenPacket& p) {
            auto& items = game.inventoryState;

            if (game.Movement().runtimeId == 0)
                return;
            game.ClearLectern();
            Log("bedrock", "virtual container open window {} session {} slots {}",
                static_cast<int>(p.windowId), p.sessionId, p.content.size());
            ++items.containerGeneration;
            items.queue.clear();
            items.closeWanted = false;
            for (int a = inventory::kCraft0; a < inventory::kTotal; ++a)
                ++items.itemSlotRevisions[a];
            items.inventoryWindow = static_cast<int>(p.windowId);
            items.inventoryWindowType = WindowType::Container;
            items.virtualContainerSession = p.sessionId;
            items.virtualCloseRequested = false;
            items.serverClosedInventory = false;
            items.serverCloseWindowType = WindowType::None;
            game.Carried().window.open = true;
            game.Carried().window.workbenchOpen = false;
            game.Carried().inventory.horseOpen = false;
            game.Carried().inventory.furnaceKind = -1;
            game.Carried().inventory.smithingOpen = false;
            game.Carried().inventory.beaconOpen = false;
            items.chestSlotType = ContainerSlotType::VirtualContainer;
            game.Carried().contents.type = "virtual";
            game.Carried().contents.block.reset();
            game.Carried().inventory.chestTitle = p.title.empty() ? "container.chest" : p.title;
            game.Carried().inventory.chestCustomName.clear();
            game.Carried().inventory.chestFitRows = true;
            game.Carried().inventory.chestOpen = true;
            game.Carried().inventory.virtualContainer = true;
            items.SetChestSize(
                p.content.empty()
                    ? 27
                    : static_cast<int>(std::min(p.content.size(), size_t{inventory::kMaxContainerSlots})));
            items.chestWindow = static_cast<int>(p.windowId);
            game.Carried().window.chestJustOpened = true;
            for (int c = 0; c < static_cast<int>(items.chestRaw.size()); c++) {
                items.chestRaw[c] = c < static_cast<int>(p.content.size()) ? p.content[c] : ItemV4{};
                game.Carried().inventory.chest[c] = items.ConvertItemStack(items.chestRaw[c]);
            }
            if (!p.content.empty())
                ++game.Carried().contents.serial;
            items.ApplyPendingWindow();
        });
        game.On<VirtualContainerClosePacket>([&game](const VirtualContainerClosePacket& p) {
            auto& items = game.inventoryState;

            if (game.Movement().runtimeId == 0)
                return;
            Log("bedrock", "virtual container close session {} kind {}", p.sessionId,
                static_cast<int>(p.kind));
            if (p.kind != VirtualContainerClosePacketKind::Request || !game.Carried().window.open ||
                !items.virtualContainerSession || *items.virtualContainerSession != p.sessionId)
                return;
            // The server asks to close the menu: the screen closes and confirms it.
            items.virtualCloseRequested = true;
            items.serverClosedInventory = true;
            items.serverCloseWindowType = items.inventoryWindowType;
        });
        game.On<ContainerClosePacket>([&game](const ContainerClosePacket& p) {
            auto& items = game.inventoryState;

            if (game.Movement().runtimeId == 0)
                return;
            Log("bedrock", "container close window {}{}", static_cast<int>(p.windowId),
                (p.server ? " (server)" : ""));
            if (game.lectern && game.lectern->windowId == p.windowId) {
                if (p.server) {
                    game.ClearLectern();
                    game.Send(ContainerClosePacket{p.windowId, WindowType::None, false});
                }
                return;
            }
            if (!game.Carried().window.open)
                return;
            const bool asked =
                items.ownInventoryAskedAt &&
                std::chrono::steady_clock::now() - *items.ownInventoryAskedAt < std::chrono::seconds(3);
            if (p.server && asked && p.windowType == WindowType::Inventory &&
                items.inventoryWindowType == WindowType::Inventory) {
                // The server still had an inventory open and replaces it by the one that was asked for. The
                // screen belongs to the new one and stays.
                items.SendCloseNow();
                return;
            }
            if (p.server) {
                // The native handler requests a screen close. The screen
                // controller checks the container type, and deleting the
                // current manager sends the one ordinary close response.
                items.serverClosedInventory = true;
                items.serverCloseWindowType = p.windowType;
                return;
            }
            // A response while a manager still exists is a protocol violation,
            // not an instruction to close it. Native 2193 deliberately names
            // the warning packet itself as the cause and does not compare IDs.
            PacketViolationWarningPacket warning;
            warning.violationType = static_cast<PacketViolationWarningPacketViolationType>(-1);
            warning.severity = PacketViolationWarningPacketSeverity::Warning;
            warning.packetId = PacketViolationWarningPacket::kId;
            warning.reason =
                "Server sent a ContainerClosePacket response packet when it should have sent the server initiated packet";
            game.Send(warning);
        });
    }

}
