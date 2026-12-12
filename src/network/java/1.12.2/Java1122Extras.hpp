#pragma once
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include <set>
#include <map>

namespace perlin::java::v1122 {
    inline bool ReadCount(Reader& in, uint32_t& count, uint32_t max = 65536) {
        count = in.Var();
        return in.ok && count <= max && count <= in.Remaining();
    }
    inline bool ReadBool(Reader& in, bool& value) {
        const auto raw = in.U8();
        value = raw != 0;
        return in.ok && raw <= 1;
    }
    struct BossUpdate {
        std::array<uint8_t, 16> uuid{};
        uint32_t action = 0, color = 0, overlay = 0;
        std::string title;
        float health = 1;
        uint8_t flags = 0;
    };
    inline bool ReadBossUpdate(Reader& in, BossUpdate& out) {
        BossUpdate next;
        const auto uuid = in.Raw(16);
        if (!in.ok)
            return false;
        std::copy(uuid.begin(), uuid.end(), next.uuid.begin());
        next.action = in.Var();
        if (next.action > 5)
            return false;
        if (next.action == 0 || next.action == 3)
            next.title = in.String();
        if (next.action == 0 || next.action == 2)
            next.health = in.F32();
        if (next.action == 0 || next.action == 4) {
            next.color = in.Var();
            next.overlay = in.Var();
        }
        if (next.action == 0 || next.action == 5)
            next.flags = in.U8();
        if (!Complete(in) || !std::isfinite(next.health) || next.color > 6 || next.overlay > 4)
            return false;
        out = std::move(next);
        return true;
    }
    struct PassengerUpdate {
        uint32_t vehicle = 0;
        std::vector<uint32_t> riders;
    };
    inline bool ReadPassengers(Reader& in, PassengerUpdate& out) {
        PassengerUpdate next;
        next.vehicle = in.Var();
        uint32_t count;
        if (!ReadCount(in, count, 4096))
            return false;
        std::set<uint32_t> seen;
        for (uint32_t i = 0; i < count; ++i) {
            const auto rider = in.Var();
            if (rider == next.vehicle || !seen.insert(rider).second)
                return false;
            next.riders.push_back(rider);
        }
        if (!Complete(in))
            return false;
        out = std::move(next);
        return true;
    }
    struct RecipesUpdate {
        uint32_t action = 0;
        bool open = false, filter = false;
        std::vector<uint32_t> recipes, highlighted;
    };
    inline bool ReadRecipes(Reader& in, RecipesUpdate& out) {
        RecipesUpdate next;
        next.action = in.Var();
        if (next.action > 2 || !ReadBool(in, next.open) || !ReadBool(in, next.filter))
            return false;
        auto ids = [&](std::vector<uint32_t>& list) {
            uint32_t count;
            if (!ReadCount(in, count))
                return false;
            for (uint32_t i = 0; i < count; ++i)
                list.push_back(in.Var());
            return in.ok;
        };
        if (!ids(next.recipes) || (next.action == 0 && !ids(next.highlighted)) || !Complete(in))
            return false;
        out = std::move(next);
        return true;
    }
    struct AdvancementDisplay {
        std::string title, description, background;
        Slot icon;
        uint32_t frame = 0, flags = 0;
        float x = 0, y = 0;
    };
    struct AdvancementDefinition {
        std::string id, parent;
        std::optional<AdvancementDisplay> display;
        std::vector<std::string> criteria;
        std::vector<std::vector<std::string>> requirements;
    };
    using AdvancementProgress = std::map<std::string, std::optional<int64_t>>;
    struct AdvancementUpdate {
        bool reset = false;
        std::vector<std::string> added, removed;
        std::vector<AdvancementDefinition> definitions;
        std::map<std::string, AdvancementProgress> progress;
    };
    inline bool ReadAdvancements(Reader& in, AdvancementUpdate& out) {
        AdvancementUpdate next;
        uint32_t count;
        if (!ReadBool(in, next.reset) || !ReadCount(in, count, 16384))
            return false;
        auto strings = [&](std::vector<std::string>& list) {
            uint32_t n;
            if (!ReadCount(in, n, 16384))
                return false;
            for (uint32_t i = 0; i < n; ++i)
                list.push_back(in.String());
            return in.ok;
        };
        for (uint32_t i = 0; i < count; ++i) {
            AdvancementDefinition def;
            def.id = in.String();
            bool parent, display;
            if (def.id.empty() || !ReadBool(in, parent))
                return false;
            if (parent)
                def.parent = in.String();
            if (!ReadBool(in, display))
                return false;
            if (display) {
                AdvancementDisplay d;
                d.title = in.String();
                d.description = in.String();
                if (!ReadSlot(in, d.icon))
                    return false;
                d.frame = in.Var();
                if (d.frame > 2)
                    return false;
                d.flags = in.U32();
                if (d.flags & 1)
                    d.background = in.String();
                d.x = in.F32();
                d.y = in.F32();
                if (!std::isfinite(d.x) || !std::isfinite(d.y))
                    return false;
                def.display = std::move(d);
            }
            if (!strings(def.criteria))
                return false;
            uint32_t requirements;
            if (!ReadCount(in, requirements, 16384))
                return false;
            for (uint32_t j = 0; j < requirements; ++j) {
                def.requirements.emplace_back();
                if (!strings(def.requirements.back()))
                    return false;
            }
            next.added.push_back(def.id);
            next.definitions.push_back(std::move(def));
        }
        if (!strings(next.removed) || !ReadCount(in, count, 16384))
            return false;
        for (uint32_t i = 0; i < count; ++i) {
            auto id = in.String();
            uint32_t criteria;
            if (id.empty() || !ReadCount(in, criteria, 16384))
                return false;
            AdvancementProgress progress;
            for (uint32_t j = 0; j < criteria; ++j) {
                auto name = in.String();
                bool achieved;
                if (name.empty() || !ReadBool(in, achieved))
                    return false;
                std::optional<int64_t> date;
                if (achieved)
                    date = std::bit_cast<int64_t>(in.U64());
                progress.insert_or_assign(std::move(name), date);
            }
            next.progress.insert_or_assign(std::move(id), std::move(progress));
        }
        if (!Complete(in))
            return false;
        out = std::move(next);
        return true;
    }
    struct AdvancementState {
        std::map<std::string, AdvancementDefinition> definitions;
        std::map<std::string, AdvancementProgress> progress;
        void Clear() {
            definitions.clear();
            progress.clear();
        }
        void Apply(AdvancementUpdate update) {
            if (update.reset)
                Clear();
            std::set<std::string> removed(update.removed.begin(), update.removed.end());
            // Removing a root also removes its descendants (AdvancementList.removeAll).
            std::multimap<std::string, std::string> children;
            for (const auto& [id, def] : definitions)
                if (!def.parent.empty())
                    children.emplace(def.parent, id);
            std::vector<std::string> pending(removed.begin(), removed.end());
            for (size_t i = 0; i < pending.size(); ++i) {
                const auto [begin, end] = children.equal_range(pending[i]);
                for (auto it = begin; it != end; ++it)
                    if (removed.insert(it->second).second)
                        pending.push_back(it->second);
            }
            for (const auto& id : removed) {
                definitions.erase(id);
                progress.erase(id);
            }
            for (auto& def : update.definitions) {
                auto id = def.id;
                definitions.insert_or_assign(std::move(id), std::move(def));
            }
            for (auto& [id, p] : update.progress)
                if (definitions.contains(id))
                    progress.insert_or_assign(id, std::move(p));
        }
        bool Completed(const std::string& id) const {
            auto def = definitions.find(id);
            auto p = progress.find(id);
            if (def == definitions.end() || p == progress.end() || def->second.requirements.empty())
                return false;
            // Requirements are AND-of-OR groups, not a count of completed criteria.
            for (const auto& group : def->second.requirements) {
                bool any = false;
                for (const auto& name : group) {
                    const auto criterion = p->second.find(name);
                    if (criterion != p->second.end() && criterion->second.has_value()) {
                        any = true;
                        break;
                    }
                }
                if (!any)
                    return false;
            }
            return true;
        }
    };
}
