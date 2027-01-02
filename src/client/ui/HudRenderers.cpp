#include "client/systems/hud/BetaBars.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/Scrollbar.hpp"
#include "client/ui/HudOverrides.hpp"
#include "client/ui/HudRenderers.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/ui/MotionPreview.hpp"
#include "client/systems/text/WrapFormattedText.hpp"
#include "client/ui/UiExpr.hpp"
#include "client/systems/hud/EffectData.hpp"
#include "client/systems/text/McFont.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>

namespace perlin::ui {
    int JavaRandom::Next(int bits) {
        state = (state * 0x5DEECE66Dull + 0xBull) & kMask;
        return static_cast<int>(static_cast<int64_t>(state) >> (48 - bits));
    }

    int JavaRandom::NextInt(int bound) {
        if (bound <= 0)
            return 0;
        int r = Next(31);
        const int m = bound - 1;
        if ((bound & m) == 0)
            return static_cast<int>((static_cast<int64_t>(bound) * static_cast<int64_t>(r)) >> 31);
        for (int u = r; u - (r = u % bound) + m < 0; u = Next(31)) {}
        return r;
    }

    namespace {
        int NormalHearts(const HudState& s) {
            return static_cast<int>(std::ceil(s.maxHealth / 2.0));
        }
    }

    bool HeartsBlink(const HudState& s) {
        const int remaining = s.healthBlinkUntil - static_cast<int>(s.tick);
        return remaining >= (s.betaWorld ? 10 : 1) && (remaining / 3) % 2 == 1;
    }

    bool HeartsShake(const HudState& s) {
        return static_cast<int>(std::ceil(s.health)) + static_cast<int>(std::ceil(s.absorption)) <= 4;
    }

    int LiftedHeart(const HudState& s) {
        if (!s.regeneration)
            return -1;
        const int heart = static_cast<int>(s.tick % static_cast<uint64_t>(std::ceil(s.maxHealth + 5.0f)));
        return heart < NormalHearts(s) ? heart : -1;
    }

    bool HungerShakes(const HudState& s) {
        return s.saturation <= 0.0f && s.tick % static_cast<uint64_t>(s.food * 3 + 1) == 0;
    }

    BubbleRow BubblesOf(const HudState& s) {
        if (!s.Survival() || !(s.inWater || (!s.betaWorld && s.air < s.maxAir)))
            return {};
        const int air = std::max(0, s.air);
        const int full = static_cast<int>(std::ceil((air - 2) * 10.0 / s.maxAir));
        return {full, static_cast<int>(std::ceil(air * 10.0 / s.maxAir)) - full};
    }

    LocatorDot LocatorDotOf(const LocatorMarker& m) {
        return {std::floor(m.angle * 173.0f / 2.0f / 60.0f),
                m.distance < 128.0f ? 0
                : m.distance >= 332.0f
                    ? 3
                    : 1 + std::min(1, static_cast<int>((m.distance - 128.0f) / (332.0f - 128.0f) * 2.0f))};
    }

    namespace {
        void Tex(SceneWriter& w, const LNode& n, float x, float y, float size, const char* texture,
                 int zOffset = 0, float alpha = 1.0f) {
            ImageStyle st;
            st.alpha = alpha * n.alpha;
            w.Image(x, y, size, size, n.layer + zOffset, std::string("textures/ui/") + texture, st);
        }

        struct HeartSet {
            const char* full;
            const char* half;
            const char* flashFull;
            const char* flashHalf;
        };

        HeartSet HeartsFor(const HudState& s) {
            // Hardcore draws every kind of heart with the hardcore art (textures/ui/hardcore/), in the
            // usual containers, as the game does.
            if (s.hardcore) {
                if (s.wither)
                    return {"hardcore/wither_heart", "hardcore/wither_heart_half",
                            "hardcore/wither_heart_flash", "hardcore/wither_heart_flash_half"};
                if (s.poison)
                    return {"hardcore/poison_heart", "hardcore/poison_heart_half",
                            "hardcore/poison_heart_flash", "hardcore/poison_heart_flash_half"};
                if (s.freezing)
                    return {"hardcore/freeze_heart", "hardcore/freeze_heart_half",
                            "hardcore/freeze_heart_flash", "hardcore/freeze_heart_flash_half"};
                return {"hardcore/heart", "hardcore/heart_half", "hardcore/heart_flash",
                        "hardcore/heart_flash_half"};
            }
            if (s.wither)
                return {"wither_heart", "wither_heart_half", "wither_heart_flash", "wither_heart_flash_half"};
            if (s.poison)
                return {"poison_heart", "poison_heart_half", "poison_heart_flash", "poison_heart_flash_half"};
            if (s.freezing)
                return {"freeze_heart", "freeze_heart_half", "freeze_heart_flash", "freeze_heart_flash_half"};
            return {"heart", "heart_half", "heart_flash", "heart_flash_half"};
        }

        int HealthRows(const HudState& s) {
            const int hearts = static_cast<int>(std::ceil((s.maxHealth + std::ceil(s.absorption)) / 2.0f));
            return std::max(1, (hearts + 9) / 10);
        }

        int RowHeight(const HudState& s) {
            return std::max(10 - (HealthRows(s) - 2), 3);
        }

        void Hearts(const HudState& s, const LNode& n, SceneWriter& w) {
            const int health = static_cast<int>(std::ceil(s.health));
            const int shown = static_cast<int>(std::ceil(s.displayHealth));
            const int maxHealth = static_cast<int>(std::ceil(s.maxHealth));
            int absorption = static_cast<int>(std::ceil(s.absorption));
            const int rows = HealthRows(s);
            const int rowHeight = RowHeight(s);
            const bool blinking = HeartsBlink(s), shaking = HeartsShake(s);
            const int lifted = LiftedHeart(s);
            JavaRandom random(static_cast<int64_t>(s.tick) * 312871);
            const HeartSet set = HeartsFor(s);
            const int total = static_cast<int>(std::ceil((s.maxHealth + std::ceil(s.absorption)) / 2.0f));
            const int normalHearts = NormalHearts(s);
            int absorptionLeft = absorption;
            (void)rows;
            const BetaBars beta(s.guiW, s.guiH);
            for (int slot = 0; slot < total; ++slot) {
                const int i = s.betaWorld ? slot : total - 1 - slot;
                const int row = i / 10, col = i % 10;
                const float x = s.betaWorld ? beta.Heart(col) : n.ax + col * 8;
                float y = (s.betaWorld ? beta.baseline : n.ay) - row * rowHeight;
                if (shaking)
                    y += random.NextInt(2);
                if (i == lifted)
                    y -= 2;
                Tex(w, n, x, y, 9, blinking ? "heart_blink" : "heart_background", 0);
                const int twice = i * 2;
                if (i >= normalHearts) {
                    const int index = twice - maxHealth;
                    if (index < absorption) {
                        const bool half = index + 1 == absorption;
                        Tex(w, n, x, y, 9,
                            s.hardcore
                                ? (half ? "hardcore/absorption_heart_half" : "hardcore/absorption_heart")
                                : (half ? "absorption_heart_half" : "absorption_heart"),
                            1);
                        (void)absorptionLeft;
                    }
                    continue;
                }
                if (blinking && twice < shown) {
                    const bool half = twice + 1 == shown;
                    Tex(w, n, x, y, 9, half ? set.flashHalf : set.flashFull, 1);
                }
                if (twice < health) {
                    const bool half = twice + 1 == health;
                    Tex(w, n, x, y, 9, half ? set.half : set.full, 2);
                }
            }
        }

