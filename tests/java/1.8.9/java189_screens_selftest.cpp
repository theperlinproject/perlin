// Java 1.8.9 screens the client drives itself: NBT and book payloads, anvil names, beacon
// buttons, villager trades, enchanting checks, the creative lists, and the placement and
// activation rules of PlayerControllerMP.onPlayerRightClick.
#include "network/java/1.8.9/JavaCreative189.hpp"
#include "network/java/JavaWindows.hpp"
#include "world/movement/java/1.8.9/Interaction.hpp"
#include "client/systems/text/JavaFont189.hpp"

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

static void NbtAndBooks() {
    Nbt tag = Nbt::MakeCompound();
    Nbt pages = Nbt::MakeList(Nbt::String);
    pages.list.push_back(Nbt::MakeString("hello"));
    pages.list.push_back(Nbt::MakeString("caf\xC3\xA9 \xF0\x9F\x98\x80"));
    tag.Set("pages", pages);
    tag.Set("generation", [] {
        Nbt n;
        n.type = Nbt::Int;
        n.i = 1;
        return n;
    }());
    const Slot book = EncodeSlot(386, 1, 0, &tag);
    const auto back = SlotNbt(book);
    Check(back && *back == tag, "NBT round trip through a slot");
    Check(ToModifiedUtf8(std::string("\0", 1)) == std::vector<uint8_t>({0xC0, 0x80}), "modified UTF-8 null");
    Check(ToModifiedUtf8("\xF0\x9F\x98\x80").size() == 6,
          "supplementary characters are two 3-byte surrogates");
    Check(FromModifiedUtf8(ToModifiedUtf8("\xF0\x9F\x98\x80")) == "\xF0\x9F\x98\x80",
          "surrogates decode back");

    BookState b = ReadBook(book);
    Check(b.editable && b.pages.size() == 2 && b.pages[0] == "hello", "writable book pages");
    Check(!BookPayload(b, false, "Steve"), "an unmodified book sends nothing");
    b.pages = {"one", "", ""};
    b.modified = true;
    auto edit = BookPayload(b, false, "Steve");
    Check(edit && edit->first == "MC|BEdit", "edit channel");
    Slot sent;
    Reader in{edit->second};
    Check(ReadSlot(in, sent) && sent.id == 386, "edited book stays writable");
    auto sentTag = SlotNbt(sent);
    Check(sentTag && sentTag->Find("pages")->list.size() == 1, "trailing empty pages are dropped");
    Check(sentTag->Find("generation") != nullptr, "other tags are kept");
    b.title = "  My Book ";
    auto sign = BookPayload(b, true, "Steve");
    Check(sign && sign->first == "MC|BSign", "sign channel");
    Reader in2{sign->second};
    Check(ReadSlot(in2, sent) && sent.id == 387, "signing turns the book into a written book");
    sentTag = SlotNbt(sent);
    Check(sentTag->Find("title")->s == "My Book" && sentTag->Find("author")->s == "Steve",
          "title trimmed, author set");
    Check(sentTag->Find("pages")->list[0].s == "{\"text\":\"one\"}", "signed pages are text components");
    Check(TextComponentJson("a<b\"") == "{\"text\":\"a\\u003cb\\\"\"}", "Gson escapes html characters");
}

static void Anvil() {
    AnvilName a;
    a.shown = a.text = "Diamond Sword";
    Check(AnvilPayloadName(a, true).empty(), "an unchanged name of an unnamed item is sent empty");
    a.text = "Blade";
    Check(AnvilPayloadName(a, true) == "Blade", "a new name is sent");
    a.customName = true;
    a.text = a.shown = "Named";
    Check(AnvilPayloadName(a, true) == "Named", "a custom name is sent as is");
    Check(FilterTyped("a\xC2\xA7"
                      "b\x7f"
                      "c",
                      30) == "abc",
          "section sign and DEL are filtered");
    Check(FilterTyped("abcdef", 3) == "abc", "field length");
}

