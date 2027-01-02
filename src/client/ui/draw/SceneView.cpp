#include "client/systems/hud/ButtonPalette.hpp"
#include "client/ui/HudOverrides.hpp"
#include "client/ui/draw/SceneView.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <string_view>
#include <array>
#include <cerrno>
#include <utility>

namespace perlin::ui::draw {
    namespace {
        struct FloatList {
            std::array<float, 4> values{};
            size_t count = 0;
            bool empty() const {
                return count == 0;
            }
            size_t size() const {
                return count;
            }
            float operator[](size_t i) const {
                return values[i];
            }
        };
        FloatList Floats(const std::string& text) {
            FloatList out;
            const char* at = text.data();
            const char* end = at + text.size();
            while (at != end) {
                while (at != end && (*at == ' ' || *at == '\t' || *at == '\r' || *at == '\n' || *at == '\v' ||
                                     *at == '\f'))
                    ++at;
                if (at == end)
                    break;
                char* next = nullptr;
                errno = 0;
                const float v = std::strtof(at, &next);
                if (next == at || errno == ERANGE || !std::isfinite(v))
                    break;
                if (out.count == out.values.size()) {
                    ++out.count;
                    break;
                }
                out.values[out.count++] = v;
                at = next;
            }
            return out;
        }

        Color ParseOr(const std::string& text, Color fallback) {
            Color c = fallback;
            if (!text.empty() && ParseColor(text, c))
                return c;
            return fallback;
        }

        int ZOf(const SceneNode& n) {
            if (n.z.empty() || n.z == "auto")
                return INT_MIN;
            return std::atoi(n.z.c_str());
        }

        struct Frag {
            // Text borrows from the scene's runs or a string literal.
            std::string_view text;
            float x = 0;
            const SceneRun* run = nullptr;
            float w = 0;
            float boxW = -1;
        };

        struct Line {
            std::vector<Frag> frags;
            float width = 0;
        };

        Face RunFace(const Style& s, const SceneRun* run) {
            return FaceFromFamily(s.family, s.size, run && run->weight == "bold",
                                  run && run->style == "italic");
        }

        std::vector<Line> Flow(const std::vector<SceneRun>& runs, const Style& s, float width) {
            std::vector<Line> lines(1);
            const auto trim = [](Line& line) {
                while (!line.frags.empty() && line.frags.back().text == " ") {
                    line.width -= line.frags.back().w;
                    line.frags.pop_back();
                }
            };
            const auto push = [](Line& line, std::string_view text, const SceneRun& run, float advance,
                                 float boxW = -1.0f) {
                line.frags.push_back({text, line.width, &run, advance, boxW});
                line.width += advance;
            };
            const bool wrap = !s.nowrap && width > 0;
            for (const SceneRun& run : runs) {
                const std::string_view text = run.text;
                if (text.empty() && run.display != "inline-block")
                    continue;
                const Face face = RunFace(s, &run);
                if (run.display == "inline-block") {
                    const float boxW = run.width.empty() || run.width == "auto"
                                           ? -1.0f
                                           : std::strtof(run.width.c_str(), nullptr);
                    // Measurement can populate fallback glyphs before the line is painted.
                    const float advance = ExactStringWidth(face, text);
                    push(lines.back(), text, run, boxW >= 0 ? boxW : advance, boxW);
                    continue;
                }

                size_t start = 0;
                while (start < text.size()) {
                    if (text[start] == '\n') {
                        lines.emplace_back();
                        ++start;
                        continue;
                    }
                    const bool space = text[start] == ' ' || text[start] == '\t';
                    size_t end = start + 1;
                    while (end < text.size() && text[end] != '\n' &&
                           (text[end] == ' ' || text[end] == '\t') == space)
                        ++end;
                    auto fragment = text.substr(start, end - start);
                    start = end;

                    Line& line = lines.back();
                    if (space && !s.pre) {
                        if (line.frags.empty() || line.frags.back().text == " ")
                            continue;
                        fragment = " ";
                    }
                    const float advance = ExactStringWidth(face, fragment);
                    if (!space && wrap && !line.frags.empty() && line.width + advance > width + 1.5f) {
                        if (!s.pre)
                            trim(line);
                        lines.emplace_back();
                    }
                    push(lines.back(), fragment, run, advance);
                }
            }
            if (!s.pre)
                for (Line& line : lines)
                    trim(line);
            return lines;
        }

        class Drawer {
        public:
            Drawer(const Scene& scene, const HoverSet& hover, TextureSource& tex, Rendered& out,
                   const Edges& edges)
                : scene(scene), hover(hover), tex(tex), canvas(tex, out.batches, &out.spare), out(out),
                  device(std::max(1, tex.Device())), edges(edges) {}

            void Run(int guiW, int guiH) {
                viewportW = static_cast<float>(guiW);
                viewportH = static_cast<float>(guiH);
                out.batches.clear();
                out.batches.reserve(out.spare.size());
                out.hits.clear();
                out.shifts.clear();
                out.usesHover = false;
                out.panoSpan = scene.panoSpan;
                out.fontStamp = FontStamp();
                Style root;
                root.pointer = scene.theme != Theme::Hud;
                std::vector<Entry> list;
                const size_t count = scene.nodes.size();
                list.reserve(count);
                arena.reserve(count);
                hitParents.reserve(count);
                hitIndex.reserve(count);
                out.hits.reserve(count);
                rootStyle = root;
                Collect(-1, scene.nodes, 0, 0, list);
                Paint(list);
                // Paint order can precede a parent (negative z). Resolve ancestry
                // only after all visible nodes have been painted.
                for (size_t i = 0; i < hitParents.size(); ++i) {
                    const int parent = hitParents[i];
                    out.hits[i].parent = parent >= 0 && static_cast<size_t>(parent) < hitIndex.size()
                                             ? hitIndex[static_cast<size_t>(parent)]
                                             : -1;
                }
                out.starved = canvas.Starved();
            }

