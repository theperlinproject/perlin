#include "client/ui/layout/Evaluator.hpp"
#include "client/ui/layout/Dimensions.hpp"
#include "client/ui/UiLayout.hpp"
#include "client/ui/BackdropPolicy.hpp"
#include "client/ui/LabelText.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/UiExpr.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <bit>
#include <initializer_list>
#include <optional>
#include <unordered_map>

namespace perlin::ui::layout {
    void Evaluator::Measure(LNode& n, float pw, float ph, float fillW, float fillH, float sibW, float sibH,
                            bool viewport) {
        const std::array<float, 7> inputs{pw, ph, fillW, fillH, sibW, sibH, viewport ? 1.0f : 0.0f};
        if (n.measured &&
            std::equal(inputs.begin(), inputs.end(), n.measureInputs.begin(), [](float a, float b) {
                return a == b || (std::isnan(a) && std::isnan(b));
            }))
            return;
        n.measured = true;
        n.measureInputs = inputs;
        n.dependsW = n.dependsH = false;
        const bool isStack = n.type == "stack_panel";
        const bool isGrid = n.type == "grid";

        Dim wd, hd;
        SizeSpecs(n, wd, hd);
        if (viewport) {
            wd = {{Term::Px, pw, 1}};
            hd = {{Term::Px, ph, 1}};
        }
        n.dependsW = UsesParent(wd) || UsesKind(wd, Term::Default);
        n.dependsH = UsesParent(hd) || UsesKind(hd, Term::Default);

        float intrinsicW = kUnknown, intrinsicH = kUnknown;
        Intrinsic(n, pw, wd, intrinsicW, intrinsicH);

        float w = kUnknown, h = kUnknown;
        auto resolve = [&]() {
            DimContext cw, ch;
            cw.parent = pw;
            ch.parent = ph;

            cw.parentX = ch.parentX = w;
            cw.parentY = ch.parentY = h;
            cw.fill = fillW;
            ch.fill = fillH;
            cw.sibling = sibW;
            ch.sibling = sibH;
            cw.intrinsic = intrinsicW;
            ch.intrinsic = intrinsicH;
            cw.defaultValue = pw;
            ch.defaultValue = ph;
            for (int pass = 0; pass < 2; ++pass) {
                cw.parentX = w;
                cw.parentY = h;
                if (!Known(w) && EvalDim(wd, cw, w) && !viewport)
                    ClampSize(n, pw, ph, w, h, 0);
                ch.parentX = w;
                ch.parentY = h;
                if (!Known(h) && EvalDim(hd, ch, h) && !viewport)
                    ClampSize(n, pw, ph, w, h, 1);
            }
        };
        resolve();

        if (!viewport)
            ClampSize(n, pw, ph, w, h);
        const bool wKnown0 = Known(w), hKnown0 = Known(h);
        const float w0 = w, h0 = h;

        const bool needsChildrenW = UsesKind(wd, Term::PctChildren) || UsesKind(wd, Term::PctChildrenMax);
        const bool needsChildrenH = UsesKind(hd, Term::PctChildren) || UsesKind(hd, Term::PctChildrenMax);
        const bool inheritW = n.Bool("inherit_max_sibling_width", false),
                   inheritH = n.Bool("inherit_max_sibling_height", false);
        const bool needsSiblingW = UsesKind(wd, Term::PctSibling) || inheritW;
        const bool needsSiblingH = UsesKind(hd, Term::PctSibling) || inheritH;
        n.needSibW = needsSiblingW;
        n.needSibH = needsSiblingH;

        std::vector<LNode*> live;
        for (auto& k : n.kids)
            if (k->visible)
                live.push_back(k.get());

        const bool vertical = isStack && StackVertical(n);
        MeasureChildren(n, live, w, h, isStack, vertical, isGrid);

        float sumW = 0, sumH = 0, maxW = 0, maxH = 0;
        if (isGrid) {
            GridExtent(n, live, Known(w) ? w : n.w, Known(h) ? h : n.h, sumW, sumH);
            maxW = sumW;
            maxH = sumH;
        } else {

            std::vector<std::string> resting;
            if (n.type == "button" || n.type == "edit_box") {
                for (const char* key : {"hover_control", "pressed_control", "locked_control"})
                    if (const std::string name = n.Str(key);
                        !name.empty() && name != n.Str("default_control"))
                        resting.push_back(name);
            } else if (n.type == "toggle" || n.type == "dropdown") {
                for (const char* key : {"checked_control", "checked_hover_control", "unchecked_hover_control",
                                        "checked_locked_control", "unchecked_locked_control",
                                        "checked_locked_hover_control", "unchecked_locked_hover_control"})
                    if (const std::string name = n.Str(key);
                        !name.empty() && name != n.Str("unchecked_control"))
                        resting.push_back(name);
            }
            for (LNode* k : live) {
                if (std::ranges::find(resting, k->id) != resting.end())
                    continue;
                maxW = std::max(maxW, k->w);
                maxH = std::max(maxH, k->h);
                sumW += k->w;
                sumH += k->h;
            }
        }
        {
            DimContext cw, ch;
            cw.parent = pw;
            ch.parent = ph;
            cw.parentX = ch.parentX = w;
            cw.parentY = ch.parentY = h;
            cw.fill = fillW;
            ch.fill = fillH;
            cw.sibling = sibW;
            ch.sibling = sibH;
            cw.intrinsic = intrinsicW;
            ch.intrinsic = intrinsicH;
            cw.defaultValue = pw;
            ch.defaultValue = ph;
            cw.childrenMax = maxW;
            ch.childrenMax = maxH;

            cw.children = isStack && vertical ? maxW : sumW;
            ch.children = isStack && !vertical ? maxH : sumH;
            for (int pass = 0; pass < 2; ++pass) {
                cw.parentX = w;
                cw.parentY = h;
                if (!Known(w) || needsChildrenW) {
                    float t = kUnknown;
                    if (EvalDim(wd, cw, t)) {
                        w = t;
                        if (!viewport)
                            ClampSize(n, pw, ph, w, h, 0);
                    }
                }
                ch.parentX = w;
                ch.parentY = h;
                if (!Known(h) || needsChildrenH) {
                    float t = kUnknown;
                    if (EvalDim(hd, ch, t)) {
                        h = t;
                        if (!viewport)
                            ClampSize(n, pw, ph, w, h, 1);
                    }
                }
            }
        }
        if (!Known(w))
            w = 0;
        if (!Known(h))
            h = 0;
        if (inheritW && Known(sibW))
            w = std::max(w, sibW);
        if (inheritH && Known(sibH))
            h = std::max(h, sibH);
        if (!viewport) {
            ClampSize(n, pw, ph, w, h);
            // If an independently resolved dimension was constrained after
            // measuring its content or siblings, recompute its dependent
            // own-axis rule from the final size rather than the old size.
            if (UsesKind(hd, Term::PctX) && !UsesKind(wd, Term::PctY) && !needsChildrenH) {
                DimContext c;
                c.parent = ph;
                c.parentX = w;
                c.parentY = h;
                c.fill = fillH;
                c.sibling = sibH;
                c.intrinsic = intrinsicH;
                c.defaultValue = ph;
                float t = kUnknown;
                if (EvalDim(hd, c, t)) {
                    h = t;
                    ClampSize(n, pw, ph, w, h, 1);
                }
            } else if (UsesKind(wd, Term::PctY) && !UsesKind(hd, Term::PctX) && !needsChildrenW) {
                DimContext c;
                c.parent = pw;
                c.parentX = w;
                c.parentY = h;
                c.fill = fillW;
                c.sibling = sibW;
                c.intrinsic = intrinsicW;
                c.defaultValue = pw;
                float t = kUnknown;
                if (EvalDim(wd, c, t)) {
                    w = t;
                    ClampSize(n, pw, ph, w, h, 0);
                }
            }
        }
        n.w = std::isfinite(w) ? std::max(0.0f, w) : 0.0f;
        n.h = std::isfinite(h) ? std::max(0.0f, h) : 0.0f;

        {
            bool redo = false;
            for (LNode* k : live)
                if ((k->dependsW && (!wKnown0 || w0 != n.w)) || (k->dependsH && (!hKnown0 || h0 != n.h)))
                    redo = true;
            if (redo)
                MeasureChildren(n, live, n.w, n.h, isStack, vertical, isGrid);
        }
    }

