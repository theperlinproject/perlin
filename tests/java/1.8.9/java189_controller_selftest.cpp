// Java 1.8.9 client-behaviour fixtures: movement packet selection, Container.slotClick,
// PlayerControllerMP predictions, SRV answers and lenient decoding of server packets.
#include "network/java/JavaChat.hpp"
#include "network/java/JavaInventory.hpp"
#include "network/java/JavaMovement.hpp"
#include "network/java/JavaPlayState.hpp"
#include "network/java/JavaSrv.hpp"
#include "network/java/JavaTeams.hpp"
#include "network/java/JavaWorldEvents.hpp"
#include "world/movement/java/1.8.9/Interaction.hpp"
#include <cstdlib>
#include <iostream>
#include <map>

using namespace perlin::java;
namespace rules = perlin::physics::java189::interact;
static int checks = 0;
static void Check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        std::cerr << "check failed: " << what << '\n';
        std::exit(1);
    }
}
static Slot Item(int id, int count, int damage = 0) {
    return MakeStack(id, count, damage);
}

static void Movement() {
    MovementEncoder e;
    PositionLook p{{10.5, 64, -3.25}, 0, 0, 0};
    Writer w;
    // A new EntityPlayerSP reports from (0, 0, 0) with zero rotation.
    Check(e.Encode(p, false, w) == 0x04 && w.bytes.size() == 25,
          "first tick sends position only when rotation is zero");
    w = {};
    p.yaw = 90;
    Check(e.Encode(p, false, w) == 0x05 && w.bytes.size() == 9, "rotation only");
    w = {};
    Check(e.Encode(p, true, w) == 0x03 && w.bytes.size() == 1, "ground only");
    // Sub-threshold movement is not reported and does not move the reference point.
    p.position[0] += 0.02;
    w = {};
    Check(e.Encode(p, true, w) == 0x03, "0.02 block move below 9e-4");
    p.position[0] += 0.02;
    w = {};
    Check(e.Encode(p, true, w) == 0x04, "accumulated 0.04 block move reported");
    for (int i = 0; i < 20; ++i) {
        w = {};
        Check(e.Encode(p, true, w) == 0x03, "stationary tick");
    }
    w = {};
    Check(e.Encode(p, true, w) == 0x04, "position resent after 20 stationary ticks");
    // S08 does not touch the reported values: the next tick reports the new position.
    p.position = {500.5, 70, 500.5};
    p.yaw = 90;
    w = {};
    Check(e.Encode(p, false, w) == 0x04, "post-teleport tick reports position");
    Writer steer;
    WriteSteer(steer, 0.98f, -0.294f, true, true);
    Reader sr{steer.bytes};
    Check(sr.F32() == 0.98f && sr.F32() == -0.294f && sr.U8() == 3 && !sr.Remaining(), "C0C layout");
    Writer look;
    WriteLook(look, -720.25f, 12.5f, false);
    Reader lr{look.bytes};
    Check(lr.F32() == -720.25f && lr.F32() == 12.5f && lr.U8() == 0, "C05 keeps unwrapped yaw");
}