        void Armor(const HudState& s, const LNode& n, SceneWriter& w) {
            const int rows = HealthRows(s);
            const BetaBars beta(s.guiW, s.guiH);
            const float y = s.betaWorld ? beta.baseline : n.ay - 10 - (rows - 1) * RowHeight(s);
            for (int i = 0; i < 10; i++) {
                const float x = s.betaWorld ? beta.Armor(i) : n.ax + i * 8;
                const char* tex = i * 2 + 1 < s.armor ? "armor_full"
                                                      : (i * 2 + 1 == s.armor ? "armor_half" : "armor_empty");
                Tex(w, n, x, y, 9, tex);
            }
        }

        void Hunger(const HudState& s, const LNode& n, SceneWriter& w) {
            if (!s.showHunger)
                return;
            JavaRandom random(static_cast<int64_t>(s.tick) * 312871);
            const bool effect = s.hungerEffect;
            const bool shaking = HungerShakes(s);
            const float right = n.ax + 1;
            for (int i = 0; i < 10; i++) {
                const float x = right - i * 8 - 9;
                float y = n.ay;
                if (shaking)
                    y += random.NextInt(3) - 1;
                Tex(w, n, x, y, 9, effect ? "hunger_effect_background" : "hunger_background", 0);
                const char* tex = nullptr;
                if (i * 2 + 1 < s.food)
                    tex = effect ? "hunger_effect_full" : "hunger_full";
                else if (i * 2 + 1 == s.food)
                    tex = effect ? "hunger_effect_half" : "hunger_half";
                if (tex)
                    Tex(w, n, x, y, 9, tex, 1);
            }
        }

        void Bubbles(const HudState& s, const LNode& n, SceneWriter& w) {
            const BubbleRow bubbles = BubblesOf(s);
            const BetaBars beta(s.guiW, s.guiH);
            const float right = n.ax + 1;
            for (int i = 0; i < bubbles.full + bubbles.popping; i++) {
                const float x = s.betaWorld ? beta.Heart(i) : right - i * 8 - 9;
                const float y = s.betaWorld ? beta.BubbleY() : n.ay;
                Tex(w, n, x, y, 9, i < bubbles.full ? "bubble" : "bubble_pop");
            }
        }

        void Offhand(const HudState& s, float slotX, float slotY, float slotW, float slotH, int layer,
                     float alpha, SceneWriter& w) {
            const float unit = slotW / 20.0f;
            const float x = s.offhandRight ? slotX + slotW + unit + 7.0f * unit : slotX - unit - 29.0f * unit;
            const float y = slotY;
            ImageStyle st;
            st.alpha = alpha;
            w.Image(x, y, unit, slotH, layer, "textures/ui/hotbar_start_cap", st);
            w.Image(x + unit, y, slotW, slotH, layer, "textures/ui/hotbar_0", st);
            w.Image(x + unit + slotW, y, unit, slotH, layer, "textures/ui/hotbar_end_cap", st);
            const HudItem& item = s.offhand;
            const float itemSize = 16.0f * unit;
            const float itemX = x + 3.0f * unit, itemY = y + 3.0f * unit;
            w.Item(itemX, itemY, itemSize, itemSize, layer + 1, item.Key(), alpha, item.enchanted);
            if (item.count > 1) {
                const std::string text = std::to_string(item.count);
                TextStyle ts;
                ts.shadow = true;
                ts.scale = unit;
                const float tw = McFont::Instance().Width(text) * unit;
                w.Text(itemX + 17.0f * unit - tw, itemY + 9.0f * unit, tw + unit, 9.0f * unit, layer + 2,
                       {text}, ts);
            }
        }

        // Hotbar attack indicator: 18x18 at hotbar right + 6 (or left - 22 with the off hand on
        // the right), two pixels below the hotbar top; the fill grows from the bottom.
        void HotbarAttack(const HudState& s, float slot0X, float hotbarY, float unit, int layer, float alpha,
                          SceneWriter& w) {
            if (s.javaHotbarAttack < 0)
                return;
            const float hotbarLeft = slot0X - unit;
            const float x = s.offhandRight ? hotbarLeft - 22.0f * unit : hotbarLeft + 188.0f * unit;
            const float y = hotbarY + 2.0f * unit;
            ImageStyle track;
            track.alpha = alpha;
            track.u = 0;
            track.v = 0;
            track.uw = 18;
            track.vh = 18;
            w.Image(x, y, 18.0f * unit, 18.0f * unit, layer, "mcres:attack_hotbar_track.png", track);
            const int filled = std::min(s.javaHotbarAttack, 18);
            if (filled <= 0)
                return;
            ImageStyle fill = track;
            fill.v = static_cast<float>(18 - filled);
            fill.vh = static_cast<float>(filled);
            w.Image(x, y + static_cast<float>(18 - filled) * unit, 18.0f * unit,
                    static_cast<float>(filled) * unit, layer + 1, "mcres:attack_hotbar_fill.png", fill);
        }

        void Hotbar(const HudState& s, const LNode& n, SceneWriter& w) {
            if (n.index < 0 || n.index > 8)
                return;
            ImageStyle st;
            st.alpha = n.alpha;
            w.Image(n.ax, n.ay, n.w, n.h, n.layer, "textures/ui/hotbar_" + std::to_string(n.index), st);
            if (!s.offhand.Empty() && n.index == (s.offhandRight ? 8 : 0))
                Offhand(s, n.ax, n.ay, n.w, n.h, n.layer, n.alpha, w);
            if (n.index == 0)
                HotbarAttack(s, n.ax, n.ay, n.w / 20.0f, n.layer, n.alpha, w);
        }

        void HotbarSlots(const HudState& s, const LNode& n, SceneWriter& w) {
            const float unit = n.h / 22.0f;
            const float slotW = 20.0f * unit;
            ImageStyle st;
            st.alpha = n.alpha;
            for (int i = 0; i < 9; i++)
                w.Image(n.ax + static_cast<float>(i) * slotW, n.ay, slotW, n.h, n.layer,
                        "textures/ui/hotbar_" + std::to_string(i), st);
            if (!s.offhand.Empty())
                Offhand(s, n.ax + static_cast<float>(s.offhandRight ? 8 : 0) * slotW, n.ay, slotW, n.h,
                        n.layer, n.alpha, w);
            HotbarAttack(s, n.ax, n.ay, unit, n.layer, n.alpha, w);
        }

        void SlotOverlays(const HudState& s, const LNode& n, SceneWriter& w, bool background) {
            for (const HudSlotOverlay& o : s.slotOverlays) {
                if (o.slot != n.index)
                    continue;
                const auto channel = [](uint32_t argb, int shift) {
                    return static_cast<float>((argb >> shift) & 0xFF) / 255.0f;
                };
                if (background) {
                    if (o.background >> 24)
                        w.Rect(n.ax, n.ay, n.w, n.h, n.layer, channel(o.background, 16),
                               channel(o.background, 8), channel(o.background, 0),
                               channel(o.background, 24) * n.alpha);
                    continue;
                }
                if (o.bar >= 0.0f) {
                    const float fill = std::clamp(o.bar, 0.0f, 1.0f);
                    const float bx = n.ax + n.w * 0.125f, by = n.ay + n.h * 0.8125f, bw = n.w * 0.8125f;
                    w.Rect(bx, by, bw, 2, n.layer + 1, 0, 0, 0, n.alpha);
                    w.Rect(bx, by, bw * fill, 1, n.layer + 2, channel(o.barColor, 16), channel(o.barColor, 8),
                           channel(o.barColor, 0), channel(o.barColor, 24) * n.alpha);
                }
                if (!o.text.empty()) {
                    const float width = McFont::Instance().Width(o.text);
                    float x = n.ax, y = n.ay;
                    if (o.corner == 1 || o.corner == 3)
                        x = n.ax + n.w - width;
                    if (o.corner == 2 || o.corner == 3)
                        y = n.ay + n.h - 9.0f;
                    if (o.corner == 4) {
                        x = n.ax + (n.w - width) * 0.5f;
                        y = n.ay + (n.h - 9.0f) * 0.5f;
                    }
                    TextStyle st;
                    st.shadow = true;
                    st.r = channel(o.textColor, 16);
                    st.g = channel(o.textColor, 8);
                    st.b = channel(o.textColor, 0);
                    w.Text(x, y, width + 1, 9, n.layer + 3, {o.text}, st);
                }
            }
        }