    void Evaluator::Place(LNode& n, float ax, float ay) {
        n.ax = ax;
        n.ay = ay;
        if (n.type == "label")
            WrapFinal(n);
        std::vector<LNode*> live;
        for (auto& k : n.kids)
            if (k->visible)
                live.push_back(k.get());
        if (n.type == "stack_panel") {
            const bool vertical = StackVertical(n);
            if (n.Bool("use_priority", false)) {
                const float available = vertical ? n.h : n.w;
                float required = 0;
                for (const LNode* k : live)
                    if (k->Str("priority_rule") != "show_when_controls_are_hidden")
                        required += vertical ? k->h : k->w;
                if (required <= available) {
                    for (LNode* k : live)
                        if (k->Str("priority_rule") == "show_when_controls_are_hidden")
                            k->visible = false;
                } else if (available > 0) {
                    auto ordered = live;
                    std::stable_sort(ordered.begin(), ordered.end(), [](const LNode* a, const LNode* b) {
                        return a->Num("priority", 0) < b->Num("priority", 0);
                    });
                    float remaining = available;
                    for (LNode* k : ordered) {
                        const float extent = vertical ? k->h : k->w;
                        if (k->Num("priority", 0) <= 0 || extent <= remaining)
                            remaining -= extent;
                        else
                            k->visible = false;
                    }
                }
                std::erase_if(live, [](const LNode* k) {
                    return !k->visible;
                });
            }
            const bool childAnchors = n.Bool("use_child_anchors", false);
            float cursor = 0;
            for (LNode* k : live) {
                float ox = 0, oy = 0;
                Offset(*k, n.w, n.h, ox, oy);
                if (vertical) {
                    float cx = 0, cy = 0;
                    if (childAnchors)
                        AnchorPosition(*k, n.w, n.h, cx, cy);
                    k->x = cx + ox;
                    k->y = cursor + oy;
                    cursor += k->h;
                } else {
                    float cx = 0, cy = 0;
                    if (childAnchors)
                        AnchorPosition(*k, n.w, n.h, cx, cy);
                    k->x = cursor + ox;
                    k->y = cy + oy;
                    cursor += k->w;
                }
                Place(*k, ax + k->x, ay + k->y);
            }
        } else if (n.type == "grid") {
            PlaceGrid(n, live, ax, ay);
        } else {
            for (LNode* k : live) {
                float ox = 0, oy = 0;
                Offset(*k, n.w, n.h, ox, oy);
                float cx = 0, cy = 0;
                AnchorPosition(*k, n.w, n.h, cx, cy);
                k->x = cx + ox;
                k->y = cy + oy;
                Place(*k, ax + k->x, ay + k->y);
            }
        }
    }

