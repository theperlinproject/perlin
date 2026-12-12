#pragma once
#include "client/systems/replay/Timeline.hpp"
#include <cstddef>
#include <deque>
#include <optional>
#include <utility>

namespace perlin::replay {
    class EditorHistory {
    public:
        bool CanUndo() const {
            return !undo.empty();
        }
        bool CanRedo() const {
            return !redo.empty();
        }
        bool Record(Timeline before, const Timeline& after) {
            if (before == after)
                return false;
            Push(undo, std::move(before));
            redo.clear();
            return true;
        }
        std::optional<Timeline> Undo(Timeline current) {
            return Apply(undo, redo, std::move(current));
        }
        std::optional<Timeline> Redo(Timeline current) {
            return Apply(redo, undo, std::move(current));
        }

    private:
        static constexpr std::size_t kLimit = 32;
        std::deque<Timeline> undo, redo;
        static void Push(std::deque<Timeline>& list, Timeline state) {
            if (list.size() == kLimit)
                list.pop_front();
            list.push_back(std::move(state));
        }
        static std::optional<Timeline> Apply(std::deque<Timeline>& from, std::deque<Timeline>& to,
                                             Timeline state) {
            if (from.empty())
                return {};
            Push(to, std::move(state));
            Timeline previous = std::move(from.back());
            from.pop_back();
            return previous;
        }
    };
}
