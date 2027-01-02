#pragma once
#include "client/systems/actor/Molang.hpp"
#include "client/systems/attachable/Pose.hpp"
#include "util/JsonValue.hpp"

#include <glm/glm.hpp>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace perlin::attachable {
    using Json = json::Value;

    struct Vec3Expr {
        // Without them the value never changes.
        std::shared_ptr<const std::array<std::shared_ptr<molang::Expr>, 3>> expressions;
        glm::vec3 fixed{0.0f};
        bool present = false;
        // One expression for all axes.
        bool uniform = false;
        // Manually constructed channels default to evaluating every component.
        uint8_t dynamicAxes = 7;
        glm::vec3 Eval(molang::Scope& scope) const;
    };

    struct Keyframe {
        float time = 0;
        bool catmullRom = false;
        Vec3Expr pre, post;
    };

    struct Channel {
        bool present = false;
        Vec3Expr constant;
        std::vector<Keyframe> keys;
        bool orderedFiniteKeys = false;
        // Only numbers, and a later channel of the clip sets "this" again.
        bool plain = false;
        // "this" of the next key already holds the share of the key before it.
        glm::vec3 Eval(molang::Scope& scope, float time, float weight = 0.0f) const;
    };

    struct AxisTurn {
        int axis = 0;
        std::shared_ptr<molang::Expr> degrees;
    };

    struct BoneAnimation {
        Channel rotation, position, scale;
        // "rotation": [{"y": ...}, {"x": ...}] turns around one axis after the other.
        std::vector<AxisTurn> turns;
        // "relative_to": {"rotation": "entity"} turns the bone apart from its parents.
        bool entityRelativeRotation = false;
        uint64_t namePrint = 0;
    };

    struct ParticleCue {
        std::string effect, locator, preScript;
    };

    // Resolve duplicate names and channel order at load time. Playback reads
    // contiguous immutable records without traversing the loader's map.
    class ClipBones {
        using Entry = std::pair<std::string, BoneAnimation>;
        std::vector<Entry> entries;
        friend class AnimationLibrary;

    public:
        auto begin() const {
            return entries.begin();
        }
        auto end() const {
            return entries.end();
        }
        auto size() const {
            return entries.size();
        }
        bool empty() const {
            return entries.empty();
        }
        const BoneAnimation& at(std::string_view name) const {
            const auto it = std::ranges::lower_bound(entries, name, {}, &Entry::first);
            if (it == entries.end() || it->first != name)
                throw std::out_of_range("clip bone");
            return it->second;
        }
    };

    struct Animation {
        enum class Loop { No, Yes, HoldOnLastFrame } loop = Loop::No;
        float length = 0;
        bool overridePrevious = false;
        std::shared_ptr<molang::Expr> animTimeUpdate;
        std::shared_ptr<molang::Expr> blendWeight;
        std::shared_ptr<molang::Expr> startDelay;
        ClipBones bones;

        std::vector<std::pair<float, ParticleCue>> particles;
        // Scripts of the timeline. Its commands and events are for the server.
        std::vector<std::pair<float, std::shared_ptr<molang::Expr>>> scripts;
        // A hash of its definition.
        uint64_t source = 0;
    };

    struct ClipPlayback {
        double time = 0;
        std::optional<double> delay;
        // Played through at least once, also when it loops.
        bool finished = false;

        // The time to show. Nothing while the clip waits and after a clip without loop has ended.
        std::optional<double> Advance(const Animation& animation, molang::Scope& scope, double delta,
                                      double& animTime);
    };

    class AnimationLibrary {
    public:
        // A resource-pack overlay supersedes matching lower-priority style overrides.
        void LoadAnimations(const std::string& text, AnimationLibrary* superseded = nullptr);
        const Animation* Find(const std::string& id, const AnimationLibrary* overrides = nullptr) const;

        struct State {
            std::map<float, float> blend;
            bool shortestPath = false;
            float OutgoingWeight(float elapsed) const;
            std::vector<std::pair<std::string, std::shared_ptr<molang::Expr>>> animations;
            std::vector<std::pair<std::string, std::shared_ptr<molang::Expr>>> transitions;
            std::vector<std::shared_ptr<molang::Expr>> onEntry, onExit;

            std::vector<ParticleCue> particles;
        };
        struct Controller {
            std::string initial = "default";
            std::map<std::string, State> states;
            // Changes with the states.
            uint32_t revision = 0;
            // A hash of its definition.
            uint64_t source = 0;
        };
        void LoadControllers(const std::string& text);
        const Controller* FindController(const std::string& id) const;
        // The same number for the same definition of a clip or a controller, zero for an unknown one.
        uint64_t Source(const std::string& id) const;

    private:
        std::unordered_map<std::string, Animation> animations;
        std::unordered_map<std::string, Controller> controllers;
    };

    struct StateTimeGuard {
        molang::Scope& scope;
        double previous = scope.stateTime;
        ~StateTimeGuard();
    };

    // What a short name of an actor stands for.
    struct Playable {
        const Animation* animation = nullptr;
        const AnimationLibrary::Controller* controller = nullptr;
    };

    // Shared by all animations of one actor in one frame. A frame that is evaluated again has no delta.
    struct PlaybackFrame {
        molang::Scope& scope;
        double delta;
        double& animTime;
        bool &allFinished, &anyFinished;
        std::function<Playable(const std::string& shortName)> find;
        std::function<void(const ParticleCue& cue)> fire;
        // Another number when the names or their library changed. Zero asks for every name in every frame.
        uint64_t source = 0;
    };

    // One animation or controller as it plays on one actor. Every state keeps its own playbacks.
    class Playback {
    public:
        void Play(const Playable& playable, PlaybackFrame& frame, float weight, Pose& pose, int depth = 0);
        void Restart();
        // Goes to a state of the controller, or starts it again.
        void Enter(const AnimationLibrary::Controller& controller, const std::string& next,
                   PlaybackFrame& frame);
        bool Finished() const {
            return finished;
        }
        const std::string& State() const {
            return state;
        }
        // Whether the state before still shows.
        bool Fades() const {
            return !previous.empty();
        }

    private:
        struct StatePlayback {
            std::string name;
            double time = 0;
            bool finished = false;
            std::vector<Playback> children;
            void Restart();
        };

        void PlayClip(const Animation& animation, PlaybackFrame& frame, float weight, Pose& pose);
        void PlayController(const AnimationLibrary::Controller& controller, PlaybackFrame& frame,
                            float weight, Pose& pose, int depth);
        static void PlayState(const AnimationLibrary::State& definition, StatePlayback& running,
                              PlaybackFrame& frame, float weight, Pose& pose, int depth);
        void AdvanceState(const AnimationLibrary::Controller& controller, PlaybackFrame& frame);
        size_t IndexOf(const std::string& name);
        // Looks both states and their clips up again after one of them or the controller changed.
        void Locate(const AnimationLibrary::Controller& controller, const PlaybackFrame& frame);

        // What the name in the state above stands for.
        Playable playable;
        bool finished = false;
        ClipPlayback clip;
        double fired = -1;
        std::string state, previous;
        double fade = 0;
        std::vector<StatePlayback> states;
        struct {
            const AnimationLibrary::Controller* controller = nullptr;
            uint32_t revision = 0;
            uint64_t source = 0;
            const AnimationLibrary::State *state = nullptr, *previous = nullptr;
            size_t playing = 0, leaving = 0;
        } located;
    };

    void Apply(const Animation& animation, molang::Scope& scope, float time, float weight, Pose& pose);
}