        void HotbarCooldown(const HudState& s, const LNode& n, SceneWriter& w) {
            if (n.index < 0 || n.index >= 9 || s.hotbar[n.index].Empty())
                return;
            const float fraction = std::clamp(s.hotbarCooldown[n.index], 0.0f, 1.0f);
            if (fraction <= 0.0f)
                return;

            const float iconW = std::min(16.0f, std::max(0.0f, n.w - 4.0f));
            const float iconH = std::min(16.0f, std::max(0.0f, n.h - 6.0f));
            if (iconW <= 0.0f || iconH <= 0.0f)
                return;
            const float maskH = iconH * fraction;
            w.Rect(n.ax + (n.w - iconW) * 0.5f, n.ay + (n.h - iconH) * 0.5f + iconH - maskH, iconW, maskH,
                   n.layer, 1.0f, 1.0f, 1.0f, 0.58f * n.alpha);
        }

        void InventoryItem(const HudState& s, const LNode& n, SceneWriter& w) {
            if (n.index < 0 || n.index > 8)
                return;
            const HudItem& item = s.hotbar[n.index];
            SlotOverlays(s, n, w, true);
            if (!item.Empty())
                w.Item(n.ax, n.ay, n.w, n.h, n.layer, item.Key(), n.alpha, item.enchanted);
            SlotOverlays(s, n, w, false);
        }

        void ProgressBar(const HudState& s, const LNode& n, SceneWriter& w) {
            const json::Value* bag = n.Get("property_bag");
            const bool durability =
                bag && bag->Find("is_durability") && bag->Find("is_durability")->BoolOr(false);
            if (!durability)
                return;
            const json::Value* vis = n.bag.Find("#touch_progress_bar_visible");
            if (!vis || !Truthy(*vis))
                return;
            const json::Value* total = n.bag.Find("#progress_bar_total_amount");
            const json::Value* current = n.bag.Find("#progress_bar_current_amount");
            if (!total || !current || total->NumberOr() <= 0)
                return;
            (void)s;
            const double ratio = std::clamp(current->NumberOr() / total->NumberOr(), 0.0, 1.0);
            if (!std::isfinite(ratio) || n.w <= 0 || n.h <= 0 || n.alpha <= 0)
                return;
            const auto* shadow = bag->Find("drop_shadow");
            const auto* round = bag->Find("round_value");
            const float extent = shadow && shadow->BoolOr() ? 1.0f : 0.0f;
            // The shadow extends both dimensions and participates in the fill calculation.
            const float span = n.w + extent;
            float width = static_cast<float>(span * ratio);
            if (round && round->BoolOr())
                width = std::floor(width);
            if (extent > 0 && span - width < 1.0f)
                width = span;
            const float r = static_cast<float>(std::min(1.0, 2.0 * (1.0 - ratio)));
            const float g = static_cast<float>(std::min(1.0, 2.0 * ratio));
            w.Rect(n.ax, n.ay, span, n.h + extent, n.layer, 0, 0, 0, n.alpha);
            if (width > 0)
                w.Rect(n.ax, n.ay, width, n.h, n.layer + 1, r, g, 0, n.alpha);
        }
    }

    namespace {
        void Debug(const HudState& s, const LNode& n, SceneWriter& w) {
            if (!s.debug)
                return;
            const McFont& font = McFont::Instance();
            TextStyle st;
            st.r = st.g = st.b = 224.0f / 255.0f;
            // Java F3 uses a translucent gray rectangle per non-empty line, without a text shadow.
            constexpr float bg = 80.0f / 255.0f, bgAlpha = 144.0f / 255.0f;
            const auto column = [&](const std::vector<std::string>& lines, bool right) {
                for (size_t i = 0; i < lines.size(); i++) {
                    if (lines[i].empty())
                        continue;
                    const float width = font.Width(lines[i]);
                    const float y = 2.0f + 9.0f * static_cast<float>(i);
                    const float x = right ? s.guiW - 2.0f - width : 2.0f;
                    w.Rect(x - 1, y - 1, width + 2, 9, n.layer, bg, bg, bg, bgAlpha);
                    w.Text(x, y, width + 1, 9, n.layer + 1, {lines[i]}, st);
                }
            };
            // The F3 screen draws on its own layer, over the HUD and the HUD paper doll.
            w.BeginLayer(n.layer, "debug");
            column(s.debugLeft, false);
            column(s.debugRight, true);
            w.EndBox();
        }

        void Subtitles(const HudState& s, const LNode& n, SceneWriter& w) {
            if (s.subtitles.empty())
                return;
            const McFont& font = McFont::Instance();
            const float arrowWidth = font.Width("<") + font.Width(" ") + font.Width(">") + font.Width(" ");
            float widest = 0.0f;
            for (const HudState::SubtitleLine& l : s.subtitles)
                widest = std::max(widest, font.Width(l.text));
            const float inner = widest + arrowWidth;
            const float boxW = inner + 4.0f;
            const float left = s.guiW - boxW - 2.0f;
            float y = s.guiH - 30.0f - 10.0f * static_cast<float>(s.subtitles.size());
            for (const HudState::SubtitleLine& l : s.subtitles) {
                w.Rect(left, y, boxW, 10.0f, n.layer, 0, 0, 0, 0.8f);
                TextStyle st;
                st.shadow = false;
                st.r = st.g = st.b = l.brightness;
                const float textW = font.Width(l.text);
                w.Text(left + 2.0f + (inner - textW) * 0.5f, y + 1.0f, textW + 2.0f, 9, n.layer + 1, {l.text},
                       st);
                if (l.direction < 0)
                    w.Text(left + 2.0f, y + 1.0f, 8, 9, n.layer + 1, {"<"}, st);
                else if (l.direction > 0)
                    w.Text(left + boxW - 2.0f - font.Width(">"), y + 1.0f, 8, 9, n.layer + 1, {">"}, st);
                y += 10.0f;
            }
        }