static void Containers() {
    { // Shift-clicking the 2x2 crafting result repeats until a matrix slot empties.
        perlin::java::Inventory inv;
        for (int i = 1; i <= 4; ++i)
            inv.player[i] = Item(5, 2);
        inv.player[0] = Item(58, 1);
        const Slot r = inv.Click(0, 0, 1);
        Check(r.id == 58 && r.count == 1, "shift craft returns the first result");
        Check(inv.player[44].id == 58 && inv.player[44].count == 2,
              "two crafting tables in the last hotbar slot");
        for (int i = 0; i <= 4; ++i)
            Check(Empty(inv.player[i]), "matrix and result consumed");
    }
    { // InventoryCraftResult gives the whole stack even on a right click.
        perlin::java::Inventory inv;
        inv.player[1] = Item(5, 2);
        inv.player[3] = Item(5, 2);
        inv.player[0] = Item(280, 4);
        const Slot r = inv.Click(0, 1, 0);
        Check(r.count == 4 && inv.cursor.id == 280 && inv.cursor.count == 4,
              "right click takes the whole result");
        Check(inv.player[1].count == 1 && inv.player[3].count == 1 && inv.player[0].count == 4,
              "result recomputed");
        inv.Click(0, 0, 0);
        Check(inv.cursor.count == 8 && Empty(inv.player[1]) && Empty(inv.player[0]),
              "result merges into cursor");
    }
    { // Number key on a chest slot with an occupied hotbar slot (1.8.9 mode 2).
        perlin::java::Inventory inv;
        inv.player[36] = Item(1, 10);
        inv.Open(3, *DescribeWindow("minecraft:chest", 27));
        inv.container[0] = Item(264, 1);
        const Slot r = inv.Click(0, 0, 2);
        Check(Empty(r), "mode 2 returns no stack");
        Check(Empty(inv.container[0]) && inv.player[36].id == 264 && inv.player[37].id == 1 &&
                  inv.player[37].count == 10,
              "old hotbar item goes to the first empty inventory slot");
        Check(inv.action == 0 && inv.Size() == 63, "new window starts its own transaction counter");
    }
    { // Double click collects matching stacks, skipping full ones on the first pass.
        perlin::java::Inventory inv;
        inv.cursor = Item(1, 10);
        inv.player[9] = Item(1, 20);
        inv.player[10] = Item(1, 64);
        inv.player[36] = Item(1, 5);
        inv.Click(11, 0, 6);
        Check(inv.cursor.count == 64 && Empty(inv.player[9]) && Empty(inv.player[36]) &&
                  inv.player[10].count == 35,
              "PICKUP_ALL order and passes");
    }
    { // ContainerFurnace.transferStackInSlot.
        perlin::java::Inventory inv;
        inv.Open(4, *DescribeWindow("minecraft:furnace", 3));
        inv.player[36] = Item(15, 3);
        inv.player[37] = Item(263, 5);
        inv.player[38] = Item(3, 7);
        inv.player[39] = Item(280, 2);
        inv.Click(30, 0, 1);
        inv.Click(31, 0, 1);
        inv.Click(32, 0, 1);
        Check(inv.container[0].id == 15 && inv.container[1].id == 263, "ore to input, coal to fuel");
        Check(inv.player[9].id == 3 && inv.player[9].count == 7,
              "other hotbar items go to the main inventory");
        const Slot stick = inv.Click(33, 0, 1);
        Check(Empty(stick) && inv.player[39].id == 280, "fuel with an occupied fuel slot does not move");
        inv.player[40] = Item(14, 1);
        Check(Empty(inv.Click(34, 0, 1)) && inv.player[40].id == 14,
              "smeltable with an occupied input does not move");
        inv.player[41] = Item(325, 1);
        inv.cursor = inv.player[41];
        inv.player[41] = {};
        inv.container[1] = {};
        inv.Click(1, 0, 0);
        Check(inv.container[1].id == 325, "an empty bucket fits the fuel slot");
    }
    { // Brewing and enchanting shift-click targets.
        perlin::java::Inventory inv;
        inv.Open(5, *DescribeWindow("minecraft:brewing_stand", 4));
        inv.player[36] = Item(373, 1, 16);
        inv.player[37] = Item(372, 4);
        inv.Click(31, 0, 1);
        inv.Click(32, 0, 1);
        Check(inv.container[0].id == 373 && inv.container[3].id == 372,
              "potion to bottle slot, wart to ingredient");
        inv.Open(6, *DescribeWindow("minecraft:enchanting_table", 2));
        inv.player[36] = Item(351, 10, 4);
        inv.player[37] = Item(276, 1);
        inv.Click(29, 0, 1);
        inv.Click(30, 0, 1);
        Check(inv.container[1].count == 10 && inv.container[0].id == 276 && Empty(inv.player[37]),
              "lapis and item slots");
    }
    { // Armor: only ItemArmor is shift-equipped, pumpkins can still be placed by hand.
        perlin::java::Inventory inv;
        inv.player[9] = Item(86, 1);
        inv.Click(9, 0, 1);
        Check(inv.player[36].id == 86 && Empty(inv.player[5]), "pumpkin shift-click goes to the hotbar");
        inv.Click(36, 0, 0);
        inv.Click(5, 0, 0);
        Check(inv.player[5].id == 86 && Empty(inv.cursor), "pumpkin fits the helmet slot");
        inv.player[10] = Item(310, 1);
        inv.Click(10, 0, 1);
        Check(inv.player[36].id == 310 && inv.player[5].id == 86,
              "helmet with an occupied head slot goes to the hotbar");
    }
    { // Drag splitting: even split floors, right drag places one each.
        perlin::java::Inventory inv;
        inv.cursor = Item(1, 10);
        inv.Click(-999, 0, 5);
        inv.Click(9, 1, 5);
        inv.Click(10, 1, 5);
        inv.Click(11, 1, 5);
        inv.Click(-999, 2, 5);
        Check(inv.player[9].count == 3 && inv.player[11].count == 3 && inv.cursor.count == 1,
              "even split remainder");
        inv.cursor = Item(1, 10);
        inv.Click(-999, 4, 5);
        inv.Click(12, 5, 5);
        inv.Click(13, 5, 5);
        inv.Click(-999, 6, 5);
        Check(inv.player[12].count == 1 && inv.player[13].count == 1 && inv.cursor.count == 8, "right drag");
        inv.Click(-999, 8, 5);
        inv.Click(14, 9, 5);
        inv.Click(-999, 10, 5);
        Check(Empty(inv.player[14]) && inv.cursor.count == 8, "creative drag needs creative mode");
        inv.Click(-999, 8, 5, true);
        inv.Click(14, 9, 5, true);
        inv.Click(-999, 10, 5, true);
        Check(inv.player[14].count == 64 && Empty(inv.cursor),
              "creative drag places full stacks and the remainder goes negative");
    }
    { // Throwing and the clicked-stack value.
        perlin::java::Inventory inv;
        inv.player[20] = Item(4, 5);
        Check(Empty(inv.Click(20, 0, 4)) && inv.player[20].count == 4, "Q drops one");
        inv.Click(20, 1, 4);
        Check(Empty(inv.player[20]), "ctrl-Q drops the stack");
        inv.player[21] = Item(4, 3);
        const Slot before = inv.Click(21, 0, 0);
        Check(before.count == 3 && Empty(inv.player[21]) && inv.cursor.count == 3,
              "pickup returns the stack before");
    }
    { // A player container keeps counting across opened windows.
        perlin::java::Inventory inv;
        inv.action = 7;
        inv.Open(9, *DescribeWindow("minecraft:hopper", 5));
        inv.action = 2;
        inv.Close();
        Check(inv.action == 7, "closing a window restores the player container counter");
        inv.ResetPlayer();
        Check(inv.action == 0 && Empty(inv.player[36]),
              "a new player entity resets the counter and inventory");
        Check(!DescribeWindow("minecraft:unknown", 0) &&
                  DescribeWindow("minecraft:unknown", 9)->kind == WindowKind::Chest,
              "unknown typed windows with slots open as chests");
    }
}

