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

    void GameSession::StoreInventoryItems(WindowIDVarint window,
                                          const std::optional<FullContainerName>& container, int firstSlot,
                                          const std::vector<ItemV4>& items, bool whole) {
        if (firstSlot < 0 || firstSlot > 255 || items.size() > 256)
            return;
        std::lock_guard lock(statusMutex);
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
        const bool horseWin = !explicitPlayer && inventory.horseOpen && inventoryState.horseWindow > 0 &&
                              static_cast<int>(window) == inventoryState.horseWindow;
        const bool chestWin = !explicitPlayer && (inventory.chestOpen || inventory.furnaceKind >= 0) &&
                              inventoryState.chestWindow >= 0 &&
                              static_cast<int>(window) == inventoryState.chestWindow;
        // A container window (1..99) that is not open yet: keep its items for the coming open.
        const int windowNumber = static_cast<int>(window);
        if (!chestWin && !horseWin && !uiWindow && !offhand && !armor && !playerInventory &&
            windowNumber > 0 && windowNumber < 100) {
            PendingWindow& pending = inventoryState.pendingWindows[windowNumber];
            const auto now = std::chrono::steady_clock::now();
            if (whole || now - pending.at > std::chrono::seconds(5)) {
                pending.slots.clear();
                pending.size = 0;
            }
            if (whole)
                pending.size = static_cast<int>(items.size());
            for (size_t i = 0; i < items.size(); i++) {
                const int c = firstSlot + static_cast<int>(i);
                if (c >= 0 && c < kInvChestCount) {
                    pending.slots[c] = items[i];
                    pending.size = std::max(pending.size, c + 1);
                }
            }
            pending.at = now;
            if (debug)
                Log("inv", "held {} item(s) for window {} until it opens", items.size(), windowNumber);
            return;
        }
        if (chestWin && whole && inventory.furnaceKind < 0) {
            inventory.chestSlots = std::clamp(static_cast<int>(items.size()), 0, kInvChestCount);
            for (int c = inventory.chestSlots; c < kInvChestCount; ++c) {
                inventory.chest[c] = {};
                inventoryState.chestRaw[c] = {};
                ++inventoryState.itemSlotRevisions[kInvChest0 + c];
            }
            int filled = 0;
            for (const ItemV4& it : items)
                filled += it.networkId != 0 ? 1 : 0;
            Log("inventory", "window {} content: {} slots, {} filled", inventoryState.chestWindow,
                items.size(), filled);
        }
        for (size_t i = 0; i < items.size(); i++) {
            if (chestWin) {
                const int c = firstSlot + static_cast<int>(i);
                if (c >= 0 && c < kInvChestCount) {
                    inventory.chest[c] = ConvertItemStack(items[i]);
                    inventoryState.chestRaw[c] = items[i];
                    ++inventoryState.itemSlotRevisions[kInvChest0 + c];
                }
                continue;
            }
            if (horseWin) {
                const int rawSlot = firstSlot + static_cast<int>(i);
                const int h = type == ContainerSlotType::HorseEquip  ? rawSlot
                              : type == ContainerSlotType::Container ? rawSlot + 2
                                                                     : rawSlot;
                if (h >= 0 && h < kInvHorseCount) {
                    inventory.horse[h] = ConvertItemStack(items[i]);
                    inventoryState.horseRaw[h] = items[i];
                    ++inventoryState.itemSlotRevisions[kInvHorse0 + h];
                    if (h >= 2)
                        inventory.horseChestSlots = std::max(inventory.horseChestSlots, h - 1);
                }
                continue;
            }
            const int slot = firstSlot + static_cast<int>(i) +
                             (type == ContainerSlotType::Inventory && !whole && firstSlot < 27 ? 9 : 0);
            const ItemStackInfo info = ConvertItemStack(items[i]);
            if (uiWindow) {
                int addr = -1;
                if (type == ContainerSlotType::Cursor ||
                    (window == WindowIDVarint::Ui && !container && slot == 0))
                    addr = kInvCursor;
                else if (slot >= 28 && slot <= 31 &&
                         (type == ContainerSlotType::CraftingInput || window == WindowIDVarint::Ui))
                    addr = kInvCraft0 + slot - 28;
                else if (slot >= 32 && slot <= 40 &&
                         (type == ContainerSlotType::CraftingInput || window == WindowIDVarint::Ui))
                    addr = kInvWork0 + slot - 32;
                else if (type == ContainerSlotType::CraftingOutput ||
                         type == ContainerSlotType::CreativeOutput)
                    addr = kInvOutput;
                if (addr >= 0) {
                    InvInfoLocked(addr) = info;
                    InvRawLocked(addr) = items[i];
                    ++inventoryState.itemSlotRevisions[addr];
                    if (IsCraftAddr(addr))
                        InvRecomputeOutputLocked();
                }
            } else if (offhand) {
                if (slot == 0 || (container && type == ContainerSlotType::Offhand && slot == 1)) {
                    inventory.offhand = info;
                    inventoryState.extraRaw[kInvOffhand - 36] = items[i];
                    ++inventoryState.itemSlotRevisions[kInvOffhand];
                }
            } else if (armor) {
                if (slot >= 0 && slot < 4) {
                    inventory.armor[slot] = info;
                    inventoryState.extraRaw[kInvArmor0 - 36 + slot] = items[i];
                    ++inventoryState.itemSlotRevisions[kInvArmor0 + slot];
                }
            } else if (playerInventory && window != WindowIDVarint::Ui) {
                const auto stamp = std::chrono::steady_clock::now();
                if (mainOnly) {
                    if (slot >= 0 && slot < 27) {
                        inventory.main[slot] = info;
                        inventoryState.inventoryRaw[slot + 9] = items[i];
                        inventoryState.serverAt[slot + 9] = stamp;
                        ++inventoryState.itemSlotRevisions[slot + 9];
                    }
                } else if (slot >= 0 && slot < 9) {
                    inventory.hotbar[slot] = info;
                    inventoryState.inventoryRaw[slot] = items[i];
                    inventoryState.serverAt[slot] = stamp;
                    ++inventoryState.itemSlotRevisions[slot];
                } else if (slot >= 9 && slot < 36) {
                    inventory.main[slot - 9] = info;
                    inventoryState.inventoryRaw[slot] = items[i];
                    inventoryState.serverAt[slot] = stamp;
                    ++inventoryState.itemSlotRevisions[slot];
                }
            }
        }
    }

    void GameSession::RegisterInventoryHandlers() {
        On<InventoryContentPacket>([this](const InventoryContentPacket& p) {
            StoreInventoryItems(p.windowId, p.container, 0, p.input, true);
        });
        On<InventorySlotPacket>([this](const InventorySlotPacket& p) {
            StoreInventoryItems(p.windowId, p.container, static_cast<int>(p.slot),
                                std::vector<ItemV4>{p.item}, false);
        });

        On<InventoryTransactionPacket>([this](const InventoryTransactionPacket& p) {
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
                StoreInventoryItems(w, std::nullopt, static_cast<int>(a.slot), std::vector<ItemV4>{a.newItem},
                                    false);
            }
        });

        On<ItemStackResponsePacket>([this](const ItemStackResponsePacket& p) {
            {
                std::lock_guard lock(statusMutex);
                static const bool debug = PERLIN_ENV("PERLIN_INV_DEBUG") != nullptr;
                for (const ItemStackResponsesEntry& r : p.responses) {
                    if (r.requestId >= 0 || (static_cast<uint32_t>(r.requestId) & 1u) == 0)
                        continue;
                    const auto snapshot = inventoryState.snapshots.find(r.requestId);
                    const InvSnapshot* before =
                        snapshot == inventoryState.snapshots.end() ? nullptr : &snapshot->second;
                    // Retired requests must not write into a newly opened window.
                    // Preserve authoritative unsolicited corrections when idle.
                    const bool retired = r.requestId <= session::InventoryState::kFirstStackRequestId &&
                                         r.requestId > inventoryState.nextStackRequestId;
                    if (!before && (retired || !inventoryState.inFlight.empty()))
                        continue;
                    if (r.status != ItemStackResponsesEntryStatus::Ok) {
                        if (before) {
                            RollbackInventoryLocked(*before);
                            inventoryState.queue.clear();
                        }
                        Log("inventory", "request {} rejected, status {}", r.requestId,
                            static_cast<int>(r.status));
                    } else if (r.containers) {
                        for (const auto& c : *r.containers) {
                            for (const auto& s : c.slots) {
                                const int slot = perlin::inventory::ResponseAddress(
                                    c.slotType.containerId, s.slot,
                                    {inventory.chestOpen, inventory.horseOpen, inventory.furnaceKind});
                                if (slot < 0)
                                    continue;
                                if (before &&
                                    (before->stateRevision != inventoryState.itemStateRevision ||
                                     (slot >= kInvCraft0 &&
                                      before->containerGeneration != inventoryState.containerGeneration) ||
                                     before->journal.revision[slot] !=
                                         inventoryState.itemSlotRevisions[slot]))
                                    continue;
                                auto& info = InvInfoLocked(slot);
                                auto& raw = InvRawLocked(slot);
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
                                ++inventoryState.itemSlotRevisions[slot];
                            }
                        }
                        InvRecomputeOutputLocked();
                    }
                    if (debug && r.status == ItemStackResponsesEntryStatus::Ok)
                        Log("inventory", "request {} ok", r.requestId);
                    inventoryState.snapshots.erase(r.requestId);
                    inventoryState.inFlight.erase(r.requestId);
                    inventoryState.summaries.erase(r.requestId);
                }
            }
            InvPump();
        });

        On<CreativeContentPacket>([this](const CreativeContentPacket& p) {
            std::lock_guard lock(statusMutex);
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
            CreativeCatalog next;
            inventoryState.creativeRaw.clear();
            for (const auto& g : p.groups) {
                CreativeGroup group;
                group.category = static_cast<int>(g.category);
                group.name = g.name;
                group.icon = ConvertItemStack(stack(g.iconItem));
                next.groups.push_back(std::move(group));
            }
            for (const auto& i : p.items) {
                CreativeItem item;
                item.entryId = i.entryId;
                ItemV4 raw = stack(i.item);
                item.info = ConvertItemStack(raw);
                item.group = i.groupIndex < p.groups.size() ? static_cast<int>(i.groupIndex) : -1;
                if (item.info.name.empty())
                    continue;
                inventoryState.creativeRaw[i.entryId] = std::move(raw);
                next.items.push_back(std::move(item));
            }
            next.version = creative.version + 1;
            creative = std::move(next);
        });

        On<CraftingDataPacket>([this](const CraftingDataPacket& p) {
            const auto ingredient = [](const RecipeIngredient& in) {
                RecipeIngredientInfo r;
                if (in.type == RecipeIngredientType::Valid &&
                    (in.descriptorType == "name" || in.descriptorType == "item_tag")) {
                    r.empty = false;
                    r.name = in.name;
                    r.tag = in.tag;
                    r.meta = in.metadata;
                }
                return r;
            };
            std::vector<RecipeInfo> list;
            const auto outInfo = [this](const ItemLegacy& o) {
                ItemStackInfo info;
                const auto it = inventoryState.itemNames.find(o.networkId);
                if (o.networkId != 0 && o.count > 0) {
                    info.name =
                        it == inventoryState.itemNames.end() ? std::string("minecraft:unknown") : it->second;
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
                RecipeInfo ri;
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
                RecipeInfo ri;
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
            std::lock_guard lock(statusMutex);
            inventoryState.craftedRecipe = -1;
            if (p.clearRecipes)
                inventoryState.recipes.clear();
            for (auto& r : list)
                inventoryState.recipes.push_back(std::move(r));
            Log("inventory", "{} crafting-table recipes", inventoryState.recipes.size());
        });

        On<UnlockedRecipesPacket>([this](const UnlockedRecipesPacket& p) {
            if (motionState.runtimeId == 0)
                return;
            std::lock_guard lock(statusMutex);
            inventoryState.recipeUnlocks.Apply(
                static_cast<uint32_t>(p.unlockType), p.recipes, [this](const std::string& id) {
                    return std::ranges::any_of(inventoryState.recipes, [&](const RecipeInfo& recipe) {
                        return recipe.id == id;
                    });
                });
        });
    }

    void GameSession::RegisterContainerHandlers() {
        On<ContainerOpenPacket>([this](const ContainerOpenPacket& p) {
            if (motionState.runtimeId == 0)
                return;
            Log("bedrock", "container open window {} type {}", static_cast<int>(p.windowId),
                static_cast<int>(p.windowType));
            std::lock_guard lock(statusMutex);
            // Window-scoped UI actions cannot be replayed in another container.
            ++inventoryState.containerGeneration;
            inventoryState.queue.clear();
            inventoryState.closeWanted = false;
            for (int a = kInvCraft0; a < kInvTotal; ++a)
                ++inventoryState.itemSlotRevisions[a];
            inventoryState.inventoryWindow = static_cast<int>(p.windowId);
            inventoryState.inventoryWindowType = p.windowType;
            inventoryState.virtualContainerSession.reset();
            inventoryState.virtualCloseRequested = false;
            inventoryState.serverClosedInventory = false;
            inventoryState.serverCloseWindowType = WindowType::None;
            inventoryState.inventoryOpen = true;
            inventoryState.workbenchOpen = p.windowType == WindowType::Workbench;
            if (p.windowType == WindowType::Horse) {
                inventory.horseOpen = true;
                inventory.horseChestSlots = 0;
                inventory.horseEntity = p.runtimeEntityId;
                inventoryState.horseWindow = static_cast<int>(p.windowId);
                inventoryState.horseJustOpened = true;
                for (int h = 0; h < kInvHorseCount; h++) {
                    inventory.horse[h] = ItemStackInfo{};
                    inventoryState.horseRaw[h] = ItemV4{};
                }
            } else {
                inventory.horseOpen = false;
            }
            inventory.chestOpen = false;
            inventory.chestFitRows = false;
            inventory.furnaceKind = -1;
            inventoryState.chestWindow = -1;
            if (p.windowType == WindowType::Furnace || p.windowType == WindowType::BlastFurnace ||
                p.windowType == WindowType::Smoker) {
                inventory.furnaceKind = p.windowType == WindowType::Furnace        ? 0
                                        : p.windowType == WindowType::BlastFurnace ? 1
                                                                                   : 2;
                inventory.chestSlots = 3;
                inventoryState.chestWindow = static_cast<int>(p.windowId);
                inventoryState.chestJustOpened = true;
                for (int c = 0; c < 3; c++) {
                    inventory.chest[c] = ItemStackInfo{};
                    inventoryState.chestRaw[c] = ItemV4{};
                }
                std::lock_guard<std::mutex> lk(worldExtraMutex);
                serverUi.windowData.erase(inventoryState.chestWindow);
            }

            const auto wt = p.windowType;

            const auto requested = std::exchange(inventoryState.ownInventoryAskedAt, std::nullopt);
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
                inventory.furnaceKind < 0)
                Log("bedrock", "container open window {} type {} (unhandled)", static_cast<int>(p.windowId),
                    static_cast<int>(wt));
            if (plainContainer) {
                bool loaded = false;

                const std::string name =
                    actorOwned ? std::string()
                               : BlockPalette::Instance().Name(netLevel.GetBlock(
                                     p.coordinates.x, p.coordinates.y, p.coordinates.z, loaded));
                const auto has = [&](const char* s) {
                    return name.contains(s);
                };
                inventoryState.chestSlotType = has("shulker_box") ? ContainerSlotType::Shulker
                                               : has("barrel")    ? ContainerSlotType::Barrel
                                                                  : ContainerSlotType::Container;
                inventory.chestTitle = has("ender_chest")   ? "container.enderchest"
                                       : has("shulker_box") ? "container.shulkerBox"
                                       : has("barrel")      ? "container.barrel"
                                                            : "container.chest";
                inventory.chestFitRows = actorOwned;
                if (actorOwned) {

                    entity::Entity holder;
                    if ((entities.FindUnique(p.runtimeEntityId, holder) ||
                         entities.Find(static_cast<uint64_t>(p.runtimeEntityId), holder)) &&
                        !holder.nameTag.empty())
                        inventory.chestTitle = holder.nameTag.substr(0, holder.nameTag.find('\n'));
                }
                inventory.chestOpen = true;
                inventory.chestSlots = 27;
                inventoryState.chestWindow = static_cast<int>(p.windowId);
                inventoryState.chestJustOpened = true;
                for (int c = 0; c < kInvChestCount; c++) {
                    inventory.chest[c] = ItemStackInfo{};
                    inventoryState.chestRaw[c] = ItemV4{};
                }
                // Contents that came before this open (some servers send them first).
                if (auto held = inventoryState.pendingWindows.find(inventoryState.chestWindow);
                    held != inventoryState.pendingWindows.end()) {
                    if (std::chrono::steady_clock::now() - held->second.at < std::chrono::seconds(5)) {
                        for (const auto& [c, raw] : held->second.slots) {
                            inventory.chest[c] = ConvertItemStack(raw);
                            inventoryState.chestRaw[c] = raw;
                        }
                        if (held->second.size > 0)
                            inventory.chestSlots = std::clamp(held->second.size, 0, kInvChestCount);
                        Log("inventory", "window {}: applied {} item(s) sent before it opened",
                            inventoryState.chestWindow, held->second.slots.size());
                    }
                    inventoryState.pendingWindows.erase(held);
                }
            }
            if (inventoryState.workbenchOpen) {
                inventoryState.workbenchJustOpened = true;
                for (int i = 0; i < 9; ++i) {
                    inventory.work[i] = {};
                    inventoryState.extraRaw[kInvWork0 - 36 + i] = {};
                }
                InvRecomputeOutputLocked();
            }
        });
        // 26.70 virtual containers: a chest-like window with no block or entity behind it
        // (server menus such as shops). Its contents come with the open packet.
        On<VirtualContainerOpenPacket>([this](const VirtualContainerOpenPacket& p) {
            if (motionState.runtimeId == 0)
                return;
            Log("bedrock", "virtual container open window {} session {} slots {}",
                static_cast<int>(p.windowId), p.sessionId, p.content.size());
            std::lock_guard lock(statusMutex);
            ++inventoryState.containerGeneration;
            inventoryState.queue.clear();
            inventoryState.closeWanted = false;
            for (int a = kInvCraft0; a < kInvTotal; ++a)
                ++inventoryState.itemSlotRevisions[a];
            inventoryState.inventoryWindow = static_cast<int>(p.windowId);
            inventoryState.inventoryWindowType = WindowType::Container;
            inventoryState.virtualContainerSession = p.sessionId;
            inventoryState.virtualCloseRequested = false;
            inventoryState.serverClosedInventory = false;
            inventoryState.serverCloseWindowType = WindowType::None;
            inventoryState.inventoryOpen = true;
            inventoryState.workbenchOpen = false;
            inventory.horseOpen = false;
            inventory.furnaceKind = -1;
            inventoryState.chestSlotType = ContainerSlotType::VirtualContainer;
            inventory.chestTitle = p.title.empty() ? "container.chest" : p.title;
            inventory.chestFitRows = true;
            inventory.chestOpen = true;
            inventory.chestSlots =
                p.content.empty() ? 27 : std::clamp(static_cast<int>(p.content.size()), 0, kInvChestCount);
            inventoryState.chestWindow = static_cast<int>(p.windowId);
            inventoryState.chestJustOpened = true;
            for (int c = 0; c < kInvChestCount; c++) {
                inventoryState.chestRaw[c] = c < static_cast<int>(p.content.size()) ? p.content[c] : ItemV4{};
                inventory.chest[c] = ConvertItemStack(inventoryState.chestRaw[c]);
            }
            if (auto held = inventoryState.pendingWindows.find(inventoryState.chestWindow);
                held != inventoryState.pendingWindows.end()) {
                if (std::chrono::steady_clock::now() - held->second.at < std::chrono::seconds(5)) {
                    inventory.chestSlots = std::max(inventory.chestSlots, held->second.size);
                    for (const auto& [c, raw] : held->second.slots) {
                        inventory.chest[c] = ConvertItemStack(raw);
                        inventoryState.chestRaw[c] = raw;
                    }
                }
                inventoryState.pendingWindows.erase(held);
            }
        });
        On<VirtualContainerClosePacket>([this](const VirtualContainerClosePacket& p) {
            if (motionState.runtimeId == 0)
                return;
            Log("bedrock", "virtual container close session {} kind {}", p.sessionId,
                static_cast<int>(p.kind));
            std::lock_guard lock(statusMutex);
            if (p.kind != VirtualContainerClosePacketKind::Request || !inventoryState.inventoryOpen ||
                !inventoryState.virtualContainerSession ||
                *inventoryState.virtualContainerSession != p.sessionId)
                return;
            // The server asks to close the menu: the screen closes and confirms it.
            inventoryState.virtualCloseRequested = true;
            inventoryState.serverClosedInventory = true;
            inventoryState.serverCloseWindowType = inventoryState.inventoryWindowType;
        });
        On<ContainerClosePacket>([this](const ContainerClosePacket& p) {
            if (motionState.runtimeId == 0)
                return;
            Log("bedrock", "container close window {}{}", static_cast<int>(p.windowId),
                (p.server ? " (server)" : ""));
            {
                std::lock_guard lock(statusMutex);
                if (!inventoryState.inventoryOpen)
                    return;
                if (p.server) {
                    // The native handler requests a screen close. The screen
                    // controller checks the container type, and deleting the
                    // current manager sends the one ordinary close response.
                    inventoryState.serverClosedInventory = true;
                    inventoryState.serverCloseWindowType = p.windowType;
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
            Send(warning);
        });
    }

}
