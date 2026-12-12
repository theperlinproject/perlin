#include <cstring>
#include "client/ui/ChatLog.hpp"
#include "client/ui/ChatMentions.hpp"
#include "client/ui/UiExpr.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/WrapFormattedText.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/TextEdit.hpp"
#include "util/Strings.hpp"
#include "util/Utf8.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <set>

namespace perlin::ui {
    namespace {
        bool Utf8Lead(unsigned char c) {
            return (c & 0xC0) != 0x80;
        }

        size_t PrevChar(const std::string& s, size_t pos) {
            if (pos == 0)
                return 0;
            do {
                pos--;
            } while (pos > 0 && !Utf8Lead(static_cast<unsigned char>(s[pos])));
            return pos;
        }

        size_t NextChar(const std::string& s, size_t pos) {
            if (pos >= s.size())
                return s.size();
            do {
                pos++;
            } while (pos < s.size() && !Utf8Lead(static_cast<unsigned char>(s[pos])));
            return pos;
        }
        size_t Utf8Count(const std::string& s) {
            size_t n = 0;
            for (unsigned char c : s)
                if (Utf8Lead(c))
                    n++;
            return n;
        }
    }

    namespace {
        std::string StripJunk(const std::string& in) {
            std::string out;
            out.reserve(in.size());
            for (size_t i = 0; i < in.size();) {
                const size_t start = i;
                uint32_t cp = 0;
                if (!McFont::Next(in, i, cp))
                    break;
                const bool junk = (cp < 0x20 && cp != '\n') || (cp >= 0x7F && cp < 0xA0) || cp == 0xFFFD ||
                                  (cp >= 0xFFF0 && cp <= 0xFFFF) || (cp >= 0x200B && cp <= 0x200F) ||
                                  (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x206F) ||
                                  cp == 0xFEFF || (cp >= 0xD800 && cp <= 0xDFFF);
                if (!junk)
                    out.append(in, start, i - start);
            }
            return out;
        }
    }

    ChatLog::ChatLog() : ChatLog(McFont::Instance()) {}

    ChatLog::ChatLog(const McFont& font) : font(font) {}

    std::vector<std::string> ChatLog::Wrap(const std::string& text, int width) const {
        return WrapFormattedText(font, text, width);
    }

    namespace {
        std::string ColorMentions(const std::string& text, std::string_view localPlayer) {
            if (localPlayer.empty() || !text.contains('@'))
                return text;
            std::string out;
            FormatState state;
            for (size_t i = 0; i < text.size();) {
                const size_t begin = i;
                uint32_t cp = 0;
                if (!McFont::Next(text, i, cp))
                    break;
                if (cp == 0xA7) {
                    uint32_t code = 0;
                    if (McFont::Next(text, i, code))
                        state.Apply(code);
                } else if (cp == '@') {
                    if (const size_t len = mentions::MatchAt(text, begin, localPlayer)) {
                        out += "\xC2\xA7"
                               "e";
                        out.append(text, begin, len);
                        out += "\xC2\xA7"
                               "r";
                        out += state.Codes();
                        i = begin + len;
                        continue;
                    }
                }
                out.append(text, begin, i - begin);
            }
            return out;
        }
    }

    void ChatLog::AddMessage(const std::string& original, uint64_t tick) {
        std::string text = StripJunk(original);
        if (text.contains(" is at ") && !text.starts_with('<') &&
            !text.contains("\xC2\xA7"
                           "a[")) {
            const auto found = FindCoordinates(text);
            for (auto it = found.rbegin(); it != found.rend(); ++it)
                text.replace(it->begin, it->end - it->begin,
                             "\xC2\xA7"
                             "a[" +
                                 it->x + ", " + it->y + ", " + it->z +
                                 "]\xC2\xA7"
                                 "r");
        }
        text = ColorMentions(text, localPlayer);
        messages.push_back({text, original, tick, ++messageId});
        while (messages.size() > kMaxLines)
            messages.pop_front();
        if (ChatMessageVisible(visibilityExpressions, original))
            AppendWrapped(text, tick);
        while (lines.size() > kMaxLines)
            lines.pop_front();
        scroll = std::min(scroll, std::max(0, static_cast<int>(lines.size()) - PageLines()));
    }

