#include "client/systems/input/TouchControls.hpp"
#include "client/systems/hud/ButtonPalette.hpp"
#include "client/systems/input/TouchLayout.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "util/Rgba.hpp"
#include <algorithm>
#include <cmath>
namespace perlin {
    using namespace touchlayout;
    namespace {
        constexpr int kDiscTile = 64;

        enum SpriteId {
            Frame,
            Knob,
            Jump,
            JumpP,
            WaterUp,
            WaterUpP,
            FlyUp,
            FlyUpP,
            Sneak,
            SneakP,
            WaterDown,
            WaterDownP,
            FlyDown,
            FlyDownP,
            Dismount,
            DismountP,
            Attack,
            AttackP,
            Interact,
            InteractP,
            Sprint,
            SprintP,
            PauseIcon,
            ChatIcon,
            Dots,
            PerspectiveIcon,
            DebugIcon,
            PlayersIcon,
            HudIcon,
            DUp,
            DUpP,
            DDown,
            DDownP,
            DLeft,
            DLeftP,
            DRight,
            DRightP,
            DUpLeft,
            DUpLeftP,
            DUpRight,
            DUpRightP,
            DSneak,
            DSneakP,
            CJump,
            CJumpP,
            CFlyUp,
            CFlyUpP,
            CFlyDown,
            CFlyDownP,
            CWaterUp,
            CWaterUpP,
            CWaterDown,
            CWaterDownP,
            CDismount,
            CDismountP,
            Hotbar0,
            Hotbar8,
            HotbarStartCap,
            HotbarEndCap,
            InvButton,
            InvButtonP,
            Elipses,
            GuiSheet,
            SpriteCount
        };
        constexpr const char* kSpriteNames[SpriteCount] = {
            "textures/ui/joystick_frame",
            "textures/ui/joystick_knob",
            "textures/ui/jump",
            "textures/ui/jump_pressed",
            "textures/ui/waterascend",
            "textures/ui/waterascend_pressed",
            "textures/ui/flyingascend",
            "textures/ui/flyingascend_pressed",
            "textures/ui/sneak",
            "textures/ui/sneak_pressed",
            "textures/ui/waterdescend",
            "textures/ui/waterdescend_pressed",
            "textures/ui/flyingdescend",
            "textures/ui/flyingdescend_pressed",
            "textures/ui/dismount",
            "textures/ui/dismount_pressed",
            "textures/ui/attack",
            "textures/ui/attack_pressed",
            "textures/ui/interact",
            "textures/ui/interact_pressed",
            "textures/ui/sprint",
            "textures/ui/sprint_pressed",
            "textures/ui/pause_icon",
            "textures/ui/comment",
            "textures/ui/more_dots",
            "textures/ui/perspective",
            "textures/ui/debug_glyph",
            "textures/ui/icon_multiplayer",
            "textures/ui/camera-small",
            "textures/gui/controls/up",
            "textures/gui/controls/up_pressed",
            "textures/gui/controls/down",
            "textures/gui/controls/down_pressed",
            "textures/gui/controls/left",
            "textures/gui/controls/left_pressed",
            "textures/gui/controls/right",
            "textures/gui/controls/right_pressed",
            "textures/gui/controls/up_left",
            "textures/gui/controls/up_left_pressed",
            "textures/gui/controls/up_right",
            "textures/gui/controls/up_right_pressed",
            "textures/gui/controls/sneak",
            "textures/gui/controls/sneak_pressed",
            "textures/gui/controls/jump",
            "textures/gui/controls/jump_pressed",
            "textures/gui/controls/flyingascend",
            "textures/gui/controls/flyingascend_pressed",
            "textures/gui/controls/flyingdescend",
            "textures/gui/controls/flyingdescend_pressed",
            "textures/gui/controls/waterascend",
            "textures/gui/controls/waterascend_pressed",
            "textures/gui/controls/waterdescend",
            "textures/gui/controls/waterdescend_pressed",
            "textures/gui/controls/dismount",
            "textures/gui/controls/dismount_pressed",
            "textures/ui/hotbar_0",
            "textures/ui/hotbar_8",
            "textures/ui/hotbar_start_cap",
            "textures/ui/hotbar_end_cap",
            "textures/ui/button_borderless_light",
            "textures/ui/button_borderless_lightpressed",
            "textures/ui/elipses",
            "textures/gui/gui",
        };

        SpriteId JumpSprite(const TouchState& state, bool pressed) {
            if (state.dpad) {
                if (state.inWater)
                    return pressed ? CWaterUpP : CWaterUp;
                if (state.flying)
                    return pressed ? CFlyUpP : CFlyUp;
                return pressed ? CJumpP : CJump;
            }
            if (state.inWater)
                return pressed ? WaterUpP : WaterUp;
            if (state.flying)
                return pressed ? FlyUpP : FlyUp;
            return pressed ? JumpP : Jump;
        }

        SpriteId SneakSprite(const TouchState& state, bool pressed) {
            if (state.dpad) {
                if (state.riding)
                    return pressed ? CDismountP : CDismount;
                if (state.flying)
                    return pressed ? CFlyDownP : CFlyDown;
                if (state.inWater)
                    return pressed ? CWaterDownP : CWaterDown;
                return pressed ? DSneakP : DSneak;
            }
            if (state.riding)
                return pressed ? DismountP : Dismount;
            if (state.flying)
                return pressed ? FlyDownP : FlyDown;
            if (state.inWater)
                return pressed ? WaterDownP : WaterDown;
            return pressed ? SneakP : Sneak;
        }