        void JavaSidebar(const HudState& s, const LNode& n, SceneWriter& w) {
            if (!s.visible || s.style != HudStyle::Java || !s.sidebarVisible || s.sidebar.empty())
                return;
            const HudOverrides* overrides = CurrentHudOverrides();
            const HudScoreboardView look =
                overrides && overrides->scoreboard ? *overrides->scoreboard : HudScoreboardView{};
            const auto shade = [&](float x, float y, float width, float height, uint32_t argb, float alpha) {
                if (look.custom)
                    w.Rect(x, y, width, height, n.layer, static_cast<float>(argb >> 16 & 255) / 255.f,
                           static_cast<float>(argb >> 8 & 255) / 255.f,
                           static_cast<float>(argb & 255) / 255.f, static_cast<float>(argb >> 24) / 255.f);
                else
                    w.Rect(x, y, width, height, n.layer, 0, 0, 0, alpha);
            };
            const McFont& font = McFont::Instance();
            float width = font.Width(s.sidebarTitle);
            for (const auto& row : s.sidebar)
                width = std::max(width, font.Width(look.hideNumbers ? row.name
                                                                    : row.name +
                                                                          ": \xc2\xa7"
                                                                          "c" +
                                                                          std::to_string(row.score)));
            // Protocol-47 GuiIngame: right edge is one logical pixel from the window,
            // rows are nine pixels high and the title has a separate one-pixel rule.
            const float right = std::floor(s.guiW) - 1.f;
            const float left = right - width - 2.f;
            const float base = std::floor(s.guiH * .5f) + float(s.sidebar.size()) * 3.f;
            TextStyle text;
            for (size_t i = 0; i < s.sidebar.size(); ++i) {
                const auto& row = s.sidebar[i];
                const float y = base - 9.f * float(s.sidebar.size() - i);
                shade(left - 2, y, right - left + 2, 9, look.background, 80.f / 255.f);
                const auto score = std::to_string(row.score);
                const float sw = font.Width(score);
                w.Text(left, y, std::max(1.f, font.Width(row.name) + 1.f), 9, n.layer + 1, {row.name}, text);
                TextStyle red = text;
                red.r = 1;
                red.g = red.b = 1.f / 3.f;
                if (!look.hideNumbers)
                    w.Text(right - sw, y, sw + 1, 9, n.layer + 1, {score}, red);
            }
            const float header = base - 9.f * float(s.sidebar.size() + 1);
            shade(left - 2, header - 1, right - left + 2, 9, look.header, 96.f / 255.f);
            shade(left - 2, header + 8, right - left + 2, 1, look.background, 80.f / 255.f);
            const float titleWidth = font.Width(s.sidebarTitle);
            w.Text(left + std::floor((width - titleWidth) * .5f), header, titleWidth + 1, 9, n.layer + 1,
                   {s.sidebarTitle}, text);
        }

        void TabList(const HudState& s, const LNode& n, SceneWriter& w) {
            if (!s.tabOpen || s.tabEntries.empty())
                return;
            const HudOverrides* overrides = CurrentHudOverrides();
            const HudTabView look = overrides && overrides->tab ? *overrides->tab : HudTabView{};
            const McFont& font = McFont::Instance();
            const int count = std::min<int>(static_cast<int>(s.tabEntries.size()), 80);
            int columns = 1, rows = count;
            while (rows > 20) {
                columns++;
                rows = (count + columns - 1) / columns;
            }
            if (look.columns > 0) {
                columns = std::min(look.columns, count);
                rows = (count + columns - 1) / columns;
            }
            const float face = look.faces ? 9.0f : 1.0f;
            float widest = 0.0f;
            for (int i = 0; i < count; i++) {
                const HudState::TabEntry& e = s.tabEntries[static_cast<size_t>(i)];
                widest = std::max(widest, font.Width(e.name) + (e.badgeKey.empty() ? 0.0f : 9.0f));
            }
            const float maxColumn = (s.guiW - 50.0f) / static_cast<float>(columns);
            const bool showsPing = s.style == HudStyle::Java;
            const float pingWidth = look.latencyNumbers ? 28.0f : showsPing ? 11.0f : 0.0f;
            const float cell = std::min(face + widest + 4.0f + pingWidth, maxColumn);
            const float total = cell * static_cast<float>(columns) + static_cast<float>(columns - 1) * 1.0f;
            const float x0 = std::floor((s.guiW - total) * 0.5f);
            float y0 = 10.0f;
            const int z = n.layer + 6;
            auto decoration = [&](const std::string& text, float y) {
                if (text.empty())
                    return y;
                std::vector<std::string> lines;
                const int wrapWidth = std::max(16, int(s.guiW - 50.0f));
                for (size_t start = 0; start <= text.size() && lines.size() < 12;) {
                    const auto end = text.find('\n', start);
                    auto wrapped = WrapFormattedText(
                        font,
                        text.substr(start,
                                    std::min<size_t>(
                                        end == std::string::npos ? text.size() - start : end - start, 2048)),
                        wrapWidth);
                    for (auto& line : wrapped) {
                        if (lines.size() == 12)
                            break;
                        lines.push_back(std::move(line));
                    }
                    if (end == std::string::npos)
                        break;
                    start = end + 1;
                }
                float width = total;
                for (const auto& line : lines)
                    width = std::max(width, font.Width(line) + 4.0f);
                width = std::min(width, s.guiW - 4.0f);
                w.Rect((s.guiW - width) * .5f - 1, y - 1, width + 2, static_cast<float>(lines.size()) * 9 + 1,
                       z, 0, 0, 0, .5f);
                TextStyle style;
                style.shadow = true;
                for (const auto& line : lines) {
                    const float tw = font.Width(line);
                    w.Text((s.guiW - tw) * .5f, y, tw + 2, 9, z + 2, {line}, style);
                    y += 9;
                }
                return y + 2;
            };
            y0 = decoration(look.header.empty() ? s.tabHeader : look.header, y0);
            w.Rect(x0 - 1, y0 - 1, total + 2, static_cast<float>(rows) * 9.0f + 1.0f, z, 0, 0, 0, 0.5f);
            for (int i = 0; i < count; i++) {
                const int col = i / rows, row = i % rows;
                const float x = x0 + static_cast<float>(col) * (cell + 1.0f),
                            y = y0 + static_cast<float>(row) * 9.0f;
                w.Rect(x, y, cell, 8.0f, z + 1, 1, 1, 1, 0.125f);
                const HudState::TabEntry& e = s.tabEntries[static_cast<size_t>(i)];
                ImageStyle st;
                if (look.faces)
                    w.Image(x, y, 8, 8, z + 2, "mchead:" + e.headKey, st);
                float textX = x + face;
                if (!e.badgeKey.empty()) {
                    w.Image(textX, y, 8, 8, z + 2, "mchead:" + e.badgeKey, st);
                    textX += 9.0f;
                }
                TextStyle ts;
                ts.shadow = true;
                ts.r = ts.g = ts.b = 1.0f;
                if (e.spectator)
                    ts.r = ts.g = ts.b = .65f;
                w.Text(textX, y, std::max(0.0f, cell - (textX - x) - 1.0f - pingWidth), 9, z + 2,
                       {e.spectator ? std::string("\xc2\xa7"
                                                  "o") +
                                          e.name
                                    : e.name},
                       ts);
                if (look.latencyNumbers) {
                    const std::string ping = e.latency < 0 ? "?" : std::to_string(e.latency);
                    TextStyle number;
                    number.shadow = true;
                    number.r = e.latency < 150 ? .33f : 1.0f;
                    number.g = e.latency < 300 ? 1.0f : .33f;
                    number.b = .33f;
                    const float width = font.Width(ping);
                    w.Text(x + cell - width - 1, y, width + 2, 9, z + 2, {ping}, number);
                } else if (showsPing) {
                    const int bars = e.latency < 0      ? 0
                                     : e.latency < 150  ? 5
                                     : e.latency < 300  ? 4
                                     : e.latency < 600  ? 3
                                     : e.latency < 1000 ? 2
                                                        : 1;
                    for (int j = 0; j < 5; ++j) {
                        const float height = 2.f + j;
                        const float shade = j < bars ? .85f : .25f;
                        w.Rect(x + cell - 11 + j * 2, y + 8 - height, 1, height, z + 2, shade, shade, shade,
                               1);
                    }
                }
            }
            decoration(look.footer.empty() ? s.tabFooter : look.footer, y0 + rows * 9.0f + 2);
        }