    void ChatLog::AddRichMessage(java::RichChat message, uint64_t tick) {
        // The component spans refer to the formatted source. Do not rewrite it after parsing.
        if (message.deleted && !message.signature.empty()) {
            const auto found = std::ranges::find(messages, message.signature, &Message::signature);
            if (found != messages.end()) {
                messages.erase(found);
                Rewrap();
            }

            return;
        }

        messages.push_back({message.text, message.text, tick, ++messageId, std::move(message.actions),
                            std::move(message.signature)});
        while (messages.size() > kMaxLines)
            messages.pop_front();
        const auto& m = messages.back();
        if (ChatMessageVisible(visibilityExpressions, m.raw))
            AppendWrapped(m.text, tick, m.actions);
        while (lines.size() > kMaxLines)
            lines.pop_front();
        scroll = std::min(scroll, std::max(0, static_cast<int>(lines.size()) - PageLines()));
    }
    void ChatLog::SetLayout(const Layout& next) {
        const int oldWrap = WrapWidth();
        layout = next;
        layout.scale = std::max(0.05f, layout.scale);
        if (WrapWidth() == oldWrap)
            return;
        Rewrap();
    }

    void ChatLog::SetVisibilityExpressions(const std::vector<std::string>& expressions) {
        if (expressions == visibilityExpressions)
            return;
        visibilityExpressions = expressions;
        Rewrap();
    }

    void ChatLog::Rewrap() {
        lines.clear();
        scroll = 0;
        for (const Message& m : messages)
            if (ChatMessageVisible(visibilityExpressions, m.raw))
                AppendWrapped(m.text, m.added, m.actions);
        while (lines.size() > kMaxLines)
            lines.pop_front();
        scroll = 0;
    }

    void ChatLog::AppendWrapped(const std::string& text, uint64_t tick,
                                const std::vector<java::ChatAction>& actions) {
        const std::vector<std::string> urls = FindUrls(text);
        size_t urlAt = 0, urlPos = 0;
        std::vector<WrappedSourceRange> ranges;
        const auto pieces = WrapFormattedText(font, text, WrapWidth(), actions.empty() ? nullptr : &ranges);
        for (size_t row = 0; row < pieces.size(); ++row) {
            const auto& piece = pieces[row];
            if (scroll > 0)
                scroll++;
            Line line{piece, tick, {}};
            size_t at = 0;
            while (urlAt < urls.size() && at < piece.size()) {
                const std::string& u = urls[urlAt];
                while (at + 1 < piece.size() && static_cast<unsigned char>(piece[at]) == 0xC2 &&
                       static_cast<unsigned char>(piece[at + 1]) == 0xA7 && at + 3 <= piece.size())
                    at += 3;
                size_t b = std::string::npos, e = 0;
                if (urlPos == 0) {
                    const size_t whole = piece.find(u, at);
                    if (whole != std::string::npos) {
                        b = whole;
                        e = whole + u.size();
                        urlPos = u.size();
                    } else {
                        for (size_t k = std::min(u.size() - 1, piece.size()); k >= 4; k--)
                            if (piece.compare(piece.size() - k, k, u, 0, k) == 0) {
                                b = piece.size() - k;
                                e = piece.size();
                                urlPos = k;
                                break;
                            }
                    }
                } else {
                    size_t n = 0;
                    while (urlPos + n < u.size() && at + n < piece.size() && piece[at + n] == u[urlPos + n])
                        n++;
                    if (n > 0) {
                        b = at;
                        e = at + n;
                        urlPos += n;
                    } else {
                        urlPos = 0;
                    }
                }
                if (b == std::string::npos)
                    break;
                line.urls.push_back({b, e, u});
                at = e;
                if (urlPos >= u.size()) {
                    urlAt++;
                    urlPos = 0;
                } else {
                    break;
                }
            }
            if (!actions.empty()) {
                const auto& r = ranges[row];
                for (const auto& action : actions) {
                    const size_t b = std::max(r.begin, action.begin), e = std::min(r.end, action.end);
                    if (b < e)
                        line.actions.push_back(
                            {b - r.begin + r.carry, e - r.begin + r.carry, action.command});
                }
                std::erase_if(line.urls, [&](const auto& u) {
                    return std::ranges::any_of(line.actions, [&](const auto& a) {
                        return a.begin < u.end && a.end > u.begin;
                    });
                });
            }
            lines.push_back(std::move(line));
        }
    }

