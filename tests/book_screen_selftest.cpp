#include "client/selftest/Check.hpp"
#include "client/screen/screens/books/BookLayout.hpp"
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "client/systems/resources/JavaPack.hpp"
#include "network/java/JavaChat.hpp"

#include <random>

using namespace perlin;
using namespace perlin::book;

static std::vector<uint8_t> BookTag(bool network, bool compound) {
    std::vector<uint8_t> data{10};
    auto text = [&](std::string_view s) {
        data.push_back(static_cast<uint8_t>(s.size()));
        if (!network)
            data.push_back(0);
        data.insert(data.end(), s.begin(), s.end());
    };
    auto stringTag = [&](std::string_view key, std::string_view value) {
        data.push_back(8);
        text(key);
        text(value);
    };
    text("");
    stringTag("title", "A book");
    stringTag("author", "Alex");
    data.push_back(9);
    text("pages");
    data.push_back(compound ? 10 : 8);
    if (network)
        data.push_back(4); // zigzag int 2
    else
        data.insert(data.end(), {2, 0, 0, 0});
    if (compound) {
        stringTag("text", "Hello\n\nWorld");
        stringTag("photoName", "photo-1");
        data.push_back(0);
        stringTag("text", "Second");
        data.push_back(0);
    } else {
        text("Hello\n\nWorld");
        text("Second");
    }
    data.push_back(0);
    return data;
}

