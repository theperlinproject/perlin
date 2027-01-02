#include "client/features/mods/ModHudState.hpp"

#include "client/features/mods/ItemDetailRules.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/TextureAnimation.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/text/WrapFormattedText.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/UiBackend.hpp"
#include "client/ui/draw/Color.hpp"
#include "client/ui/draw/PlaceDraw.hpp"
#include "util/FileIo.hpp"
#include <perlin/host.hpp>

#include <filesystem>
#include <fstream>

namespace perlin {
    using abi::Op;
    using abi::Status;
    using mods::CallContext;
    using namespace mods::hud_logic;

    namespace {
        constexpr size_t kMaxRuns = 1024, kMaxRunText = 4096, kMaxIcons = 512, kMaxHosted = 32,
                         kMaxLooks = 64, kMaxFonts = 8, kMaxPackTextures = 48, kMaxCaptures = 4;
        constexpr uint64_t kMaxFontFile = 32u << 20;
        constexpr float kFar = 1e6f, kMaxBlur = 128.0f;
        constexpr int kMaxCaptureSide = 4096;
        constexpr int kNoWrap = 1 << 24;

        bool ValidLayer(const std::string& name) {
            return !name.empty() && name.size() <= 64;
        }

        bool Near(std::initializer_list<float> values) {
            return std::ranges::all_of(values, [](float v) {
                return std::isfinite(v) && std::abs(v) <= kFar;
            });
        }

        bool ValidRuns(const std::vector<abi::GameTextRun>& runs) {
            return runs.size() <= kMaxRuns && std::ranges::all_of(runs, [](const abi::GameTextRun& run) {
                       return run.text.size() <= kMaxRunText && !HasControl(run.text) &&
                              Near({run.x, run.y, run.scale, run.align}) && run.scale > 0 &&
                              run.scale <= 64 && run.align >= 0 && run.align <= 1 && run.font.size() <= 64;
                   });
        }

        uint32_t Rgba(uint32_t argb) {
            return argb << 8 | argb >> 24;
        }

        ui::HudItem IconItem(const abi::Item& item) {
            ui::HudItem out;
            out.name = mods::ItemId(item.name);
            if (out.name.empty() || item.count <= 0)
                return {};
            out.count = std::min(item.count, 9999);
            out.maxDamage = item.damage > 0 ? ServerBlocks::Instance().ItemRules(out.name).maxDurability : 0;
            out.aux = out.maxDamage > 0 ? std::min(item.damage, out.maxDamage) : item.aux;
            out.enchanted = item.enchanted || !item.enchants.empty();
            return out;
        }

        void AddText(ui::SceneBuilder& out, const std::string& text, float x, float y, float scale,
                     uint32_t argb, bool shadow) {
            ui::SceneNode n;
            n.kind = ui::SceneNode::Text;
            n.x = x;
            n.y = y;
            n.w = 8192;
            n.h = 9 * scale;
            n.family = shadow ? "minecraft-shadow" : "minecraft";
            n.size = 8 * scale;
            n.lineHeight = 9 * scale;
            n.color = ui::draw::HexRgba(Rgba(argb));
            n.runs = ui::ParseFormatRuns(text, n.color, static_cast<float>(argb >> 24) / 255.0f);
            out.Add(std::move(n));
        }

        void AddRun(ui::SceneBuilder& out, const abi::GameTextRun& run) {
            if (run.text.empty() || !(run.color >> 24))
                return;
            const auto& font = ui::McFont::Instance();
            float y = run.y;
            for (const std::string& line : ui::WrapFormattedText(font, run.text, kNoWrap)) {
                const float width = run.align > 0 ? font.Width(line) * run.scale : 0;
                if (!line.empty())
                    AddText(out, line, run.x - width * run.align, y, run.scale, run.color, run.shadow);
                y += 9 * run.scale;
            }
        }