        private:
            struct Ctx {
                const SceneNode* n = nullptr;
                int parent = -1;
                int z = INT_MIN;
                Style style;
                std::vector<Line> measuredLines;
                float ax = 0, ay = 0, w = 0, h = 0;
                bool bevel = false;
                bool hasInheritedClip = false;
                std::array<float, 4> inheritedClip{};
            };
            struct Entry {
                int idx;
                int z;
                bool hoveredSlot;
            };

            const Scene& scene;
            const HoverSet& hover;
            TextureSource& tex;
            Canvas canvas;
            Rendered& out;
            int device;
            float viewportW = 0, viewportH = 0;
            static constexpr float kOnEdge = .5f;
            Edges edges;
            Style rootStyle;
            std::vector<Ctx> arena;

            std::vector<const SceneNode*> pathScratch;
            const std::vector<const SceneNode*>& PathOf(int idx) {
                pathScratch.clear();
                for (int i = idx; i >= 0; i = arena[static_cast<size_t>(i)].parent)
                    pathScratch.push_back(arena[static_cast<size_t>(i)].n);
                std::reverse(pathScratch.begin(), pathScratch.end());
                return pathScratch;
            }

            bool Hot(const SceneNode* n) const {
                return hover.contains(n);
            }

            bool Pressed(const SceneNode& n) const {
                return !HasClass(n, "off") && ((out.primaryDown && Hot(&n)) || HasClass(n, "latched"));
            }

            static bool CreatesContext(const Ctx& c) {
                return c.z != INT_MIN || (c.style.clip && !c.n->inheritedClip);
            }

            void Measure(Ctx& c) {
                const SceneNode& n = *c.n;
                c.w = n.w;
                c.h = n.h;
                if (n.kind == SceneNode::Label || n.kind == SceneNode::Text) {
                    if (c.w <= 0 || c.h <= 0) {
                        Style s = TextStyle(c);
                        c.measuredLines = Flow(n.runs, s, c.w > 0 ? c.w : -1);
                        const auto& lines = c.measuredLines;
                        float width = 0;
                        for (const Line& l : lines)
                            width = std::max(width, l.width);
                        if (c.w <= 0)
                            c.w = width;
                        if (c.h <= 0)
                            c.h = s.line * static_cast<float>(lines.size());
                    }
                }
            }

            Style TextStyle(const Ctx& c) const {
                Style s = c.style;
                const SceneNode& n = *c.n;
                if (n.kind == SceneNode::Text) {
                    s.family = n.family;
                    s.size = n.size;
                    s.line = n.lineHeight;
                    s.align = n.align == "center" ? 1 : n.align == "right" ? 2 : 0;
                    s.color = ParseOr(n.color.empty() ? "#ffffff" : n.color, Rgb(0xffffff));
                    s.nowrap = true;
                    s.pre = true;
                }
                return s;
            }

            void Collect(int parent, const std::vector<SceneNode>& nodes, float ox, float oy,
                         std::vector<Entry>& list) {
                for (const SceneNode& n : nodes) {
                    Ctx c;
                    c.n = &n;
                    c.parent = parent;
                    // Title buttons contain separate layers of legacy artwork.
                    // Keep their text, icons, tooltips and original hit regions.
                    if (parent >= 0 && arena[parent].bevel) {
                        if (n.src.starts_with("mcres:ui_menu_btn") || HasClass(n, "rim") ||
                            HasClass(n, "face") || HasClass(n, "shade") || HasClass(n, "edge"))
                            continue;
                    }
                    if (n.kind == SceneNode::Box && !n.children.empty() && n.w >= 5 && n.h >= 7) {
                        c.bevel =
                            HasClass(n, "bevel") || n.children.front().src.starts_with("mcres:ui_menu_btn");
                        if (c.bevel)
                            out.usesHover = true;
                    }
                    // HUD ancestor selectors exist only for link/button states.
                    // Ordinary labels, images and rectangles inherit style directly.
                    static const std::vector<const SceneNode*> emptyPath;
                    const bool needsPath = scene.theme != Theme::Hud || HasClass(n, "ul") ||
                                           HasClass(n, "hv") || HasClass(n, "df") || HasClass(n, "up") ||
                                           HasClass(n, "pr");
                    const auto& path = needsPath ? PathOf(parent) : emptyPath;
                    const Style& ps = parent >= 0 ? arena[static_cast<size_t>(parent)].style : rootStyle;
                    c.style = ResolveStyle(scene.theme, n, ps, path, hover, out.primaryDown);
                    if (c.style.hoverDependent)
                        out.usesHover = true;
                    if (c.style.hidden)
                        continue;
                    c.ax = ox + n.x;
                    c.ay = oy + n.y;
                    if (parent >= 0 && (arena[parent].bevel || arena[parent].n->kind == SceneNode::Button) &&
                        Pressed(*arena[parent].n) && !HasClass(n, "tip"))
                        c.ay += 1;
                    Measure(c);
                    // Independent clipping and z-order for JSON UI clip containers.
                    // Other scene contexts still use their scoped clips while painting.
                    if (parent >= 0) {
                        const Ctx& pc = arena[static_cast<size_t>(parent)];
                        if (pc.hasInheritedClip) {
                            c.hasInheritedClip = true;
                            c.inheritedClip = pc.inheritedClip;
                        }
                        if (pc.n->inheritedClip && pc.style.clip) {
                            const std::array<float, 4> box{pc.ax, pc.ay, pc.ax + pc.w, pc.ay + pc.h};
                            if (c.hasInheritedClip) {
                                c.inheritedClip[0] = std::max(c.inheritedClip[0], box[0]);
                                c.inheritedClip[1] = std::max(c.inheritedClip[1], box[1]);
                                c.inheritedClip[2] = std::min(c.inheritedClip[2], box[2]);
                                c.inheritedClip[3] = std::min(c.inheritedClip[3], box[3]);
                            } else {
                                c.hasInheritedClip = true;
                                c.inheritedClip = box;
                            }
                        }
                    }
                    c.z = ZOf(n);
                    arena.push_back(std::move(c));
                    const int idx = static_cast<int>(arena.size()) - 1;
                    // Equally layered slots share a grid. Paint the active cell last so its
                    // hover artwork can extend over neighbours without changing their hit boxes.
                    const bool hoveredSlot = scene.theme == Theme::Chest && n.cls == "slot" && Hot(&n);
                    list.push_back({idx, arena.back().z, hoveredSlot});
                    if (!n.children.empty() && !CreatesContext(arena.back()))
                        Collect(idx, n.children, arena.back().ax, arena.back().ay, list);
                }
            }

