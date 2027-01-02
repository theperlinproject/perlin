#include "client/systems/entity/ServerAnimationPlayer.hpp"

#include "util/Strings.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace perlin::entity {
    using attachable::Animation;

    namespace {
        // An empty name ends the current clip.
        const std::string& StateOf(const std::string& animation) {
            static const std::string rest = "default";
            return animation.empty() ? rest : animation;
        }

        // A clip that ran out before the actor came on screen is over for it too.
        bool Over(const ServerAnimation& request, const Animation* clip) {
            if (!clip || clip->loop != Animation::Loop::No || clip->animTimeUpdate || clip->startDelay ||
                !(request.nextState.empty() || request.nextState == StateOf({})))
                return false;
            return std::chrono::duration<double>(SimClock::Now() - request.at).count() > clip->length;
        }
    }

    const Animation* ServerAnimationPlayer::Names::clip(const std::string& name) const {
        const std::string lower = str::Lower(name);
        if (const auto alias = aliases.find(lower); alias != aliases.end())
            return find(alias->second);
        const auto* exact = find(name);
        return exact ? exact : find(lower);
    }

    void ServerAnimationPlayer::Running::add(const ServerAnimation& request) {
        auto& state = controller.states[StateOf(request.animation)];
        state = {.shortestPath = true, .animations = {{request.animation, nullptr}}};
        if (request.blendOutTime > 0)
            state.blend = {{0.0f, 1.0f}, {request.blendOutTime, 0.0f}};
        if (request.stop && !request.nextState.empty()) {
            state.transitions = {{request.nextState, request.stop}};
            controller.states.try_emplace(
                request.nextState,
                attachable::AnimationLibrary::State{.animations = {{request.nextState, nullptr}}});
        }
    }

    void ServerAnimationPlayer::update(const ServerAnimations& requests, const Names& names) {
        for (auto& running : controllers) {
            running.controller.states.clear();
            ++running.controller.revision;
        }
        std::vector<std::shared_ptr<const ServerAnimation>> latest(controllers.size());
        for (const auto& request : requests) {
            // The game ignores a clip it does not know.
            if (!request->animation.empty() && !names.clip(request->animation))
                continue;
            const auto found = std::ranges::find(controllers, request->controller, &Running::name);
            const size_t index = found - controllers.begin();
            if (found == controllers.end()) {
                controllers.push_back({.name = request->controller});
                latest.emplace_back();
            }
            controllers[index].add(*request);
            latest[index] = request;
        }
        for (size_t i = 0; i < controllers.size(); ++i) {
            auto& running = controllers[i];
            running.entering = latest[i] && std::exchange(running.latest, latest[i]) != latest[i] &&
                               (watching || !Over(*latest[i], names.clip(latest[i]->animation)));
        }
    }

    void ServerAnimationPlayer::rest() {
        *this = {};
        watching = true;
    }

    bool ServerAnimationPlayer::play(const ServerAnimations& requests, const Names& names,
                                     attachable::PlaybackFrame frame, attachable::Pose& pose) {
        if (requests.empty()) {
            rest();
            return false;
        }
        const auto sent = [&](const std::string& name) {
            return std::ranges::contains(requests, name, [](const auto& request) {
                return request->animation;
            });
        };
        frame.find = [&](const std::string& name) -> attachable::Playable {
            if (!sent(name) && !names.aliases.contains(str::Lower(name)))
                return {};
            return {names.clip(name)};
        };
        if (std::exchange(seen, requests.back()) != requests.back())
            update(requests, names);
        watching = true;
        bool posed = false;
        for (auto& running : controllers) {
            if (std::exchange(running.entering, false)) {
                attachable::StateTimeGuard restore{frame.scope};
                // The frame itself moves the new state and its fade on.
                const double delta = std::exchange(frame.delta, 0);
                running.playback.Enter(running.controller, StateOf(running.latest->animation), frame);
                frame.delta = delta;
            }
            running.playback.Play({nullptr, &running.controller}, frame, 1, pose);
            const auto playing = frame.find(running.playback.State());
            posed |= running.playback.Fades() ||
                     (playing.animation &&
                      (playing.animation->loop != Animation::Loop::No || !running.playback.Finished()));
        }
        return posed;
    }
}