    void ChatLog::SetPlayers(std::vector<std::string> names) {
        if (players == names)
            return;
        players = std::move(names);
        if (open)
            Recompute();
    }

    void ChatLog::Open(const std::string& prefill, uint64_t nowMs) {
        TextEdit::Focused().Reset();
        open = true;
        openedAt = nowMs;
        input = prefill;
        caret = input.size();
        historyIndex = -1;
        scroll = 0;
        Recompute();
    }

    void ChatLog::Close() {
        historyDrag.Reset();
        TextEdit::Focused().Reset();
        cycling = false;
        colorsDirty = true;
        open = false;
        input.clear();
        caret = 0;
        scroll = 0;
        historyIndex = -1;
        suggestions.clear();
        hint.clear();
    }

    void ChatLog::Insert(uint32_t cp) {
        if (cp < 32 || cp == 127 || cp == 0xA7)
            return;
        if (Utf8Count(input) >= kMaxInput)
            return;
        std::string chunk;
        AppendUtf8(chunk, cp);
        input.insert(caret, chunk);
        caret += chunk.size();
    }

    void ChatLog::MoveCaret(int delta, bool word) {
        for (int n = 0; n < std::abs(delta); n++) {
            if (delta < 0) {
                if (word) {
                    while (caret > 0 && input[caret - 1] == ' ')
                        caret = PrevChar(input, caret);
                    while (caret > 0 && input[caret - 1] != ' ')
                        caret = PrevChar(input, caret);
                } else {
                    caret = PrevChar(input, caret);
                }
            } else {
                if (word) {
                    while (caret < input.size() && input[caret] != ' ')
                        caret = NextChar(input, caret);
                    while (caret < input.size() && input[caret] == ' ')
                        caret = NextChar(input, caret);
                } else {
                    caret = NextChar(input, caret);
                }
            }
        }
    }

    void ChatLog::Erase(bool forward, bool word) {
        const size_t from = caret;
        MoveCaret(forward ? 1 : -1, word);
        const size_t a = std::min(from, caret), b = std::max(from, caret);
        input.erase(a, b - a);
        caret = a;
    }

    void ChatLog::Recall(int direction) {
        if (history.empty())
            return;
        if (historyIndex == -1) {
            if (direction > 0)
                return;
            draft = input;
            historyIndex = static_cast<int>(history.size());
        }
        const int next = std::clamp(historyIndex + direction, 0, static_cast<int>(history.size()));
        if (next == historyIndex)
            return;
        historyIndex = next;
        if (historyIndex >= static_cast<int>(history.size())) {
            input = draft;
            historyIndex = -1;
        } else {
            input = history[static_cast<size_t>(historyIndex)];
        }
        caret = input.size();
    }

