#include "util/Env.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "world/movement/PerlinStatusEffect.hpp"
#include "client/systems/resources/ServerBlocks.hpp"

#include <algorithm>
#include <iterator>
#include <array>
#include <iostream>
#include "util/Log.hpp"

namespace perlin {
    using namespace proto;

    namespace {
        int MaxStack(const std::string& full) {
            return inventory::VanillaStackLimit(full);
        }

        int ArmorSlotOf(const std::string& full) {
            CustomItemDef custom;
            if (ServerBlocks::Instance().Item(full, custom) && custom.armorSlot >= 0)
                return custom.armorSlot;
            if (full.contains(':') && !full.starts_with("minecraft:"))
                return -1;
            const std::string n = full.starts_with("minecraft:") ? full.substr(10) : full;
            if (n.ends_with("_helmet") || n == "carved_pumpkin" || n.ends_with("_head") ||
                n.ends_with("_skull"))
                return 0;
            if (n.ends_with("_chestplate") || n == "elytra")
                return 1;
            if (n.ends_with("_leggings"))
                return 2;
            if (n.ends_with("_boots"))
                return 3;

            return -1;
        }

        bool OffhandAllowed(const std::string& full) {
            if (OffhandExperiment())
                return true;
            const std::string n = full.starts_with("minecraft:") ? full.substr(10) : full;
            static const char* const kAllowed[] = {"shield",         "totem_of_undying", "arrow",
                                                   "spectral_arrow", "tipped_arrow",     "firework_rocket",
                                                   "filled_map",     "empty_map",        "map"};
            for (const char* a : kAllowed)
                if (n == a)
                    return true;
            return false;
        }

        const std::vector<uint8_t>* NbtOf(const ItemV4& item) {
            if (const auto* with = std::get_if<ItemExtraDataWithBlockingTick>(&item.extra))
                return with->nbt ? &with->nbt->nbt.bytes : nullptr;
            if (const auto* without = std::get_if<ItemExtraDataWithoutBlockingTick>(&item.extra))
                return without->nbt ? &without->nbt->nbt.bytes : nullptr;
            return nullptr;
        }

        using perlin::inventory::SameStack;
        using perlin::inventory::SameRaw;

        bool LockedInSlot(const ItemV4& raw) {
            const auto* nbt = NbtOf(raw);
            return nbt && ParseItemNbt(*nbt).lockedInSlot;
        }

        bool TagMatches(const std::string& tag, const std::string& full) {
            const std::string t = tag.starts_with("minecraft:") ? tag.substr(10) : tag;
            const std::string n = full.starts_with("minecraft:") ? full.substr(10) : full;
            if (t == "planks")
                return n.ends_with("_planks");
            if (t == "logs" || t == "logs_that_burn" || t.contains("_logs"))
                return n.contains("_log") || n.ends_with("_stem") || n.ends_with("_wood") ||
                       n.ends_with("_hyphae");
            if (t == "coals")
                return n == "coal" || n == "charcoal";
            if (t == "stone_crafting_materials" || t == "stone_tool_materials")
                return n == "cobblestone" || n == "blackstone" || n == "cobbled_deepslate";
            if (t == "soul_fire_base_blocks")
                return n == "soul_sand" || n == "soul_soil";
            if (t == "wool")
                return n.ends_with("_wool");
            if (t == "wooden_slabs")
                return n.ends_with("_slab") && n.contains("planks") == false && !n.contains("stone") &&
                       !n.contains("brick");
            std::string base = t;
            if (!base.empty() && base.back() == 's')
                base.pop_back();
            return !base.empty() && n.contains(base.c_str());
        }

        uint8_t LegacyActionId(ItemStackRequestActionsEntryTypeId id) {
            const uint32_t v = static_cast<uint32_t>(id);
            return static_cast<uint8_t>(v >= 7 ? v + 2 : v);
        }

        // The request builder runs with its session lock held and never calls
        // transport callbacks. Separate concurrent sessions must not share this.
        thread_local ContainerSlotType gChestSlotType = ContainerSlotType::Container;
        thread_local int gFurnaceKind = -1;

        void Address(StackRequestSlotInfo& s, int a, const ItemV4& raw) {
            using C = ContainerSlotType;
            C type = C::HotbarAndInventory;
            int slot = a;
            if (a >= GameSession::kInvArmor0 && a < GameSession::kInvOffhand) {
                type = C::Armor;
                slot = a - GameSession::kInvArmor0;
            } else if (a == GameSession::kInvOffhand) {
                type = C::Offhand;
                slot = 1;
            } else if (a >= GameSession::kInvCraft0 && a < GameSession::kInvOutput) {
                type = C::CraftingInput;
                slot = 28 + a - GameSession::kInvCraft0;
            } else if (a >= GameSession::kInvWork0 && a < GameSession::kInvSlots) {
                type = C::CraftingInput;
                slot = 32 + a - GameSession::kInvWork0;
            } else if (a == GameSession::kInvOutput) {
                type = C::CreativeOutput;
                slot = 50;
            } else if (a == GameSession::kInvCursor) {
                type = C::Cursor;
                slot = 0;
            } else if (a >= GameSession::kInvChest0 && a < GameSession::kInvChest0 + 3 && gFurnaceKind >= 0) {
                const int f = a - GameSession::kInvChest0;
                type = f == 1              ? C::FurnaceFuel
                       : f == 2            ? C::FurnaceOutput
                       : gFurnaceKind == 1 ? C::BlastFurnaceIngredient
                       : gFurnaceKind == 2 ? C::SmokerIngredient
                                           : C::FurnaceIngredient;
                slot = f == 0 ? 0 : f == 1 ? 1 : 2;
            } else if (a >= GameSession::kInvChest0 && a < GameSession::kInvTotal) {
                type = gChestSlotType;
                slot = a - GameSession::kInvChest0;
            } else if (a >= GameSession::kInvHorse0 && a < GameSession::kInvChest0) {
                const int h = a - GameSession::kInvHorse0;
                if (h < 2) {
                    type = C::HorseEquip;
                    slot = h;
                } else {
                    type = C::Container;
                    slot = h - 2;
                }
            }
            s.slotType.containerId = type;
            s.slotType.dynamicContainerId.reset();
            s.slot = static_cast<uint8_t>(slot);
            s.stackId = raw.stackId.value_or(0);
        }
    }

    GameSession::ItemStackInfo& GameSession::InvInfoLocked(int a) {
        if (a < 9)
            return inventory.hotbar[a];
        if (a < 36)
            return inventory.main[a - 9];
        if (a < 40)
            return inventory.armor[a - 36];
        if (a == kInvOffhand)
            return inventory.offhand;
        if (a < kInvOutput)
            return inventory.craft[a - kInvCraft0];
        if (a == kInvOutput)
            return inventory.output;
        if (a >= kInvChest0 && a < kInvTotal)
            return inventory.chest[a - kInvChest0];
        if (a >= kInvHorse0 && a < kInvChest0)
            return inventory.horse[a - kInvHorse0];
        if (a >= kInvWork0)
            return inventory.work[a - kInvWork0];
        return inventory.cursor;
    }

    ItemV4& GameSession::InvRawLocked(int a) {
        if (a >= kInvChest0 && a < kInvTotal)
            return chestRaw[a - kInvChest0];
        if (a >= kInvHorse0 && a < kInvChest0)
            return horseRaw[a - kInvHorse0];
        return a < 36 ? inventoryRaw[a] : extraRaw[a - 36];
    }

    namespace {
        struct Ing {
            bool empty = true;
            std::string name, tag;
            int meta = 0;
        };
        bool IngMatches(const Ing& ing, const GameSession::ItemStackInfo& it) {
            if (ing.empty)
                return it.Empty();
            if (it.Empty())
                return false;
            if (ing.name.empty() && !ing.tag.empty())
                return TagMatches(ing.tag, it.name);
            if (ing.name != it.name)
                return false;
            return ing.meta == 0x7fff || ing.meta < 0 || ing.meta == it.aux || it.aux == 0;
        }
    }

