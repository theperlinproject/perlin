#pragma once
#include "client/ui/UiLayout.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>

namespace perlin::ui {
    template <class Match> const LNode* findNodeIf(const LNode& node, const Match& match) {
        if (match(node)) {
            return &node;
        }
        for (const auto& kid : node.kids) {
            if (const LNode* found = findNodeIf(*kid, match)) {
                return found;
            }
        }
        return nullptr;
    }

    // The toggles and text boxes of a pack's screen that the game knows nothing about.
    class PackWidgets {
    public:
        // The scene id of such a widget, or nothing for another control.
        static std::string command(const LNode& node);
        // Whether the game, and not the pack's screen, decides the state of this toggle.
        static bool ownedByGame(const LNode& toggle, const UiData& data);

        // Flips a toggle or starts typing in a text box. False when the screen has no such widget.
        bool press(const LNode& screen, std::string_view command);
        static const LNode* find(const LNode& screen, std::string_view command);
        // Whether a toggle was last pressed on.
        bool isOn(std::string_view command) const;
        void turnOff(std::string_view command);
        bool stopEditing();
        bool editing() const {
            return !box.empty();
        }
        std::string& editedText() {
            return typed[box];
        }
        size_t editLimit() const {
            return limit;
        }
        // Shows a change to editedText in the pack's screen.
        void applyEdit();
        void readText(const LNode& node, std::string& text, bool& focused) const;

        bool changed() const {
            return !properties.empty();
        }
        void clear();
        // The engine evaluates faster without this hook. True when it was missing, and the caller
        // has to drop what was evaluated without it.
        bool bind(UiServices& services) const;

    private:
        // Properties and typed text by control path.
        std::map<std::string, Vars, std::less<>> properties;
        std::unordered_map<std::string, std::string> typed;
        std::string box, label, property;
        size_t limit = 0;
    };
}
