#include "client/ui/WindowPaint.hpp"

#include "client/systems/resources/TexturePack.hpp"
#include "util/JsonValue.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace perlin::ui {
    namespace {
        using Color = std::array<uint8_t, 4>;
        constexpr uint32_t kBody = 0xC6C6C6, kSlotFill = 0x8B8B8B, kSlotShade = 0x373737,
                           kSlotLight = 0xFFFFFF;
        constexpr int kRim = 4;

        struct Box {
            int x = 0, y = 0, w = 0, h = 0;
        };

        class Pixels {
        public:
            explicit Pixels(const Texture& texture) : texture(texture) {}

            Color At(int x, int y) const {
                if (x < 0 || y < 0 || x >= texture.width || y >= texture.height)
                    return {};
                const uint8_t* p = &texture.pixels[(static_cast<size_t>(y) * texture.width + x) * 4];
                return {p[0], p[1], p[2], p[3]};
            }
            bool Is(int x, int y, uint32_t rgb) const {
                const Color c = At(x, y);
                return c[3] == 255 && (uint32_t{c[0]} << 16 | uint32_t{c[1]} << 8 | c[2]) == rgb;
            }
            // The part that is painted at all.
            Box Bounds() const {
                int x0 = texture.width, y0 = texture.height, x1 = -1, y1 = -1;
                for (int y = 0; y < texture.height; ++y)
                    for (int x = 0; x < texture.width; ++x)
                        if (At(x, y)[3]) {
                            x0 = std::min(x0, x);
                            y0 = std::min(y0, y);
                            x1 = std::max(x1, x);
                            y1 = std::max(y1, y);
                        }
                return x1 < 0 ? Box{} : Box{x0, y0, x1 - x0 + 1, y1 - y0 + 1};
            }
            // A dark edge above and to the left of an even square, and a light one on the other sides.
            int SlotSize(int x, int y) const {
                if (!Is(x, y, kSlotShade))
                    return 0;
                for (const int size : {26, 18}) {
                    bool slot = true;
                    for (int i = 0; slot && i < size - 1; ++i)
                        slot = Is(x + i, y, kSlotShade) && Is(x, y + i, kSlotShade) &&
                               Is(x + size - 1, y + 1 + i, kSlotLight) &&
                               Is(x + 1 + i, y + size - 1, kSlotLight);
                    for (int j = 1; slot && j < size - 1; ++j)
                        for (int i = 1; slot && i < size - 1; ++i)
                            slot = Is(x + i, y + j, kSlotFill);
                    if (slot)
                        return size;
                }
                return 0;
            }

        private:
            const Texture& texture;
        };

        int Along(int at, int length, int base, int margin) {
            if (at < margin)
                return at;
            if (at >= length - margin)
                return base - (length - at);
            const int inside = length - 2 * margin;
            return margin + (at - margin) * (base - 2 * margin) / std::max(1, inside);
        }

        Color Sample(const SlicedPicture& from, const Box& box, int x, int y) {
            const int u = Along(x - box.x, box.w, from.width, from.margin);
            const int v = Along(y - box.y, box.h, from.height, from.margin);
            return Pixels(from.picture)
                .At(std::clamp(u * from.picture.width / from.width, 0, from.picture.width - 1),
                    std::clamp(v * from.picture.height / from.height, 0, from.picture.height - 1));
        }

        Color Over(const Color& top, const Color& below) {
            const float a = top[3] / 255.0f, b = below[3] / 255.0f * (1.0f - a), all = a + b;
            if (all <= 0.0f)
                return {};
            Color out;
            for (int i = 0; i < 3; ++i)
                out[i] = static_cast<uint8_t>((top[i] * a + below[i] * b) / all + 0.5f);
            out[3] = static_cast<uint8_t>(all * 255.0f + 0.5f);
            return out;
        }

        SlicedPicture FromPacks(const std::string& path, int size, int margin) {
            SlicedPicture result{.width = size, .height = size, .margin = margin};
            const auto& packs = TexturePack::Instance();
            if (!packs.Load(path + ".png", result.picture))
                return {};
            for (const std::string& text : packs.ReadTextLayers(path + ".json")) {
                json::Value shape;
                std::string error;
                if (!json::Value::Parse(text, shape, error))
                    continue;
                if (const auto* nine = shape.Find("nineslice_size"); nine && nine->IsNumber())
                    result.margin = static_cast<int>(nine->NumberOr(margin));
                const auto* base = shape.Find("base_size");
                if (base && base->IsArray() && base->ArrayOrEmpty().size() == 2) {
                    result.width = static_cast<int>(base->ArrayOrEmpty()[0].NumberOr(size));
                    result.height = static_cast<int>(base->ArrayOrEmpty()[1].NumberOr(size));
                }
            }
            result.width = std::clamp(result.width, 1, 1024);
            result.height = std::clamp(result.height, 1, 1024);
            result.margin = std::clamp(result.margin, 0, std::min(result.width, result.height) / 2);
            return result;
        }
    }

    bool PaintWindow(const Texture& window, const SlicedPicture& panel, const SlicedPicture& slot,
                     Texture& out) {
        if (panel.Empty() && slot.Empty())
            return false;
        const Pixels source(window);
        const Box bounds = source.Bounds();
        constexpr int smallest = 100; // buttons, bars and arrows are smaller than any window
        if (bounds.w < smallest || bounds.h < smallest)
            return false;
        int plain = 0;
        for (int y = bounds.y; y < bounds.y + bounds.h; ++y)
            for (int x = bounds.x; x < bounds.x + bounds.w; ++x)
                plain += source.Is(x, y, kBody) || source.Is(x, y, kSlotFill);
        if (plain < bounds.w * bounds.h * 2 / 5)
            return false;

        out = {.width = window.width, .height = window.height, .pixels = window.pixels};
        const auto put = [&](int x, int y, const Color& color) {
            std::ranges::copy(color, &out.pixels[(static_cast<size_t>(y) * out.width + x) * 4]);
        };
        const auto under = [&](int x, int y) {
            return panel.Empty() ? Color{0xC6, 0xC6, 0xC6, 255} : Sample(panel, bounds, x, y);
        };
        if (!panel.Empty())
            for (int y = bounds.y; y < bounds.y + bounds.h; ++y)
                for (int x = bounds.x; x < bounds.x + bounds.w; ++x) {
                    const bool rim = x < bounds.x + kRim || y < bounds.y + kRim ||
                                     x >= bounds.x + bounds.w - kRim || y >= bounds.y + bounds.h - kRim;
                    if (rim || source.Is(x, y, kBody))
                        put(x, y, under(x, y));
                }
        if (!slot.Empty())
            for (int y = bounds.y; y < bounds.y + bounds.h; ++y)
                for (int x = bounds.x; x < bounds.x + bounds.w; ++x)
                    if (const int size = source.SlotSize(x, y)) {
                        const Box cell{x, y, size, size};
                        for (int j = y; j < y + size; ++j)
                            for (int i = x; i < x + size; ++i)
                                put(i, j, Over(Sample(slot, cell, i, j), under(i, j)));
                    }
        return true;
    }

    bool PaintWindowFromPacks(const Texture& window, Texture& out) {
        if (!TexturePack::Instance().Active())
            return false;
        return PaintWindow(window, FromPacks("textures/ui/dialog_background_opaque", 16, 4),
                           FromPacks("textures/ui/cell_image", 5, 1), out);
    }
}