        // A plugin can colour parts of the text.
        void ChatText(const HudState::ChatLine& l, float x, float y, float w, TextStyle st,
                      SceneWriter& out) {
            if (l.paints.empty()) {
                out.Text(x, y, w, 9 * st.scale, 2, {l.text}, st);
                return;
            }
            const McFont& font = McFont::Instance();
            const float alpha = st.a;
            const auto part = [&](size_t begin, size_t end, uint32_t argb) {
                begin = std::min(begin, l.text.size());
                end = std::min(end, l.text.size());
                if (begin >= end)
                    return;
                FormatState format;
                for (size_t i = 0; i < begin; ++i)
                    if (IsFormatCode(l.text, i))
                        format.Apply(static_cast<unsigned char>(l.text[i + 2]));
                st.a = alpha * static_cast<float>(argb >> 24) / 255.0f;
                st.r = static_cast<float>(argb >> 16 & 255) / 255.0f;
                st.g = static_cast<float>(argb >> 8 & 255) / 255.0f;
                st.b = static_cast<float>(argb & 255) / 255.0f;
                out.Text(x + font.Width(l.text.substr(0, begin)) * st.scale, y, w, 9 * st.scale, 2,
                         {format.Codes() + l.text.substr(begin, end - begin)}, st);
            };
            size_t at = 0;
            for (const auto& paint : l.paints) {
                part(at, paint.begin, 0xFFFFFFFF);
                part(std::max(at, paint.begin), paint.end, paint.argb);
                at = std::max(at, paint.end);
            }
            part(at, l.text.size(), 0xFFFFFFFF);
        }

        // The panel behind a line. Plugins can give it a colour of its own.
        void ChatPanel(const HudState& s, const ChatLineView& view, SceneWriter& w, float x, float y,
                       float width, float height, float alpha) {
            if (view.customBackground) {
                const uint32_t c = view.background;
                if (c >> 24)
                    w.Rect(x, y, width, height, 1, static_cast<float>(c >> 16 & 255) / 255,
                           static_cast<float>(c >> 8 & 255) / 255, static_cast<float>(c & 255) / 255,
                           static_cast<float>(c >> 24) / 255 * alpha);
            } else if (s.chatBackgroundAlpha > 0) {
                w.Rect(x, y, width, height, 1, 0, 0, 0, s.chatBackgroundAlpha * alpha);
            }
        }

        void RestingChat(const HudState& s, SceneWriter& w, float textAlpha, int topRows, float bottom) {
            const float width = static_cast<float>(s.chatWrapWidth),
                        lineH = static_cast<float>(s.chatLineHeight);
            const float rowH = lineH * s.chatScale;
            // Between two lines of a smooth scroll the first and the last line are cut.
            const float part = s.chatScrollPart;
            if (part > 0) {
                const float page = static_cast<float>(std::max(1, s.chatPageLines)) * rowH;
                w.BeginBox(0, s.chatAtTop ? 0 : bottom - page, 328, page, 1, "", "", true);
            }
            for (const HudState::ChatLine& l : s.chatLines) {
                const float shown = l.alpha * l.view.alpha; // A closed chat fades its old messages out.
                const float a = textAlpha * shown;
                if (a * 255.0f <= 3.0f)
                    continue;
                const float sc = s.chatScale * l.view.scale;
                const float down = part - static_cast<float>(l.row) - 1.0f;
                float top = s.chatAtTop
                                ? (static_cast<float>(topRows - (part > 0)) + down) * lineH * s.chatScale
                                : bottom + down * lineH * s.chatScale;
                if (l.view.scale != 1) {
                    // All lines of a message grow around the same middle.
                    int low = l.row, high = l.row;
                    for (const HudState::ChatLine& other : s.chatLines)
                        if (other.message == l.message) {
                            low = std::min(low, other.row);
                            high = std::max(high, other.row);
                        }
                    const float middle =
                        top +
                        (static_cast<float>(l.row) - static_cast<float>(low + high) * 0.5f + 0.5f) * rowH;
                    top = middle + (top - middle) * l.view.scale;
                }
                const float textTop = top + ((lineH - 9.0f) * 0.5f + 1.0f) * sc;
                w.Translate(l.view.dx, l.view.dy);
                ChatPanel(s, l.view, w, 0, top, (width + 8) * sc, lineH * sc, shown);
                if (!l.headKey.empty()) {
                    ImageStyle icon;
                    icon.alpha = a;
                    w.Image(4 * sc, textTop, 8 * sc, 8 * sc, 2, "mchead:" + l.headKey, icon);
                }
                if (!l.image.texture.empty()) {
                    ImageStyle style;
                    style.alpha = a * l.image.alpha;
                    w.Image((4 + l.image.x) * sc, top + ((lineH - 9) * 0.5f + l.image.y) * sc,
                            l.image.width * sc, l.image.height * sc, 2, l.image.texture, style);
                    w.Translate(-l.view.dx, -l.view.dy);
                    continue;
                }
                for (const HudState::ChatLine::Click& c : l.clicks) {
                    const bool url = c.command.starts_with("url:");
                    if (url)
                        w.Rect((4 + l.textOffset + c.x) * sc, textTop + 8.0f * sc, c.w * sc, sc, 3, 0.33f,
                               0.55f, 1.0f, a);
                    const bool open = url || c.command.starts_with("java:") || c.command.starts_with("mod:");
                    if (!open || s.chatOpen)
                        w.Link((4 + l.textOffset + c.x) * sc, top, c.w * sc, lineH * sc, 4, c.command);
                }
                TextStyle st;
                st.shadow = true;
                st.a = a;
                st.scale = sc;
                ChatText(l, (4 + l.textOffset) * sc, textTop, (width - l.textOffset) * sc, st, w);
                w.Translate(-l.view.dx, -l.view.dy);
            }
            if (part > 0)
                w.EndBox();
        }

