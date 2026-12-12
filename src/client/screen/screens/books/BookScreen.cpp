#include "client/screen/screens/books/BookScreen.hpp"
#include "client/screen/screens/books/BookLayout.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/SceneKit.hpp"
#include "util/Resources.hpp"
#include <charconv>
#include <cstdio>
#include <limits>

namespace perlin::ui {
    namespace {
        constexpr std::array<const char*, 9> kBedrockArt = {"textures/ui/book_back",
                                                            "textures/ui/book_pageedge_left",
                                                            "textures/ui/book_pageedge_right",
                                                            "textures/ui/book_pagecrease_left",
                                                            "textures/ui/book_pagecrease_right",
                                                            "textures/ui/book_cover",
                                                            "textures/ui/book_spine",
                                                            "textures/ui/book_pageleft_default",
                                                            "textures/ui/book_pageright_default"};
        constexpr std::array<const char*, 3> kJavaArt = {"ui_book.png", "ui_book_prev.png",
                                                         "ui_book_next.png"};
        std::optional<size_t> Index(std::string_view s) {
            size_t n = 0;
            const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
            return !s.empty() && ec == std::errc{} && p == s.data() + s.size() ? std::optional(n)
                                                                               : std::nullopt;
        }
        std::string ColorHex(uint32_t color) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "#%06x", color & 0xffffffu);
            return buf;
        }
        SceneNode& Text(SceneBuilder& b, float x, float y, float w, float scale, std::vector<SceneRun> runs,
                        std::string align = "left", std::string id = {}) {
            SceneNode node;
            node.kind = SceneNode::Text;
            node.x = x;
            node.y = y;
            node.w = w;
            node.h = 9 * scale;
            node.size = 8 * scale;
            node.lineHeight = 9 * scale;
            node.align = std::move(align);
            node.family = "minecraft";
            node.color = "#000000";
            node.runs = std::move(runs);
            node.id = std::move(id);
            node.z = "3";
            return b.Add(std::move(node));
        }
        void Label(SceneBuilder& b, float x, float y, float w, float scale, std::string text,
                   std::string align = "center", const std::string& color = "#000000") {
            Text(b, x, y, w, scale, kit::Plain(text, color), std::move(align));
        }
        bool SameStyle(const SceneRun& a, const SceneRun& b) {
            return a.color == b.color && a.weight == b.weight && a.style == b.style &&
                   a.underline == b.underline && a.strike == b.strike;
        }
    }

    void BookScreenModel::Focus(int field, std::optional<size_t> offset) {
        focus = field;
        editor.Reset();
        if (field == -2)
            caret = std::min(offset.value_or(document.title.size()), document.title.size());
        else if (field >= 0 && static_cast<size_t>(field) < document.pages.size()) {
            const auto& text = document.pages[static_cast<size_t>(field)].text;
            caret = std::min(offset.value_or(text.size()), text.size());
        } else
            focus = -1;
        autoScroll = focus >= 0;
    }

    void BookScreenModel::Step(int direction) {
        const size_t stride = spread ? 2 : 1;
        const size_t next = direction < 0 ? (page >= stride ? page - stride : 0) : page + stride;
        if (direction > 0 && document.editable && document.pages.size() < book::kMaxPages) {
            while (document.pages.size() <= next && document.pages.size() < book::kMaxPages)
                document.pages.emplace_back();
        }
        if (next < document.pages.size())
            page = next;
        scroll = {};
        Focus(document.editable && document.edition == book::Edition::Java ? static_cast<int>(page) : -1);
    }

    bool BookScreenModel::Edit(const InputManager::Typed& typed) {
        if (!WantsKeyboard())
            return false;
        if (focus >= 0 && static_cast<size_t>(focus) >= document.pages.size())
            return false;
        auto& text = focus == -2 ? document.title : document.pages[static_cast<size_t>(focus)].text;
        const auto before = text;
        const size_t beforeCaret = caret;
        const bool multiline = focus >= 0;
        const size_t limit =
            multiline ? book::PageLimit(document.edition) : book::TitleLimit(document.edition);
        TextLimits limits{limit * 4, limit,
                          [this](uint32_t cp) {
                              return cp != 127 && (document.edition == book::Edition::Bedrock || cp != 0xa7);
                          },
                          multiline};
        bool handled = false;
        if (!typed.character && typed.key == Key::Enter && multiline) {
            size_t oldCaret, a, b;
            editor.State(text, oldCaret, a, b);
            if (oldCaret != caret)
                a = b = caret;
            editor.ReplaceRange(text, caret, a, b, "\n");
            handled = true;
        } else
            handled = editor.Apply(typed, text, caret, limits);
        if (text != before &&
            !book::ValidText(text, limit, multiline, document.edition == book::Edition::Bedrock)) {
            text = before;
            caret = beforeCaret;
            editor.Reset();
        }
        if (handled && multiline)
            autoScroll = true;
        return handled;
    }

    bool BookScreenModel::Click(std::string_view id, float x, float y) {
        if (id == "book:prev") {
            Step(-1);
            return true;
        }
        if (id == "book:next") {
            Step(1);
            return true;
        }
        if (id == "book:sign" && document.editable) {
            signing = true;
            Focus(-2);
            return true;
        }
        if (id == "book:back") {
            signing = false;
            pendingUrl.clear();
            Focus(-1);
            return true;
        }
        if (id == "book:title" && signing) {
            Focus(-2);
            return true;
        }
        if (id.starts_with("book:edit:") && document.editable && !signing) {
            const auto index = Index(id.substr(10));
            if (!index || *index >= document.pages.size())
                return false;
            const CaretPoint* best = nullptr;
            float bestDistance = std::numeric_limits<float>::max();
            for (const auto& c : carets)
                if (c.page == *index) {
                    const float distance = std::abs(y - (c.y + c.h * .5f)) * 1024 + std::abs(x - c.x);
                    if (distance < bestDistance) {
                        best = &c;
                        bestDistance = distance;
                    }
                }
            Focus(static_cast<int>(*index), best ? std::optional(best->offset) : std::nullopt);
            return true;
        }
        if (!document.editable || document.edition != book::Edition::Bedrock || signing)
            return false;
        if (id == "book:blank-right" && spread && page + 1 == document.pages.size() &&
            document.pages.size() < book::kMaxPages) {
            document.pages.emplace_back();
            Focus(static_cast<int>(page + 1));
            return true;
        }
        if (id == "book:add" && document.pages.size() < book::kMaxPages) {
            const size_t at = std::min(document.pages.size(), page + (spread ? 2 : 1));
            document.pages.insert(document.pages.begin() + static_cast<std::ptrdiff_t>(at), book::Page{});
            page = spread ? at & ~size_t{1} : at;
            Focus(static_cast<int>(at));
            scroll = {};
            return true;
        }
        if (id == "book:delete" && document.pages.size() > 1) {
            const size_t at = focus >= 0 ? static_cast<size_t>(focus) : page;
            if (at >= document.pages.size())
                return false;
            document.pages.erase(document.pages.begin() + static_cast<std::ptrdiff_t>(at));
            page = std::min(page, document.pages.size() - 1);
            if (spread)
                page &= ~size_t{1};
            Focus(-1);
            scroll = {};
            return true;
        }
        if (id == "book:swap-left" || id == "book:swap-right") {
            const size_t at = focus >= 0 ? static_cast<size_t>(focus) : page;
            if (at >= document.pages.size() || (id == "book:swap-left" && !at))
                return false;
            const size_t other = id == "book:swap-left" ? at - 1 : at + 1;
            if (other >= document.pages.size())
                return false;
            std::swap(document.pages[at], document.pages[other]);
            page = spread ? other & ~size_t{1} : other;
            Focus(static_cast<int>(other));
            scroll = {};
            return true;
        }
        return false;
    }

    SceneDoc BookScreenModel::Build(int w, int h, bool caretVisible, UiAssets& assets, McFont& font,
                                    const TexturePack& textures, const ServerPacks& serverPacks) {
        const uint64_t pack = textures.Generation(), root = UiAssets::RootGeneration().load(),
                       server = serverPacks.Generation();
        if (textureGeneration != pack || rootGeneration != root || serverGeneration != server) {
            textureGeneration = pack;
            rootGeneration = root;
            serverGeneration = server;
            for (size_t i = 0; i < kBedrockArt.size(); ++i) {
                int iw, ih;
                art[i] = assets.ImageSize(kBedrockArt[i], iw, ih);
            }
            for (size_t i = 0; i < kJavaArt.size(); ++i) {
                std::string bytes;
                std::string name = kJavaArt[i];
                Texture texture;
                art[9 + i] = assets.PackImage("textures/ui/screen_" + name.substr(3), texture) ||
                             resources::Read(name, bytes);
            }
        }
        const bool java = document.edition == book::Edition::Java;
        const bool oldSpread = spread;
        spread = !java && !signing && w >= 300;
        if (spread != oldSpread) {
            if (spread)
                page &= ~size_t{1};
            scroll = {};
        }
        page = std::min(page, document.pages.size() - 1);
        carets.clear();
        SceneDoc doc;
        doc.scene.theme = Theme::Menu;
        doc.scene.sprites = true;
        SceneBuilder b(doc.scene.nodes);
        kit::Dim(b, w, h, java ? 0 : 105).z = "-10000";
        const float totalW = spread ? 300.f : 192.f;
        const float scale = std::max(.25f, std::min({1.f, (w - 8.f) / totalW, (h - 55.f) / 192.f}));
        const float left = (w - totalW * scale) / 2.f, top = std::max(2.f, (h - 192.f * scale - 46.f) / 2.f);
        const auto X = [&](float p) {
            return left + p * scale;
        };
        const auto Y = [&](float p) {
            return top + p * scale;
        };
        const auto paper = [&](float x, float ww) {
            kit::Rect(b, X(x), Y(1), ww * scale, 180 * scale, "#92643c", "0");
            kit::Rect(b, X(x + 3), Y(4), (ww - 6) * scale, 174 * scale, "#e8d2a0", "1");
        };
        const auto sprite = [&](float x, float y, float ww, float hh, const std::string& src,
                                std::string id = {}) {
            return &kit::Image(b, X(x), Y(y), ww * scale, hh * scale, src, "2", id);
        };
        if (!java && spread && art[0])
            sprite(0, 0, 300, 184, kBedrockArt[0]);
        if (!java && spread) {
            for (int p = 0; p < 2; ++p) {
                const float x = p * 150.f;
                if (art[1 + p])
                    sprite(x, 0, 150, 181, kBedrockArt[1 + p]);
                else
                    paper(x + 2, 146);
                if (art[3 + p])
                    sprite(x + (p ? 0 : 40), 5, 110, 171, kBedrockArt[3 + p]);
            }
            if (art[6])
                sprite(146, 0, 8, 182, kBedrockArt[6]);
        } else if (!java && art[1]) {
            if (art[0])
                sprite(12, 0, 168, 184, kBedrockArt[0]);
            sprite(20, 0, 146, 181, kBedrockArt[1]);
        } else if (art[9])
            sprite(0, 0, 192, 192, "mcres:ui_book.png");
        else
            paper(20, 146);

        const float bw = std::min(150.f, (w - 12.f) / 2.f);
        const float buttonsY = std::min(h - 22.f, top + 192 * scale);
        const auto button = [&](std::string id, float x, float y, float width, const std::string& label,
                                bool disabled = false) {
            kit::Button(b, id, x, y, width, kit::Plain(label), disabled);
        };
        if (!pendingUrl.empty()) {
            const float panel = std::min(300.f, w - 12.f), x = (w - panel) / 2;
            kit::Rect(b, x, h / 2.f - 36, panel, 83, "#191919", "8");
            auto& warning = kit::Label(b, x + 4, h / 2.f - 29, panel - 8, "t c",
                                       kit::Plain("Open this external link?"), "9");
            warning.h = 9;
            auto& url = kit::Label(b, x + 6, h / 2.f - 14, panel - 12, "t c", kit::Plain(pendingUrl), "9");
            url.h = 20;
            kit::Button(b, "book:open-url", x + 4, h / 2.f + 21, panel / 2 - 6, kit::Plain("Open")).z = "10";
            kit::Button(b, "book:back", x + panel / 2 + 2, h / 2.f + 21, panel / 2 - 6, kit::Plain("Cancel"))
                .z = "10";
            return doc;
        }
        if (signing) {
            if (!java && art[5])
                sprite(20, 1, 146, 180, kBedrockArt[5]);
            Label(b, X(35), Y(23), 116 * scale, scale, "Enter Book Title:");
            kit::Rect(b, X(35), Y(40), 116 * scale, 16 * scale, "#f6e8c5", "2", {}, "book:title");
            std::string title = document.title;
            if (focus == -2 && caretVisible)
                title.insert(std::min(caret, title.size()), "_");
            Text(b, X(37), Y(44), 112 * scale, scale, kit::Plain(title, "#000000"), "center", "book:title");
            Label(b, X(35), Y(66), 116 * scale, scale, "by " + document.author);
            Label(b, X(35), Y(92), 116 * scale, scale, "Signing makes this");
            Label(b, X(35), Y(102), 116 * scale, scale, "book read-only.");
            button("book:finalize", w / 2.f - bw - 2, buttonsY, bw, "Sign and Close",
                   !book::ValidTitle(document.title, document.edition));
            button("book:back", w / 2.f + 2, buttonsY, bw, "Cancel");
            return doc;
        }

        const auto measure = [&](const std::string& text, bool bold) {
            return font.Width(text, 1.f, bold);
        };
        for (size_t side = 0; side < (spread ? 2u : 1u); ++side) {
            const size_t index = page + side;
            if (index >= document.pages.size()) {
                if (document.editable && index < book::kMaxPages) {
                    auto& blank = kit::Rect(b, X(side * 150.f + 15), Y(33), 120 * scale, 117 * scale,
                                            "#ffffff14", "3", {}, "book:blank-right");
                    (void)blank;
                    Label(b, X(side * 150.f + 15), Y(87), 120 * scale, scale, "Add page");
                }
                continue;
            }
            const auto& p = document.pages[index];
            const float px = spread ? side * 150.f + 15 : 36.f;
            const float textW = spread ? 120.f : 116.f;
            Label(b, X(px), Y(18), textW * scale, scale,
                  "Page " + std::to_string(index + 1) + " of " + std::to_string(document.pages.size()),
                  java ? "right" : "center");
            const bool editing = document.editable && focus == static_cast<int>(index);
            const auto layout = booklayout::Wrap(p, textW, measure, !document.editable || !java);
            constexpr size_t visibleLines = 13;
            auto& first = scroll[side];
            if (editing && autoScroll) {
                size_t row = 0;
                for (size_t k = 0; k < layout.lines.size(); ++k)
                    if (layout.lines[k].begin <= caret)
                        row = k;
                if (row < first)
                    first = row;
                else if (row >= first + visibleLines)
                    first = row - visibleLines + 1;
            }
            first =
                std::min(first, layout.lines.size() > visibleLines ? layout.lines.size() - visibleLines : 0);
            const std::string editId =
                document.editable ? "book:edit:" + std::to_string(index) : std::string();
            if (document.editable) {
                auto& target = kit::Rect(b, X(px), Y(33), textW * scale, visibleLines * 9 * scale,
                                         editing ? "#ffffff14" : "#ffffff00", "2", {}, editId);
                (void)target;
            }
            if (!p.photo.empty())
                Label(b, X(px), Y(151), textW * scale, scale, "Photo page", "center", "#594a37");
            for (size_t row = first; row < std::min(layout.lines.size(), first + visibleLines); ++row) {
                const auto& line = layout.lines[row];
                const float yy = Y(34 + static_cast<float>(row - first) * 9);
                float x = X(px);
                std::vector<SceneRun> runs;
                carets.push_back({index, line.begin, x, yy, 9 * scale});
                size_t selectA = caret, selectB = caret, editorCaret = caret;
                if (editing)
                    editor.State(p.text, editorCaret, selectA, selectB);
                for (size_t g = line.first; g < line.last; ++g) {
                    const auto& glyph = layout.glyphs[g];
                    const float gw = glyph.width * scale;
                    if (editing && editorCaret == caret && glyph.begin >= selectA && glyph.end <= selectB &&
                        selectA != selectB)
                        kit::Rect(b, x, yy, gw, 9 * scale, "#6b9ed888", "2");
                    SceneRun run;
                    run.text = glyph.text;
                    run.color = ColorHex(glyph.color);
                    run.colored = "1";
                    run.weight = glyph.bold ? "bold" : "normal";
                    run.style = glyph.italic ? "italic" : "normal";
                    run.underline = glyph.underline;
                    run.strike = glyph.strike;
                    if (!runs.empty() && SameStyle(runs.back(), run))
                        runs.back().text += run.text;
                    else
                        runs.push_back(std::move(run));
                    if (glyph.action >= 0) {
                        SceneNode link;
                        link.kind = SceneNode::Link;
                        link.x = x;
                        link.y = yy;
                        link.w = gw;
                        link.h = 9 * scale;
                        link.id = "book:action:" + std::to_string(index) + ":" + std::to_string(glyph.action);
                        link.z = "5";
                        b.Add(std::move(link));
                    }
                    if (editing && caretVisible && caret == glyph.begin)
                        kit::Rect(b, x, yy, 1, 8 * scale, "#000000", "5");
                    x += gw;
                    carets.push_back({index, glyph.end, x, yy, 9 * scale});
                }
                if (editing && caretVisible && caret >= line.end &&
                    (row + 1 == layout.lines.size() || caret < layout.lines[row + 1].begin))
                    kit::Rect(b, x, yy, 1, 8 * scale, "#000000", "5");
                Text(b, X(px), yy, textW * scale, scale, std::move(runs), "left", editId);
            }
        }
        autoScroll = false;
        const bool prev = page > 0;
        const bool next = page + (spread ? 2 : 1) < document.pages.size() ||
                          (document.editable && page + (spread ? 2 : 1) < book::kMaxPages);
        if (prev) {
            if (!java && art[7])
                sprite(spread ? 14 : 38, 153, 24, 24, kBedrockArt[7], "book:prev")->z = "6";
            else if (art[10])
                sprite(spread ? 14 : 38, 159, 23, 13, "mcres:ui_book_prev.png", "book:prev")->z = "6";
            else
                button("book:prev", X(30), Y(156), 24 * scale, "<");
        }
        if (next) {
            if (!java && art[8])
                sprite(totalW - (spread ? 37 : 69), 153, 24, 24, kBedrockArt[8], "book:next")->z = "6";
            else if (art[11])
                sprite(totalW - (spread ? 37 : 69), 159, 23, 13, "mcres:ui_book_next.png", "book:next")->z =
                    "6";
            else
                button("book:next", X(totalW - 64), Y(156), 24 * scale, ">");
        }
        if (document.editable) {
            button("book:sign", w / 2.f - bw - 2, buttonsY, bw, "Sign");
            button("book:done", w / 2.f + 2, buttonsY, bw, "Done");
            if (!java) {
                const float x = w / 2.f - 75, y = buttonsY - 23;
                button("book:swap-left", x, y, 34, "<<");
                button("book:add", x + 36, y, 37, "+", document.pages.size() >= book::kMaxPages);
                button("book:delete", x + 75, y, 37, "Del", document.pages.size() <= 1);
                button("book:swap-right", x + 114, y, 34, ">>");
            }
        } else
            button("book:done", w / 2.f - bw / 2, buttonsY, bw, "Done");
        if (!error.empty())
            Label(b, 4, 2, w - 8, 1, error, "center", "#ff5555");
        return doc;
    }
}
