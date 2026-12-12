#include "network/java/JavaInventory.hpp"
#include "network/java/JavaTeams.hpp"
#include "network/java/JavaChat.hpp"
#include "network/java/JavaEnchants.hpp"
#include "network/java/JavaTarget.hpp"
#include "util/Log.hpp"
#include <iostream>
#include <sstream>
using namespace perlin::java;
static int checks = 0;
static void Check(bool ok) {
    ++checks;
    if (!ok) {
        std::cerr << "Java inventory check " << checks << " failed\n";
        std::abort();
    }
}
static Slot Item(int id, int count, int damage = 0) {
    Slot s;
    s.id = id;
    s.count = count;
    s.damage = damage;
    Writer w;
    WriteSlot(w, s);
    Reader r{w.bytes};
    Check(ReadSlot(r, s) && r.Remaining() == 0);
    return s;
}
static void NString(Writer& w, std::string_view s) {
    w.U16(s.size());
    for (char c : s)
        w.U8(c);
}
int main() {
    Check(!IsTarget("localhost") && IsTarget(" java://localhost"));
    Check(Target("localhost", true) == "java://localhost" &&
          Target("java://localhost", false) == "localhost");
    Check(StackLimit(387) == 16 && StackLimit(386) == 1);
    {
        Inventory inventory;
        inventory.window = 42;
        std::ostringstream captured;
        auto* previous = std::cout.rdbuf(captured.rdbuf());
        perlin::Log("java", "inventory confirmation timed out in window {}", inventory.window);
        std::cout.rdbuf(previous);
        Check(captured.str() == "[java] inventory confirmation timed out in window 42\n");
    }
    Inventory books;
    books.Set(0, 9, Item(387, 12));
    books.Set(0, 10, Item(387, 10));
    books.Click(9, 0, 0);
    books.Click(10, 0, 0);
    Check(books.player[10].count == 16 && books.cursor.count == 6);
    constexpr int ids[] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  16, 17, 18, 19,
                           20, 21, 32, 33, 34, 35, 48, 49, 50, 51, 61, 62};
    constexpr int displayed[] = {0,  1,  2,  3,  4,  6,  8,  5,  7,  9,  10, 11, 12,
                                 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24};
    for (size_t i = 0; i < std::size(ids); ++i)
        Check(DisplayEnchantIndex(ids[i]) == displayed[i]);
    Check(DisplayEnchantIndex(9) == -1 && DisplayEnchantIndex(70) == -1);
    Inventory inv;
    Check(inv.Size() == 45 && inv.PlayerWire(36) == 36);
    inv.Set(0, 36, Item(1, 11));
    auto clicked = inv.Click(36, 1, 0);
    Check(clicked.count == 11 && inv.cursor.count == 6 && inv.player[36].count == 5);
    inv.Click(37, 1, 0);
    Check(inv.player[37].count == 1 && inv.cursor.count == 5);
    inv.Click(36, 0, 0);
    Check(inv.player[36].count == 10 && Empty(inv.cursor));
    inv.Open(7, *DescribeWindow("minecraft:chest", 27));
    Check(inv.Size() == 63 && inv.PlayerWire(36) == 54 && inv.PlayerWire(9) == 27 && inv.PlayerWire(5) == -1);
    Check(inv.Set(7, 0, Item(4, 32)));
    clicked = inv.Click(0, 0, 1);
    Check(clicked.count == 32 && Empty(inv.container[0]) && inv.player[44].count == 32);
    inv.Set(7, 1, Item(4, 12));
    inv.Click(1, 0, 0);
    inv.Click(-999, 0, 5);
    inv.Click(2, 1, 5);
    inv.Click(3, 1, 5);
    inv.Click(4, 1, 5);
    inv.Click(-999, 2, 5);
    Check(inv.container[2].count == 4 && inv.container[3].count == 4 && inv.container[4].count == 4 &&
          Empty(inv.cursor));
    inv.Set(7, 1, Item(5, 3));
    clicked = inv.Click(1, 0, 0);
    auto packet = inv.ClickPacket(1, 0, 0, clicked, 0x1234);
    Reader pr{packet.bytes};
    Slot wire;
    Check(pr.U8() == 7 && pr.U16() == 1 && pr.U8() == 0 && pr.U16() == 0x1234 && pr.U8() == 0 &&
          ReadSlot(pr, wire) && wire.id == 5 && wire.count == 3 && pr.Remaining() == 0);
    inv.Click(-999, 1, 0);
    Check(inv.cursor.count == 2);
    inv.Close();
    Check(inv.Size() == 45 && inv.player[44].count == 32 && Empty(inv.cursor));
    inv.Set(0, 9, Item(310, 1));
    inv.Click(9, 0, 1);
    Check(inv.player[5].id == 310 && Empty(inv.player[9]));
    Check(inv.Set(-2, 0, Item(1, 3)) && inv.player[36].count == 3);
    Check(inv.Set(-2, 39, Item(310, 1)) && inv.player[5].id == 310);
    Check(!inv.Set(99, 0, Item(1, 1)) && !inv.SetAll(0, std::vector<Slot>(44)));
    Writer n;
    n.U16(276);
    n.U8(1);
    n.U16(0);
    n.U8(10);
    NString(n, "");
    n.U8(10);
    NString(n, "display");
    n.U8(8);
    NString(n, "Name");
    NString(n, "Custom Sword");
    n.U8(9);
    NString(n, "Lore");
    n.U8(8);
    n.U32(1);
    NString(n, "One line");
    n.U8(3);
    NString(n, "color");
    n.U32(0x112233);
    n.U8(0);
    n.U8(9);
    NString(n, "ench");
    n.U8(10);
    n.U32(1);
    n.U8(2);
    NString(n, "id");
    n.U16(16);
    n.U8(2);
    NString(n, "lvl");
    n.U16(5);
    n.U8(0);
    n.U8(0);
    Reader nr{n.bytes};
    Slot named;
    Check(ReadSlot(nr, named));
    auto desc = DescribeSlot(named);
    Check(desc.name == "Custom Sword" && desc.lore == std::vector<std::string>{"One line"} &&
          desc.color == 0x112233 && desc.enchants == std::vector<std::pair<int, int>>{{16, 5}});
    Writer copy;
    WriteSlot(copy, named);
    Check(copy.bytes == n.bytes && !SameStack(named, Item(276, 1)));
    Writer tw;
    tw.String("team");
    tw.U8(0);
    tw.String("Team");
    tw.String("[R] ");
    tw.String(" !");
    tw.U8(0);
    tw.String("always");
    tw.U8(12);
    tw.Var(2);
    tw.String("Player");
    tw.String("Line");
    Reader tr{tw.bytes};
    TeamUpdate t;
    TeamBook book;
    Check(ReadTeam(tr, t));
    book.Apply(t);
    Check(book.Format("Line") == "[R] Line !" && book.Find("Player")->color == 12);
    TeamUpdate remove;
    remove.id = "team";
    remove.mode = 4;
    remove.members = {"Line"};
    book.Apply(remove);
    Check(book.Format("Line") == "Line");
    remove.mode = 1;
    book.Apply(remove);
    Check(!book.Find("Player"));
    tw.bytes.pop_back();
    Reader bad{tw.bytes};
    Check(!ReadTeam(bad, t));
    Check(ChatText(R"({"text":"Hello","color":"green","extra":[{"text":"!","color":"red"}]})") == "\xc2\xa7"
                                                                                                  "aHello"
                                                                                                  "\xc2\xa7"
                                                                                                  "c!");
    Check(ChatText(R"({"translate":"chat.type.text","with":["Steve","Hello"]})") == "<Steve> Hello");
    Check(ChatText(R"({"text":"A","bold":true,"extra":[{"text":"B","bold":false}]})") == "\xc2\xa7"
                                                                                         "f\xc2\xa7"
                                                                                         "lA\xc2\xa7"
                                                                                         "r\xc2\xa7"
                                                                                         "fB");
    Check(ChatText(R"({"translate":"death.attack.player.item","with":["Steve","Alex","Sword"]})") ==
          "Steve was slain by Alex using Sword");
    Check(ChatText(R"({"translate":"multiplayer.player.joined.renamed","with":["New","Old"]})") ==
          "New (formerly known as Old) joined the game");
    Check(ChatText(R"({"translate":"commands.message.display.incoming","with":["Alex","Hello"]})") ==
          "Alex whispers to you: Hello");
    Check(ChatText(R"({"translate":"commands.generic.permission","color":"red"})") ==
          "\xc2\xa7"
          "cYou do not have permission to use this command.");
    Check(
        ChatText(
            R"({"translate":"chat.type.admin","with":["Server",{"translate":"commands.op.success","with":["notchvues"]}]})") ==
        "[Server: Made notchvues a server operator]");
    Check(ChatText(R"({"translate":"gameMode.changed","with":[{"translate":"gameMode.creative"}]})") ==
          "Your game mode has been updated to Creative Mode");
    Check(ChatText(R"({"translate":"example.key","fallback":"%2$s %% %1$s","with":["A","B"]})") == "B % A");
    Check(ChatText(R"({"translate":"gameMode.survival","fallback":"wrong"})") == "Survival Mode");
    auto legacy = LegacyDisplayText("\xc2\xa7"
                                    "9\xc2\xa7"
                                    "nA\xc2\xa7"
                                    "mB\xc2\xa7"
                                    "cC");
    Check(legacy == "\xc2\xa7"
                    "~\xc2\xa7"
                    "}A\xc2\xa7"
                    "{B\xc2\xa7"
                    "r\xc2\xa7"
                    "cC" &&
          LegacyDisplayText(legacy) == legacy);
    auto rich = ReadRichChat(
        R"({"text":"Visit ","extra":[{"text":"the site","color":"aqua","clickEvent":{"action":"open_url","value":"https://example.com/page"},"extra":[{"text":" now","bold":true}]}]})");
    Check(rich.actions.size() == 2);
    Check(rich.text.substr(rich.actions[0].begin, rich.actions[0].end - rich.actions[0].begin) == "the site");
    Check(rich.actions[0].command == "url:https://example.com/page" &&
          rich.actions[1].command == rich.actions[0].command);
    rich = ReadRichChat(R"({"text":"Go","clickEvent":{"action":"run_command","value":"/spawn"}})");
    Check(rich.actions.size() == 1 && rich.actions[0].command == "java:run:/spawn");
    rich = ReadRichChat(R"({"text":"Suggest","clickEvent":{"action":"suggest_command","value":"/help "}})");
    Check(rich.actions.size() == 1 && rich.actions[0].command == "java:suggest:/help ");
    for (const auto* badUrl : {"file:///private", "javascript:alert(1)", "https://example.com/ bad"}) {
        rich = ReadRichChat(
            std::string("{\"text\":\"bad\",\"clickEvent\":{\"action\":\"open_url\",\"value\":\"") + badUrl +
            "\"}}");
        Check(rich.actions.empty());
    }
    Check(ItemName(373, 0x4001) == "minecraft:splash_potion" && ItemName(373, 1) == "minecraft:potion");
    TeamUpdate alpha;
    alpha.id = "alpha";
    alpha.members = {"Player", "Friend"};
    alpha.visibility = "hideForOtherTeams";
    alpha.flags = 2;
    book.Apply(alpha);
    TeamUpdate beta;
    beta.id = "beta";
    beta.members = {"Other"};
    book.Apply(beta);
    Check(book.NameVisible("Player", "Friend", false) && book.NameVisible("Player", "Friend", true));
    Check(!book.NameVisible("Player", "Other", false) && !book.NameVisible("Player", "Other", true));
    alpha.mode = 2;
    alpha.visibility = "hideForOwnTeam";
    book.Apply(alpha);
    Check(!book.NameVisible("Player", "Friend", false) && book.NameVisible("Player", "Other", false));
    alpha.visibility = "never";
    book.Apply(alpha);
    Check(!book.NameVisible("Player", "Other", false));
    alpha.visibility = "always";
    alpha.flags = 0;
    book.Apply(alpha);
    Check(!book.NameVisible("Player", "Friend", true));
    std::cout << checks << " Java inventory, team, chat and launch-target checks passed\n";
}