    void Evaluator::FitScrollbars(LNode& n) {
        if (!n.visible)
            return;
        if (n.type == "scroll_view") {
            const std::string vpName =
                n.Str("scroll_view_port", n.Str("scrolling_view_port", "scrolling_view_port"));
            const std::string contentName =
                n.Str("scroll_content", n.Str("scrolling_content", "scrolling_content"));
            const std::string trackName = n.Str("scrollbar_track", "scrollbar_track");
            const std::string boxName = n.Str("scrollbar_box", "scrollbar_box");
            LNode *viewport = nullptr, *track = nullptr, *thumb = nullptr;
            const auto find = [&](const auto& self, LNode& parent) -> void {
                for (auto& child : parent.kids) {
                    if (!child->visible || child->type == "scroll_view")
                        continue;
                    if (!viewport && child->id == vpName)
                        viewport = child.get();
                    if (!track && (child->id == trackName || child->type == "scroll_track"))
                        track = child.get();
                    if (!thumb && (child->id == boxName || child->type == "scrollbar_box"))
                        thumb = child.get();
                    self(self, *child);
                }
            };
            find(find, n);
            if (viewport && track && thumb && viewport->h > 0 && track->h > 0 && thumb->w > 0) {
                float content = 0;
                bool named = false;
                for (const auto& child : viewport->kids) {
                    if (!child->visible)
                        continue;
                    if (child->id == contentName) {
                        if (!named)
                            content = 0;
                        named = true;
                    } else if (named)
                        continue;
                    content = std::max(content, child->ay + child->h - viewport->ay);
                }
                const float range = std::max(0.0f, content - viewport->h);
                const float fraction = content > viewport->h ? viewport->h / content : 1.0f;
                const float height = std::clamp(track->h * fraction, std::min(8.0f, track->h), track->h);
                const float travel = std::max(0.0f, track->h - height);
                const float offset =
                    range > 0 ? std::clamp(services.scrollOffset / range, 0.0f, 1.0f) * travel : 0.0f;
                const float width = thumb->w, x = thumb->ax;
                Measure(*thumb, width, height, kUnknown, kUnknown, kUnknown, kUnknown, true);
                Place(*thumb, x, track->ay + offset);
                thumb->scrollTrackTop = track->ay;
                thumb->scrollTrackX = std::min(track->ax, thumb->ax);
                thumb->scrollTrackWidth =
                    std::max(track->ax + track->w, thumb->ax + thumb->w) - thumb->scrollTrackX;
                thumb->scrollTrackHeight = track->h;
                thumb->scrollMax = range;
            }
        }
        for (auto& child : n.kids)
            FitScrollbars(*child);
    }

}
