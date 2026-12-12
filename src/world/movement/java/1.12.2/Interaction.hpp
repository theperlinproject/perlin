#pragma once
#include "world/movement/java/1.8.9/Interaction.hpp"

namespace perlin::physics::java1122 {
    inline bool IsNewItemBlock(int id) {
        return id == 198 || (id >= 200 && id <= 203) || id == 205 || id == 206 || (id >= 210 && id <= 211) ||
               (id >= 213 && id <= 218) || (id >= 219 && id <= 252) || id == 255;
    }
    inline std::optional<uint16_t> NewPlacedState(int item, int damage, int face, float hitY, float yaw,
                                                  uint16_t clicked) {
        using namespace java189::interact;
        if (face < 0 || face > 5)
            return std::nullopt;
        int meta = 0;
        switch (item) {
        case 198: // End rods reverse if placed against an equally oriented end rod.
            meta = java189::BlockId(clicked) == 198 && BlockMeta(clicked) == face ? face ^ 1 : face;
            break;
        case 201:
        case 206:
        case 213:
        case 214:
        case 215:
            break;
        case 202:
        case 216:
            meta = face < 2 ? 0 : face < 4 ? 8 : 4;
            break;
        case 203:
            meta = BlockMeta(PlacedState(180, damage, face, hitY, yaw));
            break;
        case 205:
            meta = face == 0 || (face != 1 && hitY > .5f) ? 8 : 0;
            break;
        case 251:
        case 252:
            meta = damage & 15;
            break;
        default:
            if (item >= 235 && item <= 250)
                meta = (HorizontalFacing(yaw) + 2) & 3;
            else if (item >= 219 && item <= 234)
                meta = face;
            else
                return std::nullopt; // Dynamic or privileged block; await the server.
        }
        return uint16_t((item << 4) | meta);
    }
    inline bool StartsUsing(int item, int hunger, bool invulnerable, bool creative, bool arrow) {
        switch (item) {
        case 267:
        case 268:
        case 272:
        case 276:
        case 283:
            return false; // Swords no longer block.
        case 442:
            return true; // Shield.
        case 373:
            return true; // Splash and lingering potions are separate items.
        case 432:
            return !invulnerable; // Chorus fruit can be eaten at full hunger.
        case 434:
        case 436:
            return hunger < 20 && !invulnerable;
        default:
            return java189::interact::StartsUsing(item, 0, hunger, invulnerable, creative, arrow);
        }
    }
    inline bool ThrowsOnClient(int item, bool creative) {
        return !creative &&
               (item == 332 || item == 344 || item == 368 || item == 384 || item == 438 || item == 441);
    }
    inline bool AirUseSucceeds(int item, bool gliding) {
        // Known right-click items; others remain PASS until their item logic is ported.
        switch (item) {
        case 326:
        case 327:
        case 335:
        case 332:
        case 344:
        case 368:
        case 384:
        case 438:
        case 441:
        case 346:
        case 386:
        case 381:
        case 333:
        case 444:
        case 445:
        case 446:
        case 447:
        case 448:
            return true;
        case 401:
            return gliding;
        default:
            return false;
        }
    }
}