            void Paint(std::vector<Entry>& list) {
                const auto less = [](const Entry& a, const Entry& b) {
                    const int az = a.z == INT_MIN ? 0 : a.z;
                    const int bz = b.z == INT_MIN ? 0 : b.z;
                    return az == bz ? a.hoveredSlot < b.hoveredSlot : az < bz;
                };
                if (!std::is_sorted(list.begin(), list.end(), less))
                    std::stable_sort(list.begin(), list.end(), less);
                for (const Entry& e : list)
                    PaintEntry(e.idx);
            }

            // Only the rectangle of a JSON UI button reacts to the pointer. Its hover artwork can be
            // larger, or a preview shown on the other side of the screen.
            void ClampToButton(const Ctx& c, Hit& h) const {
                if (HasClass(*c.n, "bt"))
                    return;
                for (int i = c.parent; i >= 0; i = arena[static_cast<size_t>(i)].parent) {
                    const Ctx& owner = arena[static_cast<size_t>(i)];
                    if (!HasClass(*owner.n, "bt"))
                        continue;
                    h.x0 = std::max(h.x0, owner.ax);
                    h.y0 = std::max(h.y0, owner.ay);
                    h.x1 = std::min(h.x1, owner.ax + owner.w);
                    h.y1 = std::min(h.y1, owner.ay + owner.h);
                    return;
                }
            }

            void RecordHit(int idx) {
                // The pointer carries this box, so it cannot be over it.
                if (followsPointer)
                    return;
                const Ctx& c = arena[static_cast<size_t>(idx)];
                // Packs make these much wider than what they show. They must not cover buttons.
                if (c.n->kind == SceneNode::Volume)
                    return;
                Hit h;
                h.node = c.n;
                h.parent = -1;
                hitParents.push_back(c.parent);
                h.x0 = c.ax;
                h.y0 = c.ay;
                h.x1 = c.ax + c.w;
                h.y1 = c.ay + c.h;
                h.pointer = c.style.pointer;
                if (h.pointer && scene.theme == Theme::Hud)
                    ClampToButton(c, h);
                if (clipDepth > 0) {
                    h.cx0 = clipRect[0];
                    h.cy0 = clipRect[1];
                    h.cx1 = clipRect[2];
                    h.cy1 = clipRect[3];
                }
                if (hitIndex.size() <= static_cast<size_t>(idx))
                    hitIndex.resize(static_cast<size_t>(idx) + 1, -1);
                h.shift = canvas.Shift();
                hitIndex[static_cast<size_t>(idx)] = static_cast<int>(out.hits.size());
                out.hits.push_back(h);
            }

            bool followsPointer = false;
            std::vector<int> hitIndex, hitParents;
            int clipDepth = 0;
            float clipRect[4] = {0, 0, 0, 0};
            std::vector<std::array<float, 4>> clipStack;

            // Moves the sides of a box that stand on the sides of the scene out to the real edges.
            void Widen(float& x0, float& y0, float& x1, float& y1) const {
                if (x0 <= kOnEdge)
                    x0 -= edges.left;
                if (y0 <= kOnEdge)
                    y0 -= edges.top;
                if (x1 >= viewportW - kOnEdge)
                    x1 += edges.right;
                if (y1 >= viewportH - kOnEdge)
                    y1 += edges.bottom;
            }

            // A backdrop, a bar or a side panel. A small element in a corner stays as it is.
            bool Spans(const Ctx& c) const {
                if (edges == Edges{} || followsPointer || c.bevel || viewportW <= 0 || viewportH <= 0)
                    return false;
                const auto kind = c.n->kind;
                if (kind != SceneNode::Box && kind != SceneNode::Rect && kind != SceneNode::Gradient &&
                    kind != SceneNode::Image)
                    return false;
                return (c.ax <= kOnEdge && c.ax + c.w >= viewportW - kOnEdge) ||
                       (c.ay <= kOnEdge && c.ay + c.h >= viewportH - kOnEdge);
            }

            void PaintWide(Ctx& c) {
                const float ax = c.ax, ay = c.ay, w = c.w, h = c.h;
                float right = ax + w, bottom = ay + h;
                Widen(c.ax, c.ay, right, bottom);
                c.w = right - c.ax;
                c.h = bottom - c.ay;
                PaintBox(c);
                PaintContent(c);
                c.ax = ax;
                c.ay = ay;
                c.w = w;
                c.h = h;
            }