    void GameSession::InvRecomputeOutputLocked() {
        craftedRecipe = -1;
        inventory.output = ItemStackInfo{};
        extraRaw[kInvOutput - 36] = ItemV4{};
        const int side = workbenchOpen ? 3 : 2;
        const int cells = side * side;
        const auto cell = [&](int i) -> const ItemStackInfo& {
            return workbenchOpen ? inventory.work[i] : inventory.craft[i];
        };
        int filled = 0;
        for (int i = 0; i < cells; i++)
            filled += cell(i).Empty() ? 0 : 1;
        if (filled == 0)
            return;
        for (size_t ri = 0; ri < recipes.size(); ri++) {
            const RecipeInfo& r = recipes[ri];
            bool ok = false;
            if (r.shaped) {
                if (r.w > side || r.h > side)
                    continue;
                int x0 = side, y0 = side, x1 = -1, y1 = -1;
                for (int i = 0; i < cells; i++)
                    if (!cell(i).Empty()) {
                        x0 = std::min(x0, i % side);
                        x1 = std::max(x1, i % side);
                        y0 = std::min(y0, i / side);
                        y1 = std::max(y1, i / side);
                    }
                if (x1 - x0 + 1 != r.w || y1 - y0 + 1 != r.h)
                    continue;
                for (int mirror = 0; mirror < 2 && !ok; mirror++) {
                    bool good = true;
                    for (int y = 0; y < r.h && good; y++)
                        for (int x = 0; x < r.w && good; x++) {
                            const size_t idx = static_cast<size_t>(y * r.w + (mirror ? r.w - 1 - x : x));
                            if (idx >= r.in.size()) {
                                good = false;
                                break;
                            }
                            const auto& src = r.in[idx];
                            Ing ing{src.empty, src.name, src.tag, src.meta};
                            good = IngMatches(ing, cell((y0 + y) * side + (x0 + x)));
                        }
                    ok = good;
                }
            } else {
                std::vector<Ing> need;
                for (const auto& i : r.in)
                    if (!i.empty)
                        need.push_back(Ing{i.empty, i.name, i.tag, i.meta});
                if (static_cast<int>(need.size()) != filled)
                    continue;
                std::array<bool, 9> used{};
                std::function<bool(size_t)> place = [&](size_t k) {
                    if (k == need.size())
                        return true;
                    for (int c = 0; c < cells; c++) {
                        if (used[static_cast<size_t>(c)] || cell(c).Empty() || !IngMatches(need[k], cell(c)))
                            continue;
                        used[static_cast<size_t>(c)] = true;
                        if (place(k + 1))
                            return true;
                        used[static_cast<size_t>(c)] = false;
                    }
                    return false;
                };
                ok = place(0);
            }
            if (ok) {
                craftedRecipe = static_cast<int>(ri);
                inventory.output = r.outInfo;
                extraRaw[kInvOutput - 36] = r.out;
                return;
            }
        }
    }

    int GameSession::WearableSwapSlotLocked(int heldAddress, bool creative) {
        const auto& held = InvRawLocked(heldAddress);
        const int slot = ArmorSlotOf(InvInfoLocked(heldAddress).name);
        if (slot < 0 || slot >= 4 || held.networkId == 0 || held.count == 0)
            return -1;

        const auto& worn = InvRawLocked(kInvArmor0 + slot);
        if (!inventory::WearableTransferAllowed(held.count, worn.count))
            return -1;
        const auto* heldNbt = NbtOf(held);
        const auto* wornNbt = NbtOf(worn);
        const auto wornInfo = wornNbt ? ParseItemNbt(*wornNbt) : ItemNbtInfo{};
        constexpr int curseOfBinding = 27;
        const bool bound = std::ranges::any_of(wornInfo.activeEnchants, [](const auto& enchant) {
            return enchant.first == curseOfBinding && enchant.second > 0;
        });
        if ((heldNbt && ParseItemNbt(*heldNbt).lockedInSlot) || wornInfo.lockedInSlot ||
            (!creative && bound) || (held.count == worn.count && SameStack(held, worn)))
            return -1;
        return slot;
    }

    const ItemV4& GameSession::InvSnapshot::Raw(int a) const {
        if (a >= kInvChest0)
            return chest[a - kInvChest0];
        if (a >= kInvHorse0)
            return horse[a - kInvHorse0];
        return a < 36 ? raw[a] : extra[a - 36];
    }

    const GameSession::ItemStackInfo& GameSession::InvSnapshot::Info(int a) const {
        if (a < 9)
            return view.hotbar[a];
        if (a < 36)
            return view.main[a - 9];
        if (a < kInvOffhand)
            return view.armor[a - kInvArmor0];
        if (a == kInvOffhand)
            return view.offhand;
        if (a < kInvOutput)
            return view.craft[a - kInvCraft0];
        if (a == kInvOutput)
            return view.output;
        if (a == kInvCursor)
            return view.cursor;
        if (a < kInvSlots)
            return view.work[a - kInvWork0];
        if (a < kInvChest0)
            return view.horse[a - kInvHorse0];
        return view.chest[a - kInvChest0];
    }

    GameSession::InvSnapshot GameSession::CaptureInventoryLocked() const {
        InvSnapshot snapshot;
        snapshot.view = inventory;
        std::copy(std::begin(inventoryRaw), std::end(inventoryRaw), std::begin(snapshot.raw));
        std::copy(std::begin(extraRaw), std::end(extraRaw), std::begin(snapshot.extra));
        std::copy(std::begin(chestRaw), std::end(chestRaw), std::begin(snapshot.chest));
        std::copy(std::begin(horseRaw), std::end(horseRaw), std::begin(snapshot.horse));
        snapshot.containerGeneration = invContainerGeneration;
        snapshot.stateRevision = itemStateRevision;
        snapshot.journal.revision = itemSlotRevisions;
        return snapshot;
    }

    void GameSession::RecordInventoryPredictionLocked(InvSnapshot& snapshot) {
        for (int a = 0; a < kInvTotal; ++a) {
            if (!SameRaw(snapshot.Raw(a), InvRawLocked(a)))
                snapshot.journal.Record(a, itemSlotRevisions[a]);
        }
    }

    void GameSession::RollbackInventoryLocked(const InvSnapshot& snapshot) {
        if (snapshot.stateRevision != itemStateRevision)
            return;
        bool craftChanged = false;
        for (int a = 0; a < kInvTotal; ++a) {
            if (a >= kInvCraft0 && snapshot.containerGeneration != invContainerGeneration)
                continue;
            if (!snapshot.journal.Owns(a, itemSlotRevisions[a]))
                continue;
            InvRawLocked(a) = snapshot.Raw(a);
            InvInfoLocked(a) = snapshot.Info(a);
            ++itemSlotRevisions[a];
            craftChanged |= IsCraftAddr(a) || a == kInvOutput;
        }
        if (craftChanged)
            InvRecomputeOutputLocked();
    }

    void GameSession::ForgetInventoryRequestsLocked(bool rollback) {
        if (rollback) {
            for (const auto& [id, snapshot] : invSnapshots)
                RollbackInventoryLocked(snapshot);
        }
        invSnapshots.clear();
        invInFlight.clear();
        invSummaries.clear();
        invQueue.clear();
        legacyDrops.clear();
    }

    bool GameSession::InvBusy() const {
        if (IsJava()) {
            std::lock_guard lock(statusMutex);
            return !javaPendingClicks.empty() || !javaClicks.empty() || javaAwaitWindowSync ||
                   javaAwaitCursorSync;
        }
        std::lock_guard lock(statusMutex);
        return !invInFlight.empty() || !invQueue.empty();
    }

    void GameSession::InvEnqueue(std::function<bool(ItemStackRequest&)> op) {
        {
            std::lock_guard lock(statusMutex);
            // Retain manual clicks in order, not an unlimited queue of stale
            // operations after a stalled or disconnected server.
            if (invQueue.size() >= 256)
                return;
            invQueue.push_back(std::move(op));
        }
        InvPump();
    }