    std::vector<std::string> ChatLog::FindUrls(const std::string& text) {
        std::vector<std::string> out;
        const auto isStart = [&](size_t i) {
            const bool afterCode = i >= 3 && static_cast<unsigned char>(text[i - 3]) == 0xC2 &&
                                   static_cast<unsigned char>(text[i - 2]) == 0xA7;
            if (!afterCode && i > 0 &&
                (std::isalnum(static_cast<unsigned char>(text[i - 1])) || text[i - 1] == '/'))
                return false;
            return text.compare(i, 8, "https://") == 0 || text.compare(i, 7, "http://") == 0 ||
                   text.compare(i, 4, "www.") == 0;
        };
        for (size_t i = 0; i < text.size();) {
            if (!isStart(i)) {
                i++;
                continue;
            }
            size_t e = i;
            while (e < text.size() && text[e] != ' ' && text[e] != '\t' &&
                   static_cast<unsigned char>(text[e]) != 0xC2 && text[e] != '"' && text[e] != '<' &&
                   text[e] != '>')
                e++;
            while (e > i && std::strchr(".,;:!?)]}'*", text[e - 1]))
                e--;
            const size_t head = text.compare(i, 8, "https://") == 0  ? 8
                                : text.compare(i, 7, "http://") == 0 ? 7
                                                                     : 4;
            if (e > i + head && out.size() < 8)
                out.push_back(text.substr(i, e - i));
            i = std::max(e, i + 1);
        }
        return out;
    }

    std::vector<ChatLog::Coordinate> ChatLog::FindCoordinates(const std::string& line) {
        std::vector<Coordinate> out;
        const size_t n = line.size();
        const auto isDigit = [&](size_t i) {
            return i < n && std::isdigit(static_cast<unsigned char>(line[i]));
        };
        const auto skipSpace = [&](size_t i) {
            while (i < n && line[i] == ' ')
                i++;
            return i;
        };
        const auto number = [&](size_t i, std::string& text) -> size_t {
            size_t j = i;
            if (j < n && line[j] == '-')
                j++;
            if (!isDigit(j))
                return std::string::npos;
            while (isDigit(j))
                j++;
            text = line.substr(i, j - i);
            return j;
        };
        for (size_t i = 0; i < n;) {
            if (!(isDigit(i) || (line[i] == '-' && isDigit(i + 1))) ||
                (i > 0 && (isDigit(i - 1) || std::isalpha(static_cast<unsigned char>(line[i - 1]))))) {
                i++;
                continue;
            }
            std::string x, y = "~", z;
            size_t j = number(i, x);
            size_t k = skipSpace(j);
            if (k >= n || line[k] != ',') {
                i = j;
                continue;
            }
            k = skipSpace(k + 1);
            size_t m = std::string::npos;
            std::string mid;
            if (k < n && line.compare(k, 4, "(y?)") == 0) {
                m = k + 4;
            } else if (k < n && line[k] == '~') {
                m = k + 1;
            } else {
                m = number(k, mid);
                if (m != std::string::npos)
                    y = mid;
            }
            if (m == std::string::npos) {
                i = j;
                continue;
            }
            size_t q = skipSpace(m);
            if (q >= n || line[q] != ',') {
                i = j;
                continue;
            }
            q = skipSpace(q + 1);
            const size_t e = number(q, z);
            if (e == std::string::npos) {
                i = j;
                continue;
            }
            Coordinate c;
            c.begin = i;
            c.end = e;
            c.x = x;
            c.y = y;
            c.z = z;
            c.command = "/tp @s " + x + " " + y + " " + z;
            out.push_back(std::move(c));
            i = e;
        }
        return out;
    }

    namespace {
        bool Matches(const std::string& candidateLower, const std::string& prefixLower) {
            if (candidateLower.starts_with(prefixLower))
                return true;
            const size_t colon = candidateLower.find(':');
            return colon != std::string::npos &&
                   candidateLower.compare(colon + 1, prefixLower.size(), prefixLower) == 0;
        }
    }