            void PushPaintClip(float x0, float y0, float x1, float y1) {
                Widen(x0, y0, x1, y1);
                canvas.PushClip(x0, y0, x1, y1);
                clipStack.push_back({clipDepth > 0 ? clipRect[0] : -1e9f, clipDepth > 0 ? clipRect[1] : -1e9f,
                                     clipDepth > 0 ? clipRect[2] : 1e9f, clipDepth > 0 ? clipRect[3] : 1e9f});
                clipRect[0] = std::max(clipStack.back()[0], x0);
                clipRect[1] = std::max(clipStack.back()[1], y0);
                clipRect[2] = std::min(clipStack.back()[2], x1);
                clipRect[3] = std::min(clipStack.back()[3], y1);
                ++clipDepth;
            }
            void PopPaintClip() {
                --clipDepth;
                const auto prev = clipStack.back();
                std::copy(prev.begin(), prev.end(), clipRect);
                clipStack.pop_back();
                canvas.PopClip();
            }
            void AddShift(Shift shift) {
                for (int outer = canvas.Shift(); outer >= 0;
                     outer = out.shifts[static_cast<size_t>(outer)].parent)
                    if (!out.shifts[static_cast<size_t>(outer)].view.empty()) {
                        shift.parent = outer;
                        break;
                    }
                out.shifts.push_back(std::move(shift));
                canvas.SetShift(static_cast<int>(out.shifts.size()) - 1);
            }

            bool PackBackdrop(const Ctx& c) const {
                // Pack image and gradient names are lost during emission. Use the
                // evaluated screen bounds, including overscan and ancestor clipping.
                const auto kind = c.n->kind;
                if (!scene.packOverlay || viewportW <= 0 || viewportH <= 0 ||
                    (kind != SceneNode::Image && kind != SceneNode::Gradient && kind != SceneNode::Rect))
                    return false;
                constexpr float tolerance = .5f;
                const auto covers = [&](float x, float y, float right, float bottom) {
                    return x <= tolerance && y <= tolerance && right >= viewportW - tolerance &&
                           bottom >= viewportH - tolerance;
                };
                return covers(c.ax, c.ay, c.ax + c.w, c.ay + c.h) &&
                       (!clipDepth || covers(clipRect[0], clipRect[1], clipRect[2], clipRect[3]));
            }
            void PaintEntry(int idx) {
                Ctx& c = arena[static_cast<size_t>(idx)];
                const SceneNode& n = *c.n;
                const bool follows = HasClass(n, "follows-pointer");
                const bool unclipped = follows && n.layer == "top";
                if (unclipped)
                    canvas.PushUnclipped();
                const bool inherited = c.hasInheritedClip && !followsPointer && !unclipped;
                if (inherited) {
                    const auto& r = c.inheritedClip;
                    PushPaintClip(r[0], r[1], r[2], r[3]);
                    if (canvas.ClipEmpty()) {
                        PopPaintClip();
                        return;
                    }
                }
                // "debug" applies to its node's subtree only (the F3 screen over the HUD and its paper doll).
                const UiLayer layerBefore = canvas.Layer();
                const bool scopedLayer = n.layer == "debug" || follows;
                if (n.layer == "debug")
                    canvas.SetLayer(UiLayer::Debug);
                else if (!n.layer.empty())
                    canvas.SetLayer(n.layer == "top"      ? UiLayer::Top
                                    : n.layer == "export" ? UiLayer::Export
                                                          : UiLayer::Gui);
                const int previousShift = canvas.Shift();
                const bool viewed = !n.key.empty() && HasClass(n, "hud-view");
                if (viewed) {
                    Shift shift{"view", c.ax, c.ay};
                    shift.view = n.key;
                    if (!n.tint.empty())
                        shift.tint = static_cast<uint32_t>(std::strtoul(n.tint.c_str(), nullptr, 16));
                    AddShift(std::move(shift));
                    canvas.PushUnclipped();
                }
                const bool movable = n.id == "cursor" || n.id == "tip" || n.id == "dim" ||
                                     (scene.theme == Theme::Form && n.id == "bg");
                if ((scene.theme == Theme::Title && n.id == "pano") || movable) {
                    AddShift({n.id, c.ax, c.ay});
                }
                const bool followed = followsPointer;
                if (follows) {
                    Shift shift{"pointer", c.ax, c.ay};
                    std::array<float, 4> limits;
                    std::istringstream in(n.key);
                    if (in >> limits[0] >> limits[1] >> limits[2] >> limits[3])
                        shift.limits = limits;
                    AddShift(std::move(shift));
                    followsPointer = true;
                }
                RecordHit(idx);
                const int contentShift = canvas.Shift();
                if (!followsPointer && PackBackdrop(c))
                    canvas.SetShift(kFixedBackdrop);
                if (Spans(c)) {
                    PaintWide(c);
                } else {
                    PaintBox(c);
                    PaintContent(c);
                }
                canvas.SetShift(contentShift);
                if (!n.children.empty() && CreatesContext(c)) {
                    const bool clip = c.style.clip && !followsPointer;
                    const float ax = c.ax, ay = c.ay, cw = c.w, ch = c.h;
                    bool visible = true;
                    if (clip) {
                        PushPaintClip(ax, ay, ax + cw, ay + ch);
                        visible = !canvas.ClipEmpty();
                    }
                    if (visible) {
                        std::vector<Entry> inner;
                        inner.reserve(n.children.size());
                        Collect(idx, n.children, ax, ay, inner);
                        Paint(inner);
                    }
                    if (clip) {
                        PopPaintClip();
                    }
                }
                canvas.SetShift(previousShift);
                if (viewed)
                    canvas.PopClip();
                followsPointer = followed;
                if (scopedLayer)
                    canvas.SetLayer(layerBefore);
                if (inherited)
                    PopPaintClip();
                if (unclipped)
                    canvas.PopClip();
            }

            // The four solid regions reproduce the supplied 16x16 button slices at
            // any width, sharing the white atlas texel and the same draw batch.
            struct BevelTone {
                uint32_t rim, raisedRim, face, raisedFace, pressedFace, shadow;
            };
            static const BevelTone* ToneOf(const SceneNode& n) {
                static constexpr BevelTone danger{0xe3615f, 0xff9995, 0xc33636, 0xe34b48, 0x9f2426, 0x831c1e};
                static constexpr BevelTone primary{0x6fae4b, 0x96d670, 0x4c7a2f,
                                                   0x5c9239, 0x3b6123, 0x2e4d1b};
                return HasClass(n, "danger") ? &danger : HasClass(n, "primary") ? &primary : nullptr;
            }

