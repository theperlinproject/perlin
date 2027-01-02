#pragma once

#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace perlin {
    namespace entity {
        struct Entity;
    }

    namespace dynlight {
        int ItemLevel(const std::string& name);
        int EntityLevel(const entity::Entity& e);
        // With the light of the items that it holds or is.
        int ActorLevel(const entity::Entity& e);

        struct Light {
            glm::dvec3 pos;
            float level = 0;
            double sortScore = 0;
            bool blockAligned = false;
            // The level falls by one for each block, or down to nothing at `radius`.
            float radius = 0;
            glm::vec3 color{1.0f};

            float Reach() const {
                return radius > 0 ? radius : level;
            }
            // What is lost for each block.
            float Slope() const {
                return radius > 0 ? level / radius : 1.0f;
            }
        };
        void Collect(const entity::Entity& e, std::vector<Light>& out, double partialTick = 1.0);
        void Select(std::vector<Light>& lights, const glm::dvec3& camera, size_t max);
        float LevelAt(const std::vector<Light>& lights, const glm::dvec3& p);
        // The colour that the lights have together at this point, white where none of them reaches.
        glm::vec3 ColorAt(const std::vector<Light>& lights, const glm::dvec3& p);
        // Colours only what the lights add to a surface. `unlit` is how it looks without them.
        // The same as in dynamic_tint.slang.
        glm::vec3 Tint(const glm::vec3& unlit, const glm::vec3& lit, const glm::vec3& color);
    }
}
