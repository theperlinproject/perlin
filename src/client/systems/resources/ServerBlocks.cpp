#include "client/systems/resources/ServerBlocks.hpp"
#include "util/Strings.hpp"
#include "world/item/Items.hpp"

#include <set>
#include <string_view>

namespace perlin {
    ServerBlocks& ServerBlocks::Instance() {
        static ServerBlocks instance;
        return instance;
    }

    void ServerBlocks::Replace(std::vector<CustomBlockDef> defs, Collisions newCollisions) {
        std::lock_guard lock(mutex);
        waiting.clear();
        waitingSet.clear();
        collisions = std::move(newCollisions);
        collisionRevision.fetch_add(1, std::memory_order_release);
        if (defs == all) {
            return;
        }
        index.clear();
        wanted.clear();
        built.clear();
        for (size_t i = 0; i < defs.size(); i++) {
            index[defs[i].name] = i;
            wanted.insert(defs[i].name);
        }
        pending = defs;
        all = std::move(defs);
    }

    std::optional<float> ServerBlocks::MiningHardness(const std::string& name) const {
        std::lock_guard lock(mutex);
        const auto it = index.find(name);
        if (it == index.end())
            return std::nullopt;
        return all[it->second].miningHardness;
    }

    void ServerBlocks::Want(const std::string& name, int chunkX, int chunkZ) {
        std::lock_guard lock(mutex);
        const auto it = index.find(name);
        if (it == index.end())
            return;
        if (wanted.insert(name).second)
            pending.push_back(all[it->second]);
        else if (built.contains(name))
            return;
        if (chunkX != kNoChunk &&
            waitingSet.insert((static_cast<int64_t>(chunkX) << 32) | static_cast<uint32_t>(chunkZ)).second)
            waiting.emplace_back(chunkX, chunkZ);
    }

    void ServerBlocks::MarkBuilt(const std::string& name) {
        std::lock_guard lock(mutex);
        built.insert(name);
    }

    std::vector<CustomBlockDef> ServerBlocks::Take() {
        std::lock_guard lock(mutex);
        std::vector<CustomBlockDef> out;
        out.swap(pending);
        return out;
    }

    void ServerBlocks::Return(std::vector<CustomBlockDef> rest) {
        std::lock_guard lock(mutex);
        if (pending.empty()) {
            pending.swap(rest);
            return;
        }
        pending.insert(pending.begin(), std::make_move_iterator(rest.begin()),
                       std::make_move_iterator(rest.end()));
    }

    std::vector<std::pair<int, int>> ServerBlocks::TakeWaitingChunks() {
        std::lock_guard lock(mutex);
        std::vector<std::pair<int, int>> out;
        if (!pending.empty())
            return out;
        out.swap(waiting);
        waitingSet.clear();
        return out;
    }

    bool ServerBlocks::Pending() const {
        std::lock_guard lock(mutex);
        return !pending.empty();
    }

    std::vector<std::string> ServerBlocks::TextureNames() const {
        std::lock_guard lock(mutex);
        std::set<std::string> names;
        for (const CustomBlockDef& def : all) {
            for (const auto& [face, texture] : def.faceTexture)
                names.insert(texture);
            // Wherever a definition names a texture, in its materials or in a permutation.
            constexpr std::string_view key = "\"texture\"";
            for (size_t at = 0; (at = def.json.find(key, at)) != std::string::npos;) {
                at = def.json.find_first_not_of(" \t\r\n:", at + key.size());
                if (at == std::string::npos)
                    break;
                if (def.json[at] != '"')
                    continue;
                const size_t end = def.json.find('"', at + 1);
                if (end == std::string::npos)
                    break;
                names.insert(def.json.substr(at + 1, end - at - 1));
                at = end + 1;
            }
        }
        return {names.begin(), names.end()};
    }

    bool ServerBlocks::HasWaiting() const {
        std::lock_guard lock(mutex);
        return !waiting.empty();
    }

    void ServerBlocks::Requeue() {
        std::lock_guard lock(mutex);
        pending.clear();
        built.clear();
        for (const std::string& name : wanted)
            if (const auto it = index.find(name); it != index.end())
                pending.push_back(all[it->second]);
        for (const auto& [name, at] : index)
            if (!wanted.contains(name)) {
                wanted.insert(name);
                pending.push_back(all[at]);
            }
    }

    void ServerBlocks::Reset() {
        std::lock_guard lock(mutex);
        pending.clear();
        all.clear();
        index.clear();
        wanted.clear();
        built.clear();
        waiting.clear();
        waitingSet.clear();
        collisions.clear();
        collisionRevision.fetch_add(1, std::memory_order_release);
    }

    void ServerBlocks::SetCollision(const std::string& name, CustomBlockCollision collision) {
        std::lock_guard lock(mutex);
        collisions[name] = std::move(collision);
        collisionRevision.fetch_add(1, std::memory_order_release);
    }

    bool ServerBlocks::Collision(const std::string& name, CustomBlockCollision& out) const {
        std::lock_guard lock(mutex);
        const auto it = collisions.find(name);
        if (it == collisions.end())
            return false;
        out = it->second;
        return true;
    }

    void ServerBlocks::SetItem(CustomItemDef item) {
        std::lock_guard lock(mutex);
        const std::string key = item.name;
        items[key] = std::move(item);
    }

    bool ServerBlocks::Item(const std::string& name, CustomItemDef& out) const {
        std::lock_guard lock(mutex);
        const auto it = items.find(name);
        if (it == items.end())
            return false;
        out = it->second;
        return true;
    }

    bool ServerBlocks::ItemHasTag(const std::string& name, const std::string& tag) const {
        std::lock_guard lock(mutex);
        const auto it = items.find(name);
        return it != items.end() && std::ranges::contains(it->second.tags, tag);
    }

    items::ItemDefinition ServerBlocks::ItemRules(const std::string& name) const {
        if (str::StripNamespace(name).contains(':')) {
            std::lock_guard lock(mutex);
            if (const auto it = items.find(name); it != items.end())
                return it->second;
        }
        return items::find(name);
    }

    void ServerBlocks::ClearItems() {
        std::lock_guard lock(mutex);
        items.clear();
    }
}
