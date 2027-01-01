#pragma once
#include "util/JsonValue.hpp"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace perlin::ui {
    // The part of the world that a `3d_structure_renderer` control shows. Packs name corners in the world
    // of the server, there is no structure file.
    struct WorldVolume {
        // More blocks than this along one side are not shown: the corners come from a pack.
        static constexpr int kMaxSide = 64;
        static constexpr int kMaxCoordinate = 30'000'000;

        glm::ivec3 lo{0}, hi{0}; // hi is the first block after the volume
        bool blocks = true, entities = false, players = false;
        bool operator==(const WorldVolume&) const = default;

        glm::vec3 Size() const {
            return glm::vec3(hi - lo);
        }

        // From the property bag of the control. Nothing for a volume without blocks or a broken one.
        static std::optional<WorldVolume> Read(const json::Value& bag);

        // As the text that a scene node carries.
        std::string Key() const;
        static std::optional<WorldVolume> FromKey(std::string_view key);

        // Turns blocks from the lower corner into the units of a control at x, y with the size w, h. Points
        // towards the viewer have a larger z.
        glm::mat4 ToControl(float x, float y, float w, float h) const;
        // GUI units per block.
        float Scale(float w, float h) const;
        // From the volume to the viewer.
        static glm::vec3 TowardsViewer();
    };
}
