#include "client/ui/WidgetOverrides.hpp"
#include "client/systems/resources/TextureAnimation.hpp"
#include "client/ui/UiBackend.hpp"
#include "client/ui/OverlayTransition.hpp"

#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/resources/AssetJobs.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/resources/PlayerHeadTextures.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/sprites/Glint.hpp"
#include "client/systems/sprites/ClientBadge.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/ui/ItemTooltip.hpp"
#include "client/ui/SceneKit.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/UiSprite.hpp"
#include "client/ui/WindowPaint.hpp"
#include "client/ui/draw/LayerLook.hpp"
#include "client/ui/draw/PlaceDraw.hpp"
#include "client/ui/draw/SceneView.hpp"
#include "client/ui/draw/Text.hpp"
#include "client/ui/draw/NotificationCard.hpp"
#include "util/Rgba.hpp"
#include "client/ui/draw/MeshLifetime.hpp"
#include "util/Log.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "util/Resources.hpp"

#include <charconv>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace perlin::ui {
    namespace {
        UiBackend::ImageSource gImageSource;

        void Premultiply(Texture& t) {
            rgba::PremultiplyPixels(t.pixels.data(), t.pixels.data(), t.pixels.size() / 4);
        }

    }

    struct UiBackend::Impl : draw::TextureSource {
        RenderContext* renderer = nullptr;
        UiAssets& uiAssets = UiAssets::Instance();
        int guiW = 0, guiH = 0, scale = 1;
        float unit = 1; // framebuffer pixels per GUI unit, at most the scale
        draw::Edges edges;
        struct Doc {
            SceneDoc document;
            std::unique_ptr<Scene> unmodified;
            draw::Rendered rendered;
            std::optional<std::vector<ModelPreview>> previews;
            draw::HoverSet hover;
            bool dirty = true;
            bool upload = false;
            bool hitValid = false;
            float hitX = 0, hitY = 0;
            int hitIndex = -1;
            std::chrono::steady_clock::time_point pressUntil{};
            bool hoverValid = false;
            float hoverX = 0, hoverY = 0;
            int renderW = -1, renderH = -1, renderScale = -1;
            std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
            std::string layer; // of a plugin, with its band
            UiLayer band = UiLayer::Gui;
        };
        struct Hosted {
            Doc doc;
            uint64_t version = 0;
        };
        std::map<std::string, Hosted> hosted;
        void ClearHosted() {
            for (auto& [key, entry] : hosted)
                DestroyMeshes(entry.doc);
            hosted.clear();
        }
        struct Slot {
            std::unique_ptr<Doc> current;
        };
        Slot slots[kUiDrawSlots.size()];
        struct Card {
            Doc doc;
            draw::CardSize size{};
            uint64_t serial = 0;
            bool java = false, titleFooter = false, menuCard = false;
        };
        std::unique_ptr<Card> notification;
        void ClearNotification() {
            if (notification) {
                DestroyMeshes(notification->doc);
                notification.reset();
            }
        }
        struct PackTooltip {
            Doc doc;
            std::string text;
            int x = 0, y = 0;
        };
        std::unique_ptr<PackTooltip> packTooltip;
        void ClearPackTooltip() {
            if (packTooltip) {
                DestroyMeshes(packTooltip->doc);
                packTooltip.reset();
            }
        }
        ExitVisualLifetime exitLifetime;
        bool screenFades = false;
        // The layer on its way out is a closed screen, not a form with its own closing animation.
        bool exitFades = false;
        motion::Panels panels = motion::Settings{}.AllPanels();
        motion::Transition transition;
        motion::Pose displayed{}, pixels{};
        static int PanelIndex(Theme theme) {
            if (theme == Theme::Pause || theme == Theme::EmoteWheel)
                return theme == Theme::Pause ? 4 : 5;
            return theme == Theme::Inventory  ? 0
                   : theme == Theme::Creative ? 1
                   : theme == Theme::Chest    ? 2
                                              : 3;
        }
        static Theme MotionTheme(const Scene& scene) {
            return scene.motionTheme == Theme::None ? scene.theme : scene.motionTheme;
        }
        static int PanelIndex(const Scene& scene) {
            return PanelIndex(MotionTheme(scene));
        }
        bool Fading(int slot) const {
            const auto& doc = slots[slot].current;
            // A transition of a plugin takes the place of the panel's own one.
            return !travel.Set() && screenFades && doc && ScreenFades(MotionTheme(doc->document.scene)) &&
                   panels[PanelIndex(doc->document.scene)].enabled &&
                   (slot == kSlotOverlay || (slot == kSlotExit && exitFades));
        }
        ScreenPlace screenPlace;
        ScreenTravel travel;
        std::unique_ptr<Doc> dimmer; // replaces the darkening behind the screen
        ScreenPlace PlaceNow() const {
            const auto now = std::chrono::steady_clock::now();
            return travel.Set() ? travel.Place(now).Within(screenPlace) : screenPlace;
        }
        motion::Pose Sample(int slot) {
            if (!Fading(slot))
                return {};
            displayed = transition.Sample(motion::Transition::Clock::now());
            auto pose = displayed;
            pose.x = unit * (pose.x + guiW * .5f * (1 - pose.scale));
            pose.y = unit * (pose.y + guiH * .5f * (1 - pose.scale));
            return pose;
        }
        std::unordered_map<std::string, draw::TexInfo> textures;
        // Only the visible gallery tiles own decoded pixels and GPU textures.
        std::unordered_set<std::string> galleryKeys;
        void SyncGallery(const Scene* next) {
            if (galleryKeys.empty())
                return;
            std::erase_if(galleryKeys, [&](const std::string& key) {
                if (next && std::ranges::any_of(next->nodes, [&](const SceneNode& n) {
                        return n.src == key;
                    }))
                    return false;
                uiAssets.EraseHead(key.substr(7));
                if (auto i = textures.find(key); i != textures.end()) {
                    if (i->second.handle)
                        renderer->UiDestroyTexture(i->second.handle);
                    textures.erase(i);
                }
                return true;
            });
        }
        std::function<void(const VolumeDraw&)> volumePainter;
        std::unordered_map<std::string, std::pair<float, float>> moves;
        float mx = 0, my = 0;
        bool mouse = false, primaryDown = false;
        uint32_t glintTexture = 0;
        uint64_t packGeneration = 0;
        std::string fontKey, wardrobePortraitKey;
        uint32_t fontRevision = 0, fontSerial = 0;
        uint64_t headRevision = 0;
        std::unordered_set<std::string> pendingHeadIcons;
        struct PlayingIcon {
            uint32_t handle = 0;
            std::shared_ptr<const TextureFrames> frames;
            std::vector<uint8_t> shown;
        };
        std::vector<PlayingIcon> playingIcons;
        uint64_t playingTick = 0;
        std::vector<uint8_t> fontScratch;
        bool settled = false;
        uint32_t settledFont = 0;

        struct MissingImage {
            std::string source, key;
            bool bilinear, grayscale;
        };
        std::deque<MissingImage> missing;
        size_t retryCount = 0;
        unsigned retries = 0;
        uint32_t roots = 0;
        std::chrono::steady_clock::time_point retryAt{};

        void QueueFailedUpload(const std::string& source, const std::string& key, bool bilinear,
                               bool grayscale, const draw::TexInfo& info) {
            // A decoded texture with no handle can recover on a later frame.
            if (!info.handle && info.w > 0 && info.h > 0 &&
                !std::ranges::contains(missing, key, &MissingImage::key))
                missing.push_back({source, key, bilinear, grayscale});
        }

        int Device() const override {
            return scale;
        }
        TextureSidecar Sidecar(const std::string& key) override {
            return uiAssets.Sidecar(key);
        }

        draw::TexInfo Get(const std::string& key) override {
            const auto it = textures.find(key);
            if (it != textures.end()) {
                if (it->second.handle && key == fontKey)
                    SyncFontRevision(it->second.handle);
                return it->second;
            }
            // Lookup portraits are always the same size. Reuse the existing GPU allocation
            // when the wardrobe supplies the next result under a fresh sprite name.
            if (key.starts_with("mchead:ward:lookup:")) {
                auto old = textures.find(wardrobePortraitKey);
                wardrobePortraitKey = key;
                if (old != textures.end()) {
                    const auto info = old->second;
                    Texture image;
                    if (info.handle && uiAssets.Head(key.substr(7), image) && image.width == info.w &&
                        image.height == info.h) {
                        Premultiply(image);
                        if (renderer->UiUpdateTexture(info.handle, 0, 0, info.w, info.h, image.pixels.data(),
                                                      info.w * 4)) {
                            textures.erase(old);
                            textures.emplace(key, info);
                            return info;
                        }
                    }
                }
            }
            if (key.starts_with("mcfont:"))
                if (const auto old = textures.find(fontKey);
                    old != textures.end() && old->second.handle && fontSerial == Font().AtlasSerial() &&
                    old->second.w == Font().AtlasWidth() && old->second.h == Font().AtlasHeight()) {
                    // The same picture under a new version, perhaps with more letters in it.
                    const auto info = old->second;
                    textures.erase(old);
                    textures.emplace(key, info);
                    fontKey = key;
                    SyncFontRevision(info.handle);
                    return info;
                }
            const std::string head =
                key.starts_with("mcicon:") ? playerheads::FromItemKey(key) : std::string{};
            if (!head.empty() && !playerheads::Available(head))
                pendingHeadIcons.insert(key);
            draw::TexInfo info = Load(key, false, false, &key);
            QueueFailedUpload(key, key, false, false, info);
            if (key.starts_with("mcfont:")) {
                // A new version of the font lays every text out again before it is drawn.
                if (const auto old = textures.find(fontKey); old != textures.end()) {
                    if (old->second.handle)
                        renderer->UiDestroyTexture(old->second.handle);
                    textures.erase(old);
                }
                fontKey = key;
                fontRevision = Font().Revision();
                fontSerial = Font().AtlasSerial();
            }
            textures.emplace(key, info);
            return info;
        }

        draw::TexInfo GetImage(const std::string& key, bool bilinear, bool grayscale) override {
            if (!bilinear && !grayscale)
                return Get(key);
            const std::string cacheKey =
                std::string("\x01image:") + (bilinear ? "l" : "p") + (grayscale ? "g:" : "c:") + key;
            if (const auto it = textures.find(cacheKey); it != textures.end())
                return it->second;
            const auto info = Load(key, bilinear, grayscale, &cacheKey);
            QueueFailedUpload(key, cacheKey, bilinear, grayscale, info);
            textures.emplace(cacheKey, info);
            return info;
        }

        void SyncFontRevision(uint32_t handle) {
            const McFont& f = Font();
            if (fontRevision == f.Revision())
                return;
            int x = 0, y = 0, w = 0, h = 0;
            if (!f.DirtySince(fontRevision, x, y, w, h)) {
                x = y = 0;
                w = f.AtlasWidth();
                h = f.AtlasHeight();
            }
            if (w > 0 && h > 0) {
                // Glyphs only add pixels until the next version, so blank rows are blank in the texture too.
                const size_t stride = static_cast<size_t>(f.AtlasWidth()) * 4;
                const size_t rowBytes = static_cast<size_t>(w) * 4;
                const uint8_t* region =
                    f.Atlas().data() + static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 4;
                rgba::ForEachInkBand(region, stride, rowBytes, h, [&](int first, int rows) {
                    fontScratch.resize(rowBytes * static_cast<size_t>(rows));
                    for (int row = 0; row < rows; row++)
                        rgba::PremultiplyRgba(fontScratch.data() + static_cast<size_t>(row) * rowBytes,
                                              region + static_cast<size_t>(first + row) * stride,
                                              static_cast<size_t>(w));
                    renderer->UiUpdateTexture(handle, x, y + first, w, rows, fontScratch.data(), w * 4);
                });
            }
            fontRevision = f.Revision();
        }

        draw::TexInfo Upload(const Texture& t, bool bilinear = false) {
            draw::TexInfo info;
            info.handle = renderer->UiCreateTexture(t.width, t.height, t.pixels.data(), bilinear);
            info.w = t.width;
            info.h = t.height;
            return info;
        }

        draw::TexInfo Load(const std::string& source, bool bilinear, bool grayscale,
                           const std::string* cacheKey) {
            frame::ProfileScope loadScope(frame::Profiler::UiTextureLoad);
            constexpr auto kSlowPicture = std::chrono::milliseconds(4);
            const auto started = std::chrono::steady_clock::now();
            draw::TexInfo none;
            if (source == "mchead:perlin:badge") {
                std::vector<Texture> chain;
                for (int size = 256; size >= 1; size /= 2) {
                    chain.push_back(PerlinBadge(size));
                    if (chain.back().width != size) {
                        chain.pop_back();
                        break;
                    }
                }
                if (chain.empty())
                    return none;
                std::vector<const uint8_t*> levels;
                for (Texture& level : chain) {
                    Premultiply(level);
                    levels.push_back(level.pixels.data());
                }
                draw::TexInfo info;
                info.handle = renderer->UiCreateTextureMipped(256, 256, levels);
                info.w = info.h = 256;
                return info;
            }
            const bool retryPackIcon = cacheKey && source.starts_with("mchead:pack:");
            Texture t;
            if (source == "mc:white") {
                t.width = t.height = 1;
                t.pixels = {255, 255, 255, 255};
            } else if (source.starts_with("mcfont:")) {
                const McFont& f = McFont::Instance();
                t.width = f.AtlasWidth();
                t.height = f.AtlasHeight();
                if (!grayscale && !f.Atlas().empty()) {
                    // Fuse the copy and conversion. Keep the large initial upload temporary.
                    t.pixels.resize(f.Atlas().size());
                    rgba::PremultiplyRgba(t.pixels.data(), f.Atlas().data(), t.pixels.size() / 4);
                    return Upload(t, bilinear);
                }
                t.pixels = f.Atlas();
            } else if (source.starts_with("mcvector:")) {
                const auto separator = source.find('#', 9);
                if (separator == std::string::npos)
                    return none;
                const auto kind = ParseFontKind(source.substr(9, separator - 9));
                if (kind == FontKind::Bitmap)
                    return none;
                const int emPx = std::atoi(source.c_str() + separator + 1);
                const TenFont::Page* page = TenFont::Instance(kind).PageFor(emPx);
                if (!page || page->rgba.empty())
                    return none;
                t.width = page->width;
                t.height = page->height;
                t.pixels = page->rgba;
            } else if (source.starts_with("mcres:")) {
                std::string bytes;
                std::string stem = source.substr(6);
                bool fromPack = false;
                if (!fromPack && !stem.starts_with("ui_book") && TexturePack::Instance().Active() &&
                    stem.starts_with("ui_")) {
                    std::string name = stem;
                    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".png") == 0)
                        name.resize(name.size() - 4);
                    if (name.starts_with("ui_menu_btn") || name == "ui_menu_logo") {
                        fromPack = PackSpriteNative(name + ".png", t);
                    } else {
                        std::string baseBytes;
                        Texture base;
                        if (resources::Read(stem, baseBytes) &&
                            LoadTextureMemory(reinterpret_cast<const unsigned char*>(baseBytes.data()),
                                              baseBytes.size(), base))
                            fromPack = PackSpriteFor(name + ".png", base.width, base.height, t) ||
                                       PaintWindowFromPacks(base, t);
                    }
                }
                if (!fromPack) {
                    std::string packPath;
                    if (stem.starts_with("ui_book")) {
                        // Preserve the original resolution of custom book art, including server packs.
                        packPath = "textures/ui/screen_" + stem.substr(3);
                    } else if (stem.starts_with("effect_") && stem.ends_with(".png")) {
                        packPath = "textures/ui/" + stem.substr(7, stem.size() - 11) + "_effect";
                    }
                    if (!packPath.empty())
                        fromPack = uiAssets.PackImage(packPath, t);
                }
                if (!fromPack && (!resources::Read(source.substr(6), bytes) ||
                                  !LoadTextureMemory(reinterpret_cast<const unsigned char*>(bytes.data()),
                                                     bytes.size(), t)))
                    return none;
            } else if (source.starts_with("mcurl:")) {
                if (!gImageSource || !gImageSource(source.substr(6), t))
                    return none;
            } else if (source.starts_with("mcfile:")) {
                // an image file on disk (a world's preview); "#square..." after the path asks for its centre square,
                // and the rest of the fragment only tells a changed file apart so it is loaded again
                std::string path = source.substr(7);
                const size_t hash = path.rfind('#');
                const bool square = hash != std::string::npos && path.compare(hash + 1, 6, "square") == 0;
                if (hash != std::string::npos)
                    path.resize(hash);
                if (!LoadTexture(path, t))
                    return none;
                if (square && t.width != t.height && t.width > 0 && t.height > 0) {
                    const int side = std::min(t.width, t.height);
                    const int x0 = (t.width - side) / 2, y0 = (t.height - side) / 2;
                    std::vector<uint8_t> cropped(static_cast<size_t>(side) * side * 4);
                    for (int y = 0; y < side; y++)
                        std::copy_n(&t.pixels[(static_cast<size_t>(y + y0) * t.width + x0) * 4],
                                    static_cast<size_t>(side) * 4,
                                    &cropped[static_cast<size_t>(y) * side * 4]);
                    t.pixels = std::move(cropped);
                    t.width = t.height = side;
                }
            } else if (source.starts_with("mchead:")) {
                if (!uiAssets.Head(source.substr(7), t)) {
                    if (retryPackIcon)
                        missing.push_back({source, *cacheKey, bilinear, grayscale});
                    return none;
                }
            } else if (source.starts_with("mcicon:")) {
                if (!uiAssets.BlocksReady(std::string_view(source).substr(7))) {
                    if (!cacheKey)
                        return none;
                    missing.push_back({source, *cacheKey, bilinear, grayscale});
                }
                if (!uiAssets.ItemIcon(source.substr(7), t))
                    return none;
            } else if (!uiAssets.Image(source, t)) {
                if (!cacheKey)
                    return none;
                std::string tail = source;
                const size_t slash = tail.find_last_of("/\\:");
                if (slash != std::string::npos)
                    tail.erase(0, slash + 1);
                for (char& c : tail)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (tail == "null" || tail == "null.png" || tail == "null.tga")
                    return none;
                Log("ui", "missing texture {}", source);
                missing.push_back({source, *cacheKey, bilinear, grayscale});
                t.width = t.height = 2;
                t.pixels = {248, 0, 248, 255, 0, 0, 0, 255, 0, 0, 0, 255, 248, 0, 248, 255};
            }
            if (grayscale)
                rgba::GrayscaleRgba(t.pixels.data(), t.pixels.size() / 4);
            Premultiply(t);
            const auto decoded = std::chrono::steady_clock::now();
            const auto uploaded = Upload(t, bilinear);
            const auto ms = [](auto span) {
                return std::round(std::chrono::duration<double, std::milli>(span).count() * 10) / 10;
            };
            if (const auto now = std::chrono::steady_clock::now(); now - started > kSlowPicture)
                Log("ui", "slow picture {} ({}x{}): read {} ms, sent {} ms", source, t.width, t.height,
                    ms(decoded - started), ms(now - decoded));
            if (uploaded.handle && t.frames && !grayscale)
                playingIcons.push_back({uploaded.handle, std::move(t.frames), {}});
            if (!uploaded.handle && retryPackIcon)
                missing.push_back({source, *cacheKey, bilinear, grayscale});
            return uploaded;
        }

        void DestroyMeshes(Doc& d) {
            draw::ReleaseMeshes(d.rendered.batches, [this](uint32_t id) {
                renderer->UiDestroyMesh(id);
            });
        }

        // Retain only the active scene's GPU allocations. Dynamic form/HUD updates
        // can reuse unchanged geometry rather than upload an entire screen again.
        void Rebuild(Doc& d) {
            frame::ProfileScope profile(frame::Profiler::UiGeometry);
            d.hitValid = false;
            d.hoverValid = false;
            d.previews.reset();
            draw::RenderScene(d.document.scene, d.hover, *this, guiW, guiH, d.rendered, edges);
            d.upload = true;
        }

        void Reconcile(std::vector<draw::Batch>& previous, Doc& d) {
            draw::ReconcileMeshes(
                previous, d.rendered.batches,
                [this](uint32_t id) {
                    renderer->UiDestroyMesh(id);
                },
                [this](uint32_t id, const draw::Batch& b) {
                    return renderer->UiUpdateMesh(id, b.vertices.data(),
                                                  static_cast<uint32_t>(b.vertices.size()), b.indices.data(),
                                                  static_cast<uint32_t>(b.indices.size()));
                });
        }

        void UploadDoc(Doc& d) {
            if (!d.upload)
                return;
            frame::ProfileScope profile(frame::Profiler::UiUpload);
            bool pending = false;
            for (auto& b : d.rendered.batches) {
                if (b.mesh || b.vertices.empty() || b.indices.empty())
                    continue;
                b.mesh = renderer->UiCreateMesh(b.vertices.data(), static_cast<uint32_t>(b.vertices.size()),
                                                b.indices.data(), static_cast<uint32_t>(b.indices.size()));
                pending |= !b.mesh;
            }
            d.upload = pending;
        }

        void Clear(int slotIndex) {
            Slot& slot = slots[slotIndex];
            if (slot.current) {
                DestroyMeshes(*slot.current);
                slot.current.reset();
                if (slotIndex == kSlotOverlay || slotIndex == kSlotExit)
                    SyncGallery(slots[kSlotOverlay].current ? &slots[kSlotOverlay].current->document.scene
                                                            : nullptr);
                settled = false;
            }
        }

        int Hit(Doc& d) {
            if (!mouse)
                return -1;
            if (!d.hitValid || d.hitX != mx || d.hitY != my) {
                d.hitIndex = draw::HitTest(d.rendered, mx, my);
                d.hitX = mx;
                d.hitY = my;
                d.hitValid = true;
            }
            return d.hitIndex;
        }

        // A JSON UI button without an action does not consume a click: whatever is behind it gets it.
        int ClickHit(Doc& d) {
            int index = Hit(d);
            const auto passes = [&](int hit) {
                for (; hit >= 0; hit = d.rendered.hits[static_cast<size_t>(hit)].parent) {
                    const SceneNode* n = d.rendered.hits[static_cast<size_t>(hit)].node;
                    if (!n->id.empty() || n->target != SceneTarget{})
                        return false;
                    if (draw::HasClass(*n, "bt"))
                        return true;
                }
                return false;
            };
            if (d.document.scene.theme == Theme::Hud)
                while (index >= 0 && passes(index))
                    index = draw::HitTest(d.rendered, mx, my, index);
            return index;
        }

        void Refresh(Doc& d, bool claimMouse, bool& claimed, uint32_t fontStamp) {
            if (d.renderW != guiW || d.renderH != guiH || d.renderScale != scale ||
                d.rendered.fontStamp != fontStamp)
                d.dirty = true;
            // Hold on to uploaded meshes until hover is resolved. A first paint is sometimes
            // needed for hit testing, but only the final geometry should reach the GPU.
            std::vector<draw::Batch> previous;
            bool rebuilt = false;
            const auto paint = [&] {
                if (!rebuilt)
                    previous.swap(d.rendered.batches);
                rebuilt = true;
                Rebuild(d);
            };
            // Keep a short tap visible across fast frames, without delaying actions
            // or applying a released press to another button or a replacement scene.
            bool pressed = primaryDown && claimMouse && mouse;
            if (pressed && !d.rendered.primaryDown)
                d.pressUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(75);
            if (!pressed && d.rendered.primaryDown && claimMouse && mouse && !d.hover.empty() &&
                mx == d.hoverX && my == d.hoverY && std::chrono::steady_clock::now() < d.pressUntil) {
                pressed = true;
                settled = false;
            }
            if (d.rendered.primaryDown != pressed) {
                d.rendered.primaryDown = pressed;
                if (d.rendered.usesHover && !d.hover.empty())
                    d.dirty = true;
            }
            if (d.dirty) {
                paint();
                d.renderW = guiW;
                d.renderH = guiH;
                d.renderScale = scale;
                d.dirty = false;
            }
            if (claimMouse && mouse) {
                const int hit = Hit(d);
                if (!d.hoverValid || d.hoverX != mx || d.hoverY != my) {
                    d.hoverValid = true;
                    d.hoverX = mx;
                    d.hoverY = my;
                    draw::HoverSet next;
                    if (hit >= 0)
                        draw::HoverChain(d.rendered, hit, next);
                    if (next != d.hover) {
                        d.hover = std::move(next);
                        if (d.rendered.usesHover)
                            paint();
                    }
                }
                if (hit >= 0)
                    claimed = true;
            } else {
                d.hoverValid = false;
                if (!d.hover.empty()) {
                    d.hover.clear();
                    if (d.rendered.usesHover)
                        paint();
                }
            }
            if (rebuilt) {
                Reconcile(previous, d);
                // Reconcile has transferred or released every handle. Keep a bounded
                // second set of CPU vectors so a repaint can still compare against the first.
                auto& spare = d.rendered.spare;
                spare.clear();
                size_t budget = 2 * 1024 * 1024;
                for (auto& b : previous) {
                    const size_t bytes = sizeof(b) + b.vertices.capacity() * sizeof(UiVertex) +
                                         b.indices.capacity() * sizeof(uint32_t);
                    if (bytes > budget || spare.size() >= d.rendered.batches.size())
                        break;
                    budget -= bytes;
                    spare.push_back(std::move(b));
                }
            }
            UploadDoc(d);
        }

        static const McFont& Font() {
            return McFont::Instance();
        }
        uint64_t widgetRevision = 0;
        std::shared_ptr<const mods::WidgetOverrides> widgetRules;
        static void Invalidate(Doc& doc) {
            doc.pressUntil = {};
            doc.hover.clear();
            doc.hitValid = false;
            doc.hoverValid = false;
            doc.rendered.hits.clear();
            doc.previews.reset();
            doc.dirty = true;
        }

        void SyncWidgets() {
            const auto& overrides = mods::PresentationOverrides::Get();
            const auto revision = overrides.Revision();
            if (revision == widgetRevision)
                return;
            widgetRules = overrides.Widgets();
            widgetRevision = revision;
            for (const int index : {kSlotDocument, kSlotOverlay}) {
                Doc* d = slots[index].current.get();
                if (!d)
                    continue;
                Invalidate(*d);
                if (d->unmodified)
                    d->document.scene = std::move(*d->unmodified);
                d->unmodified.reset();
                if (widgetRules) {
                    d->unmodified = std::make_unique<Scene>(d->document.scene);
                    ApplyWidgetOverrides(d->document.scene, *widgetRules);
                }
            }
            settled = false;
        }

        bool Visible(int slot) const {
            const auto& overlay = slots[kSlotOverlay].current;
            return SlotVisible(slot, overlay ? overlay->document.scene.theme : Theme::None);
        }

        void UpdateAll() {
            SyncWidgets();
            const uint32_t fontStamp = draw::FontStamp();
            if (settled && fontStamp == settledFont && !slots[kSlotExit].current)
                return;
            settledFont = fontStamp;
            settled = true;
            if (slots[kSlotExit].current) {
                if (!exitLifetime.Active(std::chrono::steady_clock::now()))
                    Clear(kSlotExit);
                else {
                    bool ignored = false;
                    Refresh(*slots[kSlotExit].current, false, ignored, fontStamp);
                }
            }
            bool claimed = false;
            for (const int s : kUiInputSlots) {
                Doc* d = slots[s].current.get();
                if (!d || !Visible(s))
                    continue;
                bool hover = !claimed && mouse;
                Refresh(*d, !claimed, claimed, fontStamp);
                if (d->upload || (hover && !d->hoverValid))
                    settled = false;
            }
        }

        std::span<const ModelPreview> Models(int slot) {
            Doc* doc = slots[slot].current.get();
            if (!doc || !Visible(slot))
                return {};
            UpdateAll();
            if (doc->previews)
                return *doc->previews;
            auto& previews = doc->previews.emplace();
            // Only painted nodes are listed, so hidden button artwork cannot create a preview.
            bool haveLocalPlayer = false;
            for (const draw::Hit& hit : doc->rendered.hits) {
                if (!hit.node)
                    continue;
                std::optional<int64_t> actorId;
                if (draw::HasClass(*hit.node, "actor-preview")) {
                    const auto& text = hit.node->key;
                    int64_t id;
                    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), id);
                    if (ec != std::errc{} || end != text.data() + text.size())
                        continue;
                    actorId = id;
                } else if (haveLocalPlayer || !draw::HasClass(*hit.node, "player")) {
                    continue;
                } else {
                    haveLocalPlayer = true;
                }
                previews.push_back({hit.x0, hit.y0, hit.node->w, hit.node->h, std::max(hit.cx0, 0.0f),
                                    std::max(hit.cy0, 0.0f), std::min(hit.cx1, static_cast<float>(guiW)),
                                    std::min(hit.cy1, static_cast<float>(guiH)),
                                    draw::HasClass(*hit.node, "look"), draw::HasClass(*hit.node, "drag"),
                                    actorId});
            }
            return previews;
        }

        template <class S> bool Load(int slotIndex, S&& scene, std::string& error) {
            (void)error;
            if (!renderer)
                return false;
            SyncWidgets();
            Slot& slot = slots[slotIndex];
            if (slot.current && (slot.current->unmodified ? *slot.current->unmodified
                                                          : slot.current->document.scene) == scene)
                return true;
            static const bool dump = std::getenv("PERLIN_UI_DUMP") != nullptr;
            if (dump) {
                SceneDoc sd;
                sd.scene = scene;
                Log("ui", "scene slot {}\n{}", slotIndex, DumpScene(sd));
            }
            const bool replaces =
                slot.current && (slot.current->document.scene.theme != scene.theme ||
                                 slot.current->document.scene.motionTheme != scene.motionTheme);
            const bool opens = !slot.current;
            if (opens)
                slot.current = std::make_unique<Doc>();
            // Hit and hover entries point into Scene; invalidate before replacing it.
            Doc& current = *slot.current;
            Invalidate(current);
            current.document.scene = std::forward<S>(scene);
            if (slotIndex == kSlotOverlay) {
                SyncGallery(&current.document.scene);
                if (opens) {
                    if (const auto& source = ScreenMotions())
                        travel.Open(source(), std::chrono::steady_clock::now());
                    else
                        travel.Stop();
                    // The next screen without a plugin must not turn back a pose from before this one.
                    if (travel.Set()) {
                        transition = {};
                        displayed = {};
                    }
                }
                if (opens || replaces) {
                    if (Fading(kSlotOverlay)) {
                        const auto& panel = panels[PanelIndex(current.document.scene)];
                        const bool reversing = !transition.opening && displayed.alpha > 0 &&
                                               motion::Transition::Clock::now() < exitLifetime.deadline;
                        transition.Open(panel, reversing ? &displayed : nullptr);
                        displayed = transition.from;
                    }
                    pixels = {};
                }
            }
            if (widgetRules && (slotIndex == kSlotDocument || slotIndex == kSlotOverlay)) {
                current.unmodified = std::make_unique<Scene>(current.document.scene);
                ApplyWidgetOverrides(current.document.scene, *widgetRules);
            }
            settled = false;
            return true;
        }

        // Draws a screen where plugins put it. False leaves the batch out.
        bool PlaceScreen(UiDraw& draw, const ScreenPlace& place, bool backdrop) const {
            if (backdrop) {
                draw.opacity *= place.backdrop;
                return place.dim < 0;
            }
            draw::ShiftState state;
            state.transform = place.Transform(static_cast<float>(guiW), static_cast<float>(guiH));
            state.alpha = place.alpha;
            draw::PlaceDraw(draw, state, unit);
            return true;
        }

        // The room between the interface and the edges of the screen.
        void SyncEdges() {
            draw::Edges next;
            if (const UiArea area = renderer->CurrentUiArea(); area.w && area.h) {
                int width = 0, height = 0;
                renderer->FramebufferSize(width, height);
                next = {
                    area.x / unit, area.y / unit,
                    std::max(0.0f, static_cast<float>(width - area.x) / unit - static_cast<float>(guiW)),
                    std::max(0.0f, static_cast<float>(height - area.y) / unit - static_cast<float>(guiH))};
            }
            if (next == edges)
                return;
            edges = next;
            settled = false;
            for (Slot& slot : slots)
                if (slot.current)
                    slot.current->dirty = true;
            ClearHosted();
            ClearPackTooltip();
            if (dimmer)
                dimmer->renderW = -1;
        }

        void SubmitDimmer(float dim) {
            if (!dimmer)
                dimmer = std::make_unique<Doc>();
            Doc& d = *dimmer;
            if (d.renderW != guiW || d.renderH != guiH || d.renderScale != scale) {
                auto previous = std::move(d.rendered.batches);
                d.document.scene = Scene{};
                SceneBuilder builder(d.document.scene.nodes);
                kit::Rect(builder, 0, 0, static_cast<float>(guiW), static_cast<float>(guiH), "#000000ff");
                Rebuild(d);
                Reconcile(previous, d);
                d.renderW = guiW;
                d.renderH = guiH;
                d.renderScale = scale;
            }
            UploadDoc(d);
            Submit(d, {.alpha = dim}, true);
        }

        void SubmitScreen(Doc& d, const motion::Pose& pose, bool animated) {
            const ScreenPlace place = PlaceNow();
            if (place == ScreenPlace{})
                return Submit(d, pose, animated);
            if (place.dim > 0)
                SubmitDimmer(place.dim * place.backdrop * (animated ? pose.dim : 1.f));
            Submit(d, pose, animated, &place);
        }

        // The tooltip as plugins want it, from its corner.
        void PlaceTip(UiDraw& draw) const {
            const TooltipLook& look = CurrentTooltipLook();
            const auto at = moves.find("tip");
            if (at == moves.end() ||
                (look.scale == 1 && look.scrollX == 0 && look.scrollY == 0 && look.alpha == 1))
                return;
            const auto [x, y] = at->second;
            draw::ShiftState state;
            state.transform = {look.scale,
                               0,
                               0,
                               look.scale,
                               x + look.scrollX - x * look.scale,
                               y + look.scrollY - y * look.scale};
            state.alpha = look.alpha;
            draw::PlaceDraw(draw, state, unit);
        }

        void Submit(Doc& d, motion::Pose pose = {}, bool animated = false,
                    const ScreenPlace* place = nullptr) {
            const double seconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - d.start).count();
            const float s = unit;
            const float placed = unit / static_cast<float>(scale);
            std::string_view blurred;
            for (const draw::Batch& b : d.rendered.batches) {
                if (!b.mesh && !b.volume)
                    continue;
                // A cached HUD may outlive a screen change or reappear during the exit animation.
                if (b.layer == UiLayer::Debug && (slots[kSlotOverlay].current || slots[kSlotExit].current))
                    continue;
                UiDraw draw;
                draw.depthWrite = false;
                draw.mesh = b.mesh;
                draw.texture = b.texture;
                draw.model[0] = s;
                draw.model[5] = s;
                draw.model[10] = 1.0f;
                bool backdrop = false;
                if (b.shift >= 0 && static_cast<size_t>(b.shift) < d.rendered.shifts.size()) {
                    const draw::Shift& sh = d.rendered.shifts[static_cast<size_t>(b.shift)];
                    if (sh.id == "dim" || sh.id == "bg") {
                        backdrop = true;
                    } else if (sh.id == "pano") {
                        draw.model[12] = std::round(draw::PanoOffset(d.rendered.panoSpan, seconds) * s);
                    } else if (sh.id == "pointer") {
                        float dx = mx - sh.x, dy = my - sh.y;
                        if (const auto& limits = sh.limits) {
                            dx = std::clamp(dx, (*limits)[0], (*limits)[2]);
                            dy = std::clamp(dy, (*limits)[1], (*limits)[3]);
                        }
                        draw.model[12] = std::round(dx * s);
                        draw.model[13] = std::round(dy * s);
                    } else if (const auto it = moves.find(sh.id); it != moves.end()) {
                        draw.model[12] = std::round((it->second.first - sh.x) * s);
                        draw.model[13] = std::round((it->second.second - sh.y) * s);
                    }
                }
                draw.scissor = b.scissor;
                for (int i = 0; i < 4; i++)
                    draw.scissorRect[i] = b.rect[i];
                if (placed != 1)
                    draw::PlaceScissor(draw, draw::Affine::Scale(placed, placed));
                draw.premultiplied = true;
                if (b.shift >= 0)
                    if (const auto view = draw::ViewOfShift(d.rendered, b.shift); view.viewed)
                        draw::PlaceDraw(draw, view, s);
                if (b.shift >= 0 && d.rendered.shifts[static_cast<size_t>(b.shift)].id == "tip")
                    PlaceTip(draw);
                if (animated && backdrop) {
                    const float base = d.document.scene.theme == Theme::Form ? 59.f : 78.f;
                    draw.opacity *= std::min(1.f, pose.dim * transition.config.values[motion::Dim] / base);
                } else if (animated && b.shift != draw::kFixedBackdrop) {
                    draw.opacity *= pose.alpha;
                    pose.Transform(draw.model[12], draw.model[13], draw.model[0], draw.scissorRect);
                    draw.model[5] = draw.model[0];
                }
                // Plugins place the panel with all of its own motion.
                if (place && !PlaceScreen(draw, *place, backdrop || b.shift == draw::kFixedBackdrop))
                    continue;
                if (b.volume) {
                    const auto& v = *b.volume;
                    if (volumePainter)
                        volumePainter({v.key,
                                       {v.x, v.y, v.w, v.h},
                                       draw.model,
                                       std::to_array(draw.scissorRect),
                                       draw.opacity * v.alpha,
                                       d.layer.empty() ? b.layer : d.band});
                    continue;
                }
                if (b.glint) {
                    if (glintTexture == 0)
                        glintTexture = CreateGlintTexture(*renderer);
                    draw.glintTexture = glintTexture;
                    if (draw.glintTexture == 0)
                        continue;
                }
                const UiLayer band = d.layer.empty() ? b.layer : d.band;
                UiEffect effect;
                if (draw::AnyLayerLook()) {
                    std::string_view layer = d.layer;
                    if (b.shift >= 0 && layer.empty())
                        if (const std::string_view view =
                                d.rendered.shifts[static_cast<size_t>(b.shift)].view;
                            view.starts_with(draw::kLayerView))
                            layer = view.substr(draw::kLayerView.size());
                    if (const auto* look = layer.empty() ? nullptr : draw::FindLayerLook(layer)) {
                        if (blurred != layer)
                            draw::SubmitLayerBlur(*renderer, band, *look, s);
                        blurred = layer;
                        draw::PaintLayer(draw, effect, *look, s);
                    }
                }
                renderer->UiSubmit(band, draw);
            }
        }

        void RenderPackTooltip() {
            const auto& overlay = slots[kSlotOverlay].current;
            std::string_view text;
            if (overlay && overlay->document.scene.theme == Theme::Hud && !overlay->hover.empty()) {
                const auto& hits = overlay->rendered.hits;
                for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
                    if (!it->node || !draw::HasClass(*it->node, "pack-tooltip"))
                        continue;
                    for (int parent = it->parent; parent >= 0;
                         parent = hits[static_cast<size_t>(parent)].parent) {
                        auto* ancestor = hits[static_cast<size_t>(parent)].node;
                        if (!ancestor || !draw::HasClass(*ancestor, "bt"))
                            continue;
                        if (overlay->hover.contains(ancestor))
                            text = it->node->key;
                        break;
                    }
                    if (!text.empty())
                        break;
                }
            }
            if (text.empty()) {
                ClearPackTooltip();
                return;
            }
            if (!packTooltip)
                packTooltip = std::make_unique<PackTooltip>();
            auto& tip = *packTooltip;
            auto& doc = tip.doc;
            const int x = static_cast<int>(mx), y = static_cast<int>(my);
            const uint32_t fontStamp = draw::FontStamp();
            if (tip.text != text || tip.x != x || tip.y != y || doc.renderW != guiW || doc.renderH != guiH ||
                doc.renderScale != scale || doc.rendered.fontStamp != fontStamp || doc.rendered.starved) {
                auto previous = std::move(doc.rendered.batches);
                doc.document.scene = Scene{};
                // Use the same text and background styles as inventory tooltips.
                doc.document.scene.theme = Theme::Inventory;
                SceneBuilder builder(doc.document.scene.nodes);
                tip.text = text;
                tip.x = x;
                tip.y = y;
                AddTooltip(builder, {{tip.text}}, x, y, guiW, guiH);
                for (auto& node : doc.document.scene.nodes) {
                    node.id.clear(); // The tooltip is already positioned in the current viewport.
                    node.layer = "top";
                }
                Rebuild(doc);
                Reconcile(previous, doc);
                doc.renderW = guiW;
                doc.renderH = guiH;
                doc.renderScale = scale;
                doc.rendered.fontStamp = fontStamp;
            }
            UploadDoc(doc);
            Submit(doc);
        }

        void PlayIcons() {
            const uint64_t tick = TextureTick();
            if (playingIcons.empty() || tick == playingTick)
                return;
            playingTick = tick;
            Texture frame;
            for (PlayingIcon& icon : playingIcons) {
                if (!icon.frames->Write(tick, icon.shown))
                    continue;
                frame.width = icon.frames->animation->width;
                frame.height = icon.frames->animation->height;
                frame.pixels = icon.shown;
                Premultiply(frame);
                renderer->UiUpdateTexture(icon.handle, 0, 0, frame.width, frame.height, frame.pixels.data(),
                                          frame.width * 4);
            }
        }

        void RefreshPlayerHeads() {
            const auto revision = playerheads::Revision();
            if (headRevision == revision)
                return;
            headRevision = revision;
            // Only refresh icons that were loaded before their profile arrived.
            // Preserve document handles where possible; rebuild if the original
            // fallback did not have a usable texture or the upload failed.
            for (auto it = pendingHeadIcons.begin(); it != pendingHeadIcons.end();) {
                const auto head = playerheads::FromItemKey(*it);
                if (!playerheads::Available(head)) {
                    ++it;
                    continue;
                }
                const auto found = textures.find(*it);
                if (found == textures.end()) {
                    it = pendingHeadIcons.erase(it);
                    continue;
                }
                auto& info = found->second;
                Texture t;
                if (info.handle && uiAssets.ItemIcon(it->substr(7), t) && t.width == info.w &&
                    t.height == info.h) {
                    Premultiply(t);
                    if (renderer->UiUpdateTexture(info.handle, 0, 0, t.width, t.height, t.pixels.data(),
                                                  t.width * 4)) {
                        it = pendingHeadIcons.erase(it);
                        continue;
                    }
                }
                // A changed size or missing GPU texture requires rebuilding
                // document meshes, which store the original texture handle.
                Reload();
                return;
            }
        }

        // A permanently missing pack image must never force an atlas reload.
        // Check at most one pending source per frame, using wall time so that
        // uncapped rendering does not also accelerate filesystem retries.
        void RetryMissingImage() {
            if (missing.empty())
                return;
            const auto now = std::chrono::steady_clock::now();
            const auto generation = UiAssets::RootGeneration().load();
            if (roots != generation) {
                roots = generation;
                retries = 0;
                retryCount = 0;
                retryAt = now;
            }
            if (now < retryAt || assets::Busy(assets::Samples()) || assets::Busy(assets::Client()))
                return;
            if (!retryCount)
                retryCount = missing.size();
            MissingImage item = std::move(missing.front());
            missing.pop_front();
            // A font version or a gallery tile may have been retired while queued.
            if (const auto found = textures.find(item.key); found != textures.end()) {
                auto& previous = found->second;
                auto replacement = Load(item.source, item.bilinear, item.grayscale, nullptr);
                if (!replacement.handle) {
                    missing.push_back(std::move(item));
                } else {
                    for (auto& slot : slots) {
                        if (auto& d = slot.current;
                            d &&
                            (!previous.handle || std::ranges::any_of(d->rendered.batches, [&](const auto& b) {
                                return b.texture == previous.handle;
                            })))
                            d->dirty = true;
                    }
                    ClearNotification();
                    ClearPackTooltip();
                    ClearHosted();
                    if (previous.handle) {
                        std::erase_if(playingIcons, [&](const PlayingIcon& icon) {
                            return icon.handle == previous.handle;
                        });
                        renderer->UiDestroyTexture(previous.handle);
                    }
                    previous = replacement;
                    settled = false;
                }
            }
            if (!--retryCount) {
                retryAt = now + std::chrono::seconds(++retries <= 2 ? 1 : 8);
                if (missing.empty()) {
                    retries = 0;
                    retryAt = {};
                }
            }
        }

        // Pictures that no server changes. Reading them again made a long frame at every join and leave.
        bool Outlasts(const std::string& key, bool samePack) const {
            if (key == "mc:white" || key == fontKey || key.starts_with("mcvector:"))
                return true;
            if (!samePack || !key.starts_with("mcres:") || key.starts_with("mcres:effect_") ||
                key.starts_with("mcres:ui_book"))
                return false;
            // With a pack of the player the windows are painted from every pack, those of the server too.
            return !key.starts_with("mcres:ui_") || !TexturePack::Instance().Active();
        }

        void DropTextures(bool all = false) {
            ClearNotification();
            ClearHosted();
            ClearPackTooltip();
            missing.clear();
            retries = 0;
            retryCount = 0;
            retryAt = {};
            settled = false;
            const bool samePack = std::exchange(packGeneration, TexturePack::Instance().Generation()) ==
                                  TexturePack::Instance().Generation();
            std::erase_if(textures, [&](const auto& entry) {
                const auto& [key, info] = entry;
                if (!all && info.handle && Outlasts(key, samePack) &&
                    !std::ranges::contains(playingIcons, info.handle, &PlayingIcon::handle))
                    return false;
                if (info.handle)
                    renderer->UiDestroyTexture(info.handle);
                return true;
            });
            pendingHeadIcons.clear();
            playingIcons.clear();
            if (glintTexture) {
                renderer->UiDestroyTexture(glintTexture);
                glintTexture = 0;
            }
        }

        void Reload() {
            for (Slot& slot : slots)
                if (auto& d = slot.current) {
                    DestroyMeshes(*d);
                    d->rendered.batches.clear();
                    d->dirty = true;
                }
            DropTextures();
        }
    };

    UiBackend::UiBackend() = default;
    UiBackend::~UiBackend() = default;

    void UiBackend::SetImageSource(ImageSource source) {
        gImageSource = std::move(source);
    }

    bool UiBackend::Initialize(RenderContext& renderer) {
        if (ready)
            return true;
        impl = std::make_unique<Impl>();
        impl->renderer = &renderer;
        ready = true;
        return true;
    }

    void UiBackend::Shutdown() {
        if (!ready)
            return;
        UnloadDocuments();
        impl->DropTextures(true);
        impl.reset();
        ready = false;
    }

    void UiBackend::Resize(int w, int h, int s, float unit) {
        if (!impl)
            return;
        if (impl->guiW != w || impl->guiH != h || impl->scale != std::max(1, s) || impl->unit != unit)
            impl->settled = false;
        impl->guiW = w;
        impl->guiH = h;
        impl->scale = std::max(1, s);
        impl->unit = unit;
        impl->SyncEdges();
    }

    const SceneDoc& UiBackend::Document() const {
        static const SceneDoc empty;
        return impl && impl->slots[kSlotDocument].current ? impl->slots[kSlotDocument].current->document
                                                          : empty;
    }
    bool UiBackend::SetDocument(SceneDoc&& doc, std::string& error) {
        return impl && impl->Load(kSlotDocument, std::move(doc.scene), error);
    }
    bool UiBackend::SetDocument(const Scene& scene, std::string& error) {
        return impl && impl->Load(kSlotDocument, scene, error);
    }
    bool UiBackend::SetOverlay(const Scene& scene, std::string& error) {
        if (!impl)
            return false;
        ClearExitOverlay();
        return impl->Load(kSlotOverlay, scene, error);
    }
    bool UiBackend::SetOverlay(SceneDoc&& doc, std::string& error) {
        if (!impl)
            return false;
        ClearExitOverlay();
        return impl->Load(kSlotOverlay, std::move(doc.scene), error);
    }

    bool UiBackend::SetPluginLayer(const Scene& scene, std::string& error) {
        return impl && impl->Load(kSlotPlugin, scene, error);
    }
    bool UiBackend::SetServerLayer(const Scene& scene, std::string& error) {
        return impl && impl->Load(kSlotServer, scene, error);
    }

    std::string UiBackend::AddGalleryImage(Texture texture) {
        static uint64_t next = 0;
        if (!impl || texture.pixels.empty())
            return {};
        const auto key = "gallery:" + std::to_string(++next);
        impl->uiAssets.SetHead(key, std::move(texture));
        impl->galleryKeys.insert("mchead:" + key);
        return "mchead:" + key;
    }

    void UiBackend::ClearOverlay() {
        if (!impl)
            return;
        if (impl->travel.Set() && HasOverlay()) {
            const auto now = std::chrono::steady_clock::now();
            const auto length = impl->travel.Close(now);
            if (length.count() > 0 && DetachOverlay(now + length)) {
                impl->exitFades = true;
                return;
            }
            impl->travel.Stop();
        } else if (impl->Fading(kSlotOverlay) && !impl->transition.pending) {
            const auto now = std::chrono::steady_clock::now();
            const auto duration =
                std::chrono::milliseconds(impl->transition.config.values[motion::CloseTime]);
            if (DetachOverlay(now + duration)) {
                impl->exitFades = true;
                impl->transition.Close(now, impl->displayed);
                return;
            }
        }
        impl->Clear(kSlotOverlay);
    }
    bool UiBackend::ScreenFadesOut() const {
        return HasExitOverlay() && (impl->Fading(kSlotExit) || (impl->travel.Set() && impl->exitFades));
    }
    bool UiBackend::ExitingEmoteWheel() const {
        return ScreenFadesOut() &&
               impl->slots[kSlotExit].current->document.scene.motionTheme == Theme::EmoteWheel;
    }
    void UiBackend::SetScreenFades(bool enabled) {
        if (!impl)
            return;
        impl->screenFades = enabled;
        if (!enabled) {
            impl->pixels = {};
            if (impl->exitFades && !impl->travel.Set())
                ClearExitOverlay();
        }
    }
    void UiBackend::SetPanelMotion(const motion::Panels& panels) {
        if (impl)
            impl->panels = panels;
    }
    motion::Pose UiBackend::PanelPose() const {
        if (!impl)
            return {};
        const auto place = PlacedScreen();
        if (place == ScreenPlace{})
            return impl->pixels;
        // Models stand on the panel, so they follow its motion and then the placement of plugins.
        const auto& p = impl->pixels;
        const auto at = PlacedTransform();
        const float unit = impl->unit;
        return {p.scale * at.a, p.x * at.a + at.e * unit, p.y * at.a + at.f * unit, p.alpha * place.alpha,
                p.dim};
    }
    void UiBackend::MapPanelPointer(float& x, float& y) const {
        if (!impl || !impl->Fading(kSlotOverlay))
            return;
        const auto& p = impl->pixels;
        x = (x - p.x / impl->unit) / p.scale;
        y = (y - p.y / impl->unit) / p.scale;
    }
    bool UiBackend::DetachOverlay(std::chrono::steady_clock::time_point deadline) {
        if (!HasOverlay())
            return false;
        ClearExitOverlay();
        if (!DetachOverlaySlot(impl->slots[kSlotOverlay], impl->slots[kSlotExit]))
            return false;
        impl->exitLifetime.deadline = deadline;
        impl->exitFades = false;
        impl->settled = false;
        return true;
    }
    bool UiBackend::SetExitOverlay(const SceneDoc& doc, std::string& error) {
        return HasExitOverlay() && impl->Load(kSlotExit, doc.scene, error);
    }
    void UiBackend::ClearExitOverlay() {
        if (impl)
            impl->Clear(kSlotExit);
    }
    bool UiBackend::ExitOverlayVisible() const {
        // UpdateAll retires expired visuals before submission. Use the same slot as Render
        // so a deadline crossed during this frame cannot reveal the crosshair early.
        return impl && impl->slots[kSlotExit].current && impl->Visible(kSlotExit);
    }
    bool UiBackend::HasExitOverlay() const {
        return impl && impl->slots[kSlotExit].current &&
               impl->exitLifetime.Active(std::chrono::steady_clock::now());
    }
    void UiBackend::ClearPluginLayer() {
        if (impl)
            impl->Clear(kSlotPlugin);
    }
    void UiBackend::ClearServerLayer() {
        if (impl)
            impl->Clear(kSlotServer);
    }
    bool UiBackend::HasPluginLayer() const {
        return impl && impl->slots[kSlotPlugin].current != nullptr;
    }
    const SceneDoc& UiBackend::OverlayDocument() const {
        static const SceneDoc empty;
        return HasOverlay() ? impl->slots[kSlotOverlay].current->document : empty;
    }
    bool UiBackend::HasOverlay() const {
        return impl && impl->slots[kSlotOverlay].current != nullptr;
    }

    void UiBackend::MoveOverlayElement(const char* id, int guiX, int guiY) {
        if (impl)
            impl->moves[id] = {static_cast<float>(guiX), static_cast<float>(guiY)};
    }

    namespace {
        bool ShowsImage(const std::vector<SceneNode>& nodes, const std::string& source) {
            return std::ranges::any_of(nodes, [&](const SceneNode& node) {
                return node.src == source || ShowsImage(node.children, source);
            });
        }
    }

    void UiBackend::SetScreenPlace(const ScreenPlace& place) {
        if (!impl || impl->screenPlace == place)
            return;
        impl->screenPlace = place;
    }

    ScreenPlace UiBackend::PlacedScreen() const {
        return HasOverlay() || HasExitOverlay() ? impl->PlaceNow() : ScreenPlace{};
    }

    bool UiBackend::ScreenTravels() const {
        return impl && impl->travel.Set();
    }

    draw::Affine UiBackend::PlacedTransform() const {
        return impl ? PlacedScreen().Transform(static_cast<float>(impl->guiW), static_cast<float>(impl->guiH))
                    : draw::Affine{};
    }

    draw::Affine UiBackend::SeenTransform() const {
        const auto placed = PlacedTransform();
        if (!impl || !impl->Fading(kSlotOverlay))
            return placed;
        const auto& p = impl->pixels;
        const float unit = impl->unit;
        return placed * draw::Affine{p.scale, 0, 0, p.scale, p.x / unit, p.y / unit};
    }

    std::vector<UiBackend::ScreenNode> UiBackend::OverlayNodes() {
        std::vector<ScreenNode> out;
        if (!HasOverlay())
            return out;
        impl->UpdateAll();
        const auto& doc = *impl->slots[kSlotOverlay].current;
        const auto placed = SeenTransform();
        const draw::Box window{0, 0, static_cast<float>(impl->guiW), static_cast<float>(impl->guiH)};
        out.reserve(doc.rendered.hits.size());
        for (const draw::Hit& hit : doc.rendered.hits) {
            const auto view = draw::ViewOfShift(doc.rendered, hit.shift).transform;
            const auto seen = (placed * view)
                                  .Bounds(draw::Box{hit.x0, hit.y0, hit.x1, hit.y1}.Cut(
                                      {hit.cx0, hit.cy0, hit.cx1, hit.cy1}))
                                  .Cut(window);
            out.push_back({hit.node,
                           hit.parent,
                           {seen.left, seen.top, std::max(0.0f, seen.right - seen.left),
                            std::max(0.0f, seen.bottom - seen.top)},
                           hit.node && doc.hover.contains(hit.node),
                           hit.pointer});
        }
        return out;
    }

    std::optional<UiBackend::Rect> UiBackend::TooltipRect() {
        if (!HasOverlay())
            return std::nullopt;
        impl->UpdateAll();
        const auto at = impl->moves.find("tip");
        const auto& shifts = impl->slots[kSlotOverlay].current->rendered.shifts;
        if (at == impl->moves.end() || !std::ranges::contains(shifts, "tip", &draw::Shift::id))
            return std::nullopt;
        const auto& look = CurrentTooltipLook();
        const auto [w, h] = LastTooltipExtent();
        const float x = at->second.first + look.scrollX, y = at->second.second + look.scrollY;
        const auto seen = SeenTransform().Bounds({x, y, x + w, y + h});
        return Rect{seen.left, seen.top, seen.right - seen.left, seen.bottom - seen.top};
    }

    bool UiBackend::ReleaseImage(const std::string& source) {
        if (!impl)
            return true;
        for (const auto& slot : impl->slots)
            if (slot.current && ShowsImage(slot.current->document.scene.nodes, source))
                return false;
        impl->uiAssets.EraseHead(source.substr(source.find(':') + 1));
        if (const auto it = impl->textures.find(source); it != impl->textures.end()) {
            if (it->second.handle)
                impl->renderer->UiDestroyTexture(it->second.handle);
            impl->textures.erase(it);
        }
        return true;
    }

    void UiBackend::SetPrimaryDown(bool down) {
        if (!impl || impl->primaryDown == down)
            return;
        impl->primaryDown = down;
        impl->settled = false;
    }

    void UiBackend::MouseMove(float guiX, float guiY) {
        if (!impl)
            return;
        if (!impl->mouse || impl->mx != guiX || impl->my != guiY)
            impl->settled = false;
        impl->mx = guiX;
        impl->my = guiY;
        impl->mouse = true;
    }

    namespace {
        const SceneNode* HoveredNode(const draw::Rendered& r, const draw::HoverSet& hover, int& index) {
            (void)hover;
            return index >= 0 ? r.hits[static_cast<size_t>(index)].node : nullptr;
        }
    }

    std::string UiBackend::OverlayHover() {
        return OverlayHit().id;
    }

    SceneHit UiBackend::OverlayHit() {
        if (!impl || !impl->slots[kSlotOverlay].current)
            return {};
        impl->UpdateAll();
        Impl::Doc& d = *impl->slots[kSlotOverlay].current;
        int index = impl->ClickHit(d);
        for (; index >= 0; index = d.rendered.hits[static_cast<size_t>(index)].parent) {
            const SceneNode* n = HoveredNode(d.rendered, d.hover, index);
            if (n && (!n->id.empty() || n->target != SceneTarget{}))
                return {n->id, n->target};
        }
        return {};
    }

    std::span<const UiBackend::ModelPreview> UiBackend::OverlayModels() {
        return impl ? impl->Models(kSlotOverlay) : std::span<const ModelPreview>();
    }

    void UiBackend::SetVolumePainter(std::function<void(const VolumeDraw&)> painter) {
        if (impl)
            impl->volumePainter = std::move(painter);
    }

    std::span<const UiBackend::ModelPreview> UiBackend::HudModels() {
        return impl ? impl->Models(kSlotDocument) : std::span<const ModelPreview>();
    }

    std::string UiBackend::OverlayHoveredAnimatedWidget() {
        if (!impl || !impl->slots[kSlotOverlay].current)
            return {};
        impl->UpdateAll();
        auto& d = *impl->slots[kSlotOverlay].current;
        for (int index = impl->Hit(d); index >= 0;
             index = d.rendered.hits[static_cast<size_t>(index)].parent) {
            const auto* node = d.rendered.hits[static_cast<size_t>(index)].node;
            if (node && !node->animatedWidgetPath.empty())
                return node->animatedWidgetPath;
        }
        return {};
    }

    bool UiBackend::OverlayHoverClickSound(std::string& name, float& volume, float& pitch) {
        if (!impl || !impl->slots[kSlotOverlay].current)
            return false;
        Impl::Doc& d = *impl->slots[kSlotOverlay].current;
        int index = impl->ClickHit(d);
        static const char* const kNative[] = {"btn", "sbtn", "rbtn", "pg", "row", "ticon", "go", "acc"};
        for (; index >= 0; index = d.rendered.hits[static_cast<size_t>(index)].parent) {
            const SceneNode& n = *d.rendered.hits[static_cast<size_t>(index)].node;
            if (draw::HasClass(n, "off"))
                return false;
            if (!n.snd.empty()) {
                name = n.snd;
                volume = n.vol.empty() ? 1.0f : static_cast<float>(std::atof(n.vol.c_str()));
                pitch = n.pit.empty() ? 1.0f : static_cast<float>(std::atof(n.pit.c_str()));
                return true;
            }
            if (draw::HasClass(n, "bt"))
                return false;
            if (n.kind == SceneNode::Button || n.kind == SceneNode::Slider) {
                name = "random.click";
                volume = pitch = 1.0f;
                return true;
            }
            for (const char* cls : kNative)
                if (draw::HasClass(n, cls)) {
                    name = "random.click";
                    volume = pitch = 1.0f;
                    return true;
                }
        }
        return false;
    }

    std::string UiBackend::HoverLink() {
        if (!impl)
            return {};
        impl->UpdateAll();
        for (const int s : kUiInputSlots) {
            Impl::Doc* d = impl->slots[s].current.get();
            if (!d || !impl->mouse || !impl->Visible(s))
                continue;
            int index = impl->Hit(*d);
            if (index < 0)
                continue;
            for (; index >= 0; index = d->rendered.hits[static_cast<size_t>(index)].parent) {
                const SceneNode& n = *d->rendered.hits[static_cast<size_t>(index)].node;
                if (n.id.starts_with("link:"))
                    return n.id;
            }
            // A document above (a full-screen layer without links) must not hide the chat.
        }
        return {};
    }

    void UiBackend::Update() {
        if (impl)
            impl->UpdateAll();
    }

    void UiBackend::Render() {
        if (!impl)
            return;
        impl->RetryMissingImage();
        impl->RefreshPlayerHeads();
        impl->PlayIcons();
        impl->UpdateAll();
        impl->pixels = {};
        for (const int s : kUiDrawSlots) {
            if (!impl->slots[s].current || !impl->Visible(s))
                continue;
            auto& doc = *impl->slots[s].current;
            const bool animated = impl->Fading(s);
            if (animated && impl->transition.pending &&
                (doc.upload || std::ranges::none_of(doc.rendered.batches, [](const auto& batch) {
                     return batch.mesh != 0;
                 }))) {
                impl->pixels.alpha = 0;
                continue;
            }
            const auto pose = animated ? impl->Sample(s) : motion::Pose{};
            if (animated)
                impl->pixels = pose;
            if (s == kSlotOverlay || s == kSlotExit)
                impl->SubmitScreen(doc, pose, animated);
            else
                impl->Submit(doc, pose, animated);
        }
        // A translucent mesh exposes its back faces. Gate the entire opaque model instead.
        impl->renderer->SetDollOpacity((impl->pixels.alpha >= .5f ? 1.f : 0.f) * impl->PlaceNow().alpha);
        impl->RenderPackTooltip();
    }

    Notifications::Target UiBackend::RenderNotification(Notifications::Frame frame, bool menuCard,
                                                        float pointerX, float pointerY, bool titleFooter) {
        if (!impl)
            return {};
        auto& ui = *impl;
        const int bottom = titleFooter ? 16 : 6;
        const int availableH = ui.guiH - bottom - 6;
        if (!frame.card || ui.guiW < 84 || availableH < 42) {
            ui.ClearNotification();
            return {};
        }
        if (!ui.notification)
            ui.notification = std::make_unique<Impl::Card>();
        auto& card = *ui.notification;
        auto& doc = card.doc;
        if (card.serial != frame.card->serial || doc.renderW != ui.guiW || doc.renderH != ui.guiH ||
            doc.renderScale != ui.scale || doc.rendered.fontStamp != draw::FontStamp() ||
            card.java != McFont::JavaMetrics() || card.titleFooter != titleFooter ||
            card.menuCard != menuCard) {
            auto previous = std::move(doc.rendered.batches);
            doc.rendered.batches.clear();
            draw::Canvas canvas(ui, doc.rendered.batches);
            card.size =
                draw::BuildNotification(canvas, *frame.card, ui.guiW - 12, availableH, menuCard, ui.Font());
            card.menuCard = menuCard;
            card.titleFooter = titleFooter;
            ui.Reconcile(previous, doc);
            doc.upload = true;
            card.serial = canvas.Starved() ? 0 : frame.card->serial;
            card.java = McFont::JavaMetrics();
            doc.renderW = ui.guiW;
            doc.renderH = ui.guiH;
            doc.renderScale = ui.scale;
            doc.rendered.fontStamp = draw::FontStamp();
        }
        ui.UploadDoc(doc);
        const float scale = ui.unit;
        const float x = std::round((ui.guiW - (card.size.width + 6) * (1.f - frame.offset)) * scale);
        const float y = (ui.guiH - card.size.height - bottom) * scale;
        auto target = card.size.DismissTarget(frame.card->serial, x, y, scale);
        const bool hover = target.Contains(pointerX, pointerY);
        for (const auto& batch : doc.rendered.batches) {
            if (!batch.mesh)
                continue;
            if (batch.shift == 1 && !hover)
                continue;
            const bool timer = batch.shift == 0;
            UiDraw draw;
            draw.depthWrite = false;
            draw.mesh = batch.mesh;
            draw.texture = batch.texture;
            draw.model[0] = scale * (timer ? frame.remaining : 1.f);
            draw.model[5] = scale;
            draw.model[12] = x + (timer ? 2 * scale : 0);
            draw.model[13] = y;
            ui.renderer->UiSubmit(UiLayer::Top, draw);
        }
        return target;
    }

    void UiBackend::DrawHosted(const std::string& key, const std::string& layer, uint64_t version,
                               const std::function<void(SceneBuilder&)>& build, UiLayer band) {
        if (!impl)
            return;
        auto& ui = *impl;
        auto& entry = ui.hosted[key];
        auto& doc = entry.doc;
        const uint32_t fontStamp = draw::FontStamp();
        if (entry.version != version || doc.renderW != ui.guiW || doc.renderH != ui.guiH ||
            doc.renderScale != ui.scale || doc.rendered.fontStamp != fontStamp || doc.rendered.starved) {
            auto previous = std::move(doc.rendered.batches);
            doc.document.scene = Scene{};
            doc.document.scene.theme = Theme::Plugin;
            SceneBuilder builder(doc.document.scene.nodes);
            build(builder);
            ui.Rebuild(doc);
            ui.Reconcile(previous, doc);
            entry.version = version;
            doc.renderW = ui.guiW;
            doc.renderH = ui.guiH;
            doc.renderScale = ui.scale;
            doc.rendered.fontStamp = fontStamp;
        }
        doc.layer = layer;
        doc.band = band;
        ui.UploadDoc(doc);
        ui.Submit(doc);
    }

    void UiBackend::DropHosted(const std::string& key) {
        if (!impl)
            return;
        if (const auto found = impl->hosted.find(key); found != impl->hosted.end()) {
            impl->DestroyMeshes(found->second.doc);
            impl->hosted.erase(found);
        }
    }

    float UiBackend::Unit() const {
        return impl ? impl->unit : 1;
    }

    void UiBackend::UnloadDocuments() {
        if (!impl)
            return;
        for (int slot : kUiDrawSlots)
            impl->Clear(slot);
        impl->DropTextures();
    }

    void UiBackend::ReloadTextures() {
        if (impl)
            impl->Reload();
    }
}
