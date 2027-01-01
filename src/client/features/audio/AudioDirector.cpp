#include "client/features/audio/AudioDirector.hpp"
#include "client/ui/HudFeed.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

#include "util/Log.hpp"

namespace perlin::audio {
    namespace {
        double ClockSeconds() {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
    }

    void AudioDirector::OpenOnce() {
        if (!opened) {
            opened = true;
            if (!deps.engine.Open())
                Log("audio", "running without an output device");
        }
        if (hooked)
            return;
        hooked = true;
        deps.sounds.SetBlockNamer([this](int32_t runtimeId) {
            return deps.palette.Registry().Name(deps.palette.InternRuntime(runtimeId));
        });
        deps.sounds.SetBlockResourceKey([this](const std::string& name) {
            return deps.palette.ResourcePackKey(name);
        });
        deps.sounds.SetSubtitleHook(
            [this](const std::string& sound, const glm::dvec3& position, float volume, bool global) {
                if (deps.options.sound.subtitles)
                    subtitles.Add(sound, position, volume, global, ClockSeconds());
            });
    }

    void AudioDirector::UpdateListener(GameSession* live, bool background) {
        Volumes volumes;
        const SoundSettings& v = deps.options.sound;
        volumes.v = {background && v.muteUnfocused ? 0.f : v.master,
                     v.music,
                     v.record,
                     v.weather,
                     v.block,
                     v.hostile,
                     v.neutral,
                     v.player,
                     v.ambient,
                     v.voice};
        deps.engine.SetVolumes(volumes);
        const bool atCamera = live && live->Camera().PoseActive() && !live->Camera().AudioAtPlayer();
        const CameraPose p = atCamera ? live->Camera().Pose() : CameraPose{};
        if (atCamera) {
            listenerPosition = {p.position.x, p.position.y, p.position.z};
            deps.engine.SetListener(listenerPosition, p.yaw - 90.0f);
        } else if (live && live->Camera().PoseActive() && live->Camera().AudioAtPlayer()) {
            const CameraPose playerView = live->Camera().PlayerPose();
            listenerPosition = playerView.position;
            deps.engine.SetListener(listenerPosition, playerView.yaw - 90.0f);
        } else {
            listenerPosition = {deps.camera.x, deps.camera.y, deps.camera.z};
            deps.engine.SetListener(listenerPosition, deps.camera.yaw - 90.0f);
        }
    }

    bool AudioDirector::EchoesLocalPlace(const session::SoundRequest& r, const std::string& lowered) const {
        if (lowered != "place" && lowered != "placeblock" && lowered != "itemuseon")
            return false;
        if (Clock::now() - lastLocalPlace.at >= std::chrono::milliseconds(900))
            return false;
        return std::abs(static_cast<int>(std::floor(r.x)) - lastLocalPlace.x) <= 1 &&
               std::abs(static_cast<int>(std::floor(r.y)) - lastLocalPlace.y) <= 1 &&
               std::abs(static_cast<int>(std::floor(r.z)) - lastLocalPlace.z) <= 1;
    }

    bool AudioDirector::EchoesLocalThrow(const session::SoundRequest& r, const std::string& lowered,
                                         Clock::time_point now) {
        std::erase_if(localThrows, [&](const LocalThrow& thrown) {
            return now - thrown.at >= std::chrono::milliseconds(900);
        });
        if (lowered != "throw" || (!r.entityType.empty() && r.entityType != "minecraft:player"))
            return false;
        const auto own = std::ranges::find_if(localThrows, [&](const LocalThrow& thrown) {
            const glm::dvec3 away = thrown.position - glm::dvec3(r.x, r.y, r.z);
            return glm::dot(away, away) < 9.0;
        });
        if (own == localThrows.end())
            return false;
        localThrows.erase(own);
        return true;
    }

