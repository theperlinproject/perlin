#include "client/systems/text/BuiltinGlyphs.hpp"
#include "client/systems/text/McFont.hpp"

#include "client/systems/text/FontProviderTables.hpp"
#include "client/systems/text/JavaFont189.hpp"
#include "util/FileIo.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <utility>

#ifndef PERLIN_UI_VISUAL_BITMAP_ONLY
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include "client/systems/text/TrueTypeFile.hpp"
#endif

namespace perlin::ui {
    namespace {
        constexpr int kFixedCellSize = 16;
        constexpr int kSheetColumns = 16;
        constexpr int kNonlatinRows = 67;
        constexpr int kAccentedRows = 75;
        static_assert(kSheetColumns * kNonlatinRows == FontProviderTables::kNonlatinCells);
        static_assert(kSheetColumns * kAccentedRows == FontProviderTables::kAccentedCells);

        const uint32_t kCp437High[128] = {
            0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF,
            0x00EE, 0x00EC, 0x00C4, 0x00C5, 0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
            0x00FF, 0x00D6, 0x00DC, 0x00F8, 0x00A3, 0x00D8, 0x00D7, 0x0192, 0x00E1, 0x00ED, 0x00F3, 0x00FA,
            0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x00AE, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
            0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557,
            0x255D, 0x255C, 0x255B, 0x2510, 0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
            0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559,
            0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
            0x03B1, 0x03B2, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x03BC, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4,
            0x221E, 0x2205, 0x2208, 0x2229, 0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
            0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x0000};

        struct FileStamp {
            std::string path;
            uintmax_t size = 0;
            std::filesystem::file_time_type written{};
            bool operator==(const FileStamp&) const = default;
        };
        FileStamp StampOf(const std::string& path) {
            std::error_code ec;
            const std::filesystem::path file(path);
            return {path, std::filesystem::file_size(file, ec), std::filesystem::last_write_time(file, ec)};
        }
    }

    McFont::McFont() {
        UseBuiltin();
    }

    McFont& McFont::Instance() {
        static McFont font;
        return font;
    }

