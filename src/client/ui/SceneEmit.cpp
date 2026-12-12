#include <cstdlib>
#include "util/Resources.hpp"
#include "client/ui/SceneEmit.hpp"
#include "client/ui/BackdropPolicy.hpp"
#include "util/Strings.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/systems/sprites/UiTextureMeta.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <functional>

namespace perlin::ui {
    namespace {
        std::string Num(float v) {
            char buffer[32];
            if (std::fabs(v - std::round(v)) < 0.0005f)
                std::snprintf(buffer, sizeof(buffer), "%d", static_cast<int>(std::lround(v)));
            else
                std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(v));
            return buffer;
        }

        std::string Hex(float r, float g, float b, float a) {
            const auto byte = [](float v) {
                return std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255);
            };
            char buffer[16];
            std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x%02x", byte(r), byte(g), byte(b), byte(a));
            return buffer;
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

    void SceneWriter::Image(float ax, float ay, float w, float h, int z, const std::string& texture,
                            const ImageStyle& st) {
        ax -= ox;
        ay -= oy;
        if (w <= 0 || h <= 0)
            return;
        count++;
        SceneNode n;
        n.kind = SceneNode::Image;
        n.x = ax;
        n.y = ay;
        n.w = w;
        n.h = h;
        n.z = std::to_string(z);
        n.src = texture;
        n.bilinear = st.bilinear;
        n.grayscale = st.grayscale;
        if (st.u != 0 || st.v != 0 || st.uw >= 0 || st.vh >= 0)
            n.uv = Num(st.u) + " " + Num(st.v) + " " + Num(st.uw) + " " + Num(st.vh);
        if (st.hasNine)
            n.nine = Num(st.nine[0]) + " " + Num(st.nine[1]) + " " + Num(st.nine[2]) + " " + Num(st.nine[3]);
        if (st.tiled)
            n.tiled = std::to_string(st.tiled);
        if (st.separateTileScale)
            n.tileScale = Num(st.tileScale) + " " + Num(st.tileScaleY);
        else if (st.tileScale != 1.0f)
            n.tileScale = Num(st.tileScale);
        if (!st.clipDirection.empty() && st.clipRatio < 1.0f)
            n.clipDirection =
                st.clipDirection + " " + Num(st.clipRatio) + (st.clipPixelPerfect ? " pixelperfect" : "");
        if (st.baseW > 0 && st.baseH > 0)
            n.baseSize = Num(st.baseW) + " " + Num(st.baseH);
        if (st.r != 1.0f || st.g != 1.0f || st.b != 1.0f)
            n.tint = Num(st.r) + " " + Num(st.g) + " " + Num(st.b);
        if (st.alpha != 1.0f)
            n.alpha = Num(st.alpha);
        if (st.cover)
            n.keep = "cover";
        else if (st.keepRatio)
            n.keep = "1";
        n.id = st.id;
        Builder().Add(std::move(n));
    }

    void SceneWriter::Gradient(float ax, float ay, float w, float h, int z, bool vertical, const float c1[4],
                               const float c2[4]) {
        ax -= ox;
        ay -= oy;
        if (w <= 0 || h <= 0)
            return;
        const auto hex = [](const float c[4]) {
            char buf[16];
            const auto q = [](float v) {
                return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
            };
            std::snprintf(buf, sizeof(buf), "#%02x%02x%02x%02x", q(c[0]), q(c[1]), q(c[2]), q(c[3]));
            return std::string(buf);
        };
        count++;
        SceneNode n;
        n.kind = SceneNode::Gradient;
        n.x = ax;
        n.y = ay;
        n.w = w;
        n.h = h;
        n.z = std::to_string(z);
        n.decorator =
            std::string(vertical ? "vertical" : "horizontal") + "-gradient(" + hex(c1) + " " + hex(c2) + ")";
        Builder().Add(std::move(n));
    }

    void SceneWriter::Link(float ax, float ay, float w, float h, int z, const std::string& command) {
        ax -= ox;
        ay -= oy;
        count++;
        SceneNode n;
        n.kind = SceneNode::Link;
        n.cls = "link";
        n.id = "link:" + command;
        n.x = ax;
        n.y = ay;
        n.w = w;
        n.h = h;
        n.z = std::to_string(z);
        Builder().Add(std::move(n));
    }

