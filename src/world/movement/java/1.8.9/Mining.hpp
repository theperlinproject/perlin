#pragma once
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace perlin::physics::java189 {
    enum class MiningTool : uint8_t { None, Pickaxe, Axe, Shovel, Shears, Sword };
    struct MiningBlock {
        float hardness;
        MiningTool tool;
        int harvestLevel; // 0 = hand harvestable, 1 = wood/gold, 2 = stone, 3 = iron, 4 = diamond
    };
    // Numeric legacy states are kept independently of modern renderer aliases. Unknown
    // blocks use the caller's shared data as a provisional fallback, not a guessed ID.
    inline MiningBlock MiningProfile(uint16_t raw, MiningBlock fallback) {
        using T = MiningTool;
        const int id = raw >> 4;
        switch (id) {
        case 0:
        case 7:
        case 8:
        case 9:
        case 10:
        case 11:
        case 90:
        case 119:
        case 120:
        case 137:
        case 166:
            return {-1, T::None, 0};
        case 1:
            return {1.5f, T::Pickaxe, 1};
        case 2:
        case 110:
            return {.6f, T::Shovel, 0};
        case 3:
        case 60:
            return {.5f, T::Shovel, 0};
        case 4:
        case 48:
        case 67:
            return {2, T::Pickaxe, 1};
        case 5:
        case 17:
        case 53:
        case 125:
        case 126:
        case 134:
        case 135:
        case 136:
        case 162:
        case 163:
        case 164:
            return {2, T::Axe, 0};
        case 6:
        case 31:
        case 32:
        case 37:
        case 38:
        case 39:
        case 40:
        case 50:
        case 51:
        case 55:
        case 59:
        case 75:
        case 76:
        case 83:
        case 104:
        case 105:
        case 111:
        case 115:
        case 127:
        case 131:
        case 132:
        case 141:
        case 142:
        case 175:
            return {0, T::None, 0};
        case 12:
            return {.5f, T::Shovel, 0};
        case 13:
            return {.6f, T::Shovel, 0};
        case 14:
        case 56:
        case 73:
        case 74:
        case 129:
            return {3, T::Pickaxe, 3};
        case 15:
        case 21:
            return {3, T::Pickaxe, 2};
        case 16:
        case 153:
            return {3, T::Pickaxe, 1};
        case 18:
        case 161:
            return {.2f, T::Shears, 0};
        case 19:
            return {.6f, T::None, 0};
        case 20:
        case 95:
        case 102:
        case 160:
            return {.3f, T::None, 0};
        case 22:
            return {3, T::Pickaxe, 2};
        case 23:
        case 61:
        case 62:
        case 158:
            return {3.5f, T::Pickaxe, 1};
        case 24:
        case 128:
        case 179:
        case 180:
            return {.8f, T::Pickaxe, 1};
        case 25:
        case 84:
            return {.8f, T::Axe, 0};
        case 47:
            return {1.5f, T::Axe, 0};
        case 26:
            return {.2f, T::None, 0};
        case 27:
        case 28:
        case 66:
        case 157:
            return {.7f, T::Pickaxe, 0};
        case 29:
        case 33:
        case 34:
            return {.5f, T::Pickaxe, 0};
        case 30:
            return {4, T::Sword, 0};
        case 35:
            return {.8f, T::Shears, 0};
        case 41:
            return {3, T::Pickaxe, 3};
        case 42:
            return {5, T::Pickaxe, 2};
        case 43:
        case 44:
        case 45:
        case 98:
        case 108:
        case 109:
        case 112:
        case 114:
        case 139:
        case 181:
        case 182:
            return {2, T::Pickaxe, 1};
        case 46:
        case 165:
            return {0, T::None, 0};
        case 49:
            return {50, T::Pickaxe, 4};
        case 52:
            return {5, T::Pickaxe, 1};
        case 54:
        case 58:
        case 146:
            return {2.5f, T::Axe, 0};
        case 57:
        case 133:
            return {5, T::Pickaxe, 3};
        case 63:
        case 68:
            return {1, T::Axe, 0};
        case 65:
            return {.4f, T::Axe, 0};
        case 64:
        case 96:
        case 107:
        case 183:
        case 184:
        case 185:
        case 186:
        case 187:
        case 193:
        case 194:
        case 195:
        case 196:
        case 197:
            return {3, T::Axe, 0};
        case 69:
        case 77:
        case 143:
            return {.5f, T::None, 0};
        case 70:
            return {.5f, T::Pickaxe, 1};
        case 71:
        case 167:
            return {5, T::Pickaxe, 1};
        case 72:
            return {.5f, T::Axe, 0};
        case 78:
            return {.1f, T::Shovel, 1};
        case 79:
        case 174:
            return {.5f, T::Pickaxe, 0};
        case 80:
            return {.2f, T::Shovel, 1};
        case 81:
            return {.4f, T::None, 0};
        case 82:
            return {.6f, T::Shovel, 0};
        case 85:
        case 188:
        case 189:
        case 190:
        case 191:
        case 192:
            return {2, T::Axe, 0};
        case 86:
        case 91:
            return {1, T::Axe, 0};
        case 87:
            return {.4f, T::Pickaxe, 1};
        case 88:
            return {.5f, T::Shovel, 0};
        case 89:
        case 169:
            return {.3f, T::None, 0};
        case 92:
            return {.5f, T::None, 0};
        case 93:
        case 94:
        case 149:
        case 150:
            return {0, T::None, 0};
        case 97:
            return {.75f, T::None, 0};
        case 99:
        case 100:
            return {.2f, T::Axe, 0};
        case 101:
            return {5, T::Pickaxe, 1};
        case 103:
            return {1, T::Axe, 0};
        case 106:
            return {.2f, T::Shears, 0};
        case 113:
            return {2, T::Pickaxe, 1};
        case 116:
            return {5, T::Pickaxe, 1};
        case 117:
            return {.5f, T::Pickaxe, 1};
        case 118:
            return {2, T::Pickaxe, 1};
        case 121:
            return {3, T::Pickaxe, 1};
        case 122:
            return {3, T::None, 0};
        case 123:
        case 124:
            return {.3f, T::None, 0};
        case 130:
            return {22.5f, T::Pickaxe, 1};
        case 138:
            return {3, T::None, 0};
        case 140:
        case 144:
            return {0, T::None, 0};
        case 145:
            return {5, T::Pickaxe, 1};
        case 147:
        case 148:
            return {.5f, T::Pickaxe, 1};
        case 151:
        case 178:
            return {.2f, T::Axe, 0};
        case 152:
            return {5, T::Pickaxe, 2};
        case 154:
            return {3, T::Pickaxe, 1};
        case 155:
        case 156:
            return {.8f, T::Pickaxe, 1};
        case 159:
        case 172:
            return {1.25f, T::Pickaxe, 1};
        case 168:
            return {1.5f, T::Pickaxe, 1};
        case 170:
            return {.5f, T::None, 0};
        case 171:
            return {.1f, T::None, 0};
        case 173:
            return {5, T::Pickaxe, 1};
        case 176:
        case 177:
            return {1, T::Axe, 0};
        default:
            return fallback;
        }
    }
    struct MiningConditions {
        std::string_view item;
        int efficiency = 0, haste = 0, fatigue = 0;
        bool headInWater = false, aquaAffinity = false, onGround = true;
    };
    struct ToolInfo {
        MiningTool tool;
        float speed;
        int level;
    };
    inline ToolInfo MiningHeld(std::string_view item) {
        using T = MiningTool;
        if (item.starts_with("minecraft:"))
            item.remove_prefix(10);
        T tool = T::None;
        if (item.ends_with("_pickaxe"))
            tool = T::Pickaxe;
        else if (item.ends_with("_axe"))
            tool = T::Axe;
        else if (item.ends_with("_shovel"))
            tool = T::Shovel;
        else if (item.ends_with("_sword"))
            tool = T::Sword;
        else if (item == "shears")
            return {T::Shears, 1, 0};
        if (tool == T::None)
            return {tool, 1, 0};
        if (item.starts_with("wooden_"))
            return {tool, 2, 1};
        if (item.starts_with("stone_"))
            return {tool, 4, 2};
        if (item.starts_with("iron_"))
            return {tool, 6, 3};
        if (item.starts_with("diamond_"))
            return {tool, 8, 4};
        if (item.starts_with("golden_"))
            return {tool, 12, 1};
        return {T::None, 1, 0};
    }
    inline float MiningProgress(uint16_t raw, MiningBlock block, const MiningConditions& c) {
        using T = MiningTool;
        if (block.hardness < 0)
            return 0;
        if (block.hardness == 0)
            return 1;
        const int id = raw >> 4;
        const auto held = MiningHeld(c.item);
        float speed = 1;
        if (held.tool == T::Pickaxe || held.tool == T::Axe || held.tool == T::Shovel) {
            if (held.tool == block.tool)
                speed = held.speed;
        } else if (held.tool == T::Shears) {
            if (id == 18 || id == 161 || id == 30)
                speed = 15;
            else if (id == 35)
                speed = 5;
        } else if (held.tool == T::Sword) {
            if (id == 30)
                speed = 15;
            else if (id == 18 || id == 161 || id == 31 || id == 32 || id == 37 || id == 38 || id == 39 ||
                     id == 40 || id == 81 || id == 86 || id == 91 || id == 106 || id == 175)
                speed = 1.5f;
        }
        // Snow needs a shovel; a web needs a sword or shears to yield its drop.
        bool harvest = block.harvestLevel == 0;
        if (id == 78 || id == 80)
            harvest = held.tool == T::Shovel;
        else if (id == 30)
            harvest = held.tool == T::Sword || held.tool == T::Shears;
        else if (!harvest)
            harvest = held.tool == block.tool && held.level >= block.harvestLevel;
        if (speed > 1 && c.efficiency > 0) {
            const float n = float(std::clamp(c.efficiency, 0, 255));
            speed += n * n + 1;
        }
        if (c.haste > 0)
            speed *= 1 + 0.2f * float(c.haste);
        if (c.fatigue > 0) {
            constexpr float factors[] = {.3f, .09f, .0027f, .00081f};
            speed *= factors[std::min(c.fatigue, 4) - 1];
        }
        if (c.headInWater && !c.aquaAffinity)
            speed /= 5;
        if (!c.onGround)
            speed /= 5;
        return speed / block.hardness / (harvest ? 30.f : 100.f);
    }
    inline bool EyeInWater(uint16_t raw, double relativeY) {
        const int id = raw >> 4, meta = raw & 15;
        return (id == 8 || id == 9) && relativeY < 1.0 - (meta >= 8 ? 0 : meta) / 9.0;
    }
    constexpr double BlockReach(bool creative) {
        return creative ? 5.0 : 4.5;
    }
    constexpr double EntityReach(bool creative) {
        return creative ? 6.0 : 3.0;
    }
}
