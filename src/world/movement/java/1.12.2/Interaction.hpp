#pragma once
#include "world/movement/Java189Interact.hpp"

namespace perlin::physics::java1122 {
    inline bool StartsUsing(int item, int hunger, bool invulnerable, bool creative, bool arrow) {
        switch (item) {
        case 267: case 268: case 272: case 276: case 283:
            return false; // Swords no longer block.
        case 442: return true; // Shield.
        case 373: return true; // Splash and lingering potions are separate items.
        case 432: return !invulnerable; // Chorus fruit can be eaten at full hunger.
        case 434: case 436: return hunger < 20 && !invulnerable;
        default:
            return java189::interact::StartsUsing(item, 0, hunger, invulnerable, creative, arrow);
        }
    }
    inline bool ThrowsOnClient(int item, bool creative) {
        return !creative && (item == 332 || item == 344 || item == 368 || item == 384 ||
                             item == 438 || item == 441);
    }
    inline bool AirUseSucceeds(int item, bool gliding) {
        // Known right-click items; others remain PASS until their item logic is ported.
        switch (item) {
        case 326: case 327: case 335: case 332: case 344: case 368: case 384:
        case 438: case 441: case 346: case 386: case 381:
        case 333: case 444: case 445: case 446: case 447: case 448:
            return true;
        case 401: return gliding;
        default: return false;
        }
    }
}
