#pragma once
#include "world/movement/java/1.8.9/Mining.hpp"

namespace perlin::physics::java1122 {
    // Hardness values of the post-1.8 blocks from the 1.12.2 block registry.
    // The material/tool rules are independent of the modern renderer's aliases.
    inline java189::MiningBlock MiningProfile(uint16_t raw, java189::MiningBlock fallback) {
        using T = java189::MiningTool;
        const int id = raw >> 4;
        if (id >= 219 && id <= 234)
            return {2, T::Pickaxe, 1};
        if (id >= 235 && id <= 250)
            return {1.4f, T::Pickaxe, 1};
        switch (id) {
        case 198:
        case 207:
        case 217:
            return {0, T::None, 0};
        case 199:
        case 200:
            return {.4f, T::None, 0};
        case 201:
        case 202:
        case 203:
            return {1.5f, T::Pickaxe, 1};
        case 204:
        case 205:
        case 215:
        case 216:
            return {2, T::Pickaxe, 1};
        case 206:
            return {.8f, T::Pickaxe, 1};
        case 208:
            return {.65f, T::Shovel, 0};
        case 209:
        case 210:
        case 211:
        case 255:
            return {-1, T::None, 0};
        case 212:
        case 213:
            return {.5f, T::Pickaxe, id == 213 ? 1 : 0};
        case 214:
            return {1, T::None, 0};
        case 218:
            return {3, T::Pickaxe, 1};
        case 251:
            return {1.8f, T::Pickaxe, 1};
        case 252:
            return {.5f, T::Shovel, 0};
        default:
            return java189::MiningProfile(raw, fallback);
        }
    }
}
