#pragma once
#include "network/java/JavaProtocol.hpp"
#include <map>
#include <set>

namespace perlin::java {
    struct TeamUpdate {
        std::string id, display, prefix, suffix, visibility;
        uint8_t mode = 0, flags = 0;
        int color = -1;
        std::vector<std::string> members;
    };
    // The vanilla 1.8.9 packet reads a signed byte, not a validated color enum.
    // Proxies can send formatting or reset values; only 0..15 select a colored sidebar.
    inline int TeamColor(uint8_t raw) {
        return raw <= 15 ? static_cast<int>(raw) : -1;
    }
    inline bool ReadTeam(Reader& r, TeamUpdate& out, std::string_view* error = nullptr, bool modern = false) {
        auto fail = [&](std::string_view reason) {
            if (error)
                *error = reason;
            return false;
        };
        TeamUpdate t;
        t.id = r.String(64);
        t.mode = r.U8();
        if (!r.ok)
            return fail("team header");
        if (t.mode > 4)
            return fail("team action");
        if (t.mode == 0 || t.mode == 2) {
            t.display = r.String(128);
            t.prefix = r.String(64);
            t.suffix = r.String(64);
            t.flags = r.U8();
            t.visibility = r.String(128);
            if (modern)
                r.String(128); // collision rule
            t.color = TeamColor(r.U8());
            if (!r.ok)
                return fail("team information");
        }
        if (t.mode == 0 || t.mode == 3 || t.mode == 4) {
            const uint32_t count = r.Var();
            if (!r.ok || count > 16384 || count > r.Remaining())
                return fail("team member count");
            t.members.reserve(count);
            for (uint32_t i = 0; i < count; i++) {
                t.members.push_back(r.String(160));
                if (!r.ok)
                    return fail("team member name");
            }
        }
        if (!r.ok || r.Remaining())
            return fail("team trailing data");
        out = std::move(t);
        if (error)
            *error = {};
        return true;
    }
    // A team update is optional presentation state, not a gameplay transition. The
    // caller already has a complete length-delimited frame. Never publish a partial
    // update, but consume a malformed team body without poisoning the next frame.
    inline bool ConsumeTeamPacket(Reader& frame, TeamUpdate& out, std::string_view& error,
                                  bool modern = false) {
        Reader body{frame.Raw(frame.Remaining())};
        if (!frame.ok) {
            error = "team frame";
            return false;
        }
        return ReadTeam(body, out, &error, modern);
    }
    inline std::string LegacySidebarKey(std::string_view name) {
        std::string visible;
        visible.reserve(name.size());
        for (size_t i = 0; i < name.size();) {
            const unsigned char c = name[i];
            if (c >= 0xf0 && c <= 0xf4 && i + 3 < name.size() &&
                (static_cast<unsigned char>(name[i + 1]) & 0xc0) == 0x80 &&
                (static_cast<unsigned char>(name[i + 2]) & 0xc0) == 0x80 &&
                (static_cast<unsigned char>(name[i + 3]) & 0xc0) == 0x80) {
                i += 4;
                continue;
            }
            visible.push_back(name[i++]);
        }
        return visible;
    }
    struct TeamBook {
        std::map<std::string, TeamUpdate> teams;
        std::map<std::string, std::string> membership;
        void Clear() {
            teams.clear();
            membership.clear();
        }
        // NetHandlerPlayClient.handleTeams: creating an existing team, or changing a team
        // that does not exist, throws before anything changes. Removing a player who is not
        // on the team throws and stops the remaining removals.
        void Apply(const TeamUpdate& t) {
            const bool exists = teams.contains(t.id);
            if (t.mode == 0 && exists)
                return;
            if (t.mode != 0 && !exists)
                return;
            if (t.mode == 1) {
                std::erase_if(membership, [&](const auto& entry) {
                    return entry.second == t.id;
                });
                teams.erase(t.id);
                return;
            }
            if (t.mode == 0 || t.mode == 2) {
                auto data = t;
                data.members.clear();
                teams[t.id] = std::move(data);
            }
            if (t.mode == 0 || t.mode == 3) {
                for (const auto& m : t.members)
                    membership[m] = t.id;
            } else if (t.mode == 4) {
                for (const auto& m : t.members) {
                    auto it = membership.find(m);
                    if (it == membership.end() || it->second != t.id)
                        break;
                    membership.erase(it);
                }
            }
        }
        const TeamUpdate* Find(const std::string& member) const {
            auto m = membership.find(member);
            if (m == membership.end())
                return nullptr;
            auto t = teams.find(m->second);
            return t == teams.end() ? nullptr : &t->second;
        }
        bool NameVisible(const std::string& member, const std::string& viewer, bool invisible) const {
            const auto* team = Find(member);
            const auto* own = Find(viewer);
            const bool same = team && own && team->id == own->id;
            if (invisible && !(same && (team->flags & 2)))
                return false;
            if (!team)
                return true;
            if (team->visibility == "never")
                return false;
            if (team->visibility == "hideForOtherTeams")
                return !own || same;
            if (team->visibility == "hideForOwnTeam")
                return !own || !same;
            return true;
        }
        std::string Format(const std::string& name) const {
            if (const auto* t = Find(name))
                return t->prefix + name + t->suffix;
            return name;
        }
        std::string FormatSidebar(const std::string& name) const {
            auto visible = LegacySidebarKey(name);
            if (const auto* t = Find(name))
                return t->prefix + visible + t->suffix;
            return visible;
        }
    };
}
