#include "client/systems/audio/AudioEngine.hpp"
#include "client/systems/audio/MixGain.hpp"
#include <array>

#include <SDL3/SDL.h>
#ifdef PERLIN_UWP
#include <windows.h>
#include <roapi.h>
#include <xaudio2.h>
#include <mmreg.h>
#include "client/systems/audio/PlaybackRing.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <exception>
#include <utility>
#include "util/Log.hpp"

namespace perlin::audio {
    namespace {
        constexpr size_t kMaxVoices = 96;
    }

    const char* CategoryName(Category c) {
        static const char* kNames[] = {"master",  "music",   "record", "weather", "block",
                                       "hostile", "neutral", "player", "ambient", "voice"};
        return kNames[static_cast<int>(c)];
    }

    Category CategoryFor(const std::string& category, const std::string& name) {
        if (category == "music")
            return Category::Music;
        if (category == "record" || category == "records")
            return Category::Record;
        if (category == "weather")
            return Category::Weather;
        if (category == "block" || category == "blocks")
            return Category::Block;
        if (category == "hostile")
            return Category::Hostile;
        if (category == "neutral")
            return Category::Neutral;
        if (category == "player" || category == "players")
            return Category::Player;
        if (category == "voice")
            return Category::Voice;
        if (category == "ambient")
            return Category::Ambient;
        if (category == "ui" || category == "master")
            return Category::Master;
        if (name.starts_with("music."))
            return Category::Music;
        if (name.starts_with("record."))
            return Category::Record;
        if (name.starts_with("ambient.weather") || name.starts_with("weather."))
            return Category::Weather;
        if (name.starts_with("ambient."))
            return Category::Ambient;
        if (name.starts_with("mob."))
            return Category::Neutral;
        if (name.starts_with("step.") || name.starts_with("dig.") || name.starts_with("break.") ||
            name.starts_with("place.") || name.starts_with("hit.") || name.starts_with("fall.") ||
            name.starts_with("block."))
            return Category::Block;
        return Category::Player;
    }

    AudioEngine::AudioEngine() = default;
    AudioEngine::~AudioEngine() {
        Close();
    }

    bool AudioEngine::Open(int sampleRate) {
        Close();
        if (sampleRate < 8000 || sampleRate > 192000)
            return false;
        rate = sampleRate;
#ifdef PERLIN_UWP
        // Do not initialize SDL's WinRT WASAPI backend on the rendering thread.
        // Endpoint activation can block indefinitely on this SDL fork. XAudio2
        // owns playback on a separate MTA; the game never waits for it to open.
        Log("audio", "starting UWP XAudio2 playback asynchronously");
        nativeStopRequested.store(false);
        try {
            nativePlayback = std::thread(&AudioEngine::RunNativePlayback, this);
        } catch (const std::exception& error) {
            Log("audio", "could not start playback worker: {}", error.what());
            return false;
        }
        return true;
#else
        if (!SDL_WasInit(SDL_INIT_AUDIO)) {
            if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
                Log("audio", "no audio subsystem: {}", SDL_GetError());
                return false;
            }
            initialisedSubsystem = true;
        }
        SDL_AudioSpec spec{};
        spec.format = SDL_AUDIO_F32;
        spec.channels = 2;
        spec.freq = sampleRate;
        stream =
            SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &AudioEngine::Callback, this);
        if (!stream) {
            Log("audio", "cannot open the playback device: {}", SDL_GetError());
            return false;
        }
        SDL_ResumeAudioStreamDevice(stream);
        Log("audio", "playing at {} Hz", sampleRate);
        return true;
#endif
    }