        // Keep wrapped text, item rows and their clips in one moving message.
        void AnimatedChat(const HudState& s, SceneWriter& w, float bottom) {
            const auto& v = s.chatMotion.values;
            const float sc = s.chatScale, rowH = s.chatLineHeight * sc;
            const float inset = v[motion::Inset] * sc;
            constexpr float left = 0.f;
            const float width = s.chatWrapWidth * sc;
            const float area = rowH * s.chatPageLines;
            float y = bottom - (v[motion::Bottom] - 60);
            if (s.chatAtTop) {
                y = 0;
                for (const auto& line : s.chatLines)
                    y += rowH * line.pose.push;
            }
            const float edge = y - area;
            const auto& lines = s.chatLines;
            for (size_t i = 0; i < lines.size();) {
                if (y <= edge)
                    break;
                const size_t begin = i++;
                while (i < lines.size() && lines[i].message == lines[begin].message)
                    ++i;
                const auto& pose = lines[begin].pose;
                // What a plugin does to the message comes on top of its animation.
                const auto& view = lines[begin].view;
                const float h = (i - begin) * rowH;
                const float low = y;
                y -= h * pose.push;
                if (pose.push <= 0 || pose.alpha * view.alpha < .001f || pose.reveal <= 0 || low <= edge)
                    continue;
                float box = width + inset * 2;
                if (v[motion::Fit]) {
                    float longest = 0;
                    for (size_t k = begin; k < i; ++k) {
                        const auto& line = lines[k];
                        const float length = line.image.texture.empty() ? McFont::Instance().Width(line.text)
                                                                        : line.image.x + line.image.width;
                        longest = std::max(longest, line.textOffset + length);
                    }
                    box = std::min(box, longest * sc + inset * 2);
                }
                const float x = left + pose.x * sc;
                const float bg = left + pose.x * sc * v[motion::Follow] * .01f;
                const float z = sc * pose.scale * view.scale;
                const float middle = (y + low) * .5f;
                const auto grown = [&](float at) {
                    return view.scale == 1 ? at : middle + (at - middle) * view.scale;
                };
                w.Translate(view.dx, view.dy);
                const float clipY =
                    std::max(edge, y + (i == lines.size() ? std::min(0.f, pose.y * sc) : 0.f));
                const bool clip =
                    y < edge || pose.push < 1 || pose.reveal < 1 || pose.y != 0 || pose.scale > 1;
                if (clip)
                    w.BeginBox(0, grown(clipY),
                               (pose.reveal < 1 ? left + box * pose.reveal : left + box + std::abs(x)) *
                                   view.scale,
                               (low - clipY) * view.scale, 1, "", "", true);
                ChatPanel(s, view, w, std::min(bg, 0.f), grown(y),
                          (box * pose.reveal + std::max(0.f, bg)) * view.scale, (low - y) * view.scale,
                          pose.alpha * view.alpha);
                for (size_t k = begin; k < i; ++k) {
                    const auto& line = lines[k];
                    const float row = float(i - k - 1);
                    const float top =
                        grown(y + pose.y * sc + h * (1 - pose.scale) * .5f + row * rowH * pose.scale);
                    const float edgeFade = motion::Unit((edge - y - row * rowH) / rowH);
                    const float alpha = line.pose.alpha * view.alpha * s.chatTextAlpha * v[motion::Opacity] *
                                        .01f * (1 - edgeFade * v[motion::Edge] * .01f);
                    const float start = x + inset * view.scale + line.textOffset * z;
                    const float base = top + (s.chatLineHeight - 9) * .5f * z;
                    if (!line.headKey.empty()) {
                        ImageStyle icon;
                        icon.alpha = alpha;
                        w.Image(x + inset * view.scale, base + z, 8 * z, 8 * z, 2, "mchead:" + line.headKey,
                                icon);
                    }
                    if (!line.image.texture.empty()) {
                        ImageStyle style;
                        style.alpha = alpha * line.image.alpha;
                        w.Image(start + line.image.x * z, base + line.image.y * z, line.image.width * z,
                                line.image.height * z, 2, line.image.texture, style);
                        continue;
                    }
                    for (const auto& click : line.clicks) {
                        if (click.command.starts_with("url:"))
                            w.Rect(start + click.x * z, base + 9 * z, click.w * z, z, 3, .33f, .55f, 1,
                                   alpha);
                        else if (!click.command.starts_with("java:") && !click.command.starts_with("mod:"))
                            w.Link(start + click.x * z, top, click.w * z, rowH * pose.scale * view.scale, 4,
                                   click.command);
                    }
                    TextStyle style;
                    style.shadow = v[motion::Shadow] != 0;
                    style.a = alpha;
                    style.scale = z;
                    ChatText(line, start, base + z, (s.chatWrapWidth - line.textOffset) * z, style, w);
                }
                if (clip)
                    w.EndBox();
                w.Translate(-view.dx, -view.dy);
            }
        }

        void Chat(const HudState& s, const LNode& n, SceneWriter& w) {
            TabList(s, n, w);
            const float lift = s.chatOpen ? s.chatKeyboardLift : 0.0f;
            if (lift != 0.0f)
                w.Translate(0, -lift);
            const McFont& font = McFont::Instance();
            const float chatScale = s.chatScale;
            const float lineH = static_cast<float>(s.chatLineHeight);
            constexpr float kBottom = 180.0f;
            const float textAlpha = s.chatTextAlpha * 0.9f + 0.1f;
            // Top chat: the same lines in the same order, but hanging from the top of the area
            // (the oldest shown at the top, the newest under it) instead of standing on its bottom.
            int topRows = 0;
            if (s.chatAtTop)
                for (const HudState::ChatLine& l : s.chatLines)
                    if (textAlpha * 255.0f > 3.0f)
                        topRows = std::max(topRows, l.row + 1);
            w.BeginSection();
            if (s.chatInMotion)
                AnimatedChat(s, w, kBottom);
            else
                RestingChat(s, w, textAlpha, topRows, kBottom);
            w.EndSection("chat_lines");
            w.BeginSection();
            if (s.chatOpen && s.chatTotalLines > s.chatPageLines) {
                const auto bar = ChatHistoryScrollbar(s.chatTotalLines, std::max(1, s.chatPageLines),
                                                      s.chatScroll, lineH, chatScale, kBottom);
                w.Rect(bar.x, bar.top, bar.w, bar.h, 1, 0.15f, 0.15f, 0.15f, 0.7f);
                w.Rect(bar.x, bar.thumbY, bar.w, bar.thumbH, 2, 0.8f, 0.8f, 0.8f, 0.9f);
            }
            w.EndSection("chat_scroll");
            if (s.chatAtTop) {
                // Tells the emitter to place the chat area at the top, under the paper doll or not.
                w.BeginSection();
                w.EndSection(s.chatBelowDoll ? "chat_top_doll" : "chat_top");
            }
            w.BeginSection();
            if (s.chatOpen) {
                const float barW = s.guiW - 4.0f;
                w.Rect(0, 0, barW, 12, 1, 0, 0, 0, 0.5f);
                if (s.chatCloseButton) {
                    constexpr float size = 26, gap = 4;
                    const float x = barW - size, y = -size - gap;
                    w.Rect(x, y, size, size, 8, 0, 0, 0, 0.65f);
                    TextStyle cross;
                    cross.shadow = true;
                    w.Text(x + (size - font.Width("X")) / 2, y + (size - 8) / 2, size, 9, 9, {"X"}, cross);
                    w.Link(x, y, size, size, 10, "close");
                }
                const std::string& in = s.chatInput;
                const size_t caret = std::min(static_cast<size_t>(std::max(0, s.chatCaret)), in.size());
                const float room = s.guiW - 12.0f;
                size_t start = 0;
                while (start < caret && font.Width(in.substr(start, caret - start)) > room - 6) {
                    start++;
                    while (start < caret && (static_cast<unsigned char>(in[start]) & 0xC0) == 0x80)
                        start++;
                }
                const std::string before = in.substr(start, caret - start);
                TextStyle st;
                st.shadow = true;
                st.r = st.g = st.b = 224.0f / 255.0f;
                std::string shown;
                {
                    char cur = 'r';
                    const size_t end = in.size();
                    for (size_t k = start; k < end; k++) {
                        const char want =
                            in[k] == ' ' ? cur : (k < s.chatColors.size() ? s.chatColors[k] : 'r');
                        if (want != cur) {
                            shown += "\xC2\xA7";
                            shown += want;
                            cur = want;
                        }
                        shown += in[k];
                    }
                }
                if (s.chatSelEnd > s.chatSelStart) {
                    const size_t a = std::clamp(static_cast<size_t>(s.chatSelStart), start, in.size());
                    const size_t b = std::clamp(static_cast<size_t>(s.chatSelEnd), start, in.size());
                    if (b > a) {
                        const float x0 = 2.0f + font.Width(in.substr(start, a - start));
                        const float x1 = 2.0f + font.Width(in.substr(start, b - start));
                        w.Rect(x0, 1, x1 - x0, 10, 1, 0.24f, 0.42f, 1.0f, 0.7f);
                    }
                }
                w.Text(2, 2, room, 9, 2, {shown}, st);
                const float cx = 2.0f + font.Width(before);
                if (s.chatCaretVisible) {
                    if (caret >= in.size())
                        w.Text(cx, 2, 8, 9, 3, {"_"}, st);
                    else
                        w.Rect(cx, 1, 1, 10, 3, 0.82f, 0.82f, 0.82f, 1.0f);
                }
            }
            if (s.chatOpen && !s.chatGhost.empty()) {
                TextStyle gs;
                gs.shadow = true;
                gs.r = gs.g = gs.b = 128.0f / 255.0f;
                const std::string& in = s.chatInput;
                w.Text(2.0f + font.Width(in), 2, 200, 9, 2, {s.chatGhost}, gs);
            }
            if (s.chatOpen && !s.chatSuggestions.empty()) {
                float boxW = 0;
                for (const std::string& g : s.chatSuggestions)
                    boxW = std::max(boxW, font.Width(g));
                float x =
                    2.0f + font.Width(s.chatInput.substr(
                               0, std::min(static_cast<size_t>(s.chatSuggestStart), s.chatInput.size())));
                x = std::clamp(x, 0.0f, std::max(0.0f, s.guiW - 4.0f - boxW - 1.0f));
                const float rows = static_cast<float>(s.chatSuggestions.size());
                w.Rect(x - 1.0f, -rows * 12.0f - 2.0f, boxW + 3.0f, rows * 12.0f + 2.0f, 4, 0, 0, 0,
                       208.0f / 255.0f);
                for (size_t i = 0; i < s.chatSuggestions.size(); i++) {
                    TextStyle ts;
                    ts.shadow = true;
                    const bool sel = static_cast<int>(i) == s.chatSuggestSelected;
                    if (sel) {
                        ts.r = 1.0f;
                        ts.g = 1.0f;
                        ts.b = 0.0f;
                    } else
                        ts.r = ts.g = ts.b = 170.0f / 255.0f;
                    w.Text(x + 1.0f - 1.0f + 0.0f, -rows * 12.0f + 1.0f + static_cast<float>(i) * 12.0f,
                           boxW + 1.0f, 9, 5, {s.chatSuggestions[i]}, ts);
                    w.Link(x - 1.0f, -rows * 12.0f + static_cast<float>(i) * 12.0f, boxW + 3.0f, 12.0f, 7,
                           "suggest:" + std::to_string(i));
                }
                const auto dots = [&](float y) {
                    for (float dx = 0; dx < boxW + 1.0f; dx += 2.0f)
                        w.Rect(x + dx, y, 1, 1, 6, 1, 1, 1, 1);
                };
                if (s.chatSuggestMore[0])
                    dots(-rows * 12.0f - 1.0f);
                if (s.chatSuggestMore[1])
                    dots(-1.0f);
            } else if (s.chatOpen && !s.chatHint.empty()) {
                TextStyle ts;
                ts.shadow = true;
                ts.r = ts.g = ts.b = 119.0f / 255.0f;
                w.Text(2.0f + font.Width(s.chatInput) + font.Width(" "), 2, 160, 9, 2, {s.chatHint}, ts);
            }
            w.EndSection("chat_input");
            if (lift != 0.0f)
                w.Translate(0, lift);
        }
    }

