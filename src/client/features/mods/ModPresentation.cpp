#include "client/features/mods/ModHost.hpp"
#include "client/features/mods/ModTiming.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/mods/PresentationOverrides.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "world/level/Dimension.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perlin {
    namespace {
        using Clock = std::chrono::steady_clock;
        void ToRgba(uint32_t argb, float out[4]) {
            out[0] = ((argb >> 16) & 0xFF) / 255.0f;
            out[1] = ((argb >> 8) & 0xFF) / 255.0f;
            out[2] = (argb & 0xFF) / 255.0f;
            out[3] = ((argb >> 24) & 0xFF) / 255.0f;
        }

        uint32_t ArgbToAbgr(uint32_t c) {
            return (c & 0xFF00FF00u) | ((c >> 16) & 0xFFu) | ((c & 0xFFu) << 16);
        }

    }
    void ModHost::ApplyModDebugLines(std::vector<std::string>& left, std::vector<std::string>& right) {
        if (mods::showPluginStats) {
            const auto now = Clock::now();
            if (now >= nextPluginStats) {
                nextPluginStats = now + std::chrono::milliseconds(250);
                pluginStats = {"Mods (F3+M) | last event | count | last / avg / peak (ms)"};
                for (const auto& mod : deps.manager.List()) {
                    if (!mod.enabled)
                        continue;
                    if (pluginStats.size() > 12) {
                        pluginStats.emplace_back("...");
                        break;
                    }
                    char stats[128];
                    std::snprintf(stats, sizeof(stats), " | %llu | %.2f / %.2f / %.2f",
                                  static_cast<unsigned long long>(mod.observedEvents), mod.lastEventMs,
                                  mod.averageEventMs, mod.peakEventMs);
                    const std::string event(abi::SnakeName(static_cast<abi::Event>(mod.lastEventId)));
                    pluginStats.push_back(mod.name.substr(0, 40) + " " + mod.state + " | " +
                                          (event.empty() ? "-" : event) + stats);
                    if (!mod.error.empty())
                        pluginStats.push_back(mod.error.substr(0, 100));
                }
            }
            right.insert(right.end(), pluginStats.begin(), pluginStats.end());
        }
        std::lock_guard lock(modHooks.mutex);
        for (const auto& [plugin, d] : modHooks.debug) {
            left.insert(left.end(), d.left.begin(), d.left.end());
            right.insert(right.end(), d.right.begin(), d.right.end());
        }
    }

    std::optional<abi::ItemPhysicsData> ModHost::ActiveItemPhysics() const {
        std::lock_guard lock(modHooks.mutex);
        const auto& [until, d] = modHooks.itemPhysics;
        if (mods::OverrideNow() >= until || !d.enabled)
            return std::nullopt;
        return d;
    }

    std::optional<abi::HurtColorData> ModHost::ActiveHurtColor() const {
        std::lock_guard lock(modHooks.mutex);
        const auto& [until, d] = modHooks.hurtColor;
        if (mods::OverrideNow() >= until || !d.enabled)
            return std::nullopt;
        return d;
    }
    std::optional<abi::HotbarSelectionData> ModHost::ActiveHotbarSelection() const {
        std::lock_guard lock(modHooks.mutex);
        const auto& [until, d] = modHooks.hotbarSelection;
        if (mods::OverrideNow() >= until || !d.enabled)
            return std::nullopt;
        return d;
    }

#if PERLIN_API_REVISION >= 24
    std::optional<abi::GlintOverrideData> ModHost::ActiveGlintOverride() const {
        std::lock_guard lock(modHooks.mutex);
        const auto& [until, d] = modHooks.glintOverride;
        if (mods::OverrideNow() >= until || !d.enabled)
            return std::nullopt;
        return d;
    }