    void SceneWriter::BeginBox(float ax, float ay, float w, float h, int z, const std::string& cls,
                               const std::string& id, bool clip, float scroll, const BoxSound& sound,
                               bool inheritedClip) {
        count++;
        SceneNode n;
        n.kind = SceneNode::Box;
        n.cls = cls;
        n.inheritedClip = inheritedClip;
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
        Builder().Begin(std::move(n));
        origins.emplace_back(ox, oy);
        ox = ax;
        oy = ay + scroll;
    }

    void SceneWriter::BeginLayer(int z, const std::string& layer) {
        count++;
        SceneNode n;
        n.kind = SceneNode::Box;
        n.layer = layer;
        n.x = -ox;
        n.y = -oy;
        n.w = 0;
        n.h = 0;
        n.z = std::to_string(z);
        Builder().Begin(std::move(n));
        origins.emplace_back(ox, oy);
        ox = 0;
        oy = 0;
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

    void SceneWriter::Item(float ax, float ay, float w, float h, int z, const std::string& itemKey,
                           float alpha, bool glint) {
        ax -= ox;
        ay -= oy;
        count++;
        SceneNode n;
        n.kind = SceneNode::Item;
        n.x = ax;
        n.y = ay;
        n.w = w;
        n.h = h;
        n.z = std::to_string(z);
        n.key = itemKey;
        if (alpha != 1.0f)
            n.alpha = Num(alpha);
        if (glint)
            n.glint = "1";
        Builder().Add(std::move(n));
    }

    void SceneWriter::Text(float ax, float ay, float w, float h, int z, const std::vector<std::string>& lines,
                           const TextStyle& st) {
        if (lines.empty() || st.a <= 0.0f)
            return;
        ax -= ox;
        ay -= oy;
        count++;
        const float size = FontEm(st.font) * st.scale;
        const float lineHeight =
            (st.font != FontKind::Bitmap ? TenFont::Instance(st.font).LineHeight(st.scale)
                                         : 9.0f * st.scale) +
            st.linePadding;
        SceneNode n;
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
        std::string carry;
        for (size_t i = 0; i < lines.size(); i++) {
            if (i) {
                SceneRun br;
                br.text = "\n";
                n.runs.push_back(std::move(br));
            }
            const std::string line = carry + lines[i];
            for (SceneRun& run : ParseFormatRuns(line, "", st.a))
                n.runs.push_back(std::move(run));
            carry = ActiveCodes(line);
        }
        Builder().Add(std::move(n));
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
                for (const char c : v->string)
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
            if (!v || !v->IsArray() || v->array.size() < 3)
                return false;
            r = static_cast<float>(v->array[0].NumberOr(1));
            g = static_cast<float>(v->array[1].NumberOr(1));
            b = static_cast<float>(v->array[2].NumberOr(1));
            if (a && v->array.size() >= 4)
                *a = static_cast<float>(v->array[3].NumberOr(1));
            return true;
        }
    }

