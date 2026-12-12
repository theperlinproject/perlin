#include "client/features/interaction/JavaTargeting.hpp"
#include "world/movement/java/1.20.1/Physics.hpp"
#include "network/java/1.20.1/Java1201Play.hpp"
#include "network/java/1.20.1/Java1201Traits.hpp"

#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/systems/player/BlockDestroy.hpp"
#include "world/movement/java/1.8.9/Physics.hpp"
#include "world/movement/java/1.8.9/Interaction.hpp"
#include "world/movement/java/1.8.9/Mining.hpp"
#include "world/movement/java/1.12.2/Interaction.hpp"
#include "world/movement/java/1.12.2/Mining.hpp"
#include "world/movement/java/1.12.2/Physics.hpp"
#include "network/java/JavaWindows.hpp"
#include "util/JsonValue.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::interaction {
    using namespace targeting;
    namespace {
        using namespace physics::java189;
        using namespace physics::java189::interact;

        std::string SlabItemName(const java::Slot& held) {
            if (java::Empty(held))
                return {};

            const std::string name = held.id >= 4096 ? std::string(java::v763::ItemName(held.id - 4096))
                                                     : java::ItemName(held.id, held.damage);
            return name.ends_with("_slab") ? name : std::string{};
        }

        uint16_t WireStateAt(GameSession& live, int x, int y, int z) {
            const auto states = live.NetLevel().JavaStatesSnapshot(x >> 4, z >> 4);
            return states ? states->WireState(x, y, z) : UINT16_MAX;
        }

        // Entity.preventEntitySpawning: the entities World.checkNoEntityCollision rejects.
        bool Blocks(const entity::Entity& e) {
            if (e.isItem)
                return false;
            static constexpr std::string_view passive[] = {
                "minecraft:xp_orb",           "minecraft:arrow",
                "minecraft:snowball",         "minecraft:egg",
                "minecraft:fireball",         "minecraft:small_fireball",
                "minecraft:ender_pearl",      "minecraft:wither_skull",
                "minecraft:item_frame",       "minecraft:eye_of_ender_signal",
                "minecraft:splash_potion",    "minecraft:xp_bottle",
                "minecraft:fireworks_rocket", "minecraft:leash_knot",
                "minecraft:fishing_hook",     "minecraft:painting",
                "minecraft:lightning_bolt",   "minecraft:item"};
            return std::ranges::find(passive, e.type) == std::end(passive);
        }
        // Material.circuits: an anvil may replace these (World.canBlockBePlaced).
        bool Circuits(int id) {
            switch (id) {
            case 27:
            case 28:
            case 50:
            case 55:
            case 65:
            case 66:
            case 69:
            case 75:
            case 76:
            case 77:
            case 93:
            case 94:
            case 131:
            case 132:
            case 140:
            case 144:
            case 149:
            case 150:
            case 157:
                return true;
            default:
                return false;
            }
        }
        // ItemBlock subclasses above the block ids (ItemBanner places the standing banner).
        int ItemBlockOf(int item, bool modern) {
            return item == 425                                                                ? 176
                   : IsItemBlock(item) || (modern && physics::java1122::IsNewItemBlock(item)) ? item
                                                                                              : 0;
        }
        bool ItemSlab(int id, bool modern) {
            return Slab(id) || (modern && id == 205);
        }
        int ItemDoubleSlab(int id) {
            return id == 205 ? 204 : DoubleSlab(id);
        }
        std::string ShortName(std::string n) {
            if (n.starts_with("minecraft:"))
                n.erase(0, 10);
            return n;
        }
        // An ItemReed or seed-like item and the block it places.
        int ReedBlock(int item) {
            switch (item) {
            case 338:
                return 83;
            case 354:
                return 92;
            case 356:
                return 93;
            case 404:
                return 149;
            case 379:
                return 117;
            case 380:
                return 118;
            case 390:
                return 140;
            case 287:
                return 132;
            case 331:
                return 55;
            default:
                return 0;
            }
        }
    }

    // World.canBlockBePlaced(block, pos, false, side, null, stack).
    bool Player::JavaCanBlockBePlaced(GameSession& live, int block, int x, int y, int z, int face) {
        if (y < (live.ServerProtocol() == 763 ? -64 : 0) || y > (live.ServerProtocol() == 763 ? 319 : 255))
            return false;
        auto placementBox = DefaultCollision(block);
        if (live.IsJava1122()) {
            if (block == 207 || block == 217)
                placementBox.reset();
            else if (block == 205)
                placementBox = BoxY{0, 0, 0, 1, .5, 1};
            else if (block == 198)
                placementBox = BoxY{.375, 0, .375, .625, 1, .625};
        }
        if (const auto box = placementBox) {
            const double x0 = x + box->minX, y0 = y + box->minY, z0 = z + box->minZ;
            const double x1 = x + box->maxX, y1 = y + box->maxY, z1 = z + box->maxZ;
            const auto hits = [&](double ax, double ay, double az, double bx, double by, double bz) {
                return bx > x0 && ax < x1 && by > y0 && ay < y1 && bz > z0 && az < z1;
            };
            const auto& s = player.State();
            if (hits(s.x - 0.3, s.y, s.z - 0.3, s.x + 0.3,
                     s.y + (live.IsJava1122() ? double(s.collisionHeight) : 1.8), s.z + 0.3))
                return false;
            if (view.entities)
                for (const entity::Entity& e : *view.entities) {
                    if (e.runtimeId == live.Movement().RuntimeId() || !Blocks(e))
                        continue;
                    const auto hb = entityRenderer.HitBox(e);
                    const double w = hb.first * 0.5;
                    if (hits(e.pos.x - w, e.pos.y, e.pos.z - w, e.pos.x + w, e.pos.y + hb.second,
                             e.pos.z + w))
                        return false;
                }
        }
        const uint16_t target = RawAt(live, x, y, z);
        const int tid = BlockId(target);
        if (Circuits(tid) && block == 145)
            return true;
        int light = 0;
        if (block == 39 || block == 40)
            light = live.NetLevel().GetJavaLight(x, y, z).value_or(0);
        if (live.IsJava1122() && block == 207)
            return MaterialReplaceable(tid) && BlockId(RawAt(live, x, y - 1, z)) == 60;
        return MaterialReplaceable(tid) && CanPlaceAt(
                                               block, x, y, z, face,
                                               [&](int a, int b, int c) {
                                                   return RawAt(live, a, b, c);
                                               },
                                               light);
    }

    // ItemBlock.canPlaceBlockOnSide (ItemSlab merges with a matching single slab).
    bool Player::JavaCanPlaceItemBlock(GameSession& live, const java::Slot& held, int x, int y, int z,
                                       int face) {
        const uint16_t clicked = RawAt(live, x, y, z);
        const int ox = x + kFaceOffset[face][0], oy = y + kFaceOffset[face][1], oz = z + kFaceOffset[face][2];
        if (ItemSlab(held.id, live.IsJava1122())) {
            const bool top = (BlockMeta(clicked) & 8) != 0;
            if (BlockId(clicked) == held.id && (BlockMeta(clicked) & 7) == (held.damage & 7) &&
                ((face == 1 && !top) || (face == 0 && top)))
                return true;
            const uint16_t next = RawAt(live, ox, oy, oz);
            if (BlockId(next) == held.id && (BlockMeta(next) & 7) == (held.damage & 7))
                return true;
        }
        const int block = ItemBlockOf(held.id, live.IsJava1122());
        if (BlockId(clicked) == 78)
            return JavaCanBlockBePlaced(live, block, x, y, z, 1);
        if (!Replaceable(clicked, RawAt(live, x, y - 1, z)))
            return JavaCanBlockBePlaced(live, block, ox, oy, oz, face);
        return JavaCanBlockBePlaced(live, block, x, y, z, face);
    }

    // Item.onItemUse on the client. Successful placements are predicted locally, as the
    // reference client sets the block state before the server's S23 arrives.
    bool Player::JavaItemOnUse(GameSession& live, const java::Slot& held, int x, int y, int z, int face,
                               float hx, float hy, float hz, bool offhand) {
        (void)hx;
        (void)hz;
        const int type = live.GameType();
        const bool creative = type == 1, allowEdit = type == 0 || type == 1;
        const uint16_t clicked = RawAt(live, x, y, z);
        const int cid = BlockId(clicked);
        const int ox = x + kFaceOffset[face][0], oy = y + kFaceOffset[face][1], oz = z + kFaceOffset[face][2];
        const auto get = [&](int a, int b, int c) {
            return RawAt(live, a, b, c);
        };
        // EntityPlayer.canPlayerEdit(pos, side, stack): adventure mode needs CanPlaceOn naming
        // the block the new one attaches to (pos.offset(side.getOpposite())).
        const auto mayEdit = [&](int px, int py, int pz, int side) {
            if (allowEdit)
                return true;
            if (type != 2)
                return false;
            const auto tag = java::SlotNbt(held);
            const java::Nbt* list = tag ? tag->Find("CanPlaceOn") : nullptr;
            if (!list || list->type != java::Nbt::List)
                return false;
            const std::string name = ShortName(JavaBlockName(
                live, px - kFaceOffset[side][0], py - kFaceOffset[side][1], pz - kFaceOffset[side][2]));
            for (const auto& e : list->list)
                if (e.type == java::Nbt::String && ShortName(e.s) == name)
                    return true;
            return false;
        };
        // World.checkNoEntityCollision for a box (the local player included).
        const auto clear = [&](int px, int py, int pz, const BoxY& box, bool anyEntity) {
            const double x0 = px + box.minX, y0 = py + box.minY, z0 = pz + box.minZ, x1 = px + box.maxX,
                         y1 = py + box.maxY, z1 = pz + box.maxZ;
            const auto hits = [&](double ax, double ay, double az, double bx, double by, double bz) {
                return bx > x0 && ax < x1 && by > y0 && ay < y1 && bz > z0 && az < z1;
            };
            const auto& st = player.State();
            const bool modern = live.ServerProtocol() == static_cast<int>(java::Version::Release1201);
            const double height = (modern || live.IsJava1122()) ? double(st.collisionHeight) : 1.8;
            const double radius = modern ? physics::java189::kHalfWidth : 0.3;
            if (hits(st.x - radius, st.y, st.z - radius, st.x + radius, st.y + height, st.z + radius))
                return false;

            if (view.entities)
                for (const entity::Entity& e : *view.entities) {
                    if (e.runtimeId == live.Movement().RuntimeId() || (!anyEntity && !Blocks(e)))
                        continue;
                    const auto hb = entityRenderer.HitBox(e);
                    const double w = hb.first * 0.5;
                    if (hits(e.pos.x - w, e.pos.y, e.pos.z - w, e.pos.x + w, e.pos.y + hb.second,
                             e.pos.z + w))
                        return false;
                }
            return true;
        };
        const auto place = [&](int px, int py, int pz, uint16_t state, const std::string& sound) {
            live.javaWorld.PredictPlace(px, py, pz, state);
            if (!sound.empty())
                sounds.PlayBlockEvent(sound, "place", glm::dvec3(px + 0.5, py + 0.5, pz + 0.5));
            if (!creative)
                live.javaInventory.AdjustHeldCount(-1, offhand);
        };
        const auto heldName = [&] {
            return offhand ? hudState.offhand.name
                           : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)].name;
        };
        if (live.ServerProtocol() == 763) {
            const auto slab = SlabItemName(held);
            if (!slab.empty()) {
                const auto hit = WireStateAt(live, x, y, z);
                const auto adjacent = WireStateAt(live, ox, oy, oz);
                const bool replace = Replaceable(clicked, RawAt(live, x, y - 1, z));
                const auto result =
                    java::v763::PlaceSlab(slab, hit, adjacent, face, aimHit.point.y - y, replace);
                if (!result)
                    return false;

                const int px = result->atClick ? x : ox;
                const int py = result->atClick ? y : oy;
                const int pz = result->atClick ? z : oz;
                if (!mayEdit(px, py, pz, face))
                    return false;

                const auto* traits = java::v763::Properties(result->state);
                if (!traits)
                    return false;

                for (const auto& bounds : java::v763::Boxes(traits->collision)) {
                    const BoxY box{bounds[0], bounds[1], bounds[2], bounds[3], bounds[4], bounds[5]};
                    if (!clear(px, py, pz, box, false))
                        return false;
                }

                if (!live.javaWorld.PredictBlockState(px, py, pz, result->state))
                    return false;

                sounds.PlayBlockEvent(slab, "place", glm::dvec3(px + 0.5, py + 0.5, pz + 0.5));
                if (!creative)
                    live.javaInventory.AdjustHeldCount(-1, offhand);

                return true;
            }
        }

        const int id = held.id;
        if (const int block = ItemBlockOf(id, live.IsJava1122())) {
            if (id == 425) { // ItemBanner
                if (face == 0 || !MaterialSolid(cid) || !mayEdit(ox, oy, oz, face))
                    return false;
                return CanPlaceAt(176, ox, oy, oz, face, get) &&
                       MaterialReplaceable(BlockId(get(ox, oy, oz)));
            }
            if (ItemSlab(id, live.IsJava1122())) { // ItemSlab
                if (held.count <= 0 || !mayEdit(ox, oy, oz, face))
                    return false;
                const bool top = (BlockMeta(clicked) & 8) != 0;
                const uint16_t dbl = static_cast<uint16_t>((ItemDoubleSlab(id) << 4) | (held.damage & 7));
                if (cid == id && (BlockMeta(clicked) & 7) == (held.damage & 7) &&
                    ((face == 1 && !top) || (face == 0 && top))) {
                    if (clear(x, y, z, BoxY{0, 0, 0, 1, 1, 1}, false))
                        place(x, y, z, dbl, heldName());
                    return true;
                }
                const uint16_t next = RawAt(live, ox, oy, oz);
                if (BlockId(next) == id && (BlockMeta(next) & 7) == (held.damage & 7)) {
                    if (clear(ox, oy, oz, BoxY{0, 0, 0, 1, 1, 1}, false))
                        place(ox, oy, oz, dbl, heldName());
                    return true;
                }
            }
            if (id == 78) { // ItemSnow: add a layer
                if (held.count <= 0 || !mayEdit(x, y, z, face))
                    return false;
                int sx = x, sy = y, sz = z;
                uint16_t st = clicked;
                if ((face != 1 || cid != 78) && !Replaceable(clicked, RawAt(live, x, y - 1, z))) {
                    sx = ox;
                    sy = oy;
                    sz = oz;
                    st = RawAt(live, sx, sy, sz);
                }
                if (BlockId(st) == 78 && BlockMeta(st) <= 6) {
                    const int layers = BlockMeta(st) + 2;
                    if (clear(sx, sy, sz, BoxY{0, 0, 0, 1, (layers - 1) * 0.125, 1}, false)) {
                        place(sx, sy, sz, static_cast<uint16_t>((78 << 4) | (layers - 1)), heldName());
                        return true;
                    }
                }
            }
            int px = x, py = y, pz = z, side = face;
            if (!Replaceable(clicked, RawAt(live, x, y - 1, z))) {
                px = ox;
                py = oy;
                pz = oz;
            }
            if (held.count <= 0 || !mayEdit(px, py, pz, side))
                return false;
            if (py == 255 && MaterialSolid(block))
                return false;
            if (!JavaCanBlockBePlaced(live, block, px, py, pz, side))
                return false;
            if (live.IsJava1122() && id >= 198 && id != 425) {
                const auto state =
                    physics::java1122::NewPlacedState(id, held.damage, side, hy, player.JavaYaw(), clicked);
                if (state)
                    place(px, py, pz, *state, heldName());
                return true;
            }
            place(px, py, pz, PlacedState(id, held.damage, side, hy, player.JavaYaw()), heldName());
            return true;
        }
        if (const int block =
                live.IsJava1122() && id == 435 ? 207 : ReedBlock(id)) { // ItemReed / ItemRedstone
            int px = x, py = y, pz = z, side = face;
            if (cid == 78 && BlockMeta(clicked) < 1)
                side = 1;
            else if (!Replaceable(clicked, RawAt(live, x, y - 1, z))) {
                px = ox;
                py = oy;
                pz = oz;
            }
            if (!mayEdit(px, py, pz, side) || held.count <= 0 ||
                !JavaCanBlockBePlaced(live, block, px, py, pz, side))
                return false;
            uint16_t state = static_cast<uint16_t>(block << 4);
            if (block == 93 || block == 149)
                state |= static_cast<uint16_t>((HorizontalFacing(player.JavaYaw()) + 2) & 3);
            place(px, py, pz, state, {});
            return true;
        }
        switch (id) {
        case 324:
        case 330:
        case 427:
        case 428:
        case 429:
        case 430:
        case 431: { // ItemDoor
            if (face != 1)
                return false;
            int px = x, py = y, pz = z;
            if (!Replaceable(clicked, RawAt(live, x, y - 1, z)))
                py = y + 1;
            if (!mayEdit(px, py, pz, face))
                return false;
            if (py >= 255 || !SolidTop(RawAt(live, px, py - 1, pz)) ||
                !MaterialReplaceable(BlockId(RawAt(live, px, py, pz))) ||
                !MaterialReplaceable(BlockId(RawAt(live, px, py + 1, pz))))
                return false;
            const int block = id == 324 ? 64 : id == 330 ? 71 : 193 + (id - 427);
            const int lower = (HorizontalFacing(player.JavaYaw()) + 1) & 3;
            live.javaWorld.PredictPlace(px, py, pz, static_cast<uint16_t>((block << 4) | lower));
            live.javaWorld.PredictPlace(px, py + 1, pz, static_cast<uint16_t>((block << 4) | 8));
            if (!creative)
                live.javaInventory.AdjustHeldCount(-1, offhand);
            return true;
        }
        case 355:
            return true; // ItemBed: isRemote returns true
        case 323:        // ItemSign
            if (face == 0 || !MaterialSolid(cid) || !mayEdit(ox, oy, oz, face))
                return false;
            return CanPlaceAt(63, ox, oy, oz, face, get) && MaterialReplaceable(BlockId(get(ox, oy, oz)));
        case 397: { // ItemSkull
            if (face == 0)
                return false;
            int px = x, py = y, pz = z;
            if (!Replaceable(clicked, RawAt(live, x, y - 1, z))) {
                if (!MaterialSolid(cid))
                    return false;
                px = ox;
                py = oy;
                pz = oz;
            }
            if (!mayEdit(px, py, pz, face) || !MaterialReplaceable(BlockId(get(px, py, pz))))
                return false;
            if (!creative)
                live.javaInventory.AdjustHeldCount(-1, offhand);
            return true;
        }
        case 295:
        case 361:
        case 362:
        case 391:
        case 392:
        case 372: { // ItemSeeds / ItemSeedFood
            const int soil = id == 372 ? 88 : 60;
            if (face != 1 || !mayEdit(ox, oy, oz, face) || cid != soil || RawAt(live, x, y + 1, z) != 0)
                return false;
            const int crop = id == 295   ? 59
                             : id == 361 ? 104
                             : id == 362 ? 105
                             : id == 391 ? 141
                             : id == 392 ? 142
                                         : 115;
            place(x, y + 1, z, static_cast<uint16_t>(crop << 4), {});
            return true;
        }
        case 290:
        case 291:
        case 292:
        case 293:
        case 294: { // ItemHoe
            if (!mayEdit(ox, oy, oz, face) || face == 0 || RawAt(live, x, y + 1, z) != 0)
                return false;
            const int m = BlockMeta(clicked);
            if (cid == 2 || (cid == 3 && m == 0)) {
                live.javaWorld.PredictPlace(x, y, z, static_cast<uint16_t>(60 << 4));
                return true;
            }
            if (cid == 3 && m == 1) {
                live.javaWorld.PredictPlace(x, y, z, static_cast<uint16_t>(3 << 4));
                return true;
            }
            return false;
        }
        case 351: {
            if (!mayEdit(ox, oy, oz, face))
                return false;
            if (held.damage == 15) { // ItemDye.applyBonemeal: IGrowable.canGrow on the client
                const int m = BlockMeta(clicked);
                return cid == 2 || cid == 6 || cid == 39 || cid == 40 || (cid == 31 && m != 0) ||
                       (cid == 175 && (m & 8) == 0 && (m & 7) != 2 && (m & 7) != 3) ||
                       ((cid == 59 || cid == 141 || cid == 142 || cid == 104 || cid == 105) && m < 7) ||
                       (cid == 127 && (m >> 2) < 2);
            }
            if (held.damage == 3 && cid == 17 && (BlockMeta(clicked) & 3) == 3) { // cocoa on jungle logs
                if (face < 2)
                    return false;
                if (RawAt(live, ox, oy, oz) == 0) {
                    static constexpr int kCocoaFacing[6] = {0, 0, 0,
                                                            2, 3, 1}; // facing of the log seen from the pod
                    place(ox, oy, oz, static_cast<uint16_t>((127 << 4) | kCocoaFacing[face]), {});
                }
                return true;
            }
            return false;
        }
        case 259: // ItemFlintAndSteel
            if (!mayEdit(ox, oy, oz, face))
                return false;
            if (RawAt(live, ox, oy, oz) == 0)
                live.javaWorld.PredictPlace(ox, oy, oz, static_cast<uint16_t>(51 << 4));
            return true;
        case 385:
        case 383:
        case 401:
            return true; // fire charge, spawn egg, firework (client)
        case 328:
        case 342:
        case 343:
        case 407:
        case 408:
        case 422: // ItemMinecart on rails
            if (cid == 27 || cid == 28 || cid == 66 || cid == 157) {
                if (!creative)
                    live.javaInventory.AdjustHeldCount(-1, offhand);
                return true;
            }
            return false;
        case 416: { // ItemArmorStand
            if (face == 0)
                return false;
            int px = x, py = y, pz = z;
            if (!Replaceable(clicked, RawAt(live, x, y - 1, z))) {
                px = ox;
                py = oy;
                pz = oz;
            }
            if (!mayEdit(px, py, pz, face))
                return false;
            const auto blocked = [&](uint16_t r) {
                return r != 0 && !Replaceable(r);
            };
            if (blocked(get(px, py, pz)) || blocked(get(px, py + 1, pz)))
                return false;
            if (!clear(px, py, pz, BoxY{0, 0, 0, 1, 2, 1}, true))
                return false; // getEntitiesWithinAABBExcludingEntity
            if (!creative)
                live.javaInventory.AdjustHeldCount(-1, offhand);
            return true;
        }
        case 321:
        case 389:
            return face >= 2 && mayEdit(ox, oy, oz, face); // ItemHangingEntity
        case 420:
            return interact::Fence(cid); // ItemLead on any BlockFence
        case 381:
            return mayEdit(ox, oy, oz, face) && cid == 120 && (BlockMeta(clicked) & 4) == 0;
        default:
            if (id >= 2256 && id <= 2267)
                return cid == 84 && (BlockMeta(clicked) & 1) == 0; // ItemRecord
            return false;
        }
    }

    // PlayerControllerMP.onPlayerRightClick.
    bool Player::JavaRightClickBlock(GameSession& live, const java::Slot& held, int x, int y, int z, int face,
                                     float hx, float hy, float hz, bool offhand) {
        if (!BorderContains(live, x, z))
            return false;
        const int type = live.GameType();
        const bool spectator = type == 6, allowEdit = type == 0 || type == 1;
        bool activated = false;
        if (!spectator) {
            const uint16_t raw = RawAt(live, x, y, z);
            BlockEntity be;
            const bool tile = live.BlockEntities().Get(x, y, z, be);
            bool potEmpty = true;
            if (tile) { // TileEntityFlowerPot.getFlowerPotItem
                json::Value nbt;
                std::string error;
                if (json::Value::Parse(be.nbt, nbt, error))
                    if (const auto* item = nbt.Find("Item"))
                        potEmpty =
                            (item->IsString() && (item->string.empty() || item->string == "minecraft:air")) ||
                            (item->IsNumber() && item->number == 0);
            }
            const bool bothHands = live.IsJava1122() || live.ServerProtocol() == 763;
            const bool emptyHands = bothHands ? java::Empty(live.javaInventory.HeldStack()) &&
                                                    java::Empty(live.javaInventory.PlayerStack(45))
                                              : java::Empty(held);
            const bool shulkerBox = live.IsJava1122() && BlockId(raw) >= 219 && BlockId(raw) <= 234;
            if ((!player.Sneaking() || emptyHands) &&
                (shulkerBox ||
                 BlockActivates(raw, held.id, held.damage, allowEdit, type == 1, tile, potEmpty))) {
                activated = true;
                if (BlockId(raw) == 137)
                    live.javaScreens.OpenCommandBlock(x, y, z); // CommandBlockLogic.tryOpenEditCommandBlock
            }
            const bool modernSlab = live.ServerProtocol() == 763 && !SlabItemName(held).empty();
            if (!activated && !modernSlab && !java::Empty(held) && ItemBlockOf(held.id, live.IsJava1122()) &&
                !JavaCanPlaceItemBlock(live, held, x, y, z, face))
                return false;
        }
        if (!live.javaPlayer.SendBlockPlacement(x, y, z, face, hx, hy, hz, offhand))
            return false;
        if (!activated && !spectator) {
            if (java::Empty(held))
                return false;
            if (live.ServerProtocol() == 763 && java::v763::SlotName(held) == "minecraft:brush" &&
                allowEdit && !live.ItemUseOnCooldown("minecraft:brush")) {
                BeginJavaUse1201(live, offhand);
                return true;
            }

            return JavaItemOnUse(live, held, x, y, z, face, hx, hy, hz, offhand);
        }
        return true;
    }

    void Player::BeginJavaUse1201(GameSession& live, bool offhand) {
        offhandUse = offhand;
        live.SetUseOffhand(offhand);
        const auto& hud =
            offhand ? hudState.offhand : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
        BeginHeldItemUse(hud, live);
    }

    // PlayerControllerMP.sendUseItem with Item.onItemRightClick on the client.
    bool Player::JavaUseHeld1201(GameSession& live, const java::Slot& held, bool offhand) {
        const auto& state = player.State();
        const java::PositionLook pose{{state.x, state.y, state.z}, player.JavaYaw(), player.JavaPitch()};
        if (!live.javaPlayer.SendUseItem(offhand, pose))
            return false;

        const auto name = java::v763::SlotName(held);
        if (live.ItemUseOnCooldown(name))
            return false;

        java::v763::UseContext context;
        const auto vitals = live.GetVitals();
        if (vitals.known)
            context.hunger = static_cast<int>(vitals.hunger);

        context.invulnerable = live.javaPlayer.Invulnerable();
        context.creative = live.GameType() == 1;
        context.gliding = state.gliding;
        if (name == "minecraft:trident")
            context.wet = state.inWater || RainingOnPlayer(live);

        if (name == "minecraft:bow" || name == "minecraft:crossbow") {
            for (int index = 9; index <= 45; ++index) {
                const auto stack = live.javaInventory.PlayerStack(index);
                if (java::Empty(stack))
                    continue;

                const auto ammo = java::v763::SlotName(stack);
                if (ammo == "minecraft:arrow" || ammo == "minecraft:spectral_arrow" ||
                    ammo == "minecraft:tipped_arrow") {
                    context.arrows = true;
                    break;
                }
            }

            const auto otherHand =
                offhand ? live.javaInventory.HeldStack() : live.javaInventory.PlayerStack(45);
            context.heldRocket =
                !java::Empty(otherHand) && java::v763::SlotName(otherHand) == "minecraft:firework_rocket";
        }

        using java::v763::UseResult;
        const auto details = java::v763::DescribeItem(held);
        const auto action = java::v763::UseInAir(name, details, context);
        switch (action) {
        case UseResult::Pass:
            return false;

        case UseResult::Start: {
            if (name == "minecraft:goat_horn") {
                const int variant = live.javaPlayer.HornInstrument(details.instrument);
                if (variant < 0)
                    return false;

                live.javaPlayer.SetItemCooldown(name, java::v763::UseDuration(name, {}));
                sounds.PlayNamed("item.goat_horn.sound." + std::to_string(variant),
                                 {state.x, state.y, state.z}, 16.0f, 1.0f);
            }

            BeginJavaUse1201(live, offhand);
            return true;
        }

        case UseResult::Throw:
            if (!context.creative)
                live.javaInventory.AdjustHeldCount(-1, offhand);

            [[fallthrough]];

        case UseResult::Swing:
            if (name == "minecraft:writable_book" && !offhand)
                live.OpenHeldBook();

            JavaSwing(live, offhand);
            return true;

        case UseResult::Consume:
            return true;
        }

        return false;
    }

    bool Player::JavaUseHeld(GameSession& live, const java::Slot& held, bool offhand) {
        if (live.GameType() == 6)
            return false;
        if (live.ServerProtocol() == 763)
            return JavaUseHeld1201(live, held, offhand);

        const bool modern = live.IsJava1122();
        const auto& hud =
            offhand ? hudState.offhand : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];

        if (!live.javaPlayer.SendUseItem(offhand))
            return false;
        if (live.IsJava1122() && live.ItemUseOnCooldown(hud.name))
            return false;
        const bool creative = live.GameType() == 1;
        bool arrow = false;
        for (int i = 9; i < (modern ? 46 : 45) && !arrow; ++i) {
            const int id = live.javaInventory.PlayerStack(i).id;
            arrow = id == 262 || (modern && (id == 439 || id == 440));
        }
        const auto vitals = live.GetVitals();
        const int hunger = vitals.known ? static_cast<int>(vitals.hunger) : 20;
        const bool starts =
            modern
                ? physics::java1122::StartsUsing(held.id, hunger, live.javaPlayer.Invulnerable(), creative,
                                                 arrow)
                : StartsUsing(held.id, held.damage, hunger, live.javaPlayer.Invulnerable(), creative, arrow);
        if (starts) {
            offhandUse = offhand;
            live.SetUseOffhand(offhand);
            BeginHeldItemUse(hud, live);
        }
        if (modern ? physics::java1122::ThrowsOnClient(held.id, creative)
                   : ThrowsOnClient(held.id, held.damage, creative))
            live.javaInventory.AdjustHeldCount(-1, offhand);
        if (held.id == 346)
            JavaSwing(live, offhand); // ItemFishingRod.onItemRightClick swings after casting or reeling.
        if (held.id == 386 && !offhand)
            live.OpenHeldBook(); // ItemWritableBook: EntityPlayerSP.displayGUIBook
        return !modern || starts || physics::java1122::AirUseSucceeds(held.id, live.Player().ServerGliding());
    }

    // Minecraft.rightClickMouse.
    void Player::JavaRightClickMouse(GameSession& live) {
        if (javaCtl.hitting)
            return;
        javaCtl.rightClickDelay = 4;
        const bool modern = live.IsJava1122() || live.ServerProtocol() == 763;
        for (int hand = 0; hand < (modern ? 2 : 1); ++hand) {
            const bool offhand = hand != 0;
            bool useItem = true;
            const java::Slot held =
                offhand ? live.javaInventory.PlayerStack(45) : live.javaInventory.HeldStack();
            const int type = live.GameType();
            if (aimHit.kind == AimHit::Kind::Entity) {
                entity::Entity target;
                if (live.Entities().Find(aimHit.entity, target) &&
                    !dispatchModInteract(abi::InteractKind::InteractEntity, 0, 0, 0, 0, aimHit.entity)) {
                    live.javaPlayer.SendInteractAt(
                        aimHit.entity, static_cast<float>(aimHit.point.x - target.pos.x),
                        static_cast<float>(aimHit.point.y - target.pos.y),
                        static_cast<float>(aimHit.point.z - target.pos.z), offhand);
                    // EntityArmorStand.interactAt succeeds on the client unless it is a marker.
                    if (type != 6 && target.type == "minecraft:armor_stand" && target.boxWidth > 0.0f) {
                        useItem = false;
                    } else {
                        live.javaPlayer.SendInteract(aimHit.entity, offhand);
                        if (type == 1 && target.type == "minecraft:minecart" && target.variant == 6)
                            live.javaScreens.OpenCommandMinecart(
                                aimHit.entity); // EntityMinecartCommandBlock.interactFirst
                        const auto& hud = offhand ? hudState.offhand
                                                  : hudState.hotbar[std::clamp(hudState.selectedSlot, 0, 8)];
                        if (type != 6 &&
                            InteractSucceeds(target.type, target.isPlayer,
                                             (target.flags & entity::flag::Baby) != 0, player.Sneaking(),
                                             target.variant, held.id, !hud.customName.empty(), false))
                            useItem = false;
                    }
                }
            } else if (aimHit.kind == AimHit::Kind::Block) {
                const int x = aimHit.bx, y = aimHit.by, z = aimHit.bz, face = std::clamp(aimHit.face, 0, 5);
                if (RawAt(live, x, y, z) != 0 &&
                    !dispatchModInteract(abi::InteractKind::UseOnBlock, x, y, z, face, 0)) {
                    const float hx = static_cast<float>(aimHit.point.x - x),
                                hy = static_cast<float>(aimHit.point.y - y),
                                hz = static_cast<float>(aimHit.point.z - z);
                    if (JavaRightClickBlock(live, held, x, y, z, face, hx, hy, hz, offhand)) {
                        useItem = false;
                        if (live.ServerProtocol() != 763 || !usingItem || useItemName != "minecraft:brush")
                            JavaSwing(live, offhand);
                    }
                    if (!modern && java::Empty(held))
                        return;
                }
            }
            if (!useItem)
                return;
            const java::Slot current =
                offhand ? live.javaInventory.PlayerStack(45) : live.javaInventory.HeldStack();
            if (!java::Empty(current) && !dispatchModInteract(abi::InteractKind::UseItem, 0, 0, 0, 0, 0) &&
                JavaUseHeld(live, current, offhand))
                return;
        }
    }

}
