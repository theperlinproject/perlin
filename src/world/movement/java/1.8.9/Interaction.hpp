#pragma once
#include "util/Java189BlockRules.hpp"
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

// Client-side predictions made by the Java 1.8.9 PlayerControllerMP and Minecraft click
// handlers. Their results decide which packets the reference client sends: whether a block
// activation consumes a right click, whether a held block can be placed at all (no C08 is
// sent when it cannot), whether Item.onItemUse succeeds (a swing instead of a follow-up
// C08 use), and whether Item.onItemRightClick starts using the item (later released with
// C07 RELEASE_USE_ITEM). Block arguments are legacy states (id << 4 | metadata).
namespace perlin::physics::java189::interact {
    constexpr int BlockMeta(uint16_t raw) {
        return raw & 15;
    }

    // Item.getItemFromBlock exists, so the stack is an ItemBlock (ItemBlock.canPlaceBlockOnSide applies).
    inline bool IsItemBlock(int item) {
        if (item <= 0 || item > 197)
            return false;
        switch (item) {
        case 8:
        case 9:
        case 10:
        case 11:
        case 26:
        case 34:
        case 36:
        case 43:
        case 51:
        case 55:
        case 59:
        case 62:
        case 63:
        case 64:
        case 68:
        case 71:
        case 74:
        case 75:
        case 83:
        case 90:
        case 92:
        case 93:
        case 94:
        case 104:
        case 105:
        case 115:
        case 117:
        case 118:
        case 119:
        case 124:
        case 125:
        case 127:
        case 132:
        case 140:
        case 141:
        case 142:
        case 144:
        case 149:
        case 150:
        case 176:
        case 177:
        case 178:
        case 181:
        case 193:
        case 194:
        case 195:
        case 196:
        case 197:
            return false;
        default:
            return true;
        }
    }
    // Material.isReplaceable, with BlockSnow (one layer) and BlockDoublePlant (grass, fern) overrides.
    inline bool Replaceable(uint16_t raw, uint16_t below = 0) {
        const int id = BlockId(raw), meta = BlockMeta(raw);
        switch (id) {
        case 0:
        case 8:
        case 9:
        case 10:
        case 11:
        case 51:
        case 31:
        case 32:
        case 106:
            return true;
        case 78:
            return meta == 0;
        case 175: {
            const int variant = (meta & 8) ? (BlockId(below) == 175 ? BlockMeta(below) & 7 : -1) : meta & 7;
            return variant == 2 || variant == 3;
        }
        default:
            return false;
        }
    }
    // Blocks without a collision box at their default state (Block.getCollisionBoundingBox == null).
    inline bool NoCollision(int id) {
        switch (id) {
        case 0:
        case 6:
        case 8:
        case 9:
        case 10:
        case 11:
        case 27:
        case 28:
        case 30:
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
        case 63:
        case 66:
        case 68:
        case 69:
        case 70:
        case 72:
        case 75:
        case 76:
        case 77:
        case 83:
        case 90:
        case 93:
        case 94:
        case 104:
        case 105:
        case 106:
        case 115:
        case 119:
        case 131:
        case 132:
        case 141:
        case 142:
        case 143:
        case 147:
        case 148:
        case 149:
        case 150:
        case 157:
        case 175:
        case 176:
        case 177:
            return true;
        default:
            return false;
        }
    }
    struct BoxY {
        double minX, minY, minZ, maxX, maxY, maxZ;
    };
    // Block.getCollisionBoundingBox(world, pos, getDefaultState()) with the block bounds a fresh
    // client has (read from the 1.8.9 client). World.canBlockBePlaced tests this box.
    inline std::optional<BoxY> DefaultCollision(int id) {
        switch (id) {
        case 0:
        case 6:
        case 8:
        case 9:
        case 10:
        case 11:
        case 27:
        case 28:
        case 30:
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
        case 63:
        case 66:
        case 68:
        case 69:
        case 70:
        case 72:
        case 75:
        case 76:
        case 77:
        case 83:
        case 90:
        case 104:
        case 105:
        case 106:
        case 115:
        case 131:
        case 132:
        case 141:
        case 142:
        case 143:
        case 147:
        case 148:
        case 157:
        case 175:
        case 176:
        case 177:
            return std::nullopt;
        case 26:
            return BoxY{0, 0, 0, 1, .5625, 1};
        case 44:
        case 126:
        case 182:
            return BoxY{0, 0, 0, 1, .5, 1};
        case 54:
        case 130:
        case 146:
            return BoxY{.0625, 0, .0625, .9375, .875, .9375};
        case 78:
            return BoxY{0, 0, 0, 1, 0, 1};
        case 81:
            return BoxY{.0625, 0, .0625, .9375, .9375, .9375};
        case 88:
            return BoxY{0, 0, 0, 1, .875, 1};
        case 92:
            return BoxY{.0625, 0, .0625, .9375, .5, .9375};
        case 93:
        case 94:
        case 149:
        case 150:
            return BoxY{0, 0, 0, 1, .125, 1};
        case 107:
        case 183:
        case 184:
        case 185:
        case 186:
        case 187:
            return BoxY{0, 0, .375, 1, 1.5, .625};
        case 111:
            return BoxY{0, 0, 0, 1, .015625, 1};
        case 116:
            return BoxY{0, 0, 0, 1, .75, 1};
        case 122:
            return BoxY{.0625, 0, .0625, .9375, 1, .9375};
        case 140:
            return BoxY{.3125, 0, .3125, .6875, .375, .6875};
        case 151:
        case 178:
            return BoxY{0, 0, 0, 1, .375, 1};
        case 171:
            return BoxY{0, 0, 0, 1, .0625, 1};
        // Boxes that depend on the world (doors, ladders, trapdoors, walls, skulls, pistons).
        case 96:
        case 167:
            return BoxY{0, 0, 0, 1, .1875, 1};
        case 139:
            return BoxY{.25, 0, .25, .75, 1.5, .75};
        case 144:
            return BoxY{.25, 0, .25, .75, .5, .75};
        default:
            return BoxY{0, 0, 0, 1, 1, 1};
        }
    }
    // Material.isReplaceable (air, water, lava, fire, vine, snow layer, tall grass, dead bush, double plants).
    inline bool MaterialReplaceable(int id) {
        switch (id) {
        case 0:
        case 8:
        case 9:
        case 10:
        case 11:
        case 31:
        case 32:
        case 51:
        case 78:
        case 106:
        case 175:
            return true;
        default:
            return false;
        }
    }
    // Material.isSolid: false for air, liquids, plants, circuits, vines, fire, portals, snow layers and carpets.
    inline bool MaterialSolid(int id) {
        switch (id) {
        case 0:
        case 6:
        case 8:
        case 9:
        case 10:
        case 11:
        case 27:
        case 28:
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
        case 65:
        case 66:
        case 69:
        case 75:
        case 76:
        case 77:
        case 78:
        case 83:
        case 90:
        case 93:
        case 94:
        case 104:
        case 105:
        case 106:
        case 111:
        case 115:
        case 119:
        case 127:
        case 131:
        case 132:
        case 140:
        case 141:
        case 142:
        case 143:
        case 144:
        case 149:
        case 150:
        case 157:
        case 171:
        case 175:
            return false;
        default:
            return true;
        }
    }
    inline bool Fence(int id) {
        return id == 85 || id == 113 || (id >= 188 && id <= 192);
    }
    // A normal cube with a solid top face for supported blocks (rails, redstone, plates, carpet, snow).
    inline bool SolidTop(uint16_t raw) {
        const int id = BlockId(raw), meta = BlockMeta(raw);
        if (NoCollision(id) || id == 0)
            return false;
        switch (id) {
        case 44:
        case 126:
        case 182:
            return (meta & 8) != 0;
        case 53:
        case 67:
        case 108:
        case 109:
        case 114:
        case 128:
        case 134:
        case 135:
        case 136:
        case 156:
        case 163:
        case 164:
        case 180:
            return (meta & 4) != 0;
        case 171:
        case 78:
        case 96:
        case 167:
        case 54:
        case 130:
        case 146:
        case 81:
        case 151:
        case 178:
        case 111:
        case 20:
        case 95:
        case 102:
        case 160:
        case 79:
        case 18:
        case 161:
        case 65:
        case 26:
        case 92:
        case 117:
        case 118:
        case 140:
        case 144:
        case 145:
        case 116:
        case 120:
        case 122:
        case 127:
        case 138:
        case 154:
            return false;
        default:
            return true;
        }
    }
    // Block.onBlockActivated as evaluated on the client (World.isRemote). `tileEntity` tells
    // whether the client has the block's tile entity, `potEmpty` whether a flower pot's is empty.
    inline bool BlockActivates(uint16_t raw, int heldItem, int heldDamage, bool allowEdit, bool creative,
                               bool tileEntity = true, bool potEmpty = true) {
        const int id = BlockId(raw), meta = BlockMeta(raw);
        switch (id) {
        case 23:
        case 25:
        case 26:
        case 54:
        case 58:
        case 61:
        case 62:
        case 63:
        case 64:
        case 68:
        case 69:
        case 71:
        case 77:
        case 85:
        case 92:
        case 96:
        case 107:
        case 113:
        case 116:
        case 117:
        case 118:
        case 122:
        case 130:
        case 138:
        case 143:
        case 145:
        case 146:
        case 154:
        case 158:
        case 167:
        case 183:
        case 184:
        case 185:
        case 186:
        case 187:
        case 188:
        case 189:
        case 190:
        case 191:
        case 192:
        case 193:
        case 194:
        case 195:
        case 196:
        case 197:
            return true;
        case 84:
            return (meta & 1) != 0; // BlockJukebox with a record
        case 93:
        case 94:
        case 149:
        case 150:
            return allowEdit; // repeater, comparator
        case 151:
        case 178:
            return allowEdit; // daylight detector
        case 137:
            return creative && tileEntity; // command block: tryOpenEditCommandBlock
        case 46:
            return heldItem == 259 || heldItem == 385; // TNT with flint and steel or a fire charge
        case 140: {                                    // BlockFlowerPot.canNotContain
            const bool plant = heldItem == 6 || heldItem == 37 || heldItem == 38 || heldItem == 39 ||
                               heldItem == 40 || heldItem == 81 || heldItem == 32 ||
                               (heldItem == 31 && heldDamage == 2);
            return plant && tileEntity && potEmpty;
        }
        default:
            return false;
        }
    }
    inline constexpr int kFaceOffset[6][3] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                              {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
    inline bool Slab(int id) {
        return id == 44 || id == 126 || id == 182;
    }
    inline int DoubleSlab(int id) {
        return id == 44 ? 43 : id == 126 ? 125 : 181;
    }
    // Block.canReplace: canPlaceBlockOnSide / canPlaceBlockAt of the placed block, given its
    // neighbours (World.canBlockBePlaced has already checked that the target's material is
    // replaceable). `light` is World.getLight at the position (mushrooms).
    template <class Get> bool CanPlaceAt(int id, int x, int y, int z, int face, Get get, int light = 0) {
        const uint16_t below = get(x, y - 1, z);
        const int bid = BlockId(below);
        const auto at = [&](int f) {
            return get(x + kFaceOffset[f][0], y + kFaceOffset[f][1], z + kFaceOffset[f][2]);
        };
        // Block.isNormalCube / isFullCube with a solid, movement blocking material.
        const auto normal = [&](uint16_t n) {
            const int nid = BlockId(n);
            return nid != 0 && SolidTop(n) && MaterialSolid(nid) && !Slab(nid) &&
                   DefaultCollision(nid).has_value() && DefaultCollision(nid)->maxY >= 1 &&
                   DefaultCollision(nid)->minX == 0;
        };
        const auto cactusNear = [&] {
            for (int f = 2; f < 6; ++f)
                if (BlockId(at(f)) == 81)
                    return true;
            return false;
        };
        const auto bush = [&] {
            return bid == 2 || bid == 3 || bid == 60;
        };
        switch (id) {
        case 6:
        case 37:
        case 38:
        case 31:
            return bush();
        case 32:
            return bid == 12 || bid == 172 || bid == 159 || bid == 3; // BlockDeadBush
        case 59:
        case 104:
        case 105:
        case 141:
        case 142:
            return bid == 60; // crops and stems: farmland
        case 115:
            return bid == 88; // nether wart
        case 111:
            return bid == 9; // lily pad on still water
        case 39:
        case 40: // BlockMushroom.canBlockStay
            if (bid == 110 || (bid == 3 && BlockMeta(below) == 2))
                return true;
            return light < 13 && normal(below);
        case 175:
            return bush() && get(x, y + 1, z) == 0; // BlockDoublePlant: air above
        case 81: {                                  // BlockCactus.canBlockStay
            for (int f = 2; f < 6; ++f)
                if (MaterialSolid(BlockId(at(f))))
                    return false;
            return bid == 81 || bid == 12;
        }
        case 83: { // BlockReed
            if (bid == 83)
                return true;
            if (bid != 2 && bid != 3 && bid != 12)
                return false;
            for (int f = 2; f < 6; ++f) {
                const int w = BlockId(get(x + kFaceOffset[f][0], y - 1, z + kFaceOffset[f][2]));
                if (w == 8 || w == 9)
                    return true;
            }
            return false;
        }
        case 27:
        case 28:
        case 66:
        case 157:
            return SolidTop(below); // rails
        case 55:
            return SolidTop(below) || bid == 89; // redstone wire
        case 70:
        case 72:
        case 147:
        case 148:
            return SolidTop(below) || Fence(bid); // pressure plates
        case 93:
        case 94:
        case 149:
        case 150:
            return SolidTop(below); // BlockRedstoneDiode
        case 86:
        case 91:
        case 140:
            return SolidTop(below); // pumpkins, flower pot
        case 92:
            return MaterialSolid(bid); // cake
        case 107:
        case 183:
        case 184:
        case 185:
        case 186:
        case 187:
            return MaterialSolid(bid); // fence gates
        case 171:
            return bid != 0; // carpet
        case 78:             // BlockSnow
            if (bid == 79 || bid == 174)
                return false;
            if (bid == 18 || bid == 161)
                return true;
            if (bid == 78 && BlockMeta(below) >= 6)
                return true;
            return normal(below);
        case 63:
        case 68:
        case 176:
        case 177:
            return !cactusNear(); // signs, banners
        case 54:
        case 146: { // BlockChest
            int chests = 0;
            for (int f = 2; f < 6; ++f) {
                if (BlockId(at(f)) != id)
                    continue;
                const int nx = x + kFaceOffset[f][0], nz = z + kFaceOffset[f][2];
                for (int g = 2; g < 6; ++g)
                    if (BlockId(get(nx + kFaceOffset[g][0], y, nz + kFaceOffset[g][2])) == id)
                        return false;
                ++chests;
            }
            return chests <= 1;
        }
        case 50:
        case 75:
        case 76: { // BlockTorch.canPlaceAt
            for (int f = 2; f < 6; ++f)
                if (normal(at(f)))
                    return true;
            return SolidTop(below) || Fence(bid) || bid == 20 || bid == 139 || bid == 95;
        }
        case 65:
            for (int f = 2; f < 6; ++f)
                if (normal(at(f)))
                    return true;
            return false; // BlockLadder
        case 69:
        case 77:
        case 143: // BlockLever / BlockButton
            if (face >= 0 && face < 6)
                return face == 1 ? SolidTop(below) : normal(at(face ^ 1));
            for (int f = 0; f < 6; ++f)
                if (f == 1 ? SolidTop(below) : normal(at(f ^ 1)))
                    return true;
            return false;
        case 131:
            return face >= 2 && normal(at(face ^ 1)); // BlockTripWireHook
        case 96:
        case 167: { // BlockTrapDoor.isValidSupportBlock
            if (face < 2)
                return false;
            const uint16_t n = at(face ^ 1);
            const int nid = BlockId(n);
            return normal(n) || nid == 89 || Slab(nid) ||
                   (SolidTop(n) && !normal(n) && DefaultCollision(nid) && DefaultCollision(nid)->maxY >= 1);
        }
        case 106: { // BlockVine.canPlaceBlockOnSide
            const auto full = [&](uint16_t n) {
                const int nid = BlockId(n);
                return normal(n) && nid != 54 && nid != 146;
            };
            if (face == 1)
                return full(get(x, y + 1, z));
            if (face >= 2)
                return full(at(face ^ 1));
            return false;
        }
        default:
            return true;
        }
    }
    // Item.onItemRightClick: whether the item enters the in-use state (setItemInUse).
    inline bool StartsUsing(int item, int damage, int hunger, bool invulnerable, bool creative,
                            bool hasArrow) {
        switch (item) {
        case 267:
        case 268:
        case 272:
        case 276:
        case 283:
            return true; // ItemSword
        case 261:
            return creative || hasArrow; // ItemBow
        case 373:
            return (damage & 16384) == 0; // drinkable potion
        case 335:
            return true; // milk bucket
        case 322:
            return !invulnerable; // golden apple (always edible)
        case 260:
        case 282:
        case 297:
        case 319:
        case 320:
        case 349:
        case 350:
        case 357:
        case 360:
        case 363:
        case 364:
        case 365:
        case 366:
        case 367:
        case 375:
        case 391:
        case 392:
        case 393:
        case 394:
        case 396:
        case 400:
        case 411:
        case 412:
        case 413:
        case 423:
        case 424:
            return hunger < 20 && !invulnerable; // ItemFood: canEat
        default:
            return false;
        }
    }
    // Items whose onItemRightClick shrinks the client stack immediately (thrown items).
    inline bool ThrowsOnClient(int item, int damage, bool creative) {
        if (creative)
            return false;
        return item == 332 || item == 344 || item == 368 || item == 384 ||
               (item == 373 && (damage & 16384) != 0);
    }
    // EntityPlayer.attackTargetEntityWithCurrentItem: targets whose client-side attackEntityFrom
    // returns true (other players, minecarts, boats, end crystals) apply knockback.
    inline bool AttackKnocksBack(std::string_view type, bool player) {
        return player || type == "minecraft:minecart" || type == "minecraft:boat" ||
               type == "minecraft:ender_crystal";
    }
    // EntityPlayer.interactWith on the client: Entity.interactFirst or
    // ItemStack.interactWithEntity reported success.
    inline bool InteractSucceeds(std::string_view type, bool player, bool baby, bool sneaking, int variant,
                                 int heldItem, bool heldNamed, bool spectator) {
        if (spectator)
            return false;
        if (player)
            return false;
        if (type == "minecraft:villager")
            return !sneaking && heldItem != 383 && !baby;
        if (type == "minecraft:boat" || type == "minecraft:item_frame")
            return true;
        if (type == "minecraft:minecart")
            return variant == 0 || variant == 1 || variant == 2 || variant == 5;
        if (type == "minecraft:horse")
            return !baby;
        const bool living = type != "minecraft:armor_stand" && type != "minecraft:painting" &&
                            type != "minecraft:leash_knot" && type != "minecraft:item" &&
                            type != "minecraft:xp_orb" && type != "minecraft:arrow";
        if (!living)
            return false;
        if (heldItem == 420)
            return true; // lead
        if (heldItem == 421 && heldNamed)
            return true; // named name tag
        if (heldItem == 383)
            return true; // spawn egg on a mob
        if (type == "minecraft:cow" && heldItem == 325)
            return !baby; // milk
        if (type == "minecraft:mooshroom" && (heldItem == 325 || heldItem == 281 || heldItem == 359))
            return !baby;
        if (type == "minecraft:sheep" && (heldItem == 359 || heldItem == 351))
            return true;
        if (type == "minecraft:pig" && heldItem == 329)
            return true;
        const bool breeding =
            ((type == "minecraft:cow" || type == "minecraft:sheep" || type == "minecraft:mooshroom") &&
             heldItem == 296) ||
            (type == "minecraft:pig" && heldItem == 391) ||
            (type == "minecraft:chicken" &&
             (heldItem == 295 || heldItem == 361 || heldItem == 362 || heldItem == 372)) ||
            (type == "minecraft:rabbit" && (heldItem == 37 || heldItem == 391 || heldItem == 396)) ||
            (type == "minecraft:ocelot" && heldItem == 349) ||
            (type == "minecraft:wolf" &&
             (heldItem == 352 || (heldItem >= 319 && heldItem <= 320) || heldItem == 363 || heldItem == 364 ||
              heldItem == 365 || heldItem == 366 || heldItem == 367));
        return breeding;
    }
    // Entity.getHorizontalFacing: 0 south, 1 west, 2 north, 3 east.
    inline int HorizontalFacing(float yaw) {
        return static_cast<int>(std::floor(static_cast<double>(yaw * 4.0f / 360.0f) + 0.5)) & 3;
    }
    // Legacy state an ItemBlock places (Block.onBlockPlaced and ItemBlock.getMetadata).
    inline uint16_t PlacedState(int item, int damage, int face, float hitY, float yaw) {
        const int facing = HorizontalFacing(yaw);
        static constexpr int kStairsMeta[4] = {2, 1, 3,
                                               0}; // south, west, north, east -> 5 - EnumFacing index
        static constexpr int kHorizontalIndex[4] = {0, 1, 2, 3};
        const bool top = face == 0 || (face != 1 && hitY > 0.5f);
        int meta = 0;
        switch (item) {
        case 53:
        case 67:
        case 108:
        case 109:
        case 114:
        case 128:
        case 134:
        case 135:
        case 136:
        case 156:
        case 163:
        case 164:
        case 180:
            meta = kStairsMeta[facing] | (face != 0 && (face == 1 || hitY <= 0.5f) ? 0 : 4);
            break;
        case 44:
        case 126:
        case 182:
            meta = (damage & 7) | (top ? 8 : 0);
            break;
        case 17:
        case 162:
            meta = (damage & 3) | (face < 2 ? 0 : face < 4 ? 8 : 4);
            break;
        case 170:
            meta = face < 2 ? 0 : face < 4 ? 8 : 4;
            break;
        case 155:
            meta = damage == 2 ? (face < 2 ? 2 : face < 4 ? 4 : 3) : damage;
            break;
        case 86:
        case 91:
            meta = kHorizontalIndex[(facing + 2) & 3];
            break;
        case 18:
        case 161:
            meta = (damage & 3) | 4;
            break;
        case 6:
            meta = damage & 7;
            break;
        case 50:
        case 75:
        case 76:
            meta = face == 5 ? 1 : face == 4 ? 2 : face == 3 ? 3 : face == 2 ? 4 : 5;
            break;
        case 65:
            meta = face >= 2 ? face : 2;
            break;
        case 145:
            meta = ((facing + 1) & 3) | ((damage & 3) << 2);
            break;
        case 1:
        case 3:
        case 5:
        case 12:
        case 19:
        case 24:
        case 179:
        case 35:
        case 159:
        case 95:
        case 160:
        case 171:
        case 38:
        case 97:
        case 98:
        case 139:
        case 168:
        case 31:
        case 175:
            meta = damage & 15;
            break;
        default:
            meta = 0;
            break;
        }
        return static_cast<uint16_t>((item << 4) | (meta & 15));
    }
}