    void SceneEmitter::EmitImage(const LNode& n, SceneWriter& out) {
        std::string texture = n.Str("texture");
        if (const json::Value* t = n.bag.Find("#texture"); t && t->IsString())
            texture = t->string;
        if (texture.empty() || texture == "loading" || texture[0] == '$' || texture[0] == '#')
            return;
        ImageStyle st;
        if (const json::Value* uv = n.Get("uv"); uv && uv->IsArray() && uv->array.size() >= 2) {
            st.u = static_cast<float>(uv->array[0].NumberOr(0));
            st.v = static_cast<float>(uv->array[1].NumberOr(0));
        }
        if (const json::Value* uv = n.Get("uv_size"); uv && uv->IsArray() && uv->array.size() >= 2) {
            st.uw = static_cast<float>(uv->array[0].NumberOr(-1));
            st.vh = static_cast<float>(uv->array[1].NumberOr(-1));
        }
        if (st.uw == 0 && st.vh == 0)
            st.uw = st.vh = -1;
        st.hasNine = ReadNineSlice(n.Get("nineslice_size"), st.nine);
        if (const auto* base = n.Get("base_size"); base && base->IsArray() && base->array.size() == 2) {
            st.baseW = static_cast<float>(base->array[0].NumberOr(0));
            st.baseH = static_cast<float>(base->array[1].NumberOr(0));
        }
        if (const json::Value* t = n.Get("tiled")) {
            if (t->IsBool() && t->boolean)
                st.tiled = 1;
            else if (t->IsString())
                st.tiled = t->string == "x" ? 2
                           : t->string == "y"
                               ? 3
                               : (t->string == "true" || t->string == "xy" || t->string == "yx" ? 1 : 0);
        }
        st.tileScale = static_cast<float>(n.Num("tiled_scale", 1.0));
        if (const auto* tile = n.Get("tiled_scale"); tile && tile->IsArray() && tile->array.size() == 2) {
            st.tileScale = static_cast<float>(tile->array[0].NumberOr(1));
            st.tileScaleY = static_cast<float>(tile->array[1].NumberOr(1));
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
            removed = static_cast<float>(clip->number);
        st.clipRatio = 1.0f - std::clamp(removed, 0.0f, 1.0f);
        st.clipPixelPerfect = n.Bool("clip_pixelperfect", true);
        float colorAlpha = 1.0f;
        ReadColor(n.Get("color"), st.r, st.g, st.b, &colorAlpha);
        st.alpha = colorAlpha * n.alpha;
        st.cover = n.Bool("fill", false);
        st.keepRatio = n.Bool("keep_ratio", true);
        st.bilinear = n.Bool("bilinear", false);
        st.grayscale = n.Bool("grayscale", false);
        if (st.alpha <= 0.0f)
            return;
        out.Image(n.ax, n.ay, n.w, n.h, n.layer, texture, st);
    }

    void SceneEmitter::EmitLabel(const LNode& n, SceneWriter& out) {
        if (n.lines.empty())
            return;
        TextStyle st;
        float scale = static_cast<float>(n.Num("font_scale_factor", 1.0));
        const std::string size = n.Str("font_size", "normal");
        if (size == "small")
            scale *= 0.5f;
        else if (size == "large")
            scale *= 2.0f;
        else if (size == "extra_large")
            scale *= 4.0f;
        st.scale = scale;
        float a = 1.0f;
        ReadColor(!n.enabled && n.Get("locked_color") ? n.Get("locked_color") : n.Get("color"), st.r, st.g,
                  st.b, &a);
        st.a = a * n.alpha * static_cast<float>(!n.enabled ? n.Num("locked_alpha", 1) : 1);
        st.shadow = n.Bool("shadow", false);
        st.outline = n.Bool("perlin_text_outline", false);
        st.align = n.Str("text_alignment");
        if (st.align.empty()) {
            // The omitted alignment follows the label's own anchor. Explicit
            // alignment always wins (including intentionally padded server text).
            const auto anchor = n.Str("anchor_to", "center");
            st.align = anchor.find("left") != std::string::npos    ? "left"
                       : anchor.find("right") != std::string::npos ? "right"
                                                                   : "center";
        }
        st.linePadding = static_cast<float>(n.Num("line_padding", 0));
        st.font = TenFont::Resolve(ParseFontKind(n.Str("font_type")));
        out.Text(n.ax, n.ay, n.w, n.h, n.layer, n.lines, st);
    }

    namespace {
        std::string ButtonCommand(const LNode& n) {
            const json::Value* maps = n.Get("button_mappings");
            if (!maps || !maps->IsArray())
                return {};
            for (const json::Value& m : maps->array) {
                if (!PointerButtonMapping(m))
                    continue;
                const json::Value* to = m.Find("to_button_id");
                if (!to || !to->IsString())
                    continue;
                const std::string& id = to->string;
                if (id == "button.form_button_click")
                    return n.index >= 0 ? "fb:" + std::to_string(n.index) : std::string{};
                if (id == "button.submit_custom_form")
                    return "submit";
                if (id == "popup_dialog.left_button")
                    return "fb:0";
                if (id == "popup_dialog.rightcancel_button")
                    return "fb:1";
                if (id == "button.perlin_form_toggle")
                    return "t:" + std::to_string(std::max(0, n.index));
                if (id == "button.perlin_form_dropdown")
                    return "d:" + std::to_string(std::max(0, n.index));
                if (id == "button.perlin_form_input")
                    return "i:" + std::to_string(std::max(0, n.index));
                if (id == "button.perlin_form_minus")
                    return "s:" + std::to_string(std::max(0, n.index)) + ":-";
                if (id == "button.perlin_form_plus")
                    return "s:" + std::to_string(std::max(0, n.index)) + ":+";
                if (id == "button.menu_exit" || id == "button.menu_cancel" || id == "button.exit_dialog" ||
                    id.contains("close"))
                    return "close";
            }
            for (const json::Value& m : maps->array) {
                const json::Value* to = PointerButtonMapping(m) ? m.Find("to_button_id") : nullptr;
                if (!to || !to->IsString() || to->string != "button.container_take_all_place_all" ||
                    n.index < 0)
                    continue;
                if (n.collection == "container_items")
                    return "k" + std::to_string(n.index);
                if (n.collection == "inventory_items")
                    return "s" + std::to_string(9 + n.index);
                if (n.collection == "hotbar_items")
                    return "s" + std::to_string(n.index);
            }
            for (const json::Value& m : maps->array) {
                const json::Value* to = PointerButtonMapping(m) ? m.Find("to_button_id") : nullptr;
                if (!to || !to->IsString() || to->string.empty() || to->string[0] == '$')
                    continue;
                const json::Value* from = m.Find("from_button_id");
                const json::Value* type = m.Find("mapping_type");
                if (type && type->IsString() && type->string == "focused" && from && from->IsString() &&
                    from->string != "button.menu_select" && from->string != "button.menu_ok")
                    continue;
                return "jb:" + to->string + (n.index >= 0 ? ":" + std::to_string(n.index) : std::string());
            }
            return {};
        }

        const LNode* FindKid(const LNode& n, const std::string& name) {
            if (name.empty())
                return nullptr;
            for (const auto& kid : n.kids)
                if (kid->id == name)
                    return kid.get();
            return nullptr;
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

    FormContentState CheckFormButtons(const LNode& root, const SceneDoc& scene, const AnimHost& anim) {
        if (SceneHasId(scene, "fb:", true))
            return FormContentState::Present;
        if (anim.TransitionActive("screen.entrance_push") ||
            PendingFormControl(root, false, [](const LNode& n) {
                return n.enabled && n.type == "button" && ButtonCommand(n).starts_with("fb:");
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

    FormContentState CheckFormText(const LNode& root, const SceneDoc& scene, const AnimHost& anim,
                                   const std::string& needle) {
        if (needle.empty() || SceneHasText(scene, needle))
            return FormContentState::Present;
        if (anim.TransitionActive("screen.entrance_push") ||
            PendingFormControl(root, false, [&](const LNode& n) {
                return n.type == "label" && StripFormatCodes(n.text).find(needle) != std::string::npos;
            }))
            return FormContentState::Pending;
        return FormContentState::Missing;
    }

    namespace {
        int TopLayer(const LNode& n) {
            int z = n.layer;
            for (const auto& kid : n.kids)
                if (kid->visible)
                    z = std::max(z, TopLayer(*kid));
            return z;
        }
    }

    namespace {

        BoxSound SoundOf(const LNode& n) {
            BoxSound sound;
            const json::Value* sn = n.Get("sound_name");
            if (!sn || !sn->IsString())
                return sound;
            sound.name = sn->string;
            sound.volume = Num(static_cast<float>(n.Num("sound_volume", 1.0)));
            sound.pitch = Num(static_cast<float>(n.Num("sound_pitch", 1.0)));
            return sound;
        }
    }

    void SceneEmitter::VisitButton(const LNode& n, SceneWriter& out) {
        const bool enabled = n.enabled;
        const std::string command = enabled ? ButtonCommand(n) : std::string();
        const std::string defName = n.Str("default_control"), hoverName = n.Str("hover_control"),
                          pressedName = n.Str("pressed_control"), lockedName = n.Str("locked_control");
        const bool hasLocked = !enabled && !lockedName.empty() && FindKid(n, lockedName) != nullptr;
        const bool hasHover = enabled && FindKid(n, hoverName) != nullptr && (!command.empty() || inSlot);
        const BoxSound sound = SoundOf(n);
        out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, command.empty() && !inSlot ? "" : "bt",
                     command, false, 0.0f, command.empty() && !inSlot ? BoxSound() : sound);
        for (const auto& kid : n.kids) {
            if (!kid->visible)
                continue;
            if (kid->id == lockedName && hasLocked) {
                Visit(*kid, out);
            } else if (kid->id == defName) {
                if (hasLocked)
                    continue;
                out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, hasHover ? "df" : "", "", false);
                Visit(*kid, out);
                out.EndBox();
            } else if (kid->id == hoverName) {
                if (hasHover) {
                    out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, "hv", "", false);
                    Visit(*kid, out);
                    out.EndBox();
                }
            } else if (kid->id == pressedName || kid->id == lockedName) {
                continue;
            } else {
                Visit(*kid, out);
            }
        }
        out.EndBox();
    }

    namespace {
        std::string WidgetCommand(const LNode& n) {
            if (n.index < 0 || !n.enabled)
                return {};
            const std::string row = std::to_string(n.index);
            if (n.type == "toggle")
                return (n.Str("toggle_name") == "custom_dropdown_radio_toggle" ? "r:" : "t:") + row;
            if (n.type == "dropdown")
                return "d:" + row;
            if (n.type == "slider")
                return "k:" + row;
            if (n.type == "edit_box")
                return "i:" + row;
            return {};
        }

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
            on = st->boolean;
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
        const std::string command = WidgetCommand(n);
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
            steps = st->number;
        if (const json::Value* v = n.bag.Find("#slider_value"); v && v->IsNumber())
            value = v->number;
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
        if (editText)
            editText(n, text, placeholder, focused);
        focused = focused && n.enabled;
        editTextName = n.Str("text_control", "display_text");
        editShown = focused               ? text + "_"
                    : !text.empty()       ? text
                    : placeholder.empty() ? std::string()
                                          : "\xC2\xA7"
                                            "7" +
                                                placeholder;
        const std::string command = WidgetCommand(n);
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
        editTextName.clear();
    }

    void SceneEmitter::VisitScroll(const LNode& n, SceneWriter& out) {
        float content = 0;
        bool named = false;
        for (const auto& kid : n.kids) {
            if (!kid->visible)
                continue;
            if (kid->id == contentName) {
                if (!named)
                    content = 0;
                named = true;
            } else if (named)
                continue;
            content = std::max(content, kid->ay + kid->h - n.ay);
        }
        if (content - n.h >= contentHeight - viewportHeight) {
            contentHeight = content;
            viewportHeight = n.h;
            const auto bar =
                MakeScrollbar(n.ax + std::max(0.0f, n.w - 6), n.ay, n.h, content, scroll, content - n.h);
            fallbackThumb = {bar.thumbY, bar.thumbH, bar.top, bar.h, bar.maxScroll, bar.x, bar.w};
        }
        const float maxScroll = std::max(0.0f, content - n.h);
        const float s = std::clamp(scroll, 0.0f, maxScroll);
        out.BeginBox(n.ax, n.ay, n.w, n.h, TopLayer(n), "", "", true, s);
        for (const auto& kid : n.kids)
            Visit(*kid, out);
        out.EndBox();
    }

    void SceneEmitter::Visit(const LNode& n, SceneWriter& out) {
        if (!n.visible || (n.alpha <= 0 && n.descendantAlpha <= 0))
            return;
        if (slotNamer && !inSlot && n.enabled) {
            if (const std::string slot = slotNamer(n); !slot.empty()) {
                out.BeginBox(n.ax, n.ay, n.w, n.h, TopLayer(n), "slot", slot, false);
                inSlot = true;
                Visit(n, out);
                inSlot = false;
                out.BeginBox(n.ax + 1, n.ay + 1, n.w - 2, n.h - 2, TopLayer(n) + 100, "hl", "", false);
                out.EndBox();
                out.EndBox();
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
        if (n.scrollTrackHeight > 0 && n.scrollMax > 0 && n.enabled) {
            if (n.scrollMax >= thumb.range)
                thumb = {n.ay,
                         n.h,
                         n.scrollTrackTop,
                         n.scrollTrackHeight,
                         n.scrollMax,
                         n.scrollTrackX,
                         n.scrollTrackWidth};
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
        if (!editTextName.empty() && n.type == "label" &&
            (n.id == editTextName || n.id == "$text_edit_text_control")) {
            if (editShown.empty())
                return;
            LNode& shown = const_cast<LNode&>(n);
            const std::vector<std::string> saved = shown.lines;
            shown.lines = {editShown};
            EmitLabel(shown, out);
            shown.lines = saved;
            return;
        }
        if (n.type == "scroll_view") {
            // The native names are scroll_view_port and scroll_content. Retain
            // legacy spellings as fallbacks and confine names to this subtree.
            const auto oldViewport = std::move(viewportName);
            const auto oldContent = std::move(contentName);
            viewportName = n.Str("scroll_view_port", n.Str("scrolling_view_port", "scrolling_view_port"));
            contentName = n.Str("scroll_content", n.Str("scrolling_content", "scrolling_content"));
            for (const auto& kid : n.kids)
                Visit(*kid, out);
            viewportName = oldViewport;
            contentName = oldContent;
            return;
        } else if (!viewportName.empty() && n.id == viewportName) {
            VisitScroll(n, out);
            return;
        }
        const bool visualBackdrop =
            n.type == "image" || (n.type == "custom" && n.Str("renderer") == "gradient_renderer");
        const bool hideBackdrop =
            visualBackdrop && ((emitLayout == EmitLayout::Hud && IsHudTextBackdrop(n.id, n.instanceKey)) ||
                               (emitLayout == EmitLayout::Chest && IsContainerScreenBackdrop(n.id)));
        if (hideBackdrop) {
            // Keep any children, labels and input mappings on the original layout.
        } else if (n.type == "image") {
            EmitImage(n, out);
        } else if (n.type == "label") {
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
        const bool clips = clipFlag;
        if (clips)
            out.BeginBox(n.ax, n.ay, n.w, n.h, SceneWriter::kAutoZ, "", "", true, 0.0f, {}, true);
        for (const auto& kid : n.kids)
            Visit(*kid, out);
        if (clips)
            out.EndBox();
    }

    SceneDoc SceneEmitter::Emit(const LNode& root, float guiW, float guiH, EmitLayout layout) {
        emitLayout = layout;
        sliderTracks.clear();
        SceneWriter writer;
        unknown.clear();
        viewportName.clear();
        contentName.clear();
        contentHeight = viewportHeight = 0;
        thumb = {};
        fallbackThumb = {};
        Visit(root, writer);
        // Some server forms omit the optional authored scrollbar entirely.
        // Supply one on the existing scroll viewport without changing layout.
        if (layout == EmitLayout::Screen && thumb.range <= 0 && fallbackThumb.range > 0) {
            thumb = fallbackThumb;
            const auto bar = thumb.Bar();
            writer.Rect(bar.x, bar.top, bar.w, bar.h, 100, 0.1f, 0.1f, 0.1f, 0.75f);
            writer.Rect(bar.x, bar.thumbY, bar.w, bar.thumbH, 101, 0.65f, 0.65f, 0.65f, 1.0f);
        }

        SceneDoc result;
        result.scene.theme = layout == EmitLayout::Chest ? Theme::Chest : Theme::Hud;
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
            kit::Container(chat, "chat-lines", 0, chatTop, 328, 180, "30", std::move(sec["chat_lines"]));
            kit::Container(chat, "chat-scroll", 0, chatTop, 4, 180, "31", std::move(sec["chat_scroll"]));
            kit::Container(chat, "chat-input", 2, guiH - 14.0f, guiW - 4.0f, 12, "32",
                           std::move(sec["chat_input"]));
        }
        std::vector<SceneNode> hud = std::move(writer.Nodes());
        auto& out = result.scene.nodes;
        if (layout == EmitLayout::Chest) {
            SceneBuilder backdrop(out);
            kit::ContainerBackdrop(backdrop, guiW, guiH);
        }
        if (layout == EmitLayout::Screen) {
            kit::Append(out, chat);
            kit::Append(out, hud);
        } else {
            kit::Append(out, hud);
            kit::Append(out, chat);
        }
        for (auto& [name, list] : sec)
            if (name != "chat_lines" && name != "chat_scroll" && name != "chat_input" && name != "chat_top" &&
                name != "chat_top_doll")
                result.scene.lists[name] = std::move(list);
        return result;
    }
}