        constexpr int kGuiSize = 256;
        constexpr int kButtonSize = 18;
        constexpr int kButtonVariants = 4; // Two icons, each released and pressed.

        void CopyButtonPixel(uint8_t* destination, const uint8_t* source, bool pressed) {
            for (int channel = 0; channel < 3; ++channel)
                destination[channel] =
                    static_cast<uint8_t>(pressed ? source[channel] * 3 / 4 : source[channel]);
            destination[3] = source[3];
        }

        std::vector<uint8_t> TopButtonPixels(const Texture& t) {
            const int w = t.width, h = t.height;
            std::vector<uint8_t> px(static_cast<size_t>(w) * kButtonVariants * h * 4, 0);
            const int ex0 = w * 2 / kButtonSize, ex1 = w * 16 / kButtonSize, ey0 = h * 3 / kButtonSize,
                      ey1 = h * 13 / kButtonSize;
            const uint8_t* face = &t.pixels[(static_cast<size_t>(ey0) * w + ex0) * 4];
            for (int tile = 0; tile < kButtonVariants; tile++) {
                const bool eye = tile >= 2;
                const bool pressed = (tile & 1) != 0;
                for (int y = 0; y < h; y++)
                    for (int x = 0; x < w; x++) {
                        const uint8_t* src = &t.pixels[(static_cast<size_t>(y) * w + x) * 4];
                        if (!eye && x >= ex0 && x < ex1 && y >= ey0 && y < ey1)
                            src = face;
                        uint8_t* d = &px[(static_cast<size_t>(y) * w * kButtonVariants + tile * w + x) * 4];
                        CopyButtonPixel(d, src, pressed);
                    }
            }
            return px;
        }

        std::vector<uint8_t> GuiButtonPixels(const Texture& t, int& tile) {
            const int s = std::max(1, t.width / kGuiSize);
            tile = kButtonSize * s;
            std::vector<uint8_t> px(static_cast<size_t>(tile) * kButtonVariants * tile * 4, 0);
            const int srcX = 200 * s, srcY[2] = {64 * s, 82 * s};
            for (int k = 0; k < kButtonVariants; k++) {
                const int which = k / 2;
                const bool pressed = (k & 1) != 0;
                for (int y = 0; y < tile; y++)
                    for (int x = 0; x < tile; x++) {
                        const int sx = srcX + x, sy = srcY[which] + y;
                        if (sx >= t.width || sy >= t.height)
                            continue;
                        const uint8_t* src = &t.pixels[(static_cast<size_t>(sy) * t.width + sx) * 4];
                        uint8_t* d =
                            &px[(static_cast<size_t>(y) * tile * kButtonVariants + k * tile + x) * 4];
                        CopyButtonPixel(d, src, pressed);
                    }
            }
            return px;
        }

        uint32_t Pack(float r, float g, float b, float a) {
            const auto byte = [](float v) {
                return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            return (byte(a) << 24) | (byte(b * a) << 16) | (byte(g * a) << 8) | byte(r * a);
        }

        struct Mesh {
            std::vector<UiVertex> vertices;
            std::vector<uint32_t> indices;

            void Quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1,
                      uint32_t color) {
                const uint32_t base = static_cast<uint32_t>(vertices.size());
                vertices.push_back({x0, y0, 0.0f, color, u0, v0});
                vertices.push_back({x1, y0, 0.0f, color, u1, v0});
                vertices.push_back({x1, y1, 0.0f, color, u1, v1});
                vertices.push_back({x0, y1, 0.0f, color, u0, v1});
                for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                    indices.push_back(base + i);
            }
        };

        // The ring of the game around the finger, and the disc in it that grows while a block breaks.
        constexpr int kRingSteps = 24;
        constexpr float kRingInside = 0.95f;
        constexpr float kRingAlpha = 0.8f, kRingAlphaAtNothing = 0.4f;
        constexpr float kFadeInPerSecond = 1.2f, kFadeOutPerSecond = 2.4f;

        // In pixels. The game stops at 140, which is its size on every phone of today.
        float RingRadius(float pixelsPerInch) {
            constexpr float finger = 12.0f / 25.4f / 3.0f, most = 40.0f, scale = 3.5f;
            return std::min(pixelsPerInch * finger, most) * scale;
        }

