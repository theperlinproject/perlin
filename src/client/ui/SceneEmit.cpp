#include <cstdlib>
#include "util/Resources.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/GuiScale.hpp"
#include "client/ui/Scrollbar.hpp"
#include "client/ui/HudOverrides.hpp"
#include "client/ui/HudRenderers.hpp"
#include "client/ui/ProfileImages.hpp"
#include "client/systems/hud/HudState.hpp"
#include "client/systems/hud/BetaBars.hpp"
#include "client/ui/BackdropPolicy.hpp"
#include "client/ui/WorldVolume.hpp"
#include "util/Strings.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/systems/sprites/UiTextureMeta.hpp"
#include <jsonui/detail/LabelStyle.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <optional>

namespace perlin::ui {
    namespace {
        std::string Num(float v) {
            char buffer[32];
            if (std::fabs(v - std::round(v)) < 0.0005f) {
                const auto digits =
                    std::to_chars(buffer, buffer + sizeof(buffer), static_cast<int>(std::lround(v)));
                return std::string(buffer, digits.ptr);
            }
            std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(v));
            return buffer;
        }

        std::string Hex(float r, float g, float b, float a) {
            const auto byte = [](float v) {
                return std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255);
            };
            constexpr char digits[] = "0123456789abcdef";
            std::string color(9, '#');
            size_t pos = 1;
            for (const int channel : {byte(r), byte(g), byte(b), byte(a)}) {
                color[pos++] = digits[channel >> 4];
                color[pos++] = digits[channel & 15];
            }
            return color;
        }

        std::string ActiveCodes(const std::string& text) {
            FormatState state;
            for (size_t i = 0; i < text.size(); i++) {
                if (!IsFormatCode(text, i))
                    continue;
                state.Apply(static_cast<unsigned char>(text[i + 2]));
                i += 2;
            }
            return state.Codes();
        }
    }

    void SceneWriter::Place(float& ax, float& ay, float& w, float& h) const {
        ax = transform.x + (ax - transform.x) * transform.scale;
        ay = transform.y + (ay - transform.y) * transform.scale;
        if (hudSpace.scale != 1.f) {
            ax = hudSpace.x + (ax - hudSpace.x) * hudSpace.scale;
            ay = hudSpace.y + (ay - hudSpace.y) * hudSpace.scale;
        }
        w *= transform.scale * hudSpace.scale;
        h *= transform.scale * hudSpace.scale;
    }

    void SceneWriter::Image(float ax, float ay, float w, float h, int z, std::string texture,
                            const ImageStyle& st) {
        Place(ax, ay, w, h);
        drawn.Add({ax, ay, ax + w, ay + h});
        ax -= ox;
        ay -= oy;
        if (w <= 0 || h <= 0)
            return;
        count++;
        SceneNode& n = Builder().Add();
        n.kind = SceneNode::Image;
        n.x = ax;
        n.y = ay;
        n.w = w;
        n.h = h;
        n.z = std::to_string(z);
        n.src = std::move(texture);
        n.bilinear = st.bilinear;
        n.grayscale = st.grayscale;
        if (st.u != 0 || st.v != 0 || st.uw >= 0 || st.vh >= 0)
            n.uv = Num(st.u) + " " + Num(st.v) + " " + Num(st.uw) + " " + Num(st.vh);
        if (st.hasNine)
            n.nine = Num(st.nine[0]) + " " + Num(st.nine[1]) + " " + Num(st.nine[2]) + " " + Num(st.nine[3]);
        if (st.tiled)
            n.tiled = std::to_string(st.tiled);
        const float tileScale = st.tileScale * transform.scale * hudSpace.scale;
        if (st.separateTileScale)
            n.tileScale = Num(tileScale) + " " + Num(st.tileScaleY * transform.scale * hudSpace.scale);
        else if (tileScale != 1.0f)
            n.tileScale = Num(tileScale);
        if (!st.clipDirection.empty() && st.clipRatio < 1.0f)
            n.clipDirection =
                st.clipDirection + " " + Num(st.clipRatio) + (st.clipPixelPerfect ? " pixelperfect" : "");
        if (st.baseW > 0 && st.baseH > 0)
            n.baseSize = Num(st.baseW) + " " + Num(st.baseH);
        if (st.r != 1.0f || st.g != 1.0f || st.b != 1.0f)
            n.tint = Num(st.r) + " " + Num(st.g) + " " + Num(st.b);
        if (const float alpha = st.alpha * transform.alpha; alpha != 1.0f)
            n.alpha = Num(alpha);
        if (st.cover)
            n.keep = "cover";
        else if (st.keepRatio)
            n.keep = "1";
        if (st.cursorEffect)
            n.cls = "cursor-effect";
        n.id = st.id;
    }

    void SceneWriter::Gradient(float ax, float ay, float w, float h, int z, bool vertical, const float c1[4],
                               const float c2[4]) {
        Place(ax, ay, w, h);
        drawn.Add({ax, ay, ax + w, ay + h});
        ax -= ox;
        ay -= oy;
        if (w <= 0 || h <= 0)
            return;
        const auto hex = [this](const float c[4]) {
            char buf[16];
            const auto q = [](float v) {
                return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
            };
            std::snprintf(buf, sizeof(buf), "#%02x%02x%02x%02x", q(c[0]), q(c[1]), q(c[2]),
                          q(c[3] * transform.alpha));
            return std::string(buf);
        };
        count++;
        SceneNode& n = Builder().Add();
        n.kind = SceneNode::Gradient;
        n.x = ax;
        n.y = ay;
        n.w = w;
        n.h = h;
        n.z = std::to_string(z);
        n.decorator =
            std::string(vertical ? "vertical" : "horizontal") + "-gradient(" + hex(c1) + " " + hex(c2) + ")";
    }

    void SceneWriter::Link(float ax, float ay, float w, float h, int z, const std::string& command) {
        Place(ax, ay, w, h);
        ax -= ox;
        ay -= oy;
        count++;
        SceneNode& n = Builder().Add();
        n.kind = SceneNode::Link;
        n.cls = "link";
        n.id = "link:" + command;
        n.x = ax;
        n.y = ay;
        n.w = w;
        n.h = h;
        n.z = std::to_string(z);
    }

    SceneNode& SceneWriter::BeginBox(float ax, float ay, float w, float h, int z, const std::string& cls,
                                     const std::string& id, bool clip, float scroll, const BoxSound& sound,
                                     bool inheritedClip, std::string_view animatedWidgetPath) {
        Place(ax, ay, w, h);
        count++;
        boxes++;
        SceneNode& n = Builder().Begin();
        n.kind = SceneNode::Box;
        n.cls = cls;
        n.inheritedClip = inheritedClip;
        n.animatedWidgetPath = animatedWidgetPath;
        if (clip)
            n.cls += n.cls.empty() ? "clip" : " clip";
        n.id = id;
        n.snd = sound.name;
        n.vol = sound.volume;
        n.pit = sound.pitch;
        n.x = ax - ox;
        n.y = ay - oy;
        n.w = w;
        n.h = h;
        n.z = z == kAutoZ ? "auto" : std::to_string(z);
        origins.emplace_back(ox, oy);
        ox = ax;
        oy = ay + scroll * transform.scale * hudSpace.scale;
        return n;
    }

    void SceneWriter::BeginLayer(int z, const std::string& layer) {
        count++;
        boxes++;
        SceneNode& n = Builder().Begin();
        n.kind = SceneNode::Box;
        n.layer = layer;
        n.x = -ox;
        n.y = -oy;
        n.w = 0;
        n.h = 0;
        n.z = std::to_string(z);
        origins.emplace_back(ox, oy);
        ox = 0;
        oy = 0;
    }

    void SceneWriter::Append(const std::vector<SceneNode>& nodes) {
        for (const auto& node : nodes) {
            auto& copy = Builder().Add(node);
            copy.x -= ox;
            copy.y -= oy;
        }
        count += nodes.size();
    }

    void SceneWriter::EndBox() {
        if (origins.empty())
            return;
        Builder().End();
        ox = origins.back().first;
        oy = origins.back().second;
        origins.pop_back();
    }

    void SceneWriter::BeginSection() {
        pending.clear();
        sectionBuilder = std::make_unique<SceneBuilder>(pending);
    }

    void SceneWriter::EndSection(const std::string& name) {
        sections[name] = std::move(pending);
        pending.clear();
        sectionBuilder.reset();
    }

    void SceneWriter::Rect(float ax, float ay, float w, float h, int z, float r, float g, float b, float a) {
        ImageStyle st;
        st.r = r;
        st.g = g;
        st.b = b;
        st.alpha = a;
        Image(ax, ay, w, h, z, "mc:white", st);
    }

    void SceneWriter::Item(float ax, float ay, float w, float h, int z, std::string itemKey, float alpha,
                           bool glint) {
        Place(ax, ay, w, h);
        drawn.Add({ax, ay, ax + w, ay + h});
        ax -= ox;
        ay -= oy;
        count++;
        SceneNode& n = Builder().Add();
        n.kind = SceneNode::Item;
        n.x = ax;
        n.y = ay;
        n.w = w;
        n.h = h;
        n.z = std::to_string(z);
        n.key = std::move(itemKey);
        alpha *= transform.alpha;
        if (alpha != 1.0f)
            n.alpha = Num(alpha);
        if (glint)
            n.glint = "1";
    }

    void SceneWriter::Volume(float ax, float ay, float w, float h, int z, std::string key, float alpha) {
        Item(ax, ay, w, h, z, std::move(key), alpha);
        Builder().Current().back().kind = SceneNode::Volume;
    }

    void SceneWriter::Text(float ax, float ay, float w, float h, int z, const std::vector<std::string>& lines,
                           const TextStyle& style) {
        if (lines.empty() || style.a <= 0.0f)
            return;
        TextStyle st = style;
        st.scale *= transform.scale * hudSpace.scale;
        st.linePadding *= transform.scale * hudSpace.scale;
        st.a *= transform.alpha;
        Place(ax, ay, w, h);
        drawn.Add({ax, ay, ax + w, ay + h});
        ax -= ox;
        ay -= oy;
        count++;
        const float size = FontEm(st.font) * st.scale;
        // Bedrock steps lines by the font's wrap height (10 units for the bitmap font) plus
        // line_padding; the 9-unit glyph line height is not the step.
        const float lineHeight =
            (st.font != FontKind::Bitmap
                 ? std::max(9.0f * st.scale, TenFont::Instance(st.font).CellHeight(st.scale))
                 : 10.0f * st.scale) +
            st.linePadding;
        SceneNode& n = Builder().Add();
        n.kind = SceneNode::Text;
        n.cls = st.font == FontKind::Ten ? "t ten" : "t";
        if (st.outline)
            n.cls += " o";
        else if (st.shadow)
            n.cls += " s";
        n.family = FontFamily(st.font);
        if (st.outline)
            n.family += "-outline";
        else if (st.shadow)
            n.family += "-shadow";
        n.family += "-size-" + Num(size);
        n.x = ax;
        n.y = ay;
        n.w = std::max(w, 1.0f);
        n.h = h;
        n.z = std::to_string(z);
        n.size = size;
        n.lineHeight = lineHeight;
        n.align = st.align;
        n.color = Hex(st.r, st.g, st.b, st.a);
        n.runs = ParseFormatRuns(lines.front(), "", st.a);
        if (lines.size() > 1) {
            std::string carry = ActiveCodes(lines.front());
            for (size_t i = 1; i < lines.size(); ++i) {
                SceneRun br;
                br.text = "\n";
                n.runs.push_back(std::move(br));
                carry += lines[i];
                for (SceneRun& run : ParseFormatRuns(carry, "", st.a))
                    n.runs.push_back(std::move(run));
                if (i + 1 < lines.size())
                    carry = ActiveCodes(carry);
            }
        }
    }

    namespace {
        bool ReadColor(const json::Value* v, float& r, float& g, float& b, float* a = nullptr) {
            if (v && v->IsString()) {
                static const std::pair<const char*, uint32_t> kNamed[] = {
                    {"white", 0xFFFFFF}, {"black", 0x000000},  {"red", 0xFF0000},    {"green", 0x00FF00},
                    {"blue", 0x0000FF},  {"yellow", 0xFFFF00}, {"cyan", 0x00FFFF},   {"magenta", 0xFF00FF},
                    {"grey", 0x808080},  {"gray", 0x808080},   {"orange", 0xFFA500}, {"purple", 0x800080},
                    {"pink", 0xFFC0CB},  {"brown", 0x8B4513},  {"nil", 0xFFFFFF}};
                std::string name;
                for (const char c : v->StringOrEmpty())
                    name += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                uint32_t rgb = 0;
                bool found = false;
                for (const auto& [key, value] : kNamed)
                    if (name == key) {
                        rgb = value;
                        found = true;
                    }
                if (!found && name.size() == 7 && name[0] == '#') {
                    char* end = nullptr;
                    rgb = static_cast<uint32_t>(std::strtoul(name.c_str() + 1, &end, 16));
                    found = end && *end == 0;
                }
                if (!found)
                    return false;
                r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
                g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
                b = static_cast<float>(rgb & 0xFF) / 255.0f;
                return true;
            }
            if (!v || !v->IsArray() || v->ArrayOrEmpty().size() < 3)
                return false;
            r = static_cast<float>(v->ArrayOrEmpty()[0].NumberOr(1));
            g = static_cast<float>(v->ArrayOrEmpty()[1].NumberOr(1));
            b = static_cast<float>(v->ArrayOrEmpty()[2].NumberOr(1));
            if (a && v->ArrayOrEmpty().size() >= 4)
                *a = static_cast<float>(v->ArrayOrEmpty()[3].NumberOr(1));
            return true;
        }
    }

    void SceneEmitter::EmitImage(const LNode& n, SceneWriter& out) {
        std::string texture = n.Str("texture");
        if (const json::Value* t = n.bag.Find("#texture"); t && t->IsString())
            texture = t->StringOrEmpty();
        if (texture.empty() || texture == "loading" || texture[0] == '$' || texture[0] == '#')
            return;
        ImageStyle st;
        st.cursorEffect = emitLayout == EmitLayout::Chest &&
                          (n.Bool("follows_cursor", false) || n.Bool("follows_cursor_inside_parent", false));
        if (const json::Value* uv = n.Get("uv"); uv && uv->IsArray() && uv->ArrayOrEmpty().size() >= 2) {
            st.u = static_cast<float>(uv->ArrayOrEmpty()[0].NumberOr(0));
            st.v = static_cast<float>(uv->ArrayOrEmpty()[1].NumberOr(0));
        }
        if (const json::Value* uv = n.Get("uv_size"); uv && uv->IsArray() && uv->ArrayOrEmpty().size() >= 2) {
            st.uw = static_cast<float>(uv->ArrayOrEmpty()[0].NumberOr(-1));
            st.vh = static_cast<float>(uv->ArrayOrEmpty()[1].NumberOr(-1));
        }
        if (st.uw == 0 && st.vh == 0)
            st.uw = st.vh = -1;
        st.hasNine = ReadNineSliceMargins(n.Get("nineslice_size"), st.nine);
        if (const auto* base = n.Get("base_size");
            base && base->IsArray() && base->ArrayOrEmpty().size() == 2) {
            st.baseW = static_cast<float>(base->ArrayOrEmpty()[0].NumberOr(0));
            st.baseH = static_cast<float>(base->ArrayOrEmpty()[1].NumberOr(0));
        }
        if (const json::Value* t = n.Get("tiled")) {
            if (t->IsBool() && t->BoolOr())
                st.tiled = 1;
            else if (t->IsString())
                st.tiled = t->StringOrEmpty() == "x" ? 2
                           : t->StringOrEmpty() == "y"
                               ? 3
                               : (t->StringOrEmpty() == "true" || t->StringOrEmpty() == "xy" ||
                                          t->StringOrEmpty() == "yx"
                                      ? 1
                                      : 0);
        }
        st.tileScale = static_cast<float>(n.Num("tiled_scale", 1.0));
        if (const auto* tile = n.Get("tiled_scale");
            tile && tile->IsArray() && tile->ArrayOrEmpty().size() == 2) {
            st.tileScale = static_cast<float>(tile->ArrayOrEmpty()[0].NumberOr(1));
            st.tileScaleY = static_cast<float>(tile->ArrayOrEmpty()[1].NumberOr(1));
            st.separateTileScale = true;
        }
        st.clipDirection = n.Str("clip_direction", "none");
        float removed = 0.0f;
        const json::Value* clip = n.bag.Find("#clip-ratio");
        if (!clip)
            clip = n.bag.Find("#clip_ratio");
        if (!clip)
            clip = n.Get("clip_ratio");
        if (clip && clip->IsNumber())
            removed = static_cast<float>(clip->NumberOr());
        st.clipRatio = 1.0f - std::clamp(removed, 0.0f, 1.0f);
        st.clipPixelPerfect = n.Bool("clip_pixelperfect", true);
        float colorAlpha = 1.0f;
        ReadColor(n.Get("color"), st.r, st.g, st.b, &colorAlpha);
        st.alpha = colorAlpha * n.alpha;
        st.cover = n.Bool("fill", false);
        st.keepRatio = n.Bool("keep_ratio", true);
        st.bilinear = n.Bool("bilinear", false);
        st.grayscale = n.Bool("grayscale", false);
        if (const auto* overrides = emitLayout == EmitLayout::Hud ? CurrentHudOverrides() : nullptr)
            if (const HudBarView* bar = overrides->Bar("xp"); bar && texture.contains("experiencebar")) {
                const uint32_t color = texture.contains("full") ? bar->color : bar->background;
                if (color != 0xFFFFFFFF) {
                    st.grayscale = true;
                    st.r = static_cast<float>(color >> 16 & 255) / 255.0f;
                    st.g = static_cast<float>(color >> 8 & 255) / 255.0f;
                    st.b = static_cast<float>(color & 255) / 255.0f;
                    st.alpha *= static_cast<float>(color >> 24) / 255.0f;
                }
            }
        if (st.alpha <= 0.0f)
            return;
        if (emitLayout == EmitLayout::Hud && texture.find("selected_hotbar_slot") != std::string::npos) {
            float hdx = 0.0f, hdy = 0.0f, hscale = 1.0f, halpha = 1.0f;
            if (!FilterHudElement("hotbar_selection_renderer", hdx, hdy, hscale, halpha) || halpha <= 0.0f)
                return;
            if (hudState && !hudState->hotbarSelection.enabled)
                hdx += hudState->selectionOffset * (hudState->betaWorld ? 20.f : n.w * (20.f / 24.f));
            if (hudState && hudState->hotbarSelection.enabled) {
                const auto& hs = hudState->hotbarSelection;
                const auto hotbarRect = HudElementRect("hotbar_slots_renderer");
                const float slotW = hotbarRect.valid ? hotbarRect.w / 9.0f : n.w * (20.0f / 24.0f);
                const float targetSlot = hs.slotPos < 0.0f ? static_cast<float>(hudState->selectedSlot)
                                                           : std::clamp(hs.slotPos, 0.0f, 8.0f);
                hdx += hs.dx + (targetSlot - static_cast<float>(hudState->selectedSlot)) * slotW;
                hdy += hs.dy;
                hscale *= hs.scale;
                halpha *= hs.alpha;
            }
            st.alpha *= halpha;
            if (st.alpha <= 0.0f)
                return;
            float x = n.ax, y = n.ay, width = n.w, height = n.h;
            if (hudState && hudState->betaWorld) {
                const BetaBars bars(hudState->guiW, hudState->guiH);
                x = bars.SelectionX(hudState->selectedSlot);
                y = bars.SelectionY();
                width = 24;
                height = 22;
                // The Beta selection covers only the first 22 rows of the widget.
                st.baseW = st.baseH = st.uw = 24;
                st.vh = 22;
                st.u = st.v = 0;
                st.hasNine = st.keepRatio = false;
            }
            const float nw = width * hscale;
            const float nh = height * hscale;
            const float sx = x + hdx + (width - nw) * 0.5f;
            const float sy = y + hdy + (height - nh) * 0.5f;
            RecordHudElementRect("hotbar_selection_renderer", {sx, sy, sx + nw, sy + nh});
            // hud_screen.json puts the selection 8 layers above its slot, the item 3 and the slot itself 1.
            const int layer = n.layer - (hudState && hudState->selectionBelowItems ? 6 : 0);
            out.Image(sx, sy, nw, nh, layer, std::move(texture), st);
            return;
        }
        out.Image(n.ax, n.ay, n.w, n.h, n.layer, std::move(texture), st);
    }

    // Another text in a label that was as wide as its own text stays at the same anchor.
    void SceneEmitter::EmitRelabeled(const LNode& source, const std::string& text, SceneWriter& out) {
        LNode& n = const_cast<LNode&>(source);
        std::vector<std::string> lines;
        for (size_t at = 0; at <= text.size();) {
            const size_t end = std::min(text.find('\n', at), text.size());
            lines.push_back(text.substr(at, end - at));
            at = end + 1;
        }
        const auto factor = jsonui::detail::label_number(n.p, "font_scale_factor", 1.f);
        const float scale =
            std::clamp(factor, 0.f, 64.f) * jsonui::font_size_multiplier(n.Str("font_size", "normal"));
        const auto widest = [&](const std::vector<std::string>& all) {
            float width = 0;
            for (const std::string& line : all)
                width = std::max(width, McFont::Instance().Width(line) * scale);
            return width;
        };
        const float before = widest(n.lines), after = widest(lines);
        const std::string anchor = n.Str("anchor_from");
        const float x = n.ax, y = n.ay, w = n.w, h = n.h;
        if (std::abs(before - w) <= 2.f * scale) {
            n.w = after + (w - before);
            n.ax += (w - n.w) * (anchor.ends_with("left") || anchor == "left_middle"     ? 0.f
                                 : anchor.ends_with("right") || anchor == "right_middle" ? 1.f
                                                                                         : .5f);
        }
        const float grown =
            (static_cast<float>(lines.size()) - static_cast<float>(n.lines.size())) * 10.f * scale;
        n.h += grown;
        n.ay -= grown * (anchor.starts_with("top") ? 0.f : anchor.starts_with("bottom") ? 1.f : .5f);
        n.lines.swap(lines);
        relabeling = true;
        EmitLabel(n, out);
        relabeling = false;
        n.lines.swap(lines);
        n.ax = x;
        n.ay = y;
        n.w = w;
        n.h = h;
    }

    void SceneEmitter::EmitLabel(const LNode& n, SceneWriter& out) {
        if (n.lines.empty())
            return;
        if (const auto* overrides = emitLayout == EmitLayout::Hud ? CurrentHudOverrides() : nullptr;
            overrides && !relabeling)
            if (const auto text = overrides->texts.find(n.id); text != overrides->texts.end())
                return EmitRelabeled(n, text->second, out);
        TextStyle st;
        const auto factor = jsonui::detail::label_number(n.p, "font_scale_factor", 1.f);
        const float scale =
            std::clamp(factor, 0.f, 64.f) * jsonui::font_size_multiplier(n.Str("font_size", "normal"));
        if (scale == 0.f)
            return;
        // Skip expensive formatting for fully clipped single-line text, leaving
        // room for the glyph overhang, outlines and shadows of scaled fonts.
        if (!paintingRow && cullScrolledText && scrollClip && n.lines.size() == 1 && n.h > 0 &&
            n.Bool("allow_clipping", true)) {
            const float margin = 32.f * scale + 2.f;
            if (n.ay + contentDelta + n.h + margin < scrollClip->ay ||
                n.ay + contentDelta > scrollClip->ay + scrollClip->h + margin)
                return;
        }
        st.scale = scale;
        float a = 1.0f;
        ReadColor(!n.enabled && n.Get("locked_color") ? n.Get("locked_color") : n.Get("color"), st.r, st.g,
                  st.b, &a);
        st.a = a * n.alpha * static_cast<float>(!n.enabled ? n.Num("locked_alpha", 1) : 1);
        st.shadow = n.Bool("shadow", false);
        st.outline = n.Bool("perlin_text_outline", false);
        // Anchors place the label rectangle. They do not set paragraph alignment.
        st.align = n.Str("text_alignment", "left");
        st.linePadding = jsonui::detail::label_number(n.p, "line_padding", 0.f) * scale;
        st.font = TenFont::Resolve(ParseFontKind(n.Str("font_type")));
        // A line of the bitmap font is 10 units high with its 8 unit cell in the middle, and the padding
        // belongs to both of its sides. Packs with icons of whole hearts, slots and crosshairs in their
        // font, or with one line of a padded label per window, are laid out for that.
        const float room = st.font == FontKind::Bitmap ? scale : 0.f;
        float y = n.ay + room + st.linePadding * 0.5f;
        size_t lines = n.lines.size();
        if (labelClip && room > 0 && n.Bool("allow_clipping", true)) {
            const float step = 10.f * scale + st.linePadding;
            const float textHeight = 8.f * scale + static_cast<float>(lines - 1) * step;
            const float cut = labelClip->ay - y, bottom = labelClip->ay + labelClip->h;
            // Small windows neither cut the top of their text nor show a sliver of the next line.
            const bool window = labelClip->h < textHeight + 2.f * step;
            if (window && cut > 0 && cut < scale && labelClip->ay + textHeight <= bottom)
                y = labelClip->ay;
            while (window && lines > 1 && y + static_cast<float>(lines - 1) * step >= bottom)
                --lines;
        }
        if (lines == n.lines.size())
            out.Text(n.ax, y, n.w, n.h, n.layer, n.lines, st);
        else
            out.Text(n.ax, y, n.w, n.h, n.layer, {n.lines.begin(), n.lines.begin() + lines}, st);
    }

    namespace {
        // The stack that a button of this row stands for.
        std::optional<SlotRef> StackOf(const LNode& n) {
            if (n.index < 0)
                return std::nullopt;
            if (n.collection == "container_items" || n.collection == "virtual_container_items")
                return SlotRef{SlotPart::Container, n.index};
            if (n.collection == "inventory_items")
                return SlotRef{SlotPart::Inventory, 9 + n.index};
            if (n.collection == "hotbar_items")
                return SlotRef{SlotPart::Inventory, n.index};
            return std::nullopt;
        }

        // Ordinary slots also bind drop_all to a keyboard shortcut. Only an explicit menu press
        // should route a pointer click through that action. The game takes it on the stacks of the
        // player as well as on those of the container.
        bool ChestDropPress(const LNode& n, const json::Value& mapping, std::optional<SlotRef> slot) {
            const auto stack = StackOf(n);
            // A nested button cannot redirect a press to a different stack.
            if (!stack || (slot && *slot != *stack))
                return false;
            const auto* from = mapping.Find("from_button_id");
            const auto* mode = mapping.Find("mapping_type");
            return from && mode && mode->StringOrEmpty() == "pressed" &&
                   (from->StringOrEmpty() == "button.menu_select" ||
                    from->StringOrEmpty() == "button.menu_ok" ||
                    from->StringOrEmpty() == "button.menu_secondary_select");
        }

        // A pack can give the plain press of a button one of the other ways to take a stack. Ordinary
        // slots have them on the secondary press and on the quick move.
        bool TakesOnPress(const json::Value& mapping) {
            const auto* from = mapping.Find("from_button_id");
            const auto source = from ? from->StringOrEmpty() : std::string_view{};
            const auto event = mapping.Find("to_button_id")->StringOrEmpty();
            return (source.empty() || source == "button.menu_select" || source == "button.menu_ok") &&
                   (event == "button.container_take_half_place_one" || event == "button.container_auto_place");
        }

        int FormButtonIndex(const LNode& n) {
            // A view binding can redirect a button to another option after layout, e.g. a store
            // card and its wishlist icon share the card's row but answer different options.
            const auto* name = n.bag.Find("#collection_name");
            const auto* index = n.bag.Find("#collection_index");
            if (!index || (name && name->StringOrEmpty() != "form_buttons"))
                return FormRow(n, "form_buttons");
            if (index->IsString())
                return ParseFormIndex(str::TrimView(index->StringOrEmpty())).value_or(-1);
            const double row = index->NumberOr(-1);
            if (row >= 0 && row <= std::numeric_limits<int>::max() && std::floor(row) == row)
                return static_cast<int>(row);
            return -1;
        }

        // The form command for a button event, or nothing when the event is not a form one.
        std::optional<std::string> FormCommand(const LNode& n, const std::string& event) {
            if (event == "button.form_button_click") {
                const int index = FormButtonIndex(n);
                return index >= 0 ? "fb:" + std::to_string(index) : std::string{};
            }
            if (event == "button.submit_custom_form")
                return "submit";
            if (event == "popup_dialog.left_button")
                return "fb:0";
            if (event == "popup_dialog.rightcancel_button")
                return "fb:1";
            const std::string row = std::to_string(std::max(0, FormRow(n, "custom_form")));
            if (event == "button.perlin_form_toggle")
                return "t:" + row;
            if (event == "button.perlin_form_dropdown")
                return "d:" + row;
            if (event == "button.perlin_form_input")
                return "i:" + row;
            if (event == "button.perlin_form_minus")
                return "s:" + row + ":-";
            if (event == "button.perlin_form_plus")
                return "s:" + row + ":+";
            if (event == "button.menu_exit" || event == "button.menu_cancel" ||
                event == "button.exit_dialog" || event.contains("close"))
                return "close";
            return std::nullopt;
        }

        // `slot` is the inventory slot the button is part of, if any.
        SceneHit ButtonCommand(const LNode& n, std::optional<SlotRef> slot = {}) {
            const json::Value* maps = n.Get("button_mappings");
            if (!maps || !maps->IsArray())
                return {};
            for (const json::Value& m : maps->ArrayOrEmpty()) {
                const json::Value* to = PointerButtonMapping(m) ? m.Find("to_button_id") : nullptr;
                if (!to || !to->IsString())
                    continue;
                if (auto command = FormCommand(n, to->StringOrEmpty()))
                    return {*std::move(command), {}};
            }
            for (const json::Value& m : maps->ArrayOrEmpty()) {
                const json::Value* to = PointerButtonMapping(m) ? m.Find("to_button_id") : nullptr;
                if (!to || !to->IsString() || n.index < 0)
                    continue;
                const bool autoPlace = to->StringOrEmpty() == "button.container_auto_place_one";
                if (to->StringOrEmpty() == "button.drop_all" && ChestDropPress(n, m, slot))
                    return {{}, *StackOf(n)};
                if (!autoPlace && to->StringOrEmpty() != "button.container_take_all_place_all" &&
                    !TakesOnPress(m))
                    continue;
                if (!autoPlace && slot)
                    return {{}, *slot};
                if (const auto stack = StackOf(n))
                    return autoPlace && stack->part == SlotPart::Container
                               ? SceneHit{{}, ControlRef{ControlKind::PlaceOne, n.index}}
                               : SceneHit{{}, *stack};
            }
            if (slot && !maps->ArrayOrEmpty().empty())
                return {{}, *slot};
            for (const json::Value& m : maps->ArrayOrEmpty()) {
                const json::Value* to = PointerButtonMapping(m) ? m.Find("to_button_id") : nullptr;
                if (!to || !to->IsString() || to->StringOrEmpty().empty() || to->StringOrEmpty()[0] == '$')
                    continue;
                const json::Value* from = m.Find("from_button_id");
                const json::Value* type = m.Find("mapping_type");
                if (type && type->IsString() && type->StringOrEmpty() == "focused" && from &&
                    from->IsString() && from->StringOrEmpty() != "button.menu_select" &&
                    from->StringOrEmpty() != "button.menu_ok")
                    continue;
                return {"jb:" + to->StringOrEmpty() +
                            (n.index >= 0 ? ":" + std::to_string(n.index) : std::string()),
                        {}};
            }
            return {};
        }

        // Whether `mapping` routes the screen-wide event `source` to its control.
        bool GlobalMapping(const json::Value& mapping, std::string_view source) {
            const auto* from = mapping.Find("from_button_id");
            const auto* mode = mapping.Find("mapping_type");
            return DesktopButtonMapping(mapping) && from && from->StringOrEmpty() == source && mode &&
                   mode->StringOrEmpty() == "global";
        }

        const LNode* HoverText(const LNode& n) {
            if (!n.visible)
                return nullptr;
            if (n.type == "custom" && n.Str("renderer") == "hover_text_renderer")
                return &n;
            for (const auto& kid : n.kids)
                if (const auto* found = HoverText(*kid))
                    return found;
            return nullptr;
        }

        const LNode* FindKid(const LNode& n, const std::string& name) {
            if (name.empty())
                return nullptr;
            for (const auto& kid : n.kids)
                if (kid->id == name)
                    return kid.get();
            return nullptr;
        }

        bool HasEditPlaceholder(const LNode& n, std::string_view name) {
            for (const auto& kid : n.kids)
                if (kid->visible && kid->type != "edit_box" &&
                    (kid->id == name || HasEditPlaceholder(*kid, name)))
                    return true;
            return false;
        }
    }

    namespace {
        template <class Predicate>
        bool PendingFormControl(const LNode& n, bool pending, const Predicate& matches) {
            if (!n.visible)
                return false;
            pending = pending || n.layoutAnimationPending;
            if (pending && matches(n))
                return true;
            for (const auto& child : n.kids)
                if (PendingFormControl(*child, pending, matches))
                    return true;
            return false;
        }
    }

    std::string ShortcutCommand(const LNode& root, std::string_view source) {
        if (!root.visible || !root.enabled)
            return {};
        const auto* mappings = root.type == "button" ? root.Get("button_mappings") : nullptr;
        if (mappings)
            for (const auto& mapping : mappings->ArrayOrEmpty()) {
                const auto* to = GlobalMapping(mapping, source) ? mapping.Find("to_button_id") : nullptr;
                if (!to)
                    continue;
                if (auto command = FormCommand(root, to->StringOrEmpty()); command && !command->empty())
                    return std::move(*command);
            }
        for (const auto& child : root.kids)
            if (auto command = ShortcutCommand(*child, source); !command.empty())
                return command;
        return {};
    }

    namespace {
        std::optional<int> PressedSlot(const LNode& button) {
            const auto* mappings = button.Get("button_mappings");
            if (!mappings)
                return std::nullopt;
            for (const auto& mapping : mappings->ArrayOrEmpty()) {
                const auto* to = PointerButtonMapping(mapping) ? mapping.Find("to_button_id") : nullptr;
                const auto* mode = mapping.Find("mapping_type");
                if (!to || (mode && mode->StringOrEmpty() != "pressed"))
                    continue;
                std::string_view event = to->StringOrEmpty();
                constexpr std::string_view prefix = "button.slot_";
                if (!event.starts_with(prefix))
                    continue;
                event.remove_prefix(prefix.size());
                if (event.size() == 1 && event[0] >= '1' && event[0] <= '9')
                    return event[0] - '1';
            }
            return std::nullopt;
        }

        void CollectSlotButtons(const LNode& node, std::vector<TouchSlotButton>& found) {
            if (!node.visible)
                return;
            if (node.type == "button" && node.enabled)
                if (const auto slot = PressedSlot(node))
                    found.push_back({node.ax, node.ay, node.w, node.h, *slot});
            for (const auto& kid : node.kids)
                CollectSlotButtons(*kid, found);
        }
    }

    std::vector<TouchSlotButton> HudSlotButtons(const LNode& root) {
        std::vector<TouchSlotButton> found;
        CollectSlotButtons(root, found);
        return found;
    }

    bool TurnCyclerPages(const LNode& root, std::string_view event, CyclerPages& pages) {
        if (!root.visible || !root.enabled || event.empty())
            return false;
        bool turned = false;
        if (root.cyclePages > 1) {
            const auto next = root.Str("next_sub_page_button_name");
            const auto previous = root.Str("prev_sub_page_button_name");
            std::string_view routed = event;
            if (const auto* mappings = root.Get("button_mappings");
                mappings && routed != next && routed != previous)
                for (const auto& mapping : mappings->ArrayOrEmpty())
                    if (const auto* to =
                            GlobalMapping(mapping, event) ? mapping.Find("to_button_id") : nullptr) {
                        routed = to->StringOrEmpty();
                        break;
                    }
            if (routed == next || routed == previous) {
                // The first page follows the last one and the last page precedes the first.
                const size_t step = routed == next ? 1 : root.cyclePages - 1;
                pages.insert_or_assign(root.instanceKey, (root.cyclePage + step) % root.cyclePages);
                turned = true;
            }
        }
        for (const auto& child : root.kids)
            turned |= TurnCyclerPages(*child, event, pages);
        return turned;
    }

    FormContentState CheckFormButtons(const LNode& root, const SceneDoc& scene, const AnimHost& anim,
                                      bool requireSubmit) {
        if (SceneHasId(scene, requireSubmit ? "submit" : "fb:", !requireSubmit))
            return FormContentState::Present;
        if (anim.TransitionActive("screen.entrance_push") ||
            PendingFormControl(root, false, [&](const LNode& n) {
                if (!n.enabled || n.type != "button")
                    return false;
                const auto hit = ButtonCommand(n);
                return requireSubmit ? hit.id == "submit" : hit.id.starts_with("fb:");
            }))
            return FormContentState::Pending;
        return FormContentState::Missing;
    }

    bool FormRowsAreInformational(const SceneDoc& scene, const std::vector<FormButton>& rows) {
        if (!SceneHasId(scene, "close", false))
            return false;
        bool displayed = false;
        for (const FormButton& row : rows) {
            if (!SelectableFormRow(row))
                continue;
            bool rowDisplayed = false;
            for (const std::string& line : str::Split(StripFormatCodes(row.text), '\n', true)) {
                const std::string text = str::Trim(line);
                if (text.empty())
                    continue;
                if (!SceneHasText(scene, text))
                    return false;
                rowDisplayed = true;
            }
            if (!rowDisplayed)
                return false;
            displayed = true;
        }
        return displayed;
    }

    bool FormIsPackPage(const LNode& root, const SceneDoc& scene,
                        std::initializer_list<std::string_view> sent) {
        if (!SceneHasId(scene, "close", false))
            return false;
        std::string known;
        for (const auto text : sent)
            known += StripFormatCodes(std::string(text)) + '\n';
        const auto ownText = [&](const auto& self, const LNode& n) -> bool {
            if (!n.visible || !n.paint || n.type == "button" || n.type == "edit_box")
                return false;
            const std::string text = str::Trim(StripFormatCodes(n.text));
            if (n.IsLabel() && !text.empty() && !known.contains(text))
                return true;
            return std::ranges::any_of(n.kids, [&](const auto& kid) {
                return self(self, *kid);
            });
        };
        return ownText(ownText, root);
    }

    FormContentState CheckFormText(const LNode& root, const SceneDoc& scene, const AnimHost& anim,
                                   const std::string& needle) {
        if (needle.empty() || SceneHasText(scene, needle))
            return FormContentState::Present;
        if (anim.TransitionActive("screen.entrance_push") ||
            PendingFormControl(root, false, [&](const LNode& n) {
                return n.IsLabel() && StripFormatCodes(n.text).find(needle) != std::string::npos;
            }))
            return FormContentState::Pending;
        return FormContentState::Missing;
    }

    namespace {
        // A button that is only pointed at or held does not lift the whole group with that artwork.
        bool AtRest(const LNode& parent, const LNode& kid) {
            if (!kid.visible)
                return false;
            if (parent.type != "button" || kid.id == parent.Str("default_control"))
                return true;
            return kid.id != parent.Str("hover_control") && kid.id != parent.Str("pressed_control");
        }

        int TopLayer(const LNode& n) {
            int z = n.layer;
            for (const auto& kid : n.kids)
                if (AtRest(n, *kid))
                    z = std::max(z, TopLayer(*kid));
            return z;
        }

        // The highest layer a slot paints on. Its empty panels must not lift it over what a pack
        // puts on top, like the icon of a price.
        std::optional<int> PaintedLayer(const LNode& n) {
            std::optional<int> z;
            if (n.paint && (n.IsImage() || n.IsLabel() || n.type == "custom"))
                z = n.layer;
            for (const auto& kid : n.kids)
                if (AtRest(n, *kid))
                    z = std::max(z, PaintedLayer(*kid));
            return z;
        }
    }

    namespace {

        BoxSound SoundOf(const LNode& n) {
            BoxSound sound;
            const json::Value* sn = n.Get("sound_name");
            if (!sn || !sn->IsString())
                return sound;
            sound.name = sn->StringOrEmpty();
            sound.volume = Num(static_cast<float>(n.Num("sound_volume", 1.0)));
            sound.pitch = Num(static_cast<float>(n.Num("sound_pitch", 1.0)));
            return sound;
        }
    }

    namespace {
        bool HasAnimatedArtwork(const LNode& n) {
            return std::ranges::any_of(n.kids, [](const auto& child) {
                return child->widgetArtwork && child->hasArtworkAnimation;
            });
        }
    }

    void SceneEmitter::ReadSlotTooltip(const SceneHit& hit, const LNode& slot) {
        const auto* label = HoverText(slot);
        if (!label) {
            slotTooltips[hit].clear();
            return;
        }
        // An ordinary collection binding still needs the item's enchantments, attributes and contents.
        // A view binding can instead compute a completely different label, including an empty one.
        const bool computed =
            label->src && std::ranges::any_of(label->src->bindings, [](const auto& binding) {
                const auto* target = binding.Find("target_property_name");
                return target && target->StringOrEmpty() == "#hover_text";
            });
        if (computed) {
            const auto* value = label->bag.Find("#hover_text");
            slotTooltips[hit] = value ? value->StringOrEmpty() : std::string{};
        } else {
            slotTooltips.erase(hit);
        }
    }

    bool SceneEmitter::AllowsSlotTransfer(const SceneHit& hit) const {
        const auto it = pointerActions.find(hit);
        if (it == pointerActions.end())
            return true;
        const auto& actions = it->second;
        return !actions.hoverOnly && actions.primary != "button.drop_all" &&
               actions.secondary != "button.drop_all";
    }

    std::string_view SceneEmitter::FirePointerAction(AnimHost* host, const SceneHit& hit,
                                                     bool secondary) const {
        const auto it = pointerActions.find(hit);
        if (it == pointerActions.end())
            return {};
        const auto& action = secondary ? it->second.secondary : it->second.primary;
        if (host && !action.empty())
            host->Fire(action);
        return action;
    }

    void SceneEmitter::VisitButton(const LNode& n, SceneWriter& out) {
        const bool enabled = n.enabled;
        const SceneHit command = enabled ? ButtonCommand(n, currentSlot) : SceneHit{};
        // A pack can build a slot from a plain panel, which leaves its button to stand for the slot.
        if (slotFinder && !currentSlot && !command.Empty())
            ReadSlotTooltip(command, n);
        if (const auto* mappings = n.Get("button_mappings");
            emitLayout == EmitLayout::Chest && !command.Empty() && mappings) {
            auto& actions = pointerActions[command];
            bool hover = false, other = false;
            for (const auto& mapping : mappings->ArrayOrEmpty()) {
                if (!PointerButtonMapping(mapping))
                    continue;
                const auto* mode = mapping.Find("mapping_type");
                if (mode && mode->StringOrEmpty() == "double_pressed")
                    continue;
                const auto* to = mapping.Find("to_button_id");
                const auto* from = mapping.Find("from_button_id");
                if (!to || to->StringOrEmpty().empty() || to->StringOrEmpty().starts_with('$'))
                    continue;
                if (to->StringOrEmpty() == "button.container_slot_hovered") {
                    hover = true;
                    continue;
                }
                if (to->StringOrEmpty() == "button.drop_all" && !ChestDropPress(n, mapping, currentSlot))
                    continue;
                other = true;
                const std::string_view source = from ? from->StringOrEmpty() : std::string_view{};
                if (source == "button.menu_secondary_select" && actions.secondary.empty())
                    actions.secondary = to->StringOrEmpty();
                else if ((source.empty() || source == "button.menu_select" || source == "button.menu_ok") &&
                         actions.primary.empty())
                    actions.primary = to->StringOrEmpty();
            }
            actions.hoverOnly = hover && !other;
        }
        const std::string defName = n.Str("default_control"), hoverName = n.Str("hover_control"),
                          pressedName = n.Str("pressed_control"), lockedName = n.Str("locked_control");
        const bool hasLocked = !enabled && !lockedName.empty() && FindKid(n, lockedName) != nullptr;
        // A form button shows its hover artwork even when nothing is mapped to it. The backend lets
        // clicks on such a button through to the controls behind it.
        const bool pointed = !command.Empty() || currentSlot || (enabled && emitLayout == EmitLayout::Screen);
        const bool hasHover = enabled && pointed && FindKid(n, hoverName) != nullptr;
        const bool hasPressed = enabled && emitLayout == EmitLayout::Screen && pressedName != hoverName &&
                                pressedName != defName && FindKid(n, pressedName) != nullptr;
        const BoxSound sound = command.Empty() && !currentSlot ? BoxSound() : SoundOf(n);
        const char* cls = pointed ? "bt" : "";
        if (HasAnimatedArtwork(n)) {
            out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, cls, command.id, false, 0.0f, sound,
                         false, pointed && enabled ? std::string_view(n.instanceKey) : std::string_view{})
                .target = command.target;
            for (const auto& kid : n.kids)
                if (kid->visible && kid->paint)
                    Visit(*kid, out);
            out.EndBox();
            return;
        }
        const auto artwork = [&](const LNode& kid, const std::string& state) {
            out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, state, "", false);
            Visit(kid, out);
            out.EndBox();
        };
        // "up" artwork gives way to the pressed one while the button is held.
        const std::string released = hasPressed ? " up" : "";
        out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, cls, command.id, false, 0.0f, sound).target =
            command.target;
        for (const auto& kid : n.kids) {
            if (!kid->visible)
                continue;
            if (kid->id == lockedName && hasLocked) {
                Visit(*kid, out);
            } else if (kid->id == defName) {
                if (!hasLocked)
                    artwork(*kid, hasHover ? "df" : hasPressed ? "up" : "");
            } else if (kid->id == hoverName) {
                if (hasHover)
                    artwork(*kid, "hv" + released);
            } else if (kid->id == pressedName) {
                if (hasPressed)
                    artwork(*kid, "pr");
            } else if (kid->id == lockedName) {
                continue;
            } else {
                Visit(*kid, out);
            }
        }
        out.EndBox();
    }

    std::string WidgetCommand(const LNode& n) {
        if (!n.enabled)
            return {};
        const auto name = n.Str("toggle_name");
        const bool radio = name == "custom_dropdown_radio_toggle";
        const bool checkbox = name == "custom_multiselect_checkbox";
        const int index = FormRow(n, radio      ? "custom_dropdown"
                                     : checkbox ? "custom_multiselect"
                                                : "custom_form");
        if (index < 0)
            return {};
        const std::string row = std::to_string(index);
        if (radio || checkbox)
            return "r:" + row;
        if (n.type == "dropdown" || name == "custom_dropdown" || name == "custom_multiselect")
            return "d:" + row;
        if (n.type == "toggle")
            return "t:" + row;
        if (n.type == "slider")
            return "k:" + row;
        if (n.type == "edit_box")
            return "i:" + row;
        return {};
    }

    namespace {
        void Shift(const LNode& n, float dx) {
            LNode& m = const_cast<LNode&>(n);
            m.ax += dx;
            for (const auto& kid : m.kids)
                Shift(*kid, dx);
        }
    }

    void SceneEmitter::VisitToggle(const LNode& n, SceneWriter& out) {
        bool on = n.Bool("toggle_default_state", false);
        if (const json::Value* st = n.bag.Find("#toggle_state"); st && st->IsBool())
            on = st->BoolOr();
        std::string rest = n.Str(on ? "checked_control" : "unchecked_control");
        if (!n.enabled) {
            const auto locked = n.Str(on ? "checked_locked_control" : "unchecked_locked_control");
            if (!locked.empty() && FindKid(n, locked))
                rest = locked;
        }
        const std::string hover = n.Str(on ? "checked_hover_control" : "unchecked_hover_control");
        std::vector<std::string> states;
        for (const char* key :
             {"checked_control", "unchecked_control", "checked_hover_control", "unchecked_hover_control",
              "checked_locked_control", "unchecked_locked_control", "checked_locked_hover_control",
              "unchecked_locked_hover_control"})
            if (std::string name = n.Str(key); !name.empty())
                states.push_back(std::move(name));
        std::string command = widgetNamer ? widgetNamer(n) : WidgetCommand(n);
        if (emitLayout != EmitLayout::Hud && n.enabled && n.Bool("radio_toggle_group", false) &&
            (emitLayout == EmitLayout::Chest || n.Str("toggle_name") != "custom_dropdown_radio_toggle")) {
            const auto* binding = n.bag.Find("#toggle_index");
            const int index = binding ? static_cast<int>(binding->NumberOr(-1)) : -1;
            const auto group = n.Str("toggle_name");
            if (index >= 0 && !group.empty())
                command = "radio:" + std::to_string(index) + ":" + group;
        }
        if (HasAnimatedArtwork(n)) {
            out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, command.empty() ? "" : "bt", command,
                         false, 0.0f, command.empty() ? BoxSound() : SoundOf(n), false,
                         command.empty() ? std::string_view{} : std::string_view(n.instanceKey));
            for (const auto& kid : n.kids)
                if (kid->visible && kid->paint)
                    Visit(*kid, out);
            out.EndBox();
            return;
        }
        const bool hasHover = !hover.empty() && FindKid(n, hover) != nullptr && !command.empty();
        out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, command.empty() ? "" : "bt", command, false,
                     0.0f, command.empty() ? BoxSound() : SoundOf(n));
        for (const auto& kid : n.kids) {
            if (!kid->visible)
                continue;
            if (!rest.empty() && kid->id == rest) {
                out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, hasHover ? "df" : "", "", false);
                Visit(*kid, out);
                out.EndBox();
            } else if (kid->id == hover) {
                if (hasHover) {
                    out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, "hv", "", false);
                    Visit(*kid, out);
                    out.EndBox();
                }
            } else if (std::ranges::find(states, kid->id) == states.end()) {
                Visit(*kid, out);
            }
        }
        out.EndBox();
    }

    void SceneEmitter::VisitSlider(const LNode& n, SceneWriter& out) {
        double steps = 1, value = 0;
        if (const json::Value* st = n.bag.Find("#slider_steps"); st && st->IsNumber())
            steps = st->NumberOr();
        if (const json::Value* v = n.bag.Find("#slider_value"); v && v->IsNumber())
            value = v->NumberOr();
        const float f = static_cast<float>(std::clamp(steps > 1 ? value / (steps - 1) : value, 0.0, 1.0));
        const std::string boxName = n.Str("slider_box_control", "slider_box");
        const LNode* box = FindKid(n, boxName);
        const float boxW = box ? box->w : 0.0f;
        const std::string command = WidgetCommand(n);
        if (!command.empty())
            sliderTracks[command] = {n.ax + boxW * 0.5f, std::max(1.0f, n.w - boxW)};
        progressName = n.Str("progress_control", "slider_progress");
        progressHoverName = n.Str("progress_hover_control", "slider_progress_hover");
        progressLeft = n.ax;
        progressWidth = boxW * 0.5f + f * (n.w - boxW);
        out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, command.empty() ? "" : "bt", command, false);
        const std::string barHover = n.Str("hover_control");
        for (const auto& kid : n.kids)
            if (kid->visible && kid->id != barHover && kid->id != boxName)
                Visit(*kid, out);
        for (const auto& kid : n.kids) {
            if (!kid->visible || kid->id != boxName)
                continue;
            const float dx = n.ax + f * (n.w - boxW) - kid->ax;
            Shift(*kid, dx);
            const LNode* rest = FindKid(*kid, kid->Str("default_control", "default"));
            const LNode* hover = FindKid(*kid, kid->Str("hover_control", "hover"));
            if (rest) {
                out.BeginBox(kid->ax, kid->ay, kid->w, kid->h, SceneWriter::kAutoZ,
                             hover && !command.empty() ? "df" : "", "", false);
                Visit(*rest, out);
                out.EndBox();
            }
            if (hover && !command.empty()) {
                out.BeginBox(kid->ax, kid->ay, kid->w, kid->h, SceneWriter::kAutoZ, "hv", "", false);
                Visit(*hover, out);
                out.EndBox();
            }
            Shift(*kid, -dx);
        }
        out.EndBox();
        progressWidth = -1;
    }

    void SceneEmitter::VisitEditBox(const LNode& n, SceneWriter& out) {
        std::string text, placeholder;
        bool focused = false;
        const bool hasField = editText && editText(n, text, placeholder, focused);
        focused = focused && n.enabled;
        EditBoxText field;
        const EditBoxText* previousEdit = activeEdit;
        activeEdit = hasField ? &field : nullptr;
        if (hasField) {
            field.label = n.Str("text_control", "display_text");
            field.placeholder = n.Str("place_holder_control", "place_holder_control");
            field.hidePlaceholder = focused || !text.empty();
            field.shown = focused ? text + "_" : text;
            if (!field.hidePlaceholder && !placeholder.empty() &&
                (field.placeholder.empty() || !HasEditPlaceholder(n, field.placeholder)))
                field.shown = "\xC2\xA7"
                              "7" +
                              placeholder;
        }
        const std::string command = widgetNamer ? widgetNamer(n) : WidgetCommand(n);
        const std::string rest = n.Str("default_control", "default"), hover = n.Str("hover_control", "hover");
        const std::string pressed = n.Str("pressed_control", "pressed"),
                          locked = n.Str("locked_control", "locked");
        const bool hasHover = FindKid(n, hover) != nullptr && !command.empty();
        out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, command.empty() ? "" : "bt", command, false);
        for (const auto& kid : n.kids) {
            if (!kid->visible)
                continue;
            const bool useLocked = !n.enabled && FindKid(n, locked);
            if (kid->id == locked) {
                if (useLocked)
                    Visit(*kid, out);
                continue;
            }
            if (useLocked && (kid->id == rest || kid->id == hover || kid->id == pressed))
                continue;
            const bool shownRest = focused ? kid->id == pressed : kid->id == rest;
            if (shownRest) {
                out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, hasHover && !focused ? "df" : "", "",
                             false);
                Visit(*kid, out);
                out.EndBox();
            } else if (kid->id == hover) {
                if (hasHover && !focused) {
                    out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, "hv", "", false);
                    Visit(*kid, out);
                    out.EndBox();
                }
            } else if (kid->id != rest && kid->id != pressed) {
                Visit(*kid, out);
            }
        }
        out.EndBox();
        activeEdit = previousEdit;
    }

    void SceneEmitter::ClearScrollIndex() {
        projection = {};
    }

    void SceneEmitter::IndexScroll(const LNode& root) {
        ClearScrollIndex();
        bool valid = true;
        size_t contents = 0, views = 0;
        struct Bounds {
            float top, bottom;
        };
        const auto visit = [&](const auto& self, const LNode& node, bool moving) -> Bounds {
            Bounds bounds{node.ay, node.ay + node.h};
            if (!node.visible)
                return {INFINITY, -INFINITY};
            if (node.type == "scroll_view") {
                ++views;
                if (node.scrollHorizontal || node.touchScrollbar || node.Bool("touch_mode", false) ||
                    node.Bool("jump_to_bottom_on_update", false) || node.bag.Find("#force_scroll_to_end"))
                    valid = false;
            }
            if (node.scrollViewport) {
                if (projection.port || moving || node.scrollRange <= 0)
                    valid = false;
                projection.port = &node;
            }
            if (node.scrollContent) {
                if (moving || !node.Bool("allow_clipping", true))
                    valid = false;
                ++contents;
                moving = true;
            }
            if (node.scrollMax > 0) {
                if (moving || projection.box || node.type != "scrollbar_box")
                    valid = false;
                projection.box = &node;
            }
            // These controls have additional input, paint or layout state.
            if (node.type == "slider" || node.type == "edit_box" || node.type == "tooltip" ||
                node.type == "grid_page_indicator" || node.type == "dropdown")
                valid = false;
            if (moving && (node.type == "custom" || !node.Bool("allow_clipping", true) || node.h < 0 ||
                           !std::isfinite(bounds.top) || !std::isfinite(bounds.bottom)))
                valid = false;
            if (moving && node.IsLabel()) {
                const float scale =
                    std::clamp(jsonui::detail::label_number(node.p, "font_scale_factor", 1.f), 0.f, 64.f) *
                    jsonui::font_size_multiplier(node.Str("font_size", "normal"));
                const float margin =
                    (32.f + std::abs(jsonui::detail::label_number(node.p, "line_padding", 0.f))) * scale *
                        std::max<size_t>(1, node.lines.size()) +
                    2.f;
                bounds.top -= margin;
                bounds.bottom += margin;
            }
            RowIndex* rows = nullptr;
            if (moving && node.kids.size() >= 6 &&
                (node.type == "grid" || node.type == "stack_panel" || node.type == "panel")) {
                rows = &projection.rows[&node];
                rows->prefixBottom.reserve(node.kids.size());
                rows->suffixTop.reserve(node.kids.size());
            }
            for (const auto& kid : node.kids) {
                const Bounds child = self(self, *kid, moving);
                bounds.top = std::min(bounds.top, child.top);
                bounds.bottom = std::max(bounds.bottom, child.bottom);
                if (rows) {
                    rows->prefixBottom.push_back(rows->prefixBottom.empty()
                                                     ? child.bottom
                                                     : std::max(child.bottom, rows->prefixBottom.back()));
                    rows->suffixTop.push_back(child.top);
                }
            }
            // Prefix maxima and suffix minima preserve authored order and tolerate
            // overlapping children, negative offsets and multiple tiles per line.
            if (rows)
                for (size_t i = rows->suffixTop.size() - 1; i > 0; --i)
                    rows->suffixTop[i - 1] = std::min(rows->suffixTop[i - 1], rows->suffixTop[i]);
            if (node.scrollViewport || node.scrollContent)
                projection.layers[&node] = TopLayer(node);
            return bounds;
        };
        visit(visit, root, false);
        if (!valid || views != 1 || !contents || !projection.port ||
            (projection.box && projection.box->scrollMax != projection.port->scrollRange)) {
            ClearScrollIndex();
            return;
        }
        projection.root = &root;
        projection.offset = projection.port->scrollOffset;
    }

    bool SceneEmitter::ProjectScroll(float request) {
        const auto* port = projection.port;
        if (!port || !std::isfinite(request))
            return false;
        const float range = port->scrollRange;
        const auto pixels = [range](float v) {
            return v == range ? v : std::trunc(v * 8.f) * .125f;
        };
        projection.offset = std::clamp(request, 0.f, range);
        projection.translation = pixels(port->scrollOffset) - pixels(projection.offset);
        if (const auto* box = projection.box)
            projection.thumbDelta =
                box->scrollTrackTop + projection.offset / range * (box->scrollTrackHeight - box->h) - box->ay;
        return true;
    }

    int SceneEmitter::PanelLayer(const LNode& n) const {
        const auto it = projection.layers.find(&n);
        return it == projection.layers.end() ? TopLayer(n) : it->second;
    }

    void SceneEmitter::VisitChildren(const LNode& n, SceneWriter& out) {
        size_t first = 0, last = n.kids.size();
        if (!paintingRow && last >= 6 && scrollClip && scrollClip == projection.port && cullScrolledText) {
            if (const auto it = projection.rows.find(&n); it != projection.rows.end()) {
                const auto& rows = it->second;
                const float top = scrollClip->ay - contentDelta;
                first = std::ranges::lower_bound(rows.prefixBottom, top - 2) - rows.prefixBottom.begin();
                last = std::ranges::upper_bound(rows.suffixTop, top + scrollClip->h + 2) -
                       rows.suffixTop.begin();
                // Rows store local paint, never textures or GPU resources. Cache whole rows
                // (including both hover states) so a later scroll can expose either edge.
                for (size_t i = first; i < last; ++i) {
                    const LNode* row = n.kids[i].get();
                    if (const auto hit = projection.painted.find(row); hit != projection.painted.end()) {
                        out.Append(hit->second);
                        continue;
                    }
                    SceneWriter local;
                    paintingRow = true;
                    Visit(*row, local);
                    paintingRow = false;
                    out.Append(local.Nodes());
                    if (projection.cachedNodes + local.Elements() > 1024 ||
                        projection.painted.size() >= 128) {
                        projection.painted.clear();
                        projection.cachedNodes = 0;
                    }
                    if (local.Elements() <= 1024) {
                        projection.cachedNodes += local.Elements();
                        projection.painted.emplace(row, std::move(local.Nodes()));
                    }
                }
                return;
            }
        }
        for (size_t i = first; i < last; ++i)
            Visit(*n.kids[i], out);
    }

    void SceneEmitter::VisitScroll(const LNode& n, SceneWriter& out) {
        // jsonui has already clamped the offset and placed the scroll content.
        // Reapplying it here moves the content twice and undercounts its extent.
        const bool horizontal = n.scrollHorizontal;
        const float length = horizontal ? n.w : n.h;
        const float content = length + n.scrollRange;
        if (n.scrollRange >= contentHeight - viewportHeight) {
            contentHeight = content;
            viewportHeight = length;
            const float cross = horizontal ? n.ay + std::max(0.f, n.h - 6) : n.ax + std::max(0.f, n.w - 6);
            const auto bar =
                MakeScrollbar(cross, horizontal ? n.ax : n.ay, length, content,
                              &n == projection.port ? projection.offset : n.scrollOffset, n.scrollRange);
            fallbackThumb = {bar.thumbY, bar.thumbH, bar.top, bar.h, bar.maxScroll, bar.x, bar.w, horizontal};
        }
        const auto* outerClip = scrollClip;
        scrollClip = &n;
        out.BeginBox(n.ax, n.ay, n.w, n.h, PanelLayer(n), "", "", true);
        for (const auto& kid : n.kids)
            Visit(*kid, out);
        out.EndBox();
        scrollClip = outerClip;
    }

    bool SceneEmitter::VisitChanged(const LNode& n, SceneWriter& out) {
        const HudOverrides* overrides = CurrentHudOverrides();
        if (!overrides || changed == &n || parent == &n)
            return false;
        const std::string renderer = n.type == "custom" ? n.Str("renderer") : std::string();
        const bool visible = n.visible && (n.alpha > 0 || n.descendantAlpha > 0);
        const HudControlView* view = overrides->Find(n.id, renderer);
        if (overrides->record && (!n.id.empty() || !renderer.empty())) {
            HudControlSeen seen{n.id, renderer, {}, visible && !(view && view->hidden), n.ax, n.ay, n.w, n.h};
            for (const std::string& line : n.lines)
                seen.text += (seen.text.empty() ? "" : "\n") + line;
            SeenHudControls().push_back(std::move(seen));
        }
        if (!visible)
            return true;
        std::string key;
        if (view)
            key = overrides->controls.contains(n.id) ? n.id : renderer;
        else if (overrides->hotbar && n.id == "hotbar_parent" && n.index >= 0 && n.index < 9 && hudState)
            key = std::string(kHotbarSlotView) + std::to_string(n.index) + ":" +
                  std::to_string(hudState->selectedSlot) + ":" +
                  SceneNumber(20 * HotbarScale(hudState->guiW, hudState->hotbarScale));
        if (key.empty())
            return false;
        if (view && view->hidden)
            return true;
        const bool chatBefore = out.Sections().contains("chat_lines");
        SceneNode& box =
            out.BeginBox(n.ax, n.ay, n.w, n.h, TopLayer(n) + (view ? view->layer : 0), "hud-view", "", false);
        box.key = key;
        if (view && view->tint != 0xFFFFFFFF)
            box.tint = HudTint(view->tint);
        SceneNode copy;
        copy.kind = SceneNode::Box;
        copy.cls = box.cls;
        copy.key = box.key;
        copy.tint = box.tint;
        const LNode* before = std::exchange(changed, &n);
        Visit(n, out);
        changed = before;
        out.EndBox();
        // The chat is placed outside of the controls.
        if (!chatBefore && out.Sections().contains("chat_lines"))
            chatViews.push_back(std::move(copy));
        return true;
    }

    void SceneEmitter::Visit(const LNode& n, SceneWriter& out) {
        if (emitLayout == EmitLayout::Hud && VisitChanged(n, out))
            return;
        if (!n.visible || (n.alpha <= 0 && n.descendantAlpha <= 0))
            return;
        // A slot, clip or named layer can visit the same control again inside its wrapper.
        if (parent == &n)
            return VisitProjected(n, out);
        // Apply once to the slot subtree, after per-element mod transforms.
        const auto savedSpace = out.hudSpace;
        if (emitLayout == EmitLayout::Hud && hudState && hudState->hotbarScale != 1.f &&
            savedSpace.scale == 1.f) {
            const auto& id = n.id;
            if (id == "exp_rend" || id == "exp_rend_resizable" || id == "exp_progress_bar_and_hotbar" ||
                id == "hotbar" || id == "desktop_hotbar" || id == "pocket_hotbar" || id == "hotbar_panel" ||
                id == "hotbar_grid_frame" || id.starts_with("hotbar_slot") ||
                id.starts_with("hotbar_start_cap") || id.starts_with("hotbar_end_cap") ||
                n.collection == "hotbar_items" ||
                (n.type == "custom" && n.Str("renderer").starts_with("hotbar_")))
                out.hudSpace = {hudState->guiW * .5f, hudState->guiH,
                                HotbarScale(hudState->guiW, hudState->hotbarScale)};
        }
        const auto* outer = parent;
        const auto standsOnHotbar = [&] {
            if (n.id == "hud_actionbar_text")
                return true;
            return n.type == "custom" &&
                   (n.id == "heart_rend" || n.id == "armor_rend" || n.id == "hunger_rend" ||
                    n.id.starts_with("bubbles_rend") || n.id.starts_with("horse_heart_rend"));
        };
        const bool raised = emitLayout == EmitLayout::Hud && hudState && hudState->hotbarScale > 1.f &&
                            savedSpace.scale == 1.f && n.ay > hudState->guiH * .5f && standsOnHotbar();
        float lift = raised ? 31.f * (HotbarScale(hudState->guiW, hudState->hotbarScale) - 1.f) : 0.f;
        // Translate the text subtree once, including pack backgrounds and clipping.
        const bool wasSliding = slidingText;
        if (!slidingText && emitLayout == EmitLayout::Hud && hudState &&
            (hudState->itemSlideY || hudState->actionSlideY)) {
            const auto matches = [&](std::string_view token) {
                return n.id.contains(token) || n.instanceKey.contains(token);
            };
            if (matches("item_name") || matches("item_text")) {
                lift -= hudState->itemSlideY;
                slidingText = true;
            } else if (matches("actionbar") || matches("action_bar")) {
                lift -= hudState->actionSlideY;
                slidingText = true;
            }
        }
        if (lift)
            out.TranslateY(-lift);
        parent = &n;
        const bool insideParent = n.Bool("follows_cursor_inside_parent", false);
        if (outer && (n.alpha > 0 || !n.kids.empty()) && (insideParent || n.Bool("follows_cursor", false))) {
            // Substitute the pointer for the parent anchor. The evaluated position already
            // includes anchor_to, authored offsets and the current animation sample.
            const auto anchor = n.Str("anchor_from");
            const float fx = anchor.ends_with("left") || anchor == "left_middle"     ? 0.f
                             : anchor.ends_with("right") || anchor == "right_middle" ? 1.f
                                                                                     : .5f;
            const float fy = anchor.starts_with("top") ? 0.f : anchor.starts_with("bottom") ? 1.f : .5f;
            const float left = outer->ax - n.ax, top = outer->ay - n.ay;
            if (emitLayout != EmitLayout::Chest) {
                // The backend moves this box, so the pointer needs no new scene.
                SceneNode& box = out.BeginBox(outer->ax + outer->w * fx, outer->ay + outer->h * fy, 0, 0,
                                              TopLayer(n), "follows-pointer", "", false);
                if (!n.Bool("allow_clipping", true))
                    box.layer = "top";
                if (insideParent)
                    box.key = SceneNumber(left) + " " + SceneNumber(top) + " " +
                              SceneNumber(left + std::max(0.f, outer->w - n.w)) + " " +
                              SceneNumber(top + std::max(0.f, outer->h - n.h));
                VisitProjected(n, out);
                out.EndBox();
                if (lift)
                    out.TranslateY(lift);
                slidingText = wasSliding;
                out.hudSpace = savedSpace;
                parent = outer;
                return;
            }
            const size_t painted = out.Painted();
            const float px = outer->ax + shiftX, py = outer->ay + shiftY;
            float dx = pointerX - (px + outer->w * fx);
            float dy = pointerY - (py + outer->h * fy);
            if (insideParent) {
                dx = std::clamp(dx, left, left + std::max(0.f, outer->w - n.w));
                dy = std::clamp(dy, top, top + std::max(0.f, outer->h - n.h));
            }
            const float oldX = shiftX, oldY = shiftY;
            shiftX += dx;
            shiftY += dy;
            out.Translate(dx, dy);
            VisitProjected(n, out);
            out.Translate(-dx, -dy);
            // Most containers have a control for the picked item, which shows nothing here.
            followsPointer |= out.Painted() != painted;
            shiftX = oldX;
            shiftY = oldY;
        } else {
            VisitProjected(n, out);
        }
        if (lift)
            out.TranslateY(lift);
        slidingText = wasSliding;
        out.hudSpace = savedSpace;
        parent = outer;
    }

    void SceneEmitter::VisitProjected(const LNode& n, SceneWriter& out) {
        // A pack can put the named content beside the viewport instead of under it.
        // Clip that content to its own port and leave sibling chrome stationary.
        const auto portFor = []<typename Node>(const Node& node) -> const LNode* {
            if constexpr (requires { node.scrollClipSource; })
                return node.scrollClipSource;
            return nullptr;
        };
        if (const auto* port = portFor(n); port && port != scrollClip && n.Bool("allow_clipping", true)) {
            const auto* outer = scrollClip;
            scrollClip = port;
            out.BeginBox(port->ax, port->ay, port->w, port->h, PanelLayer(n), "", "", true);
            Visit(n, out);
            out.EndBox();
            scrollClip = outer;
            return;
        }
        const float delta = &n == projection.box
                                ? projection.thumbDelta
                                : (projection.port && n.scrollContent ? projection.translation : 0.f);
        if (delta == 0)
            return VisitPlaced(n, out);
        out.TranslateY(delta);
        contentDelta += delta;
        VisitPlaced(n, out);
        contentDelta -= delta;
        out.TranslateY(-delta);
    }

    namespace {
        // Layout panels can inherit a collection row used only for bindings. Wrapping one as
        // a slot would swallow all the actual cells and merge their hover controls.
        bool ContainsSlotPanel(const LNode& n) {
            return std::ranges::any_of(n.kids, [](const auto& kid) {
                return (kid->type == "input_panel" && kid->index >= 0 && !kid->collection.empty()) ||
                       ContainsSlotPanel(*kid);
            });
        }
    }

    void SceneEmitter::VisitPlaced(const LNode& n, SceneWriter& out) {
        // Only reject bounded paint. Labels, overflowing children, slot mappings and
        // interaction targets can extend beyond a nominal control rectangle.
        if (!paintingRow && scrollClip && !slotFinder && !currentSlot && elements.empty() && n.IsImage() &&
            n.kids.empty() && n.w > 0 && n.h > 0 &&
            (n.ay + contentDelta + n.h < scrollClip->ay - 1 ||
             n.ay + contentDelta > scrollClip->ay + scrollClip->h + 1 || n.ax + n.w < scrollClip->ax - 1 ||
             n.ax > scrollClip->ax + scrollClip->w + 1) &&
            n.Bool("allow_clipping", true))
            return;
        if (activeEdit && activeEdit->hidePlaceholder && !activeEdit->placeholder.empty() &&
            n.id == activeEdit->placeholder)
            return;
        if (slotFinder && !currentSlot && n.enabled) {
            if (const auto slot = slotFinder(n); slot && !ContainsSlotPanel(n)) {
                const int layer = PaintedLayer(n).value_or(n.layer);
                out.BeginBox(n.ax, n.ay, n.w, n.h, layer, "slot", {}, false).target = *slot;
                currentSlot = slot;
                Visit(n, out);
                currentSlot.reset();
                out.EndBox();
                ReadSlotTooltip({{}, *slot}, n);
                return;
            }
        }
        if (!elements.empty() && grouped != &n) {
            if (const auto it = elements.find(n.id); it != elements.end()) {
                std::string id = it->second;
                if (n.index >= 0 && !n.collection.empty())
                    id += "-" + std::to_string(n.index);
                int z = n.layer;
                const std::function<void(const LNode&)> deepest = [&](const LNode& k) {
                    z = std::max(z, k.layer);
                    for (const auto& kid : k.kids)
                        deepest(*kid);
                };
                deepest(n);
                out.BeginBox(n.ax, n.ay, n.w, n.h, z, "el " + it->second, id, false);
                const LNode* saved = grouped;
                grouped = &n;
                Visit(n, out);
                grouped = saved;
                out.EndBox();
                return;
            }
        }
        if (IsScrollBar(n)) {
            if (n.scrollMax >= thumb.range)
                thumb = ThumbOf(n, contentDelta);
            if (n.type == "scrollbar_box") {
                out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, "bt", "scrollbar", false);
                for (const auto& kid : n.kids)
                    Visit(*kid, out);
                out.EndBox();
                return;
            }
        }
        if (n.type == "button") {
            VisitButton(n, out);
            return;
        }
        if (n.type == "toggle" || n.type == "dropdown") {
            VisitToggle(n, out);
            return;
        }
        if (n.type == "slider") {
            VisitSlider(n, out);
            return;
        }
        if (n.type == "edit_box") {
            VisitEditBox(n, out);
            return;
        }
        if (progressWidth >= 0 && (n.id == progressName || n.id == progressHoverName)) {
            out.BeginBox(n.ax, n.ay, std::max(0.0f, progressWidth - (n.ax - progressLeft)), n.h, TopLayer(n),
                         "", "", true);
            const float saved = progressWidth;
            progressWidth = -1;
            Visit(n, out);
            progressWidth = saved;
            out.EndBox();
            return;
        }
        if (activeEdit && n.type == "label" &&
            (n.id == activeEdit->label || n.id == "$text_edit_text_control")) {
            if (activeEdit->shown.empty())
                return;
            LNode& shown = const_cast<LNode&>(n);
            const std::vector<std::string> saved = shown.lines;
            shown.lines = {activeEdit->shown};
            EmitLabel(shown, out);
            shown.lines = saved;
            return;
        }
        if (n.type == "scroll_view" && n.scrollRange >= contentHeight - viewportHeight)
            scrollSpeed = std::clamp(static_cast<float>(n.Num("scroll_speed", 16.0)), 0.f, 65536.f);
        // Older standalone jsonui builds identify the viewport only by name.
        const auto isViewport = [this]<typename Node>(const Node& node) {
            if constexpr (requires { node.scrollViewport; })
                return node.scrollViewport;
            else
                return !viewportName.empty() && node.id == viewportName;
        };
        if (isViewport(n)) {
            VisitScroll(n, out);
            return;
        }
        if (n.type == "scroll_view") {
            auto oldViewport = std::move(viewportName);
            viewportName = n.Str("scroll_view_port", n.Str("scrolling_view_port", "scrolling_view_port"));
            for (const auto& kid : n.kids)
                Visit(*kid, out);
            viewportName = std::move(oldViewport);
            return;
        }
        const bool visualBackdrop =
            n.IsImage() || (n.type == "custom" && n.Str("renderer") == "gradient_renderer");
        // Vanilla's backdrop fades with the text. One with an opacity of its own is a panel of a pack.
        const bool actionBar = n.instanceKey.contains("actionbar") || n.id.contains("actionbar");
        const bool keepBackdrop = actionBar && (actionBarBackground || !n.Str("alpha").starts_with('@'));
        const bool hideBackdrop = visualBackdrop && emitLayout == EmitLayout::Hud && !keepBackdrop &&
                                  IsHudTextBackdrop(n.id, n.instanceKey);
        if (hideBackdrop) {
            // Keep any children, labels and input mappings on the original layout.
        } else if (n.IsImage()) {
            EmitImage(n, out);
        } else if (n.IsLabel()) {
            EmitLabel(n, out);
        } else if (n.type == "custom" && n.Str("renderer") == "gradient_renderer") {
            float c1[4] = {1, 1, 1, 1}, c2[4] = {1, 1, 1, 1};
            ReadColor(n.Get("color1"), c1[0], c1[1], c1[2], &c1[3]);
            ReadColor(n.Get("color2"), c2[0], c2[1], c2[2], &c2[3]);
            c1[3] *= n.alpha;
            c2[3] *= n.alpha;
            out.Gradient(n.ax, n.ay, n.w, n.h, n.layer,
                         n.Str("gradient_direction", "vertical") != "horizontal", c1, c2);
        } else if (n.type == "custom") {
            const std::string name = n.Str("renderer");
            if (name == "hover_text_renderer" && emitLayout == EmitLayout::Screen) {
                if (const auto* label = n.bag.Find("#hover_text");
                    n.alpha > 0 && label && !label->StringOrEmpty().empty()) {
                    // Backend hit testing selects the painted state of the button.
                    out.BeginBox(n.ax, n.ay, 0, 0, n.layer, "pack-tooltip", "", false).key =
                        label->StringOrEmpty();
                    out.EndBox();
                }
                VisitChildren(n, out);
                return;
            }
            auto it = renderers.find(name);
            if (it != renderers.end()) {
                it->second(n, out);
            } else if (std::ranges::find(unknown, name) == unknown.end()) {
                unknown.push_back(name);
            }
        }
        const bool clipFlag = n.Bool("clips_children", false) && n.type != "button" && !n.kids.empty();
        if (clipFlag && (n.w <= 0 || n.h <= 0))
            return;
        const auto* previousClip = labelClip;
        if (clipFlag) {
            labelClip = &n;
            out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, "", "", true, 0.0f, {}, true);
        }
        VisitChildren(n, out);
        if (clipFlag) {
            out.EndBox();
            labelClip = previousClip;
        }
    }

    void RegisterPlayerPreviews(SceneEmitter& emitter) {
        RegisterProfileImages(emitter);
        const auto mark = [](const LNode& n, SceneWriter& out, const char* cls) {
            out.BeginBox(n.ax, n.ay, n.w, n.h, n.layer, cls, "", false);
            out.EndBox();
        };
        emitter.Register("paper_doll_renderer", [mark](const LNode& n, SceneWriter& out) {
            mark(n, out, n.Str("rotation") == "gesture_x" ? "player drag" : "player doll");
        });
        emitter.Register("live_player_renderer", [mark](const LNode& n, SceneWriter& out) {
            mark(n, out, "player look");
        });
        emitter.Register("live_horse_renderer", [](const LNode& n, SceneWriter& out) {
            const auto* id = n.bag.Find("#entity_id");
            if (!id || id->StringOrEmpty().empty())
                return;
            const auto* look = n.bag.Find("#look_at_cursor");
            const char* cls = look && look->BoolOr() ? "actor-preview look" : "actor-preview";
            out.BeginBox(n.ax, n.ay, n.w, n.h, n.layer, cls, "", false).key = id->StringOrEmpty();
            out.EndBox();
        });
        emitter.Register("3d_structure_renderer", [](const LNode& n, SceneWriter& out) {
            if (const auto volume = WorldVolume::Read(n.bag); volume && n.w > 0 && n.h > 0 && n.alpha > 0)
                out.Volume(n.ax, n.ay, n.w, n.h, n.layer, volume->Key(), n.alpha);
        });
    }

    SceneDoc SceneEmitter::Emit(const LNode& root, float guiW, float guiH, EmitLayout layout) {
        if (projection.root != &root || layout != EmitLayout::Screen)
            ClearScrollIndex();
        contentDelta = 0;
        emitLayout = layout;
        followsPointer = false;
        pointerActions.clear();
        sliderTracks.clear();
        SceneWriter writer;
        changed = nullptr;
        chatViews.clear();
        writer.Nodes().reserve(lastNodes);
        unknown.clear();
        slotTooltips.clear();
        viewportName.clear();
        scrollClip = nullptr;
        scrollSpeed = 16;
        contentHeight = viewportHeight = 0;
        thumb = {};
        fallbackThumb = {};
        Visit(root, writer);
        // Some server forms omit the optional authored scrollbar entirely.
        // Supply one on the existing scroll viewport without changing layout.
        if (layout == EmitLayout::Screen && thumb.range <= 0 && fallbackThumb.range > 0) {
            thumb = fallbackThumb;
            const auto bar = thumb.Bar();
            if (thumb.horizontal) {
                writer.Rect(bar.top, bar.x, bar.h, bar.w, 100, .1f, .1f, .1f, .75f);
                writer.Rect(bar.thumbY, bar.x, bar.thumbH, bar.w, 101, .65f, .65f, .65f, 1.f);
            } else {
                writer.Rect(bar.x, bar.top, bar.w, bar.h, 100, .1f, .1f, .1f, .75f);
                writer.Rect(bar.x, bar.thumbY, bar.w, bar.thumbH, 101, .65f, .65f, .65f, 1.f);
            }
        }

        SceneDoc result;
        result.scene.theme = layout == EmitLayout::Chest ? Theme::Chest : Theme::Hud;
        result.scene.packOverlay = layout == EmitLayout::Chest || layout == EmitLayout::Screen;
        auto& sec = writer.Sections();
        std::vector<SceneNode> chat;
        if (sec.contains("chat_lines")) {
            // Bottom chat stands on a line 60 px above the bottom; top chat starts under the
            // paper doll in the top left corner, or at the very top when the doll is turned off.
            constexpr float kTopChatUnderDollY = 58.0f;
            constexpr float kTopChatY = 2.0f;
            const float chatTop = sec.contains("chat_top_doll") ? kTopChatUnderDollY
                                  : sec.contains("chat_top")    ? kTopChatY
                                                                : guiH - 60.0f - 180.0f;
            kit::Container(chat, "chat-lines", sec["chat_scroll"].empty() ? 0.f : kChatGutter, chatTop, 328,
                           180, "30", std::move(sec["chat_lines"]));
            kit::Container(chat, "chat-scroll", 0, chatTop, 4, 180, "31", std::move(sec["chat_scroll"]));
            kit::Container(chat, "chat-input", 2, guiH - 14.0f, guiW - 4.0f, 12, "32",
                           std::move(sec["chat_input"]));
            for (SceneNode& box : chatViews) {
                box.z = "30";
                box.children = std::move(chat);
                chat.clear();
                chat.push_back(std::move(box));
            }
        }
        std::vector<SceneNode> hud = std::move(writer.Nodes());
        auto& out = result.scene.nodes;
        auto& first = layout == EmitLayout::Screen ? chat : hud;
        auto& second = layout == EmitLayout::Screen ? hud : chat;
        out = std::move(first.empty() ? second : first);
        if (!second.empty()) {
            out.reserve(out.size() + second.size());
            kit::Append(out, second);
        }
        lastNodes = out.size();
        for (auto& [name, list] : sec)
            if (name != "chat_lines" && name != "chat_scroll" && name != "chat_input" && name != "chat_top" &&
                name != "chat_top_doll")
                result.scene.lists[name] = std::move(list);
        return result;
    }
}
