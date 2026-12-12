#pragma once
#include "network/java/JavaProtocol.hpp"
#include <array>
#include <cmath>
#include <optional>
#include "util/JsonValue.hpp"
#include <string>

namespace perlin::java {
    struct BlockBreakAnimation {
        uint32_t entity;
        int x = 0, y = 0, z = 0;
        uint8_t stage = 255;
        bool Clear() const {
            return stage > 9;
        }
    };
    inline bool ReadBreakAnimation(Reader& in, BlockBreakAnimation& out) {
        out.entity = in.Var();
        in.Position(out.x, out.y, out.z);
        out.stage = in.U8();
        return in.ok && in.Remaining() == 0;
    }
    struct EntityStatus {
        uint32_t entity = 0;
        uint8_t status = 0;
    };
    inline bool ReadEntityStatus(Reader& in, EntityStatus& out) {
        EntityStatus status{in.U32(), in.U8()};
        if (!in.ok || in.Remaining())
            return false;
        out = status;
        return true;
    }
    inline constexpr std::string_view PlayerStatusSound(uint8_t status) {
        return status == 2 ? "game.player.hurt" : status == 3 ? "game.player.die" : "";
    }
    inline constexpr float LivingDamagePitch(float a, float b) {
        return (a - b) * .2f + 1.f;
    }
    struct NamedSound {
        std::string name;
        double x = 0, y = 0, z = 0;
        float volume = 1, pitch = 1;
    };
    inline bool ReadNamedSound(Reader& in, NamedSound& out, bool modern = false) {
        out.name = in.String(1024);
        if (modern)
            in.Var(); // sound category
        out.x = static_cast<int32_t>(in.U32()) / 8.0;
        out.y = static_cast<int32_t>(in.U32()) / 8.0;
        out.z = static_cast<int32_t>(in.U32()) / 8.0;
        out.volume = in.F32();
        out.pitch = modern ? in.F32() : in.U8() / 63.0f;
        // S29 accepts any float volume; the sound system clamps what it plays.
        return in.ok && in.Remaining() == 0;
    }
    struct BlockAction {
        int x = 0, y = 0, z = 0;
        uint8_t action = 0, value = 0;
        uint32_t block = 0;
        bool ChestLid() const {
            return action == 1 && (block == 54 || block == 130 || block == 146);
        }
    };
    inline bool ReadBlockAction(Reader& in, BlockAction& out) {
        in.Position(out.x, out.y, out.z);
        out.action = in.U8();
        out.value = in.U8();
        out.block = in.Var() & 4095; // Block.getBlockById(id & 4095)
        return in.ok && in.Remaining() == 0;
    }
    struct WorldEffect {
        uint32_t id = 0;
        int x = 0, y = 0, z = 0;
        uint32_t data = 0;
        bool global = false;
        uint16_t BreakState() const {
            return static_cast<uint16_t>(((data & 0xfff) << 4) | ((data >> 12) & 15));
        }
    };
    inline bool ReadWorldEffect(Reader& in, WorldEffect& out) {
        out.id = in.U32();
        in.Position(out.x, out.y, out.z);
        out.data = in.U32();
        out.global = in.U8() != 0;
        return in.ok && in.Remaining() == 0;
    }

    struct VibrationTarget {
        std::array<double, 3> position{};
        std::optional<uint32_t> entity;
        float offset = 0;
        int ticks = 0;
    };

    enum class ParticleSprite : uint8_t {
        Default,
        SculkCharge,
        SculkPop,
        SculkSoul,
        Shriek,
        SonicBoom,
        Sweep,
        Vibration,
    };

