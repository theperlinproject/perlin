#pragma once
#include <deque>
#include "client/systems/audio/AudioEngine.hpp"
#include "client/systems/audio/SoundEvents.hpp"

#include <functional>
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
            float attenuationDistance = -1.0f;
        };
        std::string category;
        float minDistance = -1, maxDistance = -1;
        std::vector<Entry> entries;
    };

    class SoundSystem {
    public:
        explicit SoundSystem(AudioEngine& engine) : engine(engine) {}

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
        void Reload() {
            const std::string r = root;
            configured = false;
            Configure(r, packRoots, localAssets);
        }
        void SetJavaMode(bool value) {
            javaMode = value;
        }
        bool HasSounds() const {
            return !definitions.empty() || !javaDefinitions.empty();
        }
        size_t DefinitionCount() const {
            return definitions.size();
        }

        using SubtitleHook = std::function<void(const std::string& sound, const glm::dvec3& position,
                                                float volume, bool global)>;
        void SetSubtitleHook(SubtitleHook hook) {
            subtitles = std::move(hook);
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
        bool PlayEntityEvent(const std::string& entityType, const std::string& event,
                             const glm::dvec3& position, bool baby = false);
        void Stop(const std::string& name) {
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
        bool configured = false;
        std::unordered_map<std::string, SoundDefinition> definitions;
        std::unordered_map<std::string, SoundDefinition> javaDefinitions;
        SoundEvents events;
        bool javaMode = false;
        std::unordered_map<std::string, std::string> blockSoundType;
        std::unordered_map<std::string, PcmPtr> cache;
        std::deque<std::string> cacheOrder;
        size_t cacheBytes = 0;
        std::map<std::string, bool> warned;
        std::mt19937 rng{std::random_device{}()};
        SubtitleHook subtitles;
        std::function<std::string(int32_t)> blockNamer;
        std::function<std::string(const std::string&)> blockResourceKey;
    };

}
