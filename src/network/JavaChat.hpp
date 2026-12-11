#pragma once
#include <optional>
#include "util/JsonValue.hpp"
#include "network/JavaLegacyText.hpp"
#include <array>
#include <string_view>
#include <vector>
#include <algorithm>

namespace perlin::java {
    struct ChatStyle {
        char color = 'f';
        bool obfuscated = false, bold = false, strike = false, underline = false, italic = false;
        bool operator==(const ChatStyle&) const = default;
    };
    inline void Code(std::string& out, char c) {
        out += "\xc2\xa7";
        out += DisplayCode(c);
    }
    inline bool Styled(const ChatStyle& s) {
        return s.obfuscated || s.bold || s.strike || s.underline || s.italic;
    }
    inline void WriteStyle(std::string& out, const ChatStyle& s) {
        Code(out, s.color);
        if (s.obfuscated)
            Code(out, 'k');
        if (s.bold)
            Code(out, 'l');
        if (s.strike)
            Code(out, 'm');
        if (s.underline)
            Code(out, 'n');
        if (s.italic)
            Code(out, 'o');
    }
    inline ChatStyle Style(const json::Value& v, ChatStyle s) {
        if (const auto* c = v.Find("color"); c && c->IsString()) {
            static constexpr std::string_view colors[] = {
                "black", "dark_blue",    "dark_green", "dark_aqua", "dark_red", "dark_purple",
                "gold",  "gray",         "dark_gray",  "blue",      "green",    "aqua",
                "red",   "light_purple", "yellow",     "white"};
            if (c->string == "reset")
                s = {};
            else
                for (size_t i = 0; i < std::size(colors); i++)
                    if (c->string == colors[i])
                        s.color = "0123456789abcdef"[i];
        }
        if (auto* p = v.Find("obfuscated"))
            s.obfuscated = p->BoolOr(s.obfuscated);
        if (auto* p = v.Find("bold"))
            s.bold = p->BoolOr(s.bold);
        if (auto* p = v.Find("strikethrough"))
            s.strike = p->BoolOr(s.strike);
        if (auto* p = v.Find("underlined"))
            s.underline = p->BoolOr(s.underline);
        if (auto* p = v.Find("italic"))
            s.italic = p->BoolOr(s.italic);
        return s;
    }
    struct ChatAction {
        size_t begin = 0, end = 0;
        std::string command;
    };
    struct RichChat {
        std::string text;
        std::vector<ChatAction> actions;
        std::vector<uint8_t> signature;
        bool deleted = false;
    };
    inline std::string ClickAction(const json::Value& v, std::string inherited) {
        const auto* click = v.Find("clickEvent");
        if (!click)
            return inherited;
        const auto *kind = click->Find("action"), *value = click->Find("value");
        if (!kind || !value || !kind->IsString())
            return inherited;
        if (kind->string == "change_page" && value->IsNumber()) {
            const double n = value->number;
            if (n >= 1 && n <= 2147483647 && n == static_cast<int>(n))
                return "java:page:" + std::to_string(static_cast<int>(n));
            return {};
        }
        if (!value->IsString())
            return inherited;
        const auto& s = value->string;
        if (s.empty() || s.size() > 4096 ||
            std::ranges::any_of(s, [](unsigned char c) { return c < 32 || c == 127; }))
            return {};
        if (kind->string == "open_url" && (s.starts_with("https://") || s.starts_with("http://")) &&
            !s.contains(' '))
            return "url:" + s;
        // GuiScreen.handleComponentClick: RUN_COMMAND sends the value as a chat message
        // (C01 keeps 100 characters), SUGGEST_COMMAND replaces the chat input.
        if (kind->string == "run_command")
            return "java:run:" + s;
        if (kind->string == "suggest_command")
            return "java:suggest:" + s;
        if (kind->string == "change_page")
            return "java:page:" + s;
        // Do not execute local file actions or unsupported component events.
        return {};
    }
    inline void AppendChat(const json::Value& v, ChatStyle inherited, ChatStyle& written, std::string& out,
                           int depth = 0, std::vector<ChatAction>* actions = nullptr,
                           std::string action = {}) {
        if (depth > 32 || out.size() > 65536)
            return;
        auto literal = [&](std::string_view value, ChatStyle style) {
            if (value.empty())
                return;
            if (style != written) {
                if (Styled(written))
                    Code(out, 'r');
                WriteStyle(out, style);
                written = style;
            }
            const size_t begin = out.size();
            out += LegacyDisplayText(value, Styled(style));
            if (actions && !action.empty() && actions->size() < 4096) {
                if (!actions->empty() && actions->back().end == begin && actions->back().command == action)
                    actions->back().end = out.size();
                else
                    actions->push_back({begin, out.size(), action});
            }
            // Legacy formatting inside a literal can change the active style.
            if (value.find("\xc2\xa7") != std::string_view::npos) {
                Code(out, 'r');
                WriteStyle(out, style);
                written = style;
            }
        };
        if (v.IsString()) {
            literal(v.string, inherited);
            return;
        }
        if (v.IsArray()) {
            if (v.array.empty())
                return;
            auto parent = Style(v.array.front(), inherited);
            const auto parentAction = ClickAction(v.array.front(), action);
            for (const auto& x : v.array)
                AppendChat(x, parent, written, out, depth + 1, actions, parentAction);
            return;
        }
        if (!v.IsObject())
            return;
        const auto style = Style(v, inherited);
        action = ClickAction(v, std::move(action));
        if (auto* text = v.Find("text"); text && text->IsString())
            literal(text->string, style);
        if (auto* translate = v.Find("translate"); translate && translate->IsString()) {
            const auto* args = v.Find("with");
            const auto arg = [&](size_t i) {
                if (args && args->IsArray() && i < args->array.size())
                    AppendChat(args->array[i], style, written, out, depth + 1, actions, action);
            };
            const auto key = std::string_view(translate->string);
            struct Template {
                std::string_view key, pattern;
            };
            static constexpr Template messages[] = {
                {"chat.type.text", "<%s> %s"},
                {"chat.type.announcement", "[%s] %s"},
                {"tile.bed.notValid", "Your home bed was missing or obstructed"},
                {"tile.bed.noSleep", "You can only sleep at night"},
                {"tile.bed.notSafe", "You may not rest now, there are monsters nearby"},
                {"tile.bed.occupied", "This bed is occupied"},
                {"chat.type.emote", "* %s %s"},
                {"chat.type.admin", "[%s: %s]"},
                {"multiplayer.player.joined", "%s joined the game"},
                {"multiplayer.player.joined.renamed", "%s (formerly known as %s) joined the game"},
                {"multiplayer.player.left", "%s left the game"},
                {"commands.message.display.outgoing", "You whisper to %s: %s"},
                {"commands.message.display.incoming", "%s whispers to you: %s"},
                {"disconnect.genericReason", "%s"},
                {"disconnect.timeout", "Timed out"},
                {"disconnect.closed", "Connection closed"},
                {"disconnect.loginFailedInfo", "Failed to login: %s"},
                {"death.attack.generic", "%1$s died"},
                {"death.attack.player", "%1$s was slain by %2$s"},
                {"death.attack.mob", "%1$s was slain by %2$s"},
                {"death.attack.player.item", "%1$s was slain by %2$s using %3$s"},
                {"death.attack.arrow", "%1$s was shot by %2$s"},
                {"death.attack.fall", "%1$s hit the ground too hard"},
                {"death.attack.outOfWorld", "%1$s fell out of the world"},
                {"death.attack.lava", "%1$s tried to swim in lava"},
                {"death.attack.drown", "%1$s drowned"},
                {"death.attack.inWall", "%1$s suffocated in a wall"},
            };
            auto entry = std::ranges::find(messages, key, &Template::key);
            if (entry != std::end(messages)) {
                const auto pattern = entry->pattern;
                size_t start = 0, nextArg = 0;
                for (size_t i = 0; i < pattern.size();) {
                    if (pattern[i] != '%') {
                        ++i;
                        continue;
                    }
                    literal(pattern.substr(start, i - start), style);
                    size_t j = i + 1, index = 0;
                    if (j < pattern.size() && pattern[j] == '%') {
                        literal("%", style);
                        i = j + 1;
                        start = i;
                        continue;
                    }
                    while (j < pattern.size() && pattern[j] >= '0' && pattern[j] <= '9') {
                        index = index * 10 + size_t(pattern[j] - '0');
                        ++j;
                    }
                    if (j < pattern.size() && pattern[j] == '$' && index && j + 1 < pattern.size() &&
                        pattern[j + 1] == 's') {
                        arg(index - 1);
                        i = j + 2;
                    } else if (j == i + 1 && j < pattern.size() && pattern[j] == 's') {
                        arg(nextArg++);
                        i = j + 1;
                    } else {
                        literal("%", style);
                        ++i;
                    }
                    start = i;
                }
                literal(pattern.substr(start), style);
            } else {
                literal(key, style);
                if (args && args->IsArray())
                    for (size_t i = 0; i < args->array.size(); i++) {
                        literal(" ", style);
                        arg(i);
                    }
            }
        }
        if (auto* extra = v.Find("extra"); extra && extra->IsArray())
            for (const auto& x : extra->array)
                AppendChat(x, style, written, out, depth + 1, actions, action);
    }
    inline RichChat ReadRichChat(std::string_view raw) {
        json::Value value;
        std::string error;
        RichChat result;
        if (!json::Value::Parse(raw, value, error)) {
            result.text = LegacyDisplayText(raw);
            return result;
        }
        ChatStyle active;
        AppendChat(value, {}, active, result.text, 0, &result.actions);
        return result;
    }
    inline RichChat ReadBookPage(std::string_view raw) {
        json::Value value;
        std::string error;
        RichChat result;
        if (!json::Value::Parse(raw, value, error)) {
            result.text = LegacyDisplayText(raw);
            return result;
        }
        ChatStyle base;
        base.color = '0';
        ChatStyle active = base;
        AppendChat(value, base, active, result.text, 0, &result.actions);
        return result;
    }
    inline std::string ChatText(std::string_view raw) {
        json::Value value;
        std::string error;
        if (!json::Value::Parse(raw, value, error))
            return LegacyDisplayText(raw);
        std::string result;
        ChatStyle active;
        AppendChat(value, {}, active, result);
        return result;
    }
    std::optional<std::string> OutgoingChat(std::string_view message, size_t limit = 100);
}