    void GameSession::InvPump() {
        // Preserve queued clicks and container closes for resume; an in-flight
        // request can still be acknowledged by the running network pump.
        if (IsEmbeddedPaused())
            return;
        if (IsJava()) {
            JavaInventoryPump();
            return;
        }
        // The outer pump processes synchronous acknowledgements after Send
        // returns. Reentrant or concurrent dispatch must not send recursively.
        if (invPumping.test_and_set(std::memory_order_acquire))
            return;
        struct PumpGuard {
            std::atomic_flag& active;
            ~PumpGuard() { active.clear(std::memory_order_release); }
        } guard{invPumping};
        while (!IsEmbeddedPaused()) {
            ItemStackRequestPacket pkt;
            InventoryTransactionPacket legacyPacket;
            std::optional<InvSnapshot> legacyPrediction;
            bool send = false, close = false, legacy = false;
            int32_t requestId = 0;
            {
                std::lock_guard lock(statusMutex);
                if (invInFlight.empty() && invQueue.empty() && !invCloseWanted)
                    return;
                const auto now = std::chrono::steady_clock::now();
                if (!invInFlight.empty()) {
                    if (now - invInFlight.begin()->second < std::chrono::milliseconds(1500))
                        return;
                    // The server may have applied an unacknowledged request.
                    // Revert only still-owned predictions and abandon dependent
                    // clicks instead of replaying them against unknown IDs.
                    Log("inventory", "request {} timed out; discarding dependent inventory actions",
                        invInFlight.begin()->first);
                    ForgetInventoryRequestsLocked(true);
                }
                if (invQueue.empty()) {
                    if (!invCloseWanted)
                        return;
                    invCloseWanted = false;
                    close = true;
                } else {
                    auto op = std::move(invQueue.front());
                    invQueue.pop_front();
                    ItemStackRequest r;
                    r.requestId = nextStackRequestId;
                    nextStackRequestId -= 2;
                    r.cause = static_cast<ItemStackRequestCause>(-1);
                    InvSnapshot snapshot = CaptureInventoryLocked();
                    gChestSlotType = chestSlotType;
                    gFurnaceKind = inventory.furnaceKind;
                    legacyDrops.clear();
                    const bool valid = op(r) && !r.actions.empty();
                    RecordInventoryPredictionLocked(snapshot);
                    if (!valid) {
                        RollbackInventoryLocked(snapshot);
                        legacyDrops.clear();
                        continue;
                    }
                    if (legacyInventory) {
                        if (!BuildLegacyInventoryLocked(snapshot, legacyPacket)) {
                            RollbackInventoryLocked(snapshot);
                            legacyDrops.clear();
                            continue;
                        }
                        legacyPrediction = std::move(snapshot);
                        legacy = true;
                    } else {
                        requestId = r.requestId;
                        if (PERLIN_ENV("PERLIN_INV_DEBUG")) {
                            Log("inventory", "send request {} ({} actions)", requestId, r.actions.size());
                        }
                        invSnapshots.emplace(requestId, std::move(snapshot));
                        invInFlight.emplace(requestId, now);
                        pkt.requests.push_back(std::move(r));
                        send = true;
                    }
                }
            }
            if (close) {
                SendCloseNow();
                return;
            }
            if (legacy) {
                if (!Send(legacyPacket)) {
                    std::lock_guard lock(statusMutex);
                    RollbackInventoryLocked(*legacyPrediction);
                    invQueue.clear();
                }
                continue;
            }
            if (send && !Send(pkt)) {
                std::lock_guard lock(statusMutex);
                if (auto it = invSnapshots.find(requestId); it != invSnapshots.end()) {
                    RollbackInventoryLocked(it->second);
                    invSnapshots.erase(it);
                }
                invInFlight.erase(requestId);
                invQueue.clear();
            }
        }
    }

    namespace {
        struct Mover {
            GameSession& s;
            ItemStackRequest& r;
            std::function<GameSession::ItemStackInfo&(int)> info;
            std::function<ItemV4&(int)> raw;

            bool Move(int src, int dst, int n) {
                if (src == dst)
                    return false;
                auto& si = info(src);
                auto& di = info(dst);
                auto& sr = raw(src);
                auto& dr = raw(dst);
                if (si.Empty() || sr.networkId == 0 || sr.count != si.count || dr.count != di.count ||
                    (di.Empty() != (dr.networkId == 0)) || LockedInSlot(sr) || LockedInSlot(dr) ||
                    (!di.Empty() && !SameStack(sr, dr)))
                    return false;
                n = inventory::TransferCount(n, si.count, di.count,
                                             inventory::SlotCapacity(dst, MaxStack(si.name)));
                if (n == 0)
                    return false;
                ItemStackRequestActionsEntry a;
                const ItemStackRequestActionsEntryTypeId type =
                    dst == GameSession::kInvCursor ? ItemStackRequestActionsEntryTypeId::Take
                                                   : ItemStackRequestActionsEntryTypeId::Place;
                a.typeId = type;
                a.legacyTypeId = LegacyActionId(type);
                a.count = static_cast<uint8_t>(n);
                Address(a.source, src, sr);
                Address(a.destination, dst, dr);
                r.actions.push_back(a);
                if (di.Empty()) {
                    di = si;
                    dr = sr;
                    di.count = n;
                    dr.count = static_cast<uint16_t>(n);
                    if (n != si.count) {
                        dr.stackId = r.requestId;
                        dr.hasStackId = true;
                    }
                } else {
                    di.count += n;
                    dr.count = static_cast<uint16_t>(dr.count + n);
                }
                si.count -= n;
                sr.count = static_cast<uint16_t>(sr.count - n);
                if (si.count <= 0) {
                    si = GameSession::ItemStackInfo{};
                    sr = ItemV4{};
                }
                return true;
            }

            bool Swap(int a, int b) {
                if (a == b || raw(a).count != info(a).count || raw(b).count != info(b).count ||
                    LockedInSlot(raw(a)) || LockedInSlot(raw(b)) ||
                    info(a).count > inventory::SlotCapacity(b, MaxStack(info(a).name)) ||
                    info(b).count > inventory::SlotCapacity(a, MaxStack(info(b).name)))
                    return false;
                ItemStackRequestActionsEntry act;
                act.typeId = ItemStackRequestActionsEntryTypeId::Swap;
                act.legacyTypeId = LegacyActionId(act.typeId);
                Address(act.source, a, raw(a));
                Address(act.destination, b, raw(b));
                r.actions.push_back(act);
                std::swap(info(a), info(b));
                std::swap(raw(a), raw(b));
                return true;
            }
        };
    }

    static bool QuickMove(Mover& m, int src, const std::vector<std::pair<int, int>>& ranges) {
        auto& si = m.info(src);
        if (si.Empty())
            return false;
        const int max = MaxStack(si.name);
        bool moved = false;
        for (int pass = 0; pass < 2 && !si.Empty(); pass++)
            for (const auto& [from, to] : ranges)
                for (int d = from; d <= to && !si.Empty(); d++) {
                    if (d == src)
                        continue;
                    auto& di = m.info(d);
                    if (pass == 0) {
                        if (di.Empty() || !SameStack(m.raw(d), m.raw(src)) || di.count >= max)
                            continue;
                        moved |= m.Move(src, d, std::min(si.count, max - di.count));
                    } else if (di.Empty()) {
                        moved |= m.Move(src, d, std::min(si.count, max));
                    }
                }
        return moved;
    }

    static int CraftGridAddress(bool workbench, int cell) {
        return (workbench ? GameSession::kInvWork0 : GameSession::kInvCraft0) + cell;
    }

    static void CraftPrelude(Mover& m, GameSession::ItemStackInfo outInfo, const ItemV4& outRaw,
                             uint32_t recipeId, bool workbench, uint8_t crafts = 1) {
        ItemStackRequestActionsEntry craft;
        craft.typeId = ItemStackRequestActionsEntryTypeId::CraftRecipe;
        craft.legacyTypeId = LegacyActionId(craft.typeId);
        craft.recipeNetworkId = recipeId;
        craft.timesCrafted = crafts;
        m.r.actions.push_back(craft);
        ItemStackRequestActionsEntry res;
        res.typeId = ItemStackRequestActionsEntryTypeId::ResultsDeprecated;
        res.legacyTypeId = LegacyActionId(res.typeId);
        ItemStackRequestInstanceDescriptor d;
        d.type = ItemStackRequestInstanceDescriptorType::Name;
        d.legacyType = 1;
        d.name = outInfo.name;
        d.metadata = static_cast<int32_t>(outRaw.metadata);
        d.count = static_cast<int16_t>(outInfo.count);
        d.blockRuntimeId = outRaw.blockRuntimeId;
        res.resultItems.push_back(d);
        res.timesCrafted = crafts;
        m.r.actions.push_back(res);
        for (int i = 0; i < (workbench ? 9 : 4); ++i) {
            const int a = CraftGridAddress(workbench, i);
            if (m.info(a).Empty())
                continue;
            ItemStackRequestActionsEntry c;
            c.typeId = ItemStackRequestActionsEntryTypeId::Consume;
            c.legacyTypeId = LegacyActionId(c.typeId);
            c.count = crafts;
            Address(c.source, a, m.raw(a));
            m.r.actions.push_back(c);
            auto& inf = m.info(a);
            auto& rw = m.raw(a);
            inf.count -= crafts;
            rw.count = static_cast<uint16_t>(rw.count - crafts);
            if (inf.count <= 0) {
                inf = GameSession::ItemStackInfo{};
                rw = ItemV4{};
            }
        }
    }

