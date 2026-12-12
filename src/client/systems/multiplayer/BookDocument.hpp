#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::book {
    enum class Edition { Java, Bedrock };
    struct Action {
        size_t begin = 0, end = 0;
        std::string value;
        bool operator==(const Action&) const = default;
    };
    struct Page {
        std::string text, photo;
        std::vector<Action> actions;
        bool operator==(const Page&) const = default;
    };
    struct Document {
        uint64_t token = 0;
        Edition edition = Edition::Bedrock;
        bool editable = false;
        std::string title, author;
        std::vector<Page> pages;
    };

    constexpr size_t kMaxPages = 50;
    constexpr size_t PageLimit(Edition edition) {
        return edition == Edition::Java ? 255 : 256;
    }
    constexpr size_t TitleLimit(Edition edition) {
        return edition == Edition::Java ? 15 : 16;
    }

    // Count UTF-16 units, as used by the Java book editor, without allowing an
    // invalid UTF-8 sequence or half of a supplementary character into a packet.
    inline bool ValidText(std::string_view text, size_t limit, bool multiline, bool formatting) {
        size_t units = 0;
        for (size_t i = 0; i < text.size();) {
            const auto lead = static_cast<unsigned char>(text[i++]);
            uint32_t cp = lead;
            unsigned tail = 0;
            if (lead >= 0xc2 && lead <= 0xdf) {
                cp = lead & 31;
                tail = 1;
            } else if (lead >= 0xe0 && lead <= 0xef) {
                cp = lead & 15;
                tail = 2;
            } else if (lead >= 0xf0 && lead <= 0xf4) {
                cp = lead & 7;
                tail = 3;
            } else if (lead >= 128)
                return false;
            if (i + tail > text.size())
                return false;
            for (unsigned j = 0; j < tail; ++j) {
                const auto next = static_cast<unsigned char>(text[i++]);
                if ((next & 0xc0) != 0x80)
                    return false;
                cp = (cp << 6) | (next & 63);
            }
            if ((tail == 1 && cp < 0x80) || (tail == 2 && cp < 0x800) || (tail == 3 && cp < 0x10000) ||
                cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff) || cp == 127 ||
                (cp < 32 && !(multiline && cp == '\n')) || (!formatting && cp == 0xa7))
                return false;
            units += cp > 0xffff ? 2 : 1;
            if (units > limit)
                return false;
        }
        return true;
    }
    inline bool ValidTitle(std::string_view title, Edition edition) {
        return title.find_first_not_of(" \t\r\n") != std::string_view::npos &&
               ValidText(title, TitleLimit(edition), false, edition == Edition::Bedrock);
    }
    inline void TrimNewBlankPages(std::vector<Page>& pages, size_t originalSize) {
        while (pages.size() > originalSize && !pages.empty() && pages.back().text.empty() &&
               pages.back().photo.empty())
            pages.pop_back();
    }
    inline bool ValidEdit(const Document& original, const Document& edited, bool sign) {
        if (!original.editable || original.token != edited.token || original.edition != edited.edition ||
            edited.pages.size() > kMaxPages || edited.pages.empty() ||
            (sign && !ValidTitle(edited.title, edited.edition)))
            return false;
        for (const auto& page : edited.pages) {
            // Previously received pages may exceed modern editor limits. Preserve
            // them unchanged rather than silently truncating server-authored data.
            if (std::ranges::find(original.pages, page) != original.pages.end())
                continue;
            if (!page.actions.empty() ||
                !ValidText(page.text, PageLimit(edited.edition), true, edited.edition == Edition::Bedrock))
                return false;
            if (!page.photo.empty() && !std::ranges::any_of(original.pages, [&](const Page& p) {
                    return p.photo == page.photo;
                }))
                return false;
        }
        return true;
    }

    enum class EditKind { Replace, Add, Delete, Swap };
    struct Edit {
        EditKind kind;
        size_t index = 0, other = 0;
        Page page;
    };
    // Operations are applied in order to the server's original page list.
    // Emit swaps/deletes/inserts when the surrounding pages identify the edit,
    // and replacements for edited text. Never replace an untouched page.
    inline std::vector<Edit> PlanEdits(std::vector<Page> current, const std::vector<Page>& desired) {
        std::vector<Edit> edits;
        for (size_t i = 0; i < desired.size(); ++i) {
            if (i == current.size()) {
                edits.push_back({EditKind::Add, i, 0, desired[i]});
                current.push_back(desired[i]);
            } else if (current[i] == desired[i])
                continue;
            else if (i + 1 < current.size() && i + 1 < desired.size() && current[i] == desired[i + 1] &&
                     current[i + 1] == desired[i]) {
                edits.push_back({EditKind::Swap, i, i + 1, {}});
                std::swap(current[i], current[i + 1]);
            } else if (current.size() > desired.size() && i + 1 < current.size() &&
                       current[i + 1] == desired[i]) {
                edits.push_back({EditKind::Delete, i, 0, {}});
                current.erase(current.begin() + static_cast<std::ptrdiff_t>(i));
            } else if (current.size() < desired.size() && i + 1 < desired.size() &&
                       current[i] == desired[i + 1]) {
                edits.push_back({EditKind::Add, i, 0, desired[i]});
                current.insert(current.begin() + static_cast<std::ptrdiff_t>(i), desired[i]);
            } else {
                edits.push_back({EditKind::Replace, i, 0, desired[i]});
                current[i] = desired[i];
            }
        }
        while (current.size() > desired.size()) {
            edits.push_back({EditKind::Delete, current.size() - 1, 0, {}});
            current.pop_back();
        }
        return edits;
    }
}
