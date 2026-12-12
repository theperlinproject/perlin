#include "network/java/JavaChat.hpp"

namespace perlin::java {
    void AppendChat(const json::Value& v, ChatStyle inherited, ChatStyle& written, std::string& out,
                    int depth, std::vector<ChatAction>* actions, std::string action) {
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
                {"commands.generic.permission", "You do not have permission to use this command."},
                {"commands.generic.notFound", "Unknown command"},
                {"commands.generic.player.notFound", "Player not found"},
                {"commands.generic.usage", "Usage: %s"},
                {"command.unknown.command", "Unknown or incomplete command"},
                {"command.unknown.argument", "Incorrect argument for command"},
                {"command.context.parse_error", "%s at position %s: %s"},
                {"command.context.here", "<--[HERE]"},
                {"commands.op.success", "Made %s a server operator"},
                {"commands.op.failed", "That player is already a server operator"},
                {"commands.deop.success", "Removed operator status from %s"},
                {"commands.deop.failed", "That player is not a server operator"},
                {"commands.gamemode.success.self", "Set own game mode to %s"},
                {"commands.gamemode.success.other", "Set %s's game mode to %s"},
                {"gameMode.changed", "Your game mode has been updated to %s"},
                {"gameMode.adventure", "Adventure Mode"},
                {"gameMode.creative", "Creative Mode"},
                {"gameMode.hardcore", "Hardcore Mode!"},
                {"gameMode.spectator", "Spectator Mode"},
                {"gameMode.survival", "Survival Mode"},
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
            const auto* fallback = v.Find("fallback");
            if (entry != std::end(messages) || (fallback && fallback->IsString())) {
                const std::string_view pattern =
                    entry != std::end(messages) ? entry->pattern : fallback->string;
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

    // Java limits are measured in UTF-16 units. Strip disallowed characters before truncating.
    std::optional<std::string> OutgoingChat(std::string_view message, size_t limit) {
        std::string text;
        text.reserve(message.size());
        for (size_t i = 0; i < message.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(message[i]);
            if (c < 0x20 || c == 0x7f)
                continue;
            if (c == 0xc2 && i + 1 < message.size() && static_cast<unsigned char>(message[i + 1]) == 0xa7) {
                ++i;
                continue;
            }
            text.push_back(static_cast<char>(c));
        }
        const auto first = text.find_first_not_of(' ');
        if (first == std::string::npos)
            return std::nullopt;
        text = text.substr(first, text.find_last_not_of(' ') - first + 1);
        size_t units = 0, end = 0;
        while (end < text.size()) {
            const unsigned char c = static_cast<unsigned char>(text[end]);
            const size_t len = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4, width = len == 4 ? 2 : 1;
            if (units + width > limit || end + len > text.size())
                break;
            units += width;
            end += len;
        }
        text.resize(end);
        if (text.empty())
            return std::nullopt;
        return text;
    }
}
