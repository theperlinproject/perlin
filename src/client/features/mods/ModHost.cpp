#include "client/features/mods/ModViews.hpp"
#include "client/systems/config/AntiAliasing.hpp"
#include "client/features/mods/ModsInternal.hpp"
#include "client/systems/renderer/chunk/BlockColours.hpp"
#include "client/systems/renderer/LevelRenderer.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include <filesystem>
#include <thread>
#include "client/features/mods/ModHost.hpp"
#if PERLIN_API_REVISION >= 8
#include <perlin/peer_api.hpp>
#endif

#include "client/systems/i18n/Lang.hpp"
#include "client/systems/bindings/Keys.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/player/BlockDestroy.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/model/BlockEntities.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/player/Interaction.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "util/JsonValue.hpp"
#include "client/systems/text/McFont.hpp"
#include "network/Transport.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "util/Paths.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>
#include "util/Platform.hpp"

namespace perlin {
    using abi::Status;
    namespace {

        struct OptionAccess {
            std::string key;
            std::function<std::string()> get;
            std::function<bool(const std::string&)> set;
        };
    }
    abi::Screen ModHost::CurrentScreen() const {
        {
            std::lock_guard lock(modHooks.mutex);
            if (modHooks.customOpen)
                return abi::Screen::Custom;
        }
        const ScreenFlags s = deps.screenFlags();
        if (s.death)
            return abi::Screen::Death;
        if (s.inventory)
            return s.workbench ? abi::Screen::Workbench : abi::Screen::Inventory;
        if (s.pause) {
            switch (s.pauseView) {
            case 1:
                return abi::Screen::Options;
            case 4:
                return abi::Screen::Mods;
            case 5:
                return abi::Screen::Wardrobe;
            default:
                return abi::Screen::Pause;
            }
        }
        if (deps.chat.IsOpen())
            return abi::Screen::Chat;
        if (s.disconnect)
            return abi::Screen::Other;
        return abi::Screen::None;
    }

    void ModHost::SetupMods() {
        deps.manager.SetEnvironment(kBedrockVersion, platform::kName);
        SetupModPlayerApi();
        SetupModWorldApi();
        SetupModClientApi();
        SetupModActions();
        SetupModAdvanced();
        SetupModAutomation();
        SetupModLighting();
        SetupModHooks();
        SetupModExtra();
        SetupModExtensions();
        SetupModRev2();
        SetupModInteractionApi();
    }

    void ModHost::SetupModPlayerApi() {
        using abi::Op;
        using mods::CallContext;
        scope.Register(Op::PlayerState, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::PlayerState p;
            const physics::State& st = deps.player.State();
            p.x = modLive ? st.x : deps.camera.x;
            p.y = modLive ? st.y : deps.camera.y - 1.62;
            p.z = modLive ? st.z : deps.camera.z;
            p.vx = st.vx;
            p.vy = st.vy;
            p.vz = st.vz;
            p.yaw = deps.camera.yaw - 90.0f;
            p.pitch = -deps.camera.pitch;
            p.headYaw = p.yaw;
            p.onGround = st.onGround;
            p.sprinting = deps.player.Sprinting();
            p.sneaking = deps.player.Sneaking();
            p.swimming = deps.player.Swimming();
            p.gliding = deps.player.Gliding();
            p.eyeHeight = p.sneaking ? 1.27f : 1.62f;
            p.selectedSlot = deps.hudState.selectedSlot;
            if (modLive) {
                const GameSession::Vitals v = modLive->GetVitals();
                p.runtimeId = modLive->Movement().RuntimeId();
                p.name = modLive->PlayerName();
                p.flying = modLive->Player().IsFlying();
                p.mayFly = modLive->Player().MayFly();
                p.spectator = modLive->Spectator();
                p.riding = modLive->Movement().RidingUid() != 0;
                p.connected = modLive->GetState() == GameSession::State::InGame;
                p.gameMode = static_cast<abi::GameMode>(modLive->GameType());
                p.dimension = static_cast<abi::Dimension>(modLive->World().DimensionId());
                p.permission = static_cast<abi::PermissionLevel>(modLive->OwnPermission());
                p.walkSpeed = modLive->Player().WalkSpeed();
                p.health = v.health;
                p.maxHealth = v.maxHealth;
                p.absorption = v.absorption;
                p.hunger = v.hunger;
                p.saturation = v.saturation;
                p.xpProgress = v.xpProgress;
                p.xpLevel = v.level;
                p.air = v.air;
                p.maxAir = v.maxAir;
                p.onFire = v.onFire;
            } else {
                p.name = deps.options.playerName;
                p.health = deps.hudState.health;
            }
            w.write(p);
            return Status::Ok;
        });