            void Bevel(float x, float y, float w, float h, bool hot, bool down, bool off,
                       const BevelTone* tone = nullptr) {
                const auto border = Rgb(button::border);
                const bool raised = hot && !down;
                const auto rim = Rgb(off      ? button::disabledRim
                                     : tone   ? (raised ? tone->raisedRim : tone->rim)
                                     : down   ? button::pressedRim
                                     : raised ? button::hoverRim
                                              : button::rim);
                const auto face = Rgb(off      ? button::disabledFace
                                      : tone   ? (down     ? tone->pressedFace
                                                  : raised ? tone->raisedFace
                                                           : tone->face)
                                      : down   ? button::pressedFace
                                      : raised ? button::hoverFace
                                               : button::face);
                const auto shadow = Rgb(tone && !off  ? tone->shadow
                                        : hot && !off ? button::hoverShadow
                                                      : button::shadow);
                if (down) {
                    canvas.Solid(x, y + 2, w, h - 2, border);
                    canvas.Solid(x + 1, y + 3, w - 2, h - 4, rim);
                    canvas.Solid(x + 2, y + 4, w - 4, h - 6, face);
                } else {
                    canvas.Solid(x, y, w, h, border);
                    canvas.Solid(x + 1, y + 1, w - 2, h - 2, shadow);
                    canvas.Solid(x + 1, y + 1, w - 2, h - 4, rim);
                    canvas.Solid(x + 2, y + 2, w - 4, h - 5, face);
                }
            }

            void PaintBox(const Ctx& c) {
                if (c.bevel) {
                    const bool off = HasClass(*c.n, "off");
                    const bool hot = !off && Hot(c.n);
                    Bevel(c.ax, c.ay, c.w, c.h, hot, hot && out.primaryDown, off);
                    if (!off && HasClass(*c.n, "on"))
                        canvas.Solid(c.ax + 2, c.ay + (hot && out.primaryDown ? 4 : 2), c.w - 4, 1,
                                     Rgb(0x80c65a));
                    if (HasClass(*c.n, "focus"))
                        canvas.Solid(c.ax + 2, c.ay + 2, 1, c.h - 5, Rgb(0xffffff));
                    return;
                }
                const Style& s = c.style;
                if (s.hasBg)
                    canvas.Solid(c.ax, c.ay, c.w, c.h, s.bg);
                if (s.border > 0) {
                    canvas.Solid(c.ax, c.ay, c.w, s.border, s.borderColor);
                    canvas.Solid(c.ax, c.ay + c.h - s.border, c.w, s.border, s.borderColor);
                    canvas.Solid(c.ax, c.ay + s.border, s.border, c.h - 2 * s.border, s.borderColor);
                    canvas.Solid(c.ax + c.w - s.border, c.ay + s.border, s.border, c.h - 2 * s.border,
                                 s.borderColor);
                }
            }

            void PaintContent(Ctx& c) {
                const SceneNode& n = *c.n;
                switch (n.kind) {
                case SceneNode::Image:
                    PaintImage(c);
                    break;
                case SceneNode::Item:
                    canvas.Item(n.key, c.ax, c.ay, c.w, c.h,
                                n.alpha.empty() ? 1.0f : std::strtof(n.alpha.c_str(), nullptr),
                                !n.glint.empty());
                    break;
                case SceneNode::Volume:
                    canvas.Volume(n.key, c.ax, c.ay, c.w, c.h,
                                  n.alpha.empty() ? 1.0f : std::strtof(n.alpha.c_str(), nullptr));
                    break;
                case SceneNode::Text:
                case SceneNode::Label: {
                    // A label's own content must respect its clip rectangle,
                    // not only its descendants. This also bounds long words.
                    const bool clip = c.style.clip && c.w > 0 && c.h > 0;
                    if (clip)
                        PushPaintClip(c.ax, c.ay, c.ax + c.w, c.ay + c.h);
                    if (!clip || !canvas.ClipEmpty())
                        PaintText(c, TextStyle(c), 0, 0, c.w, n.runs);
                    if (clip)
                        PopPaintClip();
                    break;
                }
                case SceneNode::Rect:
                    canvas.Solid(c.ax, c.ay, c.w, c.h, ParseOr(n.color, Rgb(0xffffff)));
                    break;
                case SceneNode::Gradient:
                    PaintGradient(c);
                    break;
                case SceneNode::Link:
                    if (Hot(c.n)) {
                        out.usesHover = true;
                        canvas.Solid(c.ax, c.ay + c.h - 1, c.w, 1, Rgb(0xffff55));
                    }
                    break;
                case SceneNode::Button:
                case SceneNode::Slider:
                    PaintButton(c);
                    break;
                default:
                    break;
                }
            }

            void PaintGradient(const Ctx& c) {
                const std::string& d = c.n->decorator;
                const bool vertical = d.starts_with("vertical");
                const size_t open = d.find('(');
                const size_t close = d.rfind(')');
                if (open == std::string::npos || close == std::string::npos)
                    return;
                std::istringstream in(d.substr(open + 1, close - open - 1));
                std::string a, b;
                in >> a >> b;
                Color ca, cb;
                if (!ParseColor(a, ca) || !ParseColor(b, cb))
                    return;
                canvas.Gradient(c.ax, c.ay, c.w, c.h, vertical, ca, cb);
            }

