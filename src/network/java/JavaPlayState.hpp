#pragma once
#include "network/java/JavaSlot.hpp"
#include "util/JavaBorderBounds.hpp"
#include "util/JsonValue.hpp"
#include <chrono>
#include <cmath>
#include <map>
#include <set>

namespace perlin::java {
    // Java 1.8 NBT uses big-endian fields and an uncompressed compound on the wire.
    inline bool ReadNbtValue(Reader& in, uint8_t type, json::Value& out, unsigned depth, size_t& budget) {
        if (!in.ok || depth > 32 || !budget)
            return false;
        --budget;
        switch (type) {
        case 1:
            out = json::Value(int(static_cast<int8_t>(in.U8())));
            break;
        case 2:
            out = json::Value(int(static_cast<int16_t>(in.U16())));
            break;
        case 3:
            out = json::Value(int(static_cast<int32_t>(in.U32())));
            break;
        case 4:
            out = json::Value(double(static_cast<int64_t>(in.U64())));
            break;
        case 5: {
            auto v = in.F32();
            if (std::isfinite(v))
                out = json::Value(double(v));
            break;
        }
        case 6: {
            auto v = in.F64();
            if (std::isfinite(v))
                out = json::Value(v);
            break;
        }
        case 8:
            out = json::Value(NbtString(in));
            break;
        case 7:
        case 11:
        case 12: {
            const auto count = in.U32();
            const unsigned width = type == 7 ? 1 : type == 11 ? 4 : 8;
            if (!in.ok || count > budget || count > in.Remaining() / width)
                return false;
            out = json::Value::MakeArray();
            budget -= count;
            for (uint32_t i = 0; i < count; i++) {
                double v = type == 7    ? double(static_cast<int8_t>(in.U8()))
                           : type == 11 ? double(static_cast<int32_t>(in.U32()))
                                        : double(static_cast<int64_t>(in.U64()));
                out.Push(json::Value(v));
            }
            break;
        }
        case 9: {
            const auto element = in.U8();
            const auto count = in.U32();
            if (!in.ok || count > budget || element > 12 || (!element && count))
                return false;
            out = json::Value::MakeArray();
            for (uint32_t i = 0; i < count; i++) {
                json::Value v;
                if (!ReadNbtValue(in, element, v, depth + 1, budget))
                    return false;
                out.Push(std::move(v));
            }
            break;
        }
        case 10: {
            out = json::Value::MakeObject();
            for (unsigned fields = 0;; ++fields) {
                const auto t = in.U8();
                if (!in.ok)
                    return false;
                if (!t)
                    break;
                if (fields >= 2048)
                    return false;
                auto name = NbtString(in);
                json::Value v;
                if (!ReadNbtValue(in, t, v, depth + 1, budget))
                    return false;
                out.Set(name, std::move(v));
            }
            break;
        }
        default:
            return false;
        }
        return in.ok;
    }
    inline bool ReadJavaNbt(Reader& in, json::Value& out) {
        const auto type = in.U8();
        if (!type) {
            out = {};
            return in.ok;
        }
        if (type != 10)
            return false;
        NbtString(in);
        size_t budget = 16384;
        return ReadNbtValue(in, type, out, 0, budget);
    }
    struct MapIcon {
        uint8_t type = 0, rotation = 0;
        int8_t x = 0, z = 0;
    };
    struct MapPatch {
        int32_t id = 0;
        uint8_t scale = 0;
        std::vector<MapIcon> icons;
        uint8_t width = 0, height = 0, x = 0, y = 0;
        Bytes pixels;
    };
    inline bool ReadMapPatch(Reader& in, MapPatch& p, bool modern = false) {
        MapPatch next;
        next.id = static_cast<int32_t>(in.Var());
        next.scale = in.U8();
        if (modern && in.U8() > 1)
            return false; // tracking position
        const auto count = in.Var();
        if (!in.ok || count > in.Remaining() / 3)
            return false;
        for (uint32_t i = 0; i < count; i++) {
            const auto t = in.U8();
            const auto x = static_cast<int8_t>(in.U8());
            const auto z = static_cast<int8_t>(in.U8());
            next.icons.push_back({uint8_t(t >> 4), uint8_t(t & 15), x, z});
        }
        next.width = in.U8();
        if (next.width) {
            next.height = in.U8();
            next.x = in.U8();
            next.y = in.U8();
            auto b = in.Array(16384);
            if (!next.height || int(next.x) + next.width > 128 || int(next.y) + next.height > 128 ||
                b.size() != size_t(next.width) * next.height)
                return false;
            next.pixels.assign(b.begin(), b.end());
        }
        if (!in.ok || in.Remaining())
            return false;
        p = std::move(next);
        return true;
    }
    inline uint32_t MapArgb(uint8_t value, int x, int y) {
        static constexpr uint32_t colors[] = {
            0,        0x7fb238, 0xf7e9a3, 0xc7c7c7, 0xff0000, 0xa0a0ff, 0xa7a7a7, 0x007c00, 0xffffff,
            0xa4a8b8, 0x976d4d, 0x707070, 0x4040ff, 0x8f7748, 0xfffcf5, 0xd87f33, 0xb24cd8, 0x6699d8,
            0xe5e533, 0x7fcc19, 0xf27fa5, 0x4c4c4c, 0x999999, 0x4c7f99, 0x7f3fb2, 0x334cb2, 0x664c33,
            0x667f33, 0x993333, 0x191919, 0xfaee4d, 0x5cdbd5, 0x4a80ff, 0x00d93a, 0x815631, 0x700200};
        const unsigned base = value >> 2;
        if (!base)
            return ((x + y) & 1 ? 24u : 16u) << 24;
        if (base >= std::size(colors))
            return 0;
        const unsigned scale[] = {180, 220, 255, 135};
        const auto color = colors[base], s = scale[value & 3];
        return 0xff000000u | (((color >> 16) & 255) * s / 255 << 16) | (((color >> 8) & 255) * s / 255 << 8) |
               ((color & 255) * s / 255);
    }
    struct MapImage {
        std::vector<uint32_t> pixels;
        std::vector<MapIcon> icons;
        uint8_t scale = 0;
        uint64_t revision = 0;
        void Apply(const MapPatch& p) {
            scale = p.scale;
            icons = p.icons;
            if (p.width) {
                if (pixels.empty())
                    pixels.resize(16384);
                for (int y = 0; y < p.height; y++)
                    for (int x = 0; x < p.width; x++) {
                        int tx = p.x + x, ty = p.y + y;
                        pixels[ty * 128 + tx] = MapArgb(p.pixels[y * p.width + x], tx, ty);
                    }
            }
            ++revision;
        }
    };
    inline bool VarLong(Reader& in, uint64_t& value) {
        value = 0;
        for (unsigned i = 0; i < 10; i++) {
            auto b = in.U8();
            if (!in.ok || (i == 9 && (b & 0xfe)))
                return false;
            value |= uint64_t(b & 127) << (i * 7);
            if (!(b & 128))
                return true;
        }
        return false;
    }
    struct WorldBorder {
        using Clock = std::chrono::steady_clock;
        double x = 0, z = 0, from = 60000000, to = 60000000;
        uint64_t duration = 0;
        int32_t limit = 29999984, warningTime = 15, warningBlocks = 5;
        bool active = false;
        Clock::time_point start{};
        double Diameter(Clock::time_point now) const {
            if (!duration)
                return to;
            const auto elapsed = std::chrono::duration<double, std::milli>(now - start).count();
            return std::lerp(from, to, std::clamp(elapsed / double(duration), 0.0, 1.0));
        }
        BorderBounds Bounds(Clock::time_point now) const {
            const double r = Diameter(now) * .5;
            const double l = limit;
            return {std::max(-l, x - r), std::max(-l, z - r), std::min(l, x + r), std::min(l, z + r), active};
        }
        // S44 values are applied without validation; non-finite or out-of-range values are
        // clamped here so that collision code never sees them.
        bool Read(Reader& in, Clock::time_point now) {
            auto next = *this;
            const auto action = in.Var();
            auto sane = [](double v, double limit) {
                return std::isfinite(v) ? std::clamp(v, -limit, limit) : 0.0;
            };
            auto diameter = [&](double& v) {
                v = std::max(0.0, sane(in.F64(), 6.0E7));
                return true;
            };
            auto center = [&] {
                next.x = sane(in.F64(), 3.0E7);
                next.z = sane(in.F64(), 3.0E7);
                return true;
            };
            auto lerp = [&] {
                diameter(next.from);
                diameter(next.to);
                if (!VarLong(in, next.duration))
                    return false;
                if (int64_t(next.duration) < 0)
                    next.duration = 0;
                return true;
            };
            switch (action) {
            case 0:
                if (!diameter(next.to))
                    return false;
                next.from = next.to;
                next.duration = 0;
                break;
            case 1:
                if (!lerp())
                    return false;
                break;
            case 2:
                if (!center())
                    return false;
                break;
            case 3:
                if (!center() || !lerp())
                    return false;
                next.limit = static_cast<int32_t>(in.Var());
                next.warningTime = static_cast<int32_t>(in.Var());
                next.warningBlocks = static_cast<int32_t>(in.Var());
                break;
            case 4:
                next.warningTime = static_cast<int32_t>(in.Var());
                break;
            case 5:
                next.warningBlocks = static_cast<int32_t>(in.Var());
                break;
            default:
                return false;
            }
            if (!in.ok || in.Remaining())
                return false;
            next.limit = std::clamp(next.limit, 1, 30000000);
            if (action == 0 || action == 1 || action == 3)
                next.start = now;
            next.active = true;
            *this = next;
            return true;
        }
    };
    inline bool ReadStringList(Reader& in, std::vector<std::string>& out) {
        const auto count = in.Var();
        if (!in.ok || count > in.Remaining())
            return false;
        std::vector<std::string> next;
        next.reserve(count);
        for (uint32_t i = 0; i < count; i++)
            next.push_back(in.String());
        if (!in.ok || in.Remaining())
            return false;
        out = std::move(next);
        return true;
    }
    inline bool ReadStatistics(Reader& in, std::map<std::string, int32_t>& out) {
        const auto count = in.Var();
        if (!in.ok || count > 16384 || count > in.Remaining() / 2)
            return false;
        std::map<std::string, int32_t> next;
        for (uint32_t i = 0; i < count; i++) {
            auto name = in.String();
            auto value = static_cast<int32_t>(in.Var());
            if (!in.ok || name.empty())
                return false;
            next[std::move(name)] = value;
        }
        if (in.Remaining())
            return false;
        for (auto& [key, value] : next) {
            if (out.size() >= 16384 && !out.contains(key))
                continue;
            out[key] = value;
        }
        return true;
    }
    struct CombatEvent {
        uint32_t action = 0, duration = 0, player = 0;
        int32_t opponent = -1;
        std::string message;
        bool Read(Reader& in) {
            CombatEvent next;
            next.action = in.Var();
            if (next.action == 1) {
                next.duration = in.Var();
                next.opponent = static_cast<int32_t>(in.U32());
            } else if (next.action == 2) {
                next.player = in.Var();
                next.opponent = static_cast<int32_t>(in.U32());
                next.message = in.String();
            } else if (next.action != 0)
                return false;
            if (!in.ok || in.Remaining() || next.duration > INT32_MAX)
                return false;
            *this = std::move(next);
            return true;
        }
    };
    struct PluginState {
        std::string brand;
        std::set<std::string> channels;
        bool Read(std::string_view channel, Reader& in) {
            // The vanilla client stores the brand (readStringFromBuffer(32767)) and does not
            // interpret REGISTER/UNREGISTER. Malformed contents are kept as far as they parse.
            if (channel == "MC|Brand") {
                const auto at = in.at;
                auto v = in.String();
                if (!in.ok || in.Remaining()) {
                    in.ok = true;
                    in.at = at;
                    in.Raw(in.Remaining());
                    return in.ok;
                }
                brand = std::move(v);
                return true;
            }
            if (channel == "REGISTER" || channel == "UNREGISTER") {
                auto b = in.Raw(in.Remaining());
                std::string_view text(reinterpret_cast<const char*>(b.data()), b.size());
                while (!text.empty()) {
                    auto end = text.find('\0');
                    auto name = text.substr(0, end);
                    if (!name.empty() && name.size() <= 256) {
                        if (channel == "REGISTER") {
                            if (channels.size() < 1024)
                                channels.emplace(name);
                        } else
                            channels.erase(std::string(name));
                    }
                    if (end == std::string_view::npos)
                        break;
                    text.remove_prefix(end + 1);
                }
                return in.ok;
            }
            in.Raw(in.Remaining());
            return in.ok;
        }
    };
}
