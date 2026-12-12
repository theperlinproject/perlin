#include "client/features/mods/ModViews.hpp"
#include "client/features/mods/ModsInternal.hpp"
#include "network/NetherNet.hpp"
#include "client/features/mods/ModHost.hpp"

#include "client/systems/mods/ModManager.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/ui/HudRenderers.hpp"
#include "client/ui/ItemTooltip.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <thread>

namespace perlin {
    namespace {
        using Clock = std::chrono::steady_clock;
        namespace fs = std::filesystem;

        Clock::time_point After(int32_t ticks) {
            return Clock::now() + std::chrono::milliseconds(std::clamp(ticks, 1, 200) * 50);
        }

        constexpr size_t kMaxMeshVertices = 60000;
        constexpr size_t kMaxEntityRules = 512;
        constexpr size_t kMaxAttachedMeshes = 128;

        constexpr const char* kHudRenderers[] = {
            "heart_renderer",       "armor_renderer",        "hunger_renderer", "bubbles_renderer",
            "hotbar_renderer",      "progress_bar_renderer", "debug_renderer",  "chat_renderer",
            "mob_effects_renderer", "locator_bar",           "fire_renderer",   "subtitle_renderer",
            "cursor_renderer"};

        std::string ItemKey(const ui::HudItem& i) {
            return i.name + "|" + std::to_string(i.aux) + "|" + std::to_string(i.count) + "|" + i.customName;
        }

    }

    void ModHost::RegisterHudHooks() {
        using abi::Op;
        using abi::Status;
        using mods::CallContext;

        ui::SetHudElementFilter([this](std::string_view renderer, float& dx, float& dy) {
            std::lock_guard lock(modHooks.mutex);
            for (const auto& [plugin, elements] : modHooks.hud)
                for (const auto& [element, state] : elements) {
                    if (renderer != kHudRenderers[static_cast<int>(element)])
                        continue;
                    if (!state.visible)
                        return false;
                    dx += state.dx;
                    dy += state.dy;
                }
            return true;
        });

        ui::SetTooltipExtender([this](const ui::HudItem& item) {
            static std::string lastKey;
            static std::vector<std::string> lastLines;
            static Clock::time_point lastAt{};
            auto& mods = deps.manager;
            if (!mods.Wants(abi::Event::Tooltip))
                return std::vector<std::string>{};
            const std::string key = ItemKey(item);
            if (key == lastKey && Clock::now() - lastAt < std::chrono::milliseconds(250))
                return lastLines;
            {
                std::lock_guard lock(modHooks.mutex);
                modHooks.tooltipLines.clear();
            }
            abi::EventTooltip e;
            e.item = mods::ToItem(item);
            abi::Writer w;
            w.write(e);
            mods.Dispatch(abi::Event::Tooltip, w, 20.0);
            std::lock_guard lock(modHooks.mutex);
            lastKey = key;
            lastAt = Clock::now();
            lastLines = std::move(modHooks.tooltipLines);
            modHooks.tooltipLines.clear();
            return lastLines;
        });

        scope.Register(Op::HudElementSet, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const abi::HudElementState s = r.read<abi::HudElementState>();
            const int index = static_cast<int>(s.element);
            if (!r.Ok() || index < 0 || index >= static_cast<int>(std::size(kHudRenderers)) ||
                !std::isfinite(s.dx) || !std::isfinite(s.dy))
                return Status::BadArguments;
            {
                std::lock_guard lock(modHooks.mutex);
                auto& mine = modHooks.hud[ctx.plugin];
                if (s.visible && s.dx == 0 && s.dy == 0)
                    mine.erase(s.element);
                else
                    mine[s.element] = s;
            }
            ui::BumpHudFilter();
            return Status::Ok;
        });