        scope.Register(Op::PlayerEffects, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            const auto list = modLive->GetEffects();
            w.put<uint32_t>(static_cast<uint32_t>(list.size()));
            for (const auto& e : list) {
                abi::Effect out;
                out.id = static_cast<abi::EffectId>(e.id);
                out.amplifier = e.amplifier;
                out.ticks = e.ticks;
                out.ambient = e.ambient;
                out.particles = e.particles;
                w.write(out);
            }
            return Status::Ok;
        });

        scope.Register(Op::ScoreboardGet, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            const auto snapshot = modLive->ScoreboardSnapshot();
            const auto& board = *snapshot;
            abi::ScoreboardInfo info;
            info.visible = board.visible;
            info.title = board.title;
            info.descending = board.descending;
            for (const auto& row : board.rows)
                info.rows.push_back({row.name, row.score});
            w.write(info);
            return Status::Ok;
        });

        scope.Register(Op::BossbarList, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            const auto bars = modLive->BossBars();
            w.put<uint32_t>(static_cast<uint32_t>(bars.size()));
            for (const auto& bar : bars) {
                abi::Bossbar out;
                out.id = bar.id;
                out.title = bar.title;
                out.progress = bar.progress;
                out.color = bar.color;
                out.overlay = bar.overlay;
                w.write(out);
            }
            return Status::Ok;
        });

        scope.Register(Op::PlayerLook, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            w.put(deps.camera.yaw - 90.0f).put(-deps.camera.pitch);
            return Status::Ok;
        });

        scope.Register(Op::Inventory, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::Inventory inv;
            if (!modLive) {
                for (int i = 0; i < 9; i++)
                    inv.slots[static_cast<size_t>(i)] = mods::ToItem(deps.hudState.hotbar[i]);
                inv.offhand = mods::ToItem(deps.hudState.offhand);
                inv.selected = deps.hudState.selectedSlot;
                w.write(inv);
                return Status::Ok;
            }
            const GameSession::InventoryView view = modLive->GetInventory();
            for (int i = 0; i < 9; i++)
                inv.slots[static_cast<size_t>(i)] = mods::ToItem(view.hotbar[i]);
            for (int i = 0; i < 27; i++)
                inv.slots[static_cast<size_t>(9 + i)] = mods::ToItem(view.main[i]);
            for (int i = 0; i < 4; i++)
                inv.armor[static_cast<size_t>(i)] = mods::ToItem(view.armor[i]);
            inv.offhand = mods::ToItem(view.offhand);
            inv.cursor = mods::ToItem(view.cursor);
            inv.selected = view.selected;
            inv.open = modLive->InventoryIsOpen();
            w.write(inv);
            return Status::Ok;
        });

        scope.Register(Op::InventorySelect, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t slot = r.get<int32_t>();
            if (!r.Ok() || slot < 0 || slot > 8)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            deps.hudState.selectedSlot = slot;
            modLive->Inventory().SelectHotbarSlot(slot);
            return Status::Ok;
        });

        scope.Register(Op::InventoryDrop, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t count = r.get<int32_t>();
            if (!r.Ok() || count < 1 || count > 64)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            modLive->Actions().DropSelected(count);
            return Status::Ok;
        });

        scope.Register(Op::InventorySwap, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t a = r.get<int32_t>(), b = r.get<int32_t>();
            if (!r.Ok() || a < 0 || b < 0 || a >= perlin::inventory::kPlayerSlots ||
                b >= perlin::inventory::kPlayerSlots)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            modLive->Inventory().SwapSlots(a, b);
            return Status::Ok;
        });

        scope.Register(Op::InventoryClick, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t slot = r.get<int32_t>();
            const bool right = r.boolean();
            const bool shift = r.boolean();
            if (!r.Ok() || slot < 0 || slot >= perlin::inventory::kPlayerSlots)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            if (shift)
                modLive->Inventory().ShiftClick(slot);
            else
                modLive->Inventory().ClickSlot(slot, right);
            return Status::Ok;
        });

        scope.Register(Op::InventoryOpen, [this](CallContext&, abi::Reader&, abi::Writer&) {
            if (!modLive)
                return Status::Unavailable;
            return modLive->Inventory().Open() ? Status::Ok : Status::Failed;
        });

        scope.Register(Op::InventoryClose, [this](CallContext&, abi::Reader&, abi::Writer&) {
            if (!modLive)
                return Status::Unavailable;
            return modLive->Inventory().Close() ? Status::Ok : Status::Failed;
        });
    }

    void ModHost::SetupModWorldApi() {
        RegisterBlockOps();
        RegisterTerrainOps();
        RegisterEntityOps();
    }

    void ModHost::SetupModClientApi() {
        using abi::Op;
        using mods::CallContext;
        const auto optionTable = [this]() {
            std::vector<OptionAccess> t;
            const auto boolean = [&](const char* key, bool& ref) {
                t.push_back({key,
                             [&ref] {
                                 return std::string(ref ? "true" : "false");
                             },
                             [&ref](const std::string& v) {
                                 if (v != "true" && v != "false")
                                     return false;
                                 ref = v == "true";
                                 return true;
                             }});
            };
            const auto integer = [&](const char* key, int& ref, int lo, int hi) {
                t.push_back({key,
                             [&ref] {
                                 return std::to_string(ref);
                             },
                             [&ref, lo, hi](const std::string& v) {
                                 char* end = nullptr;
                                 const long n = std::strtol(v.c_str(), &end, 10);
                                 if (!end || *end || v.empty())
                                     return false;
                                 ref = static_cast<int>(std::clamp<long>(n, lo, hi));
                                 return true;
                             }});
            };
            const auto real = [&](const char* key, float& ref, float lo, float hi) {
                t.push_back({key,
                             [&ref] {
                                 return std::to_string(ref);
                             },
                             [&ref, lo, hi](const std::string& v) {
                                 char* end = nullptr;
                                 const float n = std::strtof(v.c_str(), &end);
                                 if (!end || *end || v.empty() || !std::isfinite(n))
                                     return false;
                                 ref = std::clamp(n, lo, hi);
                                 return true;
                             }});
            };
            const auto choice = [&](const char* key, std::string& ref, std::vector<std::string> allowed) {
                t.push_back({key,
                             [&ref] {
                                 return ref;
                             },
                             [&ref, allowed](const std::string& v) {
                                 if (std::ranges::find(allowed, v) == allowed.end())
                                     return false;
                                 ref = v;
                                 return true;
                             }});
            };
            integer("maxFps", deps.options.maxFps, 0, 260);
            boolean("vsync", deps.options.vsync);
            integer("renderDistance", deps.options.renderDistance, 2, platform::RenderDistanceLimit(256));
            real("fov", deps.options.fov, 30.0f, 110.0f);
            real("gamma", deps.options.gamma, 0.0f, 1.0f);
            real("mouseSensitivity", deps.options.mouseSensitivity, 0.0f, 1.0f);
            boolean("invertMouse", deps.options.invertMouse);
            boolean("fancyGraphics", deps.options.fancyGraphics);
            integer("cloudRange", deps.options.cloudRange, 0, 512);
            integer("guiScale", deps.options.guiScale, 0, 6);
            boolean("shadows", deps.options.shadows);
            boolean("fovEffects", deps.options.fovEffects);
            real("motionBlur", deps.options.motionBlur, 0.0f, 1.0f);
            integer("damageTilt", deps.options.damageTilt, 0, 100);
            boolean("damageTint", deps.options.damageTint);
            boolean("thirdPersonCrosshair", deps.options.thirdPersonCrosshair);
            boolean("thirdPersonNametag", deps.options.thirdPersonNametag);
            integer("menuBlur", deps.options.menuBlur, 0, 10);
            boolean("betterGrass", deps.options.betterGrass);
            boolean("showHud", deps.options.showHud);
            choice("glass", deps.options.glass, {"normal", "connected", "connectedClear", "clear"});
            choice("dynamicLights", deps.options.dynamicLights, {"off", "fast", "fancy"});
            choice("upscaler", deps.options.upscaler,
                   {"off", "bilinear", "bicubic", "fsr1", "temporal", "taa"});
            t.push_back({"antiAliasing",
                         [this] {
                             return std::to_string(deps.options.antiAliasing);
                         },
                         [this](const std::string& v) {
                             const int quality = antialiasing::Parse(v);
                             if (quality < 0)
                                 return false;
                             deps.options.antiAliasing = quality;
                             return true;
                         }});
            choice("sprintMode", deps.options.sprintMode, {"hold", "toggle"});
            choice("sneakMode", deps.options.sneakMode, {"hold", "toggle"});
            choice("capePhysics", deps.options.capePhysics, {"off", "noshoulder", "shoulder"});
            t.push_back({"renderer",
                         [this] {
                             return deps.options.renderer;
                         },
                         nullptr});
            t.push_back({"language",
                         [this] {
                             return deps.options.language;
                         },
                         [this](const std::string& v) {
                             if (v.empty() || v.size() > 16)
                                 return false;
                             deps.options.language = v;
                             return true;
                         }});
            t.push_back({"playerName",
                         [this] {
                             return deps.options.playerName;
                         },
                         nullptr});
            t.push_back({"server",
                         [this] {
                             return deps.options.server;
                         },
                         nullptr});
            t.push_back({"texturePack",
                         [this] {
                             return deps.options.texturePack;
                         },
                         nullptr});
            t.push_back({"shaderPack",
                         [this] {
                             return deps.options.shaderPack;
                         },
                         nullptr});
            for (const ShaderSetting& st : ShaderPack::Instance().Settings())
                t.push_back({"shader." + st.id,
                             [this, st] {
                                 const auto found = deps.options.shaderSettings.find(st.id);
                                 const double v =
                                     found == deps.options.shaderSettings.end() ? st.def : found->second;
                                 return std::to_string(v);
                             },
                             [this, st](const std::string& v) {
                                 char* end = nullptr;
                                 const double d = std::strtod(v.c_str(), &end);
                                 if (end == v.c_str() || !std::isfinite(d))
                                     return false;
                                 deps.options.shaderSettings[st.id] = std::clamp(d, st.min, st.max);
                                 return true;
                             }});
            return t;
        };

        scope.Register(Op::Options, [optionTable](CallContext&, abi::Reader&, abi::Writer& w) {
            json::Value json = json::Value::MakeObject();
            for (const OptionAccess& o : optionTable())
                json.Set(o.key, json::Value(o.get()));
            const std::string text = json.Dump();
            w.raw(text.data(), text.size());
            return Status::Ok;
        });

        scope.Register(Op::OptionGet, [optionTable](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string key = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            for (const OptionAccess& o : optionTable())
                if (o.key == key) {
                    const std::string v = o.get();
                    w.raw(v.data(), v.size());
                    return Status::Ok;
                }
            return Status::NotFound;
        });

        scope.Register(Op::OptionSet, [this, optionTable](CallContext&, abi::Reader& r, abi::Writer&) {
            const std::string key = r.str();
            const std::string value = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            for (const OptionAccess& o : optionTable())
                if (o.key == key) {
                    if (!o.set)
                        return Status::Denied;
                    if (!o.set(value))
                        return Status::BadArguments;
                    deps.options.Save();
                    return Status::Ok;
                }
            return Status::NotFound;
        });

        scope.Register(Op::Screen, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::ScreenState s;
            s.guiWidth = modGuiW;
            s.guiHeight = modGuiH;
            s.guiScale = modHud ? modHud->Scale() : 1;
            int fw = 0, fh = 0;
            if (deps.renderer)
                deps.renderer->FramebufferSize(fw, fh);
            s.framebufferWidth = fw;
            s.framebufferHeight = fh;
            s.fps = static_cast<float>(deps.frameStats().fps);
            s.frameMs =
                deps.frameStats().fps > 0 ? 1000.0f / static_cast<float>(deps.frameStats().fps) : 0.0f;
            s.screen = CurrentScreen();
            s.paused = deps.screenFlags().pause;
            s.connected = modLive && modLive->GetState() == GameSession::State::InGame;
            s.hudHidden = !deps.options.showHud;
            s.debug = deps.frameStats().debugOn;
            s.server = deps.options.server;
            s.language = deps.options.language;
            s.platform = platform::kName;
            s.gameVersion = kBedrockVersion;
            w.write(s);
            return Status::Ok;
        });

        scope.Register(Op::Translate, [](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string key = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            const std::string text = i18n::Tr(key);
            w.raw(text.data(), text.size());
            return Status::Ok;
        });

        scope.Register(Op::ReloadResources, [this](CallContext&, abi::Reader&, abi::Writer&) {
            deps.reloadResources();
            return Status::Ok;
        });

        scope.Register(Op::InputActions, [](CallContext&, abi::Reader&, abi::Writer& w) {
            w.put<uint32_t>(static_cast<uint32_t>(kActionCount));
            for (size_t i = 0; i < kActionCount; i++)
                w.str(ActionId(static_cast<Action>(i)));
            return Status::Ok;
        });

        scope.Register(Op::InputDown, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string name = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            for (size_t i = 0; i < kActionCount; i++)
                if (name == ActionId(static_cast<Action>(i))) {
                    w.boolean(deps.inputManager.IsDown(static_cast<Action>(i)));
                    return Status::Ok;
                }
            const Binding b = Binding::Parse(name);
            if (b.device == Binding::Device::Keyboard) {
                w.boolean(deps.input.IsKeyDown(b.code) && !deps.input.TextMode());
                return Status::Ok;
            }
            if (b.device == Binding::Device::Mouse) {
                w.boolean(deps.input.IsMouseDown(b.code));
                return Status::Ok;
            }
            return Status::NotFound;
        });

        scope.Register(Op::PerspectiveGet, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            w.write(static_cast<abi::Perspective>(deps.camera.mode));
            return Status::Ok;
        });

        scope.Register(Op::PerspectiveSet, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const auto mode = r.read<abi::Perspective>();
            if (!r.Ok() || static_cast<int>(mode) < 0 || static_cast<int>(mode) > 2)
                return Status::BadArguments;
            deps.camera.mode = static_cast<PerspectiveMode>(static_cast<int>(mode));
            return Status::Ok;
        });

        scope.Register(Op::ChatHistory, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const uint32_t count = std::min<uint32_t>(r.get<uint32_t>(), 100);
            std::vector<abi::ChatLine> out;
            for (std::string& line : deps.chat.RecentLines(count ? count : 20)) {
                abi::ChatLine l;
                l.text = std::move(line);
                out.push_back(std::move(l));
            }
            w.write(out);
            return Status::Ok;
        });

        scope.Register(Op::TitleState, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::TitleStateData t;
            t.title = deps.hudState.title;
            t.subtitle = deps.hudState.subtitle;
            t.actionBar = deps.hudState.actionBar;
            t.titleAlpha = deps.hudState.titleAlpha;
            t.actionBarAlpha = deps.hudState.actionBarAlpha;
            w.write(t);
            return Status::Ok;
        });

        scope.Register(Op::ResourcePacks, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            std::vector<abi::PackEntry> out;
            out.reserve(deps.options.texturePacks.size());
            for (const std::string& name : deps.options.texturePacks)
                out.push_back({name, false});
            for (const std::string& dir : ServerPacks::Instance().Directories())
                out.push_back({std::filesystem::path(dir).filename().string(), true});
            w.write(out);
            return Status::Ok;
        });
    }

}
