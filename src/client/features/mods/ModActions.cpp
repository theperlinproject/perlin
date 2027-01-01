#include "client/screen/PauseNavigation.hpp"
#include "client/features/mods/ModHost.hpp"
#include "client/features/mods/ModTiming.hpp"
#include "client/systems/blocks/BlockUse.hpp"
#include "client/systems/mods/ModManager.hpp"
#include "client/systems/player/Interaction.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"
#include "util/Paths.hpp"
#include "world/level/block/Blocks.hpp"
#include <perlin/peer_api.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#undef CopyFile
#undef MoveFile
#undef PlaySound
#endif

namespace perlin {
    using abi::Status;
    void ModHost::SetupModInteractionApi() {
        using abi::Op;
        using mods::CallContext;
        const auto ModEntityClick = [this](const entity::Entity& e) {
            const auto hb = deps.entityRenderer.HitBox(e);
            const double scale = e.scale > 0 ? e.scale : 1.0;
            const double halfWidth = hb.first * 0.5 * scale, height = hb.second * scale;
            const glm::dvec3 centre(e.pos.x, e.pos.y + height * 0.5, e.pos.z);
            return EntityClickPoint({deps.camera.x, deps.camera.y, deps.camera.z},
                                    glm::dvec3(deps.camera.Direction()), e.pos, halfWidth, height, centre);
        };

        scope.Register(Op::MousePosition, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            const float scale = static_cast<float>(modHud ? std::max(1, modHud->Scale()) : 1);
            w.put(deps.input.MouseX() / scale)
                .put(deps.input.MouseY() / scale)
                .boolean(deps.input.Captured());
            return Status::Ok;
        });