    struct ParticleBurst {
        uint32_t id = 0;
        bool longDistance = false;
        std::array<float, 3> position{}, offset{};
        float speed = 0;
        uint32_t count = 0;
        std::array<uint32_t, 2> extra{};
        std::optional<std::array<float, 3>> tint;
        std::optional<std::array<float, 3>> endTint;
        std::optional<VibrationTarget> vibration;
        ParticleSprite sprite = ParticleSprite::Default;
        float roll = 0;
        int delay = 0;
        float scale = 1;
        size_t ExtraCount() const {
            return id == 36 ? 2 : (id == 37 || id == 38 || id == 46 ? 1 : 0);
        }
        uint16_t BlockState() const {
            return static_cast<uint16_t>(((extra[0] & 0xfff) << 4) | ((extra[0] >> 12) & 15));
        }
        bool IsBlock() const {
            return id == 37 || id == 38 || id == 46;
        }
        // S2A reads a signed int: zero spawns one particle, a negative count spawns none.
        uint32_t SpawnCount() const {
            const auto n = static_cast<int32_t>(count);
            return n == 0 ? 1u : n < 0 ? 0u : std::min(static_cast<uint32_t>(n), 1024u);
        }
        bool Finite() const {
            if (!std::isfinite(speed))
                return false;
            for (auto x : position)
                if (!std::isfinite(x) || std::abs(x) > 33554432)
                    return false;
            for (auto x : offset)
                if (!std::isfinite(x))
                    return false;
            return true;
        }
    };
    inline bool ReadParticleBurst(Reader& in, ParticleBurst& out, bool modern = false) {
        ParticleBurst p;
        p.id = in.U32();
        p.longDistance = in.U8() != 0;
        // EnumParticleTypes.getParticleFromId: an unknown id becomes BARRIER (35), which has no arguments.
        if (p.id > (modern ? 48u : 41u))
            p.id = 35;
        for (auto& x : p.position)
            x = in.F32();
        for (auto& x : p.offset)
            x = in.F32();
        p.speed = in.F32();
        p.count = in.U32();
        for (size_t i = 0; i < p.ExtraCount(); ++i)
            p.extra[i] = in.Var();
        if (!in.ok || in.Remaining())
            return false;
        out = p;
        return true;
    }
    struct SignUpdate {
        int x = 0, y = 0, z = 0;
        std::array<std::string, 4> lines;
    };
    inline bool ReadSignUpdate(Reader& in, SignUpdate& out) {
        SignUpdate s;
        in.Position(s.x, s.y, s.z);
        for (auto& line : s.lines)
            line = in.String();
        if (!in.ok || in.Remaining())
            return false;
        out = std::move(s);
        return true;
    }
    // GuiEditSign.onGuiClosed serializes each line with IChatComponent.Serializer. A plain
    // ChatComponentText with no style or siblings becomes a JSON string primitive.
    inline std::string JsonStringLiteral(std::string_view text) {
        std::string out = "\"";
        for (unsigned char c : text) {
            switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '<':
                out += "\\u003c";
                break;
            case '>':
                out += "\\u003e";
                break;
            case '&':
                out += "\\u0026";
                break;
            case '=':
                out += "\\u003d";
                break;
            case '\'':
                out += "\\u0027";
                break;
            default:
                if (c < 0x20) {
                    static constexpr char hex[] = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 15];
                } else
                    out += static_cast<char>(c);
            }
        }
        out += '"';
        return out;
    }
    inline std::optional<Writer> SignEditPacket(int x, int y, int z, std::string_view text,
                                                bool modern = false) {
        if (y < 0 || y >= 256 || x < -33554432 || x >= 33554432 || z < -33554432 || z >= 33554432)
            return std::nullopt;
        Writer p;
        p.Position(x, y, z);
        for (int i = 0; i < 4; ++i) {
            auto end = text.find('\n');
            auto line = text.substr(0, end);
            std::string filtered;
            filtered.reserve(line.size());
            // GuiEditSign only accepts ChatAllowedCharacters (no section sign, control or DEL).
            for (size_t k = 0; k < line.size(); ++k) {
                const unsigned char c = line[k];
                if (c < 0x20 || c == 0x7f)
                    continue;
                if (c == 0xc2 && k + 1 < line.size() && static_cast<unsigned char>(line[k + 1]) == 0xa7) {
                    ++k;
                    continue;
                }
                filtered.push_back(static_cast<char>(c));
            }
            auto encoded = modern ? std::move(filtered) : JsonStringLiteral(filtered);
            if (Utf16Length(encoded) > 384)
                return std::nullopt;
            p.String(encoded);
            text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        }
        return p;
    }
}