    void GameSession::InvClick(int addr, bool right) {
        if (IsJava()) {
            // GuiContainer: a second left click on the same slot within 250 ms while holding
            // a stack is sent as PICKUP_ALL (mode 6) instead of a normal click.
            const auto now = std::chrono::steady_clock::now();
            bool collect = false;
            {
                std::lock_guard lock(statusMutex);
                const int wire = JavaWireSlotLocked(addr);
                collect = !right && addr == javaLastClickAddr &&
                          now - javaLastClickAt < std::chrono::milliseconds(250) &&
                          !java::Empty(javaInventory.cursor) && wire >= 0 && !javaInventory.CraftResult(wire);
            }
            if (collect) {
                javaLastClickAddr = -1;
                JavaClick(addr, 0, 6);
                return;
            }
            javaLastClickAddr = right ? -1 : addr;
            javaLastClickAt = now;
            JavaClick(addr, right ? 1 : 0, 0);
            return;
        }
        if (addr < 0 || addr >= kInvTotal || addr == kInvCursor)
            return;
        InvEnqueue([this, addr, right](ItemStackRequest& r) {
            if (addr >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                       addr - kInvChest0 >= inventory.chestSlots))
                return false;
            if (addr >= kInvHorse0 && addr < kInvChest0 &&
                (!inventory.horseOpen || addr - kInvHorse0 >= 2 + inventory.horseChestSlots))
                return false;
            Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                    [this](int a) -> ItemV4& { return InvRawLocked(a); }};
            auto& S = InvInfoLocked(addr);
            auto& C = InvInfoLocked(kInvCursor);
            const ItemV4& sRaw = InvRawLocked(addr);
            const ItemV4& cRaw = InvRawLocked(kInvCursor);
            if (addr == kInvOutput) {
                if (S.Empty() || craftedRecipe < 0 || craftedRecipe >= static_cast<int>(recipes.size()))
                    return false;
                if (!C.Empty() && (!SameStack(cRaw, sRaw) || C.count + S.count > MaxStack(C.name)))
                    return false;
                const ItemStackInfo outInfo = S;
                const ItemV4 outRaw = sRaw;
                CraftPrelude(m, outInfo, outRaw, recipes[static_cast<size_t>(craftedRecipe)].netId,
                             workbenchOpen);
                inventory.output = outInfo;
                extraRaw[kInvOutput - 36] = outRaw;
                extraRaw[kInvOutput - 36].stackId = r.requestId;
                extraRaw[kInvOutput - 36].hasStackId = true;
                const bool moved = m.Move(kInvOutput, kInvCursor, outInfo.count);
                InvRecomputeOutputLocked();
                return moved;
            }
            const bool cEmpty = C.Empty(), sEmpty = S.Empty();
            if (inventory.furnaceKind >= 0 && addr == kInvChest0 + 2 && !cEmpty &&
                (sEmpty || !SameStack(sRaw, cRaw)))
                return false;
            if (!cEmpty) {
                if (addr >= kInvArmor0 && addr < kInvOffhand && ArmorSlotOf(C.name) != addr - kInvArmor0)
                    return false;
                if (addr == kInvOffhand && !OffhandAllowed(C.name))
                    return false;
                if (addr == kInvHorse0 && !C.name.contains("saddle"))
                    return false;
                if (addr == kInvHorse0 + 1 && !C.name.contains("horse_armor") && !C.name.contains("carpet"))
                    return false;
            }
            const int max = cEmpty ? 64 : MaxStack(C.name);
            if (!right) {
                if (cEmpty) {
                    if (sEmpty)
                        return false;
                    m.Move(addr, kInvCursor, S.count);
                } else if (sEmpty) {
                    m.Move(kInvCursor, addr, C.count);
                } else if (SameStack(sRaw, cRaw)) {
                    const int n = std::min(C.count, max - S.count);
                    if (n <= 0)
                        return false;
                    m.Move(kInvCursor, addr, n);
                } else {
                    m.Swap(kInvCursor, addr);
                }
            } else {
                if (cEmpty) {
                    if (sEmpty)
                        return false;
                    m.Move(addr, kInvCursor, (S.count + 1) / 2);
                } else if (sEmpty) {
                    m.Move(kInvCursor, addr, 1);
                } else if (SameStack(sRaw, cRaw)) {
                    if (S.count >= max)
                        return false;
                    m.Move(kInvCursor, addr, 1);
                } else {
                    m.Swap(kInvCursor, addr);
                }
            }
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return !r.actions.empty();
        });
    }

    void GameSession::InvShiftClick(int addr) {
        if (IsJava()) {
            JavaClick(addr, 0, 1);
            return;
        }
        if (addr < 0 || addr >= kInvTotal || addr == kInvCursor)
            return;
        InvEnqueue([this, addr](ItemStackRequest& r) {
            if (addr >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                       addr - kInvChest0 >= inventory.chestSlots))
                return false;
            if (addr >= kInvHorse0 && addr < kInvChest0 &&
                (!inventory.horseOpen || addr - kInvHorse0 >= 2 + inventory.horseChestSlots))
                return false;
            Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                    [this](int a) -> ItemV4& { return InvRawLocked(a); }};
            auto& S = InvInfoLocked(addr);
            if (S.Empty())
                return false;
            const std::vector<std::pair<int, int>> mainThenHotbar = {{9, 35}, {0, 8}};
            bool ok = false;
            if (addr == kInvOutput) {
                if (craftedRecipe < 0 || craftedRecipe >= static_cast<int>(recipes.size()))
                    return false;
                ItemStackInfo outInfo = S;
                ItemV4 outRaw = InvRawLocked(addr);
                int room = 0;
                for (int d = 0; d < 36; ++d) {
                    const auto& dst = m.info(d);
                    const auto& raw = m.raw(d);
                    if (raw.count == dst.count && dst.Empty() == (raw.networkId == 0) && !LockedInSlot(raw) &&
                        (dst.Empty() || SameStack(raw, outRaw)))
                        room += std::max(0, MaxStack(outInfo.name) - dst.count);
                }
                // Perlite accepts up to 64 recipe executions in one request. A
                // normal crafting-grid stack also holds at most 64 ingredients.
                int crafts = std::min(64, room / outInfo.count);
                for (int i = 0; i < (workbenchOpen ? 9 : 4); ++i) {
                    const int input = CraftGridAddress(workbenchOpen, i);
                    const auto& stack = m.info(input);
                    if (!stack.Empty()) {
                        const auto& raw = m.raw(input);
                        if (raw.networkId == 0 || raw.count != stack.count || LockedInSlot(raw))
                            return false;
                        crafts = std::min(crafts, stack.count);
                    }
                }
                if (crafts == 0)
                    return false;
                CraftPrelude(m, outInfo, outRaw, recipes[static_cast<size_t>(craftedRecipe)].netId,
                             workbenchOpen, static_cast<uint8_t>(crafts));
                outInfo.count *= crafts;
                outRaw.count = static_cast<uint16_t>(outInfo.count);
                inventory.output = outInfo;
                extraRaw[kInvOutput - 36] = outRaw;
                extraRaw[kInvOutput - 36].stackId = r.requestId;
                extraRaw[kInvOutput - 36].hasStackId = true;
                ok = QuickMove(m, kInvOutput, {{0, 8}, {9, 35}}) && inventory.output.Empty();
                inventory.output = ItemStackInfo{};
                extraRaw[kInvOutput - 36] = ItemV4{};
                InvRecomputeOutputLocked();
                return ok;
            }
            if (addr >= kInvChest0) {
                ok = QuickMove(m, addr, {{0, 8}, {9, 35}});
            } else if (addr < 36 && inventory.furnaceKind >= 0) {
                const std::string n = S.name.starts_with("minecraft:") ? S.name.substr(10) : S.name;
                const bool fuel = n == "coal" || n == "charcoal" || n == "coal_block" || n == "lava_bucket" ||
                                  n == "blaze_rod" || n == "stick" || n.ends_with("_planks") ||
                                  n.contains("_log") || n == "dried_kelp_block" || n == "bamboo";
                const int target = fuel ? kInvChest0 + 1 : kInvChest0;
                ok = QuickMove(m, addr, {{target, target}});
            } else if (addr < 36 && inventory.chestOpen && inventory.chestSlots > 0) {
                ok = QuickMove(m, addr, {{kInvChest0, kInvChest0 + inventory.chestSlots - 1}});
            } else if (addr >= kInvHorse0) {
                ok = QuickMove(m, addr, mainThenHotbar);
            } else if (addr < 36 && inventory.horseOpen &&
                       ((S.name.contains("saddle") && inventory.horse[0].Empty()) ||
                        ((S.name.contains("horse_armor") || S.name.contains("carpet")) &&
                         inventory.horse[1].Empty()))) {
                const int target = S.name.contains("saddle") ? kInvHorse0 : kInvHorse0 + 1;
                ok = QuickMove(m, addr, {{target, target}});
            } else if (addr < 36 && inventory.horseOpen && inventory.horseChestSlots > 0) {
                ok = QuickMove(m, addr, {{kInvHorse0 + 2, kInvHorse0 + 1 + inventory.horseChestSlots}});
            } else if (addr < 36) {
                const int slot = ArmorSlotOf(S.name);
                if (slot >= 0 && InvInfoLocked(kInvArmor0 + slot).Empty())
                    ok = QuickMove(m, addr, {{kInvArmor0 + slot, kInvArmor0 + slot}});
                if (!ok)
                    ok = QuickMove(m, addr,
                                   addr < 9 ? std::vector<std::pair<int, int>>{{9, 35}}
                                            : std::vector<std::pair<int, int>>{{0, 8}});
            } else {
                ok = QuickMove(m, addr, mainThenHotbar);
            }
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return ok;
        });
    }

    void GameSession::InvHotbarKey(int addr, int hotbar) {
        if (IsJava()) {
            if (hotbar >= 0 && hotbar <= 8)
                JavaClick(addr, hotbar, 2);
            return;
        }
        if (addr < 0 || addr >= kInvTotal || addr == kInvCursor || hotbar < 0 || hotbar > 8 || addr == hotbar)
            return;
        InvEnqueue([this, addr, hotbar](ItemStackRequest& r) {
            if (addr >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                       addr - kInvChest0 >= inventory.chestSlots))
                return false;
            if (addr >= kInvHorse0 && addr < kInvChest0 &&
                (!inventory.horseOpen || addr - kInvHorse0 >= 2 + inventory.horseChestSlots))
                return false;
            Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                    [this](int a) -> ItemV4& { return InvRawLocked(a); }};
            const ItemStackInfo A = InvInfoLocked(addr), H = InvInfoLocked(hotbar);
            const bool addrEmpty = A.Empty(), hotbarEmpty = H.Empty();
            if (addrEmpty && hotbarEmpty)
                return false;
            if (addr == kInvOutput) {
                if (addrEmpty || craftedRecipe < 0 || craftedRecipe >= static_cast<int>(recipes.size()))
                    return false;
                if ((!hotbarEmpty && !SameStack(InvRawLocked(hotbar), InvRawLocked(kInvOutput))) ||
                    H.count + A.count > MaxStack(A.name) || LockedInSlot(InvRawLocked(hotbar)))
                    return false;
                const ItemStackInfo outInfo = A;
                ItemV4 outRaw = InvRawLocked(addr);
                CraftPrelude(m, outInfo, outRaw, recipes[static_cast<size_t>(craftedRecipe)].netId,
                             workbenchOpen);
                inventory.output = outInfo;
                extraRaw[kInvOutput - 36] = outRaw;
                extraRaw[kInvOutput - 36].stackId = r.requestId;
                extraRaw[kInvOutput - 36].hasStackId = true;
                const bool ok = QuickMove(m, kInvOutput, {{hotbar, hotbar}});
                inventory.output = ItemStackInfo{};
                extraRaw[kInvOutput - 36] = ItemV4{};
                InvRecomputeOutputLocked();
                return ok;
            }
            const auto fits = [&](const ItemStackInfo& item) {
                if (item.Empty())
                    return true;
                if (addr >= kInvArmor0 && addr < kInvOffhand)
                    return ArmorSlotOf(item.name) == addr - kInvArmor0;
                if (addr == kInvOffhand)
                    return OffhandAllowed(item.name);
                if (addr == kInvHorse0)
                    return item.name.contains("saddle");
                if (addr == kInvHorse0 + 1)
                    return item.name.contains("horse_armor") || item.name.contains("carpet");
                if (inventory.furnaceKind >= 0 && addr == kInvChest0 + 2)
                    return false;
                return true;
            };
            if (!fits(H))
                return false;
            if (hotbarEmpty)
                m.Move(addr, hotbar, A.count);
            else if (addrEmpty)
                m.Move(hotbar, addr, H.count);
            else
                m.Swap(hotbar, addr);
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return true;
        });
    }

    void GameSession::InvSwapOffhand(int addr) {
        if (IsJava()) {
            if (javaModern && addr != kInvOffhand)
                JavaClick(addr, 40, 2);

            return;
        }

        if (addr < 0 || addr >= kInvTotal || addr == kInvOffhand || addr == kInvCursor || addr == kInvOutput)
            return;
        InvEnqueue([this, addr](ItemStackRequest& r) {
            if (addr >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                       addr - kInvChest0 >= inventory.chestSlots))
                return false;
            if (addr >= kInvHorse0 && addr < kInvChest0 &&
                (!inventory.horseOpen || addr - kInvHorse0 >= 2 + inventory.horseChestSlots))
                return false;
            Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                    [this](int a) -> ItemV4& { return InvRawLocked(a); }};
            const auto& S = InvInfoLocked(addr);
            const auto& O = InvInfoLocked(kInvOffhand);
            if (S.Empty() && O.Empty())
                return false;
            if (!S.Empty() && !OffhandAllowed(S.name))
                return false;
            if (!O.Empty() && addr >= kInvArmor0 && addr < kInvOffhand &&
                ArmorSlotOf(O.name) != addr - kInvArmor0)
                return false;
            m.Swap(addr, kInvOffhand);
            if (IsCraftAddr(addr))
                InvRecomputeOutputLocked();
            return true;
        });
    }

    void GameSession::SwapOffhand() {
        if (IsJava()) {
            if (IsJava1122() || (javaModern && !Spectator()))
                SendJavaDigging(6, 0, 0, 0, 0);

            return;
        }

        int slot = 0;
        {
            std::lock_guard lock(statusMutex);
            slot = std::clamp(inventory.selected, 0, 8);
        }
        InvSwapOffhand(slot);
    }

    GameSession::CreativeCatalog GameSession::Creative() const {
        std::lock_guard lock(statusMutex);
        return creative;
    }

    uint32_t GameSession::CreativeVersion() const {
        std::lock_guard lock(statusMutex);
        return creative.version;
    }

    void GameSession::InvSpread(const std::vector<int>& slots, int mode) {
        if (IsJava()) {
            {
                std::lock_guard lock(statusMutex);
                if (!inventoryOpen || javaCloseWanted || javaAwaitWindowSync || javaAwaitCursorSync ||
                    java::Empty(javaInventory.cursor))
                    return;
                std::vector<int> wire;
                for (int addr : slots) {
                    const int at = JavaWireSlotLocked(addr);
                    if (at >= 0 && javaInventory.At(at) && std::ranges::find(wire, at) == wire.end())
                        wire.push_back(at);
                }
                if (wire.empty() || javaClicks.size() + wire.size() + 2 > 128)
                    return;
                const int button = mode == 1 ? 4 : 0;
                javaClicks.push_back({-999, button, 5});
                for (int at : wire)
                    javaClicks.push_back({at, button + 1, 5});
                javaClicks.push_back({-999, button + 2, 5});
            }
            JavaInventoryPump();
            return;
        }
        if (slots.empty())
            return;
        InvEnqueue([this, slots, mode](ItemStackRequest& r) {
            Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                    [this](int a) -> ItemV4& { return InvRawLocked(a); }};
            auto& C = InvInfoLocked(kInvCursor);
            if (C.Empty())
                return false;
            const ItemV4 cRaw = InvRawLocked(kInvCursor);
            const int max = MaxStack(C.name);
            std::vector<int> valid;
            for (int a : slots) {
                if (a < 0 || (a >= kInvSlots && a < kInvChest0) || a >= kInvTotal || a == kInvCursor ||
                    a == kInvOutput)
                    continue;
                if (a >= kInvArmor0 && a < kInvOffhand && ArmorSlotOf(C.name) != a - kInvArmor0)
                    continue;
                if (a == kInvOffhand && !OffhandAllowed(C.name))
                    continue;
                const ItemStackInfo& S = InvInfoLocked(a);
                if (!S.Empty() && !SameStack(InvRawLocked(a), cRaw))
                    continue;
                if (a >= kInvChest0 && (!(inventory.chestOpen || inventory.furnaceKind >= 0) ||
                                        a - kInvChest0 >= inventory.chestSlots ||
                                        (inventory.furnaceKind >= 0 && a == kInvChest0 + 2)))
                    continue;
                if (std::ranges::find(valid, a) == valid.end())
                    valid.push_back(a);
            }
            if (valid.empty())
                return false;
            const int total = C.count;
            const int each = mode == 1 ? 1 : std::max(1, total / static_cast<int>(valid.size()));
            for (int a : valid) {
                if (InvInfoLocked(kInvCursor).Empty())
                    break;
                const int room = max - InvInfoLocked(a).count;
                const int n = std::min({each, room, InvInfoLocked(kInvCursor).count});
                if (n <= 0)
                    continue;
                m.Move(kInvCursor, a, n);
            }
            for (int a : valid)
                if (IsCraftAddr(a)) {
                    InvRecomputeOutputLocked();
                    break;
                }
            return !r.actions.empty();
        });
    }

    uint32_t GameSession::CreativeEntryFor(const ItemStackInfo& info) const {
        std::lock_guard lock(statusMutex);
        for (const CreativeItem& c : creative.items)
            if (c.info.name == info.name && c.info.aux == info.aux &&
                c.info.blockRuntimeId == info.blockRuntimeId)
                return c.entryId;
        for (const CreativeItem& c : creative.items)
            if (c.info.name == info.name && c.info.aux == info.aux)
                return c.entryId;
        return 0;
    }

    void GameSession::InvCreativeClone(int addr) {
        if (IsJava()) {
            if (gameType == 1)
                JavaClick(addr, 2, 3);
            return;
        }
        ItemStackInfo info;
        {
            std::lock_guard lock(statusMutex);
            if (addr < 0 || addr >= kInvSlots)
                return;
            info = InvInfoLocked(addr);
        }
        if (info.Empty())
            return;
        if (const uint32_t entry = CreativeEntryFor(info))
            InvCreativeTake(entry, 0);
    }

    void GameSession::InvCreativePlace(int addr) {
        if (IsJava()) {
            JavaClick(addr, 0, 0);
            return;
        }
        ItemStackInfo info;
        {
            std::lock_guard lock(statusMutex);
            info = inventory.cursor;
        }
        if (info.Empty() || addr < 0 || addr >= 36)
            return;
        const uint32_t entry = CreativeEntryFor(info);
        if (!entry)
            return;
        InvEnqueue([this, entry, addr](ItemStackRequest& r) {
            const auto found = std::ranges::find_if(
                creative.items, [&](const CreativeItem& c) { return c.entryId == entry; });
            const auto rawIt = creativeRaw.find(entry);
            if (found == creative.items.end() || rawIt == creativeRaw.end())
                return false;
            auto& dst = InvInfoLocked(addr);
            ItemStackInfo out = found->info;
            out.count = MaxStack(out.name);
            ItemV4 raw = rawIt->second;
            raw.count = static_cast<uint16_t>(out.count);
            if (!dst.Empty() && !SameStack(InvRawLocked(addr), raw))
                return false;
            Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                    [this](int a) -> ItemV4& { return InvRawLocked(a); }};
            ItemStackRequestActionsEntry craft;
            craft.typeId = ItemStackRequestActionsEntryTypeId::CraftCreative;
            craft.legacyTypeId = LegacyActionId(craft.typeId);
            craft.itemId = entry;
            craft.timesCrafted = 1;
            r.actions.push_back(craft);
            inventory.output = out;
            extraRaw[kInvOutput - 36] = raw;
            extraRaw[kInvOutput - 36].stackId = r.requestId;
            extraRaw[kInvOutput - 36].hasStackId = true;
            const int room = out.count - dst.count;
            const bool moved = room > 0 && m.Move(kInvOutput, addr, room);
            inventory.output = ItemStackInfo{};
            extraRaw[kInvOutput - 36] = ItemV4{};
            return moved;
        });
    }

    void GameSession::InvCreativeTake(uint32_t entryId, int mode) {
        if (IsJava())
            return;
        InvEnqueue([this, entryId, mode](ItemStackRequest& r) {
            const auto found = std::ranges::find_if(
                creative.items, [&](const CreativeItem& c) { return c.entryId == entryId; });
            const auto rawIt = creativeRaw.find(entryId);
            if (found == creative.items.end() || rawIt == creativeRaw.end())
                return false;
            ItemStackInfo out = found->info;
            out.count = mode == 1 ? 1 : MaxStack(out.name);
            ItemV4 raw = rawIt->second;
            raw.count = static_cast<uint16_t>(out.count);
            auto& C = InvInfoLocked(kInvCursor);
            const ItemV4& cRaw = InvRawLocked(kInvCursor);
            if (mode != 2 && !C.Empty() && (!SameStack(cRaw, raw) || C.count + out.count > MaxStack(C.name)))
                return false;
            Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                    [this](int a) -> ItemV4& { return InvRawLocked(a); }};
            ItemStackRequestActionsEntry craft;
            craft.typeId = ItemStackRequestActionsEntryTypeId::CraftCreative;
            craft.legacyTypeId = LegacyActionId(craft.typeId);
            craft.itemId = entryId;
            craft.timesCrafted = 1;
            r.actions.push_back(craft);
            inventory.output = out;
            extraRaw[kInvOutput - 36] = raw;
            extraRaw[kInvOutput - 36].stackId = r.requestId;
            extraRaw[kInvOutput - 36].hasStackId = true;
            bool ok = true;
            if (mode == 2) {
                ok = QuickMove(m, kInvOutput, {{0, 8}, {9, 35}});
            } else {
                ok = m.Move(kInvOutput, kInvCursor, out.count);
            }
            inventory.output = ItemStackInfo{};
            extraRaw[kInvOutput - 36] = ItemV4{};
            return ok;
        });
    }

    void GameSession::InvDestroyCursor() {
        if (IsJava()) {
            JavaClick(-999, 0, 0);
            return;
        }
        InvEnqueue([this](ItemStackRequest& r) {
            auto& C = InvInfoLocked(kInvCursor);
            auto& raw = InvRawLocked(kInvCursor);
            if (C.Empty())
                return false;
            ItemStackRequestActionsEntry a;
            a.typeId = ItemStackRequestActionsEntryTypeId::Destroy;
            a.legacyTypeId = LegacyActionId(a.typeId);
            a.count = static_cast<uint8_t>(std::min(C.count, 255));
            Address(a.source, kInvCursor, raw);
            r.actions.push_back(a);
            C = ItemStackInfo{};
            raw = ItemV4{};
            return true;
        });
    }

    void GameSession::InvDropCursor(bool whole) {
        if (IsJava()) {
            JavaClick(-999, whole ? 0 : 1, 0);
            return;
        }
        InvEnqueue([this, whole](ItemStackRequest& r) {
            auto& C = InvInfoLocked(kInvCursor);
            auto& raw = InvRawLocked(kInvCursor);
            if (C.Empty())
                return false;
            ItemStackRequestActionsEntry a;
            a.typeId = ItemStackRequestActionsEntryTypeId::Drop;
            a.legacyTypeId = LegacyActionId(a.typeId);
            a.count = static_cast<uint8_t>(whole ? std::min(C.count, 255) : 1);
            Address(a.source, kInvCursor, raw);
            r.actions.push_back(a);
            if (legacyInventory) {
                ItemV4 dropped = raw;
                dropped.count = static_cast<decltype(dropped.count)>(a.count);
                legacyDrops.push_back(std::move(dropped));
            }
            C.count -= a.count;
            raw.count = static_cast<uint16_t>(raw.count - a.count);
            if (C.count <= 0) {
                C = ItemStackInfo{};
                raw = ItemV4{};
            }
            return true;
        });
    }

    bool GameSession::SendDropRequest(int slot, int count) {
        if (IsJava())
            return JavaClick(slot, count <= 0 ? 1 : 0, 4);
        if (slot < 0 || slot >= 36)
            return false;
        {
            std::lock_guard lock(statusMutex);
            if (InvInfoLocked(slot).Empty() || LockedInSlot(InvRawLocked(slot)))
                return false;
        }
        InvEnqueue([this, slot, count](ItemStackRequest& r) {
            auto& shown = InvInfoLocked(slot);
            auto& raw = InvRawLocked(slot);
            if (shown.Empty() || raw.count != shown.count || LockedInSlot(raw))
                return false;
            ItemStackRequestActionsEntry action;
            action.typeId = ItemStackRequestActionsEntryTypeId::Drop;
            action.legacyTypeId = LegacyActionId(action.typeId);
            action.count = static_cast<uint8_t>(std::min({shown.count, 255, count <= 0 ? 255 : count}));
            action.randomly = false;
            Address(action.source, slot, raw);
            r.actions.push_back(action);
            if (legacyInventory) {
                ItemV4 dropped = raw;
                dropped.count = action.count;
                legacyDrops.push_back(std::move(dropped));
            }
            shown.count -= action.count;
            raw.count = static_cast<uint16_t>(raw.count - action.count);
            if (shown.count == 0) {
                shown = {};
                raw = {};
            }
            return true;
        });
        return true;
    }

    bool GameSession::SwapInventorySlots(int a, int b) {
        if (IsJava()) {
            if (b >= 0 && b < 9)
                return JavaClick(a, b, 2);
            if (a >= 0 && a < 9)
                return JavaClick(b, a, 2);
            return false;
        }
        if (a < 0 || a >= 36 || b < 0 || b >= 36 || a == b)
            return false;
        {
            std::lock_guard lock(statusMutex);
            if ((InvInfoLocked(a).Empty() && InvInfoLocked(b).Empty()) || LockedInSlot(InvRawLocked(a)) ||
                LockedInSlot(InvRawLocked(b)))
                return false;
        }
        InvEnqueue([this, a, b](ItemStackRequest& r) {
            Mover m{*this, r, [this](int slot) -> ItemStackInfo& { return InvInfoLocked(slot); },
                    [this](int slot) -> ItemV4& { return InvRawLocked(slot); }};
            if (m.info(a).Empty() && m.info(b).Empty())
                return false;
            return m.Swap(a, b);
        });
        return true;
    }

    void GameSession::InvDropSlot(int addr, bool whole) {
        if (IsJava()) {
            JavaClick(addr, whole ? 1 : 0, 4);
            return;
        }
        if (addr < 0 || addr >= 36)
            return;
        DropInventorySlot(addr, whole);
    }

    void GameSession::InvReturnCursor() {
        if (IsJava())
            return;
        for (int src : {kInvCursor, kInvCraft0, kInvCraft0 + 1, kInvCraft0 + 2, kInvCraft0 + 3, kInvWork0,
                        kInvWork0 + 1, kInvWork0 + 2, kInvWork0 + 3, kInvWork0 + 4, kInvWork0 + 5,
                        kInvWork0 + 6, kInvWork0 + 7, kInvWork0 + 8}) {
            InvEnqueue([this, src](ItemStackRequest& r) {
                Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                        [this](int a) -> ItemV4& { return InvRawLocked(a); }};
                const bool ok = QuickMove(m, src, {{0, 8}, {9, 35}});
                if (src >= kInvCraft0)
                    InvRecomputeOutputLocked();
                return ok;
            });
        }
    }
}

