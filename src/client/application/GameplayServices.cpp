#include "client/application/ClientApplication.hpp"
#include "client/platform/AppPlatform.hpp"
#include "client/platform/crash/CrashHandler.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "client/systems/resources/ServerBlocks.hpp"
#include "client/systems/resources/ShaderPack.hpp"
#include "client/ui/JsonScreen.hpp"
#include "network/bedrock/PlayerEyeHeight.hpp"

#include <cstdlib>
#include <stdexcept>

namespace perlin {
    audio::AudioDirector ClientApplication::CreateAudioDirector() {
        return audio::AudioDirector{audio::AudioDirector::Deps{
            options, sounds, audioEngine, camera, player, blockPalette,
            [this](const session::SoundRequest& r) {
                modHost.NoteModSound(r.name, r.x, r.y, r.z, r.volume, r.pitch);
            },
            [this] {
                return uiAssets.VanillaRoot();
            },
            [this] {
                return serverPacks.Directories();
            },
            [] {
                return std::rand();
            },
            [this] {
                const uint64_t generation = texturePack.Generation();
                return audio::SoundSystem::PackAssets{
                    generation, static_cast<uint32_t>(texturePack.LayerCount()),
                    [pack = &texturePack, generation](uint32_t layer, const std::string& path,
                                                      std::vector<uint8_t>& out) {
                        constexpr size_t maxSoundBytes = 16u * 1024u * 1024u;
                        return pack->AssetRead(generation, layer, path, out, maxSoundBytes);
                    },
                    [pack = &texturePack, generation](uint32_t layer) {
                        return pack->Generation() == generation && pack->LayerJava(layer);
                    }};
            },
            [this]() -> std::optional<audio::AudioDirector::Deps::Recorded> {
                const replay::Pose eyes = replayCtl.InterpolatedPose();
                if (!replayCtl.Playing() || replayCtl.CatchingUp() || !eyes.known)
                    return std::nullopt;
                return audio::AudioDirector::Deps::Recorded{{eyes.x, eyes.y - kPlayerEyeHeight, eyes.z},
                                                            replayCtl.TimeMs()};
            }}};
    }

    interaction::Player ClientApplication::CreatePlayerInteraction() {
        return interaction::Player{interaction::Player::Deps{
            options, blockPalette, ServerBlocks::Instance(), input, inputManager, camera, player,
            entityRenderer, handRenderer, sounds, audioDirector, particles, levelRenderer, weather, rainLevel,
            previousRainLevel,
            [this] {
                return replayCtl.Playing();
            },
            [this](abi::InteractKind kind, int x, int y, int z, int face, uint64_t entity) {
                return modHost.DispatchModInteract(kind, x, y, z, face, entity);
            },
            [this] {
                vibrateBlockBroken();
            }}};
    }

    debug::Overlay ClientApplication::CreateDebugOverlay() {
        return debug::Overlay{debug::Overlay::Deps{
            options, blockPalette.Registry(), uiAssets, input, inputManager, camera, chat, entityRenderer,
            sounds, levelRenderer, renderer, hud, interaction.aimHit, hudAnim.ticks,
            [this](int& w, int& h) {
                platformFramebufferSize(w, h);
            },
            [this](const std::string& text) {
                platformSetClipboard(text);
            },
            [this](std::vector<std::string>& l, std::vector<std::string>& r) {
                modHost.ApplyModDebugLines(l, r);
            },
            [] {
                if constexpr (platform::kDetectsCrashes)
                    platform::DisarmCrashMarker();
                throw std::runtime_error(i18n::Tr("perlin.state.manual_crash"));
            }}};
    }

    packs::PackManager ClientApplication::CreatePackManager() {
        return packs::PackManager{packs::PackManager::Deps{options,
                                                           uiAssets,
                                                           texturePack,
                                                           serverPacks,
                                                           ServerBlocks::Instance(),
                                                           ui::JsonScreens::Instance(),
                                                           uiFont,
                                                           ShaderPack::Instance(),
                                                           blockPalette.Registry(),
                                                           lightRegistry,
                                                           renderer,
                                                           levelRenderer,
                                                           worldWorkers,
                                                           hud,
                                                           entityRenderer,
                                                           handRenderer,
                                                           hudState,
                                                           audioEngine,
                                                           sounds,
                                                           chat,
                                                           hudAnim.ticks,
                                                           shaderPackCache,
                                                           [this] {
                                                               interaction.StopHeldBuild();
                                                           },
                                                           [this] {
                                                               std::vector<std::string> stack;
                                                               std::lock_guard lock(modHost.modHooks.mutex);
                                                               for (const auto& pack : modHost.modHooks.packs)
                                                                   stack.push_back(pack.second);
                                                               return stack;
                                                           },
                                                           [this] {
                                                               notifyResourcesReloaded();
                                                           },
                                                           [this] {
                                                               form.ui.Reset();
                                                               inventory.chestUi.Reset();
                                                               form.model = {};
                                                               form.engine = form.engineFailed = false;
                                                               form.signature.clear();
                                                           }}};
    }

