#include "world/level/lighting/LightStore.hpp"
#include "client/features/mods/ModHost.hpp"
#include "perlin_abi.h"
#include "client/features/replay/Studio.hpp"
#include "world/level/Level.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <cmath>
#include <limits>
#include <utility>
#include "client/systems/resources/TexturePack.hpp"
#include <algorithm>
#include <expected>

namespace perlin {
    namespace {
        bool ConvertActor(const abi::LocalActorState& in, entity::LocalActor& out) {
            out.type = in.type;
            out.nameTag = in.nameTag;
            out.x = in.x;
            out.y = in.y;
            out.z = in.z;
            out.yaw = in.yaw;
            out.pitch = in.pitch;
            out.headYaw = in.headYaw;
            out.scale = in.scale;
            out.variant = in.variant;
            out.markVariant = in.markVariant;
            out.color = in.color;
            out.onGround = in.onGround;
            if (in.variables.size() > 128)
                return false;
            for (const auto& var : in.variables) {
                std::string name = var.name;
                for (char& c : name)
                    if (c >= 'A' && c <= 'Z')
                        c = static_cast<char>(c - 'A' + 'a');
                if (name.starts_with("variable."))
                    name.erase(0, 9);
                else if (name.starts_with("v."))
                    name.erase(0, 2);
                out.variables[name] = var.value;
            }
            return entity::ValidLocalActor(out);
        }
        abi::LocalActorState ConvertActor(const entity::LocalActor& in) {
            abi::LocalActorState out;
            out.type = in.type;
            out.nameTag = in.nameTag;
            out.x = in.x;
            out.y = in.y;
            out.z = in.z;
            out.yaw = in.yaw;
            out.pitch = in.pitch;
            out.headYaw = in.headYaw;
            out.scale = in.scale;
            out.variant = in.variant;
            out.markVariant = in.markVariant;
            out.color = in.color;
            out.onGround = in.onGround;
            for (const auto& [name, value] : in.variables)
                out.variables.push_back({name, value});
            return out;
        }
    }