namespace perlin {
    bool GameSession::TakeHorseOpened() {
        std::lock_guard lock(statusMutex);
        const bool v = horseJustOpened;
        horseJustOpened = false;
        return v;
    }

    bool GameSession::BuildLegacyInventoryLocked(const InvSnapshot& before, InventoryTransactionPacket& pkt) {
        pkt.transaction.transactionType = TransactionTransactionType::Normal;
        const auto place = [&](int a, int& window, int& slot) {
            slot = a;
            if (a < 36) {
                window = 0;
                return true;
            }
            if (a >= kInvArmor0 && a < kInvOffhand) {
                window = 120;
                slot = a - kInvArmor0;
                return true;
            }
            if (a == kInvOffhand) {
                window = 119;
                slot = 0;
                return true;
            }
            if (a == kInvCursor) {
                window = 124;
                slot = 0;
                return true;
            }
            if (a >= kInvCraft0 && a < kInvOutput) {
                window = 124;
                slot = 28 + a - kInvCraft0;
                return true;
            }
            if (a >= kInvWork0 && a < kInvSlots) {
                window = 124;
                slot = 32 + a - kInvWork0;
                return true;
            }
            if (a >= kInvChest0 && a < kInvTotal && chestWindow >= 0) {
                window = chestWindow;
                slot = a - kInvChest0;
                return true;
            }
            if (a >= kInvHorse0 && a < kInvChest0 && horseWindow >= 0) {
                window = horseWindow;
                slot = a - kInvHorse0;
                return true;
            }
            return false;
        };
        const auto oldRaw = [&](int a) -> const ItemV4& {
            if (a < 36)
                return before.raw[a];
            if (a >= kInvChest0)
                return before.chest[a - kInvChest0];
            if (a >= kInvHorse0)
                return before.horse[a - kInvHorse0];
            return before.extra[a - 36];
        };
        const auto same = [](const ItemV4& x, const ItemV4& y) {
            return x.count == y.count && SameStack(x, y);
        };
        for (int a = 0; a < kInvTotal; a++) {
            if (a == kInvOutput)
                continue;
            const ItemV4& was = oldRaw(a);
            ItemV4 now = InvRawLocked(a);
            if (same(was, now))
                continue;
            int window = 0, slot = 0;
            if (!place(a, window, slot))
                return false;
            if (now.hasStackId && now.stackId.value_or(0) <= 0) {
                now.hasStackId = false;
                now.stackId.reset();
            }
            TransactionActionsEntry e;
            e.sourceType = TransactionActionsEntrySourceType::Container;
            e.windowId = static_cast<int8_t>(window);
            e.slot = static_cast<uint32_t>(slot);
            e.oldItem = was;
            if (e.oldItem.hasStackId && e.oldItem.stackId.value_or(0) <= 0) {
                e.oldItem.hasStackId = false;
                e.oldItem.stackId.reset();
            }
            e.newItem = now;
            pkt.transaction.actions.push_back(std::move(e));
        }
        for (ItemV4& dropped : legacyDrops) {
            if (dropped.hasStackId && dropped.stackId.value_or(0) <= 0) {
                dropped.hasStackId = false;
                dropped.stackId.reset();
            }
            TransactionActionsEntry w;
            w.sourceType = TransactionActionsEntrySourceType::WorldInteraction;
            w.flags = 0u;
            w.slot = 0;
            w.oldItem = ItemV4{};
            w.newItem = std::move(dropped);
            pkt.transaction.actions.push_back(std::move(w));
        }
        legacyDrops.clear();
        return !pkt.transaction.actions.empty();
    }

