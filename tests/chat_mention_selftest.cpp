#ifdef NDEBUG
#undef NDEBUG
#endif
#include "client/ui/ChatLog.hpp"
#include "client/ui/ChatMentions.hpp"
#include "client/ui/TextEdit.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include <cassert>
#include <iostream>
#include <string>
#include <vector>
using namespace perlin;
using namespace perlin::ui;
static auto key(int k, bool ctrl = false, bool shift = false) {
    return InputManager::Typed{false, k, ctrl, shift};
}
static auto ch(int c) {
    return InputManager::Typed{true, c};
}
int main() {
    const std::vector<std::string> players{"Alice",
                                           "Alfred",
                                           "Alice Smith",
                                           "BOB",
                                           "alice",
                                           "bad\nname",
                                           "\xC2\xA7"
                                           "aFake",
                                           "Jean \xC3\x89"};
    const auto all = mentions::Complete("@", 1, players);
    assert(all.values.front() == "@here");
    assert(all.values.size() == 6);
    assert(mentions::Complete("hello @ali", 10, players).values.size() == 2);
    assert(mentions::Complete("@Alice S", 8, players).values == std::vector<std::string>{"@Alice Smith"});
    assert(mentions::Complete("mail a@ali", 10, players).values.empty());
    assert(mentions::Complete("https://x/@ali", 14, players).values.empty());
    assert(mentions::Complete("/tp @", 5, players).values.empty());
    assert(mentions::Complete("hi @nobody", 10, players).values.empty());
    assert(mentions::MatchAt("hi @Alice!", 3, "alice") == 6);
    assert(mentions::MatchAt("hi @Alice2", 3, "alice") == 0);
    assert(mentions::MatchAt("hi @Alice Smith", 3, "Alice Smith") == 12);
    assert(mentions::MatchAt("@here", 0, "other") == 5);
    assert(mentions::MatchAt("@Alice\xC2\xA7"
                             "r!",
                             0, "Alice") == 6);
    assert(mentions::MatchAt("x\xC2\xA7"
                             "a@Alice",
                             4, "Alice") == 0);
    assert(mentions::ReplacementEnd("hi @Alice then", 3, 6, "@Alice") == 9);
    assert(mentions::ReplacementEnd("@Jean \xC3\x89", 0, 6, "@Jean \xC3\x89") == 8);
    ChatLog chat;
    chat.SetPlayers(players);
    chat.SetLocalPlayer("Alice Smith");
    HudState hud;
    chat.Open("hello @ali", 0);
    chat.Fill(hud, 0, 0);
    assert(hud.chatSuggestions.size() == 2);
    assert(hud.chatSuggestStart == 6);
    assert(hud.chatColors.substr(6) == "eeee");
    chat.Type({key(Key::Tab)}, 0);
    chat.Fill(hud, 0, 0);
    assert(mentions::StartsWith(hud.chatInput, "hello @Alice"));
    const std::string first = hud.chatInput;
    chat.Type({key(Key::Tab)}, 0);
    chat.Fill(hud, 0, 0);
    assert(hud.chatInput != first);
    chat.Type({key(Key::Tab, false, true)}, 0);
    chat.Fill(hud, 0, 0);
    assert(hud.chatInput == first);
    chat.Type({key('Z', true)}, 0);
    chat.Fill(hud, 0, 0);
    assert(hud.chatInput != first);
    chat.Close();
    chat.Open("hello @", 0);
    chat.Fill(hud, 0, 0);
    assert(chat.ChooseVisibleSuggestion(0));
    auto send = chat.Type({key(Key::Enter)}, 0);
    assert(send.send && send.text == "hello @here");
    chat.Close();
    chat.Open("@Alice Smith hi", 0);
    chat.Type({key(Key::Home), key(Key::Right), key(Key::Right), key(Key::Right)}, 0);
    chat.Fill(hud, 0, 0);
    assert(hud.chatCaret == 3);
    // Choose the complete name in the middle of existing text, retaining following prose.
    size_t row = 0;
    while (row < hud.chatSuggestions.size() && hud.chatSuggestions[row] != "@Alice Smith")
        ++row;
    assert(row < hud.chatSuggestions.size());
    assert(chat.ChooseVisibleSuggestion(row));
    send = chat.Type({key(Key::Enter)}, 0);
    assert(send.text == "@Alice Smith hi");
    chat.Close();
    chat.Open("@Alice Smith hi", 0);
    chat.Type({key(Key::Home), key(Key::Right), key(Key::Right), key(Key::Right)}, 0);
    chat.Fill(hud, 0, 0);
    row = 0;
    while (row < hud.chatSuggestions.size() && hud.chatSuggestions[row] != "@Alfred")
        ++row;
    assert(row < hud.chatSuggestions.size());
    assert(chat.ChooseVisibleSuggestion(row));
    assert(chat.Type({key(Key::Enter)}, 0).text == "@Alfred hi");
    chat.Close();
    chat.Open("@al", 0);
    chat.SetPlayers({"Bobby"});
    chat.Fill(hud, 0, 0);
    assert(hud.chatSuggestions.empty());
    chat.SetPlayers({"Ally"});
    chat.Fill(hud, 0, 0);
    assert(hud.chatSuggestions == std::vector<std::string>{"@Ally"});
    chat.Close();
    chat.SetCommands({CommandInfo{"tp", "", {{CommandParam{.name = "target", .target = true}}}}});
    chat.Open("/tp @", 0);
    chat.Fill(hud, 0, 0);
    assert(std::find(hud.chatSuggestions.begin(), hud.chatSuggestions.end(), "@s") !=
           hud.chatSuggestions.end());
    assert(std::find(hud.chatSuggestions.begin(), hud.chatSuggestions.end(), "@here") ==
           hud.chatSuggestions.end());
    chat.Close();
    chat.Open(std::string(254, 'x') + " @", 0);
    chat.Fill(hud, 0, 0);
    assert(!chat.ChooseVisibleSuggestion(0));
    assert(chat.Type({key(Key::Enter)}, 0).text.size() == 256);
    chat.Close();
    const std::string line = "\xC2\xA7"
                             "bHi @Alice Smith! @here";
    chat.AddMessage(line, 1);
    chat.Fill(hud, 1, 0);
    assert(hud.rawChat[0].text == line);
    assert(hud.chatLines[0].text.find("\xC2\xA7"
                                      "e@Alice Smith\xC2\xA7"
                                      "r\xC2\xA7"
                                      "b") != std::string::npos);
    assert(hud.chatLines[0].text.find("\xC2\xA7"
                                      "e@here") != std::string::npos);
    assert(StripFormatCodes(hud.chatLines[0].text) == StripFormatCodes(line));
    chat.AddMessage("visit https://example.com [1, 2, 3]", 2);
    chat.Open("", 0);
    chat.Fill(hud, 2, 0);
    const auto clicks = hud.chatLines[0].clicks;
    assert(!clicks.empty());
    for (int i = 0; i < 50; ++i) {
        chat.Fill(hud, 2, i);
        assert(hud.chatLines[0].clicks.size() == clicks.size());
        for (size_t j = 0; j < clicks.size(); ++j) {
            assert(hud.chatLines[0].clicks[j].x == clicks[j].x);
            assert(hud.chatLines[0].clicks[j].w == clicks[j].w);
            assert(hud.chatLines[0].clicks[j].command == clicks[j].command);
        }
    }
    McFont::Instance().UseBuiltin();
    chat.Fill(hud, 2, 0);
    assert(hud.chatLines[0].clicks.size() == clicks.size());
    std::cout << "Chat mention and editor integration tests passed\n";
}
