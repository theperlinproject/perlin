#pragma once
#include "client/systems/text/FontProviderTables.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace perlin::ui {
    class McFont {
    public:
        struct Glyph {
            float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
            float width = 0;
            float advance = 0;
            float left = 0;
            bool colored = false;
            int cell = 8;
            float top = 0;
            float height = 8;
        };

        McFont();
        static McFont& Instance();

        bool LoadSheet(const uint8_t* rgba, int width, int height);
        void UseBuiltin();
        bool LoadUnihexFile(const std::string& path);
        struct RawSheet {
            const uint8_t* rgba = nullptr;
            int width = 0, height = 0;
        };
        bool LoadVanillaSheets(const RawSheet& accented, const RawSheet& nonlatin);
        bool HasVanillaSheets() const {
            return !sheets.empty();
        }
        bool HasUnihex() const {
            return hex != nullptr;
        }
        // Fonts of servers are not trusted and must have TrueType outlines.
        bool AddTtf(const std::string& path, bool trusted = true);

        void AddGlyphPage(uint32_t page, std::vector<uint8_t> rgba, int width, int height);
        void ClearGlyphPages();
        void UnloadLevelResources();
        size_t TtfCount() const {
            return ttfs.size();
        }

        const Glyph& Get(uint32_t codepoint) const;
        // Java 1.8.9 sessions measure text with FontRenderer.getCharWidth (chat wrapping,
        // centring with spaces), whatever glyph is drawn.
        static void SetJavaMetrics(bool on);
        static bool JavaMetrics();
        void PreferUnicode(bool on) {
            if (preferUnicode == on)
                return;
            preferUnicode = on;
            ++revision;
        }
        float Advance(uint32_t cp) const;
        float Width(std::string_view utf8, float scale = 1.0f, bool bold = false) const;

        uint32_t Obfuscated(uint32_t codepoint) const;
        static constexpr int kLineHeight = 9;
        static constexpr int kCell = 8;

        const std::vector<uint8_t>& Atlas() const {
            return atlas;
        }
        int AtlasWidth() const {
            return atlasWidth;
        }
        int AtlasHeight() const {
            return atlasHeight;
        }
        uint32_t Version() const {
            return version;
        }
        // Changes when the picture starts again from nothing. Another version alone keeps its pixels.
        uint32_t AtlasSerial() const {
            return atlasSerial;
        }
        // What the font was loaded from, for a caller that would load the same again.
        void SetOrigin(std::string from) {
            origin = std::move(from);
        }
        bool Holds(const std::string& from) const;
        uint32_t Revision() const {
            return revision;
        }
        bool DirtySince(uint32_t seen, int& x, int& y, int& w, int& h) const;
        struct Area {
            int x = 0, y = 0, w = 0, h = 0;
            void Add(const Area& part);
        };
        // The pixels that changed among the fixed cells and among the glyph pages, unless that is forgotten.
        std::optional<std::array<Area, 2>> DirtyAreas(uint32_t seen) const;
        bool Builtin() const {
            return builtin;
        }

        static bool Next(std::string_view s, size_t& i, uint32_t& cp);

    private:
        FontProviderTables providerTables;
        void Build(const std::vector<uint8_t>& cells, int cellsAcross, int cellPx);
        const Glyph* Dynamic(uint32_t cp) const;
        const Glyph* FromSheet(uint32_t cp) const;
        struct TtfFont;
        bool RasterTtf(uint32_t cp, int cx, int cy, Glyph& out) const;
        std::vector<std::shared_ptr<TtfFont>> ttfs;
        std::vector<std::string> ttfPaths;
        struct HexGlyph {
            uint32_t codepoint = 0;
            std::array<uint8_t, 32> rows{};
            bool wide = false;
        };
        struct Sheet {
            std::vector<uint8_t> rgba;
            int width = 0, height = 0, cellW = 0, cellH = 0, ascent = 7;
        };
        std::vector<Sheet> sheets;
        struct GlyphPage {
            std::vector<uint8_t> rgba;
            int width = 0, height = 0;
        };
        std::unordered_map<uint32_t, GlyphPage> glyphPages;
        const Glyph* FromGlyphPage(uint32_t cp) const;
        std::unordered_map<uint32_t, std::pair<uint16_t, uint16_t>> sheetChars;
        // Sorted by code point.
        std::shared_ptr<const std::vector<HexGlyph>> hex;
        static std::shared_ptr<const std::vector<HexGlyph>> ReadUnihex(const std::string& path);
        const HexGlyph* FindHex(uint32_t cp) const;
        std::string hexPath;
        mutable std::unordered_map<uint32_t, Glyph> mapped;
        mutable std::unordered_map<uint32_t, Glyph> dyn;
        // Fixed cells grow down from the base sheet. Resource-pack pages grow up from the bottom.
        void ResetDynamicAtlas();
        void ClearDynamicAtlas() const;
        // A full picture grows, and one that cannot grow starts again with the letters still in use.
        void MakeRoom() const;
        bool NextFixedCell(int& x, int& y) const;
        const Glyph* CacheDoubleResolutionGlyph(uint32_t codepoint, int x, int y, Glyph& glyph) const;
        bool ReserveGlyphCell(int w, int h, int& x, int& y) const;
        bool FindGlyphCell(int w, int h, int& x, int& y) const;
        struct Shelf {
            int x = 0, y = 0, height = 0;
        };
        mutable std::vector<Shelf> shelves;
        mutable int dynLimitY = 0;
        mutable int dynNext = 0;
        int dynY0 = 0;
        mutable std::vector<uint8_t> atlas;
        int atlasWidth = 0;
        mutable int atlasHeight = 0;
        mutable std::vector<Glyph> glyphs;
        mutable Glyph fallback;
        mutable uint32_t version = 1;
        mutable uint32_t atlasSerial = 0;
        std::string origin;
        struct DirtyRect {
            uint32_t revision;
            Area area;
        };
        bool preferUnicode = false;
        mutable uint32_t revision = 0;
        mutable std::vector<DirtyRect> dirty;
        void Touch(int x, int y, int w, int h) const;
        bool builtin = true;
    };
}
