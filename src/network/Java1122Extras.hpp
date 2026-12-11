#pragma once
#include "network/Java1122SessionWire.hpp"
#include <set>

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
        if (!in.ok) return false;
        std::copy(uuid.begin(), uuid.end(), next.uuid.begin());
        next.action = in.Var();
        if (next.action > 5) return false;
        if (next.action == 0 || next.action == 3) next.title = in.String();
        if (next.action == 0 || next.action == 2) next.health = in.F32();
        if (next.action == 0 || next.action == 4) {
            next.color = in.Var(); next.overlay = in.Var();
        }
        if (next.action == 0 || next.action == 5) next.flags = in.U8();
        if (!Complete(in) || !std::isfinite(next.health) || next.color > 6 || next.overlay > 4) return false;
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
        if (!ReadCount(in, count, 4096)) return false;
        std::set<uint32_t> seen;
        for (uint32_t i = 0; i < count; ++i) {
            const auto rider = in.Var();
            if (rider == next.vehicle || !seen.insert(rider).second) return false;
            next.riders.push_back(rider);
        }
        if (!Complete(in)) return false;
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
        if (next.action > 2 || !ReadBool(in, next.open) || !ReadBool(in, next.filter)) return false;
        auto ids = [&](std::vector<uint32_t>& list) {
            uint32_t count;
            if (!ReadCount(in, count)) return false;
            for (uint32_t i = 0; i < count; ++i) list.push_back(in.Var());
            return in.ok;
        };
        if (!ids(next.recipes) || (next.action == 0 && !ids(next.highlighted)) || !Complete(in)) return false;
        out = std::move(next);
        return true;
    }
    struct AdvancementUpdate {
        bool reset = false;
        std::vector<std::string> added, removed;
    };
    inline bool ReadAdvancements(Reader& in, AdvancementUpdate& out) {
        AdvancementUpdate next;
        uint32_t count;
        if (!ReadBool(in, next.reset) || !ReadCount(in, count, 16384)) return false;
        auto strings = [&]() {
            uint32_t n;
            if (!ReadCount(in, n, 16384)) return false;
            for (uint32_t i = 0; i < n; ++i) in.String();
            return in.ok;
        };
        for (uint32_t i = 0; i < count; ++i) {
            next.added.push_back(in.String());
            bool parent, display;
            if (!ReadBool(in, parent)) return false;
            if (parent) in.String();
            if (!ReadBool(in, display)) return false;
            if (display) {
                in.String(); in.String(); // title, description
                Slot icon;
                if (!ReadSlot(in, icon) || in.Var() > 2) return false;
                const auto flags = in.U32();
                if (flags & 1) in.String();
                if (!std::isfinite(in.F32()) || !std::isfinite(in.F32())) return false;
            }
            if (!strings()) return false; // criteria
            uint32_t requirements;
            if (!ReadCount(in, requirements, 16384)) return false;
            for (uint32_t j = 0; j < requirements; ++j) if (!strings()) return false;
        }
        if (!ReadCount(in, count, 16384)) return false;
        for (uint32_t i = 0; i < count; ++i) next.removed.push_back(in.String());
        if (!ReadCount(in, count, 16384)) return false;
        for (uint32_t i = 0; i < count; ++i) {
            in.String();
            uint32_t criteria;
            if (!ReadCount(in, criteria, 16384)) return false;
            for (uint32_t j = 0; j < criteria; ++j) {
                in.String();
                bool achieved;
                if (!ReadBool(in, achieved)) return false;
                if (achieved) in.U64();
            }
        }
        if (!Complete(in)) return false;
        out = std::move(next);
        return true;
    }
}