        // An icon as a slot shows it. The lengths of a slot are those of 16 pixels.
        void AddIcon(ui::SceneBuilder& out, const abi::ItemIconRequest& icon, float cooldown) {
            const ui::HudItem item = IconItem(icon.item);
            if (item.Empty() || icon.size <= 0 || icon.alpha <= 0)
                return;
            const float unit = icon.size / 16.0f;
            const bool placed = icon.rotation != 0 || icon.alpha < 1;
            ui::SceneNode& box =
                ui::kit::Begin(out, 0, 0, icon.size, icon.size, placed ? "hud-view" : "", {}, "0");
            box.x = icon.x;
            box.y = icon.y;
            if (placed)
                box.key = std::string(ui::kPlacedView) + std::to_string(icon.rotation) + ":" +
                          std::to_string(icon.alpha);
            ui::SceneNode& node = ui::kit::Item(out, 0, 0, icon.size, icon.size, item.Key(), "1");
            node.w = node.h = icon.size;
            if (item.enchanted)
                node.glint = "1";
            const auto rect = [&](float x, float y, float w, float h, uint32_t rgba, const char* z) {
                ui::SceneNode& part = ui::kit::Rect(out, 0, 0, 1, 1, ui::draw::HexRgba(rgba), z);
                part.x = x * unit;
                part.y = y * unit;
                part.w = w * unit;
                part.h = h * unit;
            };
            if (icon.durability && item.maxDamage > 0 && item.aux > 0) {
                const DurabilityBar bar = DurabilityOf(item.aux, item.maxDamage);
                rect(2, 13, 13, 2, 0x000000FF, "2");
                if (bar.width > 0)
                    rect(2, 13, bar.width, 1, bar.rgba, "3");
            }
            if (cooldown > 0)
                rect(0, 16 * (1 - cooldown), 16, 16 * cooldown, 0xFFFFFF94, "4");
            if (icon.count && item.count > 1) {
                const std::string count = std::to_string(item.count);
                const float width = ui::McFont::Instance().Width(count) * unit;
                ui::kit::Begin(out, 0, 0, icon.size, icon.size, "", {}, "5");
                AddText(out, count, 17 * unit - width, 9 * unit, unit, 0xFFFFFFFF, true);
                out.End();
            }
            out.End();
        }

        struct PackPicture {
            int width = 0, height = 0, frames = 1;
            std::vector<uint8_t> rgba;
        };

        // Animated pictures become one column of frames.
        bool LoadPackPicture(const std::string& path, PackPicture& out) {
            Texture image;
            if (!ui::UiAssets::Instance().Image(path, image) || image.width <= 0 || image.height <= 0)
                return false;
            out.width = image.width;
            out.height = image.height;
            if (!image.frames && image.animation)
                image.frames = TextureFrames::FromSheet(image);
            if (image.frames && !image.frames->pixels.empty()) {
                out.width = image.frames->animation->width;
                out.height = image.frames->animation->height * static_cast<int>(image.frames->pixels.size());
                out.frames = static_cast<int>(image.frames->pixels.size());
                for (const auto& frame : image.frames->pixels)
                    out.rgba.insert(out.rgba.end(), frame.begin(), frame.end());
            } else {
                out.rgba.assign(image.pixels.begin(), image.pixels.end());
                out.frames = SheetFrames(path, image.width, image.height);
            }
            return out.rgba.size() == static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 4;
        }

        UiEffect::Kind BlendKind(abi::LayerBlend blend) {
            using Kind = UiEffect::Kind;
            switch (blend) {
            case abi::LayerBlend::Alpha:
                return Kind::Alpha;
            case abi::LayerBlend::Add:
                return Kind::Add;
            case abi::LayerBlend::Invert:
                return Kind::Invert;
            case abi::LayerBlend::Multiply:
                return Kind::Multiply;
            case abi::LayerBlend::Screen:
                return Kind::Screen;
            case abi::LayerBlend::Difference:
                return Kind::Difference;
            case abi::LayerBlend::Replace:
                return Kind::Replace;
            }
            return Kind::Alpha;
        }
    }

    // Under the mutex. The copy lets calls measure text while the client draws with its own font.
    const ui::McFont& ModHost::ModHudState::TextFont() {
        if (!textFont) {
            const auto& now = ui::McFont::Instance();
            textFontRevision = now.Revision();
            textFont = std::make_shared<ui::McFont>(now);
        }
        return *textFont;
    }

    ModHost::ModHudState::Font* ModHost::ModHudState::FindFont(const std::string& plugin,
                                                               const std::string& name) {
        const auto mine = fonts.find(plugin);
        if (mine == fonts.end())
            return nullptr;
        const auto found = mine->second.find(name);
        return found == mine->second.end() ? nullptr : &found->second;
    }

