#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace perlin {
    enum class PerspectiveMode { FirstPerson, ThirdPersonBack, ThirdPersonFront };

    struct Camera {
        float x = 0, y = 70, z = 5;
        float yaw = -90.0f, pitch = 0.0f;
        glm::mat4 viewEffect{1.0f};
        float fov = 70.0f;
        float aspect = 16.0f / 9.0f;
        float nearPlane = 0.1f;
        float farPlane = 600.0f;
        PerspectiveMode mode = PerspectiveMode::FirstPerson;

        void CycleMode() {
            mode = static_cast<PerspectiveMode>((static_cast<int>(mode) + 1) % 3);
        }

        static constexpr float kPitchLimit = 90.0f;

        void Rotate(float yawDelta, float pitchDelta) {
            yaw += yawDelta;
            pitch = glm::clamp(pitch + pitchDelta, -kPitchLimit, kPitchLimit);
        }

        glm::vec3 Direction() const {
            const float yr = glm::radians(yaw);
            const float pr = glm::radians(pitch);
            // Straight up and down still point a little to where the player faces.
            const float flat = std::max(std::cos(pr), 1e-6f);
            return {std::cos(yr) * flat, std::sin(pr), std::sin(yr) * flat};
        }

        float thirdPersonDistance = 5.0f;

        float avoidanceVelocity = 0.0f;

        void Place(const glm::dvec3& at) {
            placed = at;
            x = static_cast<float>(at.x);
            y = static_cast<float>(at.y);
            z = static_cast<float>(at.z);
        }

        // Far from the middle of the world a float moves in steps that are seen as a shaking picture: 8 mm
        // at 100000 blocks. This eye keeps what the coordinates above lose, unless they were set by hand.
        glm::dvec3 ExactEye() const {
            const auto exact = [](double at, float rounded) {
                return static_cast<float>(at) == rounded ? at : static_cast<double>(rounded);
            };
            glm::dvec3 eye(exact(placed.x, x), exact(placed.y, y), exact(placed.z, z));

            const double distance = thirdPersonDistance < 0.0f ? 5.0 : thirdPersonDistance;
            if (mode == PerspectiveMode::ThirdPersonBack)
                eye -= glm::dvec3(Direction()) * distance;
            else if (mode == PerspectiveMode::ThirdPersonFront)
                eye += glm::dvec3(Direction()) * distance;
            return eye;
        }

        glm::vec3 EyePosition() const {
            return glm::vec3(ExactEye());
        }

        // The near plane of a far view is moved away for the sake of the depth buffer, but never closer.
        static constexpr float kNearest = 0.05f;

        // How far the corners of the picture are from the eye, for a near plane one block away.
        float CornerReach() const {
            const float up = std::tan(glm::radians(fov) * 0.5f);
            return std::sqrt(1.0f + up * up * (1.0f + aspect * aspect));
        }

        // The room a camera behind the player keeps to every side. A wide view on a wide window needs more than
        // the usual 0.1 blocks, or the side of the picture cuts into the wall next to it.
        float RoomForView() const {
            // The eye of a player below a ceiling has 0.18 blocks above it.
            return std::clamp(kNearest * CornerReach() + 0.01f, 0.1f, 0.17f);
        }

        // The near plane for a picture whose closest block is this far from the eye.
        float NearPlaneFor(float wanted, float closest) const {
            return std::clamp((closest - 0.01f) / CornerReach(), kNearest, std::max(wanted, kNearest));
        }

        glm::vec3 ViewDirection() const {
            return mode == PerspectiveMode::ThirdPersonFront ? -Direction() : Direction();
        }

        glm::vec3 Up() const {
            // Command cameras may look exactly up or down. A world-up vector
            // parallel to the view direction would make lookAt singular.
            const float pr = glm::radians(pitch);
            if (std::abs(std::sin(pr)) > 0.9999f) {
                const float yr = glm::radians(yaw);
                return {-std::cos(yr) * std::sin(pr), std::cos(pr), -std::sin(yr) * std::sin(pr)};
            }
            return {0.0f, 1.0f, 0.0f};
        }

        glm::mat4 SkyViewProjection() const {
            const glm::vec3 dir = ViewDirection();
            const glm::mat4 view = glm::mat4(glm::mat3(viewEffect)) *
                                   glm::mat4(glm::mat3(glm::lookAt(glm::vec3(0.0f), dir, Up())));
            return glm::perspective(glm::radians(fov), aspect, nearPlane, std::max(farPlane, 512.0f)) * view;
        }

        glm::mat4 RelativeView() const {
            // Form the basis before translating, since adding a unit direction to
            // large world coordinates loses the small components of the direction.
            return viewEffect * glm::lookAt(glm::vec3(0.0f), ViewDirection(), Up());
        }

        glm::mat4 Projection() const {
            return glm::perspective(glm::radians(fov), aspect, nearPlane, farPlane);
        }

        void Matrices(glm::mat4& view, glm::mat4& proj) const {
            view = glm::translate(RelativeView(), -EyePosition());
            proj = Projection();
        }

        glm::mat4 RelativeViewProjection() const {
            return Projection() * RelativeView();
        }

        glm::mat4 ViewProjection() const {
            glm::mat4 view, proj;
            Matrices(view, proj);
            return proj * view;
        }

    private:
        glm::dvec3 placed{0.0};
    };
}