        scope.Register(Op::DebugLines, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            abi::DebugLinesData d = r.read<abi::DebugLinesData>();
            if (!r.Ok() || d.left.size() + d.right.size() > 64)
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            if (d.left.empty() && d.right.empty())
                modHooks.debug.erase(ctx.plugin);
            else
                modHooks.debug[ctx.plugin] = std::move(d);
            return Status::Ok;
        });
    }

    void ModHost::RegisterRenderHooks() {
        using abi::Op;
        using abi::Status;
        using mods::CallContext;

        scope.Register(Op::FogSet, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::FogOverride f = r.read<abi::FogOverride>();
            if (!r.Ok() || !std::isfinite(f.start) || !std::isfinite(f.end))
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            modHooks.fog = {After(f.ticks), f};
            return Status::Ok;
        });

        scope.Register(Op::ScreenTint, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            abi::ScreenTintData t = r.read<abi::ScreenTintData>();
            if (!r.Ok() || !std::isfinite(t.vignette))
                return Status::BadArguments;
            t.vignette = std::clamp(t.vignette, 0.0f, 1.0f);
            std::lock_guard lock(modHooks.mutex);
            modHooks.tint = {After(t.ticks), t};
            return Status::Ok;
        });

        scope.Register(Op::EntityRenderOverride, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            abi::EntityOverride o = r.read<abi::EntityOverride>();
            if (!r.Ok() || (o.entity == 0 && o.type.empty()) || o.texture.size() > 256 ||
                o.nameText.size() > 256)
                return Status::BadArguments;
            if (!std::isfinite(o.scaleX) || !std::isfinite(o.scaleY) || !std::isfinite(o.scaleZ))
                return Status::BadArguments;
            o.scaleX = std::clamp(o.scaleX, 0.01f, 16.0f);
            o.scaleY = std::clamp(o.scaleY, 0.01f, 16.0f);
            o.scaleZ = std::clamp(o.scaleZ, 0.01f, 16.0f);
            if (!o.type.contains(':') && !o.type.empty())
                o.type = "minecraft:" + o.type;
            const std::string key = o.entity ? "id:" + std::to_string(o.entity) : "type:" + o.type;
            std::lock_guard lock(modHooks.mutex);
            auto& mine = modHooks.entities[ctx.plugin];
            if (!mine.contains(key) && mine.size() >= kMaxEntityRules)
                return Status::Failed;
            mine[key] = {After(o.ticks), std::move(o)};
            return Status::Ok;
        });

        scope.Register(Op::WorldMesh, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            abi::WorldMeshData m = r.read<abi::WorldMeshData>();
            if (!r.Ok() || m.id.empty() || m.id.size() > 64 || m.triangles.size() > kMaxMeshVertices ||
                m.triangles.size() % 3)
                return Status::BadArguments;
            for (const abi::MeshVertex& v : m.triangles)
                if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
                    return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            modHooks.meshes[ctx.plugin + "/" + m.id] = {After(m.ticks), std::move(m)};
            return Status::Ok;
        });

        scope.Register(Op::WorldMeshClear, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const std::string id = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            modHooks.meshes.erase(ctx.plugin + "/" + id);
            return Status::Ok;
        });

        scope.Register(Op::ClientTime, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            abi::ClientTimeData d = r.read<abi::ClientTimeData>();
            if (!r.Ok())
                return Status::BadArguments;
            d.timeOfDay = std::clamp(d.timeOfDay, 0, 23999);
            std::lock_guard lock(modHooks.mutex);
            modHooks.time = {d.enabled ? After(d.ticks) : Clock::time_point{}, d};
            return Status::Ok;
        });

        scope.Register(Op::ClientWeather, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            abi::ClientWeatherData d = r.read<abi::ClientWeatherData>();
            if (!r.Ok() || !std::isfinite(d.rain) || !std::isfinite(d.thunder))
                return Status::BadArguments;
            d.rain = std::clamp(d.rain, 0.0f, 1.0f);
            d.thunder = std::clamp(d.thunder, 0.0f, 1.0f);
            std::lock_guard lock(modHooks.mutex);
            modHooks.weather = {d.enabled ? After(d.ticks) : Clock::time_point{}, d};
            return Status::Ok;
        });

        scope.Register(Op::BlockOutline, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::BlockOutlineData d = r.read<abi::BlockOutlineData>();
            if (!r.Ok())
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            modHooks.outline = {After(d.ticks), d};
            return Status::Ok;
        });

        scope.Register(Op::ViewModel, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            abi::ViewModelData d = r.read<abi::ViewModelData>();
            if (!r.Ok())
                return Status::BadArguments;
            for (float* v : {&d.swingSpeed, &d.scale, &d.bobStrength, &d.armX, &d.armY, &d.armZ, &d.armRotX,
                             &d.armRotY, &d.armRotZ, &d.armScale, &d.itemX, &d.itemY, &d.itemZ, &d.itemRotX,
                             &d.itemRotY, &d.itemRotZ, &d.itemScale})
                if (!std::isfinite(*v))
                    return Status::BadArguments;
            d.swingSpeed = std::clamp(d.swingSpeed, 0.1f, 10.0f);
            d.scale = std::clamp(d.scale, 0.05f, 8.0f);
            d.armScale = std::clamp(d.armScale, 0.05f, 8.0f);
            d.itemScale = std::clamp(d.itemScale, 0.05f, 8.0f);
            d.bobStrength = std::clamp(d.bobStrength, 0.0f, 10.0f);
            for (float* v : {&d.armX, &d.armY, &d.armZ, &d.armRotX, &d.armRotY, &d.armRotZ, &d.itemX,
                             &d.itemY, &d.itemZ, &d.itemRotX, &d.itemRotY, &d.itemRotZ})
                *v = std::clamp(*v, -360.0f, 360.0f);
            std::lock_guard lock(modHooks.mutex);
            modHooks.viewModel = {After(d.ticks), d};
            return Status::Ok;
        });

        scope.Register(Op::EntityMesh, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            abi::EntityMeshData m = r.read<abi::EntityMeshData>();
            if (!r.Ok() || m.id.empty() || m.id.size() > 64 || m.triangles.size() > kMaxMeshVertices ||
                m.triangles.size() % 3)
                return Status::BadArguments;
            for (const abi::MeshVertex& v : m.triangles)
                if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
                    return Status::BadArguments;
            const std::string key = ctx.plugin + "/" + m.id;
            std::lock_guard lock(modHooks.mutex);
            if (!modHooks.attachedMeshes.contains(key) &&
                modHooks.attachedMeshes.size() >= kMaxAttachedMeshes)
                return Status::Failed;
            modHooks.attachedMeshes[key] = {After(m.ticks), std::move(m)};
            return Status::Ok;
        });

        scope.Register(Op::EntityMeshClear, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const std::string id = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            modHooks.attachedMeshes.erase(ctx.plugin + "/" + id);
            return Status::Ok;
        });

        scope.Register(Op::FrameLimit, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            abi::FrameLimitData f = r.read<abi::FrameLimitData>();
            if (!r.Ok() || f.fps < 0 || f.unfocusedFps < 0)
                return Status::BadArguments;
            f.fps = std::min(f.fps, 1000);
            f.unfocusedFps = std::min(f.unfocusedFps, 1000);
            std::lock_guard lock(modHooks.mutex);
            if (f.fps == 0 && f.unfocusedFps == 0)
                modHooks.frame.erase(ctx.plugin);
            else
                modHooks.frame[ctx.plugin] = f;
            return Status::Ok;
        });
    }

    void ModHost::RegisterScreenHooks() {
        using abi::Op;
        using abi::Status;
        using mods::CallContext;

        scope.Register(Op::WindowState, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::WindowInfo info;
            {
                std::lock_guard lock(modHooks.mutex);
                info.focused = modHooks.windowFocused;
                info.minimized = modHooks.windowMinimized;
            }
            info.width = modFbW.load();
            info.height = modFbH.load();
            w.write(info);
            return Status::Ok;
        });