    GameSession::FurnaceProgress GameSession::Furnace() const {
        if (IsJava()) {
            std::lock_guard lock(statusMutex);
            FurnaceProgress out;
            if (javaInventory.kind != java::WindowKind::Furnace)
                return out;
            const auto& p = javaInventory.property;
            out.burn = p[1] > 0 ? std::clamp(float(p[0]) / p[1], 0.f, 1.f) : 0;
            out.cook = p[3] > 0 ? std::clamp(float(p[2]) / p[3], 0.f, 1.f) : 0;
            return out;
        }
        FurnaceProgress out;
        int window = -1, kind = -1;
        {
            std::lock_guard lock(statusMutex);
            window = chestWindow;
            kind = inventory.furnaceKind;
        }
        if (kind < 0 || window < 0)
            return out;
        std::lock_guard<std::mutex> lk(worldExtraMutex);
        const auto it = windowData.find(window);
        if (it == windowData.end())
            return out;
        const auto get = [&](int k) {
            const auto v = it->second.find(k);
            return v == it->second.end() ? 0 : v->second;
        };
        const float total = kind == 0 ? 200.0f : 100.0f;
        out.cook = std::clamp(static_cast<float>(get(0)) / total, 0.0f, 1.0f);
        const int max = get(2);
        out.burn =
            max > 0 ? std::clamp(static_cast<float>(get(1)) / static_cast<float>(max), 0.0f, 1.0f) : 0.0f;
        return out;
    }

