#pragma once
#include <deque>
#include "client/systems/audio/BreakSounds.hpp"
#include "util/TaskGroup.hpp"
#include "client/systems/audio/AudioEngine.hpp"
#include "client/systems/audio/SoundEvents.hpp"

#include <chrono>
#include <functional>
#include <future>
#include <map>
#include <random>
#include <string>
#include <unordered_map>

namespace perlin::audio {
    struct SoundDefinition {
        struct Entry {
            std::string file;
            float volume = 1.0f;
            float pitchLo = 1.0f, pitchHi = 1.0f;
            float weight = 1.0f;
            bool positional = true;
            bool eventReference = false;
            bool stream = false;
            float attenuationDistance = -1.0f;
        };
        std::string category;
        float minDistance = -1, maxDistance = -1;
        std::vector<Entry> entries;
    };

    class SoundSystem {
    public:
        // Standalone callers that do not pump a frame loop need immediate playback.
        explicit SoundSystem(AudioEngine& engine, bool background = false)
            : engine(engine), background(background) {}

        struct PackAssets {
            uint64_t generation = 0;
            uint32_t layerCount = 0;
            std::function<bool(uint32_t, const std::string&, std::vector<uint8_t>&)> read;
            std::function<bool(uint32_t)> javaLayer{};
        };
        void Configure(const std::string& root, const std::vector<std::string>& packs = {}) {
            Configure(root, packs, {});
        }
        void Configure(const std::string& root, const std::vector<std::string>& packs, PackAssets assets);
        // Forgets the decoded sounds, but not which sounds there are.
        void DropSamples();
        void Reload() {
            const std::string r = root;
            vanilla = {};
            configured = false;
            Configure(r, packRoots, localAssets);
        }
        // Starts one-shot voices whose sound finished decoding in the background.
        // Called every frame and before each Play.
        void PumpPending();
        void SetJavaMode(bool value) {
            javaMode = value;
        }
        bool HasSounds() const {
            return !definitions.empty() || !vanilla.definitions.empty() || !javaDefinitions.empty();
        }
        size_t DefinitionCount() const;

        using SubtitleHook = std::function<void(const std::string& sound, const glm::dvec3& position,
                                                float volume, bool global)>;
        void SetSubtitleHook(SubtitleHook hook) {
            subtitles = std::move(hook);
        }
        // A sound that is about to start. The hook can change it, or answer false to leave it out.
        struct Starting {
            std::string name;
            glm::dvec3 position;
            float volume, pitch;
            Category category;
            bool fromServer;
        };
        using StartHook = std::function<bool(Starting& sound)>;
        void SetStartHook(StartHook hook) {
            startHook = std::move(hook);
        }
        // Whether the sounds played next are ones the server asked for.
        void SetFromServer(bool on) {
            fromServer = on;
        }
        // Whether there is a sound with this name, and whether it is music.
        std::optional<bool> KnownAsMusic(const std::string& name) const;
        // The game starts no music of its own meanwhile.
        void HoldMusic(bool on) {
            musicHeld = on;
        }
        bool MusicHeld() const {
            return musicHeld;
        }
        void SetBlockNamer(std::function<std::string(int32_t)> namer) {
            blockNamer = std::move(namer);
        }

        void SetBlockResourceKey(std::function<std::string(const std::string&)> lookup) {
            blockResourceKey = std::move(lookup);
        }