        void AppendRing(Mesh& mesh, float x, float y, float radius, float disc, float alpha) {
            static const auto corners = [] {
                std::array<std::array<float, 2>, kRingSteps + 1> points;
                for (int i = 0; i <= kRingSteps; i++) {
                    const float angle = 6.2831853f * static_cast<float>(i) / kRingSteps;
                    points[i] = {std::cos(angle), std::sin(angle)};
                }
                return points;
            }();
            const uint32_t color = Pack(1, 1, 1, alpha);
            const auto add = [&](const std::array<float, 2>& corner, float at) {
                mesh.vertices.push_back({x + corner[0] * at, y + corner[1] * at, 0.0f, color, 0.25f, 0.5f});
            };
            const float inside = radius * kRingInside;
            for (int i = 0; i < kRingSteps; i++) {
                const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
                add(corners[i], inside);
                add(corners[i], radius);
                add(corners[i + 1], radius);
                add(corners[i + 1], inside);
                for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u})
                    mesh.indices.push_back(base + k);
            }
            if (disc <= 0)
                return;
            const float grown = inside * (0.5f + 0.5f * std::min(disc, 1.0f));
            const uint32_t centre = static_cast<uint32_t>(mesh.vertices.size());
            add({0, 0}, 0);
            for (const auto& corner : corners)
                add(corner, grown);
            for (uint32_t i = 1; i <= kRingSteps; i++)
                for (uint32_t k : {centre, centre + i, centre + i + 1})
                    mesh.indices.push_back(k);
        }

        enum class TouchBlend { Premultiplied, Invert };

        void SubmitMesh(RenderContext& renderer, const Mesh& mesh, uint32_t texture,
                        TouchBlend blend = TouchBlend::Premultiplied) {
            if (mesh.vertices.empty() || !texture)
                return;
            const uint32_t id =
                renderer.UiCreateFrameMesh(mesh.vertices.data(), static_cast<uint32_t>(mesh.vertices.size()),
                                           mesh.indices.data(), static_cast<uint32_t>(mesh.indices.size()));
            if (!id)
                return;
            UiDraw draw;
            draw.mesh = id;
            draw.texture = texture;
            draw.premultiplied = blend == TouchBlend::Premultiplied;
            draw.wholeScreen = true;
            if (blend == TouchBlend::Invert) {
                draw.customBlend = true;
                draw.blendSrc = BlendFactor::InvDstColor;
                draw.blendDst = BlendFactor::InvSrcColor;
                draw.alphaWrite = false;
            }
            renderer.UiSubmit(UiLayer::Top, draw);
            renderer.UiDestroyMesh(id);
        }

        // Sample the opaque centre of the white disc. Non-overlapping strips
        // preserve the user's touch opacity on every part of the button.
        void Plate(Mesh& mesh, float x, float y, float w, float h, float k, bool down, float alpha) {
            using namespace ui::draw::button;
            auto rect = [&](float l, float t, float r, float b, uint32_t rgb) {
                const auto color =
                    Pack((rgb >> 16) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, alpha);
                mesh.Quad(l, t, r, b, .25f, .5f, .25f, .5f, color);
            };
            const float top = y + (down ? 2 * k : 0), bottom = y + h, right = x + w;
            const float lower = bottom - (down ? 2 * k : 3 * k);
            rect(x, top, right, top + k, border);
            rect(x, bottom - k, right, bottom, border);
            rect(x, top + k, x + k, bottom - k, border);
            rect(right - k, top + k, right, bottom - k, border);
            rect(x + k, top + k, right - k, top + 2 * k, rim);
            rect(x + k, top + 2 * k, x + 2 * k, lower, rim);
            rect(right - 2 * k, top + 2 * k, right - k, lower, rim);
            rect(x + 2 * k, top + 2 * k, right - 2 * k, lower, face);
            rect(x + k, lower, right - k, bottom - k, down ? rim : shadow);
        }

        void Disc(Mesh& m, float cx, float cy, float r, uint32_t color, bool ring) {
            const float u0 = ring ? 0.5f : 0.0f, u1 = ring ? 1.0f : 0.5f;
            m.Quad(cx - r, cy - r, cx + r, cy + r, u0, 0.0f, u1, 1.0f, color);
        }

        std::vector<uint8_t> LabelPixels(const ui::McFont& font, int width, int height) {
            std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
            for (int y = 0; y < height; y++) {
                const uint8_t* src =
                    font.Atlas().data() + static_cast<size_t>(y) * static_cast<size_t>(font.AtlasWidth()) * 4;
                uint8_t* dst = pixels.data() + static_cast<size_t>(y) * width * 4;
                rgba::PremultiplyRgba(dst, src, static_cast<size_t>(width));
            }
            return pixels;
        }

        std::vector<uint8_t> DiscPixels() {
            std::vector<uint8_t> pixels(static_cast<size_t>(kDiscTile) * 2 * kDiscTile * 4, 0);
            for (int y = 0; y < kDiscTile; y++) {
                for (int x = 0; x < kDiscTile * 2; x++) {
                    const bool ring = x >= kDiscTile;
                    const float px =
                        (static_cast<float>(ring ? x - kDiscTile : x) + 0.5f) / kDiscTile * 2.0f - 1.0f;
                    const float py = (static_cast<float>(y) + 0.5f) / kDiscTile * 2.0f - 1.0f;
                    const float d = std::sqrt(px * px + py * py);
                    float a = 0.0f;
                    if (ring) {
                        const float outer = std::clamp((1.0f - d) * 16.0f, 0.0f, 1.0f);
                        const float inner = std::clamp((d - 0.86f) * 16.0f, 0.0f, 1.0f);
                        a = outer * inner;
                    } else {
                        a = std::clamp((1.0f - d) * 16.0f, 0.0f, 1.0f);
                    }
                    uint8_t* p = &pixels[(static_cast<size_t>(y) * kDiscTile * 2 + x) * 4];
                    const uint8_t v = static_cast<uint8_t>(a * 255.0f + 0.5f);
                    p[0] = p[1] = p[2] = v;
                    p[3] = v;
                }
            }
            return pixels;
        }
    }

    void TouchControls::ReleaseSprites(RenderContext& renderer) {
        std::vector<uint32_t> textures{topTexture, guiTexture, guiSheetFull};
        for (int i = 0; i < static_cast<int>(sprites.size()); ++i)
            if (i != GuiSheet)
                textures.push_back(sprites[i].id);
        std::ranges::sort(textures);
        const auto repeated = std::ranges::unique(textures);
        textures.erase(repeated.begin(), repeated.end());
        for (const uint32_t texture : textures)
            if (texture)
                renderer.UiDestroyTexture(texture);
        topTexture = guiTexture = guiSheetFull = 0;
        sprites.clear();
        buttonsValid = false;
    }

    void TouchControls::LoadSprites(RenderContext& renderer) {
        ui::UiAssets& assets = ui::UiAssets::Instance();
        const uint64_t generation = assets.TextureGeneration();
        if (generation != spriteGeneration) {
            ReleaseSprites(renderer);
            spriteGeneration = generation;
        }
        constexpr int retryFrames = 600;
        constexpr int longRetryFrames = 1 << 30;
        constexpr int failureLimit = 3;
        TouchAtlas atlas;
        const bool initial = sprites.empty();
        if (initial)
            sprites.resize(SpriteCount);
        for (int i = 0; i < SpriteCount; i++) {
            Sprite& sprite = sprites[i];
            if (sprite.id) {
                continue;
            }
            if (sprite.nextTry > 0) {
                sprite.nextTry--;
                continue;
            }
            Texture image;
            if (!assets.Image(kSpriteNames[i], image) || image.width <= 0 || image.height <= 0 ||
                image.pixels.size() < static_cast<size_t>(image.width) * image.height * 4) {
                sprite.nextTry = ++sprite.tries >= failureLimit ? longRetryFrames : retryFrames;
                continue;
            }
            rgba::PremultiplyPixels(image.pixels.data(), image.pixels.data(), image.pixels.size() / 4);
            buttonsValid = false;
            sprite.w = image.width;
            sprite.h = image.height;
            if (i == GuiSheet && !guiTexture && image.width >= kGuiSize && image.height >= kGuiSize) {
                int tile = kButtonSize;
                const std::vector<uint8_t> px = GuiButtonPixels(image, tile);
                guiTexture = renderer.UiCreateTexture(tile * kButtonVariants, tile, px.data(), false);
            }
            if (i == PerspectiveIcon && !topTexture) {
                const std::vector<uint8_t> px = TopButtonPixels(image);
                topTexture =
                    renderer.UiCreateTexture(image.width * kButtonVariants, image.height, px.data(), false);
                topW = image.width;
                topH = image.height;
            }
            if (i == GuiSheet) {
                if (!guiSheetFull && image.width >= kGuiSize && image.height >= kGuiSize) {
                    guiSheetFull =
                        renderer.UiCreateTexture(image.width, image.height, image.pixels.data(), false);
                    guiSheetW = image.width;
                    guiSheetH = image.height;
                }
                // The sheet is submitted separately. Mark this slot as loaded even without a texture.
                sprite.id = guiSheetFull ? guiSheetFull : 1;
                continue;
            }
            if (initial && atlas.Add(image.width, image.height, image.pixels.data(), sprite.region))
                continue;
            sprite.id = renderer.UiCreateTexture(image.width, image.height, image.pixels.data(), false);
        }
        if (atlas.Data()) {
            const auto id = renderer.UiCreateTexture(TouchAtlas::side, TouchAtlas::side, atlas.Data(), false);
            for (auto& sprite : sprites) {
                if (!sprite.region.x)
                    continue;
                sprite.id = id;
                if (!id)
                    sprite.region = {};
            }
        }
    }

    void TouchControls::SyncLabels(RenderContext& renderer, const ui::McFont& font,
                                   std::vector<UiVertex>& text) {
        if (text.empty())
            return;
        float right = 0.0f, bottom = 0.0f;
        for (const UiVertex& vertex : text) {
            right = std::max(right, vertex.u);
            bottom = std::max(bottom, vertex.v);
        }
        // Halving the atlas keeps the scaled texture coordinates exact.
        const auto corner = [](int size, float used) {
            const float texels = used * static_cast<float>(size);
            while (size % 2 == 0 && texels < static_cast<float>(size / 2))
                size /= 2;
            return size;
        };
        const int w = corner(font.AtlasWidth(), right), h = corner(font.AtlasHeight(), bottom);
        if (!labels.handle || labels.version != font.Version() || labels.width != w || labels.height != h) {
            if (labels.handle)
                renderer.UiDestroyTexture(labels.handle);
            labels = {renderer.UiCreateTexture(w, h, LabelPixels(font, w, h).data(), false), font.Version(),
                      font.Revision(), w, h};
        } else if (labels.revision != font.Revision()) {
            int x = 0, y = 0, dirtyWidth = 0, dirtyHeight = 0;
            if (!font.DirtySince(labels.revision, x, y, dirtyWidth, dirtyHeight) ||
                (dirtyWidth > 0 && x < w && y < h))
                renderer.UiUpdateTexture(labels.handle, 0, 0, w, h, LabelPixels(font, w, h).data(), w * 4);
            labels.revision = font.Revision();
        }
        const float scaleU = static_cast<float>(font.AtlasWidth() / w);
        const float scaleV = static_cast<float>(font.AtlasHeight() / h);
        for (UiVertex& vertex : text) {
            vertex.u *= scaleU;
            vertex.v *= scaleV;
        }
    }

    void TouchControls::Draw(RenderContext& renderer, bool visible) {
        std::unique_lock lock(mutex);
        if ((!visible && !editing) || width <= 0 || height <= 0)
            return;

        if (!discTexture) {
            const auto pixels = DiscPixels();
            discTexture = renderer.UiCreateTexture(kDiscTile * 2, kDiscTile, pixels.data(), true);
        }
        const ui::McFont& font = ui::McFont::Instance();

        LoadSprites(renderer);

        const float u = static_cast<float>(std::min(width, height));
        const bool themed = discTexture;
        // The buttons hide with the HUD but still work. The one that brings it back stays.
        const bool buttonsHidden = state.hudHidden && !editing;
        Mesh ringMesh;
        {
            const auto now = std::chrono::steady_clock::now();
            const float passed =
                std::clamp(std::chrono::duration<float>(now - ring.drawn).count(), 0.0f, 0.1f);
            ring.drawn = now;
            const Finger* finger = aimFinger >= 0 ? Find(aimFinger) : nullptr;
            if (editing || buttonsHidden || !state.circle || state.interaction == kCrosshairInteraction) {
                ring.shown = 0;
            } else if (finger && finger->aim) {
                ring.x = finger->lastX;
                ring.y = finger->lastY;
                ring.shown = std::min(ring.shown + passed * kFadeInPerSecond, 1.0f);
            } else {
                ring.shown = std::max(ring.shown - passed * kFadeOutPerSecond, 0.0f);
            }
            if (ring.shown > 0) {
                const float alpha =
                    state.breaking <= 0 && state.aimsAtNothing ? kRingAlphaAtNothing : kRingAlpha;
                AppendRing(ringMesh, ring.x, ring.y, RingRadius(pixelsPerInch) * state.circleSize,
                           state.breaking, alpha * ring.shown);
            }
        }

        const auto have = [&](int sprite) {
            return sprites[sprite].id != 0;
        };
        const auto onSheet = [](UiVertex vertex, const Sprite& sprite) {
            if (sprite.region.x) {
                vertex.u = (sprite.region.x + vertex.u * sprite.w) / TouchAtlas::side;
                vertex.v = (sprite.region.y + vertex.v * sprite.h) / TouchAtlas::side;
            }
            return vertex;
        };
        const float base = std::clamp(state.opacity, 0.2f, 1.0f);
        // A held stick moves in every frame, so it is drawn apart from the buttons.
        const bool stickApart = !editing && !buttonsHidden && !state.dpad && stickActive && !stickHidden &&
                                have(Frame) && have(Knob);
        std::array<Mesh, 2> stick;
        std::array<uint32_t, 2> stickSheets{};
        if (stickApart) {
            const float knobRadius = stickR * 0.46f;
            stick[0].vertices.reserve(8);
            stick[0].indices.reserve(12);
            const auto add = [&](Mesh& mesh, int sprite, float cx, float cy, float half) {
                mesh.Quad(cx - half, cy - half, cx + half, cy + half, 0.0f, 0.0f, 1.0f, 1.0f,
                          Pack(1, 1, 1, base));
                for (auto vertex = mesh.vertices.end() - 4; vertex != mesh.vertices.end(); ++vertex)
                    *vertex = onSheet(*vertex, sprites[sprite]);
            };
            stickSheets = {sprites[Frame].id, sprites[Knob].id};
            add(stick[0], Frame, stickX, stickY, stickR);
            add(stick[stickSheets[0] == stickSheets[1] ? 0 : 1], Knob, stickX + knobX, stickY + knobY,
                knobRadius);
        }
        const auto submitStick = [&] {
            for (size_t i = 0; i < stick.size(); ++i)
                SubmitMesh(renderer, stick[i], stickSheets[i]);
        };
        // Aiming changes independently of the buttons. Keep the ring transient
        // and last in draw order, including when a finger is held still.
        const auto submitButtons = [&] {
            for (size_t i = 0; i < buttonDraws.size(); ++i) {
                if (i == drawsBelowStick)
                    submitStick();
                UiDraw draw;
                draw.mesh = buttonDraws[i].mesh;
                draw.texture = buttonDraws[i].texture;
                draw.premultiplied = true;
                draw.wholeScreen = true;
                renderer.UiSubmit(UiLayer::Top, draw);
            }
            if (drawsBelowStick == buttonDraws.size())
                submitStick();
        };
        const bool cacheable = !editing && (buttonsHidden || state.dpad || !stickActive || stickApart);
        const ButtonVisuals visuals{down,          dpadDir,      stickActive,    state.flying,
                                    state.inWater, state.riding, themed,         ui::McFont::JavaMetrics(),
                                    state.opacity, discTexture,  font.Version(), font.Revision(),
                                    buttonsHidden};
        if (cacheable && buttonsValid && buttonOwner == &renderer && visuals == renderedButtons) {
            lock.unlock();
            submitButtons();
            SubmitMesh(renderer, ringMesh, discTexture, TouchBlend::Invert);
            return;
        }

        Mesh discs, text, top, guiTop, guiFull, inventoryPlate;
        std::vector<Mesh> icons(SpriteCount);
        auto icon = [&](int sprite, float cx, float cy, float halfW, float halfH, float alpha) {
            icons[sprite].Quad(cx - halfW, cy - halfH, cx + halfW, cy + halfH, 0.0f, 0.0f, 1.0f, 1.0f,
                               Pack(1, 1, 1, alpha));
        };
        auto label = [&](const char* str, float cx, float cy, float scale, float alpha) {
            const std::string s = str;
            float total = 0.0f;
            size_t k = 0;
            uint32_t cp = 0;
            std::vector<uint32_t> cps;
            while (k < s.size() && ui::McFont::Next(s, k, cp)) {
                cps.push_back(cp);
                total += static_cast<float>(font.Get(cp).advance) * scale;
            }
            float pen = cx - total * 0.5f;
            const float top = cy - 4.0f * scale;
            for (uint32_t c : cps) {
                const ui::McFont::Glyph& g = font.Get(c);
                if (g.width > 0)
                    text.Quad(pen + g.left * scale, top + g.top * scale, pen + (g.left + g.width) * scale,
                              top + (g.top + g.height) * scale, g.u0, g.v0, g.u1, g.v1, Pack(1, 1, 1, alpha));
                pen += static_cast<float>(g.advance) * scale;
            }
        };
        auto inked = [&](const char* str, float cx, float cy, float scale, float alpha, float shade = 1.0f) {
            const std::string s = str;
            size_t k = 0;
            uint32_t cp = 0;
            std::vector<uint32_t> cps;
            float pen = 0.0f, x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
            while (k < s.size() && ui::McFont::Next(s, k, cp)) {
                cps.push_back(cp);
                const ui::McFont::Glyph& g = font.Get(cp);
                if (g.width > 0) {
                    x0 = std::min(x0, pen + g.left);
                    x1 = std::max(x1, pen + g.left + g.width);
                    y0 = std::min(y0, static_cast<float>(g.top));
                    y1 = std::max(y1, static_cast<float>(g.top + g.height));
                }
                pen += static_cast<float>(g.advance);
            }
            if (x1 < x0)
                return;
            const float ox = std::round(cx - (x0 + x1) * 0.5f * scale);
            const float oy = std::round(cy - (y0 + y1) * 0.5f * scale);
            pen = 0.0f;
            for (uint32_t c : cps) {
                const ui::McFont::Glyph& g = font.Get(c);
                if (g.width > 0)
                    text.Quad(ox + (pen + g.left) * scale, oy + g.top * scale,
                              ox + (pen + g.left + g.width) * scale, oy + (g.top + g.height) * scale, g.u0,
                              g.v0, g.u1, g.v1, Pack(shade, shade, shade, alpha));
                pen += static_cast<float>(g.advance);
            }
        };
        const auto dim = [&](bool hidden) {
            return hidden ? 0.35f : 1.0f;
        };

        const bool stickShown = (!stickHidden || editing) && !stickApart && !buttonsHidden;
        if (state.dpad && stickShown) {
            const float c = dpadCell;
            const float pitch = dpadPitch;
            const float a = base * dim(stickHidden);
            auto cell = [&](int sprite, int pressed, bool on, int col, int row) {
                const float x = stickCX + (static_cast<float>(col) - 1.0f) * pitch;
                const float y = stickCY + (static_cast<float>(row) - 1.0f) * pitch;
                const int which = on ? pressed : sprite;
                if (have(which))
                    icon(which, x, y, c * 0.5f, c * 0.5f, a);
                else
                    Disc(discs, x, y, c * 0.45f, Pack(1, 1, 1, (on ? 0.5f : 0.25f) * a), false);
            };
            const bool forward = (dpadDir & DpadForward) != 0;
            cell(DUp, DUpP, forward && !(dpadDir & (DpadLeft | DpadRight)), 1, 0);
            cell(DDown, DDownP, (dpadDir & DpadBack) != 0, 1, 2);
            cell(DLeft, DLeftP, (dpadDir & DpadLeft) != 0 && !forward, 0, 1);
            cell(DRight, DRightP, (dpadDir & DpadRight) != 0 && !forward, 2, 1);
            if (forward || stickActive) {
                cell(DUpLeft, DUpLeftP, forward && (dpadDir & DpadLeft), 0, 0);
                cell(DUpRight, DUpRightP, forward && (dpadDir & DpadRight), 2, 0);
            }
            if (editing && editSelected == ButtonCount)
                Disc(discs, stickCX, stickCY, pitch * 1.75f, Pack(1, 1, 0.3f, 0.95f), true);
        } else if (stickShown) {
            const float radius = stickR;
            const float cx = stickActive ? stickX : stickCX, cy = stickActive ? stickY : stickCY;
            const float a = (stickActive ? 1.0f : 0.8f) * dim(stickHidden);
            if (have(Frame))
                icon(Frame, cx, cy, radius, radius, base * a);
            else {
                Disc(discs, cx, cy, radius, Pack(1, 1, 1, 0.10f * base), false);
                Disc(discs, cx, cy, radius, Pack(1, 1, 1, 0.45f * base), true);
            }
            const float kr = radius * 0.46f;
            const float kx = cx + (stickActive ? knobX : 0.0f), ky = cy + (stickActive ? knobY : 0.0f);
            if (have(Knob))
                icon(Knob, kx, ky, kr, kr, base * (stickActive ? 1.0f : 0.85f));
            else
                Disc(discs, kx, ky, kr, Pack(1, 1, 1, 0.40f * base), false);
            if (editing && editSelected == ButtonCount)
                Disc(discs, cx, cy, radius * 1.08f, Pack(1, 1, 0.3f, 0.95f), true);
        }

        auto frame = [&](const Layout& l, bool active, bool eye, float alpha) {
            const float half = l.r;
            const float u0 = (eye ? 0.5f : 0.0f) + (active ? 0.25f : 0.0f);
            top.Quad(l.cx - half, l.cy - half, l.cx + half, l.cy + half, u0, 0.0f, u0 + 0.25f, 1.0f,
                     Pack(1, 1, 1, alpha));
        };
        auto nine = [&](int sprite, float x0, float y0, float x1, float y1, float k, float alpha) {
            const float xs[4] = {x0, x0 + k, x1 - k, x1}, ys[4] = {y0, y0 + k, y1 - k, y1};
            const float us[4] = {0.0f, 0.25f, 0.75f, 1.0f};
            for (int yy = 0; yy < 3; yy++)
                for (int xx = 0; xx < 3; xx++)
                    icons[sprite].Quad(xs[xx], ys[yy], xs[xx + 1], ys[yy + 1], us[xx], us[yy], us[xx + 1],
                                       us[yy + 1], Pack(1, 1, 1, alpha));
        };

        for (int i = 0; i < ButtonCount; i++) {
            const Layout& l = layout[i];
            if (!l.visible || (buttonsHidden && i != HideHud))
                continue;
            const bool active = down[i];
            const float alpha = (active ? 1.0f : 0.9f) * base;
            int sprite = -1;
            int glyph = -1;
            if (i == Inventory && hotbarH > 0.0f) {
                const float k = l.r / kInventoryRadius, shade = dim(l.hidden);
                const bool apart = Place("inventory").x >= 0.0f;
                const int slot = state.leftHanded ? Hotbar0 : Hotbar8;
                if (have(slot))
                    icon(slot, l.cx, l.cy, 10.0f * k, 11.0f * k, shade);
                if ((state.leftHanded || apart) && have(HotbarStartCap))
                    icon(HotbarStartCap, l.cx - 10.5f * k, l.cy, 0.5f * k, 11.0f * k, shade);
                if ((!state.leftHanded || apart) && have(HotbarEndCap))
                    icon(HotbarEndCap, l.cx + 10.5f * k, l.cy, 0.5f * k, 11.0f * k, shade);
                const float x0 = l.cx - 8.0f * k, y0 = l.cy - 8.0f * k;
                const int b = active && have(InvButtonP) ? InvButtonP : InvButton;
                if (have(b))
                    nine(b, x0, y0, x0 + 16.0f * k, y0 + 16.0f * k, k, 0.45f * shade);
                else if (themed)
                    Plate(inventoryPlate, x0, y0, 16.0f * k, 16.0f * k, k, active, alpha * shade);
                if (have(Elipses))
                    icon(Elipses, l.cx, l.cy, 7.0f * k, 2.0f * k, 0.65f * shade);
                if (editing && editSelected == i)
                    Disc(discs, l.cx, l.cy, l.r * 1.25f, Pack(1, 1, 0.3f, 0.95f), true);
                continue;
            }
            const bool topBar =
                i == Pause || i == Chat || i == Perspective || i == Debug || i == HideHud || i == Players;
            // The GUI sheet includes the pause and chat glyphs. The perspective
            // texture supplies the frame for the remaining top-row controls.
            const bool gui = guiTexture && (i == Pause || i == Chat);
            if (topBar && (gui || topTexture)) {
                const float fa = alpha * dim(l.hidden);
                if (gui) {
                    const float u0 = (i == Chat ? 0.5f : 0.0f) + (active ? 0.25f : 0.0f);
                    guiTop.Quad(l.cx - l.r, l.cy - l.r, l.cx + l.r, l.cy + l.r, u0, 0.0f, u0 + 0.25f, 1.0f,
                                Pack(1, 1, 1, fa));
                } else {
                    frame(l, active, i == Perspective, fa);
                }
                const float k = l.r * 2.0f / static_cast<float>(std::max(1, topH));
                const float cy = l.cy - 1.5f * k;
                const auto glyphAt = [&](int g) {
                    if (!have(g))
                        return;
                    const Sprite& sp = sprites[g];
                    icon(g, l.cx, cy, sp.w * k * 0.5f, sp.h * k * 0.5f, dim(l.hidden));
                };
                switch (i) {
                case Pause:
                    if (!gui)
                        glyphAt(PauseIcon);
                    break;
                case Chat:
                    if (!gui)
                        glyphAt(ChatIcon);
                    break;
                case Players:
                    glyphAt(PlayersIcon);
                    break;
                case Debug:
                    inked("F3", l.cx, l.cy - 0.5f * k, k, dim(l.hidden));
                    break;
                case HideHud:
                    inked("F1", l.cx, l.cy - 0.5f * k, k, dim(l.hidden));
                    break;
                default:
                    break;
                }
                if (editing && editSelected == i)
                    Disc(discs, l.cx, l.cy, l.r * 1.25f, Pack(1, 1, 0.3f, 0.95f), true);
                continue;
            }
            switch (i) {
            case Jump:
                sprite = JumpSprite(state, active);
                break;
            case Sneak:
                sprite = SneakSprite(state, active);
                break;
            case Attack:
                sprite = active ? AttackP : SpriteId::Attack;
                break;
            case Use:
                sprite = active ? InteractP : Interact;
                break;
            case Sprint:
                sprite = active ? SprintP : SpriteId::Sprint;
                break;
            case Perspective:
                sprite = PerspectiveIcon;
                break;
            case Pause:
                glyph = PauseIcon;
                break;
            case Chat:
                glyph = ChatIcon;
                break;
            case Debug:
                glyph = DebugIcon;
                break;
            case Players:
                glyph = PlayersIcon;
                break;
            case HideHud:
                glyph = HudIcon;
                break;
            case Inventory:
                glyph = Dots;
                break;
            default:
                break;
            }
            const bool selected = editing && editSelected == i;
            if (sprite >= 0 && have(sprite)) {
                icon(sprite, l.cx, l.cy, l.r, l.r, alpha * dim(l.hidden));
                if (active && i == Perspective)
                    Disc(discs, l.cx, l.cy, l.r, Pack(1, 1, 1, 0.25f), false);
            } else if (glyph >= 0 && have(Knob) && have(glyph)) {
                icon(Knob, l.cx, l.cy, l.r, l.r, alpha);
                if (active)
                    icon(Knob, l.cx, l.cy, l.r, l.r, 0.35f);
                const Sprite& sp = sprites[glyph];
                const float k = std::max(1.0f, std::floor(l.r * 1.1f / std::max(sp.w, sp.h)));
                icon(glyph, l.cx, l.cy, sp.w * k * 0.5f, sp.h * k * 0.5f, 1.0f);
            } else {
                const float shade = active ? 1.0f : 0.1f;
                Disc(discs, l.cx, l.cy, l.r,
                     Pack(shade, shade, shade, (active || l.system ? 0.55f : 0.32f) * base), false);
                Disc(discs, l.cx, l.cy, l.r, Pack(1, 1, 1, active ? 0.9f : 0.55f), true);
                label(l.label, l.cx, l.cy, std::max(1.0f, std::floor(l.r / (l.system ? 11.0f : 9.0f))),
                      0.95f);
            }
            if (selected)
                Disc(discs, l.cx, l.cy, l.r * 1.12f, Pack(1, 1, 0.3f, 0.95f), true);
        }

        if (editing) {
            ToolBox boxes[kToolCount];
            const char* selName = SelectedName();
            const auto selIt = selName ? editLayout.find(selName) : editLayout.end();
            ToolBoxes(width, height, boxes, selIt != editLayout.end() && selIt->second.hidden);
            for (const ToolBox& b : boxes) {
                const float cx = b.x + b.w * 0.5f, cy = b.y + b.h * 0.5f;
                const float k = b.h / kToolHeight;
                if (themed) {
                    Plate(discs, b.x, b.y, b.w, b.h, k, false, 1.f);
                } else if (guiSheetFull) {
                    const float tw = static_cast<float>(guiSheetW), th = static_cast<float>(guiSheetH);
                    const float s = tw / static_cast<float>(kGuiSize);
                    const float v0 = 66.0f * s / th, v1 = 86.0f * s / th;
                    const float e = std::min(3.0f * k, b.w * 0.5f);
                    const float ue = 3.0f * s / tw, ur = 200.0f * s / tw;
                    const uint32_t c = Pack(1, 1, 1, 1);
                    guiFull.Quad(b.x, b.y, b.x + e, b.y + b.h, 0.0f, v0, ue, v1, c);
                    guiFull.Quad(b.x + e, b.y, b.x + b.w - e, b.y + b.h, ue, v0, ur - ue, v1, c);
                    guiFull.Quad(b.x + b.w - e, b.y, b.x + b.w, b.y + b.h, ur - ue, v0, ur, v1, c);
                } else {
                    Disc(discs, cx, cy, b.h * 0.5f, Pack(0.1f, 0.1f, 0.1f, 0.7f), false);
                }
                inked(b.label, cx + k, cy + k, k, 1.0f, 0.25f);
                inked(b.label, cx, cy, k, 1.0f);
            }
            label("Drag to move. Select a button, then - / + to resize or Hide to hide it.",
                  static_cast<float>(width) * 0.5f, static_cast<float>(height) * 0.5f - u * 0.12f,
                  std::max(1.0f, std::floor(u / 220.0f)), 1.0f);
        }

        if (buttonOwner == &renderer)
            for (const auto& old : buttonDraws)
                renderer.UiDestroyMesh(old.mesh);
        buttonDraws.clear();
        drawsBelowStick = SIZE_MAX;
        buttonOwner = &renderer;
        renderedButtons = visuals;
        buttonsValid = cacheable;
        auto button = [&](const Mesh& mesh, uint32_t texture) {
            if (mesh.vertices.empty() || !texture)
                return;
            if (!buttonsValid) {
                SubmitMesh(renderer, mesh, texture);
                return;
            }
            const auto id =
                renderer.UiCreateMesh(mesh.vertices.data(), static_cast<uint32_t>(mesh.vertices.size()),
                                      mesh.indices.data(), static_cast<uint32_t>(mesh.indices.size()));
            if (!id) {
                // Preserve draw order if persistent mesh space runs out mid-batch.
                submitButtons();
                buttonsValid = false;
                SubmitMesh(renderer, mesh, texture);
                return;
            }
            buttonDraws.push_back({id, texture});
        };
        button(discs, discTexture);
        button(top, topTexture);
        button(guiTop, guiTexture);
        button(guiFull, guiSheetFull);
        if (buttonsValid)
            drawsBelowStick = buttonDraws.size();
        else
            submitStick();
        Mesh batch;
        uint32_t sheet = 0;
        const auto flush = [&] {
            button(batch, sheet);
            batch.vertices.clear();
            batch.indices.clear();
        };
        for (int i = 0; i < SpriteCount; i++) {
            if (i == InvButton && !inventoryPlate.vertices.empty()) {
                flush();
                button(inventoryPlate, discTexture);
            }
            const auto& iconMesh = icons[i];
            if (iconMesh.vertices.empty())
                continue;
            const auto& sprite = sprites[i];
            if (sprite.id != sheet) {
                flush();
                sheet = sprite.id;
            }
            if (!sprite.region.x) {
                button(iconMesh, sprite.id);
                continue;
            }
            const auto first = static_cast<uint32_t>(batch.vertices.size());
            for (const auto& vertex : iconMesh.vertices)
                batch.vertices.push_back(onSheet(vertex, sprite));
            for (auto index : iconMesh.indices)
                batch.indices.push_back(first + index);
        }
        flush();
        SyncLabels(renderer, font, text.vertices);
        button(text, labels.handle);
        const bool pending = buttonsValid;
        lock.unlock();
        if (pending)
            submitButtons();
        SubmitMesh(renderer, ringMesh, discTexture, TouchBlend::Invert);
    }
}