            // Replace only stock JSON UI button backplates. Custom artwork, icons
            // and button sprites used as standalone decorations keep their texture.
            bool PaintStockButton(const Ctx& c) {
                std::string_view name = c.n->src;
                if (!name.starts_with("textures/ui/button_") || c.w < 5 || c.h < 7)
                    return false;
                name.remove_prefix(std::string_view("textures/ui/button_").size());
                if (name.ends_with(".png"))
                    name.remove_suffix(4);
                const bool off = name == "locked" || name == "disabled";
                if (!off && name != "default" && name != "hover" && name != "pressed" && name != "light" &&
                    name != "light_hover" && name != "light_pressed" && name != "dark" &&
                    name != "dark_hover" && name != "dark_pressed" && name != "borderless_light" &&
                    name != "borderless_lightpressed")
                    return false;
                for (int i = c.parent; i >= 0; i = arena[i].parent) {
                    const auto* owner = arena[i].n;
                    if (!HasClass(*owner, "bt"))
                        continue;
                    const bool hot = !off && Hot(owner);
                    out.usesHover = true;
                    Bevel(c.ax, c.ay, c.w, c.h, hot, hot && out.primaryDown, off);
                    return true;
                }
                return false;
            }

            void PaintImage(const Ctx& c) {
                const SceneNode& n = *c.n;
                // Bedrock HUD and server forms supply their own normal, hover and pressed artwork.
                if (scene.theme != Theme::Hud && PaintStockButton(c))
                    return;
                ImageSpec spec;
                spec.src = n.src;
                spec.x = c.ax;
                spec.y = c.ay;
                spec.w = c.w;
                spec.h = c.h;
                if (!n.uv.empty()) {
                    const auto v = Floats(n.uv);
                    if (v.size() >= 2) {
                        spec.hasUv = true;
                        spec.uv[0] = v[0];
                        spec.uv[1] = v[1];
                        if (v.size() >= 4) {
                            spec.uv[2] = v[2];
                            spec.uv[3] = v[3];
                        }
                    }
                }
                if (!n.nine.empty()) {
                    const auto v = Floats(n.nine);
                    if (v.size() >= 4) {
                        spec.nine = true;
                        for (int i = 0; i < 4; i++)
                            spec.slice[i] = v[static_cast<size_t>(i)];
                    }
                }
                spec.tiled = n.tiled.empty() ? 0 : std::atoi(n.tiled.c_str());
                if (const auto scales = Floats(n.tileScale); !scales.empty()) {
                    spec.tileScale = scales[0];
                    spec.tileScaleY = scales.size() > 1 ? scales[1] : scales[0];
                }
                if (const auto base = Floats(n.baseSize); base.size() == 2) {
                    spec.baseW = base[0];
                    spec.baseH = base[1];
                }
                spec.clip = n.clipDirection;
                float tintAlpha = 1.0f;
                if (!n.tint.empty()) {
                    Color tint;
                    if (ParseColor(n.tint, tint)) {
                        spec.tint = tint;
                        tintAlpha = tint.a / 255.0f;
                    } else {
                        const auto v = Floats(n.tint);
                        if (v.size() >= 3) {
                            const auto byte = [](float f) {
                                return static_cast<uint8_t>(
                                    std::clamp(static_cast<int>(std::lround(f * 255.0f)), 0, 255));
                            };
                            spec.tint = {byte(v[0]), byte(v[1]), byte(v[2]), 255};
                        }
                    }
                }
                spec.alpha = tintAlpha * (n.alpha.empty() ? 1.0f : std::strtof(n.alpha.c_str(), nullptr));
                spec.keep = !n.keep.empty() && std::atoi(n.keep.c_str()) != 0;
                spec.cover = n.keep == "cover";
                spec.bilinear = n.bilinear;
                spec.grayscale = n.grayscale;
                canvas.Image(spec);
            }