    bool GameSession::TakeChestOpened() {
        std::lock_guard lock(statusMutex);
        const bool v = chestJustOpened;
        chestJustOpened = false;
        return v;
    }

    bool GameSession::TakeWorkbenchOpened() {
        std::lock_guard lock(statusMutex);
        const bool v = workbenchJustOpened;
        workbenchJustOpened = false;
        return v;
    }

    bool GameSession::RecipeBookUsesUnlocks() const {
        const WorldSettings settings = World();
        const int rawMode = gameType.load();
        const int mode = rawMode == 5 ? settings.worldGameMode : rawMode;
        const auto rule = settings.rules.find("recipesunlock");
        return mode != 1 && mode != 6 && (rule == settings.rules.end() || rule->second != 0);
    }

    bool GameSession::RecipeOutputUnlockedLocked(const RecipeInfo& recipe) const {
        return std::ranges::any_of(recipes, [&](const RecipeInfo& candidate) {
            return candidate.outInfo.name == recipe.outInfo.name &&
                   candidate.outInfo.aux == recipe.outInfo.aux &&
                   candidate.outInfo.blockRuntimeId == recipe.outInfo.blockRuntimeId &&
                   candidate.outInfo.count == recipe.outInfo.count &&
                   recipeUnlocks.Allows(candidate.id, candidate.alwaysUnlocked);
        });
    }

