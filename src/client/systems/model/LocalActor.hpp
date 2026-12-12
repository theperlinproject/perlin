#pragma once

#include "network/Stream.hpp"
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace perlin::entity {
    // Outside the 10-bit Bedrock wire packet ID space. Never transmitted to a server.
    inline constexpr uint32_t kLocalActorRecord = 0x504C4101;
    inline constexpr uint64_t kLocalActorIdBase = 0x7fff000000000000ULL;
    inline constexpr size_t kLocalActorLimit = 1024;

    struct LocalActor {
        std::string type, nameTag;
        double x = 0, y = 0, z = 0;
        float yaw = 0, pitch = 0, headYaw = 0, scale = 1;
        int32_t variant = 0, markVariant = 0, color = 0;
        bool onGround = true;
        std::map<std::string, float> variables;
    };

    inline bool IsLocalActorId(uint64_t id) {
        return id >= kLocalActorIdBase && id <= 0x7fffffffffffffffULL;
    }
    inline bool ValidLocalActor(const LocalActor& a) {
        const auto finite = [](double n) {
            return std::isfinite(n);
        };
        if (a.type.empty() || a.type.size() > 256 || a.type.find(':') == std::string::npos ||
            a.type == "minecraft:player" || a.type.find('\0') != std::string::npos ||
            a.nameTag.size() > 1024 || !finite(a.x) || !finite(a.y) || !finite(a.z) || std::abs(a.x) > 3e7 ||
            std::abs(a.y) > 3e7 || std::abs(a.z) > 3e7 || !finite(a.yaw) || !finite(a.pitch) ||
            std::abs(a.pitch) > 90 || !finite(a.headYaw) || !finite(a.scale) || a.scale < 0.001f ||
            a.scale > 100 || a.variables.size() > 128)
            return false;
        for (const auto& [name, value] : a.variables) {
            if (name.empty() || name.size() > 128 || !finite(value))
                return false;
            for (char c : name)
                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.'))
                    return false;
        }
        return true;
    }

    // Full-state upserts make a periodic replay snapshot independently reconstructible.
    // The first byte after the varint id is the removal flag; no Bedrock protocol conversion.
    inline std::vector<uint8_t> EncodeLocalActor(uint64_t id, bool removed, LocalActor a = {}) {
        std::vector<uint8_t> bytes;
        net::WriteStream w(bytes);
        w.varint(id);
        w.boolean(removed);
        if (removed)
            return bytes;
        auto text = [&](std::string s) {
            auto n = static_cast<uint32_t>(s.size());
            w.varint(n);
            w.chars(s, n);
        };
        text(a.type);
        text(a.nameTag);
        w.le(a.x);
        w.le(a.y);
        w.le(a.z);
        w.le(a.yaw);
        w.le(a.pitch);
        w.le(a.headYaw);
        w.le(a.scale);
        w.le(a.variant);
        w.le(a.markVariant);
        w.le(a.color);
        w.boolean(a.onGround);
        auto n = static_cast<uint32_t>(a.variables.size());
        w.varint(n);
        for (auto [name, value] : a.variables) {
            text(name);
            w.le(value);
        }
        return bytes;
    }
    inline bool DecodeLocalActor(const std::vector<uint8_t>& bytes, uint64_t& id, bool& removed,
                                 LocalActor& a) {
        if (bytes.empty() || bytes.size() > 32768)
            return false;
        net::ReadStream r(bytes.data(), bytes.size());
        r.varint(id);
        r.boolean(removed);
        if (!r.ok || !IsLocalActorId(id))
            return false;
        if (removed)
            return r.remaining() == 0;
        a = {};
        auto text = [&](std::string& s, uint32_t cap) {
            uint32_t n = 0;
            r.varint(n);
            if (n > cap || !r.length(n)) {
                r.ok = false;
                return;
            }
            r.chars(s, n);
        };
        text(a.type, 256);
        text(a.nameTag, 1024);
        r.le(a.x);
        r.le(a.y);
        r.le(a.z);
        r.le(a.yaw);
        r.le(a.pitch);
        r.le(a.headYaw);
        r.le(a.scale);
        r.le(a.variant);
        r.le(a.markVariant);
        r.le(a.color);
        r.boolean(a.onGround);
        uint32_t n = 0;
        r.varint(n);
        if (!r.ok || n > 128)
            return false;
        for (uint32_t i = 0; i < n && r.ok; ++i) {
            std::string name;
            float value = 0;
            text(name, 128);
            r.le(value);
            a.variables[name] = value;
        }
        return r.ok && r.remaining() == 0 && ValidLocalActor(a);
    }
}