    void AudioDirector::DispatchRequests(GameSession& live) {
        for (const session::SoundRequest& r : live.Events().TakeSounds()) {
            const glm::dvec3 at(r.x, r.y, r.z);
            if (deps.noteSound)
                deps.noteSound(r);
            switch (r.kind) {
            case session::SoundRequest::Kind::Named: {
                const bool breaking =
                    !r.global && !r.handle &&
                    (r.name.starts_with("dig.") ||
                     ((r.name.starts_with("block.") || r.name.starts_with("minecraft:block.")) &&
                      r.name.ends_with(".break")));
                if (breaking && deps.sounds.breaks.Echo(r.x, r.y, r.z))
                    break;
                if (r.serverInitiated && !r.bypassListenerRangeCheck) {
                    const glm::vec3 delta = glm::vec3(at) - glm::vec3(listenerPosition);
                    const float range = 16.0f * (r.volume > 1.0f ? r.volume : 1.0f);
                    if (!(glm::dot(delta, delta) < range * range))
                        break;
                }
                const PlaybackOptions playback{r.loopCount, r.serverInitiated || r.bypassListenerRangeCheck,
                                               r.handle.has_value(), r.playbackPositionSeconds,
                                               r.javaSource.has_value()};
                uint64_t id = deps.sounds.PlayNamed(r.name, at, r.volume, r.pitch, !r.global, playback);
                if (breaking && id != 0)
                    deps.sounds.breaks.Played(r.x, r.y, r.z, false);
                if (id == 0 && live.gameEdition() == SessionEdition::Java &&
                    (r.name == "game.player.hurt" || r.name == "game.player.die"))
                    id = deps.sounds.PlayNamed("damage.hit", at, r.volume, r.pitch, !r.global, playback);
                if (r.serverInitiated && id != 0)
                    serverVoices.insert(id);
                if (r.javaSource && id != 0)
                    javaVoices[id] = {*r.javaSource, r.name};

                if (r.handle && id != 0)
                    serverSounds[*r.handle] = id;
                break;
            }
            case session::SoundRequest::Kind::Level: {
                std::string lowered = r.name;
                std::ranges::transform(lowered, lowered.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                if (EchoesLocalPlace(r, lowered) || EchoesLocalThrow(r, lowered, Clock::now()))
                    break;
                const bool breaking = (lowered == "break" || lowered == "breakblock" ||
                                       lowered == "extinguishfire" || lowered == "extinguish.fire") &&
                                      !r.global;
                if (breaking && deps.sounds.breaks.Echo(r.x, r.y, r.z))
                    break;
                if (deps.sounds.PlayLevelSound(r.name, at, r.extra, r.entityType, r.baby, r.global) &&
                    breaking)
                    deps.sounds.breaks.Played(r.x, r.y, r.z, false);
                break;
            }
            case session::SoundRequest::Kind::Stop:
                if (r.javaSource) {
                    for (const auto& [voice, sound] : javaVoices) {
                        if (sound.first == *r.javaSource && (r.name.empty() || sound.second == r.name))
                            deps.engine.Stop(voice);
                    }
                } else if (r.stopAll) {
                    deps.sounds.CancelPending();
                    deps.engine.StopAll();
                } else
                    deps.sounds.Stop(r.name);
                break;
            case session::SoundRequest::Kind::Control: {
                if (!r.handle)
                    break;
                const auto found = serverSounds.find(*r.handle);
                if (found == serverSounds.end())
                    break;
                const uint64_t id = found->second;
                switch (r.control) {
                case session::SoundRequest::Control::Stop:
                    deps.engine.Stop(id);
                    serverSounds.erase(found);
                    break;
                case session::SoundRequest::Control::Volume:
                    deps.engine.SetVolume(id, r.controlValue);
                    break;
                case session::SoundRequest::Control::Pitch:
                    deps.engine.SetPitch(id, r.controlValue);
                    break;
                case session::SoundRequest::Control::Fade:
                    deps.engine.FadeVolume(id, r.controlDuration, r.controlValue);
                    break;
                case session::SoundRequest::Control::Seek:
                    deps.engine.Seek(id, r.controlValue);
                    break;
                case session::SoundRequest::Control::Pause:
                    deps.engine.SetScriptPaused(id, true);
                    break;
                case session::SoundRequest::Control::Resume:
                    deps.engine.SetScriptPaused(id, false);
                    break;
                }
                break;
            }
            }
        }
    }

    void AudioDirector::UpdateMovement(GameSession& live, float dt) {
        Level& level = live.NetLevel();
        MovementSounds::Port port;
        port.blockAt = [&level, this](int x, int y, int z, std::string& name) {
            bool loaded = false;
            const uint16_t id = level.GetBlock(x, y, z, loaded);
            if (!loaded)
                return false;
            name = deps.palette.Registry().Name(id);
            return true;
        };
        port.hasBlockSound = [this](const std::string& name) {
            return !deps.sounds.BlockSoundType(name).empty();
        };
        port.playerEvent = [this](const std::string& event, const glm::dvec3& at, float volume) {
            deps.sounds.PlayEntityEvent("minecraft:player", event, at, false, volume);
        };
        port.blockEvent = [this](const std::string& name, const std::string& event, const glm::dvec3& at) {
            deps.sounds.PlayBlockEvent(name, event, at);
        };
        const bool spectator = ui::GameModeFromProtocol(live.GameType()) == ui::GameMode::Spectator;
        bool sneaking = deps.player.Sneaking();
        if (deps.recorded && live.Observers().replayMode) {
            if (const auto state = RecordedState(level, sneaking))
                movement.Update(*state, sneaking, spectator, dt, port);
            return;
        }
        lastRecorded.reset();
        movement.Update(deps.player.State(), sneaking, spectator, dt, port);
    }

    // A replay only knows where its player was. The ground, the water and the speed follow from that.
    std::optional<physics::State> AudioDirector::RecordedState(Level& level, bool& sneaking) {
        const auto now = deps.recorded();
        const auto before = std::exchange(lastRecorded, now);
        if (!now || !before || now->timeMs <= before->timeMs)
            return std::nullopt;
        const glm::dvec3 step = now->feet - before->feet;
        constexpr double tickMs = 50, farthest = 8, slowestStep = 2.0 / 20;
        const double ticks = (now->timeMs - before->timeMs) / tickMs;
        if (glm::length(step) > farthest) {
            movement.Forget();
            return std::nullopt;
        }
        const auto nameAt = [&](double y) {
            bool loaded = false;
            const uint16_t id =
                level.GetBlock(static_cast<int>(std::floor(now->feet.x)), static_cast<int>(std::floor(y)),
                               static_cast<int>(std::floor(now->feet.z)), loaded);
            return loaded && id ? deps.palette.Registry().Name(id) : std::string();
        };
        physics::State state;
        state.x = now->feet.x;
        state.y = now->feet.y;
        state.z = now->feet.z;
        state.vx = step.x / ticks;
        state.vy = step.y / ticks;
        state.vz = step.z / ticks;
        state.inWater = nameAt(now->feet.y + 0.2).ends_with("water");
        const std::string floor = nameAt(now->feet.y - 0.1);
        state.onGround = !floor.empty() && !floor.ends_with("water") && std::abs(state.vy) < 0.01;
        sneaking = std::hypot(state.vx, state.vz) < slowestStep;
        return state;
    }

    void AudioDirector::EndGlide() {
        if (glideVoice)
            deps.engine.Stop(glideVoice);
        glideVoice = 0;
        glideTicks = 0.0f;
        glideHeard = false;
    }

    // The wind starts after a second, grows with the speed and gets higher in a fast dive.
    void AudioDirector::UpdateGlide(float dt) {
        if (!deps.player.Gliding()) {
            EndGlide();
            return;
        }
        glideTicks += dt * 20.0f;
        if (glideTicks < 20.0f)
            return;
        const auto& state = deps.player.State();
        const glm::dvec3 velocity(state.vx, state.vy, state.vz);
        const float speed = static_cast<float>(glm::dot(velocity, velocity)) / 4.0f;
        const float volume = std::clamp(speed, 0.0f, 1.0f) * std::min((glideTicks - 20.0f) / 20.0f, 1.0f);
        const float pitch = volume > 0.8f ? volume + 0.2f : 1.0f;
        if (!glideHeard) {
            glideHeard = true;
            PlaybackOptions playback;
            playback.loopCount = -1;
            playback.distinct = true;
            glideVoice = deps.sounds.PlayNamed("elytra.loop", {state.x, state.y, state.z}, volume, pitch,
                                               false, playback);
        }
        if (glideVoice) {
            deps.engine.SetVolume(glideVoice, volume);
            deps.engine.SetPitch(glideVoice, pitch);
        }
    }

    void AudioDirector::FillSubtitles(ui::HudState& hud) {
        hud.subtitles.clear();
        if (!deps.options.sound.subtitles) {
            subtitles.Clear();
            return;
        }
        const Camera& c = deps.camera;
        for (const Subtitles::Line& l : subtitles.Visible({c.x, c.y, c.z}, c.yaw - 90.0f, ClockSeconds()))
            hud.subtitles.push_back(
                {l.text, !deps.options.sound.directional ? 0 : l.direction, l.brightness});
    }

    void AudioDirector::Update(GameSession* live, double, float dt, bool background) {
        OpenOnce();
        if (soundSession != live) {
            deps.sounds.CancelPending();
            deps.sounds.breaks = {};
            for (const uint64_t voice : serverVoices)
                deps.engine.Stop(voice);
            serverSounds.clear();
            serverVoices.clear();
            javaVoices.clear();
            EndGlide();
            soundSession = live;
        }
        // Cleanup can wait one frame when the mixer owns the voice list.
        if ((!serverSounds.empty() || !javaVoices.empty() || !serverVoices.empty()) &&
            deps.engine.TryActiveVoices(activeVoices)) {
            const auto finished = [this](uint64_t id) {
                return !std::binary_search(activeVoices.begin(), activeVoices.end(), id);
            };
            std::erase_if(serverSounds, [&](const auto& entry) {
                return finished(entry.second);
            });
            std::erase_if(javaVoices, [&](const auto& entry) {
                return finished(entry.first);
            });
            std::erase_if(serverVoices, finished);
        }
        const std::string root = deps.vanillaRoot();
        deps.sounds.SetJavaMode(live && live->gameEdition() == SessionEdition::Java);
        deps.sounds.Configure(root, deps.packDirectories(),
                              deps.packAssets ? deps.packAssets() : SoundSystem::PackAssets{});
        UpdateListener(live, background);
        deps.sounds.PumpPending();
        MusicScene scene = MusicScene::Off;
        if (deps.options.backgroundMusic && deps.engine.DeviceOpen() && !deps.sounds.MusicHeld() &&
            deps.options.sound.music > 0 && deps.options.sound.master > 0) {
            scene = MusicScene::Menu;
            if (live) {
                const int dimension = live->World().DimensionId();
                scene = dimension == 1          ? MusicScene::Nether
                        : dimension == 2        ? MusicScene::End
                        : live->GameType() == 1 ? MusicScene::Creative
                                                : MusicScene::Game;
            }
        }
        music.Update(deps.engine, scene);
        if (live) {
            deps.sounds.SetFromServer(true);
            DispatchRequests(*live);
            deps.sounds.SetFromServer(false);
            UpdateMovement(*live, dt);
            UpdateGlide(dt);
        }
    }
}
