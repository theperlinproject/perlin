#pragma once
#include "client/systems/input/InputManager.hpp"
#include "network/java/JavaChat.hpp"
#include "client/ui/Scrollbar.hpp"
#include "client/systems/model/CommandInfo.hpp"
#include "client/systems/model/HudState.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::ui {
    class McFont;
    class ChatLog {
        const McFont& font;

    public:
        ChatLog();
        explicit ChatLog(const McFont& font);
        static constexpr int kWidth = 320;
        static constexpr int kMaxLines = 100;
        static constexpr int kMaxHistory = 100;
        static constexpr int kMaxInput = 256;

        struct Layout {
            int width = 320;
            float scale = 1.0f;
            int lineHeight = 9;
            int focusedLines = 20;
            int unfocusedLines = 10;
            float textAlpha = 1.0f;
            float backgroundAlpha = 0.5f;
        };
        void SetLayout(const Layout& next);
        void SetVisibilityExpressions(const std::vector<std::string>& expressions);

        void AddMessage(const std::string& text, uint64_t tick);
        void AddRichMessage(java::RichChat message, uint64_t tick);
        void Clear() {
            lines.clear();
            messages.clear();
            scroll = 0;
        }
        std::vector<std::string> RecentLines(size_t count) const {
            std::vector<std::string> out;
            const size_t from = lines.size() > count ? lines.size() - count : 0;
            for (size_t i = from; i < lines.size(); i++)
                out.push_back(lines[i].text);
            return out;
        }
        void SetCommands(std::vector<CommandInfo> list) {
            commands = std::move(list);
            Recompute();
        }
        void SetPlayers(std::vector<std::string> names);
        void SetLocalPlayer(std::string_view name) {
            if (localPlayer != name) {
                localPlayer = name;
                colorsDirty = true;
            }
        }
        bool ChooseVisibleSuggestion(size_t row);
        struct Coordinate {
            size_t begin = 0, end = 0;
            std::string command, x, y, z;
        };
        static std::vector<Coordinate> FindCoordinates(const std::string& line);
        static std::vector<std::string> FindUrls(const std::string& text);

        void Open(const std::string& prefill, uint64_t nowMs);
        void Close();
        bool IsOpen() const {
            return open;
        }
        void UseServerCompletion(bool enabled) {
            if (serverCompletion != enabled) {
                serverCompletion = enabled;
                Recompute();
            }
        }
        void ApplyServerCompletion(const std::string& requested, std::vector<std::string> values);

        struct Result {
            bool close = false;
            bool send = false;
            std::string text;
            std::string completion;
        };
        Result Type(const std::vector<InputManager::Typed>& typed, float wheel);
        bool DragHistory(float guiH, float x, float y, bool pressed, bool down);
        void CancelHistoryDrag() {
            historyDrag.Reset();
        }

        void Fill(HudState& s, uint64_t tick, uint64_t nowMs, bool preview = false) const;

        std::vector<std::string> Wrap(const std::string& text, int width) const;

    private:
        struct UrlSpan {
            size_t begin = 0, end = 0;
            std::string url;
        };
        struct Line {
            std::string text;
            uint64_t added;
            std::vector<UrlSpan> urls;
            std::vector<java::ChatAction> actions;
            mutable uint32_t fontVersion = 0;
            mutable bool coordinateClicksReady = false;
            mutable std::vector<HudState::ChatLine::Click> urlClicks, coordinateClicks;
        };
        int WrapWidth() const {
            return std::max(1, static_cast<int>(layout.width / layout.scale));
        }
        int PageLines() const {
            return std::max(1, layout.focusedLines);
        }
        void AppendWrapped(const std::string& text, uint64_t tick,
                           const std::vector<java::ChatAction>& actions = {});
        void Rewrap();
        void Insert(uint32_t codepoint);
        void Erase(bool forward, bool word);
        void MoveCaret(int delta, bool word);
        void Recall(int direction);
        void Recompute();
        void UpdateColors() const;
        bool ApplySuggestion(size_t index);
        std::vector<CommandInfo> commands;
        std::vector<std::string> players;
        std::string localPlayer;
        std::vector<std::string> suggestions;
        size_t suggestIndex = 0, suggestWordStart = 0;
        mutable size_t suggestOffset = 0;
        std::string hint;
        bool cycling = false;
        bool serverCompletion = false;
        bool mentionSuggestions = false;
        mutable bool colorsDirty = true;
        mutable std::string inputColors;

        Layout layout;
        struct Message {
            std::string text, raw;
            uint64_t added, id;
            std::vector<java::ChatAction> actions;
            std::vector<uint8_t> signature;
        };
        uint64_t messageId = 0;
        std::vector<std::string> visibilityExpressions;
        std::deque<Message> messages;
        std::deque<Line> lines;
        std::vector<std::string> history;
        int historyIndex = -1;
        std::string draft;
        std::string input;
        size_t caret = 0;
        int scroll = 0;
        ScrollbarDrag historyDrag;
        bool open = false;
        uint64_t openedAt = 0;
    };
}