#endif

    void ModHost::ApplyModFog(FogState& fog) {
        std::lock_guard lock(modHooks.mutex);
        const auto& [until, f] = modHooks.fog;
        if (mods::OverrideNow() >= until)
            return;
        if (!f.enabled) {
            fog.environmentalStart = fog.renderDistanceStart = 1e6f;
            fog.environmentalEnd = fog.renderDistanceEnd = 1e6f + 1.0f;
            return;
        }
        if (f.start >= 0)
            fog.environmentalStart = f.start;
        if (f.end >= 0)
            fog.environmentalEnd = std::max(f.end, fog.environmentalStart + 0.01f);
        if (f.color) {
            float c[4];
            ToRgba(f.color, c);
            fog.color = glm::vec4(c[0], c[1], c[2], fog.color.w);
        }
    }

    int ModHost::ModFrameLimit(int fps) const {
        const auto& hooks = modHooks;
        std::lock_guard lock(hooks.mutex);
        if (hooks.frame.empty())
            return fps;
        const bool away = !hooks.windowFocused || hooks.windowMinimized;
        int limit = 0;
        for (const auto& [plugin, f] : hooks.frame) {
            const int want = away && f.unfocusedFps > 0 ? f.unfocusedFps : f.fps;
            if (want > 0)
                limit = limit == 0 ? want : std::min(limit, want);
        }
        if (limit == 0)
            return fps;
        return fps > 0 ? std::min(fps, limit) : limit;
    }

    bool ModHost::DispatchModInteract(abi::InteractKind kind, int x, int y, int z, int face,
                                      uint64_t entity) {
        auto& mm = deps.manager;
        if (!mm.Wants(abi::Event::Interact))
            return false;
        abi::Writer w;
        const int blockFace =
            std::clamp(face, static_cast<int>(abi::Face::Down), static_cast<int>(abi::Face::East));
        w.write(abi::EventInteract{kind, x, y, z, static_cast<abi::Face>(blockFace), entity});
        return mm.Dispatch(abi::Event::Interact, w, 20.0);
    }

    bool ModHost::DispatchModSlotClick(int slot, bool right, bool shift) {
        auto& mm = deps.manager;
        if (!mm.Wants(abi::Event::SlotClick))
            return false;
        abi::Writer w;
        w.write(abi::EventSlotClick{slot, right, shift});
        return mm.Dispatch(abi::Event::SlotClick, w, 20.0);
    }

    bool ModHost::DispatchModToast(const std::string& title, const std::string& body) {
        auto& mm = deps.manager;
        if (!mm.Wants(abi::Event::Toast))
            return false;
        abi::Writer w;
        w.write(abi::EventToast{title, body});
        return mm.Dispatch(abi::Event::Toast, w, 20.0);
    }

    void ModHost::ApplyModSkins(std::vector<entity::Entity>& entities) {
        std::lock_guard lock(modHooks.mutex);
        if (modHooks.skins.empty())
            return;
        if (modSkinCacheSerial != modHooks.skinSerial) {
            modSkinCacheSerial = modHooks.skinSerial;
            modSkinCache.clear();
            composedModSkins.clear();
            for (const auto& [player, d] : modHooks.skins) {
                Texture t;
                if (!LoadTextureMemory(d.png.data(), d.png.size(), t))
                    continue;
                UpgradeLegacySkinTexture(t);
                auto skin = std::make_shared<entity::SkinData>();
                skin->skinId = "mod:" + player;
                skin->skinWidth = t.width;
                skin->skinHeight = t.height;
                skin->skinRgba = std::move(t.pixels);
                ValidateSkinAlpha(skin->skinRgba, skin->skinWidth, skin->skinHeight, false);
                skin->slim = d.slim;
                modSkinCache[player] = std::move(skin);
            }
        }
        for (entity::Entity& e : entities) {
            if (!e.isPlayer || (e.isSelf && e.javaEdition))
                continue;
            const auto it = modSkinCache.find(e.isSelf ? std::string() : e.name);
            if (it == modSkinCache.end())
                continue;
            if (!e.skin || e.skin->capeRgba.empty()) {
                e.skin = it->second;
                continue;
            }
            // Compose once for this source skin and override, not once per frame.
            const auto key = std::make_pair(e.skin->serial, it->second->serial);
            auto& cached = composedModSkins[key];
            if (!cached) {
                auto skin = std::make_shared<entity::SkinData>(*it->second);
                skin->serial = entity::NextSkinSerial();
                skin->capeWidth = e.skin->capeWidth;
                skin->capeHeight = e.skin->capeHeight;
                skin->capeRgba = e.skin->capeRgba;
                cached = std::move(skin);
            }
            e.skin = cached;
        }
        if (composedModSkins.size() > 256)
            std::erase_if(composedModSkins, [](const auto& pair) {
                return pair.second.use_count() == 1;
            });
    }

    void ModHost::PrepareModRender(entity::EntityRenderer::FrameIn& in) {
        const auto now = mods::OverrideNow();
        modFrameMeshes.clear();
        modFrameAttached.clear();
        modFrameStyles.clear();
        modFrameTypeStyles.clear();
        std::lock_guard lock(modHooks.mutex);
        for (auto& [plugin, rules] : modHooks.entities) {
            std::erase_if(rules, [&](const auto& r) {
                return now >= r.second.until;
            });
            for (const auto& [key, rule] : rules) {
                const abi::EntityOverride& o = rule.rule;
                entity::EntityRenderer::FrameIn::ModStyle style;
                style.hidden = o.hidden;
                style.scale = glm::vec3(o.scaleX, o.scaleY, o.scaleZ);
                ToRgba(o.tint, style.tint);
                style.texture = o.texture;
                style.nameTag = o.nameTag;
                style.nameText = o.nameText;
                if (o.entity)
                    modFrameStyles[o.entity] = std::move(style);
                else
                    modFrameTypeStyles[o.type] = std::move(style);
            }
        }
        std::erase_if(modHooks.entities, [](const auto& p) {
            return p.second.empty();
        });
        StyleModActors();
        PrepareModBones(in);
        if (!modFrameStyles.empty() || !modFrameTypeStyles.empty())
            // The local player is drawn under an id of its own.
            in.modStyle = [this, own = modLive ? modLive->Movement().RuntimeId() : 0](
                              const entity::Entity& e) -> const entity::EntityRenderer::FrameIn::ModStyle* {
                if (const auto it = modFrameStyles.find(e.isSelf ? own : e.runtimeId);
                    it != modFrameStyles.end())
                    return &it->second;
                if (const auto it = modFrameTypeStyles.find(e.type); it != modFrameTypeStyles.end())
                    return &it->second;
                return nullptr;
            };

        std::erase_if(modHooks.meshes, [&](const auto& m) {
            return now >= m.second.until;
        });
        for (const auto& [key, mesh] : modHooks.meshes) {
            const abi::WorldMeshData& m = mesh.data;
            if (m.triangles.empty())
                continue;
            entity::EntityRenderer::FrameIn::ModMesh out;
            out.origin = glm::dvec3(m.triangles.front().x, m.triangles.front().y, m.triangles.front().z);
            out.depthTest = m.depthTest && m.stage != abi::RenderStage::Overlay;
            if (m.texture) {
                const std::string plugin = key.substr(0, key.find('/'));
                const auto tex = modGfxTextures.find(plugin + "/" + std::to_string(m.texture));
                out.texture = tex != modGfxTextures.end() ? tex->second.gpu : 0;
            }
            out.vertices.reserve(m.triangles.size());
            for (const abi::MeshVertex& v : m.triangles)
                out.vertices.push_back(
                    {static_cast<float>(v.x - out.origin.x), static_cast<float>(v.y - out.origin.y),
                     static_cast<float>(v.z - out.origin.z), ArgbToAbgr(v.color), v.u, v.v});
            modFrameMeshes.push_back(std::move(out));
        }
        std::erase_if(modHooks.beams, [&](const auto& entry) {
            return now >= entry.second.until;
        });
        for (const auto& [key, entry] : modHooks.beams) {
            const auto& b = entry.data;
            const glm::dvec3 start(b.x1, b.y1, b.z1), end(b.x2, b.y2, b.z2);
            const glm::dvec3 delta = end - start;
            if (glm::dot(delta, delta) < 1e-12)
                continue;
            const auto count = std::max(1u, b.segments);
            auto& out = modFrameMeshes.emplace_back();
            out.origin = start;
            out.vertices.reserve(6 * count);
            auto color = ArgbToAbgr(b.color);
            if (in.light && b.emissive < 1) {
                const auto light =
                    glm::clamp(glm::mix(in.light((start + end) * 0.5), glm::vec3(1), b.emissive), 0.f, 1.f);
                for (int i = 0; i < 3; ++i) {
                    const auto shift = 8 * i;
                    color = (color & ~(255u << shift)) |
                            (uint32_t(((color >> shift) & 255u) * light[i]) << shift);
                }
            }
            glm::dvec3 prevLeft(0), prevRight(0), side(0);
            for (uint32_t i = 0; i <= count; ++i) {
                const double t = double(i) / count;
                auto point = delta * t;
                point.y -= 4 * b.sag * t * (1 - t);
                auto tangent = delta;
                tangent.y -= 4 * b.sag * (1 - 2 * t);
                auto normal = glm::cross(tangent, in.camera - start - point);
                if (glm::dot(normal, normal) < 1e-14)
                    normal = glm::cross(delta, std::abs(delta.y) > std::abs(delta.x) ? glm::dvec3(1, 0, 0)
                                                                                     : glm::dvec3(0, 1, 0));
                if (glm::dot(normal, side) < 0)
                    normal = -normal;
                side = glm::normalize(normal) * (0.5 * b.width);
                const auto left = point - side, right = point + side;
                if (i) {
                    auto vertex = [&](glm::dvec3 v) {
                        out.vertices.push_back({float(v.x), float(v.y), float(v.z), color, 0, 0});
                    };
                    vertex(prevLeft);
                    vertex(prevRight);
                    vertex(right);
                    vertex(prevLeft);
                    vertex(right);
                    vertex(left);
                }
                prevLeft = left;
                prevRight = right;
            }
        }
        if (!modFrameMeshes.empty())
            in.modMeshes = &modFrameMeshes;

        std::erase_if(modHooks.attachedMeshes, [&](const auto& m) {
            return now >= m.second.until;
        });
        for (const auto& [key, mesh] : modHooks.attachedMeshes) {
            const abi::EntityMeshData& m = mesh.data;
            if (m.triangles.empty())
                continue;
            entity::EntityRenderer::FrameIn::AttachedMesh out;
            out.entity = m.entity;
            out.anchor = static_cast<int>(m.anchor);
            out.depthTest = m.depthTest;
            out.hideInFirstPerson = m.hideInFirstPerson;
            if (m.texture) {
                const std::string plugin = key.substr(0, key.find('/'));
                const auto tex = modGfxTextures.find(plugin + "/" + std::to_string(m.texture));
                out.texture = tex != modGfxTextures.end() ? tex->second.gpu : 0;
            }
            out.vertices.reserve(m.triangles.size());
            for (const abi::MeshVertex& v : m.triangles)
                out.vertices.push_back({static_cast<float>(v.x), static_cast<float>(v.y),
                                        static_cast<float>(v.z), ArgbToAbgr(v.color), v.u, v.v});
            const auto first = modFrameAttached.size();
            for (const auto& [id, entry] : modHooks.springs) {
                const auto& s = entry.data;
                if (s.meshId != m.id || key != id.first + "/" + s.meshId)
                    continue;
                // Move the geometry for the common case of a single attachment.
                auto& a = first == modFrameAttached.size()
                              ? modFrameAttached.emplace_back(std::move(out))
                              : modFrameAttached.emplace_back(modFrameAttached[first]);
                a.entity = modLive && s.actor == modLive->Movement().RuntimeId() ? 0 : s.actor;
                a.bone = s.bone;
                a.offset = {s.offsetX, s.offsetY, s.offsetZ};
                a.stiffness = s.stiffness;
                a.damping = s.damping;
                a.gravity = s.gravityScale;
                a.maxAngle = glm::radians(s.maxAngleDeg);
                a.spring = entry.motion;
            }
            if (first == modFrameAttached.size())
                modFrameAttached.push_back(std::move(out));
        }
        if (!modFrameAttached.empty())
            in.attachedMeshes = &modFrameAttached;
    }

    bool ModHost::ModClientTime(double& worldTicks) {
        std::lock_guard lock(modHooks.mutex);
        if (mods::OverrideNow() >= modHooks.time.first)
            return false;

        worldTicks = std::floor(worldTicks / kTicksPerDay) * kTicksPerDay + modHooks.time.second.timeOfDay;
        return true;
    }

    bool ModHost::ModClientWeather(float& rain, float& thunder) {
        std::lock_guard lock(modHooks.mutex);
        if (mods::OverrideNow() >= modHooks.weather.first)
            return false;
        const abi::ClientWeatherData& w = modHooks.weather.second;
        rain = w.rain;
        thunder = w.thunder * w.rain;
        return true;
    }

    bool ModHost::ModClientPrecipitation(int& kind, float& intensity) {
#if PERLIN_API_REVISION >= 25
        std::lock_guard lock(modHooks.mutex);
        if (mods::OverrideNow() >= modHooks.precipitation.first)
            return false;
        const abi::ClientPrecipitationData& p = modHooks.precipitation.second;
        kind = static_cast<int>(p.kind);
        intensity = p.intensity;
        return kind != 0;
#else
        (void)kind;
        (void)intensity;
        return false;
#endif
    }

    HandSettings ModHost::ModHand() {
        HandSettings hand = deps.options.hand;
        if (deps.options.BetaAnimations())
            hand.bedrockRig = false;
        std::lock_guard lock(modHooks.mutex);
        if (mods::OverrideNow() >= modHooks.viewModel.first) {
            TuneModHand(hand);
            return hand;
        }
        const abi::ViewModelData& v = modHooks.viewModel.second;
        using F = abi::ViewModelField;
        if (v.fields.has(F::SwingSpeed))
            hand.swingSpeed = v.swingSpeed;
        if (v.fields.has(F::Scale))
            hand.scale = v.scale;
        if (v.fields.has(F::Bob))
            hand.bobStrength = v.bobStrength;
        if (v.fields.has(F::Visible))
            hand.show = v.visible;
        if (v.fields.has(F::Sway))
            hand.sway = v.sway;
        if (v.fields.has(F::Equip))
            hand.equipAnimation = v.equip;
        if (v.fields.has(F::LeftHanded))
            hand.leftHanded = v.leftHanded;
        if (v.fields.has(F::Arm)) {
            hand.armX = v.armX;
            hand.armY = v.armY;
            hand.armZ = v.armZ;
            hand.armRotX = v.armRotX;
            hand.armRotY = v.armRotY;
            hand.armRotZ = v.armRotZ;
            hand.armScale = v.armScale;
        }
        if (v.fields.has(F::Item)) {
            hand.itemX = v.itemX;
            hand.itemY = v.itemY;
            hand.itemZ = v.itemZ;
            hand.itemRotX = v.itemRotX;
            hand.itemRotY = v.itemRotY;
            hand.itemRotZ = v.itemRotZ;
            hand.itemScale = v.itemScale;
        }
        TuneModHand(hand);
        return hand;
    }

    std::optional<uint32_t> ModHost::ModOutline() {
        std::lock_guard lock(modHooks.mutex);
        if (mods::OverrideNow() >= modHooks.outline.first)
            return std::nullopt;
        const abi::BlockOutlineData& o = modHooks.outline.second;
        return o.hidden ? 0u : ArgbToAbgr(o.color);
    }

    void ModHost::DrawModTint(int fbW, int fbH) {
        abi::ScreenTintData t;
        {
            std::lock_guard lock(modHooks.mutex);
            if (mods::OverrideNow() >= modHooks.tint.first)
                return;
            t = modHooks.tint.second;
        }
        if (!deps.renderer || ((t.color >> 24) == 0 && t.vignette <= 0.0f))
            return;
        // The tint covers the edges that the interface leaves free too.
        int fullW = 0, fullH = 0;
        deps.renderer->FramebufferSize(fullW, fullH);
        const float w = static_cast<float>(std::max(fbW, fullW)),
                    h = static_cast<float>(std::max(fbH, fullH));
        std::vector<UiVertex> v;
        std::vector<uint32_t> idx;
        const auto quad = [&](float x0, float y0, float x1, float y1, uint32_t c00, uint32_t c10,
                              uint32_t c11, uint32_t c01) {
            const uint32_t base = static_cast<uint32_t>(v.size());
            v.push_back({x0, y0, 0, c00, 0, 0});
            v.push_back({x1, y0, 0, c10, 0, 0});
            v.push_back({x1, y1, 0, c11, 0, 0});
            v.push_back({x0, y1, 0, c01, 0, 0});
            for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                idx.push_back(base + i);
        };
        if (t.color >> 24) {
            const uint32_t c = ArgbToAbgr(t.color);
            quad(0, 0, w, h, c, c, c, c);
        }
        if (t.vignette > 0.0f) {
            const uint32_t dark = static_cast<uint32_t>(std::lround(t.vignette * 220.0f)) << 24, clear = 0;
            const float ew = w * 0.25f, eh = h * 0.25f;
            quad(0, 0, ew, h, dark, clear, clear, dark);
            quad(w - ew, 0, w, h, clear, dark, dark, clear);
            quad(0, 0, w, eh, dark, dark, clear, clear);
            quad(0, h - eh, w, h, clear, clear, dark, dark);
        }
        const uint32_t mesh = deps.renderer->UiCreateFrameMesh(v.data(), static_cast<uint32_t>(v.size()),
                                                               idx.data(), static_cast<uint32_t>(idx.size()));
        if (!mesh)
            return;
        UiDraw draw;
        draw.mesh = mesh;
        draw.premultiplied = false;
        draw.blend = 1;
        draw.wholeScreen = true;
        deps.renderer->UiSubmit(UiLayer::Gui, draw);
    }

    void ModHost::PumpModHooks(GameSession* live) {
        auto& mm = deps.manager;
        const auto now = Clock::now();

        static Clock::time_point lastSweep{};
        if (now - lastSweep > std::chrono::seconds(1)) {
            lastSweep = now;
            std::set<std::string> running, owners;
            for (const mods::ModInfo& info : mm.List())
                if (info.state == "running")
                    running.insert(info.name);
            {
                std::lock_guard lock(modHooks.mutex);
                for (const auto& p : modHooks.hud)
                    owners.insert(p.first);
                for (const auto& p : modHooks.debug)
                    owners.insert(p.first);
                for (const auto& p : modHooks.entities)
                    owners.insert(p.first);
                for (const auto& p : modHooks.frame)
                    owners.insert(p.first);
                for (const auto& b : modHooks.buttons)
                    owners.insert(b.plugin);
                for (const auto& p : modHooks.packs)
                    owners.insert(p.first);
                for (const auto& p : modHooks.loadingHidden)
                    owners.insert(p);
                for (const auto& m : modHooks.meshes)
                    owners.insert(m.first.substr(0, m.first.find('/')));
                for (const auto& a : modHooks.ambient)
                    owners.insert(a.first.substr(0, a.first.find('/')));
                if (modHooks.customOpen)
                    owners.insert(modHooks.customOwner);
            }
            for (const std::string& owner : owners)
                if (!running.contains(owner))
                    DropModHooks(owner);
        }

#if PERLIN_API_REVISION >= 15
        {
            std::optional<Deps::DiscordPresence> next;
            bool send = false;
            {
                std::lock_guard lock(modHooks.mutex);
                const auto& [until, d] = modHooks.discordPresence;
                const bool active = d.enabled && !d.appId.empty() && mods::OverrideNow() < until;
                if (!active) {
                    if (modHooks.discordLast.has_value()) {
                        modHooks.discordLast.reset();
                        send = true;
                    }
                } else {
                    Deps::DiscordPresence p{d.appId,      d.details,      d.state,     d.largeImage,
                                            d.largeText,  d.smallImage,   d.smallText, d.button1Label,
                                            d.button1Url, d.button2Label, d.button2Url};
                    if (!modHooks.discordLast || *modHooks.discordLast != p) {
                        modHooks.discordLast = p;
                        next = std::move(p);
                        send = true;
                    }
                }
            }
            if (send && deps.setDiscordPresence)
                deps.setDiscordPresence(next);
        }
#endif

        if (deps.window.Available()) {
            const bool focused = deps.window.Focused(), minimized = deps.window.Minimized();
            bool changed = false;
            {
                std::lock_guard lock(modHooks.mutex);
                changed = focused != modHooks.windowFocused || minimized != modHooks.windowMinimized;
                modHooks.windowFocused = focused;
                modHooks.windowMinimized = minimized;
            }
            if (changed && mm.Wants(abi::Event::WindowFocus)) {
                abi::Writer w;
                w.write(abi::EventWindow{focused, minimized});
                mm.Dispatch(abi::Event::WindowFocus, w);
            }
        }

        static bool wasIn = false;
        static int wasDim = -1;
        const bool in = live && live->Connection().InGame();
        const int dim = in ? live->World().DimensionId() : -1;
        if (wasIn && (!in || dim != wasDim))
            mm.Dispatch(abi::Event::LevelUnloaded);
        if (in && (!wasIn || dim != wasDim)) {
            abi::Writer w;
            w.write(abi::EventLevel{static_cast<abi::Dimension>(dim), deps.options.server});
            mm.Dispatch(abi::Event::LevelLoaded, w);
        }
        wasIn = in;
        wasDim = dim;

        std::vector<std::pair<std::string, abi::EventServerPing>> pings;
        std::vector<abi::ParticleRequest> particleQueue;
        std::vector<abi::AmbientSoundData> ambient;
        {
            std::lock_guard lock(modHooks.mutex);
            pings.swap(modHooks.pings);
            particleQueue.swap(modHooks.particles);
            for (const auto& a : modHooks.ambient)
                ambient.push_back(a.second);
        }
        for (auto& [plugin, e] : pings) {
            abi::Writer w;
            w.write(e);
            mm.DispatchTo(plugin, abi::Event::ServerPing, w);
        }

        static uint32_t seed = 0x9E3779B9u;
        const auto jitter = [&](float spread) {
            seed = seed * 1664525u + 1013904223u;
            return (static_cast<float>(seed >> 8) / 16777216.0f * 2.0f - 1.0f) * spread;
        };
        for (const abi::ParticleRequest& p : particleQueue)
            for (int i = 0; i < p.count; i++)
                deps.particles.SpawnNamed(p.name, glm::dvec3(p.x + jitter(p.spread), p.y + jitter(p.spread),
                                                             p.z + jitter(p.spread)));
        for (const abi::AmbientSoundData& a : ambient)
            if (!deps.audioEngine.Playing(a.sound))
                deps.sounds.PlayNamed(a.sound, glm::dvec3(deps.camera.x, deps.camera.y, deps.camera.z),
                                      a.volume, a.pitch, false);

        bool customOpen = false;
        std::string owner;
        {
            std::lock_guard lock(modHooks.mutex);
            customOpen = modHooks.customOpen;
            owner = modHooks.customOwner;
        }
        if (customOpen) {
            deps.input.SetTextMode(true);
            if (deps.input.IsKeyDown(Key::Escape)) {
                std::lock_guard lock(modHooks.mutex);
                modHooks.customOpen = false;
                customOpen = false;
            }
            if (!customOpen)
                ReturnKeyboard();
        }

        const abi::Screen screen = CurrentScreen();
        if (screen == abi::Screen::None)
            return;
        const float scale = static_cast<float>(modHud ? std::max(1, modHud->Scale()) : 1);
        const float mx = deps.input.MouseX() / scale, my = deps.input.MouseY() / scale;
        if (mm.Wants(abi::Event::ScreenRender)) {
            abi::Writer w;
            w.write(abi::EventScreenRender{screen, modGuiW, modGuiH, mx, my});
            if (screen == abi::Screen::Custom)
                mm.DispatchTo(owner, abi::Event::ScreenRender, w);
            else
                mm.Dispatch(abi::Event::ScreenRender, w);
        }
        std::vector<ModHooks::Button> buttons;
        {
            std::lock_guard lock(modHooks.mutex);
            for (const ModHooks::Button& b : modHooks.buttons)
                if (b.def.screen == screen && (screen != abi::Screen::Custom || b.plugin == owner))
                    buttons.push_back(b);
        }
        const auto containsPointer = [&mx, &my](const ModHooks::Button& button) {
            const auto& bounds = button.def;
            return mx >= bounds.x && mx < static_cast<float>(bounds.x) + bounds.width && my >= bounds.y &&
                   my < static_cast<float>(bounds.y) + bounds.height;
        };
        static bool wasDown = false;
        const bool down = deps.input.IsMouseDown(0);
        const bool clicked = down && !wasDown;
        wasDown = down;
        modScreenButtons.clear();
        std::string focused;
        bool activate = false;
        if (screen == abi::Screen::Custom) {
            std::lock_guard lock(modHooks.mutex);
            if (modHooks.customOpen && modHooks.customOwner == owner) {
                const bool tab = deps.input.IsKeyDown(Key::Tab),
                           action = deps.input.IsKeyDown(Key::Enter) || deps.input.IsKeyDown(Key::Space);
                auto it = std::find_if(buttons.begin(), buttons.end(), [&](const auto& b) {
                    return b.def.id == modHooks.customFocus;
                });
                if (tab && !modHooks.customTabDown && !buttons.empty()) {
                    if (deps.input.IsKeyDown(Key::Shift))
                        it = it == buttons.begin() || it == buttons.end() ? std::prev(buttons.end())
                                                                          : std::prev(it);
                    else if (it == buttons.end() || ++it == buttons.end())
                        it = buttons.begin();
                    modHooks.customFocus = it->def.id;
                }
                if (clicked) {
                    for (const auto& button : buttons) {
                        if (containsPointer(button)) {
                            modHooks.customFocus = button.def.id;
                            break;
                        }
                    }
                }
                focused = modHooks.customFocus;
                activate = action && !modHooks.customActivateDown && !clicked;
                modHooks.customTabDown = tab;
                modHooks.customActivateDown = action;
            }
        }
        bool fired = false;
        for (const ModHooks::Button& b : buttons) {
            const bool hover = containsPointer(b);
            const bool hasFocus = screen == abi::Screen::Custom && focused == b.def.id;
            modScreenButtons.push_back({b.def, hover || hasFocus});
            const bool pressed = (hover && clicked) || (hasFocus && activate);
            if (pressed && (!fired || screen != abi::Screen::Custom)) {
                fired = true;
                abi::Writer w;
                w.write(abi::EventScreenButton{b.def.id});
                mm.DispatchTo(b.plugin, abi::Event::ScreenButton, w);
            }
        }
    }

}
