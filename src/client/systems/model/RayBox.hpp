#pragma once

#include <glm/vec3.hpp>

namespace perlin::targeting {
    bool RayBox(const glm::dvec3& o, const glm::dvec3& d, const glm::dvec3& lo, const glm::dvec3& hi,
                double maxT, double& tOut, int& face);
}
