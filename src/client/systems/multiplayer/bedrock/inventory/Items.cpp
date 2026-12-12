#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "client/systems/multiplayer/ItemDamage.hpp"
#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"
#include "client/systems/text/ChatFormat.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "util/Log.hpp"
#include <algorithm>
#include <cstring>
#include <set>

namespace perlin {
    using namespace proto;
    namespace {
        bool FindNbtInt(const std::vector<uint8_t>& nbt, const char* name, int& out) {
            const size_t n = std::strlen(name);
            for (size_t i = 0; i + n + 3 <= nbt.size(); i++) {
                if (nbt[i] != 0x03)
                    continue;
                if (i + 3 + n + 4 <= nbt.size() && nbt[i + 1] == n && nbt[i + 2] == 0 &&
                    std::memcmp(&nbt[i + 3], name, n) == 0) {
                    int32_t v;
                    std::memcpy(&v, &nbt[i + 3 + n], 4);
                    out = v;
                    return true;
                }
                if (i + 2 + n < nbt.size() && nbt[i + 1] == n && std::memcmp(&nbt[i + 2], name, n) == 0) {
                    uint32_t raw = 0;
                    int shift = 0;
                    size_t p = i + 2 + n;
                    while (p < nbt.size() && shift < 35) {
                        const uint8_t b = nbt[p++];
                        raw |= static_cast<uint32_t>(b & 0x7f) << shift;
                        if (!(b & 0x80))
                            break;
                        shift += 7;
                    }
                    out = static_cast<int>((raw >> 1) ^ (~(raw & 1) + 1));
                    return true;
                }
            }
            return false;
        }

        bool FindNbtString(const std::vector<uint8_t>& nbt, const char* name, std::string& out) {
            const size_t n = std::strlen(name);
            for (size_t i = 0; i + n + 4 <= nbt.size(); i++) {
                if (nbt[i] != 0x08)
                    continue;
                size_t p = 0;
                if (nbt[i + 1] == n && nbt[i + 2] == 0 && std::memcmp(&nbt[i + 3], name, n) == 0)
                    p = i + 3 + n;
                else if (nbt[i + 1] == n && std::memcmp(&nbt[i + 2], name, n) == 0)
                    p = i + 2 + n;
                else
                    continue;
                size_t len = 0;
                if (p + 2 <= nbt.size() && nbt[i + 2] == 0 && nbt[i + 1] == n) {
                    len = nbt[p] | (static_cast<size_t>(nbt[p + 1]) << 8);
                    p += 2;
                } else {
                    int shift = 0;
                    while (p < nbt.size() && shift < 35) {
                        const uint8_t b = nbt[p++];
                        len |= static_cast<size_t>(b & 0x7f) << shift;
                        if (!(b & 0x80))
                            break;
                        shift += 7;
                    }
                }
                if (len == 0 || p + len > nbt.size() || len > 256)
                    continue;
                out.assign(reinterpret_cast<const char*>(&nbt[p]), len);
                return true;
            }
            return false;
        }

        bool Contains(const std::vector<uint8_t>& bytes, const char* text) {
            const size_t n = std::strlen(text);
            if (bytes.size() < n)
                return false;
            return std::search(bytes.begin(), bytes.end(), text, text + n) != bytes.end();
        }

    }

    session::ItemStackInfo bedrock::InventoryState::ConvertItemStack(const ItemV4& raw) {
        session::ItemStackInfo info;
        if (raw.networkId == 0 || raw.count == 0)
            return info;
        auto it = itemNames.find(raw.networkId);
        info.name = it == itemNames.end() ? std::string("minecraft:unknown") : it->second;
        if (it == itemNames.end()) {
            static std::set<int> reported;
            if (reported.insert(raw.networkId).second)
                Log("items", "unknown network id {} (registry has {} items)", raw.networkId,
                    itemNames.size());
        }
        info.networkId = raw.networkId;
        info.count = raw.count;
        info.aux = static_cast<int>(raw.metadata);
        info.blockRuntimeId = raw.blockRuntimeId;
        if (raw.blockRuntimeId != 0 && it != itemNames.end()) {
            auto& pal = BlockPalette::Instance();
            const uint16_t local = pal.InternRuntime(static_cast<int32_t>(raw.blockRuntimeId));
            const int32_t hash = pal.NetworkId(local);
            if (local != 0 && pal.Name(local).empty() && pal.LearnName(hash, it->second)) {
                Log("blocks", "learned {} for block id {} from an item stack", it->second, hash);
                game.blockNamesLearned = true;
            }
        }
        if (const auto* with = std::get_if<ItemExtraDataWithBlockingTick>(&raw.extra))
            info.canDestroy = with->canDestroy;
        else if (const auto* without = std::get_if<ItemExtraDataWithoutBlockingTick>(&raw.extra))
            info.canDestroy = without->canDestroy;
        if (const auto* nbt = bedrock::actions::NbtOf(raw)) {
            int damage = 0;
            FindNbtString(*nbt, "Name", info.customName);
            if (FindNbtInt(*nbt, "Damage", damage))
                info.damage = std::max(0, damage);
            const ItemNbtInfo parsed = ParseItemNbt(*nbt);
            if (parsed.ok) {
                info.nbtTags = parsed.tagCount;
                info.hasColor = parsed.hasColor;
                info.color = parsed.color;
                info.enchants = parsed.enchants;
                info.lore = parsed.lore;
                info.chargedItemName = parsed.chargedItemName;
                info.chargedItemCount = parsed.chargedItemCount;
                // A charged projectile has its own Name and Damage fields.
                // Successful structured parsing takes precedence over byte
                // searches that cannot distinguish nested item metadata.
                info.customName = parsed.customName;
                info.damage = parsed.hasDamage ? std::max(0, parsed.damage) : 0;
            }
            info.enchanted = !info.enchants.empty() || Contains(*nbt, "ench") ||
                             Contains(*nbt, "Enchantments") || Contains(*nbt, "StoredEnchantments") ||
                             Contains(*nbt, "minecraft:enchantments");
        }
        static const char* const kAlwaysGlint[] = {"minecraft:enchanted_golden_apple",
                                                   "minecraft:experience_bottle", "minecraft:nether_star",
                                                   "minecraft:end_crystal", "minecraft:enchanted_book"};
        for (const char* name : kAlwaysGlint)
            if (info.name == name)
                info.enchanted = true;
        return info;
    }

    bool bedrock::InventoryState::ItemOnCooldownLocked(const ItemV4& item,
                                                       std::optional<itemcooldown::Type> action) const {
        if (item.networkId == 0 || item.count == 0)
            return false;
        const auto name = itemNames.find(item.networkId);
        if (name == itemNames.end())
            return false;
        const auto definition = itemCooldownDefinitions.find(name->second);
        return definition != itemCooldownDefinitions.end() &&
               (!action || definition->second.type == *action) &&
               itemCooldowns.Active(definition->second.category);
    }

    void bedrock::InventoryState::ResetRevisions() {
        ++itemStateRevision;
        itemSlotRevisions.fill(0);
        itemCooldownRevisions.clear();
    }
}