    ModHost ClientApplication::CreateModHost() {
        return ModHost{ModHost::Deps{
            mods::ModManager::Instance(),
            modWindow,
            modUi,
            gpu::ModGpuHub::Instance(),
            texturePack,
            camera,
            options,
            hudState,
            levelRenderer,
            handRenderer,
            input,
            inputManager,
            previewEntities,
            player,
            chat,
            entityRenderer,
            sounds,
            audioEngine,
            particles,
            renderer,
            session,
            tasks,
            rainLevel,
            thunderLevel,
            [this] {
                return ModHost::ScreenFlags{death.IsOpen(), inventory.IsOpen(),  inventory.ShowsWorkbench(),
                                            pause.IsOpen(), disconnect.IsOpen(), replayStudio.MenuOpen(),
                                            form.IsOpen(),  pause.view,          screenRoute(),
                                            serverScreen(), screenTypes()};
            },
            [this] {
                return ModHost::FrameStats{debugOverlay.state.fps, debugOverlay.state.on};
            },
            [this] {
                return hudAnim.ticks;
            },
            [this] {
                return replayStudio.HidesHud();
            },
            [this] {
                return replayCtl.Playing();
            },
            [this] {
                pause.packUi.foundAt = {};
                packManager.MarkTexturesStale();
            },
            [this] {
                takeScreenshot();
            },
            [this] {
                packManager.ApplyTexturePacks();
            },
            [this] {
                packManager.ApplyShaderPack();
            },
            [this](const std::string& address) {
                serverBrowser.JoinServer(address);
            },
            [this] {
                return localBreak();
            },
            [this]() -> replay::Studio& {
                return replayStudio;
            },
            [this] {
                return args.headless;
            },
            &packManager.Lights(),
            &notifications
#if PERLIN_API_REVISION >= 15
            ,
            [this, client = std::shared_ptr<discord::Client>{},
             appId = std::string{}](const std::optional<ModHost::Deps::DiscordPresence>& next) mutable {
                if (!next) {
                    if (client) {
                        client->Set(std::nullopt);
                        client.reset();
                        appId.clear();
                    }
                    if (appServices.discord)
                        appServices.discord->SetOverridden(false);
                    return;
                }
                if (appServices.discord)
                    appServices.discord->SetOverridden(true);
                if (appId != next->appId) {
                    appId = next->appId;
                    client = std::make_shared<discord::Client>(appId);
                }
                discord::Presence p;
                p.details = next->details;
                p.state = next->state;
                p.largeImage = next->largeImage;
                p.largeText = next->largeText;
                p.smallImage = next->smallImage;
                p.smallText = next->smallText;
                const auto addButton = [&p](const std::string& label, const std::string& url) {
                    if (!label.empty() && label.size() <= 32 &&
                        (url.starts_with("http://") || url.starts_with("https://")))
                        p.buttons.emplace_back(label, url);
                };
                addButton(next->button1Label, next->button1Url);
                addButton(next->button2Label, next->button2Url);
                client->Set(std::move(p));
            }
#endif
            ,
            &packManager.Choices(),
            [this](bool reload) {
                packManager.PackSettingsChanged(reload);
            },
            [this](abi::ClientFormState& out) {
                if (!form.IsOpen() || form.book || form.closing || form.answeredUntil)
                    return false;
                const auto& model = form.model;
                out.token = form.formToken;
                out.id = model.id;
                out.kind = static_cast<uint32_t>(model.type);
                out.ddui = form.ddui.has_value();
                out.title = model.title;
                out.content = model.content;
                out.canClose = model.showClose;
                if (model.type == ui::FormModel::Type::Modal)
                    out.rows = {{model.button1, true}, {model.button2, true}};
                else
                    for (const auto& button : model.buttons)
                        out.rows.push_back({button.text, ui::SelectableFormRow(button)});
                for (const auto& e : model.elements)
                    out.elements.push_back(
                        {static_cast<uint32_t>(e.kind), e.text, e.visible, e.disabled, e.options});
                return true;
            },
            [this](uint64_t token, int row) {
                if (!form.IsOpen() || form.book || form.ddui || form.closing || form.answeredUntil ||
                    form.queuedChoice || form.formToken != token)
                    return false;
                const auto& model = form.model;
                if (row == -1) {
                    if (!model.showClose)
                        return false;
                } else if (model.type == ui::FormModel::Type::Modal) {
                    if (row < 0 || row > 1)
                        return false;
                } else if (model.type != ui::FormModel::Type::Simple ||
                           !ui::FormButtonResponse(model.buttons, row))
                    return false;
                form.queuedChoice = row;
                return true;
            },
            [this](abi::ClientBookState& out) {
                if (!form.IsOpen() || !form.book || form.book->document.editable)
                    return false;
                const auto& document = form.book->document;
                out.token = document.token;
                out.title = document.title;
                out.author = document.author;
                out.page = static_cast<uint32_t>(form.book->page);
                for (const auto& page : document.pages)
                    out.pages.push_back(page.text);
                return true;
            },
            [this](abi::Op op, abi::Reader& r, abi::Writer& w) {
                return pluginApplicationOp(op, r, w);
            },
            [this](const std::string& fog) {
                return fogDefs.Resolve({fog}, FogType::Air).color;
            }}};
    }
}
