#include "client/systems/player/HeldBuild.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace perlin::heldbuild {
    namespace {
        enum FaceIndex : int { Down, Up, North, South, West, East };
        const glm::ivec3 kFaceNormal[6] = {{0, -1, 0}, {0, 1, 0},  {0, 0, -1},
                                           {0, 0, 1},  {-1, 0, 0}, {1, 0, 0}};

        constexpr float kReferenceTicksPerSecond = 20.0f;
        constexpr int64_t kNsPerMs = 1'000'000;
        constexpr int64_t kMaxCatchUpNs = 180 * kNsPerMs;
        constexpr float kMaxMovingDelayMs = 180.0f;
        constexpr float kSurvivalMinDelayMs = 100.0f;

        float SpeedSquared(glm::vec3 displacement) {
            const float x = kReferenceTicksPerSecond * displacement.x;
            const float y = displacement.y * kReferenceTicksPerSecond;
            const float z = displacement.z * kReferenceTicksPerSecond;
            const float xy = y * y + x * x;
            return z * z + xy;
        }
    }

    std::optional<int> BridgeFace(glm::dvec3 look) {
        // Bedrock compares float components and resolves horizontal ties along Z.
        const glm::vec3 direction(look);
        if (!(direction.y < -0.7f))
            return std::nullopt;
        if (std::abs(direction.x) > std::abs(direction.z))
            return direction.x < 0 ? West : East;
        return direction.z < 0 ? North : South;
    }

    bool TurnsWithClick(std::string_view stateName) {
        static constexpr std::string_view kStates[] = {"minecraft:cardinal_direction",
                                                       "minecraft:facing_direction",
                                                       "minecraft:vertical_half",
                                                       "direction",
                                                       "facing_direction",
                                                       "weirdo_direction"};
        return std::ranges::contains(kStates, stateName);
    }

    int FacingFromVec(glm::vec3 v) {
        const float ax = std::fabs(v.x), ay = std::fabs(v.y), az = std::fabs(v.z);

        if (ay > ax && ay > az)
            return v.y > 0.0f ? Up : Down;
        if (ax > ay && ax > az)
            return v.x > 0.0f ? East : West;
        return v.z > 0.0f ? South : North;
    }

    bool IsSnappable(const std::string& name, const std::vector<physics::Box>& shape) {
        if (name.contains("stairs") || name.contains("slab") || name.contains("fence") ||
            name.contains("_wall") || name.contains("glass_pane") || name.contains("iron_bars"))
            return true;
        return shape.size() == 1 && shape[0].x0 <= 1e-6 && shape[0].y0 <= 1e-6 && shape[0].z0 <= 1e-6 &&
               shape[0].x1 >= 1.0 - 1e-6 && shape[0].y1 >= 1.0 - 1e-6 && shape[0].z1 >= 1.0 - 1e-6;
    }

    bool SegmentHitsCell(glm::vec3 a, glm::vec3 b, glm::ivec3 cell) {
        // Separating axes for the segment and unit cell, relative to the cell center.
        const glm::vec3 cellMin(cell), cellMax = cellMin + 1.0f;
        const glm::vec3 halfDelta = (b - a) * 0.5f;
        const glm::vec3 centerOffset = (a + halfDelta) - (cellMax + cellMin) * 0.5f;
        const glm::vec3 halfExtent = (cellMax - cellMin) * 0.5f;
        const glm::vec3 absDelta = glm::abs(halfDelta);
        if (std::fabs(centerOffset.x) > absDelta.x + halfExtent.x ||
            std::fabs(centerOffset.y) > absDelta.y + halfExtent.y ||
            std::fabs(centerOffset.z) > absDelta.z + halfExtent.z)
            return false;
        constexpr float kSlack = 0.0001f;
        if (std::fabs(halfDelta.y * centerOffset.z - centerOffset.y * halfDelta.z) >
            (absDelta.y * halfExtent.z + halfExtent.y * absDelta.z) + kSlack)
            return false;
        if (std::fabs(halfDelta.z * centerOffset.x - halfDelta.x * centerOffset.z) >
            (absDelta.z * halfExtent.x + absDelta.x * halfExtent.z) + kSlack)
            return false;
        return std::fabs(halfDelta.x * centerOffset.y - halfDelta.y * centerOffset.x) <=
               (absDelta.x * halfExtent.y + absDelta.y * halfExtent.x) + kSlack;
    }

    bool OverlapsBody(glm::ivec3 cell, const std::vector<physics::Box>& shape, const physics::Box& body) {
        constexpr double kEpsilon = 1e-4;
        const physics::Box inner{body.x0 + kEpsilon, body.y0 + kEpsilon, body.z0 + kEpsilon,
                                 body.x1 - kEpsilon, body.y1 - kEpsilon, body.z1 - kEpsilon};
        for (const physics::Box& b : shape)
            if (b.Offset(cell.x, cell.y, cell.z).Intersects(inner))
                return true;
        return false;
    }

    void HeldBuild::Start(uint64_t simulationTick, bool reachedBlock) {
        lastAttemptTick = simulationTick;
        attempt.reset();
        purpose = Purpose::None;
        if (!reachedBlock)
            return;
        lastInteractive = lastSnappable = false;
        hasDirection = hasLastBuilt = false;
    }

    void HeldBuild::Stop() {
        hasDirection = hasLastBuilt = false;
        purpose = Purpose::None;
        attempt.reset();
    }

    // Bedrock fixes the direction of a line at the first attempt beside the last block, also when that
    // attempt is refused. Only a success moves the line on.
    void HeldBuild::Settle(bool succeeded) {
        const auto tried = std::exchange(attempt, std::nullopt);
        if (!tried || !tried->continuesLine)
            return;
        if (!tried->hadBuilt) {
            hasDirection = false;
            return;
        }
        if (!hasDirection) {
            const glm::ivec3 step = tried->cell - lastBuilt;
            if (std::abs(step.x) + std::abs(step.y) + std::abs(step.z) != 1)
                return;
            hasDirection = true;
            nextBuild = tried->cell;
            lineStep = step;
            continueFacing = FacingFromVec(glm::vec3(step));
        }
        if (succeeded && tried->cell == nextBuild)
            nextBuild += lineStep;
    }

    int64_t HeldBuild::DelayNs(glm::vec3 moved, bool sneaking, bool creative) const {
        const float speedSq = SpeedSquared(moved);
        const bool waitingForLine = lastSnappable && !hasDirection;
        constexpr float kDefaultDelayMs = 300.0f;
        constexpr float kStationaryDelayMs = 200.0f;
        float delayMs = kDefaultDelayMs;
        if (!sneaking && !lastInteractive && !waitingForLine)
            delayMs = speedSq > 0.0f ? std::min(900.0f / std::sqrt(speedSq), kMaxMovingDelayMs)
                                     : kStationaryDelayMs;

        if (!creative)
            delayMs = std::max(delayMs, kSurvivalMinDelayMs);
        // Scale after the survival floor and before truncating to whole milliseconds.
        constexpr float ticksPerSecond = static_cast<float>(1.0 / physics::kTickSeconds);
        constexpr float multiplier = kReferenceTicksPerSecond / ticksPerSecond;
        return static_cast<int64_t>(static_cast<int>(delayMs * multiplier)) * kNsPerMs;
    }

    std::optional<Target> HeldBuild::Next(const Hit& hit, glm::vec3 eye, glm::vec3 velocity, glm::vec3 moved,
                                          bool sneaking, int64_t nowNs, uint64_t simulationTick,
                                          const std::function<bool(glm::ivec3)>& canBuildOver,
                                          bool creative) {
        if (lastAttemptTick == simulationTick)
            return std::nullopt;
        Settle(false);

        Target click;
        // A locked line follows the ray, even when the hit underneath is assisted.
        if (hasDirection && lastSnappable) {
            if (!SegmentHitsCell(eye, hit.point, nextBuild))
                return std::nullopt;
            click = {nextBuild - lineStep, continueFacing};
        } else if (hit.block && !hit.assist) {
            click = hit.target;
            constexpr float kDirectionSpeedSquared = 0.0099999998f;
            const float xy = velocity.x * velocity.x + velocity.y * velocity.y;
            if (lastSnappable && !hasDirection && hasLastBuilt &&
                velocity.z * velocity.z + xy > kDirectionSpeedSquared) {
                const int face = FacingFromVec(velocity);
                click = {sneaking ? hit.target.support : lastBuilt, face};
            }
        } else {
            return std::nullopt;
        }

        const bool replaces = canBuildOver(click.support);
        if (replaces)
            click.face = Up;
        const int64_t deadlineNs = lastBuildNs + DelayNs(moved, sneaking, creative);
        if (deadlineNs >= nowNs)
            return std::nullopt;

        lastAttemptTick = simulationTick;
        nextBuildNs = SpeedSquared(moved) > 0.0f ? std::max(deadlineNs, nowNs - kMaxCatchUpNs) : nowNs;
        attempt = Attempt{replaces ? click.support : click.support + kFaceNormal[click.face],
                          !sneaking && lastSnappable, hasLastBuilt};
        return click;
    }

    void HeldBuild::Remember(int64_t nowNs, bool fromRepeat, glm::dvec3 clicked) {
        if (!std::exchange(hasLastBuilt, true))
            firstClick = clicked;
        lastBuildNs = fromRepeat ? nextBuildNs : nowNs;
    }

    void HeldBuild::Built(glm::ivec3 cell, bool snappable, int64_t nowNs, bool fromRepeat,
                          glm::dvec3 clicked) {
        Settle(true);
        lastInteractive = false;
        lastSnappable = snappable;
        if (purpose == Purpose::None)
            purpose = Purpose::Build;
        lastBuilt = cell;
        Remember(nowNs, fromRepeat, clicked);
    }

    void HeldBuild::Used(int64_t nowNs, bool fromRepeat, glm::dvec3 clicked) {
        const auto used = attempt;
        Settle(true);
        lastInteractive = true;
        lastSnappable = false;
        if (purpose == Purpose::None)
            purpose = Purpose::Use;
        if (used)
            lastBuilt = used->cell;
        Remember(nowNs, fromRepeat, clicked);
    }
}
