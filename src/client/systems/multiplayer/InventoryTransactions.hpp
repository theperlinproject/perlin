#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include "client/systems/multiplayer/InventorySlots.hpp"

namespace perlin::inventory {
    template <class Extra> inline bool SameExtra(const Extra& a, const Extra& b) {
        return a.hasNbt == b.hasNbt && a.canPlaceOn == b.canPlaceOn && a.canDestroy == b.canDestroy &&
               a.nbt.has_value() == b.nbt.has_value() &&
               (!a.nbt || (a.nbt->version == b.nbt->version && a.nbt->nbt.bytes == b.nbt->nbt.bytes));
    }

    inline bool SameStack(const proto::ItemV4& a, const proto::ItemV4& b) {
        if (a.networkId != b.networkId || a.metadata != b.metadata || a.blockRuntimeId != b.blockRuntimeId)
            return false;
        if (a.extra.index() != b.extra.index()) {
            const auto emptyExtra = [](const proto::ItemV4& item) {
                if (std::holds_alternative<std::monostate>(item.extra))
                    return true;
                const auto* x = std::get_if<proto::ItemExtraDataWithoutBlockingTick>(&item.extra);
                return x && !x->nbt && x->canPlaceOn.empty() && x->canDestroy.empty();
            };
            return emptyExtra(a) && emptyExtra(b);
        }
        if (const auto* x = std::get_if<proto::ItemExtraDataWithBlockingTick>(&a.extra)) {
            const auto& y = std::get<proto::ItemExtraDataWithBlockingTick>(b.extra);
            return SameExtra(*x, y) && x->blockingTick == y.blockingTick;
        }
        if (const auto* x = std::get_if<proto::ItemExtraDataWithoutBlockingTick>(&a.extra))
            return SameExtra(*x, std::get<proto::ItemExtraDataWithoutBlockingTick>(b.extra));
        return true;
    }

    inline bool SameRaw(const proto::ItemV4& a, const proto::ItemV4& b) {
        return a.count == b.count && a.hasStackId == b.hasStackId && a.stackId == b.stackId &&
               SameStack(a, b);
    }

    // A rejected optimistic action owns only the slots that it changed, and
    // only until a newer write (including a byte-identical server correction).
    template <std::size_t N> struct PredictionJournal {
        std::bitset<N> changed;
        std::array<uint64_t, N> revision{};
        void Record(std::size_t slot, uint64_t& current) {
            changed.set(slot);
            revision[slot] = ++current;
        }
        bool Owns(std::size_t slot, uint64_t current) const {
            return changed.test(slot) && revision[slot] == current;
        }
    };

    constexpr int SlotCapacity(int address, int itemCapacity) {
        if ((address >= kArmor0 && address < kOffhand) || address == kHorse0 || address == kHorse0 + 1)
            return 1;
        return std::clamp(itemCapacity, 1, 255);
    }

    constexpr int TransferCount(int requested, int sourceCount, int destinationCount,
                                int destinationCapacity) {
        return std::max(
            0, std::min({requested, sourceCount, 255, std::max(0, destinationCapacity - destinationCount)}));
    }

    // This is a conservative capacity table for known vanilla items. The
    // server remains authoritative; arbitrary custom item limits need their
    // own registered component data rather than guessed name suffixes.
    constexpr int VanillaStackLimit(std::string_view full) {
        if (full.starts_with("minecraft:"))
            full.remove_prefix(10);
        else if (full.find(':') != std::string_view::npos)
            return 64;
        const auto n = full;
        if (n == "straw_bed" || n.ends_with("_cushion"))
            return 16;
        for (auto s :
             {"_sword",       "_pickaxe", "_axe",    "_shovel", "_hoe",      "_helmet",        "_chestplate",
              "_leggings",    "_boots",   "_boat",   "_raft",   "_minecart", "_bed",           "_shulker_box",
              "_horse_armor", "_harness", "_bucket", "_bundle", "_spear",    "_nautilus_armor"}) {
            if (n.ends_with(s))
                return 1;
        }
        for (auto s : {"bow",
                       "crossbow",
                       "trident",
                       "shield",
                       "elytra",
                       "fishing_rod",
                       "shears",
                       "flint_and_steel",
                       "carrot_on_a_stick",
                       "warped_fungus_on_a_stick",
                       "saddle",
                       "totem_of_undying",
                       "mace",
                       "brush",
                       "spyglass",
                       "minecart",
                       "goat_horn",
                       "wolf_armor",
                       "shulker_box",
                       "writable_book",
                       "enchanted_book",
                       "boat",
                       "bundle",
                       "bed",
                       "potion",
                       "splash_potion",
                       "lingering_potion",
                       "mushroom_stew",
                       "rabbit_stew",
                       "beetroot_soup",
                       "suspicious_stew",
                       "banner_pattern",
                       "photo_item",
                       "portfolio",
                       "medicine",
                       "sparkler",
                       "glow_stick"})
            if (n == s)
                return 1;
        if (n.starts_with("music_disc_") || n.ends_with("_banner_pattern"))
            return 1;
        for (auto s : {"ender_pearl", "snowball", "egg", "blue_egg", "brown_egg", "bucket", "honey_bottle",
                       "written_book", "banner", "board", "ice_bomb"})
            if (n == s)
                return 16;
        if (n.ends_with("_sign") || n.ends_with("_banner"))
            return 16;
        return 64;
    }

    // Equip one item into an empty armor slot. A stack of wearable heads can
    // leave a remainder in the hand; never replace occupied armor with a stack.
    constexpr bool WearableTransferAllowed(int heldCount, int wornCount) {
        return heldCount > 0 && (heldCount == 1 || wornCount == 0);
    }
}
