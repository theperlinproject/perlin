#pragma once
#include "client/systems/audio/BusDsp.hpp"
#include "client/systems/audio/Pcm.hpp"

#include <glm/glm.hpp>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#ifdef PERLIN_UWP
#include <thread>
#endif
#include <vector>

struct SDL_AudioStream;

namespace perlin::audio {
    enum class Category : int {
        Master,
        Music,
        Record,
        Weather,
        Block,
        Hostile,
        Neutral,
        Player,
        Ambient,
        Voice,
        Count
    };
    constexpr int kCategoryCount = static_cast<int>(Category::Count);
    const char* CategoryName(Category c);
    Category CategoryFor(const std::string& definitionCategory, const std::string& soundName);

    struct Volumes {
        std::array<float, kCategoryCount> v;
        Volumes() {
            v.fill(1.0f);
        }
        float Get(Category c) const {
            return v[static_cast<size_t>(c)];
        }
    };

    struct Voice {
        PcmPtr pcm;
        Category category = Category::Master;
        float volume = 1.0f;
        float pitch = 1.0f;
        bool positional = false;
        glm::dvec3 position{0.0};
        float range = 16.0f;
        float minDistance = 1.0f;
        // Half as loud at twice the distance, as most sounds of Bedrock. Otherwise in a straight line to zero.
        bool inverse = false;
        bool loop = false;
        uint32_t repeats = 0;
        bool bypassRangeCheck = false, allowMerge = true, scriptPaused = false;
        std::string name;
        uint64_t id = 0;

        uint64_t startedMs = 0;
        double cursor = 0.0;
        float fade = 1.0f;
        bool stopping = false;
        double volumeFadeFrames = 0.0;
        double volumeFadeTotal = 0.0, volumeFadeStart = 1.0;
        float volumeTarget = 1.0f;
    };

    struct PlaybackOptions {
        int32_t loopCount = 0; // Extra plays; negative repeats until stopped.
        bool bypassRangeCheck = false, distinct = false;
        std::optional<float> positionSeconds;
        bool immediate = false;
        bool late = false;                  // Starts even when decoding takes long.
        std::optional<Category> category{}; // In place of the one that the sound has.
    };

    struct StreamParams {
        int rate = 48000;
        int channels = 1;
        Category category = Category::Voice;
        float volume = 1.0f;
        bool positional = false;
        glm::dvec3 position{0.0};
        float range = 16.0f;
    };

    struct StreamStatus {
        float bufferedMs = 0.0f;
        uint32_t underruns = 0;
    };

    class AudioEngine {
    public:
        AudioEngine();
        ~AudioEngine();

        bool Open(int sampleRate = 48000);
        void Close();
        bool DeviceOpen() const {
#ifdef PERLIN_UWP
            return nativePlaying.load();
#else
            return stream != nullptr;
#endif
        }
        int SampleRate() const {
            return rate;
        }

        void SetVolumes(const Volumes& volumes);
        void SetModVolumes(const Volumes& volumes);
        Volumes EffectiveVolumes() const;
        // Effects on all sounds of a category; on everything for Master. Empty takes them away.
        void SetDsp(Category category, const std::optional<DspSettings>& settings);
        bool UpdateVoice(uint64_t id, float volume, float pitch, bool paused, bool positional,
                         const glm::dvec3& pos, float range);
        void SetListener(const glm::dvec3& position, float yawDegrees);
        // Holds the sounds of the world. Music and the sounds of menus go on.
        void HoldWorld(bool held) {
            worldHeld = held;
        }

        uint64_t Start(Voice voice);
        void Stop(uint64_t id);
        void StopName(const std::string& name);
        void StopAll();
        bool Active(uint64_t id) const;
        std::optional<Voice> InspectVoice(uint64_t id) const;
        glm::dvec3 ListenerPosition(float& yaw) const;
        bool TryActiveVoices(std::vector<uint64_t>& ids) const;
        void SetVolume(uint64_t id, float volume);
        void SetPitch(uint64_t id, float pitch);
        void FadeVolume(uint64_t id, float duration, float target);
        void Seek(uint64_t id, float seconds);
        void SetScriptPaused(uint64_t id, bool paused);
        size_t Active() const;
        bool Playing(const std::string& name) const;

        uint32_t StreamOpen(const StreamParams& params);
        bool StreamWrite(uint32_t id, const int16_t* samples, size_t count, StreamStatus& status);
        bool StreamUpdate(uint32_t id, float volume, bool positional, const glm::dvec3& position,
                          float range);
        void StreamClose(uint32_t id);

        void Mix(float* interleavedStereo, int frames);
        // Until EndCapture the sounds advance with Capture alone and the device plays silence.
        void BeginCapture();
        void Capture(float* interleavedStereo, int frames);
        void EndCapture();
        void ReadMonitor(uint32_t frames, int& sampleRate, uint64_t& sequence, std::vector<float>& stereo);

        static float Attenuation(float distance, float range, float minDistance = 1.0f, bool inverse = false);

    private:
        static void Callback(void* user, SDL_AudioStream* stream, int additional, int total);
        void MixLocked(float* interleavedStereo, int frames);
        // Where the sounds of a category are mixed.
        float* BusLocked(Category category, float* interleavedStereo);
        uint64_t NowMs() const;
        struct Stream {
            uint32_t id = 0;
            StreamParams params;
            std::vector<int16_t> buffer;
            size_t head = 0;
            double cursor = 0.0;
            bool primed = false;
            uint32_t underruns = 0;
        };
        mutable std::mutex mutex;
        std::vector<Voice> voices;
        std::optional<uint64_t> captured; // frames so far
        std::atomic<bool> worldHeld{false};
        std::array<float, 8192> monitor{};
        uint64_t monitorSequence = 0;
        uint32_t monitorRemaining = 0, monitorValid = 0;
        std::vector<Stream> streams;
        struct Bus {
            std::unique_ptr<BusDsp> dsp;
            std::vector<float> stereo;
        };
        std::array<Bus, kCategoryCount> buses;
        uint32_t nextStream = 1;
        // Listener updates must not wait for a full audio callback.
        mutable std::mutex settingsMutex;
        Volumes volumes, modVolumes;
        glm::dvec3 listener{0.0};
        float listenerYaw = 0;
#ifdef PERLIN_UWP
        void RunNativePlayback();
        std::atomic<bool> nativeStopRequested{false};
        std::atomic<bool> nativePlaying{false};
        std::thread nativePlayback;
#else
        SDL_AudioStream* stream = nullptr;
#endif
        int rate = 48000;
        uint64_t nextId = 1;
        bool initialisedSubsystem = false;
    };
}