#if PERLIN_API_REVISION >= 8
        scope.Handle<Op::CustomScreenGet>([this](CallContext& ctx) {
            std::lock_guard lock(modHooks.mutex);
            abi::CustomScreenState out;
            out.open = modHooks.customOpen;
            out.owned = out.open && modHooks.customOwner == ctx.plugin;
            if (out.owned)
                out.title = modHooks.customTitle;
            out.guiWidth = modGuiW;
            out.guiHeight = modGuiH;
            return out;
        });
        scope.Handle<Op::CustomScreenButtonsReplace>(
            [this](CallContext& ctx, const abi::CustomScreenButtonsReplaceRequest& req) {
                if (req.buttons.size() > 32)
                    return Status::BadArguments;
                std::set<std::string> ids;
                for (const auto& d : req.buttons) {
                    if (d.screen != abi::Screen::Custom || d.id.empty() || d.id.size() > 64 ||
                        d.label.size() > 128 || d.x < -32768 || d.x > 32768 || d.y < -32768 || d.y > 32768 ||
                        d.width <= 0 || d.width > 32768 || d.height <= 0 || d.height > 32768 ||
                        !ids.insert(d.id).second)
                        return Status::BadArguments;
                }
                std::lock_guard lock(modHooks.mutex);
                if (!modHooks.customOpen || modHooks.customOwner != ctx.plugin)
                    return Status::Unavailable;
                const auto other =
                    std::count_if(modHooks.buttons.begin(), modHooks.buttons.end(), [&](const auto& b) {
                        return b.plugin == ctx.plugin && b.def.screen != abi::Screen::Custom;
                    });
                if (other + req.buttons.size() > 32)
                    return Status::Failed;
                auto next = modHooks.buttons;
                std::erase_if(next, [&](const auto& b) {
                    return b.plugin == ctx.plugin && b.def.screen == abi::Screen::Custom;
                });
                for (const auto& d : req.buttons)
                    next.push_back({ctx.plugin, d});
                modHooks.buttons.swap(next);
                return Status::Ok;
            });
