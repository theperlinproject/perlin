#pragma once
namespace perlin::java {
    // UI-only indices are outside the range of legacy enchantment shorts.
    constexpr int kDisplayOnlyEnchant = 1 << 16;

    // Convert Java 1.8 registry IDs for display only; wire NBT stays unchanged.
    constexpr int DisplayEnchantIndex(int id) {
        if (id >= 0 && id <= 4)
            return id;
        switch (id) {
        case 5:
            return 6;
        case 6:
            return 8;
        case 7:
            return 5;
        case 8:
            return 7;
        default:
            break;
        }
        if (id >= 16 && id <= 21)
            return id - 7;
        if (id >= 32 && id <= 35)
            return id - 17;
        if (id >= 48 && id <= 51)
            return id - 29;
        if (id >= 61 && id <= 62)
            return id - 38;
        return -1;
    }
}