int main() {
    selftest::Checker test("book_screen_selftest");
    for (bool network : {false, true})
        for (bool compound : {false, true}) {
            const auto bytes = BookTag(network, compound);
            const auto nbt = ParseItemNbt(bytes, true);
            test.Check(nbt.ok && nbt.bookTitle == "A book" && nbt.bookAuthor == "Alex",
                       "book title and author");
            test.Check(nbt.bookPages.size() == 2 && nbt.bookPages[0].text == "Hello\n\nWorld" &&
                           nbt.bookPages[1].text == "Second",
                       "page text and blank lines");
            if (nbt.bookPages.size() == 2)
                test.Equal(nbt.bookPages[0].photo, compound ? std::string("photo-1") : std::string(),
                           "photo tag roundtrip");
            test.Check(ParseItemNbt(bytes).ok && ParseItemNbt(bytes).bookPages.empty(),
                       "ordinary inventory scan skips book payload");
            for (size_t n = 4; n < bytes.size(); ++n) {
                auto truncated = bytes;
                truncated.resize(n);
                test.Check(!ParseItemNbt(truncated, true).ok, "truncated book cannot be published");
            }
        }
    test.Check(ValidText(std::string(255, 'x'), PageLimit(Edition::Java), true, false), "Java page limit");
    test.Check(!ValidText(std::string(256, 'x'), PageLimit(Edition::Java), true, false),
               "Java page overflow");
    test.Check(ValidText(std::string(256, 'x'), PageLimit(Edition::Bedrock), true, true),
               "Bedrock page limit");
    test.Check(ValidText("\xf0\x9f\x98\x80", 2, true, false) &&
                   !ValidText("\xf0\x9f\x98\x80", 1, true, false),
               "supplementary Unicode counts as two units");
    for (auto bad : {"\xc0\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x82", "\x01"})
        test.Check(!ValidText(bad, 256, true, true), "reject invalid encoding and controls");
    test.Check(ValidText("\xc2\xa7"
                         "aGreen\n",
                         256, true, true) &&
                   !ValidText("\xc2\xa7"
                              "aGreen",
                              255, true, false),
               "edition-specific formatting");
    test.Check(!ValidTitle("  ", Edition::Java) && !ValidTitle("a\nb", Edition::Bedrock) &&
                   ValidTitle("Book", Edition::Java),
               "title constraints");
    Document original{42, Edition::Bedrock, true, {}, {}, {{"abc", "photo-1", {}}}};
    auto modified = original;
    modified.pages[0].text = "changed";
    test.Check(ValidEdit(original, modified, false), "existing photo metadata retained on text edit");
    modified.pages[0].photo = "invented";
    test.Check(!ValidEdit(original, modified, false), "unknown photo not introduced");
    modified = original;
    ++modified.token;
    test.Check(!ValidEdit(original, modified, false), "reject stale document");
    modified = original;
    modified.pages.push_back({});
    TrimNewBlankPages(modified.pages, original.pages.size());
    test.Equal(modified.pages, original.pages, "no artificial empty pages transmitted");
    std::mt19937 rng(47189);
    const auto randomPage = [&] {
        return Page{std::to_string(rng() % 12), rng() % 4 == 0 ? "photo" : "", {}};
    };
    for (int trial = 0; trial < 12000; ++trial) {
        std::vector<Page> before, after;
        for (unsigned n = rng() % 51; n; --n)
            before.push_back(randomPage());
        after = before;
        for (unsigned n = rng() % 16; n; --n) {
            const unsigned op = rng() % 4;
            if (op == 0 && after.size() < 50)
                after.insert(after.begin() + rng() % (after.size() + 1), randomPage());
            else if (!after.empty()) {
                const size_t index = rng() % after.size();
                if (op == 1)
                    after.erase(after.begin() + index);
                else if (op == 2)
                    std::swap(after[index], after[rng() % after.size()]);
                else
                    after[index] = randomPage();
            }
        }
        auto actual = before;
        bool valid = true;
        for (const auto& e : PlanEdits(before, after)) {
            if (e.kind == EditKind::Add && e.index <= actual.size())
                actual.insert(actual.begin() + e.index, e.page);
            else if (e.index >= actual.size()) {
                valid = false;
                break;
            } else if (e.kind == EditKind::Delete)
                actual.erase(actual.begin() + e.index);
            else if (e.kind == EditKind::Replace)
                actual[e.index] = e.page;
            else if (e.kind == EditKind::Swap && e.other < actual.size())
                std::swap(actual[e.index], actual[e.other]);
            else {
                valid = false;
                break;
            }
        }
        test.Check(valid && actual == after, "edit operations reproduce requested page list exactly");
        test.Check(PlanEdits(before, before).empty(), "unmodified book emits no Bedrock edits");
    }
    const auto rich = java::ReadBookPage(
        R"({"text":"First\n\n","extra":[{"text":"Go","color":"dark_green","bold":true,"clickEvent":{"action":"change_page","value":"2"}},{"text":"!"}]})");
    Page page{rich.text, {}, {}};
    for (const auto& action : rich.actions)
        page.actions.push_back({action.begin, action.end, action.command});
    const auto measure = [](const std::string&, bool) {
        return 1.f;
    };
    const auto layout = ui::booklayout::Wrap(page, 100, measure);
    test.Check(layout.lines.size() == 3 && layout.lines[1].first == layout.lines[1].last,
               "preserve explicit empty line");
    test.Check(layout.glyphs.front().color == 0, "default Java book text is black");
    int linked = 0;
    for (const auto& g : layout.glyphs)
        if (g.action >= 0) {
            ++linked;
            test.Check(g.bold && g.color == 0x00aa00 && page.actions[g.action].value == "java:page:2",
                       "formatted clickable page glyphs");
        }
    test.Equal(linked, 2, "only linked glyphs have action");
    const auto numericPage =
        java::ReadBookPage(R"({"text":"Go","clickEvent":{"action":"change_page","value":2}})");
    test.Check(numericPage.actions.size() == 1 && numericPage.actions[0].command == "java:page:2",
               "legacy numeric page targets");
    test.Equal(ui::booklayout::Wrap({"one two", {}, {}}, 4, measure).lines.size(), size_t(2),
               "word wrapping");
    test.Equal(ui::booklayout::Wrap({"\n", {}, {}}, 4, measure).lines.size(), size_t(2),
               "trailing blank line");
    const auto sources = javapack::Sources("textures/ui/screen_book.png");
    test.Check(!sources.empty() && sources.front().path.ends_with("textures/gui/book.png"),
               "Java pack book atlas alias");
    if (!sources.empty())
        for (int resolution : {256, 512, 1024}) {
            Texture sheet;
            sheet.width = sheet.height = resolution;
            sheet.pixels.resize(size_t(resolution) * resolution * 4, 0x7f);
            Texture crop;
            test.Check(javapack::Crop(sheet, sources.front(), crop) && crop.width == resolution * 3 / 4 &&
                           crop.height == crop.width,
                       "HD book atlas crop preserves resolution");
        }
    for (auto name : {"book_prev", "book_next", "book_prev_hi", "book_next_hi"}) {
        const auto arrows = javapack::Sources(std::string("textures/ui/screen_") + name);
        test.Check(arrows.size() >= 2 &&
                       arrows.front().path.find("/sprites/widget/page_") != std::string::npos &&
                       arrows.back().path.ends_with("/gui/book.png"),
                   "modern sprite and legacy arrow sheet");
    }
    return test.Finish();
}