    void ChatLog::Recompute() {
        colorsDirty = true;
        suggestions.clear();
        hint.clear();
        suggestIndex = 0;
        suggestOffset = 0;
        suggestWordStart = caret;
        cycling = false;
        mentionSuggestions = false;
        if (!open || input.empty() || caret == 0)
            return;
        if (input.front() != '/') {
            auto found = mentions::Complete(input, caret, players);
            if (!found.values.empty()) {
                mentionSuggestions = true;
                suggestWordStart = found.start;
                suggestions = std::move(found.values);
            }
            return;
        }
        const size_t sp = caret > 0 ? input.find_last_of(' ', caret - 1) : std::string::npos;
        const size_t ws = sp == std::string::npos ? 1 : sp + 1;
        if (ws > caret)
            return;
        suggestWordStart = ws;
        const std::string prefix = str::Lower(input.substr(ws, caret - ws));
        if (serverCompletion)
            return;
        std::vector<std::string> found;
        if (ws == 1) {
            for (const CommandInfo& c : commands)
                if (Matches(str::Lower(c.name), prefix))
                    found.push_back(c.name);
        } else {
            std::vector<std::string> tokens;
            {
                size_t i = 1;
                while (i < ws) {
                    while (i < ws && input[i] == ' ')
                        i++;
                    const size_t b = i;
                    while (i < ws && input[i] != ' ')
                        i++;
                    if (i > b)
                        tokens.push_back(input.substr(b, i - b));
                }
            }
            if (tokens.empty())
                return;
            const size_t argIndex = tokens.size() - 1;
            const std::string name = str::Lower(tokens[0]);
            std::set<std::string> seen;
            for (const CommandInfo& c : commands) {
                if (str::Lower(c.name) != name)
                    continue;
                for (const auto& overload : c.overloads) {
                    if (argIndex >= overload.size())
                        continue;
                    const CommandParam& p = overload[argIndex];
                    if (hint.empty())
                        hint = p.optional ? "[" + p.name + "]" : "<" + p.name + ">";
                    auto offer = [&](const std::string& v) {
                        if (Matches(str::Lower(v), prefix) && seen.insert(v).second)
                            found.push_back(v);
                    };
                    for (const std::string& v : p.values)
                        offer(v);
                    if (p.target) {
                        for (const char* sel : {"@s", "@p", "@a", "@r", "@e", "@initiator"})
                            offer(sel);
                        for (const std::string& pl : players)
                            offer(!pl.contains(' ') ? pl : "\"" + pl + "\"");
                    }
                }
            }
        }
        std::ranges::sort(found, [&](const std::string& a, const std::string& b) {
            const bool pa = str::Lower(a).starts_with(prefix), pb = str::Lower(b).starts_with(prefix);
            if (pa != pb)
                return pa;
            return str::Lower(a) < str::Lower(b);
        });
        if (found.size() > 300)
            found.resize(300);
        if (found.size() == 1 && str::Lower(found[0]) == prefix)
            found.clear();
        suggestions = std::move(found);
        if (!suggestions.empty())
            hint.clear();
    }

    void ChatLog::ApplyServerCompletion(const std::string& requested, std::vector<std::string> values) {
        if (!serverCompletion || !open || requested != input.substr(0, caret))
            return;
        const size_t space = requested.find_last_of(' ');
        suggestWordStart = space == std::string::npos ? 0 : space + 1;
        // Vanilla returns complete replacement words, including the slash for commands.
        if (values.size() > 300)
            values.resize(300);
        std::erase_if(values, [](const auto& v) {
            return v.empty() || v.size() > 1024 || v.find_first_of("\r\n") != std::string::npos;
        });
        suggestions = std::move(values);
        hint.clear();
        suggestIndex = suggestOffset = 0;
        cycling = false;
        mentionSuggestions = false;
        if (!suggestions.empty()) {
            if (ApplySuggestion(0))
                cycling = true;
        }
    }
    bool ChatLog::ApplySuggestion(size_t index) {
        if (index >= suggestions.size() || suggestWordStart > caret || caret > input.size())
            return false;
        const std::string& value = suggestions[index];
        size_t end = caret;
        if (mentionSuggestions && !cycling) {
            end = mentions::ReplacementEnd(input, suggestWordStart, caret, value);
            // If the cursor is inside another complete roster name, replace that whole name.
            for (const auto& player : players) {
                const size_t match = mentions::MatchAt(input, suggestWordStart, player);
                if (match)
                    end = std::max(end, suggestWordStart + match);
            }
        }
        if (mentions::CharacterCount(input) -
                mentions::CharacterCount(
                    std::string_view(input).substr(suggestWordStart, end - suggestWordStart)) +
                mentions::CharacterCount(value) >
            kMaxInput)
            return false;
        TextEdit::Focused().ReplaceRange(input, caret, suggestWordStart, end, value);
        colorsDirty = true;
        return true;
    }