static void Srv() {
    Writer m;
    m.U16(0x1234);
    m.U16(0x8180);
    m.U16(1);
    m.U16(1);
    m.U16(0);
    m.U16(0);
    for (std::string_view label : {"_minecraft", "_tcp", "example", "com"}) {
        m.U8(static_cast<uint8_t>(label.size()));
        for (char c : label)
            m.U8(static_cast<uint8_t>(c));
    }
    m.U8(0);
    m.U16(33);
    m.U16(1);
    m.U16(0xc00c);
    m.U16(33);
    m.U16(1);
    m.U32(300);
    m.U16(2 + 2 + 2 + 3 + 2);
    m.U16(0);
    m.U16(5);
    m.U16(25570);
    m.U8(2);
    m.U8('m');
    m.U8('c');
    m.U16(0xc000 | 28);
    const auto srv = ParseSrvAnswer(m.bytes);
    Check(srv && srv->first == "mc.example.com" && srv->second == 25570, "SRV target with a compressed name");
    m.bytes.resize(m.bytes.size() - 3);
    Check(!ParseSrvAnswer(m.bytes), "truncated SRV answer");
}

static void Predictions() {
    using namespace rules;
    Check(BlockActivates(54 << 4, 0, 0, true, false) && BlockActivates(71 << 4, 0, 0, true, false),
          "chest and iron door");
    Check(BlockActivates(85 << 4, 1, 0, true, false), "fences accept every right click on the client");
    Check(!BlockActivates(84 << 4, 0, 0, true, false) && BlockActivates((84 << 4) | 1, 0, 0, true, false),
          "jukebox");
    Check(!BlockActivates(1 << 4, 0, 0, true, false) && !BlockActivates(73 << 4, 0, 0, true, false),
          "stone and redstone ore");
    Check(BlockActivates(46 << 4, 259, 0, true, false) && !BlockActivates(46 << 4, 1, 0, true, false),
          "TNT and flint");
    Check(!BlockActivates(93 << 4, 0, 0, false, false), "adventure players cannot change repeaters");
    Check(StartsUsing(276, 0, 20, false, false, false) && !StartsUsing(261, 0, 20, false, false, false) &&
              StartsUsing(261, 0, 20, true, true, false),
          "sword, bow without arrows, creative bow");
    Check(!StartsUsing(297, 0, 20, false, false, false) && StartsUsing(297, 0, 19, false, false, false) &&
              StartsUsing(322, 0, 20, false, false, false) && !StartsUsing(297, 0, 10, true, true, false),
          "food needs hunger, golden apples do not, creative cannot eat");
    Check(!StartsUsing(373, 16385, 20, false, false, false) &&
              StartsUsing(373, 8193, 20, false, false, false),
          "potions");
    Check(PlacedState(53, 0, 1, 0.f, 0.f) == ((53 << 4) | 2) &&
              PlacedState(53, 0, 2, 0.7f, 90.f) == ((53 << 4) | 1 | 4),
          "stairs facing and half");
    Check(PlacedState(44, 3, 1, 0.f, 0.f) == ((44 << 4) | 3) &&
              PlacedState(44, 3, 4, 0.6f, 0.f) == ((44 << 4) | 11),
          "slab halves");
    Check(PlacedState(17, 2, 5, 0.f, 0.f) == ((17 << 4) | 6) &&
              PlacedState(35, 14, 1, 0.f, 0.f) == ((35 << 4) | 14),
          "log axis and wool colour");
    const auto air = [](int, int, int) -> uint16_t {
        return 0;
    };
    const auto stone = [](int, int y, int) -> uint16_t {
        return y == 63 ? 1 << 4 : 0;
    };
    const auto dirt = [](int, int y, int) -> uint16_t {
        return y == 63 ? 3 << 4 : 0;
    };
    Check(!CanPlaceAt(50, 0, 64, 0, 1, air) && CanPlaceAt(50, 0, 64, 0, 1, stone), "torch support");
    Check(!CanPlaceAt(38, 0, 64, 0, 1, stone) && CanPlaceAt(38, 0, 64, 0, 1, dirt), "flower soil");
    Check(Replaceable(31 << 4) && !Replaceable(38 << 4) && Replaceable(78 << 4) &&
              !Replaceable((78 << 4) | 1),
          "tall grass and one snow layer are replaceable");
    Check(InteractSucceeds("minecraft:villager", false, false, false, 0, 0, false, false) &&
              !InteractSucceeds("minecraft:villager", false, false, true, 0, 0, false, false),
          "villager trades unless sneaking");
    Check(!InteractSucceeds("minecraft:player", true, false, false, 0, 276, false, false),
          "players never consume the click");
    Check(InteractSucceeds("minecraft:cow", false, false, false, 0, 325, false, false), "milking");
    Check(AttackKnocksBack("minecraft:zombie", true) && !AttackKnocksBack("minecraft:zombie", false),
          "player targets");
}

