#pragma once
#include <chrono>
#include "client/systems/audio/MusicPlayer.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>

#include "client/systems/audio/AudioEngine.hpp"
#include "client/systems/audio/MovementSounds.hpp"
#include "client/systems/audio/SoundSystem.hpp"
#include "client/systems/audio/Subtitles.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/hud/HudState.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/player/LocalPlayer.hpp"

namespace perlin::audio {
    class AudioDirector {
    public:
        using Clock = std::chrono::steady_clock;

        struct LocalPlace {
            int x = 0, y = 0, z = 0;
            Clock::time_point at;
        };

        struct Deps {
            const Options& options;
            SoundSystem& sounds;
            AudioEngine& engine;
            const Camera& camera;
            const LocalPlayer& player;
            BlockPalette& palette;
            std::function<void(const session::SoundRequest&)> noteSound;
            std::function<std::string()> vanillaRoot;
            std::function<std::vector<std::string>()> packDirectories;
            std::function<int()> random;
            std::function<SoundSystem::PackAssets()> packAssets{};
            // The feet of the player of a replay and when they were there. Nothing outside of replays.
            struct Recorded {
                glm::dvec3 feet{0.0};
                double timeMs = 0;
            };
            std::function<std::optional<Recorded>()> recorded{};
        };

        explicit AudioDirector(Deps d) : deps(std::move(d)) {}
        AudioDirector(const AudioDirector&) = delete;
        AudioDirector& operator=(const AudioDirector&) = delete;

        void Update(GameSession* live, double now, float dt, bool background = false);
        void StopMusic() {
            music.Stop();
        }
        void FillSubtitles(ui::HudState& hud);
        void NoteLocalPlace(int x, int y, int z, Clock::time_point at) {
            lastLocalPlace = {x, y, z, at};
        }
        // The game plays the throws of its own player itself. Servers send them to the others.
        void PlayLocalThrow(const glm::dvec3& at, Clock::time_point now) {
            if (deps.sounds.PlayLevelSound("throw", at, -1, "minecraft:player", false, false))
                NoteLocalThrow(at, now);
        }
        void NoteLocalThrow(const glm::dvec3& at, Clock::time_point now) {
            localThrows.push_back({at, now});
        }
        // Some servers send the thrower their own throw as well. Each throw is heard once.
        bool EchoesLocalThrow(const session::SoundRequest& r, const std::string& lowered,
                              Clock::time_point now);

    private:
        void OpenOnce();
        void UpdateListener(GameSession* live, bool background);
        void DispatchRequests(GameSession& live);
        void UpdateMovement(GameSession& live, float dt);
        std::optional<physics::State> RecordedState(Level& level, bool& sneaking);
        void UpdateGlide(float dt);
        void EndGlide();
        bool EchoesLocalPlace(const session::SoundRequest& r, const std::string& lowered) const;

        Deps deps;
        Subtitles subtitles;
        MovementSounds movement;
        std::optional<Deps::Recorded> lastRecorded;
        MusicPlayer music;
        LocalPlace lastLocalPlace;
        struct LocalThrow {
            glm::dvec3 position{};
            Clock::time_point at;
        };
        std::vector<LocalThrow> localThrows;
        bool opened = false;
        bool hooked = false;
        GameSession* soundSession = nullptr;
        std::unordered_map<uint64_t, uint64_t> serverSounds;
        std::unordered_set<uint64_t> serverVoices;
        std::vector<uint64_t> activeVoices;
        std::unordered_map<uint64_t, std::pair<uint32_t, std::string>> javaVoices;
        glm::dvec3 listenerPosition{0.0};
        float glideTicks = 0.0f;
        uint64_t glideVoice = 0;
        bool glideHeard = false;
    };
}