            void PaintText(Ctx& c, const Style& s, float offX, float offY, float width,
                           const std::vector<SceneRun>& runs) {
                if (runs.empty())
                    return;
                // Auto height already measured this label. Reuse its fragments unless
                // the measured width changed the wrapping constraint.
                auto lines = !c.measuredLines.empty() && (c.n->w > 0 || s.nowrap)
                                 ? std::move(c.measuredLines)
                                 : Flow(runs, s, width > 0 ? width : -1);
                if (HasClass(*c.n, "ellipsis") && width > 0 && !lines.empty()) {
                    const bool extra = lines.size() > 1;
                    lines.resize(1);
                    Line& line = lines.front();
                    if (extra || line.width > width) {
                        const float dots = ExactStringWidth(RunFace(s, nullptr), "...");
                        const float available = std::max(0.0f, width - dots);
                        while (!line.frags.empty() && line.width > available) {
                            Frag& tail = line.frags.back();
                            if (tail.x >= available || tail.text.empty()) {
                                line.width = tail.x;
                                line.frags.pop_back();
                                continue;
                            }
                            // Search whole UTF-8 codepoint boundaries. Width is
                            // monotonic for this bitmap font, so even huge mod names
                            // do not repeatedly measure every shorter prefix.
                            std::vector<size_t> boundaries{0};
                            for (size_t at = 1; at < tail.text.size(); ++at)
                                if ((static_cast<unsigned char>(tail.text[at]) & 0xc0) != 0x80)
                                    boundaries.push_back(at);
                            boundaries.push_back(tail.text.size());
                            size_t lo = 0, hi = boundaries.size() - 1;
                            while (lo < hi) {
                                const size_t mid = (lo + hi + 1) / 2;
                                const float measured = ExactStringWidth(RunFace(s, tail.run),
                                                                        tail.text.substr(0, boundaries[mid]));
                                if (tail.x + measured <= available)
                                    lo = mid;
                                else
                                    hi = mid - 1;
                            }
                            tail.text = tail.text.substr(0, boundaries[lo]);
                            tail.w = ExactStringWidth(RunFace(s, tail.run), tail.text);
                            line.width = tail.x + tail.w;
                            if (tail.text.empty())
                                line.frags.pop_back();
                        }
                        if (dots <= width) {
                            line.frags.push_back({"...", line.width, nullptr, dots, -1});
                            line.width += dots;
                        }
                    }
                }
                const Face base = RunFace(s, nullptr);
                const FontMetrics m = MetricsFor(base);
                float blockW = width;
                if (blockW <= 0)
                    for (const Line& l : lines)
                        blockW = std::max(blockW, l.width);
                float top = c.ay + offY;
                // JSON UI labels draw like the game: line i starts i line steps below the
                // label's top (never centred in the label's box), and glyphs hang from the
                // top of their line, so the baseline sits one ascent below it.
                const bool explicitLabel = c.n->kind == SceneNode::Text;
                const float baselineLine = s.line;
                const SceneRun* styled = nullptr;
                Face face = base;
                Color runColor = s.color;
                for (const Line& line : lines) {
                    float x = c.ax + offX;
                    if (s.align == 1)
                        x += (blockW - line.width) * 0.5f;
                    else if (s.align == 2)
                        x += blockW - line.width;
                    const float baseline =
                        explicitLabel ? top + m.ascent
                                      : top + (baselineLine - (m.ascent + m.descent)) * 0.5f + m.ascent;
                    for (const Frag& f : line.frags) {
                        const SceneRun* run = f.run;
                        if (run != styled) {
                            styled = run;
                            face = RunFace(s, run);
                            runColor = run && run->colored == "1" ? ParseOr(run->color, s.color) : s.color;
                        }
                        Color color = runColor;
                        const float fx = x + f.x;
                        if (run && !run->background.empty() && run->background != "transparent") {
                            Color bg;
                            if (ParseColor(run->background, bg))
                                canvas.Solid(fx, baseline - m.ascent, f.w, m.ascent + m.descent, bg);
                        }
                        const bool clipBox = f.boxW >= 0 && run && run->overflow == "hidden";
                        if (clipBox)
                            canvas.PushClip(fx, top, fx + f.w, top + s.line);
                        if (scene.textBackdrop || scene.contrast) {
                            const int opacity = std::max(scene.textBackdrop, scene.contrast ? 85 : 0);
                            canvas.Solid(fx, baseline - m.ascent, f.w, m.ascent + m.descent,
                                         Rgb(0, uint8_t(color.a * opacity / 100)));
                            if (scene.contrast)
                                color = Rgb(0xffffff, color.a);
                        }
                        canvas.Text(face, f.text, fx, baseline, color);
                        if (run && (run->strike || run->underline) && !f.text.empty()) {
                            const float pixel = face.size / 8.0f;
                            const float advance = f.boxW >= 0 ? ExactStringWidth(face, f.text) : f.w;
                            const auto decorate = [&](float y) {
                                if (face.shadow) {
                                    Color shadow{static_cast<uint8_t>(color.r / 4),
                                                 static_cast<uint8_t>(color.g / 4),
                                                 static_cast<uint8_t>(color.b / 4), color.a};
                                    canvas.Solid(fx + pixel, y + pixel, advance, pixel, shadow);
                                }
                                canvas.Solid(fx, y, advance, pixel, color);
                            };
                            if (run->strike)
                                decorate(baseline - 3.0f * pixel);
                            if (run->underline)
                                decorate(baseline);
                        }
                        if (clipBox)
                            canvas.PopClip();
                    }
                    top += s.line;
                }
            }

            void PaintButton(Ctx& c) {
                const SceneNode& n = *c.n;
                const bool slider = n.kind == SceneNode::Slider;
                const bool off = HasClass(n, "off");
                const bool on = HasClass(n, "on");
                const bool hot = Hot(c.n);
                out.usesHover = true;
                const float w = c.w, h = n.h > 0 ? n.h : 20.0f;
                const float x = c.ax, y = c.ay;
                Style label = c.style;
                label.family = "minecraft-shadow";
                label.size = 8;
                label.line = 9;
                label.align = 1;
                label.nowrap = true;
                label.color = off ? Rgb(0xa0a0a0) : Rgb(0xffffff);
                const bool bevel = w >= 5 && h >= 7;
                const bool down = bevel && Pressed(n);
                const bool useSprites = !bevel && (scene.sprites || tex.Get("mcres:ui_menu_btn.png").handle);
                if (bevel) {
                    if (slider) {
                        canvas.Solid(x, y, w, h, Rgb(button::border));
                        canvas.Solid(x + 1, y + 1, w - 2, h - 2, Rgb(button::shadow));
                        Bevel(x + n.knob, y, 8, h, hot, down, off);
                    } else {
                        Bevel(x, y, w, h, hot, down, off, ToneOf(n));
                        if (on && !off) {
                            canvas.Solid(x + 2, y + (down ? 4 : 2), w - 4, 1, Rgb(0x80c65a));
                            label.color = Rgb(0xbaff94);
                        }
                    }
                } else if (useSprites) {
                    ImageSpec spec;
                    spec.src = off || slider ? "mcres:ui_menu_btn_off.png"
                               : hot         ? "mcres:ui_menu_btn_hi.png"
                                             : "mcres:ui_menu_btn.png";
                    spec.x = x;
                    spec.y = y;
                    spec.w = w;
                    spec.h = h;
                    spec.nine = true;
                    for (float& f : spec.slice)
                        f = 3;
                    canvas.Image(spec);
                    if (scene.theme == Theme::Replay && on && !off) {
                        // Use the normal game button, with a thin green selection cue.
                        canvas.Solid(x + 2, y + 2, std::max(0.0f, w - 4), 1, Rgb(0x80c65a));
                        label.color = Rgb(0xbaff94);
                    }
                    if (slider) {
                        ImageSpec knob;
                        knob.src = hot ? "mcres:ui_menu_btn_hi.png" : "mcres:ui_menu_btn.png";
                        knob.x = x + n.knob;
                        knob.y = y;
                        knob.w = 8;
                        knob.h = h;
                        knob.nine = true;
                        for (float& f : knob.slice)
                            f = 3;
                        canvas.Image(knob);
                    }
                } else {
                    const bool facing = scene.theme == Theme::Options || scene.theme == Theme::Replay;
                    canvas.Solid(x, y, w, h, hot && !off ? Rgb(0xffffff) : Rgb(0x000000));
                    uint32_t rim = off ? 0x2c2c2c : hot ? 0xafafaf : 0xaaaaaa;
                    uint32_t face = off ? 0x2c2c2c : hot ? 0x757575 : 0x6f6f6f;
                    if (on && !off) {
                        rim = 0x7fb85a;
                        face = 0x4c7a2f;
                    }
                    if (slider) {
                        rim = 0x2c2c2c;
                        face = 0x1f1f1f;
                    }
                    canvas.Solid(x + 1, y + 1, w - 3, 16, Rgb(rim));
                    canvas.Solid(x + 2, y + 2, w - 4, 15, Rgb(face));
                    if (!slider) {
                        const uint32_t shade = off ? 0x2c2c2c : hot && facing ? 0x5c5c5c : 0x565656;
                        const uint32_t edge = off ? 0x2c2c2c : hot ? 0x5c5c5c : 0x565656;
                        canvas.Solid(x + 1, y + 17, w - 2, 2, Rgb(shade));
                        canvas.Solid(x + w - 2, y + 1, 1, 16, Rgb(edge));
                    }
                }
                if (w > 4 && h > 4) {
                    PushPaintClip(x + 2, y + 2, x + w - 2, y + h - 2);
                    const float top = bevel ? std::floor((h - 8) / 2) : 6;
                    PaintText(c, label, 2, top + (down && !slider ? 1 : 0), w - 4, n.runs);
                    PopPaintClip();
                }
                if (slider && !bevel && !useSprites) {
                    const float kx = x + n.knob;
                    canvas.Solid(kx, y, 8, 20, Rgb(0x000000));
                    canvas.Solid(kx + 1, y + 1, 6, 16, Rgb(hot ? 0xbdbdbd : 0xaaaaaa));
                    canvas.Solid(kx + 1, y + 17, 6, 2, Rgb(0x565656));
                }
            }
        };
    }

