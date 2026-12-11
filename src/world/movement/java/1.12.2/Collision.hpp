#pragma once
#include "world/movement/Java189Collision.hpp"

namespace perlin::physics::java1122 {
    // Post-1.8 collision differences. Unchanged blocks share the legacy shape
    // code; blocks with unported dynamic shapes still require their own rules.
    template<class Get> BlockShape Collision(uint16_t raw, int x, int y, int z, const Get& get) {
        const int id = java189::BlockId(raw), meta = java189::Meta(raw);
        const auto map = [](uint16_t state) -> uint16_t {
            const int i = java189::BlockId(state), m = java189::Meta(state);
            if (i == 203) return uint16_t((180 << 4) | m); // purpur stairs
            if (i == 205) return uint16_t((182 << 4) | m); // purpur slab
            if (i == 204) return uint16_t(181 << 4); // double slab
            return state;
        };
        auto s = java189::LegacyCollision(map(raw), x, y, z,
            [&](int bx, int by, int bz) { return map(get(bx, by, bz)); });
        switch (id) {
        case 60: case 208: // Farmland and grass path.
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
        case 207: case 209: case 217: // Crops, end gateway, structure void.
            s.boxes.clear();
            s.javaNormalCube = s.javaMaterialSolid = false;
            break;
        case 212: // Frosted ice.
            s.friction = .98f;
            s.javaIceMaterial = true;
            s.boxes = {{0, 0, 0, 1, 1, 1}};
            break;
        default: break;
        }
        return s;
    }
}
