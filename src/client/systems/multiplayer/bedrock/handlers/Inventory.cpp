#include "network/java/1.12.2/Java1122Registry.hpp"
#include "client/systems/text/ChatFormat.hpp"
#include <set>
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "client/systems/multiplayer/ItemDamage.hpp"
#include <array>
#include "util/Env.hpp"
#include <cstdlib>
#include "client/systems/multiplayer/GameSession.hpp"
#include "world/movement/PlayerPhysics.hpp"
#include "world/movement/PerlinStatusEffect.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string_view>
#include "util/Log.hpp"

namespace perlin {
    using namespace proto;

    void bedrock::InventoryState::StoreInventoryItems(WindowIDVarint window,
                                                      const std::optional<FullContainerName>& container,
                                                      int firstSlot, const std::vector<ItemV4>& items,
                                                      bool whole) {
        if (firstSlot < 0 || firstSlot > 255 || items.size() > 256)
            return;
        std::lock_guard lock(game.statusMutex);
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
        const bool mainOnly = type == ContainerSlotType::Inventory && whole && items.size() == 27;
        const bool uiWindow = window == WindowIDVarint::Ui || type == ContainerSlotType::Cursor ||
                              type == ContainerSlotType::CraftingInput ||
                              type == ContainerSlotType::CraftingOutput ||
                              type == ContainerSlotType::CreativeOutput;
        const bool explicitPlayer =
            container &&
            (type == ContainerSlotType::Hotbar || type == ContainerSlotType::Inventory ||
             type == ContainerSlotType::HotbarAndInventory || type == ContainerSlotType::Offhand ||
             type == ContainerSlotType::Armor || type == ContainerSlotType::Cursor ||
             type == ContainerSlotType::CraftingInput || type == ContainerSlotType::CraftingOutput ||
             type == ContainerSlotType::CreativeOutput);
        const bool horseWin = !explicitPlayer && game.inventory.horseOpen && horseWindow > 0 &&
                              static_cast<int>(window) == horseWindow;
        const bool chestWin = !explicitPlayer &&
                              (game.inventory.chestOpen || game.inventory.furnaceKind >= 0) &&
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
            }
            if (whole)
                pending.size = static_cast<int>(items.size());
            for (size_t i = 0; i < items.size(); i++) {
                const int c = firstSlot + static_cast<int>(i);
                if (c >= 0 && c < inventory::kChestCount) {
                    pending.slots[c] = items[i];
                    pending.size = std::max(pending.size, c + 1);
                }
            }
            pending.at = now;
            if (debug)
                Log("inv", "held {} item(s) for window {} until it opens", items.size(), windowNumber);
            return;
        }
        if (chestWin && whole && game.inventory.furnaceKind < 0) {
            game.inventory.chestSlots = std::clamp(static_cast<int>(items.size()), 0, inventory::kChestCount);
            for (int c = game.inventory.chestSlots; c < inventory::kChestCount; ++c) {
                game.inventory.chest[c] = {};
                chestRaw[c] = {};
                ++itemSlotRevisions[inventory::kChest0 + c];
            }
            int filled = 0;
            for (const ItemV4& it : items)
                filled += it.networkId != 0 ? 1 : 0;
            Log("inventory", "window {} content: {} slots, {} filled", chestWindow, items.size(), filled);
        }
        for (size_t i = 0; i < items.size(); i++) {
            if (chestWin) {
                const int c = firstSlot + static_cast<int>(i);
                if (c >= 0 && c < inventory::kChestCount) {
                    game.inventory.chest[c] = ConvertItemStack(items[i]);
                    chestRaw[c] = items[i];
                    ++itemSlotRevisions[inventory::kChest0 + c];
                }
                continue;
            }
            if (horseWin) {
                const int rawSlot = firstSlot + static_cast<int>(i);
                const int h = type == ContainerSlotType::HorseEquip  ? rawSlot
                              : type == ContainerSlotType::Container ? rawSlot + 2
                                                                     : rawSlot;
                if (h >= 0 && h < inventory::kHorseCount) {
                    game.inventory.horse[h] = ConvertItemStack(items[i]);
                    horseRaw[h] = items[i];
                    ++itemSlotRevisions[inventory::kHorse0 + h];
                    if (h >= 2)
                        game.inventory.horseChestSlots = std::max(game.inventory.horseChestSlots, h - 1);
                }
                continue;
            }
            const int slot = firstSlot + static_cast<int>(i) +
                             (type == ContainerSlotType::Inventory && !whole && firstSlot < 27 ? 9 : 0);
            const session::ItemStackInfo info = ConvertItemStack(items[i]);
            if (uiWindow) {
                int addr = -1;
                if (type == ContainerSlotType::Cursor ||
                    (window == WindowIDVarint::Ui && !container && slot == 0))
                    addr = inventory::kCursor;
                else if (slot >= 28 && slot <= 31 &&
                         (type == ContainerSlotType::CraftingInput || window == WindowIDVarint::Ui))
                    addr = inventory::kCraft0 + slot - 28;
                else if (slot >= 32 && slot <= 40 &&
                         (type == ContainerSlotType::CraftingInput || window == WindowIDVarint::Ui))
                    addr = inventory::kWork0 + slot - 32;
                else if (type == ContainerSlotType::CraftingOutput ||
                         type == ContainerSlotType::CreativeOutput)
                    addr = inventory::kOutput;
                if (addr >= 0) {
                    InfoLocked(addr) = info;
                    RawLocked(addr) = items[i];
                    ++itemSlotRevisions[addr];
                    if (game.IsCraftAddr(addr))
                        RecomputeOutputLocked();
                }
            } else if (offhand) {
                if (slot == 0 || (container && type == ContainerSlotType::Offhand && slot == 1)) {
                    game.inventory.offhand = info;
                    extraRaw[inventory::kOffhand - 36] = items[i];
                    ++itemSlotRevisions[inventory::kOffhand];
                }
            } else if (armor) {
                if (slot >= 0 && slot < 4) {
                    game.inventory.armor[slot] = info;
                    extraRaw[inventory::kArmor0 - 36 + slot] = items[i];
                    ++itemSlotRevisions[inventory::kArmor0 + slot];
                }
            } else if (playerInventory && window != WindowIDVarint::Ui) {
                const auto stamp = std::chrono::steady_clock::now();
                if (mainOnly) {
                    if (slot >= 0 && slot < 27) {
                        game.inventory.main[slot] = info;
                        inventoryRaw[slot + 9] = items[i];
                        serverAt[slot + 9] = stamp;
                        ++itemSlotRevisions[slot + 9];
                    }
                } else if (slot >= 0 && slot < 9) {
                    game.inventory.hotbar[slot] = info;
                    inventoryRaw[slot] = items[i];
                    serverAt[slot] = stamp;
                    ++itemSlotRevisions[slot];
                } else if (slot >= 9 && slot < 36) {
                    game.inventory.main[slot - 9] = info;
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
                                                    std::vector<ItemV4>{p.item}, false);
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
                                                        std::vector<ItemV4>{a.newItem}, false);
            }
        });

        game.On<ItemStackResponsePacket>([&game](const ItemStackResponsePacket& p) {
            auto& items = game.inventoryState;
            auto& slots = game.inventory;

            {
                std::lock_guard lock(game.statusMutex);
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
                    if (r.status != ItemStackResponsesEntryStatus::Ok) {
                        if (before) {
                            items.RollbackInventoryLocked(*before);
                            items.queue.clear();
                        }
                        Log("inventory", "request {} rejected, status {}", r.requestId,
                            static_cast<int>(r.status));
                    } else if (r.containers) {
                        for (const auto& c : *r.containers) {
                            for (const auto& s : c.slots) {
                                const int slot = perlin::inventory::ResponseAddress(
                                    c.slotType.containerId, s.slot,
                                    {slots.chestOpen, slots.horseOpen, slots.furnaceKind});
                                if (slot < 0)
                                    continue;
                                if (before &&
                                    (before->stateRevision != items.itemStateRevision ||
                                     (slot >= inventory::kCraft0 &&
                                      before->containerGeneration != items.containerGeneration) ||
                                     before->journal.revision[slot] != items.itemSlotRevisions[slot]))
                                    continue;
                                auto& info = items.InfoLocked(slot);
                                auto& raw = items.RawLocked(slot);
                                if (s.count == 0) {
                                    info = {};
                                    raw = {};
                                } else {
                                    // A response carries counts and IDs, not an item descriptor.
                                    // Never fabricate an item of unknown type from it.
                                    if (raw.networkId == 0 && before) {
                                        const auto& old = before->Raw(slot);
                                        if (old.networkId && s.itemStackId && old.stackId == s.itemStackId) {
                                            raw = old;
                                            info = before->Info(slot);
                                        }
                                    }
                                    if (raw.networkId == 0)
                                        continue;
                                    info.count = s.count;
                                    raw.count = s.count;
                                    if (s.itemStackId) {
                                        raw.stackId = s.itemStackId;
                                        raw.hasStackId = true;
                                    }
                                }
                                ++items.itemSlotRevisions[slot];
                            }
                        }
                        items.RecomputeOutputLocked();
                    }
                    if (debug && r.status == ItemStackResponsesEntryStatus::Ok)
                        Log("inventory", "request {} ok", r.requestId);
                    items.snapshots.erase(r.requestId);
                    items.inFlight.erase(r.requestId);
                    items.summaries.erase(r.requestId);
                }
            }
            game.PumpInventory();
        });

        game.On<CreativeContentPacket>([&game](const CreativeContentPacket& p) {
            auto& items = game.inventoryState;

            std::lock_guard lock(game.statusMutex);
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
            next.version = game.creative.version + 1;
            game.creative = std::move(next);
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
            const auto outInfo = [&game](const ItemLegacy& o) {
                session::ItemStackInfo info;
                const auto it = game.inventoryState.itemNames.find(o.networkId);
                if (o.networkId != 0 && o.count > 0) {
                    info.name = it == game.inventoryState.itemNames.end() ? std::string("minecraft:unknown")
                                                                          : it->second;
                    info.count = o.count;
                    info.aux = static_cast<int>(o.metadata);
                    info.blockRuntimeId = static_cast<uint32_t>(o.blockRuntimeId);
                }
                return info;
            };
            const auto outRaw = [](const ItemLegacy& o) {
                ItemV4 raw;
                raw.networkId = static_cast<int16_t>(o.networkId);
                raw.count = o.count;
                raw.metadata = o.metadata;
                raw.blockRuntimeId = static_cast<uint32_t>(o.blockRuntimeId);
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
                ri.outInfo = outInfo(r.output[0]);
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
                ri.outInfo = outInfo(r.output[0]);
                ri.netId = r.networkId;
                list.push_back(std::move(ri));
            }
            std::lock_guard lock(game.statusMutex);
            items.craftedRecipe = -1;
            if (p.clearRecipes)
                items.recipes.clear();
            for (auto& r : list)
                items.recipes.push_back(std::move(r));
            Log("inventory", "{} crafting-table recipes", items.recipes.size());
        });

        game.On<UnlockedRecipesPacket>([&game](const UnlockedRecipesPacket& p) {
            if (game.motionState.runtimeId == 0)
                return;
            std::lock_guard lock(game.statusMutex);
            game.inventoryState.recipeUnlocks.Apply(
                static_cast<uint32_t>(p.unlockType), p.recipes, [&game](const std::string& id) {
                    return std::ranges::any_of(game.inventoryState.recipes,
                                               [&](const bedrock::InventoryState::RecipeInfo& recipe) {
                                                   return recipe.id == id;
                                               });
                });
        });
    }

    void bedrock::Handlers::BindContainer(GameSession& game) {
        game.On<ContainerOpenPacket>([&game](const ContainerOpenPacket& p) {
            auto& items = game.inventoryState;
            auto& slots = game.inventory;

            if (game.motionState.runtimeId == 0)
                return;
            Log("bedrock", "container open window {} type {}", static_cast<int>(p.windowId),
                static_cast<int>(p.windowType));
            std::lock_guard lock(game.statusMutex);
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
            game.inventoryWindow.open = true;
            game.inventoryWindow.workbenchOpen = p.windowType == WindowType::Workbench;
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
            slots.chestOpen = false;
            slots.chestFitRows = false;
            slots.furnaceKind = -1;
            items.chestWindow = -1;
            if (p.windowType == WindowType::Furnace || p.windowType == WindowType::BlastFurnace ||
                p.windowType == WindowType::Smoker) {
                slots.furnaceKind = p.windowType == WindowType::Furnace        ? 0
                                    : p.windowType == WindowType::BlastFurnace ? 1
                                                                               : 2;
                slots.chestSlots = 3;
                items.chestWindow = static_cast<int>(p.windowId);
                game.inventoryWindow.chestJustOpened = true;
                for (int c = 0; c < 3; c++) {
                    slots.chest[c] = session::ItemStackInfo{};
                    items.chestRaw[c] = ItemV4{};
                }
                std::lock_guard<std::mutex> lk(game.worldExtraMutex);
                game.serverUi.windowData.erase(items.chestWindow);
            }

            const auto wt = p.windowType;

            const auto requested = std::exchange(items.ownInventoryAskedAt, std::nullopt);
            const bool ownInventory = wt == WindowType::Inventory && requested &&
                                      std::chrono::steady_clock::now() - *requested < std::chrono::seconds(3);

            const bool actorInventory =
                wt == WindowType::Inventory && static_cast<int>(p.windowId) != 0 && !ownInventory;

            const bool actorOwned = actorInventory || (wt == WindowType::Container &&
                                                       p.runtimeEntityId != -1 && p.runtimeEntityId != 0);
            const bool plainContainer = wt == WindowType::Container || wt == WindowType::MinecartChest ||
                                        wt == WindowType::ChestBoat || wt == WindowType::Hopper ||
                                        wt == WindowType::Dropper || wt == WindowType::Dispenser ||
                                        actorInventory;
            if (!plainContainer && !ownInventory && wt != WindowType::Horse && wt != WindowType::Workbench &&
                slots.furnaceKind < 0)
                Log("bedrock", "container open window {} type {} (unhandled)", static_cast<int>(p.windowId),
                    static_cast<int>(wt));
            if (plainContainer) {
                bool loaded = false;

                const std::string name =
                    actorOwned ? std::string()
                               : BlockPalette::Instance().Name(game.netLevel.GetBlock(
                                     p.coordinates.x, p.coordinates.y, p.coordinates.z, loaded));
                const auto has = [&](const char* s) {
                    return name.contains(s);
                };
                items.chestSlotType = has("shulker_box") ? ContainerSlotType::Shulker
                                      : has("barrel")    ? ContainerSlotType::Barrel
                                                         : ContainerSlotType::Container;
                slots.chestTitle = has("ender_chest")   ? "container.enderchest"
                                   : has("shulker_box") ? "container.shulkerBox"
                                   : has("barrel")      ? "container.barrel"
                                                        : "container.chest";
                slots.chestFitRows = actorOwned;
                if (actorOwned) {

                    entity::Entity holder;
                    if ((game.entities.FindUnique(p.runtimeEntityId, holder) ||
                         game.entities.Find(static_cast<uint64_t>(p.runtimeEntityId), holder)) &&
                        !holder.nameTag.empty())
                        slots.chestTitle = holder.nameTag.substr(0, holder.nameTag.find('\n'));
                }
                slots.chestOpen = true;
                slots.chestSlots = 27;
                items.chestWindow = static_cast<int>(p.windowId);
                game.inventoryWindow.chestJustOpened = true;
                for (int c = 0; c < inventory::kChestCount; c++) {
                    slots.chest[c] = session::ItemStackInfo{};
                    items.chestRaw[c] = ItemV4{};
                }
                // Contents that came before this open (some servers send them first).
                if (auto held = items.pendingWindows.find(items.chestWindow);
                    held != items.pendingWindows.end()) {
                    if (std::chrono::steady_clock::now() - held->second.at < std::chrono::seconds(5)) {
                        for (const auto& [c, raw] : held->second.slots) {
                            slots.chest[c] = items.ConvertItemStack(raw);
                            items.chestRaw[c] = raw;
                        }
                        if (held->second.size > 0)
                            slots.chestSlots = std::clamp(held->second.size, 0, inventory::kChestCount);
                        Log("inventory", "window {}: applied {} item(s) sent before it opened",
                            items.chestWindow, held->second.slots.size());
                    }
                    items.pendingWindows.erase(held);
                }
            }
            if (game.inventoryWindow.workbenchOpen) {
                game.inventoryWindow.workbenchJustOpened = true;
                for (int i = 0; i < 9; ++i) {
                    slots.work[i] = {};
                    items.extraRaw[inventory::kWork0 - 36 + i] = {};
                }
                items.RecomputeOutputLocked();
            }
        });
        // 26.70 virtual containers: a chest-like window with no block or entity behind it
        // (server menus such as shops). Its contents come with the open packet.
        game.On<VirtualContainerOpenPacket>([&game](const VirtualContainerOpenPacket& p) {
            auto& items = game.inventoryState;

            if (game.motionState.runtimeId == 0)
                return;
            Log("bedrock", "virtual container open window {} session {} slots {}",
                static_cast<int>(p.windowId), p.sessionId, p.content.size());
            std::lock_guard lock(game.statusMutex);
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
            game.inventoryWindow.open = true;
            game.inventoryWindow.workbenchOpen = false;
            game.inventory.horseOpen = false;
            game.inventory.furnaceKind = -1;
            items.chestSlotType = ContainerSlotType::VirtualContainer;
            game.inventory.chestTitle = p.title.empty() ? "container.chest" : p.title;
            game.inventory.chestFitRows = true;
            game.inventory.chestOpen = true;
            game.inventory.chestSlots =
                p.content.empty() ? 27
                                  : std::clamp(static_cast<int>(p.content.size()), 0, inventory::kChestCount);
            items.chestWindow = static_cast<int>(p.windowId);
            game.inventoryWindow.chestJustOpened = true;
            for (int c = 0; c < inventory::kChestCount; c++) {
                items.chestRaw[c] = c < static_cast<int>(p.content.size()) ? p.content[c] : ItemV4{};
                game.inventory.chest[c] = items.ConvertItemStack(items.chestRaw[c]);
            }
            if (auto held = items.pendingWindows.find(items.chestWindow);
                held != items.pendingWindows.end()) {
                if (std::chrono::steady_clock::now() - held->second.at < std::chrono::seconds(5)) {
                    game.inventory.chestSlots = std::max(game.inventory.chestSlots, held->second.size);
                    for (const auto& [c, raw] : held->second.slots) {
                        game.inventory.chest[c] = items.ConvertItemStack(raw);
                        items.chestRaw[c] = raw;
                    }
                }
                items.pendingWindows.erase(held);
            }
        });
        game.On<VirtualContainerClosePacket>([&game](const VirtualContainerClosePacket& p) {
            auto& items = game.inventoryState;

            if (game.motionState.runtimeId == 0)
                return;
            Log("bedrock", "virtual container close session {} kind {}", p.sessionId,
                static_cast<int>(p.kind));
            std::lock_guard lock(game.statusMutex);
            if (p.kind != VirtualContainerClosePacketKind::Request || !game.inventoryWindow.open ||
                !items.virtualContainerSession || *items.virtualContainerSession != p.sessionId)
                return;
            // The server asks to close the menu: the screen closes and confirms it.
            items.virtualCloseRequested = true;
            items.serverClosedInventory = true;
            items.serverCloseWindowType = items.inventoryWindowType;
        });
        game.On<ContainerClosePacket>([&game](const ContainerClosePacket& p) {
            auto& items = game.inventoryState;

            if (game.motionState.runtimeId == 0)
                return;
            Log("bedrock", "container close window {}{}", static_cast<int>(p.windowId),
                (p.server ? " (server)" : ""));
            {
                std::lock_guard lock(game.statusMutex);
                if (!game.inventoryWindow.open)
                    return;
                if (p.server) {
                    // The native handler requests a screen close. The screen
                    // controller checks the container type, and deleting the
                    // current manager sends the one ordinary close response.
                    items.serverClosedInventory = true;
                    items.serverCloseWindowType = p.windowType;
                    return;
                }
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