    // Copies changed glyph pages to the gfx textures of the plugin.
    void ModHost::ModHudState::ShareFont(ModHost& host, const std::string& plugin, const std::string& name) {
        struct Copy {
            size_t page = 0;
            uint32_t texture = 0, version = 0;
            std::vector<uint8_t> rgba;
        };
        std::vector<Copy> copies;
        {
            std::lock_guard lock(mutex);
            Font* font = FindFont(plugin, name);
            if (!font)
                return;
            const auto& pages = font->font->Pages();
            font->pages.resize(std::max(font->pages.size(), pages.size()));
            for (size_t i = 0; i < pages.size(); ++i)
                if (font->pages[i].version != pages[i].version || font->pages[i].serial != font->serial)
                    copies.push_back({i, font->pages[i].texture, pages[i].version, pages[i].rgba});
        }
        constexpr int side = mods::PluginFont::kPageSide;
        for (Copy& copy : copies)
            copy.texture = host.deps.manager.ShareGfxTexture(plugin, copy.texture, side, side, true,
                                                             std::move(copy.rgba));
        std::lock_guard lock(mutex);
        if (Font* font = FindFont(plugin, name))
            for (const Copy& copy : copies)
                if (copy.page < font->pages.size())
                    font->pages[copy.page] = {copy.texture, copy.version, font->serial};
    }

