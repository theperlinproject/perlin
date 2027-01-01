#pragma once
#include "render/UiPrimitives.hpp"
#include "client/systems/sprites/UiTextureMeta.hpp"
#include <cmath>
#include "client/ui/draw/Color.hpp"
#include "client/ui/draw/Text.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::ui::draw {
    struct TexInfo {
        uint32_t handle = 0;
        int w = 0, h = 0;
    };

    class TextureSource {
    public:
        virtual ~TextureSource() = default;
        virtual TexInfo Get(const std::string& key) = 0;
        virtual TexInfo GetImage(const std::string& key, bool bilinear, bool grayscale) {
            return Get(key);
        }
        virtual int Device() const = 0;
        virtual TextureSidecar Sidecar(const std::string&) {
            return {};
        }
    };

    struct Bounds {
        float left, top, right, bottom;
    };

    // A picture of the world between the quads around it, in GUI units.
    struct VolumeMark {
        std::string key;
        float x = 0, y = 0, w = 0, h = 0, alpha = 1;
    };

    // A separate batch even when the panel and backdrop share a texture atlas.
    inline constexpr int kFixedBackdrop = -2;

    struct Batch {
        uint32_t texture = 0;
        bool glint = false;
        UiLayer layer = UiLayer::Gui;
        bool scissor = false;
        int rect[4] = {0, 0, 0, 0};
        int shift = -1;
        std::vector<UiVertex> vertices;
        std::vector<uint32_t> indices;
        uint32_t mesh = 0;
        Bounds bounds{};
        std::optional<VolumeMark> volume; // instead of a mesh
    };

    struct ImageSpec {
        std::string src;
        float x = 0, y = 0, w = 0, h = 0;
        float uv[4] = {0, 0, -1, -1};
        bool hasUv = false;
        bool nine = false;
        float slice[4] = {0, 0, 0, 0};
        int tiled = 0;
        float tileScale = 1, tileScaleY = 1;
        float baseW = 0, baseH = 0;
        bool cover = false;
        std::string clip;
        Color tint;
        float alpha = 1;
        bool keep = false;
        bool bilinear = false, grayscale = false;
    };

    class Canvas final : public TextSink {
    public:
        Canvas(TextureSource& textures, std::vector<Batch>& out, std::vector<Batch>* spare = nullptr);

        int Device() const override {
            return device;
        }
        uint32_t Texture(const std::string& key) override {
            return tex.Get(key).handle;
        }
        void Quad(uint32_t texture, float x, float y, float w, float h, float u0, float v0, float u1,
                  float v1, uint32_t color) override;
        void Skewed(uint32_t texture, const float xy[8], const float uv[8], uint32_t color) override;

        float Snap(float v) const {
            return std::round(v * static_cast<float>(device)) / static_cast<float>(device);
        }
        void Solid(float x, float y, float w, float h, Color c);
        void Gradient(float x, float y, float w, float h, bool vertical, Color a, Color b);
        void Image(const ImageSpec& spec);
        void Item(const std::string& key, float x, float y, float w, float h, float alpha, bool glint);
        void Volume(const std::string& key, float x, float y, float w, float h, float alpha);
        float Text(const Face& face, std::string_view text, float x, float baseline, Color color);

        void PushClip(float x0, float y0, float x1, float y1);
        // Draws outside of every clip until the next PopClip.
        void PushUnclipped();
        void PopClip();
        bool ClipEmpty() const;
        void SetLayer(UiLayer l) {
            layer = l;
        }
        UiLayer Layer() const {
            return layer;
        }
        void SetShift(int s) {
            shift = s;
        }
        int Shift() const {
            return shift;
        }
        bool Starved() const {
            return starved;
        }

    private:
        struct Scissor {
            bool on;
            int r[4];
        };
        bool Outside(Bounds box) const;
        Batch& Current(uint32_t texture, bool glint, Bounds box);
        static void Append(Batch& b, const std::array<float, 8>& xy, const std::array<float, 8>& uv,
                           uint32_t color);

        TextureSource& tex;
        std::vector<Batch>& out;
        std::vector<Batch>* spare;
        int device;
        UiLayer layer = UiLayer::Gui;
        int shift = -1;
        uint32_t whiteHandle = 0;
        uint32_t White() {
            if (!whiteHandle)
                whiteHandle = tex.Get("mc:white").handle;
            return whiteHandle;
        }
        bool starved = false;
        std::vector<Scissor> scissors;
    };
}