        uint64_t PlayNamed(const std::string& name, const glm::dvec3& position, float volume, float pitch,
                           bool positional = true, const PlaybackOptions& playback = {});
        bool PlayLevelSound(const std::string& eventId, const glm::dvec3& position, int32_t extra,
                            const std::string& entityType, bool baby, bool global);
        bool PlayBlockEvent(const std::string& blockName, const std::string& event,
                            const glm::dvec3& position, float volumeScale = 1.0f);
        BreakSounds breaks;
        void PlayLocalBreak(const std::string& block, const glm::dvec3& at) {
            if (PlayBlockEvent(block, "break", at))
                breaks.Played(at.x, at.y, at.z, true);
        }
        void PlayLocalExtinguish(const glm::dvec3& at) {
            if (PlayLevelSound("extinguish.fire", at, -1, "", false, false))
                breaks.Played(at.x, at.y, at.z, true);
        }
        bool PlayEntityEvent(const std::string& entityType, const std::string& event,
                             const glm::dvec3& position, bool baby = false, float volume = 1.0f);
        void CancelPending() {
            pendingVoices.clear();
        }
        // Sounds for a recording must not start late, so nothing is decoded in the background meanwhile.
        void BeginCapture() {
            CancelPending();
            capturing = true;
            engine.BeginCapture();
        }
        void Capture(float* interleavedStereo, int frames) {
            engine.Capture(interleavedStereo, frames);
        }
        void EndCapture() {
            capturing = false;
            engine.EndCapture();
        }
        int SampleRate() const {
            return engine.SampleRate();
        }
        void Stop(const std::string& name) {
            std::erase_if(pendingVoices, [&](const auto& pending) {
                return pending.definition == name;
            });
            engine.StopName(name);
        }

        std::string BlockSoundType(const std::string& blockName) const;
        bool FindEntityEvent(const std::string& entityType, const std::string& event, EventSound& out) const;
        bool FindBlockEvent(const std::string& soundType, const std::string& event, EventSound& out) const;
        void LoadDefinitionsText(const std::string& text);
        void LoadSoundsText(const std::string& text);
        void LoadJavaSoundsText(const std::string& text);
        void LoadBlocksText(const std::string& text);

    private:
        struct Played {
            std::string name;
            float volume;
        };
        uint64_t Play(const std::string& definition, float volume, float pitch, const glm::dvec3& position,
                      bool positional, const EventSound* event = nullptr,
                      const PlaybackOptions& playback = {});
        PcmPtr Load(const std::string& file, bool javaFile = false);
        float Roll(float lo, float hi);

        AudioEngine& engine;
        std::string root;
        std::vector<std::string> packRoots;
        PackAssets localAssets;
        // The application pack callbacks read a generation-checked singleton.
        // Workers never capture this, the engine, or a pointer into a catalog.
        bool background, capturing = false;
        TaskGroup decodeLane{1};
        static PcmPtr ResolveSound(const std::string& file, bool javaFile, const std::string& root,
                                   const std::vector<std::string>& packRoots, const PackAssets& localAssets);
        void StoreCached(const std::string& key, const PcmPtr& pcm);
        struct PendingVoice {
            Voice voice;
            std::string key, file, definition;
            bool javaFile = false, positionalRequested = false;
            float subtitleVolume = 1.0f;
            bool late = false;
            std::chrono::steady_clock::time_point requested;
        };
        std::unordered_map<std::string, std::shared_future<PcmPtr>> decoding;
        std::vector<PendingVoice> pendingVoices;
        uint64_t nextPendingId = 1;
        bool configured = false;
        using Definitions = std::unordered_map<std::string, SoundDefinition>;
        using BlockTypes = std::unordered_map<std::string, std::string>;
        // The lists of the game itself, which the lists of the packs below go over.
        struct Vanilla {
            std::string root;
            Definitions definitions;
            std::shared_ptr<const SoundEvents> events = std::make_shared<SoundEvents>();
            BlockTypes blockSoundType;
        };
        Vanilla vanilla;
        const SoundDefinition* FindDefinition(const std::string& name) const;
        const std::string* FindBlockType(const std::string& name) const;
        Definitions definitions;
        Definitions javaDefinitions;
        std::shared_ptr<const SoundEvents> events = vanilla.events;
        bool javaMode = false;
        BlockTypes blockSoundType;
        std::unordered_map<std::string, PcmPtr> cache;
        std::deque<std::string> cacheOrder;
        size_t cacheBytes = 0;
        std::map<std::string, bool> warned;
        std::mt19937 rng{std::random_device{}()};
        SubtitleHook subtitles;
        StartHook startHook;
        bool fromServer = false, starting = false, musicHeld = false;
        std::function<std::string(int32_t)> blockNamer;
        std::function<std::string(const std::string&)> blockResourceKey;
    };

}
