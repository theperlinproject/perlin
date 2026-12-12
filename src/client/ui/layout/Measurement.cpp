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
    void Evaluator::GridDimensions(const LNode& n, int& cols, int& rows) const {
        cols = rows = 1;
        const auto dimension = [](const json::Value& v) {
            const double n = v.NumberOr(1);
            return std::isfinite(n) ? static_cast<int>(std::clamp(n, 1.0, 16384.0)) : 1;
        };
        if (const json::Value* d = n.Get("grid_dimensions"); d && d->IsArray() && d->array.size() >= 2) {
            cols = dimension(d->array[0]);
            rows = dimension(d->array[1]);
        }
        if (const json::Value* b = n.Get("grid_dimension_binding"); b) {
            json::Value v;
            if (b->IsArray())
                v = *b;
            else if (b->IsString())
                data.Global(b->string, v);
            if (v.IsArray() && v.array.size() >= 2) {
                cols = dimension(v.array[0]);
                rows = dimension(v.array[1]);
            }
        }
        if (cols < 1)
            cols = 1;
        if (rows < 1)
            rows = 1;
    }

    bool Evaluator::StackVertical(const LNode& n) {
        const json::Value* o = n.Get("orientation");
        return !(o && o->IsString() && o->string == "horizontal");
    }

    void Evaluator::SizeSpecs(LNode& n, Dim& w, Dim& h) const {
        const json::Value* size = n.Get("size");
        if (size && size->IsArray() && size->array.size() >= 2) {
            w = ParseDim(size->array[0]);
            h = ParseDim(size->array[1]);
        } else if (size && size->IsString()) {
            w = h = ParseDim(*size);
        }
        const bool fill = n.Bool("fill", false);
        if (w.empty() || h.empty()) {
            Term hundred{Term::Pct, 100, 1};
            Term def{Term::Default, 0, 1};

            const bool intrinsic = n.type == "label";
            (void)fill;
            if (n.type == "grid")
                hundred.kind = Term::PctChildren;
            if (w.empty())
                w.push_back(intrinsic ? def : hundred);
            if (h.empty())
                h.push_back(intrinsic ? def : hundred);

            if (n.type == "stack_panel" && !size) {
                Dim& main = StackVertical(n) ? h : w;
                main = {Term{Term::PctChildren, 100, 1}};
            }
        }
    }

    void Evaluator::Intrinsic(LNode& n, float pw, const Dim& wd, float& iw, float& ih) {
        if (n.type == "label") {
            float scale = FontScale(n);
            const FontKind font = LabelFont(n);

            const std::string& plain = n.text;
            float wrap = kUnknown;
            DimContext c;
            c.parent = pw;
            float fixed = kUnknown;
            if (!wd.empty() && !UsesKind(wd, Term::Default) && !UsesKind(wd, Term::PctChildren) &&
                !UsesKind(wd, Term::PctChildrenMax) && !UsesKind(wd, Term::PctSibling)) {
                float t = kUnknown;
                if (EvalDim(wd, c, t))
                    fixed = t;
            }
            if (Known(fixed))
                wrap = fixed;
            float maxW = kUnknown;
            if (const json::Value* m = n.Get("max_size"); m && m->IsArray() && m->array.size() >= 2) {
                float t = kUnknown;
                Dim md = ParseDim(m->array[0]);
                DimContext mc;
                mc.parent = pw;
                if (!md.empty() && !UsesKind(md, Term::Default) && EvalDim(md, mc, t) && t > 0)
                    maxW = t;
            }
            if (!Known(wrap) && Known(maxW))
                wrap = maxW;
            const float line = LineHeight(scale, font);
            int lines = 1;
            float width = 0;
            std::string measured = plain;
            while (!measured.empty() && (measured.back() == ' ' || measured.back() == '\t'))
                measured.pop_back();
            LayoutText(measured, scale, font, wrap, lines, width);
            iw = LabelDefaultWidth(width, font == FontKind::Bitmap);
            ih =
                static_cast<float>(lines) * line + (lines - 1) * static_cast<float>(n.Num("line_padding", 0));
            n.textLines = lines;
            n.textWidth = width;
            return;
        }
        if (n.type == "image") {
            int tw = 0, th = 0;
            const std::string tex = n.Str("texture");
            if (!tex.empty()) {
                const auto it = imageSizes.find(tex);
                if (it != imageSizes.end()) {
                    tw = it->second.first;
                    th = it->second.second;
                } else {
                    if (!((services.textureBaseSize && services.textureBaseSize(tex, tw, th)) ||
                          (services.textureSize && services.textureSize(tex, tw, th))))
                        tw = th = 0;
                    if (imageSizes.size() < 4096)
                        imageSizes.emplace(tex, std::pair{tw, th});
                }
                if (tw > 0 && th > 0) {
                    iw = static_cast<float>(tw);
                    ih = static_cast<float>(th);
                }
            }
            if (const auto* base = n.Get("base_size"); base && base->IsArray() && base->array.size() == 2) {
                const float bw = static_cast<float>(base->array[0].NumberOr(0));
                const float bh = static_cast<float>(base->array[1].NumberOr(0));
                if (bw > 0 && bh > 0 && std::isfinite(bw) && std::isfinite(bh)) {
                    iw = bw;
                    ih = bh;
                }
            }
        }
    }

    float Evaluator::FontScale(const LNode& n) const {
        float scale = static_cast<float>(n.Num("font_scale_factor", 1.0));
        const std::string size = n.Str("font_size", "normal");
        if (size == "small")
            scale *= 0.5f;
        else if (size == "large")
            scale *= 2.0f;
        else if (size == "extra_large")
            scale *= 4.0f;
        return scale;
    }

    FontKind Evaluator::LabelFont(const LNode& n) const {
        return TenFont::Resolve(ParseFontKind(n.Str("font_type")));
    }

    float Evaluator::Measure(const std::string& text, float scale, FontKind font) const {
        if (!services.textWidth)
            return 6.0f * static_cast<float>(text.size()) * scale;
        if (text.size() > 256 || widths.size() >= 4096)
            return services.textWidth(text, scale, font);
        WidthKey key{text, std::bit_cast<uint32_t>(scale), font};
        if (const auto it = widths.find(key); it != widths.end())
            return it->second;
        const float result = services.textWidth(text, scale, font);
        widths.emplace(std::move(key), result);
        return result;
    }

    float Evaluator::LineHeight(float scale, FontKind font) const {
        if (services.lineHeight)
            return services.lineHeight(scale, font);
        return 9.0f * scale;
    }

    void Evaluator::LayoutText(const std::string& text, float scale, FontKind font, float wrapWidth,
                               int& lines, float& width) const {
        lines = 1;
        width = 0;
        if (text.empty())
            return;
        const auto measure = [&](const std::string& s) {
            return Measure(s, scale, font);
        };
        const std::vector<std::string> wrapped =
            WrapLabelText(text, Known(wrapWidth) && wrapWidth > 0 ? wrapWidth : 0.0f, measure);
        lines = std::max<int>(1, static_cast<int>(wrapped.size()));
        for (const std::string& l : wrapped)
            width = std::max(width, measure(l));
    }

    void Evaluator::ClampSize(const LNode& n, float pw, float ph, float& w, float& h, int onlyAxis) const {
        auto limit = [&](const char* key, bool isMax) {
            const json::Value* v = n.Get(key);
            if (!v || !v->IsArray() || v->array.size() < 2)
                return;
            for (int axis = 0; axis < 2; axis++) {
                if (onlyAxis >= 0 && axis != onlyAxis)
                    continue;
                if (!Known(axis == 0 ? w : h))
                    continue;
                const json::Value& e = v->array[static_cast<size_t>(axis)];
                if (e.IsString() && e.string == "default")
                    continue;
                // Numeric zero is the unset maximum sentinel used by pack
                // templates. Preserve explicit zero-valued sizing expressions.
                if (isMax && ((e.IsNumber() && e.number == 0) ||
                              (e.IsString() && (e.string == "0" || e.string == "0px"))))
                    continue;
                const Dim d = ParseDim(e);
                if (d.empty())
                    continue;
                DimContext c;
                c.parent = axis == 0 ? pw : ph;
                c.parentX = w;
                c.parentY = h;
                c.children = c.childrenMax = c.sibling = kUnknown;
                float value = 0;
                if (!EvalDim(d, c, value))
                    continue;

                if (!std::isfinite(value))
                    continue;
                value = std::max(0.0f, value);
                float& target = axis == 0 ? w : h;
                target = isMax ? std::min(target, value) : std::max(target, value);
            }
        };
        limit("max_size", true);
        limit("min_size", false);
    }

    void Evaluator::MeasureChildren(LNode& n, std::vector<LNode*>& live, float w, float h, bool isStack,
                                    bool vertical, bool isGrid) {
        std::vector<LNode*> fixed, fills;
        fixed.reserve(live.size());
        for (LNode* k : live) {
            if (isStack) {
                Dim kw, kh;
                SizeSpecs(*k, kw, kh);
                if (UsesKind(vertical ? kh : kw, Term::Fill)) {
                    fills.push_back(k);
                    continue;
                }
            }
            Measure(*k, w, h, kUnknown, kUnknown, kUnknown, kUnknown);
            fixed.push_back(k);
        }
        float maxW = 0, maxH = 0;
        bool anySibling = false;
        for (LNode* k : fixed) {
            if (!k->needSibW)
                maxW = std::max(maxW, k->w);
            if (!k->needSibH)
                maxH = std::max(maxH, k->h);
            anySibling |= k->needSibW || k->needSibH;
        }
        if (anySibling) {
            for (LNode* k : fixed)
                if (k->needSibW || k->needSibH)
                    Measure(*k, w, h, kUnknown, kUnknown, k->needSibW ? maxW : kUnknown,
                            k->needSibH ? maxH : kUnknown);
        }
        if (!fills.empty()) {
            float used = 0;
            for (LNode* k : fixed)
                used += vertical ? k->h : k->w;
            const float total = vertical ? h : w;
            const float share =
                Known(total) ? std::max(0.0f, total - used) / static_cast<float>(fills.size()) : 0.0f;
            for (LNode* k : fills)
                Measure(*k, w, h, vertical ? kUnknown : share, vertical ? share : kUnknown, maxW, maxH);
        }
        (void)n;
        (void)isGrid;
    }

    bool Evaluator::KnownAtFirst(const Dim& d, float parent, float fill, float sib, float intrinsic) const {
        DimContext c;
        c.parent = parent;
        c.fill = fill;
        c.sibling = sib;
        c.intrinsic = intrinsic;
        float v = 0;
        return EvalDim(d, c, v);
    }

    void Evaluator::GridShape(const LNode& n, const std::vector<LNode*>& live, float width, float height,
                              int& cols, int& rows) const {
        GridDimensions(n, cols, rows);
        const std::string rescale = n.Str("grid_rescaling_type");
        if ((rescale != "horizontal" && rescale != "vertical") || live.empty())
            return;
        float itemW = 0, itemH = 0;
        for (const LNode* k : live) {
            itemW = std::max(itemW, k->w);
            itemH = std::max(itemH, k->h);
        }
        const int items = static_cast<int>(live.size());
        if (rescale == "horizontal") {
            if (itemW > 0 && Known(width) && width > 0)
                cols = std::max(
                    1, static_cast<int>(std::clamp(std::floor((width + 0.01f) / itemW), 1.0f, 16384.0f)));
            rows = (items + cols - 1) / cols;
        } else {
            if (itemH > 0 && Known(height) && height > 0)
                rows = std::max(
                    1, static_cast<int>(std::clamp(std::floor((height + 0.01f) / itemH), 1.0f, 16384.0f)));
            cols = (items + rows - 1) / rows;
        }
        cols = std::max(cols, 1);
        rows = std::max(rows, 1);
    }

    bool Evaluator::GridCell(const LNode& grid, const LNode& child, size_t index, int cols, int rows,
                             size_t& col, size_t& row) {
        if (const auto* p = child.Get("grid_position"); p && p->IsArray() && p->array.size() >= 2) {
            const double r = p->array[0].NumberOr(-1), c = p->array[1].NumberOr(-1);
            if (r < 0 || c < 0 || r >= rows || c >= cols || !std::isfinite(r) || !std::isfinite(c))
                return false;
            row = static_cast<size_t>(r);
            col = static_cast<size_t>(c);
        } else if (grid.Str("grid_fill_direction") == "vertical") {
            row = index % static_cast<size_t>(rows);
            col = index / static_cast<size_t>(rows);
        } else {
            col = index % static_cast<size_t>(cols);
            row = index / static_cast<size_t>(cols);
        }
        return col < static_cast<size_t>(cols) && row < static_cast<size_t>(rows);
    }

    void Evaluator::GridMetrics(LNode& n, const std::vector<LNode*>& live, float availW, float availH,
                                std::vector<float>& colWidth, std::vector<float>& rowHeight) const {
        int cols = 1, rows = 1;
        GridShape(n, live, availW, availH, cols, rows);
        colWidth.assign(static_cast<size_t>(cols), 0);
        rowHeight.assign(static_cast<size_t>(rows), 0);
        float cellW = 0, cellH = 0;
        bool hasPositioned = false;
        for (size_t i = 0; i < live.size(); ++i) {
            size_t c, r;
            if (!GridCell(n, *live[i], i, cols, rows, c, r))
                continue;
            cellW = std::max(cellW, live[i]->w);
            cellH = std::max(cellH, live[i]->h);
            colWidth[c] = std::max(colWidth[c], live[i]->w);
            rowHeight[r] = std::max(rowHeight[r], live[i]->h);
            hasPositioned |= live[i]->Get("grid_position") != nullptr;
        }
        // Preserve empty cells before explicitly positioned controls in a sparse grid.
        if (hasPositioned) {
            for (float& w : colWidth)
                if (w == 0)
                    w = cellW;
            for (float& h : rowHeight)
                if (h == 0)
                    h = cellH;
        }
    }

    void Evaluator::GridExtent(LNode& n, std::vector<LNode*>& live, float availW, float availH, float& w,
                               float& h) const {
        std::vector<float> colWidth, rowHeight;
        GridMetrics(n, live, availW, availH, colWidth, rowHeight);
        w = h = 0;
        for (float v : colWidth)
            w += v;
        for (float v : rowHeight)
            h += v;
    }

    void Evaluator::PlaceGrid(LNode& n, std::vector<LNode*>& live, float ax, float ay) {
        std::vector<float> colWidth, rowHeight;
        GridMetrics(n, live, n.w, n.h, colWidth, rowHeight);
        // Prefix sums make large grids linear in the number of controls.
        std::vector<float> x(colWidth.size() + 1, 0), y(rowHeight.size() + 1, 0);
        for (size_t c = 0; c < colWidth.size(); ++c)
            x[c + 1] = x[c] + colWidth[c];
        for (size_t r = 0; r < rowHeight.size(); ++r)
            y[r + 1] = y[r] + rowHeight[r];
        for (size_t i = 0; i < live.size(); ++i) {
            size_t c, r;
            if (!GridCell(n, *live[i], i, static_cast<int>(colWidth.size()),
                          static_cast<int>(rowHeight.size()), c, r)) {
                live[i]->visible = false;
                continue;
            }
            float ox = 0, oy = 0;
            Offset(*live[i], n.w, n.h, ox, oy);
            float cx = 0, cy = 0;
            if (n.Bool("use_child_anchors", false))
                AnchorPosition(*live[i], colWidth[c], rowHeight[r], cx, cy);
            live[i]->x = x[c] + cx + ox;
            live[i]->y = y[r] + cy + oy;
            Place(*live[i], ax + live[i]->x, ay + live[i]->y);
        }
    }

    void Evaluator::AnchorFraction(const std::string& name, float& fx, float& fy) {
        fx = fy = 0.5f;
        if (name.empty() || name == "center")
            return;
        if (name == "top_left") {
            fx = 0;
            fy = 0;
        } else if (name == "top_middle") {
            fx = 0.5f;
            fy = 0;
        } else if (name == "top_right") {
            fx = 1;
            fy = 0;
        } else if (name == "left_middle") {
            fx = 0;
            fy = 0.5f;
        } else if (name == "right_middle") {
            fx = 1;
            fy = 0.5f;
        } else if (name == "bottom_left") {
            fx = 0;
            fy = 1;
        } else if (name == "bottom_middle") {
            fx = 0.5f;
            fy = 1;
        } else if (name == "bottom_right") {
            fx = 1;
            fy = 1;
        }
    }

    void Evaluator::AnchorPosition(const LNode& k, float pw, float ph, float& x, float& y) const {
        float ffx, ffy, tfx, tfy;
        AnchorFraction(k.Str("anchor_from"), ffx, ffy);
        AnchorFraction(k.Str("anchor_to"), tfx, tfy);
        x = pw * ffx - k.w * tfx;
        y = ph * ffy - k.h * tfy;
    }

    void Evaluator::Offset(const LNode& k, float pw, float ph, float& x, float& y) const {
        x = y = 0;
        const json::Value* o = k.Get("offset");
        if (o && o->IsArray() && o->array.size() >= 2) {
            for (int axis = 0; axis < 2; axis++) {
                const Dim d = ParseDim(o->array[static_cast<size_t>(axis)]);
                DimContext c;
                c.parent = axis == 0 ? pw : ph;
                c.parentX = k.w;
                c.parentY = k.h;
                float v = 0;
                if (EvalDim(d, c, v))
                    (axis == 0 ? x : y) = v;
            }
        }
        if (k.Bool("use_anchored_offset", false)) {
            if (const json::Value* v = k.bag.Find("#anchored_offset_value_x"); v && v->IsNumber())
                x += static_cast<float>(v->number);
            if (const json::Value* v = k.bag.Find("#anchored_offset_value_y"); v && v->IsNumber())
                y += static_cast<float>(v->number);
        }
        if (const json::Value* v = k.bag.Find("#offset"); v && v->IsArray() && v->array.size() >= 2) {
            x += static_cast<float>(v->array[0].NumberOr(0));
            y += static_cast<float>(v->array[1].NumberOr(0));
        }
    }

}
