#include "client/screen/PauseNavigation.hpp"
#include "client/features/mods/ModHost.hpp"
#include "client/features/mods/ModOptions.hpp"
#include "client/features/mods/ModViews.hpp"
#include "client/features/mods/ModSlots.hpp"
#include "client/systems/bindings/KeyMapping.hpp"
#include "client/systems/config/AntiAliasing.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/multiplayer/InventorySlots.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "network/Transport.hpp"
#include "util/JsonValue.hpp"
#include "util/Log.hpp"
#include "util/Platform.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perlin {
    using abi::Status;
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
            case pause_view::kOptions:
                return abi::Screen::Options;
            case pause_view::kMods:
                return abi::Screen::Mods;
            case pause_view::kWardrobe:
                return abi::Screen::Wardrobe;
            default:
                return abi::Screen::Pause;
            }
        }
        if (deps.chat.IsOpen())
            return abi::Screen::Chat;
        if (s.disconnect || s.form)
            return abi::Screen::Other;
        return abi::Screen::None;
    }

    void ModHost::ReturnKeyboard() {
        const ScreenFlags s = deps.screenFlags();
        const std::string_view route = s.route;
        if (!s.editor && (route.empty() || route == "replay"))
            deps.input.SetTextMode(false);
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
        SetupModPackets();
        SetupModForms();
        SetupModCull();
        SetupModActors();
        SetupModHud();
        SetupModScreens();
        SetupModSystem();
        SetupModScene();
        SetupModMotion();
        SetupModPerformance();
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
            p.eyeHeight = modLive ? deps.player.EyeHeight(*modLive) : 1.62f;
            p.selectedSlot = deps.player.Equipped().selected;
            if (modLive) {
                const session::Vitals& v = modLive->Player().vitals;
                p.runtimeId = modLive->Movement().RuntimeId();
                p.name = modLive->Connection().playerName;
                p.flying = modLive->Player().IsFlying();
                p.mayFly = modLive->Player().MayFly();
                p.spectator = modLive->Spectator();
                p.riding = modLive->Movement().RidingUid() != 0;
                p.connected = modLive->Connection().InGame();
                p.gameMode = static_cast<abi::GameMode>(modLive->GameType());
                p.dimension = static_cast<abi::Dimension>(modLive->World().DimensionId());
                p.permission = static_cast<abi::PermissionLevel>(
                    modLive->ServerUi().Permission(modLive->Movement().SelfUid()));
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
                p.health = session::Vitals{}.health;
            }
            w.write(p);
            return Status::Ok;
        });

        scope.Register(Op::PlayerEffects, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            const auto list = modLive->Player().EffectsAt(modLive->Movement().LastAuthTick());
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
                    inv.slots[static_cast<size_t>(i)] = mods::ToItem(deps.player.Equipped().hotbar[i]);
                inv.offhand = mods::ToItem(deps.player.Equipped().offhand);
                inv.selected = deps.player.Equipped().selected;
                w.write(inv);
                return Status::Ok;
            }
            const session::InventoryView view = modLive->Carried().inventory;
            for (int i = 0; i < 9; i++)
                inv.slots[static_cast<size_t>(i)] = mods::ToItem(view.hotbar[i]);
            for (int i = 0; i < 27; i++)
                inv.slots[static_cast<size_t>(9 + i)] = mods::ToItem(view.main[i]);
            for (int i = 0; i < 4; i++)
                inv.armor[static_cast<size_t>(i)] = mods::ToItem(view.armor[i]);
            inv.offhand = mods::ToItem(view.offhand);
            inv.cursor = mods::ToItem(view.cursor);
            inv.selected = view.selected;
            inv.open = modLive->Carried().window.open;
            w.write(inv);
            return Status::Ok;
        });

        scope.Register(Op::InventorySelect, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t slot = r.get<int32_t>();
            if (!r.Ok() || slot < 0 || slot > 8)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            deps.player.Equipped().selected = slot;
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
            return modLive->Inventory().SwapSlots(a, b) ? Status::Ok : Status::Failed;
        });

        scope.Register(Op::InventoryClick, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t slot = r.get<int32_t>();
            const bool right = r.boolean();
            const bool shift = r.boolean();
            if (!r.Ok() || r.Remaining() || slot < 0 || slot >= perlin::inventory::kTotal)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            if (!mods::ValidSlot(modLive->Carried().inventory, slot))
                return Status::BadArguments;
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
        RegisterClientAccess();
        RegisterExtendedAccess();
        RegisterBlockOps();
        RegisterTerrainOps();
        RegisterEntityOps();
    }

    void ModHost::SetupModClientApi() {
        using abi::Op;
        using mods::CallContext;
        const auto optionTable = [this](std::string_view requested = {}) {
            return mods::OptionTable(deps.options, requested);
        };

        scope.Register(Op::Options, [optionTable](CallContext&, abi::Reader&, abi::Writer& w) {
            json::Value json = json::Value::MakeObject();
            for (const mods::OptionAccess& o : optionTable())
                json.Set(o.key, json::Value(o.get()));
            const std::string text = json.Dump();
            w.raw(text.data(), text.size());
            return Status::Ok;
        });

        scope.Register(Op::OptionGet, [optionTable](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string key = r.str();
            if (!r.Ok() || r.Remaining() || key.empty())
                return Status::BadArguments;
            for (const mods::OptionAccess& o : optionTable(key))
                if (o.key == key) {
                    const std::string v = o.get();
                    w.raw(v.data(), v.size());
                    return Status::Ok;
                }
            return Status::NotFound;
        });

        scope.Register(Op::OptionSet, [this, optionTable](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const std::string key = r.str();
            const std::string value = r.str();
            if (!r.Ok() || r.Remaining() || key.empty())
                return Status::BadArguments;
            for (const mods::OptionAccess& o : optionTable(key))
                if (o.key == key) {
                    if (!o.set)
                        return Status::Denied;
                    const std::string before = o.get();
                    if (!o.set(value))
                        return Status::BadArguments;
                    const std::string after = o.get();
                    if (after == before)
                        return Status::Ok;
                    if (key == "vsync" || key == "maxFps" || key == "backgroundFps")
                        Log("mods", "{} changed {} from {} to {}", ctx.plugin, key, before, after);
                    if (!saveOptionsAt)
                        saveOptionsAt = Clock::now() + std::chrono::seconds(1);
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
            // Plugins count from the corner of the interface.
            if (const UiArea area = deps.renderer ? deps.renderer->CurrentUiArea() : UiArea{}; area.w) {
                fw = area.w;
                fh = area.h;
            }
            s.framebufferWidth = fw;
            s.framebufferHeight = fh;
            s.fps = static_cast<float>(deps.frameStats().fps);
            s.frameMs =
                deps.frameStats().fps > 0 ? 1000.0f / static_cast<float>(deps.frameStats().fps) : 0.0f;
            s.screen = CurrentScreen();
            s.paused = deps.screenFlags().pause;
            s.connected = modLive && modLive->Connection().InGame();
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
            if (b.device == Binding::Device::Gamepad) {
                w.boolean(deps.input.IsPadDown(b.code));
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
