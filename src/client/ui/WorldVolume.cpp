#include "client/ui/WorldVolume.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <system_error>

namespace perlin::ui {
    namespace {
        // The view of the game: from the west, a little from the north and from above.
        constexpr float kYawDegrees = 95.0f, kPitchDegrees = 10.0f;
        // How much of the smaller side of the control the diagonal of the volume takes.
        constexpr float kFill = 0.95f;

        std::optional<glm::ivec3> Corner(const json::Value& bag, const char* name) {
            const auto* value = bag.Find(name);
            if (!value || !value->IsArray() || value->ArrayOrEmpty().size() != 3)
                return std::nullopt;
            glm::ivec3 corner{0};
            for (int axis = 0; axis < 3; ++axis) {
                const auto& number = value->ArrayOrEmpty()[static_cast<size_t>(axis)];
                const double at = number.IsNumber() ? number.NumberOr(0) : NAN;
                if (!(std::abs(at) <= WorldVolume::kMaxCoordinate))
                    return std::nullopt;
                corner[axis] = static_cast<int>(at);
            }
            return corner;
        }

        bool Shown(const WorldVolume& volume) {
            for (int axis = 0; axis < 3; ++axis) {
                const int side = volume.hi[axis] - volume.lo[axis];
                if (side < 1 || side > WorldVolume::kMaxSide)
                    return false;
            }
            return true;
        }

        glm::mat4 Turn() {
            const auto pitch = glm::rotate(glm::mat4(1.0f), glm::radians(kPitchDegrees), glm::vec3(1, 0, 0));
            return glm::rotate(pitch, glm::radians(kYawDegrees), glm::vec3(0, 1, 0));
        }
    }

    std::optional<WorldVolume> WorldVolume::Read(const json::Value& bag) {
        const auto from = Corner(bag, "#bottom_left_block"), to = Corner(bag, "#top_right_block");
        if (!from || !to)
            return std::nullopt;
        const auto flag = [&](const char* name) {
            const auto* value = bag.Find(name);
            return value && value->IsBool() && value->BoolOr(false);
        };
        WorldVolume volume;
        volume.lo = glm::min(*from, *to);
        volume.hi = glm::max(*from, *to);
        volume.blocks = !flag("#remove_blocks");
        volume.entities = flag("#include_entities");
        volume.players = flag("#include_players");
        if (!Shown(volume))
            return std::nullopt;
        return volume;
    }

    std::string WorldVolume::Key() const {
        std::string key;
        for (const int number : {lo.x, lo.y, lo.z, hi.x, hi.y, hi.z})
            key += std::to_string(number) + ' ';
        return key + std::to_string((blocks ? 1 : 0) | (entities ? 2 : 0) | (players ? 4 : 0));
    }

    std::optional<WorldVolume> WorldVolume::FromKey(std::string_view key) {
        std::array<int, 7> numbers{};
        const char* at = key.data();
        const char* const end = at + key.size();
        for (size_t i = 0; i < numbers.size(); ++i) {
            if (i && (at == end || *at++ != ' '))
                return std::nullopt;
            const auto [next, error] = std::from_chars(at, end, numbers[i]);
            if (error != std::errc{})
                return std::nullopt;
            at = next;
        }
        if (at != end)
            return std::nullopt;
        for (int i = 0; i < 6; ++i)
            if (std::abs(static_cast<long long>(numbers[static_cast<size_t>(i)])) > kMaxCoordinate)
                return std::nullopt;
        const int flags = numbers[6];
        WorldVolume volume{{numbers[0], numbers[1], numbers[2]},
                           {numbers[3], numbers[4], numbers[5]},
                           (flags & 1) != 0,
                           (flags & 2) != 0,
                           (flags & 4) != 0};
        if (!Shown(volume))
            return std::nullopt;
        return volume;
    }

    float WorldVolume::Scale(float w, float h) const {
        return std::min(w, h) * kFill / glm::length(Size());
    }

    glm::mat4 WorldVolume::ToControl(float x, float y, float w, float h) const {
        // The screen counts downwards.
        auto out = glm::translate(glm::mat4(1.0f), glm::vec3(x + w * 0.5f, y + h * 0.5f, 0.0f));
        out = glm::scale(out, glm::vec3(1, -1, 1)) * Turn();
        out = glm::scale(out, glm::vec3(Scale(w, h)));
        return glm::translate(out, Size() * -0.5f);
    }

    glm::vec3 WorldVolume::TowardsViewer() {
        const auto turn = Turn();
        return {turn[0][2], turn[1][2], turn[2][2]};
    }
}
