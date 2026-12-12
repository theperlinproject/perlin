#pragma once
namespace perlin::ui {
    constexpr bool SupportsCraftingBook(bool horse, int chestRows, int furnace) {
        return !horse && chestRows == 0 && furnace < 0;
    }
}