static void Text() {
    Check(Utf16Length("a\xc3\xa9\xf0\x9f\x98\x80") == 4, "UTF-16 length");
    Check(LooseUuid("069a79f4-44e9-4726-a5be-fca90e38aaf5") &&
              !LooseUuid("069a79f444e94726a5befca90e38aaf5") && !LooseUuid("zz-1-1-1-1"),
          "UUID.fromString shapes");
    Check(*OutgoingChat("  hi\xc2\xa7"
                        "cthere\x01  ") == "hicthere",
          "chat strips illegal characters and trims");
    Check(OutgoingChat(std::string(150, 'a'))->size() == 100 && !OutgoingChat("   "),
          "chat is cut to 100 units");
    Check(OutgoingChat(std::string(60, 'a') + std::string(30, '\xf0'))->size() <= 400, "multi-byte limit");
}

static void Lenient() {
    TeamBook book;
    TeamUpdate create;
    create.id = "t";
    create.mode = 0;
    create.prefix = "[A]";
    create.members = {"x"};
    book.Apply(create);
    TeamUpdate again = create;
    again.prefix = "[B]";
    again.members = {"y"};
    book.Apply(again);
    Check(book.Format("x") == "[A]x" && !book.Find("y"), "creating an existing team changes nothing");
    TeamUpdate update;
    update.id = "missing";
    update.mode = 2;
    book.Apply(update);
    Check(!book.teams.contains("missing"), "updating a missing team changes nothing");
    TeamUpdate add;
    add.id = "t";
    add.mode = 3;
    add.members = {"y", "z"};
    book.Apply(add);
    TeamUpdate remove;
    remove.id = "t";
    remove.mode = 4;
    remove.members = {"y", "nobody", "z"};
    book.Apply(remove);
    Check(!book.Find("y") && book.Find("z"), "removal stops at a player not on the team");

    PluginState plugins;
    std::string channels = "fabric-screen-handler-api-v1:open_screen";
    channels.push_back('\0');
    channels += "bungeecord:main";
    Bytes raw(channels.begin(), channels.end());
    Reader reg{raw};
    Check(plugins.Read("REGISTER", reg) && plugins.channels.size() == 2,
          "long channel names do not fail REGISTER");
    Bytes junk = {0xff, 0xff, 0xff};
    Reader brand{junk};
    Check(plugins.Read("MC|Brand", brand) && !brand.Remaining(), "an unreadable brand is consumed");

    WorldBorder border;
    Writer w;
    w.Var(3);
    w.F64(9e9);
    w.F64(-9e9);
    w.F64(1e12);
    w.F64(-5);
    w.U8(0);
    w.Var(0);
    w.Var(0x7fffffff);
    w.Var(5);
    Reader r{w.bytes};
    Check(border.Read(r, WorldBorder::Clock::time_point{}) && border.x == 3.0e7 && border.limit == 1,
          "border clamps values");

    Writer particle;
    particle.U32(77);
    particle.U8(0);
    for (int i = 0; i < 7; ++i)
        particle.F32(0);
    particle.U32(0);
    Reader pr{particle.bytes};
    ParticleBurst burst;
    Check(ReadParticleBurst(pr, burst) && burst.id == 35, "unknown particle ids are barriers");
}

int main() {
    Movement();
    Containers();
    Srv();
    Predictions();
    Text();
    Lenient();
    std::cout << checks << " Java 1.8.9 controller, container, SRV and lenient decoding checks passed\n";
}