#ifdef PERLIN_UWP
    void AudioEngine::RunNativePlayback() {
        if (nativeStopRequested.load())
            return;
        const HRESULT apartment = RoInitialize(RO_INIT_MULTITHREADED);
        if (FAILED(apartment)) {
            Log("audio", "UWP audio apartment failed (HRESULT {})", static_cast<uint32_t>(apartment));
            return;
        }
        struct Apartment {
            ~Apartment() {
                RoUninitialize();
            }
        } apartmentScope;
        // XAudio2 retains the PCM data until consumed. Keep three fixed buffers
        // alive until after DestroyVoice; the worker is their sole producer.
        constexpr size_t kBuffers = 3;
        constexpr size_t kFrames = 480; // 10 ms at 48 kHz
        std::array<std::array<float, kFrames * 2>, kBuffers> buffers{};
        PlaybackRing<kBuffers> ring;
        struct NativeVoices {
            IXAudio2* engine = nullptr;
            IXAudio2MasteringVoice* master = nullptr;
            IXAudio2SourceVoice* source = nullptr;
            ~NativeVoices() {
                if (source)
                    source->DestroyVoice();
                if (master)
                    master->DestroyVoice();
                if (engine)
                    engine->Release();
            }
        } voices;
        const auto failed = [](HRESULT hr, const char* operation) {
            if (FAILED(hr))
                Log("audio", "UWP {} failed (HRESULT {})", operation, static_cast<uint32_t>(hr));
            return FAILED(hr);
        };
        if (failed(XAudio2Create(&voices.engine, 0, XAUDIO2_DEFAULT_PROCESSOR), "XAudio2Create") ||
            nativeStopRequested.load())
            return;
        if (failed(voices.engine->CreateMasteringVoice(&voices.master), "CreateMasteringVoice") ||
            nativeStopRequested.load())
            return;
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = static_cast<DWORD>(rate);
        fmt.wBitsPerSample = 32;
        fmt.nBlockAlign = 8;
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        if (failed(voices.engine->CreateSourceVoice(&voices.source, &fmt, 0, 1.0f), "CreateSourceVoice"))
            return;
        // Pre-fill before starting so the first sample does not underrun.
        const auto fill = [&]() {
            XAUDIO2_VOICE_STATE state{};
            voices.source->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            for (size_t written = 0;
                 written < kBuffers && !nativeStopRequested.load() && ring.CanWrite(state.BuffersQueued);
                 ++written) {
                auto& pcm = buffers[ring.Next()];
                pcm.fill(0.0f);
                Mix(pcm.data(), static_cast<int>(kFrames));
                XAUDIO2_BUFFER buffer{};
                buffer.AudioBytes = static_cast<UINT32>(pcm.size() * sizeof(float));
                buffer.pAudioData = reinterpret_cast<const BYTE*>(pcm.data());
                if (failed(voices.source->SubmitSourceBuffer(&buffer), "SubmitSourceBuffer"))
                    return false;
                ring.Submitted();
                voices.source->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            }
            return true;
        };
        if (!fill() || nativeStopRequested.load() || failed(voices.source->Start(), "Start"))
            return;
        nativePlaying = true;
        Log("audio", "playing at {} Hz (UWP XAudio2)", rate);
        while (!nativeStopRequested.load()) {
            if (!fill())
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        nativePlaying = false;
    }
#endif

    void AudioEngine::Close() {
#ifdef PERLIN_UWP
        nativeStopRequested.store(true);
        // Join before locking the mixer: the worker may still be inside Mix.
        if (nativePlayback.joinable())
            nativePlayback.join();
        nativePlaying = false;
#else
        if (stream) {
            SDL_DestroyAudioStream(stream);
            stream = nullptr;
        }
        if (initialisedSubsystem) {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            initialisedSubsystem = false;
        }
#endif
        std::lock_guard lock(mutex);
        voices.clear();
    }

    void AudioEngine::Callback(void* user, SDL_AudioStream* s, int additional, int total) {
        (void)total;
        auto* self = static_cast<AudioEngine*>(user);
        constexpr int kChunk = 1024;
        std::array<float, static_cast<size_t>(kChunk) * 2> buffer;
        int bytes = additional;
        while (bytes > 0) {
            const int frames = std::min(kChunk, (bytes + 7) / 8);
            std::fill(buffer.begin(), buffer.begin() + static_cast<size_t>(frames) * 2, 0.0f);
            self->Mix(buffer.data(), frames);
            SDL_PutAudioStreamData(s, buffer.data(), frames * 8);
            bytes -= frames * 8;
        }
    }

    void AudioEngine::SetVolumes(const Volumes& v) {
        std::lock_guard lock(settingsMutex);
        volumes = v;
    }

    void AudioEngine::SetListener(const glm::dvec3& position, float yawDegrees) {
        std::lock_guard lock(settingsMutex);
        listener = position;
        listenerYaw = yawDegrees;
    }

    void AudioEngine::SetModVolumes(const Volumes& v) {
        std::lock_guard lock(settingsMutex);
        modVolumes = v;
    }
    Volumes AudioEngine::EffectiveVolumes() const {
        std::lock_guard lock(settingsMutex);
        Volumes out;
        for (size_t i = 0; i < out.v.size(); ++i)
            out.v[i] = volumes.v[i] * modVolumes.v[i];
        return out;
    }
    bool AudioEngine::UpdateVoice(uint64_t id, float volume, float pitch, bool paused, bool positional,
                                  const glm::dvec3& pos, float range) {
        std::lock_guard lock(mutex);
        for (auto& v : voices)
            if (v.id == id && !v.stopping) {
                v.volume = volume;
                v.pitch = pitch;
                v.scriptPaused = paused;
                v.positional = positional;
                v.position = pos;
                v.range = range;
                v.volumeFadeFrames = 0;
                return true;
            }
        return false;
    }
    uint64_t AudioEngine::Start(Voice voice) {
        if (!voice.pcm || voice.pcm->Frames() == 0 || !std::isfinite(voice.volume) ||
            !std::isfinite(voice.pitch) || voice.pitch < 0.0f || !std::isfinite(voice.cursor) ||
            voice.cursor < 0.0)
            return 0;
        if (voice.positional && !voice.bypassRangeCheck) {
            std::lock_guard settingsLock(settingsMutex);
            if (glm::length(voice.position - listener) > static_cast<double>(voice.range))
                return 0;
        }
        std::lock_guard lock(mutex);
        const uint64_t nowMs = NowMs();
        if (voice.positional && voice.allowMerge && !voice.loop && !voice.name.empty()) {

            for (const Voice& v : voices) {
                // A completed one-shot or a clip from the previous resource stack
                // cannot satisfy a new playback request.
                if (v.stopping || !v.allowMerge || !v.positional || v.name != voice.name ||
                    v.pcm != voice.pcm || (!v.loop && !v.repeats && v.cursor >= v.pcm->Frames()) ||
                    nowMs - v.startedMs > 90u)
                    continue;
                const glm::dvec3 d = v.position - voice.position;
                if (glm::dot(d, d) < 1.0e-6)
                    return v.id;
            }
        }
        if (voices.size() >= kMaxVoices) {
            auto it = std::ranges::find_if(voices, [](const Voice& v) {
                return !v.loop;
            });
            if (it == voices.end())
                return 0;
            voices.erase(it);
        }
        voice.id = nextId++;
        voice.startedMs = nowMs;
        voices.push_back(std::move(voice));
        return voices.back().id;
    }

    void AudioEngine::Stop(uint64_t id) {
        std::lock_guard lock(mutex);
        for (Voice& v : voices)
            if (v.id == id)
                v.stopping = true;
    }

    void AudioEngine::StopName(const std::string& name) {
        std::lock_guard lock(mutex);
        for (Voice& v : voices)
            if (v.name == name)
                v.stopping = true;
    }

    void AudioEngine::StopAll() {
        std::lock_guard lock(mutex);
        for (Voice& v : voices)
            v.stopping = true;
    }

    std::optional<Voice> AudioEngine::InspectVoice(uint64_t id) const {
        std::lock_guard lock(mutex);
        for (const auto& voice : voices)
            if (voice.id == id && !voice.stopping)
                return voice;
        return {};
    }

    glm::dvec3 AudioEngine::ListenerPosition(float& yaw) const {
        std::lock_guard lock(settingsMutex);
        yaw = listenerYaw;
        return listener;
    }

    bool AudioEngine::Active(uint64_t id) const {
        std::lock_guard lock(mutex);
        return std::ranges::any_of(voices, [id](const Voice& v) {
            return v.id == id && !v.stopping;
        });
    }

    bool AudioEngine::TryActiveVoices(std::vector<uint64_t>& ids) const {
        ids.reserve(kMaxVoices);
        {
            std::unique_lock lock(mutex, std::try_to_lock);
            if (!lock.owns_lock())
                return false;
            ids.clear();
            for (const auto& voice : voices)
                if (!voice.stopping)
                    ids.push_back(voice.id);
        }
        std::sort(ids.begin(), ids.end());
        return true;
    }

    void AudioEngine::SetVolume(uint64_t id, float volume) {
        if (!std::isfinite(volume))
            return;
        std::lock_guard lock(mutex);
        for (Voice& voice : voices)
            if (voice.id == id) {
                voice.volume = volume;
                voice.volumeFadeFrames = 0.0;
            }
    }

    void AudioEngine::SetPitch(uint64_t id, float pitch) {
        if (!std::isfinite(pitch) || pitch < 0.0f)
            return;
        std::lock_guard lock(mutex);
        for (Voice& voice : voices)
            if (voice.id == id)
                voice.pitch = pitch;
    }

    void AudioEngine::FadeVolume(uint64_t id, float duration, float target) {
        if (!std::isfinite(duration) || !std::isfinite(target))
            return;
        std::lock_guard lock(mutex);
        for (Voice& voice : voices)
            if (voice.id == id) {
                voice.volumeTarget = target;
                voice.volumeFadeFrames = duration > 0.0f ? static_cast<double>(duration) * rate : 0.0;
                voice.volumeFadeTotal = voice.volumeFadeFrames;
                voice.volumeFadeStart = voice.volume;
                if (voice.volumeFadeFrames <= 0.0)
                    voice.volume = target;
            }
    }

    void AudioEngine::Seek(uint64_t id, float seconds) {
        if (!std::isfinite(seconds) || seconds < 0.0f)
            return;
        std::lock_guard lock(mutex);
        for (Voice& voice : voices)
            if (voice.id == id)
                voice.cursor = std::min(static_cast<double>(seconds) * voice.pcm->rate,
                                        static_cast<double>(voice.pcm->Frames()));
    }

    void AudioEngine::SetScriptPaused(uint64_t id, bool paused) {
        std::lock_guard lock(mutex);
        for (Voice& voice : voices)
            if (voice.id == id)
                voice.scriptPaused = paused;
    }

    size_t AudioEngine::Active() const {
        std::lock_guard lock(mutex);
        return voices.size();
    }

    bool AudioEngine::Playing(const std::string& name) const {
        std::lock_guard lock(mutex);
        return std::ranges::any_of(voices, [&](const Voice& v) {
            return v.name == name && !v.stopping;
        });
    }

    float AudioEngine::Attenuation(float distance, float range, float minDistance, bool inverse) {
        if (inverse)
            return distance > range ? 0.0f : minDistance / std::max(distance, minDistance);
        if (range <= minDistance)
            return distance <= range ? 1.0f : 0.0f;
        return std::clamp(1.0f - (distance - minDistance) / (range - minDistance), 0.0f, 1.0f);
    }

    uint64_t AudioEngine::NowMs() const {
        if (captured)
            return *captured * 1000 / static_cast<uint64_t>(rate);
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    }

    void AudioEngine::BeginCapture() {
        std::lock_guard lock(mutex);
        voices.clear();
        captured = 0;
    }

    void AudioEngine::Capture(float* out, int frames) {
        std::lock_guard lock(mutex);
        MixLocked(out, frames);
        if (captured)
            *captured += static_cast<uint64_t>(frames);
    }

    void AudioEngine::EndCapture() {
        std::lock_guard lock(mutex);
        voices.clear();
        captured.reset();
    }

    void AudioEngine::Mix(float* out, int frames) {
        std::lock_guard lock(mutex);
        if (!captured)
            MixLocked(out, frames);
    }

    void AudioEngine::SetDsp(Category category, const std::optional<DspSettings>& settings) {
        Bus& bus = buses[static_cast<size_t>(category)];
        std::unique_ptr<BusDsp> changed;
        {
            std::lock_guard lock(mutex);
            if (settings && bus.dsp) {
                bus.dsp->Set(*settings);
                return;
            }
        }
        // Its memory is taken and given back while the audio thread goes on.
        if (settings)
            changed = std::make_unique<BusDsp>(rate, *settings);
        std::lock_guard lock(mutex);
        bus.dsp.swap(changed);
    }

    float* AudioEngine::BusLocked(Category category, float* mixed) {
        Bus& bus = buses[static_cast<size_t>(category)];
        return bus.dsp && category != Category::Master ? bus.stereo.data() : mixed;
    }

    void AudioEngine::MixLocked(float* mixed, int frames) {
        for (Bus& bus : buses)
            if (bus.dsp)
                bus.stereo.assign(static_cast<size_t>(frames) * 2, 0.0f);
        Volumes gains;
        glm::dvec3 origin;
        float mixYaw;
        {
            std::lock_guard settingsLock(settingsMutex);
            for (size_t i = 0; i < gains.v.size(); ++i)
                gains.v[i] = volumes.v[i] * modVolumes.v[i];
            origin = listener;
            mixYaw = listenerYaw;
        }
        const float master = gains.Get(Category::Master);
        const double yaw = static_cast<double>(mixYaw) * 3.14159265358979323846 / 180.0;
        const glm::dvec2 right(-std::cos(yaw), -std::sin(yaw));
        const float fadeStep = 1.0f / (0.02f * static_cast<float>(rate));
        const bool held = worldHeld;
        for (Voice& v : voices) {
            const bool world = v.category != Category::Master && v.category != Category::Music;
            if (v.scriptPaused || (held && world)) {
                if (v.stopping)
                    v.fade = 0.0f;
                continue;
            }
            float* const out = BusLocked(v.category, mixed);
            const Pcm& pcm = *v.pcm;
            const size_t total = pcm.Frames();
            float left = 1.0f, rightGain = 1.0f;
            float categoryGain = 1.0f;
            if (v.category != Category::Master)
                categoryGain *= gains.Get(v.category);
            float attenuation = 1.0f;
            if (v.positional) {
                const glm::dvec3 d = v.position - origin;
                const double dist = glm::length(d);
                attenuation = Attenuation(static_cast<float>(dist), v.range, v.minDistance, v.inverse);
                double pan = 0.0;
                if (dist > 1e-3) {
                    pan = (d.x * right.x + d.z * right.y) / dist;
                    pan *= std::min(1.0, dist / 1.5);
                }
                const double angle = (pan + 1.0) * 0.25 * 3.14159265358979323846;
                left = static_cast<float>(std::cos(angle)) * 1.41421356f;
                rightGain = static_cast<float>(std::sin(angle)) * 1.41421356f;
                left = std::min(left, 1.0f);
                rightGain = std::min(rightGain, 1.0f);
            }
            const double step =
                static_cast<double>(pcm.rate) * static_cast<double>(v.pitch) / static_cast<double>(rate);
            float gain = VoiceGain(v.volume, categoryGain) * attenuation;
            const int channels = pcm.channels;
            int i = 0;
            // Up to the last sample a steady voice keeps its gain and never wraps.
            if (!v.stopping && !(v.volumeFadeFrames > 0.0)) {
                const double last = static_cast<double>(total - 1);
                const float g = gain * v.fade;
                double cursor = v.cursor;
                const auto play = [&](const auto& sample) {
                    for (; i < frames && cursor < last; ++i) {
                        const size_t i0 = static_cast<size_t>(cursor);
                        const float t = static_cast<float>(cursor - static_cast<double>(i0));
                        const auto [l, r] = sample(i0, t);
                        out[i * 2] += l * g * left;
                        out[i * 2 + 1] += r * g * rightGain;
                        cursor += step;
                    }
                };
                const int16_t* samples = pcm.samples.data();
                if (g == 0.0f && std::isfinite(left) && std::isfinite(rightGain)) {
                    for (; i < frames && cursor < last; ++i)
                        cursor += step;
                } else if (channels == 1) {
                    play([samples](size_t i0, float t) {
                        const float a = samples[i0], b = samples[i0 + 1];
                        const float s = (a + (b - a) * t) * (1.0f / 32768.0f);
                        return std::pair(s, s);
                    });
                } else {
                    play([samples, positional = v.positional](size_t i0, float t) {
                        const float al = samples[i0 * 2], bl = samples[i0 * 2 + 2];
                        const float ar = samples[i0 * 2 + 1], br = samples[i0 * 2 + 3];
                        const float l = (al + (bl - al) * t) * (1.0f / 32768.0f);
                        const float r = (ar + (br - ar) * t) * (1.0f / 32768.0f);
                        const float middle = (l + r) * 0.5f;
                        return positional ? std::pair(middle, middle) : std::pair(l, r);
                    });
                }
                v.cursor = cursor;
            }
            for (; i < frames; i++) {
                if (v.cursor >= static_cast<double>(total)) {
                    const double cycles = std::floor(v.cursor / static_cast<double>(total));
                    if (!v.loop && cycles > static_cast<double>(v.repeats)) {
                        v.stopping = true;
                        v.fade = 0.0f;
                        break;
                    }
                    if (!v.loop)
                        v.repeats -= static_cast<uint32_t>(cycles);
                    v.cursor = std::fmod(v.cursor, static_cast<double>(total));
                }
                const size_t i0 = static_cast<size_t>(v.cursor);
                size_t i1 = i0 + 1;
                if (i1 >= total)
                    i1 = v.loop || v.repeats > 0 ? 0 : i0;
                const float t = static_cast<float>(v.cursor - static_cast<double>(i0));
                float l, r;
                if (channels == 1) {
                    const float a = pcm.samples[i0], b = pcm.samples[i1];
                    l = r = (a + (b - a) * t) * (1.0f / 32768.0f);
                } else {
                    const float al = pcm.samples[i0 * 2], bl = pcm.samples[i1 * 2];
                    const float ar = pcm.samples[i0 * 2 + 1], br = pcm.samples[i1 * 2 + 1];
                    l = (al + (bl - al) * t) * (1.0f / 32768.0f);
                    r = (ar + (br - ar) * t) * (1.0f / 32768.0f);
                    if (v.positional)
                        l = r = (l + r) * 0.5f;
                }
                if (v.stopping) {
                    v.fade -= fadeStep;
                    if (v.fade <= 0.0f) {
                        v.fade = 0.0f;
                        break;
                    }
                }
                if (v.volumeFadeFrames > 0.0) {
                    v.volumeFadeFrames -= 1.0;
                    const double fraction =
                        std::clamp(1.0 - v.volumeFadeFrames / v.volumeFadeTotal, 0.0, 1.0);
                    v.volume = static_cast<float>(v.volumeFadeStart +
                                                  (static_cast<double>(v.volumeTarget) - v.volumeFadeStart) *
                                                      fraction);
                    gain = VoiceGain(v.volume, categoryGain) * attenuation;
                }
                const float g = gain * v.fade;
                out[i * 2] += l * g * left;
                out[i * 2 + 1] += r * g * rightGain;
                v.cursor += step;
            }
        }
        voices.erase(std::remove_if(voices.begin(), voices.end(),
                                    [](const Voice& v) {
                                        return v.fade <= 0.0f;
                                    }),
                     voices.end());
        for (Stream& st : streams) {
            float* const out = BusLocked(st.params.category, mixed);
            const int ch = st.params.channels;
            const size_t total = (st.buffer.size() - st.head) / static_cast<size_t>(ch);
            const double step = static_cast<double>(st.params.rate) / static_cast<double>(rate);
            if (!st.primed) {
                if (total < static_cast<size_t>(st.params.rate / 25))
                    continue;
                st.primed = true;
            }
            float categoryGain = 1.0f;
            if (st.params.category != Category::Master)
                categoryGain *= gains.Get(st.params.category);
            float gain = VoiceGain(st.params.volume, categoryGain);
            float left = 1.0f, rightGain = 1.0f;
            if (st.params.positional) {
                const glm::dvec3 d = st.params.position - origin;
                const double dist = glm::length(d);
                gain *= Attenuation(static_cast<float>(dist), st.params.range);
                double pan = 0.0;
                if (dist > 1e-3) {
                    pan = (d.x * right.x + d.z * right.y) / dist;
                    pan *= std::min(1.0, dist / 1.5);
                }
                const double angle = (pan + 1.0) * 0.25 * 3.14159265358979323846;
                left = std::min(static_cast<float>(std::cos(angle)) * 1.41421356f, 1.0f);
                rightGain = std::min(static_cast<float>(std::sin(angle)) * 1.41421356f, 1.0f);
            }
            const int16_t* base = st.buffer.data() + st.head;
            bool ran = false;
            for (int i = 0; i < frames; i++) {
                const size_t i0 = static_cast<size_t>(st.cursor);
                if (i0 + 1 >= total) {
                    ran = true;
                    break;
                }
                const float t = static_cast<float>(st.cursor - static_cast<double>(i0));
                float l, r;
                if (ch == 1) {
                    const float a = base[i0], b = base[i0 + 1];
                    l = r = (a + (b - a) * t) * (1.0f / 32768.0f);
                } else {
                    const float al = base[i0 * 2], bl = base[(i0 + 1) * 2];
                    const float ar = base[i0 * 2 + 1], br = base[(i0 + 1) * 2 + 1];
                    l = (al + (bl - al) * t) * (1.0f / 32768.0f);
                    r = (ar + (br - ar) * t) * (1.0f / 32768.0f);
                    if (st.params.positional)
                        l = r = (l + r) * 0.5f;
                }
                out[i * 2] += l * gain * left;
                out[i * 2 + 1] += r * gain * rightGain;
                st.cursor += step;
            }
            if (ran) {
                st.underruns++;
                st.primed = false;
            }
            const size_t used = std::min(static_cast<size_t>(st.cursor), total);
            st.head += used * static_cast<size_t>(ch);
            st.cursor -= static_cast<double>(used);
            if (st.head > 0 && (st.head >= st.buffer.size() || st.head > (1u << 16))) {
                st.buffer.erase(st.buffer.begin(), st.buffer.begin() + static_cast<long>(st.head));
                st.head = 0;
            }
        }
        for (size_t c = 0; c < buses.size(); ++c) {
            Bus& bus = buses[c];
            if (!bus.dsp || c == static_cast<size_t>(Category::Master))
                continue;
            bus.dsp->Process(bus.stereo.data(), frames);
            for (size_t i = 0; i < bus.stereo.size(); ++i)
                mixed[i] += bus.stereo[i];
        }
        if (Bus& all = buses[static_cast<size_t>(Category::Master)]; all.dsp)
            all.dsp->Process(mixed, frames);
        for (int i = 0; i < frames; ++i) {
            float& left = mixed[i * 2];
            float& rightSample = mixed[i * 2 + 1];
            NormalizeStereo(left, rightSample);
            left *= master;
            rightSample *= master;
        }
        if (monitorRemaining && frames > 0) {
            const auto n = static_cast<uint32_t>(frames);
            const auto keep = std::min(n, 4096u);
            const auto start = static_cast<uint32_t>((monitorSequence + n - keep) % 4096);
            const auto first = std::min(4096u - start, keep);
            const float* source = mixed + 2 * (n - keep);
            std::copy_n(source, 2 * first, monitor.begin() + 2 * start);
            std::copy_n(source + 2 * first, 2 * (keep - first), monitor.begin());
            monitorSequence += n;
            monitorValid = std::min(4096u, monitorValid + keep);
            monitorRemaining -= std::min(n, monitorRemaining);
        } else if (!monitorRemaining)
            monitorValid = 0;
    }

    void AudioEngine::ReadMonitor(uint32_t frames, int& sampleRate, uint64_t& sequence,
                                  std::vector<float>& stereo) {
        frames = std::min(frames, 4096u);
        stereo.resize(2 * frames);
        std::lock_guard lock(mutex);
        sampleRate = rate;
        sequence = monitorSequence;
        monitorRemaining = frames ? static_cast<uint32_t>(std::max(rate, 1)) : 0;
        const auto n = std::min(frames, monitorValid);
        stereo.resize(2 * n);
        const auto start = static_cast<uint32_t>((sequence - n) % 4096);
        const auto first = std::min(4096u - start, n);
        std::copy_n(monitor.begin() + 2 * start, 2 * first, stereo.begin());
        std::copy_n(monitor.begin(), 2 * (n - first), stereo.begin() + 2 * first);
    }
    uint32_t AudioEngine::StreamOpen(const StreamParams& params) {
        if (params.rate < 8000 || params.rate > 96000 || params.channels < 1 || params.channels > 2)
            return 0;
        std::lock_guard lock(mutex);
        if (streams.size() >= 64)
            return 0;
        Stream st;
        st.id = nextStream++;
        st.params = params;
        streams.push_back(std::move(st));
        return streams.back().id;
    }

    bool AudioEngine::StreamWrite(uint32_t id, const int16_t* samples, size_t count, StreamStatus& status) {
        std::lock_guard lock(mutex);
        for (Stream& st : streams) {
            if (st.id != id)
                continue;
            const size_t channels = static_cast<size_t>(st.params.channels);
            count -= count % channels;
            const size_t cap = static_cast<size_t>(st.params.rate) * 2 * channels;
            st.buffer.insert(st.buffer.end(), samples, samples + count);
            const size_t live = st.buffer.size() - st.head;
            if (live > cap) {
                st.head += live - cap;
                st.head -= st.head % channels;
            }
            status.bufferedMs = static_cast<float>((st.buffer.size() - st.head) / channels) * 1000.0f /
                                static_cast<float>(st.params.rate);
            status.underruns = st.underruns;
            return true;
        }
        return false;
    }

    bool AudioEngine::StreamUpdate(uint32_t id, float volume, bool positional, const glm::dvec3& position,
                                   float range) {
        std::lock_guard lock(mutex);
        for (Stream& st : streams)
            if (st.id == id) {
                st.params.volume = volume;
                st.params.positional = positional;
                st.params.position = position;
                st.params.range = range;
                return true;
            }
        return false;
    }

    void AudioEngine::StreamClose(uint32_t id) {
        std::lock_guard lock(mutex);
        std::erase_if(streams, [&](const Stream& st) {
            return st.id == id;
        });
    }
}
