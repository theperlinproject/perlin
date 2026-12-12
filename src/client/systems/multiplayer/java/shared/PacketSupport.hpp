#pragma once
#include "network/java/JavaChat.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include "network/java/JavaMovement.hpp"
#include <glm/vec3.hpp>
#include <atomic>
#include <cstdint>
#include <array>
#include <string>
#include <string_view>

namespace perlin::java_session_detail {
    inline std::string Chat(std::string_view raw) {
        return java::ChatText(raw);
    }
    inline float Angle(uint8_t b) {
        return float(b) * 360.0f / 256.0f;
    }
    inline uint64_t NextJavaWorld() {
        static std::atomic<uint64_t> serial{1ull << 62};
        return ++serial;
    }
    inline int Dimension(int d) {
        return d == -1 ? 1 : d == 1 ? 2 : 0;
    }
    inline std::string MobType(int id, bool modern = false) {
        if (modern) {
            switch (id) {
            case 4:
                return "minecraft:elder_guardian";
            case 5:
                return "minecraft:wither_skeleton";
            case 6:
                return "minecraft:stray";
            case 23:
                return "minecraft:husk";
            case 27:
                return "minecraft:zombie_villager";
            case 28:
                return "minecraft:skeleton_horse";
            case 29:
                return "minecraft:zombie_horse";
            case 31:
                return "minecraft:donkey";
            case 32:
                return "minecraft:mule";
            case 34:
                return "minecraft:evocation_illager";
            case 35:
                return "minecraft:vex";
            case 36:
                return "minecraft:vindicator";
            case 69:
                return "minecraft:shulker";
            case 102:
                return "minecraft:polar_bear";
            case 103:
                return "minecraft:llama";
            case 105:
                return "minecraft:parrot";
            default:
                break;
            }
        }
        switch (id) {
        case 30:
            return "minecraft:armor_stand";
        case 53:
            return "minecraft:giant";
        case 63:
            return "minecraft:ender_dragon";
        case 64:
            return "minecraft:wither";
        case 50:
            return "minecraft:creeper";
        case 51:
            return "minecraft:skeleton";
        case 52:
            return "minecraft:spider";
        case 54:
            return "minecraft:zombie";
        case 55:
            return "minecraft:slime";
        case 56:
            return "minecraft:ghast";
        case 57:
            return "minecraft:zombie_pigman";
        case 58:
            return "minecraft:enderman";
        case 59:
            return "minecraft:cave_spider";
        case 60:
            return "minecraft:silverfish";
        case 61:
            return "minecraft:blaze";
        case 62:
            return "minecraft:magma_cube";
        case 65:
            return "minecraft:bat";
        case 66:
            return "minecraft:witch";
        case 67:
            return "minecraft:endermite";
        case 68:
            return "minecraft:guardian";
        case 90:
            return "minecraft:pig";
        case 91:
            return "minecraft:sheep";
        case 92:
            return "minecraft:cow";
        case 93:
            return "minecraft:chicken";
        case 94:
            return "minecraft:squid";
        case 95:
            return "minecraft:wolf";
        case 96:
            return "minecraft:mooshroom";
        case 97:
            return "minecraft:snow_golem";
        case 98:
            return "minecraft:ocelot";
        case 99:
            return "minecraft:iron_golem";
        case 100:
            return "minecraft:horse";
        case 101:
            return "minecraft:rabbit";
        case 120:
            return "minecraft:villager";
        default:
            return {};
        }
    }
    inline std::string ObjectType(int id, bool modern = false) {
        if (modern) {
            switch (id) {
            case 67:
                return "minecraft:shulker_bullet";
            case 68:
                return "minecraft:llama_spit";
            case 79:
                return "minecraft:evocation_fang";
            case 91:
                return "minecraft:arrow";
            case 93:
                return "minecraft:dragon_fireball";
            default:
                break;
            }
        }
        switch (id) {
        case 1:
            return "minecraft:boat";
        case 2:
            return "minecraft:item";
        case 10:
            return "minecraft:minecart";
        case 50:
            return "minecraft:tnt";
        case 51:
            return "minecraft:ender_crystal";
        case 60:
            return "minecraft:arrow";
        case 61:
            return "minecraft:snowball";
        case 62:
            return "minecraft:egg";
        case 63:
            return "minecraft:fireball";
        case 64:
            return "minecraft:small_fireball";
        case 65:
            return "minecraft:ender_pearl";
        case 66:
            return "minecraft:wither_skull";
        case 70:
            return "minecraft:falling_block";
        case 71:
            return "minecraft:item_frame";
        case 72:
            return "minecraft:eye_of_ender_signal";
        case 73:
            return "minecraft:splash_potion";
        case 75:
            return "minecraft:xp_bottle";
        case 76:
            return "minecraft:fireworks_rocket";
        case 77:
            return "minecraft:leash_knot";
        case 78:
            return "minecraft:armor_stand";
        case 90:
            return "minecraft:fishing_hook";
        default:
            return {};
        }
    }
    inline glm::dvec3 EntityPosition(java::Reader& in, bool modern) {
        if (modern) {
            std::array<double, 3> pos{};
            if (!java::v1122::ReadEntityPosition(in, pos))
                in.ok = false;
            return {pos[0], pos[1], pos[2]};
        }
        double x = static_cast<int32_t>(in.U32()) / 32.0, y = static_cast<int32_t>(in.U32()) / 32.0,
               z = static_cast<int32_t>(in.U32()) / 32.0;
        return {x, y, z};
    }
    inline glm::dvec3 EntityVelocity(java::Reader& in) {
        double x = java::WireVelocity(in.U16()), y = java::WireVelocity(in.U16()),
               z = java::WireVelocity(in.U16());
        return {x, y, z};
    }
}
