#pragma once
#include "world/movement/java/1.8.9/Collision.hpp"

namespace perlin::physics::java1122 {
    inline bool NewOpaqueCube(int id) {
        return id == 201 || id == 202 || id == 204 || id == 210 || id == 211 || (id >= 213 && id <= 216) ||
               id == 218 || (id >= 235 && id <= 252) || id == 255;
    }
    // Post-1.8 collision differences. Unchanged blocks share the legacy shape
    // code; blocks with unported dynamic shapes still require their own rules.
    template <class Get> BlockShape Collision(uint16_t raw, int x, int y, int z, const Get& get) {
        const int id = java189::BlockId(raw), meta = java189::Meta(raw);
        const auto map = [](uint16_t state) -> uint16_t {
            const int i = java189::BlockId(state), m = java189::Meta(state);
            if (i == 203)
                return uint16_t((180 << 4) | m); // purpur stairs
            if (i == 205)
                return uint16_t((182 << 4) | m); // purpur slab
            if (i == 204)
                return uint16_t(181 << 4); // double slab
            return state;
        };
        auto s = java189::LegacyCollision(map(raw), x, y, z, [&](int bx, int by, int bz) {
            const auto neighbor = get(bx, by, bz);
            return NewOpaqueCube(java189::BlockId(neighbor)) ? uint16_t(1 << 4) : map(neighbor);
        });
        const auto adjacent = [&](int dx, int dy, int dz) {
            return java189::BlockId(get(x + dx, y + dy, z + dz));
        };
        if (NewOpaqueCube(id)) {
            s.javaMaterialSolid = true;
            s.javaNormalCube = id != 218; // Observer emits redstone power.
        }
        switch (id) {
        case 26: // Beds bounce living entities at 0.66 of the impact speed.
            s.javaBedBounce = true;
            break;
        case 111: // Lily pads are taller in 1.12 and ignored by boat ground friction.
            s.javaLilyPad = true;
            s.boxes = {{.0625, 0, .0625, .9375, .09375, .9375}};
            break;
        case 65: // 1.12 ladders are three sixteenths thick.
            s.boxes.clear();
            switch (meta) {
            case 2:
                s.boxes = {{0, 0, .8125, 1, 1, 1}};
                break;
            case 3:
                s.boxes = {{0, 0, 0, 1, 1, .1875}};
                break;
            case 4:
                s.boxes = {{.8125, 0, 0, 1, 1, 1}};
                break;
            case 5:
                s.boxes = {{0, 0, 0, .1875, 1, 1}};
                break;
            default:
                break;
            }
            break;
        case 96:
        case 167: { // Open trapdoors above a matching ladder are climbable.
            constexpr int facing[] = {2, 3, 4, 5};
            const auto below = get(x, y - 1, z);
            s.climbable =
                (meta & 4) && java189::BlockId(below) == 65 && java189::Meta(below) == facing[meta & 3];
            break;
        }
        case 101:
        case 102:
        case 160: {
            // In 1.12 an isolated pane is a central post, not a full cross.
            const auto connects = [&](int dx, int dz) {
                const int other = adjacent(dx, 0, dz);
                return java189::Connects(id, other) || NewOpaqueCube(other);
            };
            constexpr double lo = .4375, hi = .5625;
            s.boxes = {{lo, 0, lo, hi, 1, hi}};
            if (connects(-1, 0))
                s.boxes.push_back({0, 0, lo, lo, 1, hi});
            if (connects(1, 0))
                s.boxes.push_back({hi, 0, lo, 1, 1, hi});
            if (connects(0, -1))
                s.boxes.push_back({lo, 0, 0, hi, 1, lo});
            if (connects(0, 1))
                s.boxes.push_back({lo, 0, hi, hi, 1, 1});
            break;
        }
        case 199: { // Chorus plant: center plus six independently connected arms.
            constexpr double lo = .1875, hi = .8125;
            const auto connects = [&](int dx, int dy, int dz) {
                const int other = adjacent(dx, dy, dz);
                return other == 199 || other == 200 || (dy == -1 && other == 121);
            };
            s.javaNormalCube = false;
            s.javaMaterialSolid = false;
            s.boxes = {{lo, lo, lo, hi, hi, hi}};
            if (connects(-1, 0, 0))
                s.boxes.push_back({0, lo, lo, lo, hi, hi});
            if (connects(1, 0, 0))
                s.boxes.push_back({hi, lo, lo, 1, hi, hi});
            if (connects(0, -1, 0))
                s.boxes.push_back({lo, 0, lo, hi, lo, hi});
            if (connects(0, 1, 0))
                s.boxes.push_back({lo, hi, lo, hi, 1, hi});
            if (connects(0, 0, -1))
                s.boxes.push_back({lo, lo, 0, hi, hi, lo});
            if (connects(0, 0, 1))
                s.boxes.push_back({lo, lo, hi, hi, hi, 1});
            break;
        }

        case 60:
        case 208: // Farmland and grass path.
            s.boxes = {{0, 0, 0, 1, .9375, 1}};
            s.javaNormalCube = false;
            s.javaMaterialSolid = true;
            break;
        case 198: // End rod: facing axis, sixteenth-based dimensions.
            s.javaNormalCube = s.javaMaterialSolid = false;
            if (meta == 2 || meta == 3)
                s.boxes = {{.375, .375, 0, .625, .625, 1}};
            else if (meta == 4 || meta == 5)
                s.boxes = {{0, .375, .375, 1, .625, .625}};
            else
                s.boxes = {{.375, 0, .375, .625, 1, .625}};
            break;
        case 207:
        case 209:
        case 217: // Crops, end gateway, structure void.
            s.boxes.clear();
            s.javaNormalCube = s.javaMaterialSolid = false;
            break;
        case 212: // Frosted ice.
            s.friction = .98f;
            s.javaIceMaterial = true;
            s.boxes = {{0, 0, 0, 1, 1, 1}};
            break;
        default:
            break;
        }
        return s;
    }
}