    void DrawMotionPreview(SceneBuilder& builder, const motion::Chat& chat, int x, int y, int width,
                           int section, int milliseconds) {
        const auto& v = chat.values;
        HudState sample;
        sample.chatMotion = chat;
        sample.chatScale = .01f * v[motion::Size];
        sample.chatLineHeight = 9 + v[motion::Spacing];
        sample.chatWrapWidth =
            std::max(20, std::min(int(width / sample.chatScale) - 12, v[motion::Width] * 320 / 100));
        sample.chatPageLines = v[motion::Rows];
        sample.chatBackgroundAlpha = .01f * v[motion::Backdrop];
        constexpr const char* messages[] = {"Ash joined the game", "<Ash> Where are you?",
                                            "<River> By the lake", "<Ash> On my way!"};
        const int t = milliseconds % 3300;
        for (int i = 3; i >= 0; --i) {
            const int start = section == 1 ? 400 + i * std::max(65, v[motion::Stagger]) : i * 460 - 420;
            const int age =
                section == 2 ? t + v[motion::Lifetime] * 1000 - v[motion::Exit] - 200 - i * 490 : t - start;
            if (age < 0 || age >= v[motion::Lifetime] * 1000)
                continue;
            auto& row = sample.chatLines.emplace_back();
            row.text = messages[i];
            row.message = i + 1;
            row.pose = motion::Message(chat, float(age), section == 1, int(sample.chatLines.size()) - 1);
        }
        SceneWriter writer;
        AnimatedChat(sample, writer, 52.f + (v[motion::Bottom] - 60) * .75f);
        kit::Begin(builder, x, y, width, 56, "clip");
        for (auto& node : writer.Nodes())
            builder.Add(std::move(node));
        builder.End();
    }

    namespace {
        uint32_t BrightnessNinety(uint32_t rgb) {
            const float r = static_cast<float>((rgb >> 16) & 255) / 255.0f,
                        g = static_cast<float>((rgb >> 8) & 255) / 255.0f,
                        b = static_cast<float>(rgb & 255) / 255.0f;
            const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
            const float d = mx - mn;
            float h = 0.0f;
            if (d > 0.0f) {
                if (mx == r)
                    h = std::fmod((g - b) / d, 6.0f);
                else if (mx == g)
                    h = (b - r) / d + 2.0f;
                else
                    h = (r - g) / d + 4.0f;
                h /= 6.0f;
                if (h < 0.0f)
                    h += 1.0f;
            }
            const float sat = mx > 0.0f ? d / mx : 0.0f;
            const float v = 0.9f;
            const float c = v * sat;
            const float hp = h * 6.0f;
            const float x = c * (1.0f - std::fabs(std::fmod(hp, 2.0f) - 1.0f));
            float rr = 0, gg = 0, bb = 0;
            if (hp < 1) {
                rr = c;
                gg = x;
            } else if (hp < 2) {
                rr = x;
                gg = c;
            } else if (hp < 3) {
                gg = c;
                bb = x;
            } else if (hp < 4) {
                gg = x;
                bb = c;
            } else if (hp < 5) {
                rr = x;
                bb = c;
            } else {
                rr = c;
                bb = x;
            }
            const float m = v - c;
            const auto to8 = [&](float q) {
                return static_cast<uint32_t>(std::clamp(std::lround((q + m) * 255.0f), 0l, 255l));
            };
            return (to8(rr) << 16) | (to8(gg) << 8) | to8(bb);
        }

        void MobEffects(const HudState& s, const LNode& n, SceneWriter& w) {
            int beneficial = 0, harmful = 0;
            for (const HudEffect& e : s.effects) {
                EffectInfo info;
                if (!GetEffectInfo(e.id, info))
                    continue;
                const int slot = info.harmful ? harmful++ : beneficial++;
                const float x = n.ax + n.w - 25.0f * static_cast<float>(slot + 1);
                const float y = info.harmful ? 26.0f : 1.0f;
                ImageStyle bg;
                bg.u = e.ambient ? 24.0f : 0.0f;
                bg.v = 0.0f;
                bg.uw = 24.0f;
                bg.vh = 24.0f;
                w.Image(x, y, 24, 24, n.layer, "mcres:ui_hud_effect.png", bg);
                ImageStyle icon;
                w.Image(x + 3.0f, y + 3.0f, 18, 18, n.layer + 1,
                        std::string("mcres:effect_") + info.texture + ".png", icon);
            }
        }

        void LocatorBar(const HudState& s, const LNode& n, SceneWriter& w) {
            if (!s.locatorActive)
                return;
            const float x0 = n.ax + std::floor((n.w - 182.0f) / 2.0f);
            const float y0 = n.ay + n.h - 5.0f;
            ImageStyle bg;
            bg.hasNine = true;
            bg.nine[0] = 5;
            bg.nine[1] = 1;
            bg.nine[2] = 5;
            bg.nine[3] = 1;
            w.Image(x0, y0, 182, 5, n.layer, "textures/ui/locator_bg", bg);
            const float center = std::ceil((n.w - 9.0f) / 2.0f) + n.ax;
            for (const LocatorMarker& m : s.locator) {
                const LocatorDot place = LocatorDotOf(m);
                const float x = center + place.offset;
                ImageStyle dot;
                dot.r = static_cast<float>((m.color >> 16) & 255) / 255.0f;
                dot.g = static_cast<float>((m.color >> 8) & 255) / 255.0f;
                dot.b = static_cast<float>(m.color & 255) / 255.0f;
                w.Image(x, y0 - 2.0f, 9, 9, n.layer + 1,
                        "textures/ui/locator_bar_dot_" + std::to_string(place.icon), dot);
                if (m.pitch != 0) {
                    ImageStyle arrow;
                    w.Image(x + 1.0f, y0 + (m.pitch > 0 ? -6.0f : 6.0f), 7, 5, n.layer + 2,
                            m.pitch > 0 ? "textures/ui/locator_arrow_up" : "textures/ui/locator_arrow_down",
                            arrow);
                }
            }
        }
    }