    bool ChatLog::ChooseVisibleSuggestion(size_t row) {
        if (!open || row >= 10 || suggestOffset + row >= suggestions.size())
            return false;
        suggestIndex = suggestOffset + row;
        if (!ApplySuggestion(suggestIndex))
            return false;
        cycling = true;
        return true;
    }

    bool ChatLog::DragHistory(float guiH, float x, float y, bool pressed, bool down) {
        if (!open) {
            historyDrag.Reset();
            return false;
        }
        const int total = static_cast<int>(lines.size()), page = PageLines();
        const int range = std::max(0, total - page);
        const auto bar = ChatHistoryScrollbar(total, page, scroll, static_cast<float>(layout.lineHeight),
                                              layout.scale, guiH - 60.0f);
        int offset = range - scroll;
        const bool consumed = historyDrag.Update(bar, x, y, pressed, down, offset);
        if (consumed)
            scroll = std::clamp(range - offset, 0, range);
        return consumed;
    }

    ChatLog::Result ChatLog::Type(const std::vector<InputManager::Typed>& typed, float wheel) {
        Result r;
        if (wheel != 0.0f) {
            const int step =
                static_cast<int>(std::lround(wheel > 0 ? std::max(1.0f, wheel) : std::min(-1.0f, wheel)));
            scroll = std::clamp(scroll + step, 0, std::max(0, static_cast<int>(lines.size()) - PageLines()));
        }
        for (const auto& t : typed) {
            if (!t.character && (t.key == Key::Tab) && !suggestions.empty()) {
                if (cycling)
                    suggestIndex = t.shift ? (suggestIndex + suggestions.size() - 1) % suggestions.size()
                                           : (suggestIndex + 1) % suggestions.size();
                if (ApplySuggestion(suggestIndex))
                    cycling = true;
                continue;
            }
            if (!t.character && t.key == Key::Tab && serverCompletion) {
                if (caret)
                    r.completion = input.substr(0, caret);
                continue;
            }
            if (!t.character && (t.key == Key::Up || t.key == Key::Down) && suggestions.size() > 1) {
                const size_t n = suggestions.size();
                suggestIndex = t.key == Key::Down ? (suggestIndex + 1) % n : (suggestIndex + n - 1) % n;
                continue;
            }
            cycling = false;
            {
                TextLimits limits;
                limits.maxChars = kMaxInput;
                limits.accept = [](uint32_t cp) {
                    return cp != 0xA7;
                };
                if (TextEdit::Focused().Apply(t, input, caret, limits)) {
                    Recompute();
                    continue;
                }
            }
            switch (t.key) {
            case Key::Escape:
                r.close = true;
                return r;
            case Key::Enter: {
                r.close = true;
                r.send = !input.empty();
                r.text = input;
                if (r.send) {
                    if (history.empty() || history.back() != input)
                        history.push_back(input);
                    while (history.size() > kMaxHistory)
                        history.erase(history.begin());
                }
                return r;
            }
            case Key::Up:
                Recall(-1);
                break;
            case Key::Down:
                Recall(1);
                break;
            case Key::PageUp:
                scroll = std::clamp(scroll + PageLines() - 1, 0,
                                    std::max(0, static_cast<int>(lines.size()) - PageLines()));
                break;
            case Key::PageDown:
                scroll = std::clamp(scroll - PageLines() + 1, 0,
                                    std::max(0, static_cast<int>(lines.size()) - PageLines()));
                break;
            default:
                break;
            }
            Recompute();
        }
        return r;
    }