    void ModHost::SetupModAutomation() {
        using abi::Op;
        using abi::Status;
        using mods::CallContext;
#if PERLIN_API_REVISION >= 9
        scope.Handle<Op::TimerSet>([this](CallContext& ctx, const abi::TimerSpec& r) {
            return pluginAsync.SetTimer(ctx.plugin, r);
        });
        scope.Handle<Op::TimerList>([this](CallContext& ctx) {
            return pluginAsync.ListTimers(ctx.plugin);
        });
        scope.Handle<Op::TimerAcknowledge>([this](CallContext& ctx, const abi::TimerAcknowledgeRequest& r) {
            return pluginAsync.AckTimer(ctx.plugin, r.id, r.count);
        });
        scope.Handle<Op::TimerCancel>([this](CallContext& ctx, const abi::TimerCancelRequest& r) {
            return pluginAsync.CancelTimer(ctx.plugin, r.id);
        });
        scope.Handle<Op::DataJobSubmit>([this](CallContext& ctx, const abi::DataJobSpec& r) {
            return pluginAsync.Submit(ctx.plugin, r);
        });
        scope.Handle<Op::DataJobList>([this](CallContext& ctx) {
            return pluginAsync.List(ctx.plugin);
        });
        scope.Handle<Op::DataJobGet>([this](CallContext& ctx, const abi::DataJobGetRequest& r) {
            return pluginAsync.Get(ctx.plugin, r.id);
        });
        scope.Handle<Op::DataJobCancel>([this](CallContext& ctx, const abi::DataJobCancelRequest& r) {
            return pluginAsync.Cancel(ctx.plugin, r.id);
        });
        scope.Handle<Op::DataJobRelease>([this](CallContext& ctx, const abi::DataJobReleaseRequest& r) {
            return pluginAsync.Release(ctx.plugin, r.id);
        });
#endif

#if PERLIN_API_REVISION >= 6
        scope.Handle<Op::ClientPerformanceGet>([this](CallContext&) {
            abi::ClientPerformanceInfo info;
            const auto fps = deps.frameStats().fps;
            info.renderer = deps.renderer ? deps.renderer->RendererName() : "";
            info.fps = fps;
            info.frameMsEstimate = fps > 0 ? 1000.f / fps : 0.f;
            info.fpsCap = deps.options.EffectiveFpsCap();
            info.renderDistance = deps.options.renderDistance;
            info.antiAliasing = deps.options.antiAliasing ? std::to_string(deps.options.antiAliasing) : "off";
            info.dynamicLights = deps.options.dynamicLights;
            info.lowLatency = false;
            info.batterySaver = false;
            info.adaptivePerformance = false;
            return info;
        });
        // Keep the published mod ABI stable, but the removed capture feature is unavailable.
        scope.Handle<Op::MomentsStatus>([](CallContext&) {
            return abi::MomentsInfo{};
        });
        scope.Handle<Op::MomentsSave>([](CallContext&) {
            return Status::Unavailable;
        });
#endif
        scope.Handle<Op::ResourceLayerList>([this](CallContext&) {
            const auto [generation, layers] = deps.texturePack.AssetLayers();
            abi::ResourceLayerSnapshot result;
            result.generation = generation;
            for (uint32_t i = 0; i < layers.size(); ++i)
                result.layers.push_back({i, layers[i].name, layers[i].java});
            return result;
        });
        scope.Handle<Op::ResourceLayerRead>([this](CallContext&, const abi::ResourceLayerReadRequest& req)
                                                -> std::expected<abi::ResourceLayerReadResponse, Status> {
            abi::ResourceLayerReadResponse result;
            if (!deps.texturePack.AssetRead(req.generation, req.index, req.path, result.data))
                return std::unexpected(Status::NotFound);
            return result;
        });
        scope.Handle<Op::ResourceLayerFiles>([this](CallContext&, const abi::ResourceLayerFilesRequest& req)
                                                 -> std::expected<abi::ResourceLayerFilesResponse, Status> {
            abi::ResourceLayerFilesResponse result;
            if (!deps.texturePack.AssetFiles(req.generation, req.index, req.directory, req.suffix,
                                             result.files))
                return std::unexpected(Status::NotFound);
            return result;
        });
        scope.Handle<Op::ClientExit>([this](CallContext&) {
            if (!deps.window.Available())
                return Status::Unavailable;
            scope.PostMain([this] {
                deps.window.Quit();
            });
            return Status::Ok;
        });
        scope.Handle<Op::ClientHeadless>([this](CallContext&) {
            return deps.headless && deps.headless();
        });
        scope.Handle<Op::ReplaySubmit>(
            [this](CallContext& ctx, const abi::ReplayActionData& req) -> std::expected<uint64_t, Status> {
                if (!deps.studio)
                    return std::unexpected(Status::Unavailable);
                if (static_cast<int>(req.action) < 0 || static_cast<int>(req.action) > 10)
                    return std::unexpected(Status::BadArguments);
                const auto ticket = deps.studio().SubmitAutomation(req, ctx.plugin);
                if (!ticket)
                    return std::unexpected(Status::Unavailable);
                return ticket;
            });
        scope.Handle<Op::ReplayResult>(
            [this](CallContext& ctx,
                   const abi::ReplayResultRequest& req) -> std::expected<abi::ReplayCommandInfo, Status> {
                if (!deps.studio)
                    return std::unexpected(Status::Unavailable);
                if (auto result = deps.studio().AutomationResult(req.ticket, ctx.plugin))
                    return *result;
                return std::unexpected(Status::NotFound);
            });
#if PERLIN_API_REVISION >= 8
        scope.Handle<Op::ReplayJobCancel>([this](CallContext& ctx, const abi::ReplayJobCancelRequest& r) {
            if (!deps.studio)
                return Status::Unavailable;
            using C = replay::Studio::AutomationJobs::CancelResult;
            const auto v = deps.studio().CancelAutomation(ctx.plugin, r.ticket);
            return v == C::Cancelled ? Status::Ok : v == C::NotFound ? Status::NotFound : Status::Unavailable;
        });
        scope.Handle<Op::ReplayJobsGet>(
            [this](CallContext& ctx) -> std::expected<abi::ReplayJobsGetResponse, Status> {
                if (!deps.studio)
                    return std::unexpected(Status::Unavailable);
                return abi::ReplayJobsGetResponse{deps.studio().ListAutomation(ctx.plugin)};
            });
#endif
        scope.Handle<Op::ReplayStatus>([this](CallContext&) -> std::expected<abi::ReplayStateInfo, Status> {
            if (!deps.studio)
                return std::unexpected(Status::Unavailable);
            return deps.studio().AutomationState();
        });
        scope.Handle<Op::ReplayTimelineGet>(
            [this](CallContext&) -> std::expected<abi::ReplayTimelineData, Status> {
                if (!deps.studio)
                    return std::unexpected(Status::Unavailable);
                return deps.studio().AutomationTimeline();
            });
        scope.Handle<Op::LocalActorSpawn>(
            [this](CallContext& ctx, const abi::LocalActorState& req) -> std::expected<uint64_t, Status> {
                if (!modLive)
                    return std::unexpected(Status::Unavailable);
                entity::LocalActor actor;
                if (!ConvertActor(req, actor))
                    return std::unexpected(Status::BadArguments);
                auto id = modLive->SpawnLocalActor(ctx.plugin, actor);
                if (!id)
                    return std::unexpected(Status::Failed);
                return id;
            });
        scope.Handle<Op::LocalActorUpdate>([this](CallContext& ctx, const abi::LocalActorEntry& req) {
            if (!modLive)
                return Status::Unavailable;
            entity::LocalActor actor;
            if (!ConvertActor(req.state, actor))
                return Status::BadArguments;
            return modLive->UpdateLocalActor(ctx.plugin, req.id, actor) ? Status::Ok : Status::NotFound;
        });
        scope.Handle<Op::LocalActorGet>(
            [this](CallContext& ctx,
                   const abi::LocalActorGetRequest& req) -> std::expected<abi::LocalActorState, Status> {
                if (!modLive)
                    return std::unexpected(Status::Unavailable);
                if (auto actor = modLive->FindLocalActor(ctx.plugin, req.id))
                    return ConvertActor(*actor);
                return std::unexpected(Status::NotFound);
            });
        scope.Handle<Op::LocalActorRemove>([this](CallContext& ctx, const abi::LocalActorRemoveRequest& req) {
            if (!modLive)
                return Status::Unavailable;
            return modLive->RemoveLocalActor(ctx.plugin, req.id) ? Status::Ok : Status::NotFound;
        });
        scope.Handle<Op::LocalActorList>(
            [this](CallContext& ctx) -> std::expected<abi::LocalActorListResponse, Status> {
                if (!modLive)
                    return std::unexpected(Status::Unavailable);
                abi::LocalActorListResponse out;
                for (const auto& [id, actor] : modLive->LocalActors(ctx.plugin))
                    out.actors.push_back({id, ConvertActor(actor)});
                return out;
            });
    }
    namespace {
        bool AudioParams(float volume, float pitch, bool positional, double x, double y, double z,
                         float range) {
            (void)positional;
            return std::isfinite(volume) && volume >= 0 && volume <= 4 && std::isfinite(pitch) &&
                   pitch >= .01f && pitch <= 4 && std::isfinite(x) && std::abs(x) <= 3e7 &&
                   std::isfinite(y) && std::abs(y) <= 3e7 && std::isfinite(z) && std::abs(z) <= 3e7 &&
                   std::isfinite(range) && range >= 1 && range <= 256;
        }
        std::string VarName(std::string name) {
            for (char& c : name)
                if (c >= 'A' && c <= 'Z')
                    c = char(c - 'A' + 'a');
            if (name.starts_with("variable."))
                name.erase(0, 9);
            else if (name.starts_with("v."))
                name.erase(0, 2);
            return name;
        }
        bool ValidPost(const abi::PostEffectData& p) {
            const auto range = [](float v, float lo, float hi) {
                return std::isfinite(v) && v >= lo && v <= hi;
            };
            return p.ticks >= 0 && p.ticks <= 72000 && range(p.brightness, -1, 1) &&
                   range(p.contrast, 0, 4) && range(p.saturation, 0, 4) && range(p.gamma, .1f, 4) &&
                   range(p.tintStrength, 0, 1) && range(p.vignette, 0, 1) &&
                   range(p.vignetteRadius, 0, 1.4f) && range(p.blur, 0, 64) && range(p.grayscale, 0, 1) &&
                   range(p.invert, 0, 1);
        }
    }

