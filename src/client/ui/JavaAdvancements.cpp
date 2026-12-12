#include "client/ui/JavaAdvancements.hpp"

#include "client/ui/SceneKit.hpp"
#include "network/java/1.20.1/Java1201Play.hpp"

#include <algorithm>
#include <cmath>

namespace perlin::ui {
    namespace {
        constexpr float kLeft = 10;
        constexpr float kTop = 34;
        constexpr float kFooter = 63;
        constexpr float kRadius = 11;

        bool Inside(float x, float y, float width, float height, float margin) {
            return x >= kLeft + margin && x <= width - kLeft - margin && y >= kTop + margin &&
                   y <= height - kFooter - margin;
        }

        float Constrain(float offset, float first, float last, float low, float high) {
            if (last - first <= high - low)
                return std::floor((low + high - first - last) * .5f);

            return std::clamp(offset, high - last, low - first);
        }

        void Connector(SceneBuilder& builder, float x1, float y1, float x2, float y2, float w, float h) {
            const float left = std::max(kLeft, std::min(x1, x2));
            const float right = std::min(w - kLeft, std::max(x1, x2));
            const float top = std::max(kTop, std::min(y1, y2));
            const float bottom = std::min(h - kFooter, std::max(y1, y2));
            if (right < left || bottom < top)
                return;

            kit::Rect(builder, left - 1, top - 1, right - left + 3, bottom - top + 3, "#101113", "1");
            kit::Rect(builder, left, top, right - left + 1, bottom - top + 1, "#ccd1d9", "2");
        }

        const char* FrameColor(const java::v763::AdvancementNode& node) {
            if (!node.total || node.completed < node.total)
                return "#747880";

            using java::v763::AdvancementFrame;
            if (node.frame == AdvancementFrame::Challenge)
                return "#ce75ff";
            if (node.frame == AdvancementFrame::Goal)
                return "#8ddb71";
            return "#ffcd58";
        }
    }

    bool AdvancementPanel::Update(std::shared_ptr<const java::v763::AdvancementTree> snapshot, int width,
                                  int height, float x, float y, bool pressed, bool down, float wheel) {
        const bool resized = guiW != width || guiH != height;
        const bool changed = resized || tree != snapshot;
        const float oldX = offsetX;
        const float oldY = offsetY;
        const int oldHover = hovered;

        guiW = width;
        guiH = height;
        hovered = -1;
        if (changed) {
            if (resized || !tree || tree->tabs.empty() || snapshot->tabs.empty() ||
                tree->tabs[tree->selected].first != snapshot->tabs[snapshot->selected].first) {
                dragging = false;
                offsetX = kLeft + 20;
                offsetY = (kTop + guiH - kFooter) * .5f;
                if (!snapshot->nodes.empty()) {
                    offsetX -= snapshot->nodes.front().x;
                    offsetY -= snapshot->nodes.front().y;
                }
            }

            tree = std::move(snapshot);
        }

        if (tree->nodes.empty())
            return changed;

        const bool inside = Inside(x, y, guiW, guiH, 0);
        if (!down)
            dragging = false;
        else if (pressed)
            dragging = inside;
        else if (dragging) {
            offsetX += x - previousX;
            offsetY += y - previousY;
        }
        previousX = x;
        previousY = y;
        if (inside)
            offsetY += wheel * 27;

        using java::v763::AdvancementNode;
        const auto horizontal = std::ranges::minmax_element(tree->nodes, {}, &AdvancementNode::x);
        const auto vertical = std::ranges::minmax_element(tree->nodes, {}, &AdvancementNode::y);
        offsetX = Constrain(offsetX, horizontal.min->x, horizontal.max->x, kLeft + 16, guiW - kLeft - 16);
        offsetY = Constrain(offsetY, vertical.min->y, vertical.max->y, kTop + 16, guiH - kFooter - 16);

        for (size_t i = 0; i < tree->nodes.size(); ++i) {
            const auto& node = tree->nodes[i];
            const float cx = node.x + offsetX;
            const float cy = node.y + offsetY;
            if (Inside(cx, cy, guiW, guiH, kRadius) && std::abs(cx - x) <= kRadius &&
                std::abs(cy - y) <= kRadius)
                hovered = static_cast<int>(i);
        }

        return changed || oldX != offsetX || oldY != offsetY || oldHover != hovered;
    }

    SceneDoc AdvancementPanel::Draw(const std::string& title, const std::string& empty,
                                    const std::string& done) const {
        SceneDoc doc;
        doc.scene.theme = Theme::List;
        SceneBuilder builder(doc.scene.nodes);
        kit::Dim(builder, guiW, guiH, 160);
        kit::Rect(builder, kLeft - 2, kTop - 2, guiW - 2 * kLeft + 4, guiH - kFooter - kTop + 4, "#77797b");
        kit::Rect(builder, kLeft, kTop, guiW - 2 * kLeft, guiH - kFooter - kTop, "#25292d");
        kit::Button(builder, "listdone", guiW * .5f - 80, guiH - 26, 160, kit::Plain(done));

        if (tree->tabs.size() > 1) {
            kit::Button(builder, "previous_tab", kLeft, 6, 24, kit::Plain("<"));
            kit::Button(builder, "next_tab", guiW - kLeft - 24, 6, 24, kit::Plain(">"));
        }
        const auto heading = tree->tabs.empty() ? title : tree->tabs[tree->selected].second;
        kit::Label(builder, 36, 12, guiW - 72, "row head clip", kit::Formatted(heading), "3");
        if (tree->nodes.empty()) {
            kit::Label(builder, 0, guiH * .5f, guiW, "row head", kit::Plain(empty));
            return doc;
        }

        for (const auto& node : tree->nodes) {
            if (node.parent < 0)
                continue;

            const auto& parent = tree->nodes[node.parent];
            const float x1 = offsetX + parent.x;
            const float y1 = offsetY + parent.y;
            const float x2 = offsetX + node.x;
            const float y2 = offsetY + node.y;
            const float turn = x1 + 14;
            Connector(builder, x1, y1, turn, y1, guiW, guiH);
            Connector(builder, turn, y1, turn, y2, guiW, guiH);
            Connector(builder, turn, y2, x2, y2, guiW, guiH);
        }

        for (size_t i = 0; i < tree->nodes.size(); ++i) {
            const auto& node = tree->nodes[i];
            const float x = offsetX + node.x;
            const float y = offsetY + node.y;
            if (!Inside(x, y, guiW, guiH, kRadius))
                continue;

            const bool focus = static_cast<int>(i) == hovered;
            kit::Rect(builder, x - 12, y - 12, 24, 24, focus ? "#ffffff" : "#101113", "3");
            kit::Rect(builder, x - 11, y - 11, 22, 22, FrameColor(node), "3");
            kit::Rect(builder, x - 9, y - 9, 18, 18, "#34383f", "3");
            if (!node.icon.empty())
                kit::Item(builder, x - 8, y - 8, 16, 16, node.icon + ";0", "4");
        }

        const auto& selected = tree->nodes[hovered < 0 ? 0 : hovered];
        std::string label = selected.title;
        if (selected.total)
            label += " (" + std::to_string(selected.completed) + "/" + std::to_string(selected.total) + ")";

        kit::Label(builder, kLeft, guiH - 56, guiW - 2 * kLeft, "row head clip",
                   kit::Formatted(label, FrameColor(selected)), "4");
        kit::Label(builder, kLeft, guiH - 44, guiW - 2 * kLeft, "row head clip",
                   kit::Formatted(selected.description), "4");
        return doc;
    }
}