    void ChatLog::UpdateColors() const {
        if (!colorsDirty)
            return;
        colorsDirty = false;
        inputColors.assign(input.size(), 'r');
        if (!input.empty() && input[0] == '/') {
            size_t i = 1;
            const auto word = [&] {
                const size_t b = i;
                int depth = 0;
                bool quote = false;
                while (i < input.size() && (quote || depth > 0 || input[i] != ' ')) {
                    const char ch = input[i];
                    if (ch == '"')
                        quote = !quote;
                    else if (!quote && (ch == '[' || ch == '{'))
                        depth++;
                    else if (!quote && (ch == ']' || ch == '}') && depth > 0)
                        depth--;
                    i++;
                }
                return std::pair<size_t, size_t>(b, i);
            };
            while (i < input.size() && input[i] == ' ')
                i++;
            const auto head = word();
            const std::string name = str::Lower(input.substr(head.first, head.second - head.first));
            size_t maxArgs = 0;
            bool known = commands.empty();
            for (const CommandInfo& ci : commands)
                if (str::Lower(ci.name) == name) {
                    known = true;
                    for (const auto& o : ci.overloads)
                        maxArgs = std::max(maxArgs, o.size());
                }
            static const char kCycle[5] = {'b', 'e', 'a', 'd', '6'};
            if (!known) {
                for (size_t k = 1; k < input.size(); k++)
                    inputColors[k] = 'c';
            } else {
                size_t index = 0;
                while (i < input.size()) {
                    while (i < input.size() && input[i] == ' ')
                        i++;
                    if (i >= input.size())
                        break;
                    const auto arg = word();
                    const char col = (!commands.empty() && index >= maxArgs) ? 'c' : kCycle[index % 5];
                    for (size_t k = arg.first; k < arg.second; k++)
                        inputColors[k] = col;
                    index++;
                }
            }
        }
        if (open && !input.empty() && input.front() != '/' && input.contains('@')) {
            for (size_t i = 0; i < input.size(); ++i) {
                if (input[i] != '@' || !mentions::Boundary(input, i))
                    continue;
                size_t n = mentions::MatchAt(input, i, localPlayer);
                for (const auto& name : players)
                    n = std::max(n, mentions::MatchAt(input, i, name));
                if (n) {
                    std::fill_n(inputColors.begin() + i, n, 'e');
                    i += n - 1;
                }
            }
            if (mentionSuggestions && suggestWordStart <= caret)
                std::fill(inputColors.begin() + suggestWordStart, inputColors.begin() + caret, 'e');
        }
    }

