#pragma once
#include <optional>
#include "util/JsonValue.hpp"
#include "network/java/JavaLegacyText.hpp"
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
        if (s.empty() || s.size() > 4096 || std::ranges::any_of(s, [](unsigned char c) {
                return c < 32 || c == 127;
            }))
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
    void AppendChat(const json::Value& v, ChatStyle inherited, ChatStyle& written, std::string& out,
                    int depth = 0, std::vector<ChatAction>* actions = nullptr, std::string action = {});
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