    std::vector<GameSession::RecipeEntry> GameSession::GetRecipes(int side) const {
        if (IsJava() && javaModern)
            return JavaRecipes(side);

        const bool filterLocked = RecipeBookUsesUnlocks();
        std::lock_guard lock(statusMutex);
        std::vector<RecipeEntry> out;
        std::vector<bool> unlocked;
        std::map<std::string, size_t> byKey;
        for (size_t ri = 0; ri < recipes.size(); ri++) {
            const RecipeInfo& r = recipes[ri];
            if (r.shaped ? (r.w > side || r.h > side) : (static_cast<int>(r.in.size()) > side * side))
                continue;
            int counts[36];
            for (int i = 0; i < 36; i++)
                counts[i] = (i < 9 ? inventory.hotbar[i] : inventory.main[i - 9]).count;
            bool craftable = true;
            for (const auto& src : r.in) {
                if (src.empty)
                    continue;
                const Ing ing{src.empty, src.name, src.tag, src.meta};
                bool found = false;
                for (int i = 0; i < 36 && !found; i++) {
                    const ItemStackInfo& it = i < 9 ? inventory.hotbar[i] : inventory.main[i - 9];
                    if (counts[i] > 0 && !it.Empty() && IngMatches(ing, it)) {
                        counts[i]--;
                        found = true;
                    }
                }
                if (!found) {
                    craftable = false;
                    break;
                }
            }
            const std::string key = r.outInfo.name + ";" + std::to_string(r.outInfo.aux) + ";" +
                                    std::to_string(r.outInfo.blockRuntimeId) + ";" +
                                    std::to_string(r.outInfo.count);
            if (const auto seen = byKey.find(key); seen != byKey.end()) {
                unlocked[seen->second] =
                    unlocked[seen->second] || recipeUnlocks.Allows(r.id, r.alwaysUnlocked);
                RecipeEntry& prev = out[seen->second];
                if (craftable && !prev.craftable) {
                    prev.craftable = true;
                    prev.index = static_cast<int>(ri);
                }
                continue;
            }
            byKey[key] = out.size();
            RecipeEntry e;
            e.index = static_cast<int>(ri);
            e.craftable = craftable;
            e.out = r.outInfo;
            out.push_back(std::move(e));
            unlocked.push_back(recipeUnlocks.Allows(r.id, r.alwaysUnlocked));
        }
        if (filterLocked) {
            std::vector<RecipeEntry> visible;
            for (size_t i = 0; i < out.size(); i++)
                if (unlocked[i])
                    visible.push_back(std::move(out[i]));
            return visible;
        }
        return out;
    }

    void GameSession::InvFillRecipe(int index) {
        if (IsJava()) {
            if (javaModern)
                JavaFillRecipe(index);

            return;
        }

        const bool filterLocked = RecipeBookUsesUnlocks();
        bool big;
        RecipeInfo recipe;
        {
            std::lock_guard lock(statusMutex);
            if (index < 0 || index >= static_cast<int>(recipes.size()))
                return;
            recipe = recipes[static_cast<size_t>(index)];
            if (filterLocked && !RecipeOutputUnlockedLocked(recipe))
                return;
            big = workbenchOpen;
        }
        const int side = big ? 3 : 2;
        for (int c = 0; c < side * side; c++) {
            const int addr = big ? kInvWork0 + c : kInvCraft0 + c;
            InvEnqueue([this, addr](ItemStackRequest& r) {
                Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                        [this](int a) -> ItemV4& { return InvRawLocked(a); }};
                if (InvInfoLocked(addr).Empty())
                    return false;
                const bool ok = QuickMove(m, addr, {{0, 8}, {9, 35}});
                InvRecomputeOutputLocked();
                return ok;
            });
        }
        const int w = recipe.shaped ? recipe.w : side;
        std::vector<int> usedSources;
        for (size_t k = 0; k < recipe.in.size(); k++) {
            const auto& src = recipe.in[k];
            if (src.empty)
                continue;
            const int cx = recipe.shaped ? static_cast<int>(k) % w : static_cast<int>(k) % side;
            const int cy = recipe.shaped ? static_cast<int>(k) / w : static_cast<int>(k) / side;
            const int addr = big ? kInvWork0 + cy * side + cx : kInvCraft0 + cy * side + cx;
            InvEnqueue([this, src, addr](ItemStackRequest& r) {
                Mover m{*this, r, [this](int a) -> ItemStackInfo& { return InvInfoLocked(a); },
                        [this](int a) -> ItemV4& { return InvRawLocked(a); }};
                const Ing ing{src.empty, src.name, src.tag, src.meta};
                for (int i = 0; i < 36; i++) {
                    const ItemStackInfo& it = InvInfoLocked(i);
                    if (it.Empty() || !IngMatches(ing, it))
                        continue;
                    m.Move(i, addr, 1);
                    InvRecomputeOutputLocked();
                    return true;
                }
                return false;
            });
        }
    }
}

namespace perlin {
    std::vector<GameSession::EffectState> GameSession::GetEffects() const {
        std::lock_guard lock(statusMutex);
        std::vector<EffectState> out;
        const uint64_t now = LastAuthTick();
        for (const ActiveEffect& e : activeEffects) {
            EffectState s;
            s.id = e.id;
            s.amplifier = e.amplifier;
            s.ambient = e.ambient;
            s.particles = e.particles;
            s.ticks = physics::bds::StatusEffectTicksAt(e.duration, e.appliedTick, now);
            if (s.ticks == 0)
                continue;
            out.push_back(s);
        }
        return out;
    }
}
