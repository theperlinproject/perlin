#include "client/ui/draw/Text.hpp"

#include "client/systems/text/McFont.hpp"
#include "client/ui/TenFont.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace perlin::ui::draw {
    Face FaceFromFamily(const std::string& family, float size, bool bold, bool italic) {
        Face face;
        for (auto kind : kThemeFonts) {
            const std::string_view prefix = FontFamily(kind);
            if (family.starts_with(prefix) &&
                (family.size() == prefix.size() || family[prefix.size()] == '-')) {
                face.font = TenFont::Resolve(kind);
                break;
            }
        }
        face.shadow = family.find("shadow") != std::string::npos;
        face.outline = family.find("outline") != std::string::npos;
        face.bold = bold;
        face.italic = italic;
        face.size = std::max(size, 1.0f);
        if (const size_t at = family.rfind("-size-"); at != std::string::npos) {
            const float requested = std::strtof(family.c_str() + at + 6, nullptr);
            if (std::isfinite(requested) && requested > 0 && requested <= 4096)
                face.size = requested;
        }
        return face;
    }

    FontMetrics MetricsFor(const Face& face) {
        FontMetrics m;
        if (face.font != FontKind::Bitmap) {
            TenFont& ten = TenFont::Instance(face.font);
            ten.EnsureLoaded();
            const float s = face.size / FontEm(face.font);
            m.ascent = ten.Ascent(s);
            m.descent = ten.Descent(s);
            m.line = ten.LineHeight(s);
            return m;
        }
        const float s = face.size / 8.0f;
        m.ascent = 7.0f * s;
        m.descent = 2.0f * s;
        m.line = 9.0f * s;
        return m;
    }

    float ExactStringWidth(const Face& face, const std::string& text) {
        if (face.font != FontKind::Bitmap) {
            TenFont& ten = TenFont::Instance(face.font);
            ten.EnsureLoaded();
            return ten.Width(text, face.size / FontEm(face.font));
        }
        const float s = face.size / 8.0f;
        const McFont& font = McFont::Instance();
        float width = 0;
        size_t i = 0;
        uint32_t cp;
        while (McFont::Next(text, i, cp)) {
            const float adv = font.Advance(cp);
            width += adv + (face.bold && adv > 0 ? 1.0f : 0.0f);
        }
        return width * s;
    }

    int StringWidth(const Face& face, const std::string& text) {
        return static_cast<int>(std::lround(ExactStringWidth(face, text)));
    }

    namespace {
        uint32_t Shade(uint32_t p) {
            const uint32_t r = (p & 0xFF) / 4, g = ((p >> 8) & 0xFF) / 4, b = ((p >> 16) & 0xFF) / 4;
            return (p & 0xFF000000u) | (b << 16) | (g << 8) | r;
        }

        uint32_t Black(uint32_t p) {
            return p & 0xFF000000u;
        }

        uint32_t Ink(uint32_t p, bool colored) {
            if (!colored)
                return p;
            const uint32_t a = p >> 24;
            return (a << 24) | (a << 16) | (a << 8) | a;
        }

        float EmitBitmap(const Face& f, const std::string& text, float x, float baseline, uint32_t main,
                         TextSink& sink) {
            const float s = f.size / 8.0f;
            const McFont& font = McFont::Instance();
            size_t gi = 0;
            uint32_t gc;
            while (McFont::Next(text, gi, gc))
                font.Get(gc);
            const uint32_t texture = sink.Texture("mcfont:atlas#" + std::to_string(font.Version()));
            const float device = static_cast<float>(std::max(1, sink.Device()));
            // The layout and every colored run share the same fractional GUI scale.
            // Rounding the scale itself expands or shrinks an entire word at once.
            const float kGeo = s;
            const auto snap = [&](float v) {
                return std::round(v * device) / device;
            };
            const auto quads = [&](float ox, float oy, uint32_t c) {
                float pen = 0;
                size_t i = 0;
                uint32_t cp;
                while (McFont::Next(text, i, cp)) {
                    const McFont::Glyph& g = font.Get(cp);
                    if (g.width > 0) {
                        const float gx = x + pen + ox + g.left * kGeo;
                        const float gy = baseline - 7.0f * kGeo + oy + g.top * kGeo;
                        const float w = g.width * kGeo, h = g.height * kGeo;
                        const uint32_t ink = Ink(c, g.colored);
                        for (int pass = 0; pass < (f.bold ? 2 : 1); pass++) {
                            const float bx = gx + pass * kGeo;
                            if (!f.italic) {
                                const float x0 = snap(bx), y0 = snap(gy);
                                const float x1 = snap(bx + w), y1 = snap(gy + h);
                                if (x1 > x0 && y1 > y0)
                                    sink.Quad(texture, x0, y0, x1 - x0, y1 - y0, g.u0, g.v0, g.u1, g.v1, ink);
                                continue;
                            }
                            const float top = (1.0f - 0.25f * g.top) * kGeo;
                            const float bottom = (1.0f - 0.25f * (g.top + g.height)) * kGeo;
                            const float xy[8] = {
                                snap(bx + top),        snap(gy),     snap(bx + w + top), snap(gy),
                                snap(bx + w + bottom), snap(gy + h), snap(bx + bottom),  snap(gy + h)};
                            const float uv[8] = {g.u0, g.v0, g.u1, g.v0, g.u1, g.v1, g.u0, g.v1};
                            sink.Skewed(texture, xy, uv, ink);
                        }
                    }
                    {
                        const float adv =
                            McFont::JavaMetrics() ? font.Advance(cp) : static_cast<float>(g.advance);
                        pen += (adv + (f.bold && adv > 0 ? 1.0f : 0.0f)) * kGeo;
                    }
                }
                return pen;
            };
            if (f.shadow)
                quads(kGeo, kGeo, Shade(main));
            if (f.outline) {
                const uint32_t black = Black(main);
                quads(kGeo, 0, black);
                quads(-kGeo, 0, black);
                quads(0, kGeo, black);
                quads(0, -kGeo, black);
            }
            return quads(0, 0, main);
        }

        float EmitTen(const Face& f, const std::string& text, float x, float baseline, uint32_t main,
                      TextSink& sink) {
            TenFont& ten = TenFont::Instance(f.font);
            ten.EnsureLoaded();
            const float s = f.size / FontEm(f.font);
            const float device = static_cast<float>(std::max(1, sink.Device()));
            const int emPx = std::clamp(static_cast<int>(std::lround(f.size * device)), 4, 160);
            const TenFont::Page* page = ten.PageFor(emPx);
            if (!page || page->rgba.empty())
                return 0;
            const float k = f.size / static_cast<float>(page->emPx);
            size_t gi = 0;
            uint32_t gc;
            while (McFont::Next(text, gi, gc))
                if (!page->glyphs.contains(gc))
                    McFont::Instance().Get(gc);
            const uint32_t texture =
                sink.Texture(std::string("mcvector:") + FontFamily(f.font) + "#" + std::to_string(emPx));
            const uint32_t fallback =
                sink.Texture("mcfont:atlas#" + std::to_string(McFont::Instance().Version()));
            const auto snap = [&](float v) {
                return std::round(v * device) / device;
            };
            const auto quads = [&](float ox, float oy, uint32_t c) {
                const float baseX = x + ox;
                const float baseY = baseline + oy;
                float pen = 0;
                size_t i = 0;
                uint32_t cp;
                while (McFont::Next(text, i, cp)) {
                    const auto it = page->glyphs.find(cp);
                    if (it != page->glyphs.end()) {
                        const TenFont::Glyph& g = it->second;
                        if (g.w > 0 && g.h > 0)
                            sink.Quad(texture, snap(baseX + pen + static_cast<float>(g.x) * k),
                                      snap(baseY + static_cast<float>(g.y) * k), static_cast<float>(g.w) * k,
                                      static_cast<float>(g.h) * k, g.u0, g.v0, g.u1, g.v1, c);
                        pen += ten.Advance(cp, s);
                        continue;
                    }
                    const McFont::Glyph& mg = McFont::Instance().Get(cp);
                    if (mg.width > 0) {
                        const float ks = f.size / 8.0f;
                        sink.Quad(fallback, snap(baseX + pen + mg.left * ks),
                                  snap(baseY - 7.0f * ks + mg.top * ks), static_cast<float>(mg.width) * ks,
                                  static_cast<float>(mg.height) * ks, mg.u0, mg.v0, mg.u1, mg.v1,
                                  Ink(c, mg.colored));
                        pen += static_cast<float>(mg.advance) * ks;
                        continue;
                    }
                    pen += ten.Advance(cp, s);
                }
                return pen;
            };
            if (f.shadow)
                quads(k, k, Shade(main));
            if (f.outline) {
                const uint32_t black = Black(main);
                quads(k, 0, black);
                quads(-k, 0, black);
                quads(0, k, black);
                quads(0, -k, black);
            }
            return quads(0, 0, main);
        }
    }

    float EmitText(const Face& face, const std::string& text, float x, float baseline, Color color,
                   TextSink& sink) {
        if (text.empty())
            return 0;
        const uint32_t main = PackPremultiplied(color);
        return face.font != FontKind::Bitmap ? EmitTen(face, text, x, baseline, main, sink)
                                             : EmitBitmap(face, text, x, baseline, main, sink);
    }

    uint32_t FontStamp() {
        return McFont::Instance().Version() + TenFont::Revision();
    }
}