    uint32_t LocatorColorFor(const std::array<uint8_t, 16>& id) {
        uint64_t msb = 0, lsb = 0;
        for (int i = 0; i < 8; i++)
            msb = (msb << 8) | id[static_cast<size_t>(i)];
        for (int i = 8; i < 16; i++)
            lsb = (lsb << 8) | id[static_cast<size_t>(i)];
        const uint64_t hilo = msb ^ lsb;
        const uint32_t hash = static_cast<uint32_t>(hilo >> 32) ^ static_cast<uint32_t>(hilo);
        return BrightnessNinety(hash & 0xFFFFFFu);
    }

    void RegisterHudRenderers(SceneEmitter& emitter, const HudState& state, const UiServices&) {
        emitter.SetHudState(&state);
        const HudState* s = &state;

        const auto Reg = [&emitter](const char* name, std::function<void(const LNode&, SceneWriter&)> draw) {
            emitter.Register(name, [name, draw = std::move(draw)](const LNode& n, SceneWriter& w) {
                float dx = 0, dy = 0, scale = 1.0f, alpha = 1.0f;
                if (!FilterHudElement(name, dx, dy, scale, alpha) || alpha <= 0.0f)
                    return;
                LNode& moved = const_cast<LNode&>(n);
                const auto drawMoved = [&](SceneWriter& out) {
                    out.TakeDrawn();
                    moved.x += dx;
                    moved.ax += dx;
                    moved.y += dy;
                    moved.ay += dy;
                    draw(moved, out);
                    moved.x -= dx;
                    moved.ax -= dx;
                    moved.y -= dy;
                    moved.ay -= dy;
                    return out.TakeDrawn();
                };
                SceneTransform transform{.scale = scale, .alpha = alpha};
                if (scale != 1.0f) {
                    SceneWriter measured;
                    const SceneBounds at = drawMoved(measured);
                    transform.x = (at.left + at.right) * 0.5f;
                    transform.y = (at.top + at.bottom) * 0.5f;
                }
                w.SetTransform(transform);
                RecordHudElementRect(name, drawMoved(w));
                w.SetTransform({});
            });
        };
        Reg("heart_renderer", [s](const LNode& n, SceneWriter& w) {
            if (s->Shows(HudElement::Health))
                Hearts(*s, n, w);
        });
        Reg("armor_renderer", [s](const LNode& n, SceneWriter& w) {
            Armor(*s, n, w);
        });
        Reg("hunger_renderer", [s](const LNode& n, SceneWriter& w) {
            if (s->Shows(HudElement::Hunger))
                Hunger(*s, n, w);
        });
        Reg("bubbles_renderer", [s](const LNode& n, SceneWriter& w) {
            if (s->Shows(HudElement::AirBubbles))
                Bubbles(*s, n, w);
        });
        Reg("hotbar_renderer", [s](const LNode& n, SceneWriter& w) {
            Hotbar(*s, n, w);
        });
        Reg("hotbar_slots_renderer", [s](const LNode& n, SceneWriter& w) {
            HotbarSlots(*s, n, w);
        });
        Reg("inventory_item_renderer", [s](const LNode& n, SceneWriter& w) {
            InventoryItem(*s, n, w);
        });
        Reg("hotbar_cooldown_renderer", [s](const LNode& n, SceneWriter& w) {
            HotbarCooldown(*s, n, w);
        });
        Reg("cooldown_renderer", [s](const LNode& n, SceneWriter& w) {
            HotbarCooldown(*s, n, w);
        });
        Reg("debug_renderer", [s](const LNode& n, SceneWriter& w) {
            Debug(*s, n, w);
        });
        Reg("chat_renderer", [s](const LNode& n, SceneWriter& w) {
            Chat(*s, n, w);
        });
        Reg("java_sidebar_renderer", [s](const LNode& n, SceneWriter& w) {
            JavaSidebar(*s, n, w);
        });
        Reg("subtitle_renderer", [s](const LNode& n, SceneWriter& w) {
            Subtitles(*s, n, w);
        });
        emitter.Register("fire_renderer", [](const LNode&, SceneWriter&) {});
        Reg("progress_bar_renderer", [s](const LNode& n, SceneWriter& w) {
            if (s->Shows(HudElement::ProgressBar))
                ProgressBar(*s, n, w);
        });
        Reg("locator_bar", [s](const LNode& n, SceneWriter& w) {
            if (s->Shows(HudElement::ProgressBar))
                LocatorBar(*s, n, w);
        });
        Reg("mob_effects_renderer", [s](const LNode& n, SceneWriter& w) {
            MobEffects(*s, n, w);
        });
        emitter.Register("hud_player_renderer", [](const LNode& n, SceneWriter&) {
            HudPlayerRect() = {n.ax, n.ay, n.w, n.h, true};
        });
        for (const char* name :
             {"horse_jump_renderer", "dash_renderer", "vignette_renderer", "camera_renderer",
              "horse_heart_renderer", "editor_gizmo_renderer", "editor_compass_renderer",
              "editor_volume_highlight_renderer", "progress_indicator_renderer"})
            emitter.Register(name, [](const LNode&, SceneWriter&) {});
    }

    namespace {
        HudElementFilter& ElementFilter() {
            static HudElementFilter filter;
            return filter;
        }
        std::atomic<uint64_t> gFilterVersion{0};
    }

    uint64_t HudFilterVersion() {
        return gFilterVersion.load();
    }
    void BumpHudFilter() {
        gFilterVersion++;
    }

    void SetHudElementFilter(HudElementFilter filter) {
        ElementFilter() = std::move(filter);
    }

    HudControlRect& HudPlayerRect() {
        static HudControlRect rect;
        return rect;
    }

    bool FilterHudElement(std::string_view renderer, float& dx, float& dy) {
        float scale = 1.0f, alpha = 1.0f;
        return FilterHudElement(renderer, dx, dy, scale, alpha);
    }

    bool FilterHudElement(std::string_view renderer, float& dx, float& dy, float& scale, float& alpha) {
        const HudElementFilter& f = ElementFilter();
        return !f || f(renderer, dx, dy, scale, alpha);
    }

    namespace {
        using ElementRects = std::map<std::string, SceneBounds, std::less<>>;
        ElementRects& DrawnElements() {
            static ElementRects drawn;
            return drawn;
        }
    }

    void ClearHudElementRects() {
        for (auto& [renderer, drawn] : DrawnElements())
            drawn = {};
    }

    void RecordHudElementRect(std::string_view renderer, const SceneBounds& drawn) {
        auto& elements = DrawnElements();
        const auto found = elements.find(renderer);
        (found != elements.end() ? found->second : elements[std::string(renderer)]).Add(drawn);
    }

    HudControlRect HudElementRect(std::string_view renderer) {
        const auto& elements = DrawnElements();
        const auto found = elements.find(renderer);
        if (found == elements.end() || found->second.Empty())
            return {};
        const SceneBounds& at = found->second;
        return {at.left, at.top, at.right - at.left, at.bottom - at.top, true};
    }
}