    void ModHost::ModHudState::SetupLayers(ModHost& host) {
        auto& scope = host.scope;
        auto& manager = host.deps.manager;

        const auto change = [this, &manager](const CallContext& ctx, const std::string& layer,
                                             const auto& edit) -> Status {
            if (!ValidLayer(layer))
                return Status::BadArguments;
            const bool known = manager.HasLayer(ctx.plugin, layer);
            const std::string key = ctx.plugin + "/" + layer;
            std::lock_guard lock(mutex);
            if (!known && !texts2d.contains(key) && !icons2d.contains(key))
                return Status::NotFound;
            const auto found = looks.find(key);
            if (found == looks.end() && std::ranges::count_if(looks, [&](const auto& entry) {
                                            return entry.first.starts_with(ctx.plugin + "/");
                                        }) >= static_cast<long>(kMaxLooks))
                return Status::Failed;
            ui::draw::LayerLook next = found == looks.end() ? ui::draw::LayerLook{} : found->second;
            edit(next);
            if (next.Plain())
                looks.erase(key);
            else
                looks[key] = std::move(next);
            looksChanged = true;
            return Status::Ok;
        };

        scope.Handle<Op::LayerBlendSet>([change](CallContext& ctx, const abi::LayerBlendSetRequest& r) {
            if (r.blend > abi::LayerBlend::Replace)
                return Status::BadArguments;
            return change(ctx, r.layer, [&](ui::draw::LayerLook& look) {
                look.blend = BlendKind(r.blend);
            });
        });

        scope.Handle<Op::LayerClipSet>([change](CallContext& ctx, const abi::LayerClipSetRequest& r) {
            if (!Near({r.x, r.y, r.width, r.height, r.radius}) || r.width < 0 || r.height < 0 || r.radius < 0)
                return Status::BadArguments;
            return change(ctx, r.layer, [&](ui::draw::LayerLook& look) {
                look.clipped = r.width > 0;
                look.clip =
                    look.clipped ? ui::draw::Box{r.x, r.y, r.x + r.width, r.y + r.height} : ui::draw::Box{};
                look.corner = look.clipped ? r.radius : 0;
            });
        });

        scope.Handle<Op::LayerTransformSet>(
            [change](CallContext& ctx, const abi::LayerTransformSetRequest& r) {
                const auto& m = r.matrix;
                if ((!m.empty() && m.size() != 6) || !std::isfinite(r.alpha) || r.alpha < 0 || r.alpha > 1 ||
                    !std::ranges::all_of(m, [](float v) {
                        return std::isfinite(v) && std::abs(v) <= kFar;
                    }))
                    return Status::BadArguments;
                return change(ctx, r.layer, [&](ui::draw::LayerLook& look) {
                    look.transform =
                        m.empty() ? ui::draw::Affine{} : ui::draw::Affine{m[0], m[1], m[2], m[3], m[4], m[5]};
                    look.alpha = r.alpha;
                });
            });

        scope.Handle<Op::LayerBlurSet>([change](CallContext& ctx, const abi::LayerBlurSetRequest& r) {
            constexpr size_t kMaxRegions = 64;
            if (r.regions.size() > kMaxRegions)
                return Status::BadArguments;
            std::vector<ui::draw::LayerBlur> blur;
            for (const abi::BlurRegion& at : r.regions) {
                if (!Near(
                        {at.x, at.y, at.width, at.height, at.radius, at.strength, at.saturation, at.alpha}) ||
                    at.width <= 0 || at.height <= 0 || at.radius < 0 || at.strength < 0 ||
                    at.strength > kMaxBlur || at.saturation < 0 || at.saturation > 8 || at.alpha < 0 ||
                    at.alpha > 1)
                    return Status::BadArguments;
                blur.push_back({{at.x, at.y, at.x + at.width, at.y + at.height},
                                at.radius,
                                at.strength,
                                at.tint,
                                at.saturation,
                                at.alpha});
            }
            return change(ctx, r.layer, [&](ui::draw::LayerLook& look) {
                look.blur = std::move(blur);
            });
        });

        // Keeps a list of a plugin until the next one with the same name. An empty list removes it.
        const auto keep = [this](const CallContext& ctx, auto& kept, const std::string& layer, int32_t z,
                                 HostedLayer next, bool empty, std::vector<uint8_t> wire) {
            const std::string key = ctx.plugin + "/" + layer;
            std::lock_guard lock(mutex);
            const auto found = kept.find(key);
            if (empty) {
                if (found != kept.end()) {
                    kept.erase(found);
                    ++hostedRevision;
                }
                return Status::Ok;
            }
            if (found != kept.end() && found->second->z == z && found->second->wire == wire)
                return Status::Ok;
            if (found == kept.end() && std::ranges::count_if(kept, [&](const auto& entry) {
                                           return entry.second->plugin == ctx.plugin;
                                       }) >= static_cast<long>(kMaxHosted))
                return Status::Failed;
            next.plugin = ctx.plugin;
            next.key = key;
            next.z = z;
            next.wire = std::move(wire);
            next.version = ++hostedRevision;
            kept[key] = std::make_shared<const HostedLayer>(std::move(next));
            return Status::Ok;
        };
        const auto wireOf = [](const auto& list) {
            abi::Writer w;
            w.write(list);
            return std::vector<uint8_t>(w.Data(), w.Data() + w.Size());
        };

        scope.Handle<Op::GameTextDraw>(
            [this, &host, keep, wireOf](CallContext& ctx, const abi::GameTextDrawRequest& r) {
                if (!ValidLayer(r.layer) || !ValidRuns(r.runs))
                    return Status::BadArguments;
                std::set<std::string> used;
                {
                    std::lock_guard lock(mutex);
                    const auto mine = fonts.find(ctx.plugin);
                    for (const abi::GameTextRun& run : r.runs) {
                        if (run.font.empty())
                            continue;
                        if (mine == fonts.end() || !mine->second.contains(run.font))
                            return Status::NotFound;
                        // Glyphs reach the texture before the frame that draws them.
                        mine->second.at(run.font).font->Width(run.text);
                        used.insert(run.font);
                    }
                }
                for (const std::string& font : used)
                    ShareFont(host, ctx.plugin, font);
                HostedLayer layer;
                layer.runs = r.runs;
                return keep(ctx, texts2d, r.layer, r.z, std::move(layer), r.runs.empty(), wireOf(r.runs));
            });

        scope.Handle<Op::ItemIconsDraw>(
            [this, keep, wireOf](CallContext& ctx, const abi::ItemIconsDrawRequest& r) {
                if (!ValidLayer(r.layer) || r.icons.size() > kMaxIcons)
                    return Status::BadArguments;
                for (const abi::ItemIconRequest& icon : r.icons)
                    if (!Near({icon.x, icon.y, icon.size, icon.rotation, icon.alpha}) || icon.size <= 0 ||
                        icon.size > 1024 || icon.alpha < 0 || icon.alpha > 1 || icon.item.name.size() > 256)
                        return Status::BadArguments;
                HostedLayer layer;
                layer.icons = r.icons;
                return keep(ctx, icons2d, r.layer, r.z, std::move(layer), r.icons.empty(), wireOf(r.icons));
            });

        scope.Handle<Op::GameTextMeasure>(
            [this](CallContext& ctx,
                   const abi::GameTextMeasureRequest& r) -> abi::host::Result<abi::GameTextMeasureResponse> {
                if (!ValidRuns(r.runs) || !Near({r.wrapWidth}) || r.wrapWidth < 0)
                    return std::unexpected(Status::BadArguments);
                abi::GameTextMeasureResponse out;
                std::lock_guard lock(mutex);
                for (const abi::GameTextRun& run : r.runs) {
                    const float wrap = r.wrapWidth > 0 ? r.wrapWidth / run.scale : 0;
                    if (run.font.empty()) {
                        const auto& font = TextFont();
                        const int limit = wrap > 0 ? std::max(1, static_cast<int>(wrap)) : kNoWrap;
                        const auto lines = ui::WrapFormattedText(font, run.text, limit);
                        float width = 0;
                        for (const std::string& line : lines)
                            width = std::max(width, font.Width(line));
                        out.sizes.emplace_back(width * run.scale,
                                               9 * run.scale * static_cast<float>(lines.size()));
                        continue;
                    }
                    const auto mine = fonts.find(ctx.plugin);
                    if (mine == fonts.end() || !mine->second.contains(run.font))
                        return std::unexpected(Status::NotFound);
                    auto& font = *mine->second.at(run.font).font;
                    const auto width = [&font](std::string_view text) {
                        return font.Width(text);
                    };
                    const auto size = MeasurePlain(ui::StripFormatCodes(run.text), wrap, width);
                    out.sizes.emplace_back(size.first * run.scale,
                                           font.LineHeight() * run.scale * static_cast<float>(size.second));
                }
                return out;
            });

        scope.Handle<Op::FontLoad>([this, &host](CallContext& ctx, const abi::FontLoadRequest& r) {
            if (r.name.empty() || r.name.size() > 64 || !std::isfinite(r.size) || r.size < 4 ||
                r.size > 256 || !StoragePath(r.path))
                return Status::BadArguments;
            const auto path = std::filesystem::path(ctx.storageRoot) / r.path;
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path, ec))
                return Status::NotFound;
            const auto bytes = std::filesystem::file_size(path, ec);
            if (ec || bytes > kMaxFontFile)
                return Status::BadArguments;
            std::ifstream in(path, std::ios::binary);
            std::vector<uint8_t> data;
            file::ReadRest(in, data);
            auto font = mods::PluginFont::Load(std::move(data), r.size);
            if (!font)
                return Status::BadArguments;
            {
                std::lock_guard lock(mutex);
                auto& mine = fonts[ctx.plugin];
                if (!mine.contains(r.name) && mine.size() >= kMaxFonts)
                    return Status::Failed;
                Font& entry = mine[r.name];
                entry.font = std::move(font);
                entry.serial = ++fontSerial;
            }
            // Kept text of this font shows the new one.
            std::vector<std::string> texts;
            {
                std::lock_guard lock(mutex);
                for (const auto& [key, layer] : texts2d)
                    if (layer->plugin == ctx.plugin)
                        for (const abi::GameTextRun& run : layer->runs)
                            if (run.font == r.name)
                                fonts[ctx.plugin][r.name].font->Width(run.text);
            }
            ShareFont(host, ctx.plugin, r.name);
            return Status::Ok;
        });

        scope.Handle<Op::FontGlyphsGet>([this, &host](CallContext& ctx, const abi::FontGlyphsGetRequest& r)
                                            -> abi::host::Result<abi::FontGlyphsGetResponse> {
            if (r.text.size() > kMaxRunText || r.font.size() > 64)
                return std::unexpected(Status::BadArguments);
            std::vector<uint32_t> wanted;
            size_t at = 0;
            uint32_t codepoint = 0;
            while (ui::McFont::Next(r.text, at, codepoint))
                if (std::ranges::find(wanted, codepoint) == wanted.end())
                    wanted.push_back(codepoint);
            abi::FontGlyphsGetResponse out;
            if (!r.font.empty()) {
                {
                    std::lock_guard lock(mutex);
                    const auto mine = fonts.find(ctx.plugin);
                    if (mine == fonts.end() || !mine->second.contains(r.font))
                        return std::unexpected(Status::NotFound);
                    for (const uint32_t c : wanted)
                        mine->second.at(r.font).font->Get(c);
                }
                ShareFont(host, ctx.plugin, r.font);
                std::lock_guard lock(mutex);
                const auto mine = fonts.find(ctx.plugin);
                if (mine == fonts.end() || !mine->second.contains(r.font))
                    return std::unexpected(Status::NotFound);
                Font& font = mine->second.at(r.font);
                out.lineHeight = font.font->LineHeight();
                for (const uint32_t c : wanted) {
                    const auto& g = font.font->Get(c);
                    const uint32_t page = g.page < 0 ? 0 : font.pages[static_cast<size_t>(g.page)].texture;
                    out.glyphs.push_back(
                        {c, g.u0, g.v0, g.u1, g.v1, g.width, g.height, g.left, g.top, g.advance, page});
                }
                return out;
            }
            // The game font keeps all glyphs in one picture.
            std::vector<uint8_t> atlas;
            int width = 0, height = 0;
            uint32_t texture = 0, version = 0;
            {
                std::lock_guard lock(mutex);
                const auto& font = TextFont();
                for (const uint32_t c : wanted)
                    font.Get(c);
                GameFont& mine = gameFonts[ctx.plugin];
                texture = mine.texture;
                version = font.Version();
                if (!texture || mine.version != version || mine.revision != textFontRevision) {
                    atlas = font.Atlas();
                    width = font.AtlasWidth();
                    height = font.AtlasHeight();
                }
                mine.revision = textFontRevision;
                out.lineHeight = 9;
                for (const uint32_t c : wanted) {
                    const auto g = font.Get(c);
                    const bool drawn = g.width > 0 && g.height > 0;
                    out.glyphs.push_back({c, g.u0, g.v0, g.u1, g.v1, g.width, g.height, g.left, g.top,
                                          font.Advance(c), drawn ? 1u : 0u});
                }
            }
            if (!atlas.empty()) {
                auto& manager = host.deps.manager;
                uint32_t next = manager.ShareGfxTexture(ctx.plugin, texture, width, height, false, atlas);
                if (!next && texture)
                    next = manager.ShareGfxTexture(ctx.plugin, 0, width, height, false, std::move(atlas));
                if (!next)
                    return std::unexpected(Status::Failed);
                texture = next;
                std::lock_guard lock(mutex);
                gameFonts[ctx.plugin].texture = texture;
                gameFonts[ctx.plugin].version = version;
            }
            for (abi::FontGlyph& glyph : out.glyphs)
                glyph.page = glyph.page ? texture : 0;
            return out;
        });

        scope.Handle<Op::PackTextureUse>([this, &host](CallContext& ctx, const abi::PackTextureUseRequest& r)
                                             -> abi::host::Result<abi::PackTextureUseResponse> {
            if (!StoragePath(r.path))
                return std::unexpected(Status::BadArguments);
            {
                std::lock_guard lock(mutex);
                const auto mine = packTextures.find(ctx.plugin);
                if (mine != packTextures.end()) {
                    if (const auto known = mine->second.find(r.path); known != mine->second.end())
                        return known->second.answer;
                    if (mine->second.size() >= kMaxPackTextures)
                        return std::unexpected(Status::Failed);
                }
            }
            PackPicture picture;
            if (!LoadPackPicture(r.path, picture))
                return std::unexpected(Status::NotFound);
            PackTexture next;
            next.digest = Digest(picture.rgba);
            next.answer = {0, picture.width, picture.height, picture.frames};
            next.answer.texture = host.deps.manager.ShareGfxTexture(
                ctx.plugin, 0, picture.width, picture.height, false, std::move(picture.rgba));
            if (!next.answer.texture)
                return std::unexpected(Status::Failed);
            std::lock_guard lock(mutex);
            packTextures[ctx.plugin][r.path] = next;
            return next.answer;
        });

        scope.Handle<Op::FrameCapture>([this, &host](CallContext& ctx, const abi::FrameCaptureRequest& r) {
            const bool full = r.width == 0 && r.height == 0;
            if (r.stage < 0 || r.stage > 2 ||
                (!full &&
                 (r.width <= 0 || r.height <= 0 || r.width > kMaxCaptureSide || r.height > kMaxCaptureSide)))
                return Status::BadArguments;
            if (!host.deps.renderer)
                return Status::Unavailable;
            uint64_t ticket = 0;
            {
                std::lock_guard lock(mutex);
                if (std::ranges::count_if(captures, [&](const auto& entry) {
                        return entry.second == ctx.plugin;
                    }) >= static_cast<long>(kMaxCaptures))
                    return Status::Failed;
                ticket = ++captureSerial;
                captures[ticket] = ctx.plugin;
            }
            auto sink = [area = std::weak_ptr(host.hudArea), &host, ticket,
                         r](uint32_t w, uint32_t h, uint32_t pitch, const uint8_t* bgra, bool flipY) {
                const auto self = area.lock();
                if (!self)
                    return;
                abi::EventFrameCaptured event;
                event.id = r.id;
                event.width = r.width ? r.width : static_cast<int32_t>(w);
                event.height = r.height ? r.height : static_cast<int32_t>(h);
                event.rgba = ScaleCapture(bgra, pitch, static_cast<int>(w), static_cast<int>(h), flipY,
                                          event.width, event.height);
                host.scope.PostMain([self, &host, ticket, event = std::move(event)] {
                    std::string plugin;
                    {
                        std::lock_guard lock(self->mutex);
                        const auto found = self->captures.extract(ticket);
                        if (!found)
                            return;
                        plugin = found.mapped();
                    }
                    host.deps.manager.DispatchTo(plugin, abi::Event::FrameCaptured,
                                                 abi::host::Encode<abi::Event::FrameCaptured>(event));
                });
            };
            if (r.stage == 2)
                host.deps.renderer->RequestFrameCapture(std::move(sink));
            else
                host.deps.renderer->RequestStageCapture(std::move(sink), r.stage == 1);
            return Status::Ok;
        });
    }

    void ModHost::ModHudState::PumpLayers(ModHost& host) {
        overlay = nullptr; // set again by the frame that draws
        {
            std::lock_guard lock(mutex);
            if (textFont && textFontRevision != ui::McFont::Instance().Revision())
                textFont.reset();
        }
        auto& assets = ui::UiAssets::Instance();
        const uint64_t generation =
            uint64_t{ui::UiAssets::RootGeneration().load()} << 32 | assets.Generation();
        if (generation == packGeneration)
            return;
        packGeneration = generation;
        std::vector<std::pair<std::string, std::string>> known;
        {
            std::lock_guard lock(mutex);
            for (const auto& [plugin, mine] : packTextures)
                for (const auto& [path, texture] : mine)
                    known.emplace_back(plugin, path);
        }
        for (const auto& [plugin, path] : known) {
            PackPicture picture;
            if (!LoadPackPicture(path, picture))
                continue;
            const uint64_t digest = Digest(picture.rgba);
            abi::PackTextureUseResponse answer;
            {
                std::lock_guard lock(mutex);
                const auto mine = packTextures.find(plugin);
                if (mine == packTextures.end() || !mine->second.contains(path) ||
                    mine->second[path].digest == digest)
                    continue;
                answer = mine->second[path].answer;
            }
            answer.width = picture.width;
            answer.height = picture.height;
            answer.frames = picture.frames;
            const bool shared =
                host.deps.manager.ShareGfxTexture(plugin, answer.texture, picture.width, picture.height,
                                                  false, std::move(picture.rgba)) != 0;
            std::lock_guard lock(mutex);
            const auto mine = packTextures.find(plugin);
            if (mine == packTextures.end())
                continue;
            if (shared)
                mine->second[path] = {digest, answer};
            else
                mine->second.erase(path); // the plugin destroyed the texture
        }
    }

    void ModHost::ModHudState::DropLayers(const std::string& plugin) {
        std::lock_guard lock(mutex);
        const auto mine = [&](const auto& entry) {
            return entry.first.starts_with(plugin + "/");
        };
        std::erase_if(texts2d, mine);
        std::erase_if(icons2d, mine);
        std::erase_if(looks, mine);
        fonts.erase(plugin);
        gameFonts.erase(plugin);
        packTextures.erase(plugin);
        std::erase_if(captures, [&](const auto& entry) {
            return entry.second == plugin;
        });
        ++hostedRevision;
        looksChanged = true;
    }

    // True when another set of layers has a look, so that the ui layers need new boxes.
    bool ModHost::ModHudState::PublishLooks() {
        std::shared_ptr<ui::draw::LayerLooks> next;
        {
            std::lock_guard lock(mutex);
            if (!looksChanged)
                return false;
            looksChanged = false;
            if (!looks.empty())
                next = std::make_shared<ui::draw::LayerLooks>(looks);
        }
        std::set<std::string> names;
        if (next)
            for (const auto& [name, look] : *next)
                names.insert(name);
        ui::draw::SetLayerLooks(std::move(next));
        const bool other = names != lookNames;
        lookNames = std::move(names);
        return other;
    }

    void ModHost::ModHudState::RefreshHosted() {
        std::set<std::string> ids;
        {
            std::lock_guard lock(mutex);
            if (!overlay || hostedSeen == hostedRevision)
                return;
            hostedSeen = hostedRevision;
            hosted.clear();
            for (const auto* kept : {&icons2d, &texts2d})
                for (const auto& [key, layer] : *kept) {
                    hosted.push_back({(kept == &icons2d ? "icons:" : "text:") + key, layer});
                    ids.insert(hosted.back().id);
                }
        }
        std::ranges::stable_sort(hosted, {}, [](const Hosted& entry) {
            return entry.layer->z;
        });
        for (const std::string& id : hostedIds)
            if (!ids.contains(id))
                overlay->DropHosted(id);
        hostedIds = std::move(ids);
    }

    void ModHost::ModHudState::DrawHosted(ModHost& host, size_t& at, int64_t below, bool hudBand) {
        if (!overlay)
            return;
        const UiLayer band = hudBand ? UiLayer::Gui : UiLayer::Top;
        for (; at < hosted.size() && hosted[at].layer->z < below; ++at) {
            const HostedLayer& layer = *hosted[at].layer;
            if (hudBand != (layer.z < abi::kGfxScreenZ))
                continue;
            uint64_t version = layer.version;
            std::vector<float> cooldowns(layer.icons.size());
            if (host.modLive)
                for (size_t i = 0; i < layer.icons.size(); ++i)
                    if (layer.icons[i].cooldown) {
                        constexpr float kSteps = 64;
                        const float left =
                            host.modLive->Cooldowns().Progress(mods::ItemId(layer.icons[i].item.name));
                        cooldowns[i] = std::ceil(std::clamp(left, 0.0f, 1.0f) * kSteps) / kSteps;
                        version = version * 1099511628211u + static_cast<uint64_t>(cooldowns[i] * kSteps);
                    }
            overlay->DrawHosted(
                hosted[at].id, layer.key, version,
                [&](ui::SceneBuilder& out) {
                    for (size_t i = 0; i < layer.icons.size(); ++i)
                        AddIcon(out, layer.icons[i], cooldowns[i]);
                    for (const abi::GameTextRun& run : layer.runs)
                        if (run.font.empty())
                            AddRun(out, run);
                },
                band);
            DrawFontRuns(host, layer, ui::draw::FindLayerLook(layer.key), band);
        }
    }

    void ModHost::ModHudState::DrawFontRuns(ModHost& host, const HostedLayer& layer,
                                            const ui::draw::LayerLook* look, UiLayer band) {
        if (std::ranges::all_of(layer.runs, [](const abi::GameTextRun& run) {
                return run.font.empty();
            }))
            return;
        const float unit = overlay->Unit();
        std::map<uint32_t, std::pair<std::vector<UiVertex>, std::vector<uint32_t>>> meshes; // by texture
        {
            std::lock_guard lock(mutex);
            const auto mine = fonts.find(layer.plugin);
            if (mine == fonts.end())
                return;
            for (const abi::GameTextRun& run : layer.runs) {
                if (run.font.empty() || !mine->second.contains(run.font))
                    continue;
                Font& font = mine->second.at(run.font);
                const auto quads = [&](float dx, bool shadow) {
                    for (const auto& piece : LayPlain(ui::ParseFormatCodes(run.text, true), run.align,
                                                      [&](std::string_view text) {
                                                          return font.font->Width(text);
                                                      })) {
                        float pen = piece.x;
                        size_t next = 0;
                        uint32_t codepoint = 0;
                        const uint32_t rgb = piece.color ? *piece.color : run.color & 0xFFFFFF;
                        const uint32_t shown = shadow ? rgb >> 2 & 0x3F3F3F : rgb;
                        const uint32_t abgr = (run.color & 0xFF000000u) | (shown & 0xFF00u) |
                                              (shown >> 16 & 0xFFu) | (shown & 0xFFu) << 16;
                        while (ui::McFont::Next(piece.text, next, codepoint)) {
                            const auto& glyph = font.font->Get(codepoint);
                            const float left = pen + glyph.left,
                                        top = static_cast<float>(piece.line) * font.font->LineHeight() +
                                              glyph.top;
                            pen += glyph.advance;
                            if (glyph.page < 0 || static_cast<size_t>(glyph.page) >= font.pages.size())
                                continue;
                            auto& [vertices, indices] =
                                meshes[font.pages[static_cast<size_t>(glyph.page)].texture];
                            const auto first = static_cast<uint32_t>(vertices.size());
                            const float x0 = (run.x + dx + left * run.scale) * unit,
                                        y0 = (run.y + dx + top * run.scale) * unit;
                            const float x1 = x0 + glyph.width * run.scale * unit,
                                        y1 = y0 + glyph.height * run.scale * unit;
                            vertices.push_back({x0, y0, 0, abgr, glyph.u0, glyph.v0});
                            vertices.push_back({x1, y0, 0, abgr, glyph.u1, glyph.v0});
                            vertices.push_back({x1, y1, 0, abgr, glyph.u1, glyph.v1});
                            vertices.push_back({x0, y1, 0, abgr, glyph.u0, glyph.v1});
                            for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                                indices.push_back(first + i);
                        }
                    }
                };
                if (run.shadow)
                    quads(run.scale, true);
                quads(0, false);
            }
        }
        auto& renderer = *host.deps.renderer;
        for (const auto& [texture, mesh] : meshes) {
            const auto found = host.modGfxTextures.find(layer.plugin + "/" + std::to_string(texture));
            if (!texture || found == host.modGfxTextures.end() || !found->second.gpu)
                continue;
            UiDraw draw;
            draw.mesh =
                renderer.UiCreateFrameMesh(mesh.first.data(), static_cast<uint32_t>(mesh.first.size()),
                                           mesh.second.data(), static_cast<uint32_t>(mesh.second.size()));
            if (!draw.mesh)
                continue;
            draw.texture = found->second.gpu;
            draw.premultiplied = false;
            draw.blend = 1;
            UiEffect effect;
            if (look)
                ui::draw::PaintLayer(draw, effect, *look, unit);
            renderer.UiSubmit(band, draw);
        }
    }
}