    void ChatLog::Fill(HudState& s, uint64_t tick, uint64_t nowMs, bool preview) const {
        s.chatOpen = open;
        s.chatLines.clear();
        s.rawChat.clear();
        for (auto it = messages.rbegin(); it != messages.rend() && s.rawChat.size() < 50; ++it) {
            if (it->added > tick)
                continue; // restored history is not a new HUD notification
            const double age = static_cast<double>(tick - it->added) / 20.0;
            if (age > 60.0)
                continue;
            s.rawChat.push_back({it->raw, it->id, age});
        }
        const int maxLines = open || preview ? PageLines() : std::max(1, layout.unfocusedLines);
        s.chatScale = layout.scale;
        s.chatWrapWidth = WrapWidth();
        s.chatLineHeight = layout.lineHeight;
        s.chatPageLines = maxLines;
        s.chatTextAlpha = layout.textAlpha;
        s.chatBackgroundAlpha = layout.backgroundAlpha;
        const int total = static_cast<int>(lines.size());
        for (int i = 0; i < maxLines && i + scroll < total; i++) {
            const Line& l = lines[static_cast<size_t>(total - 1 - (i + scroll))];
            const double age = static_cast<double>(tick - std::min(tick, l.added));
            float d = 1.0f;
            if (!open && !preview) {
                if (age >= 200.0)
                    continue;
                d = static_cast<float>(std::clamp((1.0 - age / 200.0) * 10.0, 0.0, 1.0));
                d *= d;
            }
            HudState::ChatLine v;
            v.text = l.text;
            v.alpha = d;
            v.row = i;
            if (l.fontVersion != (font.Version() ^ (McFont::JavaMetrics() ? 0x40000000u : 0u))) {
                l.urlClicks.clear();
                l.coordinateClicks.clear();
                l.coordinateClicksReady = false;
                for (const UrlSpan& u : l.urls) {
                    const std::string full = u.url.starts_with("www.") ? "https://" + u.url : u.url;
                    l.urlClicks.push_back({font.Width(l.text.substr(0, u.begin)),
                                           font.Width(l.text.substr(u.begin, u.end - u.begin)),
                                           "url:" + full});
                }
                for (const auto& action : l.actions) {
                    const float x = font.Width(l.text.substr(0, action.begin));
                    const float end = font.Width(l.text.substr(0, action.end));
                    if (end > x)
                        l.urlClicks.push_back({x, end - x, action.command});
                }
                l.fontVersion = font.Version() ^ (McFont::JavaMetrics() ? 0x40000000u : 0u);
            }
            v.clicks = l.urlClicks;
            if (open) {
                if (!l.coordinateClicksReady) {
                    for (const Coordinate& c : FindCoordinates(l.text)) {
                        size_t b = c.begin, e = c.end;
                        if (b > 0 && l.text[b - 1] == '[')
                            b--;
                        if (e < l.text.size() && l.text[e] == ']')
                            e++;
                        l.coordinateClicks.push_back({font.Width(l.text.substr(0, b)),
                                                      font.Width(l.text.substr(b, e - b)), c.command});
                    }
                    l.coordinateClicksReady = true;
                }
                v.clicks.insert(v.clicks.end(), l.coordinateClicks.begin(), l.coordinateClicks.end());
            }
            s.chatLines.push_back(std::move(v));
        }
        s.chatScrolled = scroll > 0;
        s.chatTotalLines = total;
        s.chatScroll = scroll;
        s.chatInput = input;
        s.chatCaret = static_cast<int>(caret);
        {
            size_t c = 0, a = 0, b = 0;
            TextEdit::Focused().State(input, c, a, b);
            s.chatSelStart = static_cast<int>(a);
            s.chatSelEnd = static_cast<int>(b);
        }
        s.chatCaretVisible = ((nowMs - openedAt) / 300) % 2 == 0;
        UpdateColors();
        s.chatColors = inputColors;
        s.chatSuggestions.clear();
        s.chatSuggestSelected = -1;
        s.chatSuggestStart = static_cast<int>(suggestWordStart);
        s.chatHint = hint;
        s.chatGhost.clear();
        s.chatSuggestMore[0] = s.chatSuggestMore[1] = false;
        if (open && !suggestions.empty()) {
            const size_t window = 10;
            if (suggestIndex < suggestOffset)
                suggestOffset = suggestIndex;
            else if (suggestIndex >= suggestOffset + window)
                suggestOffset = suggestIndex - window + 1;
            suggestOffset =
                std::min(suggestOffset, suggestions.size() > window ? suggestions.size() - window : 0);
            const size_t first = suggestOffset;
            for (size_t i = first; i < suggestions.size() && i < first + window; i++)
                s.chatSuggestions.push_back(suggestions[i]);
            s.chatSuggestMore[0] = first > 0;
            s.chatSuggestMore[1] = first + window < suggestions.size();
            const std::string typed = input.substr(suggestWordStart, caret - suggestWordStart);
            const std::string& chosen = suggestions[suggestIndex];
            if (chosen.size() > typed.size() &&
                str::Lower(chosen.substr(0, typed.size())) == str::Lower(typed) && caret == input.size())
                s.chatGhost = chosen.substr(typed.size());
            else
                s.chatGhost.clear();
            s.chatSuggestSelected = static_cast<int>(suggestIndex - first);
        }
    }
}
