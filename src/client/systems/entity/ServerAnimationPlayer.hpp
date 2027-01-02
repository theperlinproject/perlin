#pragma once
#include "client/systems/actor/EntityTracker.hpp"
#include "client/systems/attachable/Animation.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace perlin::entity {
    // Plays the clips a server started on one actor, on top of the actor's own pose.
    class ServerAnimationPlayer {
    public:
        // What the names in a request stand for: first the clips of the actor's own definition, then all others.
        struct Names {
            const std::map<std::string, std::string>& aliases;
            std::function<const attachable::Animation*(const std::string& id)> find;

            const attachable::Animation* clip(const std::string& name) const;
        };

        // Returns whether a clip took part in the pose.
        bool play(const ServerAnimations& requests, const Names& names, attachable::PlaybackFrame frame,
                  attachable::Pose& pose);
        // The actor is on screen and no clip plays.
        void rest();

    private:
        // Every clip the server sent for it is a state of the controller.
        struct Running {
            std::string name;
            std::shared_ptr<const ServerAnimation> latest;
            attachable::AnimationLibrary::Controller controller;
            attachable::Playback playback;
            bool entering = false;

            void add(const ServerAnimation& request);
        };
        void update(const ServerAnimations& requests, const Names& names);

        std::shared_ptr<const ServerAnimation> seen;
        bool watching = false;
        std::vector<Running> controllers;
    };
}
