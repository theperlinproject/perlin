#pragma once
#include "world/movement/PlayerPhysics.hpp"
#include "util/Java189BlockRules.hpp"
#include <array>
#include <algorithm>
#include <cstdint>

namespace perlin::physics::java189 {
    template <class Get> BlockShape LegacyCollision(uint16_t state, int x, int y, int z, const Get& get) {
        BlockShape s;
        const int id = BlockId(state), m = Meta(state);
        s.isAir = id == 0;
        s.javaNormalCube = NormalCube(id);
        s.javaMaterialSolid = SolidMaterial(id);
        s.javaIceMaterial = id == 79;
        s.javaFenceSupport = Fence(id) || Gate(id) || id == 139;
        const auto add = [&](double x0, double y0, double z0, double x1, double y1, double z1) {
            s.boxes.push_back({x0, y0, z0, x1, y1, z1});
        };
        const auto full = [&] {
            add(0, 0, 0, 1, 1, 1);
        };
        const auto at = [&](int dx, int dy, int dz) {
            return get(x + dx, y + dy, z + dz);
        };
        const auto adjacent = [&](int dx, int dz) {
            return BlockId(at(dx, 0, dz));
        };
        if (id == 79 || id == 174)
            s.friction = 0.98f;
        if (id == 165) {
            s.friction = 0.8f;
            s.surface = 1;
        }
        if (id >= 8 && id <= 11) {
            s.fluid = id <= 9 ? 1 : 2;
            s.fluidDepth = static_cast<uint8_t>(m);
            s.fluidLevel = 1.f - (m >= 8 ? 1.f : m + 1.f) / 9.f;
            return s;
        }
        if (id == 30)
            s.web = true;
        if (id == 65 || id == 106)
            s.climbable = true;
        if (id == 90 || id == 119)
            s.portal = true;
        if (id == 65) { // ladder faces are opposite the block to which it is attached
            constexpr double t = 0.125;
            switch (m) {
            case 2:
                add(0, 0, 1 - t, 1, 1, 1);
                break;
            case 3:
                add(0, 0, 0, 1, 1, t);
                break;
            case 4:
                add(1 - t, 0, 0, 1, 1, 1);
                break;
            case 5:
                add(0, 0, 0, t, 1, 1);
                break;
            default:
                break;
            }
            return s;
        }
        if (NonSolid(id))
            return s;
        if (Stair(id)) {
            const bool top = (m & 4) != 0;
            const double lo = top ? 0 : 0.5, hi = top ? 0.5 : 1;
            add(0, top ? 0.5 : 0, 0, 1, top ? 1 : 0.5, 1);
            const auto facing = stairDir[m & 3];
            auto compatible = [&](uint16_t n) {
                return Stair(BlockId(n)) && ((Meta(n) ^ m) & 4) == 0;
            };
            auto sameStair = [&](Horizontal d) {
                const auto n = at(d.x, 0, d.z);
                return compatible(n) && ((Meta(n) ^ m) & 3) == 0;
            };
            auto front = at(facing.x, 0, facing.z), back = at(-facing.x, 0, -facing.z);
            const auto f = stairDir[Meta(front) & 3], b = stairDir[Meta(back) & 3];
            const bool outer = compatible(front) && Perpendicular(facing, f) && !sameStair(Neg(f));
            const bool inner = !outer && compatible(back) && Perpendicular(facing, b) && !sameStair(b);
            for (int qx = 0; qx < 2; qx++)
                for (int qz = 0; qz < 2; qz++) {
                    bool filled = InHalf(qx, qz, facing);
                    if (outer)
                        filled = filled && InHalf(qx, qz, f);
                    if (inner)
                        filled = filled || InHalf(qx, qz, b);
                    if (filled)
                        add(qx * .5, lo, qz * .5, (qx + 1) * .5, hi, (qz + 1) * .5);
                }
            return s;
        }
        if (Door(id)) {
            const auto lower = (m & 8) ? at(0, -1, 0) : state, upper = (m & 8) ? state : at(0, 1, 0);
            const int l = BlockId(lower) == id ? Meta(lower) : 0, u = BlockId(upper) == id ? Meta(upper) : 8;
            // Metadata directions: east, south, west, north. Closed panels occupy the opposite edge.
            int side = l & 3;
            if (l & 4)
                side = (side + ((u & 1) ? 3 : 1)) & 3;
            constexpr double t = 3.0 / 16;
            switch (side) {
            case 0:
                add(0, 0, 0, t, 1, 1);
                break;
            case 1:
                add(0, 0, 0, 1, 1, t);
                break;
            case 2:
                add(1 - t, 0, 0, 1, 1, 1);
                break;
            case 3:
                add(0, 0, 1 - t, 1, 1, 1);
                break;
            }
            return s;
        }
        if (Gate(id)) {
            if (!(m & 4)) {
                if ((m & 1) == 0)
                    add(0, 0, 0.375, 1, 1.5, 0.625);
                else
                    add(0.375, 0, 0, 0.625, 1.5, 1);
            }
            return s;
        }
        if (Fence(id) || id == 139 || Pane(id)) {
            const auto connects = [&](int other) {
                return Connects(id, other);
            };
            bool west = connects(adjacent(-1, 0)), east = connects(adjacent(1, 0)),
                 north = connects(adjacent(0, -1)), south = connects(adjacent(0, 1));
            if (Pane(id)) {
                if (!west && !east && !north && !south)
                    west = east = north = south = true;
                if (west || east)
                    add(west ? 0 : 0.5, 0, 0.4375, east ? 1 : 0.5, 1, 0.5625);
                if (north || south)
                    add(0.4375, 0, north ? 0 : 0.5, 0.5625, 1, south ? 1 : 0.5);
            } else if (id == 139) {
                // Legacy walls use one bounding box, not the two thin fence arms.
                const bool ns = north && south && !west && !east, ew = west && east && !north && !south;
                const double xlo = ns ? .3125 : .25, zlo = ew ? .3125 : .25;
                add(west ? 0 : xlo, 0, north ? 0 : zlo, east ? 1 : 1 - xlo, 1.5, south ? 1 : 1 - zlo);
            } else {
                constexpr double lo = .375, hi = .625;
                if (west || east)
                    add(west ? 0 : lo, 0, lo, east ? 1 : hi, 1.5, hi);
                if (north || south)
                    add(lo, 0, north ? 0 : lo, hi, 1.5, south ? 1 : hi);
                if (!west && !east && !north && !south)
                    add(lo, 0, lo, hi, 1.5, hi);
            }
            return s;
        }
        switch (id) {
        case 26:
            add(0, 0, 0, 1, 0.5625, 1);
            break;
        case 29:
        case 33:
            if (!(m & 8)) {
                full();
                break;
            }
            switch (m & 7) {
            case 0:
                add(0, 0.25, 0, 1, 1, 1);
                break;
            case 1:
                add(0, 0, 0, 1, 0.75, 1);
                break;
            case 2:
                add(0, 0, 0.25, 1, 1, 1);
                break;
            case 3:
                add(0, 0, 0, 1, 1, 0.75);
                break;
            case 4:
                add(0.25, 0, 0, 1, 1, 1);
                break;
            case 5:
                add(0, 0, 0, 0.75, 1, 1);
                break;
            default:
                full();
                break;
            }
            break;
        case 34: { // Piston head plate and its central shaft.
            switch (m & 7) {
            case 0:
                add(0, 0, 0, 1, .25, 1);
                add(.375, .25, .375, .625, 1, .625);
                break;
            case 1:
                add(0, .75, 0, 1, 1, 1);
                add(.375, 0, .375, .625, .75, .625);
                break;
            case 2:
                add(0, 0, 0, 1, 1, .25);
                add(.375, .375, .25, .625, .625, 1);
                break;
            case 3:
                add(0, 0, .75, 1, 1, 1);
                add(.375, .375, 0, .625, .625, .75);
                break;
            case 4:
                add(0, 0, 0, .25, 1, 1);
                add(.25, .375, .375, 1, .625, .625);
                break;
            case 5:
                add(.75, 0, 0, 1, 1, 1);
                add(0, .375, .375, .75, .625, .625);
                break;
            default:
                break;
            }
            break;
        }
        case 36:
            break; // animated moving piston needs its block entity
        case 44:
        case 126:
        case 182:
            add(0, (m & 8) ? 0.5 : 0, 0, 1, (m & 8) ? 1 : 0.5, 1);
            break;
        case 54:
        case 146:
        case 130: {
            const bool paired = id != 130;
            add(paired && adjacent(-1, 0) == id ? 0 : 0.0625, 0, paired && adjacent(0, -1) == id ? 0 : 0.0625,
                paired && adjacent(1, 0) == id ? 1 : 0.9375, 0.875,
                paired && adjacent(0, 1) == id ? 1 : 0.9375);
            break;
        }
        case 60:
            full();
            break; // 1.8 farmland collision is a full cube despite the lowered visual surface
        case 78:
            if (m & 7)
                add(0, 0, 0, 1, (m & 7) / 8.0, 1);
            break;
        case 81:
            add(0.0625, 0, 0.0625, 0.9375, 0.9375, 0.9375);
            break;
        case 88:
            add(0, 0, 0, 1, 0.875, 1);
            s.speedFactor = 0.4f;
            break;
        case 92:
            add((1 + 2 * std::min(m, 6)) / 16.0, 0, 0.0625, 0.9375, 0.5, 0.9375);
            break;
        case 96:
        case 167: {
            constexpr double t = 3.0 / 16;
            if (m & 4) {
                switch (m & 3) {
                case 0:
                    add(0, 0, 1 - t, 1, 1, 1);
                    break;
                case 1:
                    add(0, 0, 0, 1, 1, t);
                    break;
                case 2:
                    add(1 - t, 0, 0, 1, 1, 1);
                    break;
                case 3:
                    add(0, 0, 0, t, 1, 1);
                    break;
                }
            } else
                add(0, (m & 8) ? 1 - t : 0, 0, 1, (m & 8) ? 1 : t, 1);
            break;
        }
        case 93:
        case 94:
        case 149:
        case 150:
            add(0, 0, 0, 1, .125, 1);
            break;
        case 111:
            add(0, 0, 0, 1, 0.015625, 1);
            break;
        case 116:
            add(0, 0, 0, 1, 0.75, 1);
            break;
        case 117:
            add(0, 0, 0, 1, 0.125, 1);
            add(.4375, 0, .4375, .5625, .875, .5625);
            break;
        case 118:
            add(0, 0, 0, 1, .3125, 1);
            add(0, 0, 0, .125, 1, 1);
            add(.875, 0, 0, 1, 1, 1);
            add(0, 0, 0, 1, 1, .125);
            add(0, 0, .875, 1, 1, 1);
            break;
        case 120:
            add(0, 0, 0, 1, .8125, 1);
            if (m & 4)
                add(.3125, .8125, .3125, .6875, 1, .6875);
            break;
        case 122:
            add(.0625, 0, .0625, .9375, 1, .9375);
            break;
        case 127: {
            const int age = std::min(2, m >> 2);
            const double width = 4 + 2 * age, half = width / 2;
            const double lo = (8 - half) / 16, hi = (8 + half) / 16, y0 = (7 - 2 * age) / 16.0;
            const double nearEdge = 1.0 / 16, farEdge = (1 + width) / 16;
            switch (m & 3) {
            case 0:
                add(lo, y0, 1 - farEdge, hi, .75, 1 - nearEdge);
                break;
            case 1:
                add(nearEdge, y0, lo, farEdge, .75, hi);
                break;
            case 2:
                add(lo, y0, nearEdge, hi, .75, farEdge);
                break;
            case 3:
                add(1 - farEdge, y0, lo, 1 - nearEdge, .75, hi);
                break;
            }
            break;
        }
        case 140:
            add(.3125, 0, .3125, .6875, .375, .6875);
            break;
        case 144:
            switch (m & 7) {
            case 2:
                add(.25, .25, .5, .75, .75, 1);
                break;
            case 3:
                add(.25, .25, 0, .75, .75, .5);
                break;
            case 4:
                add(.5, .25, .25, 1, .75, .75);
                break;
            case 5:
                add(0, .25, .25, .5, .75, .75);
                break;
            default:
                add(.25, 0, .25, .75, .5, .75);
                break;
            }
            break;
        case 145:
            if (m & 1)
                add(0, 0, .125, 1, 1, .875);
            else
                add(.125, 0, 0, .875, 1, 1);
            break;
        case 151:
        case 178:
            add(0, 0, 0, 1, .375, 1);
            break;
        case 154:
            add(0, 0, 0, 1, .625, 1);
            add(0, .625, 0, .125, 1, 1);
            add(.875, .625, 0, 1, 1, 1);
            add(.125, .625, 0, .875, 1, .125);
            add(.125, .625, .875, .875, 1, 1);
            break;
        case 171:
            add(0, 0, 0, 1, .0625, 1);
            break;
        default:
            full();
            break;
        }
        return s;
    }
}