static void Beacon() {
    auto none = BeaconButtons(0, 0, 0);
    Check(none.size() == 6 && std::ranges::none_of(none,
                                                   [](const BeaconButton& b) {
                                                       return b.enabled;
                                                   }),
          "level 0 disables every power");
    auto full = BeaconButtons(4, 1, 1);
    Check(full.size() == 7, "the primary upgrade button appears with a primary");
    Check(full.back().effect == 1 && full.back().tier == 3 && full.back().selected,
          "primary upgrade selected when secondary == primary");
    Check(full[0].x == 76 - 23 && full[0].y == 22, "first speed button position");
    Check(full[5].x == 167 - 23 && full[5].y == 47, "regeneration button position");
    const auto payload = BeaconPayload(1, 10);
    Check(payload.size() == 8 && payload[3] == 1 && payload[7] == 10, "MC|Beacon is two ints");
}

static void Trades() {
    Writer w;
    w.U8(2);
    WriteSlot(w, MakeStack(388, 1, 0));
    WriteSlot(w, MakeStack(264, 1, 0));
    w.U8(0);
    w.U8(0);
    w.U32(0);
    w.U32(7);
    WriteSlot(w, MakeStack(388, 3, 0));
    WriteSlot(w, MakeStack(276, 1, 0));
    w.U8(1);
    WriteSlot(w, MakeStack(264, 2, 0));
    w.U8(1);
    w.U32(7);
    w.U32(7);
    std::vector<Trade> list;
    Reader in{w.bytes};
    Check(ReadTrades(in, list) && list.size() == 2 && list[1].hasSecond && list[1].Disabled(),
          "MC|TrList recipes");
    int used = -1;
    Slot out = MerchantResult(list, MakeStack(388, 5, 0), {}, 0, used);
    Check(out.id == 264 && used == 0, "first matching recipe sells");
    out = MerchantResult(list, {}, MakeStack(388, 5, 0), 0, used);
    Check(out.id == 264, "an empty first slot takes the second");
    out = MerchantResult(list, MakeStack(388, 5, 0), MakeStack(264, 2, 0), 1, used);
    Check(perlin::java::Empty(out), "a disabled recipe sells nothing");
    Slot a = MakeStack(388, 5, 0), b;
    Check(DoTrade(list[0], a, b) && a.count == 4, "doTrade takes the price");
}

static void Enchanting() {
    Inventory inv;
    inv.Open(3, {WindowKind::Enchanting, 2});
    inv.container[0] = MakeStack(276, 1, 0);
    inv.container[1] = MakeStack(351, 2, 4);
    inv.property[0] = 5;
    inv.property[1] = 20;
    inv.property[2] = 30;
    Check(CanEnchant(inv, 0, 10, false), "level and lapis suffice");
    Check(!CanEnchant(inv, 2, 40, false), "three lapis needed for the third option");
    Check(!CanEnchant(inv, 1, 10, false), "level requirement");
    Check(CanEnchant(inv, 2, 0, true), "creative ignores cost");
    Check(Enchantable(MakeStack(340, 1, 0)) && !Enchantable(MakeStack(340, 2, 0)), "single books only");
    inv.container[0] = MakeStack(1, 1, 0);
    inv.property[4] = 7;
    ClearEnchantOffers(inv);
    Check(inv.property[0] == 0 && inv.property[4] == -1, "offers cleared for an unenchantable item");
}

static void Creative() {
    using namespace creative189;
    Check(kTabs[0].count == 158 && kTabs[11].count == 0, "building blocks and inventory tab sizes");
    Check(kTabs[5].count == 678, "search lists every item");
    Check(kEntries[kTabs[0].first].id == 1 && kEntries[kTabs[0].first].meta == 0, "stone comes first");
    Check(std::string(DisplayName(5, 0)) == "Oak Wood Planks", "1.8.9 display names");
    // ContainerCreative: shift on a hotbar slot deletes it, drags only reach the hotbar.
    Inventory menu;
    menu.Open(255, {WindowKind::Creative, 45});
    menu.player[36] = MakeStack(1, 64, 0);
    menu.Click(45 + 27, 0, 1, true);
    Check(perlin::java::Empty(menu.player[36]), "shift click deletes a hotbar stack");
    menu.cursor = MakeStack(4, 10, 0);
    menu.Click(-999, 0, 5, true);
    menu.Click(3, 1, 5, true);
    menu.Click(45 + 27, 1, 5, true);
    menu.Click(45 + 28, 1, 5, true);
    menu.Click(-999, 2, 5, true);
    Check(perlin::java::Empty(menu.container[3]) && menu.player[36].count == 5 && menu.player[37].count == 5,
          "drags skip tab slots");
}