        scope.Register(Op::GfxDisplay, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::GfxDisplayInfo d;
            d.width = modFbW.load();
            d.height = modFbH.load();
            d.guiScale = modHud ? std::max(1, modHud->Scale()) : 1;
            d.mouseX = deps.input.MouseX();
            d.mouseY = deps.input.MouseY();
            d.mouseFree = !deps.input.Captured();
            d.inGame = modLive != nullptr;
            w.write(d);
            return Status::Ok;
        });

        scope.Register(Op::NativeInfo, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            std::lock_guard lock(modNativeMutex);
            if (!modNativeReady)
                return Status::Unavailable;
            w.write(modNative);
            return Status::Ok;
        });

        scope.Register(Op::InputOverride, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::InputOverrideState s = r.read<abi::InputOverrideState>();
            if (!r.Ok())
                return Status::BadArguments;
            const auto until =
                Clock::now() + mods::kHostTick * std::clamp(s.ticks, 0, mods::kMaxOverrideTicks);
            const auto epoch = TimePoint{};
            deps.inputManager.Hold(Action::Forward, s.forward > 0.3f ? until : epoch);
            deps.inputManager.Hold(Action::Back, s.forward < -0.3f ? until : epoch);
            deps.inputManager.Hold(Action::Right, s.strafe > 0.3f ? until : epoch);
            deps.inputManager.Hold(Action::Left, s.strafe < -0.3f ? until : epoch);
            deps.inputManager.Hold(Action::Jump, s.jump ? until : epoch);
            deps.inputManager.Hold(Action::Sneak, s.sneak ? until : epoch);
            deps.inputManager.Hold(Action::Sprint, s.sprint ? until : epoch);
            deps.inputManager.HoldButton(Action::Attack, s.attack ? until : epoch);
            deps.inputManager.HoldButton(Action::Use, s.use ? until : epoch);
            return Status::Ok;
        });

        scope.Register(Op::Jump, [this](CallContext&, abi::Reader&, abi::Writer&) {
            deps.inputManager.Hold(Action::Jump,
                                   std::chrono::steady_clock::now() + std::chrono::milliseconds(120));
            return Status::Ok;
        });

        scope.Register(Op::Chat, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            std::string text = r.str();
            if (!r.Ok() || text.empty() || text.size() > 512)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            if (text[0] == '/')
                modLive->SendCommand(text.substr(1));
            else
                modLive->SendChat(text);
            return Status::Ok;
        });

        // Revision 3: what the server announced, and the mod channel to the server's mods.
        scope.Register(Op::ContentList, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            abi::ContentListResponse out;
            out.entries = modContent;
            w.write(out);
            return Status::Ok;
        });

        scope.Handle<Op::RemoteApiGet>([this](CallContext&) {
            abi::RemoteApiInfo out;
            out.revision = modLive ? remoteApiRevision.load() : 0;
            out.negotiated = out.revision >= 8;
            out.features = ::perlin::peer_api::Features(out.revision);
            return out;
        });
        scope.Register(Op::ModChannelSend, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const abi::ModChannelMessage m = r.read<abi::ModChannelMessage>();
            if (!r.Ok() || m.channel.empty() || m.channel.size() > 64 || m.body.size() > 65536 ||
                m.channel.starts_with("perlin:"))
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            return modLive->SendScriptMessage("perlin:" + m.channel,
                                              std::string(m.body.begin(), m.body.end()))
                       ? Status::Ok
                       : Status::Failed;
        });

        scope.Register(Op::Command, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            std::string text = r.str();
            if (!r.Ok() || text.empty() || text.size() > 512)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            modLive->SendCommand(text[0] == '/' ? text.substr(1) : text);
            return Status::Ok;
        });

        scope.Register(Op::LocalMessage, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const std::string text = r.str();
            if (!r.Ok() || text.size() > 2000)
                return Status::BadArguments;
            deps.chat.AddMessage(text, deps.hudTicks());
            return Status::Ok;
        });

        scope.Register(Op::ServerCommands, [this](CallContext&, abi::Reader&, abi::Writer& w) {
            if (!modLive)
                return Status::Unavailable;
            const auto list = modLive->ServerUi().Commands();
            w.put<uint32_t>(static_cast<uint32_t>(list.size()));
            for (const auto& c : list)
                w.str(c.name);
            return Status::Ok;
        });

        scope.Register(Op::Toast, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const std::string text = r.str();
            const int32_t ms = r.get<int32_t>();
            if (!r.Ok() || text.size() > 256)
                return Status::BadArguments;
            if (deps.notifications) {
                deps.notifications->Push("Plugin", text, ui::NoticeKind::Plugin, ms);
                return Status::Ok;
            }
            modToastText = text;
            modToastUntil =
                std::chrono::steady_clock::now() + std::chrono::milliseconds(std::clamp(ms, 100, 30000));
            return Status::Ok;
        });

        scope.Register(Op::Title, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            modTitleText = r.str();
            modSubtitleText = r.str();
            modTitleFadeIn = std::clamp(r.get<int32_t>(), 0, 10000);
            modTitleStay = std::clamp(r.get<int32_t>(), 0, 30000);
            modTitleFadeOut = std::clamp(r.get<int32_t>(), 0, 10000);
            if (!r.Ok() || modTitleText.size() > 128 || modSubtitleText.size() > 256)
                return Status::BadArguments;
            modTitleStart = std::chrono::steady_clock::now();
            return Status::Ok;
        });

        scope.Register(Op::SwingArm, [this](CallContext&, abi::Reader&, abi::Writer&) {
            if (!modLive)
                return Status::Unavailable;
            deps.handRenderer.Swing(deps.options.hand);
            modLive->Actions().SendSwingArm("build");
            return Status::Ok;
        });

        scope.Register(Op::UseItem, [this](CallContext&, abi::Reader&, abi::Writer&) {
            if (!modLive)
                return Status::Unavailable;
            const float eye[3] = {deps.camera.x, deps.camera.y, deps.camera.z};
            modLive->Actions().SendUseItemInAir(eye, false);
            return Status::Ok;
        });

        scope.Register(Op::UseOnBlock, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t x = r.get<int32_t>(), y = r.get<int32_t>(), z = r.get<int32_t>(),
                          face = r.get<int32_t>();
            if (!r.Ok() || face < 0 || face > 5)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            static const int kOff[6][3] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                           {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};
            const BlockRegistry& palette = BlockRegistry::Instance();
            const auto nameAt = [&](int bx, int by, int bz) {
                bool loaded = false;
                const uint16_t id = modLive->NetLevel().GetBlock(bx, by, bz, loaded);
                return loaded ? palette.Name(id) : std::string();
            };
            const ui::HudItem& held = deps.player.Equipped().held();
            int clicked[3] = {x, y, z};
            bool clickedLoaded = false;
            const uint16_t clickedId = modLive->NetLevel().GetBlock(x, y, z, clickedLoaded);
            const std::string clickedName = clickedLoaded ? palette.Name(clickedId) : std::string();
            const blockuse::Result use = blockuse::Classify(
                clickedName,
                blockuse::TakesUse(clickedName, palette.StateInt(clickedId, "respawn_anchor_charge", 0),
                                   held.name),
                nameAt(x + kOff[face][0], y + kOff[face][1], z + kOff[face][2]), clicked, face, !held.Empty(),
                !held.Empty() && held.blockRuntimeId != 0, deps.player.SneakHeld());
            const float click[3] = {0.5f, 0.5f, 0.5f};
            const float eye[3] = {deps.camera.x, deps.camera.y, deps.camera.z};
            int dest[3];
            std::copy(use.dest, use.dest + 3, dest);
            deps.handRenderer.Swing(deps.options.hand);
            modLive->Actions().SendSwingArm("build");
            modLive->Actions().SendUseItemOnBlock(x, y, z, face, click, eye, static_cast<int>(use.use), dest);
            return Status::Ok;
        });

        scope.Register(Op::AttackEntity, [this, ModEntityClick](CallContext&, abi::Reader& r, abi::Writer&) {
            const uint64_t id = r.get<uint64_t>();
            if (!r.Ok())
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            entity::Entity e;
            if (!modLive->Entities().Find(id, e))
                return Status::NotFound;
            const float eye[3] = {deps.camera.x, deps.camera.y, deps.camera.z};
            const glm::vec3 point = ModEntityClick(e);
            const float click[3] = {point.x, point.y, point.z};
            deps.handRenderer.Swing(deps.options.hand);
            modLive->Actions().SendSwingArm("attack");
            modLive->Actions().SendAttackEntity(id, eye, click);
            return Status::Ok;
        });

        scope.Register(Op::InteractEntity,
                       [this, ModEntityClick](CallContext&, abi::Reader& r, abi::Writer&) {
                           const uint64_t id = r.get<uint64_t>();
                           if (!r.Ok())
                               return Status::BadArguments;
                           if (!modLive)
                               return Status::Unavailable;
                           entity::Entity e;
                           if (!modLive->Entities().Find(id, e))
                               return Status::NotFound;
                           const float eye[3] = {deps.camera.x, deps.camera.y, deps.camera.z};
                           const glm::vec3 point = ModEntityClick(e);
                           const float click[3] = {point.x, point.y, point.z};
                           deps.handRenderer.Swing(deps.options.hand);
                           modLive->Actions().SendSwingArm("interact");
                           modLive->Actions().SendInteractEntity(id, eye, click);
                           return Status::Ok;
                       });

        scope.Register(Op::BreakBlock, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const int32_t x = r.get<int32_t>(), y = r.get<int32_t>(), z = r.get<int32_t>(),
                          face = r.get<int32_t>();
            if (!r.Ok() || face < 0 || face > 5)
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            deps.handRenderer.Swing(deps.options.hand);
            modLive->Actions().SendSwingArm("mine");
            modLive->Actions().SendBreakAction(0, x, y, z, face);
            if (modLive->GameType() == 1)
                modLive->Actions().SendBreakAction(1, x, y, z, face);
            return Status::Ok;
        });

        scope.Register(Op::Look, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const float yaw = r.get<float>(), pitch = r.get<float>();
            if (!r.Ok() || !std::isfinite(yaw) || !std::isfinite(pitch))
                return Status::BadArguments;
            deps.camera.yaw = yaw + 90.0f;
            deps.camera.pitch = std::clamp(-pitch, -Camera::kPitchLimit, Camera::kPitchLimit);
            return Status::Ok;
        });

        scope.Register(Op::Respawn, [this](CallContext&, abi::Reader&, abi::Writer&) {
            if (!modLive)
                return Status::Unavailable;
            modLive->Actions().RequestRespawn();
            return Status::Ok;
        });

        scope.Register(Op::Disconnect, [this](CallContext&, abi::Reader&, abi::Writer&) {
            if (!deps.window.Available())
                return Status::Unavailable;
            deps.window.Quit();
            return Status::Ok;
        });

        scope.Register(Op::PlaySound, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const std::string name = r.str();
            const bool positional = r.boolean();
            const double x = r.get<float>(), y = r.get<float>(), z = r.get<float>();
            const float volume = r.get<float>(), pitch = r.get<float>();
            if (!r.Ok() || name.empty() || name.size() > 128)
                return Status::BadArguments;
            const glm::dvec3 at =
                positional ? glm::dvec3(x, y, z) : glm::dvec3(deps.camera.x, deps.camera.y, deps.camera.z);
            deps.sounds.PlayNamed(name, at, std::clamp(volume, 0.0f, 4.0f), std::clamp(pitch, 0.25f, 4.0f),
                                  positional);
            return Status::Ok;
        });

        scope.Register(Op::UiMeasure, [](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string text = r.str();
            const float scale = r.get<float>();
            if (!r.Ok() || text.size() > 4000)
                return Status::BadArguments;
            w.put(ui::McFont::Instance().Width(ui::StripFormatCodes(text), std::clamp(scale, 0.25f, 16.0f)));
            return Status::Ok;
        });

        scope.Register(Op::HttpRequest, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const uint32_t id = r.get<uint32_t>();
            std::string method = r.str();
            std::string url = r.str();
            const int32_t timeout = r.get<int32_t>();
            const uint32_t count = r.get<uint32_t>();
            std::vector<std::pair<std::string, std::string>> headers;
            for (uint32_t i = 0; i < count && i < 64 && r.Ok(); i++) {
                std::string k = r.str();
                headers.emplace_back(std::move(k), r.str());
            }
            std::vector<uint8_t> body = r.bytes();
            if (!r.Ok() || body.size() > (4u << 20))
                return Status::BadArguments;
            if (method != "GET" && method != "POST" && method != "PUT" && method != "DELETE" &&
                method != "PATCH" && method != "HEAD")
                return Status::BadArguments;
            if (modHttpActive.load() >= 6)
                return Status::Unavailable;
            StartModHttp(ctx.plugin, id, std::move(method), std::move(url), std::clamp(timeout, 500, 60000),
                         std::move(headers), std::move(body));
            return Status::Ok;
        });

        scope.Register(Op::PacketSend, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const uint32_t id = r.get<uint32_t>();
            std::vector<uint8_t> body = r.bytes();
            if (!r.Ok() || r.Remaining() || id > 1023 || body.size() > (64u << 20))
                return Status::BadArguments;
            if (!modLive)
                return Status::Unavailable;
            return modLive->SendRaw(id, body) ? Status::Ok : Status::Failed;
        });

        scope.Register(Op::PacketName, [](CallContext&, abi::Reader& r, abi::Writer& w) {
            const uint32_t id = r.get<uint32_t>();
            if (!r.Ok())
                return Status::BadArguments;
            const char* name = proto::PacketName(id);
            const std::string text = name ? name : "";
            w.raw(text.data(), text.size());
            return Status::Ok;
        });
    }

    void ModHost::ToggleMod(const std::string& name) {
        auto& mm = deps.manager;
        auto& d = deps.options.disabledMods;
        const auto it = std::ranges::find(d, name);
        bool pending = false;
        uint32_t requested = 0;
        for (const mods::ModInfo& info : mm.List())
            if (info.name == name) {
                pending = info.needsApproval;
                requested = info.requested;
            }
        if (pending) {
            auto& a = deps.options.approvedMods;
            a.erase(std::remove_if(a.begin(), a.end(),
                                   [&](const std::string& e) {
                                       return e.starts_with(name + "=");
                                   }),
                    a.end());
            a.push_back(name + "=" + std::to_string(requested));
            if (it != d.end())
                d.erase(it);
            mm.SetApproved(a);
        } else if (it == d.end()) {
            d.push_back(name);
        } else {
            d.erase(it);
        }
        mm.SetDisabled(d);
        deps.options.Save();
    }

    void ModHost::SetupModActions() {
        using abi::Op;
        using abi::Status;
        using mods::CallContext;

        scope.Register(Op::OpenScreen, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            const auto screen = r.read<abi::Screen>();
            if (!r.Ok())
                return Status::BadArguments;
            int view = pause_view::kMenu;
            switch (screen) {
            case abi::Screen::Pause:
                view = pause_view::kMenu;
                break;
            case abi::Screen::Options:
                view = pause_view::kOptions;
                break;
            case abi::Screen::Mods:
                view = pause_view::kMods;
                break;
            case abi::Screen::Wardrobe:
                view = pause_view::kWardrobe;
                break;
            default:
                return Status::BadArguments;
            }
            scope.PostMain([this, view] {
                deps.uiRequest.openView = view;
                deps.uiRequest.openPage = options_page::kMain;
                deps.uiRequest.settingsFor.clear();
            });
            return Status::Ok;
        });

        scope.Register(Op::OpenModSettings, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            std::string target = r.str();
            if (!r.Ok())
                return Status::BadArguments;
            if (target.empty())
                target = ctx.plugin;
            if (!deps.manager.HasSettings(target))
                return Status::NotFound;
            scope.PostMain([this, target] {
                deps.uiRequest.openView = pause_view::kOptions;
                deps.uiRequest.openPage = options_page::kModSettings;
                deps.uiRequest.settingsFor = target;
            });
            return Status::Ok;
        });

        scope.Register(Op::TakeScreenshot, [this](CallContext&, abi::Reader&, abi::Writer&) {
            scope.PostMain([this] {
                deps.takeScreenshot();
            });
            return Status::Ok;
        });

        scope.Register(Op::CyclePerspective, [this](CallContext&, abi::Reader&, abi::Writer&) {
            scope.PostMain([this] {
                deps.camera.mode = static_cast<PerspectiveMode>((static_cast<int>(deps.camera.mode) + 1) % 3);
            });
            return Status::Ok;
        });

        scope.Register(Op::CopyToClipboard, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            std::string text = r.str();
            if (!r.Ok() || text.empty() || text.size() > 65536)
                return Status::BadArguments;
            scope.PostMain([this, text = std::move(text)] {
                // Not while the player works in another program, where they would paste it unseen.
                if (deps.window.Available() && deps.window.Focused())
                    deps.window.SetClipboard(text);
            });
            return Status::Ok;
        });

        scope.Register(Op::OpenUrl, [this](CallContext&, abi::Reader& r, abi::Writer&) {
            std::string url = r.str();
            if (!r.Ok() || !url.starts_with("https://") || url.size() > 2048)
                return Status::BadArguments;
            scope.PostMain([this, url = std::move(url)] {
                if (deps.window.Available())
                    deps.window.OpenUrl(url);
            });
            return Status::Ok;
        });

        scope.Register(Op::ToggleHud, [this](CallContext&, abi::Reader&, abi::Writer&) {
            scope.PostMain([this] {
                deps.options.showHud = !deps.options.showHud;
            });
            return Status::Ok;
        });

        const auto resolve = [](const CallContext& ctx, const abi::FileLocation& at,
                                std::filesystem::path& out) {
            const std::string& rel = at.path;
            if (rel.empty() || rel.size() > 300 || rel[0] == '/' || rel[0] == '\\' || rel.contains("..") ||
                rel.contains('\\') || rel.contains(':'))
                return false;
            std::filesystem::path root;
            switch (at.area) {
            case abi::Area::Mod:
                root = ctx.storageRoot;
                break;
            case abi::Area::Screenshots:
                root = std::filesystem::path(paths::DataDir()) / "screenshots";
                break;
            case abi::Area::ResourcePacks:
                root = std::filesystem::path(paths::DataDir()) / "texturepacks";
                break;
            case abi::Area::ShaderPacks:
                root = std::filesystem::path(paths::DataDir()) / "shaderpacks";
                break;
            default:
                return false;
            }
            out = root / rel;
            return true;
        };
        const auto transfer = [resolve](bool move, const CallContext& ctx, abi::Reader& r) {
            const auto from = r.read<abi::FileLocation>();
            const auto to = r.read<abi::FileLocation>();
            std::filesystem::path src, dst;
            if (!r.Ok() || !resolve(ctx, from, src) || !resolve(ctx, to, dst))
                return Status::BadArguments;
            std::error_code ec;
            if (!std::filesystem::is_regular_file(src, ec))
                return Status::NotFound;
            if (from.area != abi::Area::Mod && from.area != abi::Area::Screenshots)
                return Status::Denied;
            if (move && from.area != abi::Area::Mod)
                return Status::Denied;
            if (to.area != abi::Area::Mod && std::filesystem::exists(dst, ec))
                return Status::Failed;
            std::filesystem::create_directories(dst.parent_path(), ec);
            if (move)
                std::filesystem::rename(src, dst, ec);
            if (!move || ec) {
                ec.clear();
                std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
                if (!ec && move)
                    std::filesystem::remove(src, ec);
            }
            return ec ? Status::Failed : Status::Ok;
        };
        scope.Register(Op::CopyFile, [transfer](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            return transfer(false, ctx, r);
        });
        scope.Register(Op::MoveFile, [transfer](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            return transfer(true, ctx, r);
        });
        scope.Register(Op::DownloadFile, [this, resolve](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const uint32_t request = r.get<uint32_t>();
            const std::string url = r.str();
            const auto to = r.read<abi::FileLocation>();
            std::filesystem::path dst;
            if (!r.Ok() || !url.starts_with("https://") || url.size() > 2048 || !resolve(ctx, to, dst))
                return Status::BadArguments;
            std::error_code ec;
            if (to.area != abi::Area::Mod && std::filesystem::exists(dst, ec))
                return Status::Failed;
            if (modHttpActive.load() >= 6)
                return Status::Unavailable;
            StartModHttp(ctx.plugin, request, "GET", url, 30000, {}, {}, dst.string());
            return Status::Ok;
        });
    }
}