#endif
        scope.Register(Op::ScreenButtonAdd, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            abi::ScreenButtonDef def = r.read<abi::ScreenButtonDef>();
            if (!r.Ok() || def.id.empty() || def.id.size() > 64 || def.label.size() > 128 || def.width <= 0 ||
                def.height <= 0)
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            auto& list = modHooks.buttons;
            std::erase_if(list, [&](const ModHooks::Button& b) {
                return b.plugin == ctx.plugin && b.def.id == def.id;
            });
            if (std::ranges::count_if(list, [&](const ModHooks::Button& b) {
                    return b.plugin == ctx.plugin;
                }) >= 32)
                return Status::Failed;
            list.push_back({ctx.plugin, std::move(def)});
            return Status::Ok;
        });

        scope.Register(Op::ScreenButtonRemove, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const std::string id = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            std::erase_if(modHooks.buttons, [&](const ModHooks::Button& b) {
                return b.plugin == ctx.plugin && b.def.id == id;
            });
            return Status::Ok;
        });

        scope.Register(Op::ScreenOpenCustom, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const std::string title = r.str();
            if (!r.Ok() || title.size() > 128)
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            if (modHooks.customOpen && modHooks.customOwner != ctx.plugin)
                return Status::Unavailable;
            if (!modHooks.customOpen) {
                modHooks.customFocus.clear();
                modHooks.customTabDown = deps.input.IsKeyDown(Key::Tab);
                modHooks.customActivateDown =
                    deps.input.IsKeyDown(Key::Enter) || deps.input.IsKeyDown(Key::Space);
            }
            modHooks.customOpen = true;
            modHooks.customOwner = ctx.plugin;
            modHooks.customTitle = title;
            return Status::Ok;
        });

        scope.Register(Op::TooltipAppend, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const std::vector<std::string> lines = r.read<std::vector<std::string>>();
            if (!r.Ok() || lines.size() > 16)
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            for (const std::string& l : lines)
                modHooks.tooltipLines.push_back(l.substr(0, 200));
            return Status::Ok;
        });

        scope.Register(Op::LoadingOverlay, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const abi::LoadingOverlayData d = r.read<abi::LoadingOverlayData>();
            if (!r.Ok())
                return Status::BadArguments;
            std::lock_guard lock(modHooks.mutex);
            if (d.hidden)
                modHooks.loadingHidden.insert(ctx.plugin);
            else
                modHooks.loadingHidden.erase(ctx.plugin);
            return Status::Ok;
        });
    }

    void ModHost::RegisterWorldHooks() {
        using abi::Op;
        using abi::Status;
        using mods::CallContext;

        scope.Register(Op::SkinOverride, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            abi::SkinOverrideData d = r.read<abi::SkinOverrideData>();
            if (!r.Ok() || d.player.size() > 64 || d.png.size() > (1u << 20))
                return Status::BadArguments;
            if (!d.png.empty()) {
                Texture t;
                if (!LoadTextureMemory(d.png.data(), d.png.size(), t) || t.width != 64 ||
                    (t.height != 64 && t.height != 32))
                    return Status::BadArguments;
            }
            std::lock_guard lock(modHooks.mutex);
            if (d.png.empty())
                modHooks.skins.erase(d.player);
            else
                modHooks.skins[d.player] = std::move(d);
            modHooks.skinSerial++;
            return Status::Ok;
        });

        scope.Register(Op::AmbientSound, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            abi::AmbientSoundData d = r.read<abi::AmbientSoundData>();
            if (!r.Ok() || d.id.empty() || d.id.size() > 64 || d.sound.empty() || d.sound.size() > 128 ||
                !std::isfinite(d.volume) || !std::isfinite(d.pitch))
                return Status::BadArguments;
            d.volume = std::clamp(d.volume, 0.0f, 4.0f);
            d.pitch = std::clamp(d.pitch, 0.1f, 4.0f);
            const std::string key = ctx.plugin + "/" + d.id;
            std::lock_guard lock(modHooks.mutex);
            if (!d.play) {
                if (const auto it = modHooks.ambient.find(key); it != modHooks.ambient.end()) {
                    deps.sounds.Stop(it->second.sound);
                    modHooks.ambient.erase(it);
                }
            } else {
                modHooks.ambient[key] = std::move(d);
            }
            return Status::Ok;
        });

        scope.Register(Op::ServerPing, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            const abi::ServerPingRequest q = r.read<abi::ServerPingRequest>();
            if (!r.Ok() || q.host.empty() || q.host.size() > 253 || q.port == 0)
                return Status::BadArguments;
            const uint32_t id = modHooks.nextPing++;
            deps.tasks.Run([this, plugin = ctx.plugin, q, id] {
                const auto start = Clock::now();
                std::string error;
                NetherNetServerInfo info;
                const bool https = q.host != "localhost" && q.host != "127.0.0.1" && q.host != "::1";
                SignalingRoute route{q.port, static_cast<uint16_t>(https && q.port == 19132 ? 443 : 0),
                                     https};
                abi::EventServerPing e;
                e.id = id;
                e.ok = NetherNet::Probe(q.host, route, info, error, 3);
                e.latencyMs = std::chrono::duration<float, std::milli>(Clock::now() - start).count();
                if (e.ok) {
                    e.motd = info.name;
                    e.protocol = info.protocol;
                    e.version = info.version;
                    e.players = info.players;
                    e.maxPlayers = info.maxPlayers;
                }
                std::lock_guard lock(modHooks.mutex);
                modHooks.pings.emplace_back(plugin, std::move(e));
            });
            w.write(id);
            return Status::Ok;
        });

        scope.Register(Op::PackRegister, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const abi::PackRegistration p = r.read<abi::PackRegistration>();
            if (!r.Ok() || p.path.empty() || p.path.size() > 256 || p.path.contains("..") ||
                fs::path(p.path).is_absolute())
                return Status::BadArguments;
            const std::string full = (fs::path(ctx.storageRoot) / p.path).lexically_normal().string();
            std::error_code ec;
            if (p.enabled && !fs::exists(full, ec))
                return Status::NotFound;
            {
                std::lock_guard lock(modHooks.mutex);
                auto& packs = modHooks.packs;
                const auto it = std::ranges::find(packs, std::make_pair(ctx.plugin, full));
                if (p.enabled == (it != packs.end()))
                    return Status::Ok;
                if (p.enabled)
                    packs.emplace_back(ctx.plugin, full);
                else
                    packs.erase(it);
            }
            scope.PostMain([this] {
                deps.applyTexturePacks();
            });
            return Status::Ok;
        });

        scope.Register(Op::ShaderPackSet, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const std::string name = r.str();
            if (!r.Ok() || name.size() > 128 || name.contains("..") || name.contains('/'))
                return Status::BadArguments;
            scope.PostMain([this, name] {
                deps.options.shaderPack = name;
                deps.applyShaderPack();
            });
            return Status::Ok;
        });

        scope.Register(Op::ParticleSpawn, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            abi::ParticleRequest p = r.read<abi::ParticleRequest>();
            if (!r.Ok() || p.name.empty() || p.name.size() > 128 || !std::isfinite(p.x) ||
                !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(p.spread))
                return Status::BadArguments;
            p.count = std::clamp(p.count, 1, 64);
            p.spread = std::clamp(p.spread, 0.0f, 8.0f);
            std::lock_guard lock(modHooks.mutex);
            if (modHooks.particles.size() < 256)
                modHooks.particles.push_back(std::move(p));
            return Status::Ok;
        });
    }

    void ModHost::SetupModHooks() {
        RegisterHudHooks();
        RegisterRenderHooks();
        RegisterScreenHooks();
        RegisterWorldHooks();
    }

    void ModHost::DropModHooks(const std::string& plugin) {
        bool hudChanged = false, packsChanged = false;
        {
            std::lock_guard lock(modHooks.mutex);
            hudChanged = modHooks.hud.erase(plugin) > 0;
            modHooks.debug.erase(plugin);
            modHooks.entities.erase(plugin);
            std::erase_if(modHooks.meshes, [&](const auto& m) {
                return m.first.starts_with(plugin + "/");
            });
            std::erase_if(modHooks.attachedMeshes, [&](const auto& m) {
                return m.first.starts_with(plugin + "/");
            });
            modHooks.frame.erase(plugin);
            std::erase_if(modHooks.buttons, [&](const ModHooks::Button& b) {
                return b.plugin == plugin;
            });
            if (modHooks.customOwner == plugin)
                modHooks.customOpen = false;
            modHooks.loadingHidden.erase(plugin);
            for (auto it = modHooks.ambient.begin(); it != modHooks.ambient.end();)
                if (it->first.starts_with(plugin + "/")) {
                    deps.sounds.Stop(it->second.sound);
                    it = modHooks.ambient.erase(it);
                } else {
                    ++it;
                }
            packsChanged = std::erase_if(modHooks.packs, [&](const auto& p) {
                               return p.first == plugin;
                           }) > 0;
        }
        DropModExtra(plugin);
        DropModRev2(plugin);
        if (hudChanged)
            ui::BumpHudFilter();
        if (packsChanged)
            deps.applyTexturePacks();
    }

}