    bool McFont::Next(std::string_view s, size_t& i, uint32_t& cp) {
        if (i >= s.size())
            return false;
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c >> 5) == 0x6 && i + 1 < s.size()) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
            i += 2;
        } else if ((c >> 4) == 0xE && i + 2 < s.size()) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
            i += 3;
        } else if ((c >> 3) == 0x1E && i + 3 < s.size()) {
            cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
            i += 4;
        } else {
            cp = c;
            i += 1;
        }
        return true;
    }

    void McFont::UnloadLevelResources() {
        glyphPages.clear();
        sheets.clear();
        sheetChars.clear();
        hex.reset();
        hexPath.clear();
        ttfs.clear();
        ttfPaths.clear();
        UseBuiltin();
    }

    void McFont::UseBuiltin() {
        builtin = true;
        constexpr int cellsAcross = 16, cellPx = 8;
        std::vector<uint8_t> cells(static_cast<size_t>(cellsAcross * cellPx) * cellsAcross * cellPx * 4, 0);
        const int stride = cellsAcross * cellPx;
        for (int ch = 0x20; ch <= 0x7E; ch++) {
            const uint8_t* columns = kFont5x7[ch - 0x20];
            int first = 0, last = 4;
            while (first < 5 && columns[first] == 0)
                first++;
            while (last >= 0 && columns[last] == 0)
                last--;
            const int cx = (ch % cellsAcross) * cellPx, cy = (ch / cellsAcross) * cellPx;
            if (first <= last) {
                for (int col = first; col <= last; col++)
                    for (int row = 0; row < 8; row++)
                        if (columns[col] & (1 << row)) {
                            const size_t o =
                                (static_cast<size_t>(cy + row) * stride + (cx + col - first)) * 4;
                            cells[o] = cells[o + 1] = cells[o + 2] = cells[o + 3] = 255;
                        }
            }
        }
        Build(cells, cellsAcross, cellPx);
        glyphs[0x20].width = 3;
        glyphs[0x20].advance = 4;
        version++;
    }

    bool McFont::LoadSheet(const uint8_t* rgba, int width, int height) {
        if (!rgba || width < 16 || width != height || width % 16 != 0)
            return false;
        const int cellPx = width / 16;
        std::vector<uint8_t> copy(rgba, rgba + static_cast<size_t>(width) * height * 4);
        Build(copy, 16, cellPx);
        builtin = false;
        glyphs[0x20].width = 3;
        glyphs[0x20].advance = 4;
        version++;
        return true;
    }

    void McFont::Build(const std::vector<uint8_t>& cells, int cellsAcross, int cellPx) {
        const int sheet = cellsAcross * cellPx;
        atlasSerial++;
        origin.clear();
        atlasWidth = std::max(1024, sheet);
        atlasHeight = atlasWidth * 2;
        atlas.assign(static_cast<size_t>(atlasWidth) * static_cast<size_t>(atlasHeight) * 4, 0);
        for (int y = 0; y < sheet; y++)
            std::memcpy(&atlas[static_cast<size_t>(y) * static_cast<size_t>(atlasWidth) * 4],
                        &cells[static_cast<size_t>(y) * static_cast<size_t>(sheet) * 4],
                        static_cast<size_t>(sheet) * 4);
        dynY0 = ((sheet + (kFixedCellSize - 1)) / kFixedCellSize) * kFixedCellSize;
        dynNext = 0;
        shelves.clear();
        dynLimitY = atlasHeight;
        dyn.clear();
        glyphs.assign(256, Glyph{});
        const int stride = atlasWidth;
        for (int ch = 0; ch < 256; ch++) {
            const int cx = (ch % cellsAcross) * cellPx, cy = (ch / cellsAcross) * cellPx;
            int ink = 0;
            for (int col = cellPx - 1; col >= 0 && ink == 0; col--)
                for (int row = 0; row < cellPx; row++)
                    if (atlas[(static_cast<size_t>(cy + row) * stride + (cx + col)) * 4 + 3] > 0) {
                        ink = col + 1;
                        break;
                    }
            Glyph& g = glyphs[static_cast<size_t>(ch)];
            const int scale = std::max(1, cellPx / 8);
            g.width = (ink + scale - 1) / scale;
            g.advance = ink == 0 ? 0 : g.width + 1;
            g.cell = kCell;
            g.u0 = static_cast<float>(cx) / atlasWidth;
            g.v0 = static_cast<float>(cy) / atlasHeight;
            g.u1 = static_cast<float>(cx + (ink == 0 ? cellPx : ink)) / atlasWidth;
            g.v1 = static_cast<float>(cy + cellPx) / atlasHeight;
        }
        mapped.clear();
        for (int i = 0x80; i < 0x100; i++) {
            const Glyph g = glyphs[static_cast<size_t>(i)];
            glyphs[static_cast<size_t>(i)] = Glyph{};
            if (g.advance > 0 && kCp437High[i - 0x80] != 0)
                mapped[kCp437High[i - 0x80]] = g;
        }
        fallback = glyphs['?'];
    }

    void McFont::ResetDynamicAtlas() {
        ClearDynamicAtlas();
        origin.clear();
        version++;
    }

    void McFont::ClearDynamicAtlas() const {
        if (dynNext > 0 || !shelves.empty()) {
            const size_t row = static_cast<size_t>(atlasWidth) * 4;
            std::fill(atlas.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(dynY0) * row),
                      atlas.end(), uint8_t{0});
            atlasSerial++;
        }
        dyn.clear();
        dynNext = 0;
        shelves.clear();
        dynLimitY = atlasHeight;
    }

    void McFont::MakeRoom() const {
        constexpr int largestHeight = 4096;
        version++;
        if (atlasHeight * 2 > largestHeight) {
            ClearDynamicAtlas();
            return;
        }
        const size_t row = static_cast<size_t>(atlasWidth) * 4;
        const int added = atlasHeight;
        const int pages = std::exchange(dynLimitY, dynLimitY + added);
        atlasHeight += added;
        atlas.resize(static_cast<size_t>(atlasHeight) * row);
        // The glyph pages stay at the bottom.
        const auto at = [&](int y) {
            return atlas.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(y) * row);
        };
        std::copy_backward(at(pages), at(added), atlas.end());
        std::fill(at(pages), at(added), uint8_t{0});
        for (Shelf& shelf : shelves)
            shelf.y += added;
        const auto move = [&](Glyph& glyph) {
            const bool onPage = glyph.v0 * static_cast<float>(added) >= static_cast<float>(pages) - 0.5f;
            const float shift = onPage ? 0.5f : 0.0f;
            glyph.v0 = glyph.v0 * 0.5f + shift;
            glyph.v1 = glyph.v1 * 0.5f + shift;
        };
        for (Glyph& glyph : glyphs)
            move(glyph);
        for (auto& [codepoint, glyph] : mapped)
            move(glyph);
        for (auto& [codepoint, glyph] : dyn)
            move(glyph);
        move(fallback);
        dirty.clear();
        atlasSerial++;
    }

    bool McFont::Holds(const std::string& from) const {
        // Icons of a server never leave the picture, and many rare letters fill it: then it starts again.
        const int cells = (atlasHeight - dynY0) / kFixedCellSize * (atlasWidth / kFixedCellSize);
        return !from.empty() && origin == from && shelves.empty() && dynNext < cells / 2;
    }

    bool McFont::LoadVanillaSheets(const RawSheet& accented, const RawSheet& nonlatin) {
        if (providerTables.nonlatin.empty()) {
            std::string tableError;
            if (!LoadFontProviderTables(providerTables, tableError)) {
                Log("font", "vanilla glyph tables unavailable: {}", tableError);
                return false;
            }
        }
        struct Source {
            const RawSheet& raw;
            const uint32_t* chars;
            int cols, rows, cellH, ascent;
        };
        const Source sources[2] = {
            {nonlatin, providerTables.nonlatin.data(), kSheetColumns, kNonlatinRows, 8, 7},
            {accented, providerTables.accented.data(), kSheetColumns, kAccentedRows, 12, 10}};
        std::vector<Sheet> loaded;
        std::unordered_map<uint32_t, std::pair<uint16_t, uint16_t>> table;
        for (const Source& src : sources) {
            if (!src.raw.rgba || src.raw.width <= 0 || src.raw.height <= 0)
                continue;
            const int w = src.raw.width, h = src.raw.height;
            Sheet sheet;
            sheet.width = w;
            sheet.height = h;
            sheet.cellW = w / src.cols;
            sheet.cellH = src.cellH;
            sheet.ascent = src.ascent;
            sheet.rgba.assign(src.raw.rgba,
                              src.raw.rgba + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
            if (sheet.cellW <= 0 || sheet.cellW > kFixedCellSize || sheet.cellH > kFixedCellSize ||
                h < src.rows * src.cellH)
                continue;
            const uint16_t index = static_cast<uint16_t>(loaded.size());
            for (int cell = 0; cell < src.cols * src.rows; cell++) {
                const uint32_t cp = src.chars[cell];
                if (cp == 0 || table.contains(cp))
                    continue;
                table[cp] = {index, static_cast<uint16_t>(cell)};
            }
            loaded.push_back(std::move(sheet));
        }
        if (loaded.empty())
            return false;
        sheets = std::move(loaded);
        sheetChars = std::move(table);
        ResetDynamicAtlas();
        return true;
    }

    const McFont::Glyph* McFont::FromSheet(uint32_t cp) const {
        const auto found = sheetChars.find(cp);
        if (found == sheetChars.end())
            return nullptr;
        const Sheet& sheet = sheets[found->second.first];
        const int cell = found->second.second;
        const int col = cell % kSheetColumns, row = cell / kSheetColumns;
        const int sx = col * sheet.cellW, sy = row * sheet.cellH;
        int ink = 0;
        for (int x = sheet.cellW - 1; x >= 0 && ink == 0; x--)
            for (int y = 0; y < sheet.cellH; y++)
                if (sheet.rgba[(static_cast<size_t>(sy + y) * static_cast<size_t>(sheet.width) +
                                static_cast<size_t>(sx + x)) *
                                   4 +
                               3] > 0) {
                    ink = x + 1;
                    break;
                }
        if (ink == 0)
            return nullptr;
        int cx, cy;
        if (!NextFixedCell(cx, cy))
            return nullptr;
        dynNext++;
        for (int y = 0; y < sheet.cellH; y++)
            std::memcpy(&atlas[(static_cast<size_t>(cy + y) * static_cast<size_t>(atlasWidth) +
                                static_cast<size_t>(cx)) *
                               4],
                        &sheet.rgba[(static_cast<size_t>(sy + y) * static_cast<size_t>(sheet.width) +
                                     static_cast<size_t>(sx)) *
                                    4],
                        static_cast<size_t>(sheet.cellW) * 4);
        Glyph g;
        g.width = ink;
        g.advance = ink + 1;
        g.cell = kCell;
        g.top = static_cast<float>(7 - sheet.ascent);
        g.height = static_cast<float>(sheet.cellH);
        g.u0 = static_cast<float>(cx) / static_cast<float>(atlasWidth);
        g.v0 = static_cast<float>(cy) / static_cast<float>(atlasHeight);
        g.u1 = static_cast<float>(cx + ink) / static_cast<float>(atlasWidth);
        g.v1 = static_cast<float>(cy + sheet.cellH) / static_cast<float>(atlasHeight);
        Touch(cx, cy, sheet.cellW, sheet.cellH);
        return &dyn.emplace(cp, g).first->second;
    }

    namespace {
        int HexDigit(char ch) {
            if (ch >= '0' && ch <= '9')
                return ch - '0';
            if (ch >= 'A' && ch <= 'F')
                return ch - 'A' + 10;
            if (ch >= 'a' && ch <= 'f')
                return ch - 'a' + 10;
            return -1;
        }

        bool ParseUnihexLine(std::string_view line, uint32_t& codepoint, std::array<uint8_t, 32>& rows,
                             bool& wide) {
            const size_t colon = line.find(':');
            if (colon == std::string_view::npos || colon == 0)
                return false;
            codepoint = 0;
            for (char ch : line.substr(0, colon)) {
                const int digit = HexDigit(ch);
                if (digit < 0)
                    return false;
                codepoint = codepoint * 16 + static_cast<uint32_t>(digit);
            }
            auto bitmap = line.substr(colon + 1);
            while (!bitmap.empty() &&
                   (bitmap.back() == '\r' || bitmap.back() == '\n' || bitmap.back() == ' '))
                bitmap.remove_suffix(1);

            // Sixteen rows, one byte each for narrow glyphs and two for wide glyphs.
            constexpr size_t narrowDigits = 16 * 2;
            constexpr size_t wideDigits = 16 * 4;
            if (bitmap.size() != narrowDigits && bitmap.size() != wideDigits)
                return false;
            wide = bitmap.size() == wideDigits;
            for (size_t i = 0; i < bitmap.size() / 2; ++i) {
                const int high = HexDigit(bitmap[i * 2]);
                const int low = HexDigit(bitmap[i * 2 + 1]);
                if (high < 0 || low < 0)
                    return false;
                rows[i] = static_cast<uint8_t>(high * 16 + low);
            }
            return true;
        }
    }

    std::shared_ptr<const std::vector<McFont::HexGlyph>> McFont::ReadUnihex(const std::string& path) {
        // The file has a hundred thousand lines and does not change between two servers.
        static std::mutex mutex;
        static FileStamp known;
        static std::shared_ptr<const std::vector<HexGlyph>> last;
        const FileStamp stamp = StampOf(path);
        std::lock_guard lock(mutex);
        if (last && stamp == known)
            return last;
        std::string text;
        if (!file::Read(path, text))
            return nullptr;
        std::vector<HexGlyph> parsed;
        for (std::string_view rest = text; !rest.empty();) {
            const size_t end = std::min(rest.find('\n'), rest.size());
            HexGlyph glyph;
            if (ParseUnihexLine(rest.substr(0, end), glyph.codepoint, glyph.rows, glyph.wide))
                parsed.push_back(glyph);
            rest.remove_prefix(std::min(end + 1, rest.size()));
        }
        if (parsed.empty())
            return nullptr;
        if (!std::ranges::is_sorted(parsed, {}, &HexGlyph::codepoint))
            std::ranges::stable_sort(parsed, {}, &HexGlyph::codepoint);
        // The last line of a code point wins.
        const auto kept = std::unique(parsed.rbegin(), parsed.rend(), [](const auto& a, const auto& b) {
            return a.codepoint == b.codepoint;
        });
        parsed.erase(parsed.begin(), kept.base());
        parsed.shrink_to_fit();
        last = std::make_shared<const std::vector<HexGlyph>>(std::move(parsed));
        known = stamp;
        return last;
    }

    bool McFont::LoadUnihexFile(const std::string& path) {
        auto read = ReadUnihex(path);
        if (!read)
            return false;
        hex = std::move(read);
        hexPath = path;
        ResetDynamicAtlas();
        return true;
    }

#ifndef PERLIN_UI_VISUAL_BITMAP_ONLY
    struct McFont::TtfFont {
        std::optional<text::TrueTypeFile> file;
        // Only for outlines the reader above does not know, in fonts of this computer.
        std::vector<unsigned char> data;
        stbtt_fontinfo info{};
    };

    bool McFont::AddTtf(const std::string& path, bool trusted) {
        for (const std::string& known : ttfPaths)
            if (known == path)
                return true;
        // The fonts of this computer are read once. Those of a server leave with it.
        static std::mutex mutex;
        static std::unordered_map<std::string, std::pair<FileStamp, std::shared_ptr<TtfFont>>> own;
        std::shared_ptr<TtfFont> font;
        const FileStamp stamp = StampOf(path);
        if (trusted) {
            std::lock_guard lock(mutex);
            if (const auto found = own.find(path); found != own.end() && found->second.first == stamp)
                font = found->second.second;
        }
        if (!font) {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return false;
            font = std::make_shared<TtfFont>();
            file::ReadRest(in, font->data);
            if (font->data.size() < 1024)
                return false;
            font->file = text::TrueTypeFile::Read(font->data);
            if (font->file) {
                font->data = {};
            } else {
                const int offset = trusted ? stbtt_GetFontOffsetForIndex(font->data.data(), 0) : -1;
                if (offset < 0 || !stbtt_InitFont(&font->info, font->data.data(), offset))
                    return false;
            }
            if (trusted) {
                std::lock_guard lock(mutex);
                own[path] = {stamp, font};
            }
        }
        ttfs.push_back(std::move(font));
        ttfPaths.push_back(path);
        ResetDynamicAtlas();
        return true;
    }

    bool McFont::RasterTtf(uint32_t cp, int cx, int cy, Glyph& out) const {
        for (const std::shared_ptr<TtfFont>& font : ttfs) {
            const auto& file = font->file;
            const int index =
                file ? file->Glyph(cp) : stbtt_FindGlyphIndex(&font->info, static_cast<int>(cp));
            if (index == 0)
                continue;
            int ascent = 0, descent = 0, advance = 0;
            if (file) {
                ascent = file->ascent;
                descent = file->descent;
                advance = file->Advance(index);
            } else {
                int gap = 0, bearing = 0;
                stbtt_GetFontVMetrics(&font->info, &ascent, &descent, &gap);
                stbtt_GetGlyphHMetrics(&font->info, index, &advance, &bearing);
            }
            const float scale = ascent > descent ? 14.0f / static_cast<float>(ascent - descent) : 0.0f;
            const int baseline = static_cast<int>(std::lround(static_cast<float>(ascent) * scale)) + 1;
            constexpr int largest = 32;
            text::TrueTypeFile::Bitmap drawn;
            if (file) {
                drawn = file->Draw(index, scale, largest);
            } else {
                int right = 0, bottom = 0;
                stbtt_GetGlyphBitmapBox(&font->info, index, scale, scale, &drawn.left, &drawn.top, &right,
                                        &bottom);
                drawn.width = right - drawn.left;
                drawn.height = bottom - drawn.top;
            }
            const int w = drawn.width, h = drawn.height;
            int ink = 0;
            if (w > 0 && h > 0 && w <= largest && h <= largest) {
                auto& bitmap = drawn.coverage;
                if (!file) {
                    bitmap.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
                    stbtt_MakeGlyphBitmap(&font->info, bitmap.data(), w, h, w, scale, scale, index);
                }
                for (int row = 0; row < h; row++)
                    for (int col = 0; col < w; col++) {
                        const int px = drawn.left + col, py = baseline + drawn.top + row;
                        if (px < 0 || px >= kFixedCellSize || py < 0 || py >= kFixedCellSize)
                            continue;
                        if (bitmap[static_cast<size_t>(row) * static_cast<size_t>(w) +
                                   static_cast<size_t>(col)] < 110)
                            continue;
                        uint8_t* dst =
                            &atlas[(static_cast<size_t>(cy + py) * static_cast<size_t>(atlasWidth) +
                                    static_cast<size_t>(cx + px)) *
                                   4];
                        dst[0] = dst[1] = dst[2] = dst[3] = 255;
                        ink = std::max(ink, px + 1);
                    }
            }

            if (ink == 0) {
                out.width = 0;
                out.advance =
                    std::max(2, static_cast<int>(std::lround(static_cast<float>(advance) * scale / 2.0f)));
            } else {
                out.width = (ink + 1) / 2;
                out.advance =
                    std::max(out.width + 1.0f,
                             static_cast<float>(std::lround(static_cast<float>(advance) * scale / 2.0f)));
            }
            return true;
        }
        return false;
    }

#else
    bool McFont::AddTtf(const std::string&, bool) {
        return false;
    }
    bool McFont::RasterTtf(uint32_t, int, int, Glyph&) const {
        return false;
    }
#endif

    void McFont::AddGlyphPage(uint32_t page, std::vector<uint8_t> rgba, int width, int height) {
        if (width < 16 || height < 16 ||
            rgba.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 4)
            return;
        glyphPages[page] = {std::move(rgba), width, height};
        for (uint32_t cp = page << 8; cp < ((page + 1) << 8); cp++)
            dyn.erase(cp);
        version++;
    }

    void McFont::ClearGlyphPages() {
        for (const auto& [page, sheet] : glyphPages)
            for (uint32_t cp = page << 8; cp < ((page + 1) << 8); cp++)
                dyn.erase(cp);
        if (glyphPages.empty())
            return;
        glyphPages.clear();
        version++;
    }

    bool McFont::NextFixedCell(int& x, int& y) const {
        const int perRow = atlasWidth / kFixedCellSize;
        const auto full = [&] {
            return dynNext >= perRow * ((dynLimitY - dynY0) / kFixedCellSize);
        };
        if (full())
            MakeRoom();
        if (full())
            return false;
        // A missing TrueType glyph must leave this cell available for the Unihex fallback.
        x = (dynNext % perRow) * kFixedCellSize;
        y = dynY0 + (dynNext / perRow) * kFixedCellSize;
        return true;
    }

    bool McFont::ReserveGlyphCell(int w, int h, int& x, int& y) const {
        if (w > atlasWidth || w <= 0 || h <= 0)
            return false;
        if (FindGlyphCell(w, h, x, y))
            return true;
        MakeRoom();
        return FindGlyphCell(w, h, x, y);
    }

    bool McFont::FindGlyphCell(int w, int h, int& x, int& y) const {
        Shelf* best = nullptr;
        for (Shelf& shelf : shelves)
            if (shelf.x + w <= atlasWidth && shelf.height >= h && (!best || shelf.height < best->height))
                best = &shelf;
        const int perRow = atlasWidth / kFixedCellSize;
        const int usedBottom = dynY0 + ((dynNext + perRow - 1) / perRow) * kFixedCellSize;
        const bool room = dynLimitY - h >= usedBottom;
        // A much taller shelf is kept for taller glyphs as long as a new one fits.
        if (!best || (room && best->height > h + h / 4 + 2)) {
            if (!room)
                return false;
            dynLimitY -= h;
            best = &shelves.emplace_back(Shelf{0, dynLimitY, h});
        }
        x = best->x;
        y = best->y;
        best->x += w;
        return true;
    }

    const McFont::Glyph* McFont::FromGlyphPage(uint32_t cp) const {
        const auto page = glyphPages.find(cp >> 8);
        if (page == glyphPages.end() || atlasWidth < 16)
            return nullptr;
        const GlyphPage& gp = page->second;
        const int cellW = gp.width / 16, cellH = gp.height / 16;
        const int sx0 = static_cast<int>(cp & 15) * cellW, sy0 = static_cast<int>((cp >> 4) & 15) * cellH;
        int first = cellW, last = -1, top = cellH, bottom = -1;
        for (int y = 0; y < cellH; y++)
            for (int x = 0; x < cellW; x++)
                if (gp.rgba[(static_cast<size_t>(sy0 + y) * gp.width + sx0 + x) * 4 + 3] != 0) {
                    first = std::min(first, x);
                    last = std::max(last, x);
                    top = std::min(top, y);
                    bottom = y;
                }
        if (last < first)
            return nullptr;

        const bool nativeSize = cp >= 0xe000 && cp <= 0xf8ff;
        // Icons are small in cells of up to 256 pixels. Whole cells would fill the atlas after a few.
        const int inkX = nativeSize ? first : 0, inkY = nativeSize ? top : 0;
        const int inkW = nativeSize ? last - first + 1 : cellW, inkH = nativeSize ? bottom - top + 1 : cellH;
        int cx = 0, cy = 0;
        // A blank column and row keep the neighbours out of multisampled edges.
        const int gap = nativeSize ? 1 : 0;
        if (!ReserveGlyphCell(inkW + gap, inkH + gap, cx, cy))
            return nullptr;
        cy += gap;

        for (int y = 0; y < inkH; y++)
            std::memcpy(&atlas[(static_cast<size_t>(cy + y) * atlasWidth + cx) * 4],
                        &gp.rgba[(static_cast<size_t>(sy0 + inkY + y) * gp.width + sx0 + inkX) * 4],
                        static_cast<size_t>(inkW) * 4);
        Glyph g;

        const float unit = nativeSize ? 1.0f : 8.0f / static_cast<float>(cellW);
        // A cell is drawn as a square whatever its shape on the page.
        const float unitY = nativeSize ? static_cast<float>(cellW) / static_cast<float>(cellH) : 1.0f;
        g.width = nativeSize ? static_cast<float>(inkW) : 8.0f;
        g.height = nativeSize ? static_cast<float>(inkH) * unitY : 8.0f;
        g.advance = static_cast<float>(last - first + 1) * unit + 1.0f;
        g.left = static_cast<float>(1 + inkX - first) * unit;
        // The middle of an icon is one pixel above the middle of the letters.
        g.top =
            nativeSize ? (6.0f - static_cast<float>(cellW)) * 0.5f + static_cast<float>(inkY) * unitY : 0.0f;
        g.colored = nativeSize;
        g.cell = kCell;
        g.u0 = static_cast<float>(cx) / static_cast<float>(atlasWidth);
        g.v0 = static_cast<float>(cy) / static_cast<float>(atlasHeight);
        g.u1 = static_cast<float>(cx + inkW) / static_cast<float>(atlasWidth);
        g.v1 = static_cast<float>(cy + inkH) / static_cast<float>(atlasHeight);
        Touch(cx, cy, inkW, inkH);
        return &dyn.emplace(cp, g).first->second;
    }

    const McFont::HexGlyph* McFont::FindHex(uint32_t cp) const {
        if (!hex)
            return nullptr;
        const auto found = std::ranges::lower_bound(*hex, cp, {}, &HexGlyph::codepoint);
        return found != hex->end() && found->codepoint == cp ? &*found : nullptr;
    }

    const McFont::Glyph* McFont::Dynamic(uint32_t cp) const {
        if (const auto it = dyn.find(cp); it != dyn.end())
            return &it->second;
        if (const Glyph* g = FromGlyphPage(cp))
            return g;
        if (const Glyph* g = FromSheet(cp))
            return g;
        if (!ttfs.empty()) {
            int cx, cy;
            if (NextFixedCell(cx, cy)) {
                Glyph glyph;
                if (RasterTtf(cp, cx, cy, glyph)) {
                    dynNext++;
                    return CacheDoubleResolutionGlyph(cp, cx, cy, glyph);
                }
            }
        }
        const HexGlyph* src = FindHex(cp);
        if (!src)
            return nullptr;
        int cx, cy;
        if (!NextFixedCell(cx, cy))
            return nullptr;
        dynNext++;
        const HexGlyph& hg = *src;
        const int bytesPerRow = hg.wide ? 2 : 1;
        int ink = 0;
        for (int row = 0; row < 16; row++) {
            for (int col = 0; col < bytesPerRow * 8; col++) {
                const uint8_t byte = hg.rows[static_cast<size_t>(row * bytesPerRow + col / 8)];
                if (byte & (0x80 >> (col % 8))) {
                    uint8_t* px = &atlas[(static_cast<size_t>(cy + row) * static_cast<size_t>(atlasWidth) +
                                          static_cast<size_t>(cx + col)) *
                                         4];
                    px[0] = px[1] = px[2] = px[3] = 255;
                    ink = std::max(ink, col + 1);
                }
            }
        }
        Glyph g;
        if (ink == 0) {
            g.width = 0;
            g.advance = 4;
        } else {
            g.width = (ink + 1) / 2;
            g.advance = g.width + 1;
        }
        return CacheDoubleResolutionGlyph(cp, cx, cy, g);
    }

    const McFont::Glyph* McFont::CacheDoubleResolutionGlyph(uint32_t cp, int cx, int cy, Glyph& g) const {
        g.cell = kCell;
        g.u0 = static_cast<float>(cx) / static_cast<float>(atlasWidth);
        g.v0 = static_cast<float>(cy) / static_cast<float>(atlasHeight);
        g.u1 = static_cast<float>(cx + g.width * 2) / static_cast<float>(atlasWidth);
        g.v1 = static_cast<float>(cy + kFixedCellSize) / static_cast<float>(atlasHeight);
        Touch(cx, cy, kFixedCellSize, kFixedCellSize);
        return &dyn.emplace(cp, g).first->second;
    }

    void McFont::Touch(int x, int y, int w, int h) const {
        revision++;
        constexpr size_t historyLimit = 256;
        constexpr size_t discardCount = 128;
        if (dirty.size() >= historyLimit)
            dirty.erase(dirty.begin(), dirty.begin() + discardCount);
        dirty.push_back({revision, {x, y, w, h}});
    }

    void McFont::Area::Add(const Area& part) {
        if (w == 0 || part.w == 0) {
            if (w == 0)
                *this = part;
            return;
        }
        const int right = std::max(x + w, part.x + part.w);
        const int bottom = std::max(y + h, part.y + part.h);
        x = std::min(x, part.x);
        y = std::min(y, part.y);
        w = right - x;
        h = bottom - y;
    }

    std::optional<std::array<McFont::Area, 2>> McFont::DirtyAreas(uint32_t seen) const {
        std::array<Area, 2> areas;
        if (seen == revision)
            return areas;
        if (dirty.empty() || dirty.front().revision > seen + 1)
            return std::nullopt;
        for (const DirtyRect& r : dirty)
            if (r.revision > seen)
                areas[r.area.y >= dynLimitY ? 1 : 0].Add(r.area);
        return areas;
    }

    bool McFont::DirtySince(uint32_t seen, int& x, int& y, int& w, int& h) const {
        const auto areas = DirtyAreas(seen);
        Area all;
        if (areas)
            for (const Area& area : *areas)
                all.Add(area);
        x = all.x;
        y = all.y;
        w = all.w;
        h = all.h;
        return areas.has_value();
    }

    const McFont::Glyph& McFont::Get(uint32_t cp) const {

        if (cp == '\n' || cp == '\r') {
            static const Glyph empty{};
            return empty;
        }
        if (cp == '\t')
            return glyphs[' '];
        if (preferUnicode && cp > 32 && cp < glyphs.size() && (glyphPages.contains(cp >> 8) || FindHex(cp)))
            if (const Glyph* g = Dynamic(cp))
                return *g;
        if (cp < glyphs.size() && (glyphs[cp].advance > 0 || cp == ' '))
            return glyphs[cp];
        if (cp == ' ')
            return glyphs[' '];
        if (cp >= 0x80) {
            if (glyphPages.contains(cp >> 8))
                if (const Glyph* g = Dynamic(cp))
                    return *g;
            if (const auto it = mapped.find(cp); it != mapped.end())
                return it->second;
            if (const Glyph* g = Dynamic(cp))
                return *g;
        }
        return fallback;
    }

    uint32_t McFont::Obfuscated(uint32_t codepoint) const {
        const float advance = Get(codepoint).advance;
        // Advance the shared sequence only when a same-width replacement exists.
        static uint32_t state = 0x2545F491u;
        uint32_t same[95];
        int count = 0;
        for (uint32_t c = 33; c < 127; c++)
            if (Get(c).advance == advance)
                same[count++] = c;
        if (count == 0)
            return codepoint;
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return same[state % static_cast<uint32_t>(count)];
    }

    namespace {
        std::atomic<bool> gJavaMetrics{false};
    }
    void McFont::SetJavaMetrics(bool on) {
        gJavaMetrics.store(on, std::memory_order_relaxed);
    }
    bool McFont::JavaMetrics() {
        return gJavaMetrics.load(std::memory_order_relaxed);
    }
    float McFont::Advance(uint32_t codepoint) const {
        if (!preferUnicode && JavaMetrics() && codepoint != '\n' && codepoint != '\r')
            return static_cast<float>(codepoint == '\t' ? 4 : font189::CharWidth(codepoint));
        return Get(codepoint).advance;
    }

    float McFont::Width(std::string_view text, float scale, bool bold) const {
        const bool java = JavaMetrics();
        // HUD rows and nametags repeat across frames. Cache unscaled advances only,
        // never glyphs or colors (obfuscation and formatting still render live).
        struct Measurement {
            std::string text;
            uint32_t version = 0, revision = 0;
            bool java = false, bold = false;
            float width = 0;
        };
        Measurement* slot = nullptr;
        constexpr size_t minCachedBytes = 8;
        constexpr size_t maxCachedBytes = 256;
        if (text.size() >= minCachedBytes && text.size() <= maxCachedBytes && this == &Instance()) {
            static thread_local std::array<Measurement, 512> widths;
            auto& entry = widths[std::hash<std::string_view>{}(text) % widths.size()];
            if (entry.version == version && entry.revision == revision && entry.java == java &&
                entry.bold == bold && entry.text == text)
                return entry.width * scale;
            slot = &entry;
        }
        const bool initialBold = bold;
        float width = 0;
        size_t i = 0;
        uint32_t cp;
        while (Next(text, i, cp)) {
            if (cp == 0xA7) {
                uint32_t code;
                if (Next(text, i, code)) {
                    if (code == 'l' || code == 'L')
                        bold = true;
                    else if (code == 'r' || code == 'R')
                        bold = false;
                }
                continue;
            }
            // Width snapshots the session metrics once. Advance would reload them for each glyph.
            const float advance = java && cp != '\n' && cp != '\r'
                                      ? static_cast<float>(cp == '\t' ? 4 : font189::CharWidth(cp))
                                      : Get(cp).advance;
            width += advance + (bold && advance > 0 ? 1.0f : 0.0f);
        }
        if (slot) {
            slot->text.assign(text);
            slot->version = version;
            slot->revision = revision;
            slot->java = java;
            slot->bold = initialBold;
            slot->width = width;
        }
        return width * scale;
    }
}