    void ModHost::RefreshModMixerLocked() {
        audio::Volumes combined;
        for (const auto& [_, v] : extension.mixers)
            for (size_t i = 0; i < combined.v.size(); ++i)
                combined.v[i] *= v.v[i];
        deps.audioEngine.SetModVolumes(combined);
    }
    void ModHost::DropModExtensions(const std::string& plugin) {
        DropModLighting(plugin);
#if PERLIN_API_REVISION >= 9
        pluginAsync.Drop(plugin);
#endif
        if (deps.studio)
            deps.studio().DropAutomation(plugin);
        const bool removed = deps.texturePack.RemoveRuntime(plugin);
        std::lock_guard lock(extension.mutex);
        extension.assetsDirty |= removed;
        if (auto it = extension.voices.find(plugin); it != extension.voices.end()) {
            for (auto id : it->second)
                deps.audioEngine.Stop(id);
            extension.voices.erase(it);
        }
        if (extension.mixers.erase(plugin))
            RefreshModMixerLocked();
        std::erase_if(extension.replacements, [&](const auto& v) {
            return v.second == plugin;
        });
        extension.effects.erase(plugin);
        for (auto& [_, chunk] : extension.chunks)
            if (chunk.owner == plugin)
                chunk.owner.clear();
        {
            std::lock_guard hooks(modHooks.mutex);
            if (modHooks.customOwner == plugin) {
                modHooks.customOpen = false;
                modHooks.customOwner.clear();
            }
        }
    }
    void ModHost::PumpModExtensions() {
        bool reload = false;
        {
            std::lock_guard lock(extension.mutex);
            reload = std::exchange(extension.assetsDirty, false);
            const uint64_t generation = modLevel ? modLevel->clearCounter.load() : 0;
            if (modLive || extension.chunkLevel != modLevel || extension.chunkGeneration != generation) {
                extension.chunks.clear();
                extension.chunkLevel = modLevel;
                extension.chunkGeneration = generation;
            } else if (modLevel) {
                std::erase_if(extension.chunks, [&](const auto& c) {
                    if (!c.second.owner.empty())
                        return false;
                    modLevel->RemoveChunkIf(c.first.first, c.first.second, c.second.incarnation);
                    return true;
                });
            }
        }
        if (reload && deps.applyTexturePacks)
            deps.applyTexturePacks();
    }
    bool ModHost::ReplaceScreen(abi::ScreenRoute route, int w, int h) {
        if (deps.input.IsKeyDown(Key::Escape))
            return false;
        std::string owner;
        {
            std::lock_guard lock(extension.mutex);
            auto it = extension.replacements.find(route);
            if (it == extension.replacements.end())
                return false;
            owner = it->second;
        }
        const float scale = modHud ? float(std::max(1, modHud->Scale())) : 1.f;
        abi::Writer payload;
        payload.write(
            abi::EventScreenReplace{route, w, h, deps.input.MouseX() / scale, deps.input.MouseY() / scale});
        return deps.manager.DispatchToCancellable(owner, abi::Event::ScreenReplaceFrame, payload);
    }
    void ModHost::ApplyModPostEffect(FrameParams& params) {
        if (!deps.renderer || !deps.renderer->SupportsModPostEffect())
            return;
        std::lock_guard lock(extension.mutex);
        const auto now = Clock::now();
        std::erase_if(extension.effects, [&](const auto& e) {
            return e.second.first <= now;
        });
        if (extension.effects.empty())
            return;
        // Deterministic priority when multiple mods supply an effect; lexicographically first owner wins.
        const auto& q = extension.effects.begin()->second.second;
        auto& p = params.modPost;
        p.enabled = q.enabled;
        p.brightness = q.brightness;
        p.contrast = q.contrast;
        p.saturation = q.saturation;
        p.gamma = q.gamma;
        p.tint[0] = float((q.tint >> 16) & 255) / 255.f;
        p.tint[1] = float((q.tint >> 8) & 255) / 255.f;
        p.tint[2] = float(q.tint & 255) / 255.f;
        p.tintStrength = q.tintStrength;
        p.vignette = q.vignette;
        p.vignetteRadius = q.vignetteRadius;
        p.blur = q.blur;
        p.grayscale = q.grayscale;
        p.invert = q.invert;
    }
    void ModHost::SetupModExtensions() {
        using abi::Op;
        using abi::Status;
        using mods::CallContext;
        deps.manager.SetCleanup(scope.Id(), [this](const std::string& plugin) {
            DropModExtensions(plugin);
        });
        // Parse the bounded asset envelope manually before allocating data, including aggregate length limits.
        scope.Register(Op::RuntimeAssetsReplace, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            if (r.Remaining() > runtime_assets::MaxBytes + 65536)
                return Status::BadArguments;
            auto n = r.get<uint32_t>();
            if (!r.Ok() || n > runtime_assets::MaxFiles)
                return Status::BadArguments;
            runtime_assets::Files files;
            size_t total = 0;
            for (uint32_t i = 0; i < n; ++i) {
                auto path = r.str();
                auto bytes = r.bytes_view();
                if (!r.Ok() || !runtime_assets::Path(path) || files.contains(path) ||
                    bytes.size() > runtime_assets::MaxBytes - total)
                    return Status::BadArguments;
                total += bytes.size();
                files.emplace(std::move(path), std::vector<uint8_t>(bytes.begin(), bytes.end()));
            }
            if (r.Remaining())
                return Status::BadArguments;
            if (!deps.texturePack.ReplaceRuntime(ctx.plugin, std::move(files)))
                return Status::Failed;
            std::lock_guard lock(extension.mutex);
            extension.assetsDirty = true;
            return Status::Ok;
        });
        scope.Handle<Op::RuntimeAssetsList>([this](CallContext& ctx) {
            return abi::RuntimeAssetsListResponse{deps.texturePack.RuntimeFiles(ctx.plugin)};
        });
        scope.Handle<Op::AudioVoiceStart>(
            [this](CallContext& ctx, const abi::AudioVoiceData& q) -> std::expected<uint64_t, Status> {
                if (q.name.size() > 128 || q.sampleRate < 8000 || q.sampleRate > 96000 || q.channels < 1 ||
                    q.channels > 2 || q.pcm.empty() || q.pcm.size() > (2u << 20) ||
                    q.pcm.size() % (q.channels * 2) || static_cast<int>(q.category) < 0 ||
                    static_cast<int>(q.category) >= audio::kCategoryCount ||
                    !AudioParams(q.volume, q.pitch, q.positional, q.x, q.y, q.z, q.range))
                    return std::unexpected(Status::BadArguments);
                if (!deps.audioEngine.DeviceOpen())
                    return std::unexpected(Status::Unavailable);
                std::lock_guard lock(extension.mutex);
                auto& ids = extension.voices[ctx.plugin];
                std::erase_if(ids, [&](auto id) {
                    return !deps.audioEngine.Active(id);
                });
                if (ids.size() >= 16)
                    return std::unexpected(Status::Failed);
                auto pcm = std::make_shared<audio::Pcm>();
                pcm->rate = int(q.sampleRate);
                pcm->channels = int(q.channels);
                pcm->samples.resize(q.pcm.size() / 2);
                for (size_t i = 0; i < pcm->samples.size(); ++i)
                    pcm->samples[i] =
                        static_cast<int16_t>(uint16_t(q.pcm[2 * i]) | (uint16_t(q.pcm[2 * i + 1]) << 8));
                audio::Voice v;
                v.pcm = std::move(pcm);
                v.name = "mod:" + ctx.plugin + ":" + q.name;
                v.category = static_cast<audio::Category>(q.category);
                v.volume = q.volume;
                v.pitch = q.pitch;
                v.positional = q.positional;
                v.position = {q.x, q.y, q.z};
                v.range = q.range;
                v.loop = q.loop;
                v.allowMerge = false;
                v.bypassRangeCheck = true;
                auto id = deps.audioEngine.Start(std::move(v));
                if (!id)
                    return std::unexpected(Status::Failed);
                ids.insert(id);
                return id;
            });
        scope.Handle<Op::AudioVoiceUpdate>([this](CallContext& ctx, const abi::AudioVoiceControl& q) {
            if (!AudioParams(q.volume, q.pitch, q.positional, q.x, q.y, q.z, q.range))
                return Status::BadArguments;
            std::lock_guard lock(extension.mutex);
            auto it = extension.voices.find(ctx.plugin);
            if (it == extension.voices.end() || !it->second.contains(q.id))
                return Status::NotFound;
            return deps.audioEngine.UpdateVoice(q.id, q.volume, q.pitch, q.paused, q.positional,
                                                {q.x, q.y, q.z}, q.range)
                       ? Status::Ok
                       : Status::NotFound;
        });
        scope.Handle<Op::AudioVoiceSeek>([this](CallContext& ctx, const abi::AudioVoiceSeekRequest& q) {
            if (!std::isfinite(q.seconds) || q.seconds < 0)
                return Status::BadArguments;
            std::lock_guard lock(extension.mutex);
            auto it = extension.voices.find(ctx.plugin);
            if (it == extension.voices.end() || !it->second.contains(q.id) || !deps.audioEngine.Active(q.id))
                return Status::NotFound;
            deps.audioEngine.Seek(q.id, q.seconds);
            return Status::Ok;
        });
        scope.Handle<Op::AudioVoiceStop>([this](CallContext& ctx, const abi::AudioVoiceStopRequest& q) {
            std::lock_guard lock(extension.mutex);
            auto it = extension.voices.find(ctx.plugin);
            if (it == extension.voices.end() || !it->second.erase(q.id))
                return Status::NotFound;
            deps.audioEngine.Stop(q.id);
            return Status::Ok;
        });
        scope.Handle<Op::AudioVoiceList>([this](CallContext& ctx) {
            abi::AudioVoiceListResponse out;
            std::lock_guard lock(extension.mutex);
            auto it = extension.voices.find(ctx.plugin);
            if (it != extension.voices.end())
                for (auto id : it->second)
                    if (deps.audioEngine.Active(id))
                        out.ids.push_back(id);
            return out;
        });
        scope.Handle<Op::AudioMixerGet>([this](CallContext&) {
            abi::AudioMixerGetResponse out;
            const auto v = deps.audioEngine.EffectiveVolumes();
            out.gains.assign(v.v.begin(), v.v.end());
            out.activeVoices = static_cast<uint32_t>(deps.audioEngine.Active());
            out.deviceOpen = deps.audioEngine.DeviceOpen();
            return out;
        });
        scope.Handle<Op::AudioMixerSet>([this](CallContext& ctx, const abi::AudioMixerSetRequest& q) {
            if (!q.gains.empty() &&
                (q.gains.size() != audio::kCategoryCount || std::ranges::any_of(q.gains, [](float f) {
                     return !std::isfinite(f) || f < 0 || f > 1;
                 })))
                return Status::BadArguments;
            std::lock_guard lock(extension.mutex);
            if (q.gains.empty())
                extension.mixers.erase(ctx.plugin);
            else {
                audio::Volumes v;
                std::ranges::copy(q.gains, v.v.begin());
                extension.mixers[ctx.plugin] = v;
            }
            RefreshModMixerLocked();
            return Status::Ok;
        });
        scope.Handle<Op::ScreenReplace>([this](CallContext& ctx, const abi::ScreenReplacement& q) {
            if (static_cast<unsigned>(q.route) > 11)
                return Status::BadArguments;
            std::lock_guard lock(extension.mutex);
            auto it = extension.replacements.find(q.route);
            if (it != extension.replacements.end() && it->second != ctx.plugin)
                return Status::Denied;
            if (q.enabled)
                extension.replacements[q.route] = ctx.plugin;
            else if (it != extension.replacements.end())
                extension.replacements.erase(it);
            return Status::Ok;
        });
        scope.Handle<Op::ScreenReplaceList>([this](CallContext& ctx) {
            abi::ScreenReplaceListResponse out;
            std::lock_guard lock(extension.mutex);
            for (const auto& [id, owner] : extension.replacements)
                if (owner == ctx.plugin)
                    out.routes.push_back(id);
            return out;
        });
        scope.Handle<Op::ScreenCloseCustom>([this](CallContext& ctx) {
            std::lock_guard lock(modHooks.mutex);
            if (!modHooks.customOpen || modHooks.customOwner != ctx.plugin)
                return Status::NotFound;
            modHooks.customOpen = false;
            modHooks.customOwner.clear();
            scope.PostMain([this] {
                if (!deps.chat.IsOpen() && !deps.screenFlags().pause && !deps.screenFlags().inventory)
                    deps.input.SetTextMode(false);
            });
            return Status::Ok;
        });
        scope.Handle<Op::VirtualSectionSet>([this](CallContext& ctx, const abi::VirtualSection& q) {
            if (modLive || !modLevel)
                return Status::Unavailable;
            if (q.sectionY < Chunk::MIN_Y / 16 || q.sectionY >= (Chunk::MIN_Y + Chunk::HEIGHT) / 16 ||
                std::abs(int64_t(q.chunkX)) > 1875000 || std::abs(int64_t(q.chunkZ)) > 1875000 ||
                q.palette.empty() || q.palette.size() > 4096 || q.indices.size() != 4096 ||
                (!q.liquids.empty() && q.liquids.size() != 4096) ||
                (!q.biomes.empty() && q.biomes.size() != 4096))
                return Status::BadArguments;
            auto invalid = [&](uint16_t index) {
                return index >= q.palette.size();
            };
            if (std::ranges::any_of(q.indices, invalid) || std::ranges::any_of(q.liquids, invalid))
                return Status::BadArguments;
            std::lock_guard lock(extension.mutex);
            auto key = std::pair{q.chunkX, q.chunkZ};
            auto gen = modLevel->clearCounter.load();
            if (extension.chunkLevel != modLevel || extension.chunkGeneration != gen) {
                extension.chunks.clear();
                extension.chunkLevel = modLevel;
                extension.chunkGeneration = gen;
            }
            auto it = extension.chunks.find(key);
            auto target = modLevel->CaptureChunkWriteTarget(q.chunkX, q.chunkZ);
            if (it != extension.chunks.end() && it->second.incarnation != target.incarnation) {
                extension.chunks.erase(it);
                it = extension.chunks.end();
            }
            if (it != extension.chunks.end() && it->second.owner != ctx.plugin)
                return Status::Denied;
            if (it == extension.chunks.end()) {
                if (extension.chunks.size() >= 256 ||
                    std::ranges::count_if(extension.chunks, [&](const auto& c) {
                        return c.second.owner == ctx.plugin;
                    }) >= 64)
                    return Status::Failed;
                if (!modLevel->EnsureChunk(q.chunkX, q.chunkZ))
                    return Status::Denied;
                target = modLevel->CaptureChunkWriteTarget(q.chunkX, q.chunkZ);
                if (!target.incarnation)
                    return Status::Unavailable;
                extension.chunks.emplace(key, ExtensionState::OwnedChunk{ctx.plugin, target.incarnation});
            }
            auto& palette = ModPalette();
            std::vector<uint16_t> ids;
            ids.reserve(q.palette.size());
            for (auto id : q.palette)
                ids.push_back(palette.InternRuntime(static_cast<int32_t>(id)));
            std::array<uint16_t, 4096> blocks{}, liquids{};
            for (size_t i = 0; i < 4096; ++i) {
                blocks[i] = ids[q.indices[i]];
                if (!q.liquids.empty())
                    liquids[i] = ids[q.liquids[i]];
            }
            auto prepared =
                Chunk::PrepareSection(blocks.data(), q.liquids.empty() ? nullptr : liquids.data());
            if (!modLevel->SetPreparedSubChunk(q.chunkX, q.chunkZ, q.sectionY, std::move(prepared), target))
                return Status::Unavailable;
            if (!q.biomes.empty())
                modLevel->SetBiomeSubChunk(q.chunkX, q.chunkZ, q.sectionY, q.biomes.data());
            return Status::Ok;
        });
        scope.Handle<Op::VirtualChunkRemove>(
            [this](CallContext& ctx, const abi::VirtualChunkRemoveRequest& q) {
                if (modLive || !modLevel)
                    return Status::Unavailable;
                std::lock_guard lock(extension.mutex);
                if (extension.chunkLevel != modLevel ||
                    extension.chunkGeneration != modLevel->clearCounter.load())
                    return Status::NotFound;
                auto it = extension.chunks.find({q.x, q.z});
                if (it == extension.chunks.end() || it->second.owner != ctx.plugin)
                    return Status::NotFound;
                bool removed = modLevel->RemoveChunkIf(q.x, q.z, it->second.incarnation);
                extension.chunks.erase(it);
                return removed ? Status::Ok : Status::NotFound;
            });
        scope.Handle<Op::LocalActorMove>([this](CallContext& ctx, const abi::LocalActorTransform& q) {
            if (!modLive)
                return Status::Unavailable;
            auto a = modLive->FindLocalActor(ctx.plugin, q.id);
            if (!a)
                return Status::NotFound;
            a->x = q.x;
            a->y = q.y;
            a->z = q.z;
            a->yaw = q.yaw;
            a->pitch = q.pitch;
            a->headYaw = q.headYaw;
            if (!entity::ValidLocalActor(*a))
                return Status::BadArguments;
            return modLive->UpdateLocalActor(ctx.plugin, q.id, *a) ? Status::Ok : Status::NotFound;
        });
        scope.Handle<Op::LocalActorVariableSet>(
            [this](CallContext& ctx, const abi::LocalActorVariableSetRequest& q) {
                if (!modLive)
                    return Status::Unavailable;
                auto a = modLive->FindLocalActor(ctx.plugin, q.id);
                if (!a)
                    return Status::NotFound;
                a->variables[VarName(q.name)] = q.value;
                if (!entity::ValidLocalActor(*a))
                    return Status::BadArguments;
                return modLive->UpdateLocalActor(ctx.plugin, q.id, *a) ? Status::Ok : Status::NotFound;
            });
        scope.Handle<Op::LocalActorVariableRemove>(
            [this](CallContext& ctx, const abi::LocalActorVariableRemoveRequest& q) {
                if (!modLive)
                    return Status::Unavailable;
                auto a = modLive->FindLocalActor(ctx.plugin, q.id);
                if (!a || !a->variables.erase(VarName(q.name)))
                    return Status::NotFound;
                return modLive->UpdateLocalActor(ctx.plugin, q.id, *a) ? Status::Ok : Status::NotFound;
            });
        scope.Handle<Op::PostEffect>([this](CallContext& ctx, const abi::PostEffectData& q) {
            if (!ValidPost(q))
                return Status::BadArguments;
            std::lock_guard lock(extension.mutex);
            if (!q.enabled) {
                extension.effects.erase(ctx.plugin);
                return Status::Ok;
            }
            if (!deps.renderer || !deps.renderer->SupportsModPostEffect())
                return Status::Unavailable;
            extension.effects[ctx.plugin] = {
                q.ticks ? Clock::now() + std::chrono::milliseconds(50ll * q.ticks) : TimePoint::max(), q};
            return Status::Ok;
        });
        scope.Handle<Op::PostEffectGet>([this](CallContext& ctx) {
            std::lock_guard lock(extension.mutex);
            auto it = extension.effects.find(ctx.plugin);
            return it != extension.effects.end() && it->second.first > Clock::now() ? it->second.second
                                                                                    : abi::PostEffectData{};
        });
        scope.Handle<Op::PostEffectAvailable>([this](CallContext&) {
            return deps.renderer && deps.renderer->SupportsModPostEffect();
        });
    }
    void ModHost::SyncModLightingWorld(Level* level, int dimension) {
        std::lock_guard lock(modLighting.mutex);
        const uint64_t generation = level ? level->clearCounter.load(std::memory_order_acquire) : 0;
        if (modLighting.level != level || modLighting.dimension != dimension ||
            modLighting.generation != generation) {
            modLighting.points.clear();
            modLighting.level = level;
            modLighting.dimension = dimension;
            modLighting.generation = generation;
        }
    }
    void ModHost::CollectModLights(std::vector<dynlight::Light>& out) {
        std::lock_guard lock(modLighting.mutex);
        for (const auto& [owner, lights] : modLighting.points)
            for (const auto& light : lights)
                out.push_back({{light.x, light.y, light.z}, light.level});
    }
    void ModHost::DropModLighting(const std::string& plugin) {
        if (deps.lighting)
            deps.lighting->DropPluginLighting(plugin);
        std::lock_guard lock(modLighting.mutex);
        modLighting.points.erase(plugin);
    }
    void ModHost::SetupModLighting() {
#if PERLIN_API_REVISION >= 7
        using abi::Op;
        using abi::Status;
        using mods::CallContext;
        scope.Handle<Op::ClientFullbrightSet>(
            [this](CallContext& ctx, const abi::ClientFullbrightSetRequest& r) {
                if (!deps.lighting)
                    return Status::Unavailable;
                deps.lighting->SetPluginFullbright(ctx.plugin, r.enabled);
                return Status::Ok;
            });
        scope.Handle<Op::ClientLightingGet>(
            [this](CallContext& ctx) -> std::expected<abi::ClientLightingStatus, Status> {
                if (!deps.lighting)
                    return std::unexpected(Status::Unavailable);
                abi::ClientLightingStatus out;
                out.ownFullbright = deps.lighting->OwnFullbright(ctx.plugin);
                out.effectiveFullbright = ModFullbright();
                for (const auto& r : deps.lighting->PluginRules(ctx.plugin))
                    out.rules.push_back({r.block, r.emission, r.opacity});
                return out;
            });
        scope.Handle<Op::ClientBlockLightingReplace>(
            [this](CallContext& ctx, const abi::ClientBlockLightingReplaceRequest& r) {
                if (!deps.lighting)
                    return Status::Unavailable;
                if (r.rules.size() > PluginLighting::MaxRules)
                    return Status::BadArguments;
                std::vector<PluginLightRule> rules;
                rules.reserve(r.rules.size());
                for (const auto& rule : r.rules)
                    rules.push_back({rule.block, rule.emission, rule.opacity});
                return deps.lighting->ReplacePluginRules(ctx.plugin, std::move(rules)) ? Status::Ok
                                                                                       : Status::BadArguments;
            });
        scope.Handle<Op::ClientLightSampleAt>([this](CallContext&, const abi::ClientLightSampleAtRequest& r)
                                                  -> std::expected<abi::ClientLightSample, Status> {
            if (!deps.lighting || !modLevel)
                return std::unexpected(Status::Unavailable);
            if (r.y < Chunk::MIN_Y || r.y >= Chunk::MIN_Y + Chunk::HEIGHT ||
                std::abs(static_cast<int64_t>(r.x)) > 30000000 ||
                std::abs(static_cast<int64_t>(r.z)) > 30000000)
                return std::unexpected(Status::BadArguments);
            std::unique_lock lock(modLevel->mutex, std::try_to_lock);
            if (!lock.owns_lock())
                return std::unexpected(Status::Unavailable);
            const ChunkPos pos{r.x >> 4, r.z >> 4};
            auto it = modLevel->chunks.find(pos);
            if (it == modLevel->chunks.end())
                return std::unexpected(Status::NotFound);
            const uint16_t id = it->second.Get(r.x & 15, r.y, r.z & 15);
            ChunkLighting::Result lit;
            LightStore& store = LightStore::For(*modLevel, *deps.lighting);
            std::unique_lock storeLock(store.storeMutex, std::try_to_lock);
            if (!storeLock.owns_lock())
                return std::unexpected(Status::Unavailable);
            store.ExtractHeld(*modLevel, pos, r.y, r.y, lit);
            const uint8_t value = lit.At(r.x & 15, r.y, r.z & 15);
            const auto props = deps.lighting->Resolve(id);
            return abi::ClientLightSample{ChunkLighting::Result::Block(value),
                                          ChunkLighting::Result::Sky(value), props.emission, props.opacity,
                                          ModFullbright()};
        });
        scope.Handle<Op::ClientPointLightsReplace>(
            [this](CallContext& ctx, const abi::ClientPointLightsReplaceRequest& r) {
                if (r.lights.size() > 32)
                    return Status::BadArguments;
                std::vector<ModLighting::Point> points;
                points.reserve(r.lights.size());
                for (const auto& l : r.lights) {
                    if (!std::isfinite(l.x) || !std::isfinite(l.y) || !std::isfinite(l.z) ||
                        !std::isfinite(l.level) || std::abs(l.x) > 30000000 || std::abs(l.z) > 30000000 ||
                        std::abs(l.y) > 4096 || l.level < 0 || l.level > 15)
                        return Status::BadArguments;
                    if (l.level > 0)
                        points.push_back({l.x, l.y, l.z, l.level});
                }
                std::lock_guard lock(modLighting.mutex);
                if (!modLighting.level && !points.empty())
                    return Status::Unavailable;
                size_t total = points.size();
                for (const auto& [owner, list] : modLighting.points)
                    if (owner != ctx.plugin)
                        total += list.size();
                if (total > 128)
                    return Status::Unavailable;
                if (points.empty())
                    modLighting.points.erase(ctx.plugin);
                else
                    modLighting.points[ctx.plugin] = std::move(points);
                return Status::Ok;
            });
        scope.Handle<Op::ClientPointLightsGet>([this](CallContext& ctx) {
            abi::ClientPointLightsGetResponse out;
            std::lock_guard lock(modLighting.mutex);
            if (auto it = modLighting.points.find(ctx.plugin); it != modLighting.points.end())
                for (const auto& l : it->second)
                    out.lights.push_back({l.x, l.y, l.z, l.level});
            return out;
        });
#endif
    }

}
