#pragma once

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>

namespace perlin {
    class PlayerCorrectionOffset {
    public:
        void Correct(const glm::dvec3& now, const glm::dvec3& before, const glm::dvec3& velocity) {
            current = Bounded(current + now);
            previous = Bounded(previous + before);
            speedSquared = glm::dot(current, current) * 0.2;
            if (current.y <= 0.0)
                speedSquared = std::max(speedSquared, glm::dot(velocity, velocity));
            fallingVelocity = velocity;
        }

        void Tick() {
            previous = current;
            const double lengthSquared = glm::dot(current, current);
            double stepSquared = speedSquared;
            if (current.y > 0.0) {
                fallingVelocity.y -= 0.08;
                stepSquared = std::max(stepSquared, glm::dot(fallingVelocity, fallingVelocity));
            }
            if (lengthSquared <= stepSquared)
                current = glm::dvec3(0);
            else
                current *= 1.0 - std::sqrt(stepSquared / lengthSquared);
        }

        glm::dvec3 Sample(double alpha) const {
            return previous + (current - previous) * alpha;
        }

    private:
        static glm::dvec3 Bounded(glm::dvec3 offset) {
            constexpr double radius = 4;
            const double squared = glm::dot(offset, offset);
            return squared > radius * radius ? offset * (radius / std::sqrt(squared)) : offset;
        }

        glm::dvec3 previous{0};
        glm::dvec3 current{0};
        glm::dvec3 fallingVelocity{0};
        double speedSquared = 0.0;
    };
}