    float MeasureWrappedTextHeight(const std::vector<SceneRun>& runs, float width) {
        Style style;
        style.nowrap = false;
        return static_cast<float>(Flow(runs, style, std::max(1.0f, width)).size()) * style.line;
    }

    namespace {
        // The colours of the views are fixed in the vertices. Their middle is the one of what they draw.
        void FinishViews(Rendered& out) {
            for (Batch& batch : out.batches)
                for (int at = batch.shift; at >= 0; at = out.shifts[static_cast<size_t>(at)].parent) {
                    Shift& shift = out.shifts[static_cast<size_t>(at)];
                    if (shift.view.empty())
                        continue;
                    const Bounds& box = batch.bounds;
                    shift.drawn.Add({box.left, box.top, box.right, box.bottom});
                    if (shift.tint != 0xFFFFFFFF)
                        for (UiVertex& vertex : batch.vertices)
                            vertex.abgr = TintPremultiplied(vertex.abgr, shift.tint);
                }
        }
    }

    ShiftState ViewOfShift(const Rendered& r, int shift) {
        ShiftState out;
        for (; shift >= 0; shift = r.shifts[static_cast<size_t>(shift)].parent) {
            const Shift& at = r.shifts[static_cast<size_t>(shift)];
            if (at.view.empty())
                continue;
            const HudViewState view = HudViewNow(CurrentHudOverrides(), at.view, at.drawn);
            out.transform = view.transform * out.transform;
            out.alpha *= view.alpha;
            out.viewed = true;
        }
        return out;
    }

    void RenderScene(const Scene& scene, const HoverSet& hover, TextureSource& textures, int guiW, int guiH,
                     Rendered& out, const Edges& edges) {
        Drawer drawer(scene, hover, textures, out, edges);
        drawer.Run(guiW, guiH);
        FinishViews(out);
        if (scene.opacityPercent < 100) {
            const unsigned opacity = std::clamp(scene.opacityPercent, 0, 100);
            for (auto& batch : out.batches)
                for (auto& vertex : batch.vertices) {
                    unsigned result = 0;
                    for (unsigned shift = 0; shift < 32; shift += 8)
                        result |= (((vertex.abgr >> shift & 255u) * opacity + 50) / 100) << shift;
                    vertex.abgr = result;
                }
        }
    }

    int HitTest(const Rendered& r, float x, float y, int below) {
        for (int i = std::min(static_cast<int>(r.hits.size()), below) - 1; i >= 0; i--) {
            const Hit& h = r.hits[static_cast<size_t>(i)];
            if (!h.pointer)
                continue;
            if (h.shift >= 0) {
                const ShiftState view = ViewOfShift(r, h.shift);
                if (view.viewed && !(view.transform == Affine{})) {
                    const auto at = view.transform.Inverse().Apply(x, y);
                    if (at[0] >= h.x0 && at[1] >= h.y0 && at[0] < h.x1 && at[1] < h.y1)
                        return i;
                    continue;
                }
            }
            if (x < h.x0 || y < h.y0 || x >= h.x1 || y >= h.y1)
                continue;
            if (x < h.cx0 || y < h.cy0 || x >= h.cx1 || y >= h.cy1)
                continue;
            return i;
        }
        return -1;
    }

    void HoverChain(const Rendered& r, int index, HoverSet& out) {
        out.clear();
        for (int i = index; i >= 0; i = r.hits[static_cast<size_t>(i)].parent)
            out.insert(r.hits[static_cast<size_t>(i)].node);
    }

    float PanoOffset(float span, double seconds) {
        const double t = std::fmod(seconds, 240.0) / 240.0;
        return static_cast<float>(-t * span);
    }
}