static void Placement() {
    std::map<std::tuple<int, int, int>, uint16_t> world;
    const auto get = [&](int x, int y, int z) {
        auto it = world.find({x, y, z});
        return it == world.end() ? uint16_t(0) : it->second;
    };
    const auto set = [&](int x, int y, int z, int id, int meta = 0) {
        world[{x, y, z}] = static_cast<uint16_t>(id << 4 | meta);
    };
    set(0, 63, 0, 2);
    Check(!rules::CanPlaceAt(32, 0, 64, 0, 1, get), "dead bushes need sand, clay or dirt");
    set(0, 63, 0, 12);
    Check(rules::CanPlaceAt(32, 0, 64, 0, 1, get), "dead bush on sand");
    Check(!rules::CanPlaceAt(83, 0, 64, 0, 1, get), "reeds need water beside the ground");
    set(1, 63, 0, 9);
    Check(rules::CanPlaceAt(83, 0, 64, 0, 1, get), "reeds beside water");
    Check(rules::CanPlaceAt(81, 0, 64, 0, 1, get), "cactus on sand");
    set(1, 64, 0, 1);
    Check(!rules::CanPlaceAt(81, 0, 64, 0, 1, get), "cactus with a solid neighbour");
    world.clear();
    set(0, 63, 0, 1);
    set(1, 63, 0, 1);
    set(2, 63, 0, 1);
    set(3, 63, 0, 1);
    set(1, 64, 0, 54);
    Check(rules::CanPlaceAt(54, 0, 64, 0, 1, get), "a chest beside a single chest");
    set(2, 64, 0, 54);
    Check(!rules::CanPlaceAt(54, 0, 64, 0, 1, get), "no chest beside a double chest");
    set(5, 64, 0, 81);
    Check(!rules::CanPlaceAt(63, 4, 64, 0, 1, get), "no signs beside cactus");
    Check(rules::CanPlaceAt(175, 0, 64, 5, 1,
                            [&](int x, int y, int z) {
                                return y == 63 ? uint16_t(2 << 4) : get(x, y, z);
                            }),
          "double plant on grass under air");
    Check(rules::CanPlaceAt(
              39, 9, 64, 9, 1,
              [&](int, int y, int) {
                  return y == 63 ? uint16_t(1 << 4) : uint16_t(0);
              },
              4) &&
              !rules::CanPlaceAt(
                  39, 9, 64, 9, 1,
                  [&](int, int y, int) {
                      return y == 63 ? uint16_t(1 << 4) : uint16_t(0);
                  },
                  15),
          "mushrooms need light below 13 off mycelium");
    Check(rules::BlockActivates(63 << 4, -1, 0, true, false), "signs activate on the client");
    Check(!rules::BlockActivates(137 << 4, -1, 0, true, false) &&
              rules::BlockActivates(137 << 4, -1, 0, true, true, true) &&
              !rules::BlockActivates(137 << 4, -1, 0, true, true, false),
          "command blocks need creative and the tile entity");
    Check(!rules::BlockActivates(140 << 4, 38, 0, true, false, true, false),
          "a filled flower pot does not take a plant");
    Check(rules::DefaultCollision(93) && rules::DefaultCollision(93)->maxY == 0.125, "repeaters collide");
    Check(!rules::DefaultCollision(176), "banners do not collide");
    Check(rules::MaterialReplaceable(78) && !rules::MaterialSolid(144), "materials");
}

static void Font() {
    using perlin::ui::font189::CharWidth;
    Check(CharWidth(' ') == 4 && CharWidth('A') == 6 && CharWidth('l') == 3 && CharWidth('i') == 2,
          "ascii widths");
    Check(CharWidth(0x25AC) == 4, "a bold Hypixel bar of 64 is exactly 320 wide");
    Check(CharWidth(0xA7) == 0, "section sign");
}

int main() {
    Font();
    NbtAndBooks();
    Anvil();
    Beacon();
    Trades();
    Enchanting();
    Creative();
    Placement();
    std::cout << checks << " Java 1.8.9 screen, book, trade, creative and placement checks passed\n";
}
