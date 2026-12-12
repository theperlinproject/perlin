#pragma once
#include <unordered_map>
#include "world/movement/PlayerPhysics.hpp"
#include "util/JavaBorderBounds.hpp"
#include <algorithm>
#include <array>
#include <numbers>
#include <cmath>
#include <vector>
#include <optional>
#include <string_view>

namespace perlin::physics::java189 {
    constexpr double kEyeHeight = 1.62f;
    constexpr double kSneakEyeHeight = 1.54f;
    constexpr double kHeight = 1.8f;
    constexpr double kHalfWidth = 0.6f / 2.0;
    constexpr double kStep = 0.6f;
    // Timer.updateTimer extracts every elapsed 20 Hz tick, retains the fractional
    // tick, and runs at most ten. Unlike Bedrock this is independent of frame rate.
    inline int AdvanceTickClock(double& remainder, double seconds) {
        if (!std::isfinite(seconds))
            return 0;
        remainder += std::clamp(seconds, 0.0, 1.0);
        const int elapsed = static_cast<int>(std::floor(remainder / kTickSeconds + 1e-9));
        remainder = std::max(0.0, remainder - elapsed * kTickSeconds);
        return std::min(elapsed, 10);
    }
    struct Controls {
        float forward = 0, strafe = 0; // strafe positive to the right, as in Perlin's input system
        float speed = 0.1f, flySpeed = 0.05f;
        int jumpBoost = 0, depthStrider = 0;
        bool jump = false, sneak = false, sprint = false, flying = false, noClip = false, usingItem = false;
    };
    // Shared pre-Flattening travel primitives. Version wrappers specify only
    // differences verified against their reference client.
    struct TravelRules {
        double motionEpsilon = .005;
        double ledgeDepth = 1.0;
        bool variablePose = false;
        bool modernYaw = false;
        bool elytra = false;
        float pitch = 0;
        int levitation = 0; // amplifier + 1; zero means absent
    };
    inline float InputForward(float forward, bool sneak, bool usingItem) {
        if (sneak)
            forward = static_cast<float>(double(forward) * .3);
        if (usingItem)
            forward *= .2f;
        return forward;
    }
    // EntityPlayerSP evaluates both start conditions before the stop condition.
    // Previous input is already reduced by sneak/item use.
    inline bool UpdateSprint(bool& sprinting, int& duration, int& tapTicks, bool previousSneak,
                             bool previousForwardHigh, float forward, bool onGround, bool collision,
                             bool sprintKey, bool allowed, bool usingItem, bool blind) {
        bool changed = false;
        if (duration > 0 && --duration == 0) {
            sprinting = false;
            changed = true;
        }
        if (tapTicks > 0)
            --tapTicks;
        if (usingItem)
            tapTicks = 0;
        const bool canStart = forward >= .8f && allowed && !usingItem && !blind;
        const auto start = [&] {
            sprinting = true;
            duration = 600;
            changed = true;
        };
        if (onGround && !previousSneak && !previousForwardHigh && !sprinting && canStart) {
            if (tapTicks > 0 || sprintKey)
                start();
            else
                tapTicks = 7;
        }
        if (!sprinting && sprintKey && canStart)
            start();
        if (sprinting && (forward < .8f || collision || !allowed)) {
            sprinting = false;
            duration = 0;
            changed = true;
        }
        return changed;
    }
    // Vanilla treats cells outside a world border as solid for an entity already inside it.
    // An entity teleported outside can still move back in.
    class BorderedWorld final : public World {
    public:
        BorderedWorld(const World& source, java::BorderBounds border, State& player)
            : base(source), bounds(border), state(player), entities(source.CollisionEntityBoxes()) {}
        BorderedWorld(const World& source, java::BorderBounds border, State& player,
                      const std::vector<Box>& boxes)
            : base(source), bounds(border), state(player), entities(&boxes) {}
        BlockShape Query(int x, int y, int z) const override {
            return Cached(x, y, z);
        }
        BlockShape CollisionQuery(int x, int y, int z) const override {
            const bool inside = bounds.ContainsForCollision(state.x, state.z, state.javaOutsideBorder);
            state.javaOutsideBorder = !inside;
            if (inside && !bounds.ContainsCell(x, z)) {
                BlockShape s;
                s.isAir = false;
                s.javaNormalCube = s.javaMaterialSolid = true;
                s.boxes.push_back({0, 0, 0, 1, 1, 1});
                return s;
            }
            return Cached(x, y, z);
        }
        bool CollisionChunkReady(int x, int z) const override {
            const uint64_t key = (uint64_t(uint32_t(x)) << 32) | uint32_t(z);
            if (auto it = columns.find(key); it != columns.end())
                return it->second;
            return columns.emplace(key, base.CollisionChunkReady(x, z)).first->second;
        }
        bool CollisionColumnPresent(int x, int z) const override {
            return CollisionChunkReady(x >> 4, z >> 4);
        }
        bds::TerrainHeightLimits CollisionHeightLimits() const override {
            return base.CollisionHeightLimits();
        }
        const std::vector<Box>* CollisionEntityBoxes() const override {
            return entities;
        }

    private:
        // One tick queries the same cells many times (sneak probes, two step paths); each
        // lookup locks the level, so keep the shapes for the lifetime of this tick's world.
        BlockShape Cached(int x, int y, int z) const {
            if (y < -64 || y >= 320)
                return {};
            const uint64_t key = (uint64_t(uint32_t(x) & 0x3ffffffu) << 38) |
                                 (uint64_t(uint32_t(z) & 0x3ffffffu) << 12) | uint64_t(y & 4095);
            if (auto it = cache.find(key); it != cache.end())
                return it->second;
            return cache.emplace(key, base.CollisionQuery(x, y, z)).first->second;
        }
        mutable std::unordered_map<uint64_t, BlockShape> cache;
        mutable std::unordered_map<uint64_t, bool> columns;
        const World& base;
        java::BorderBounds bounds;
        State& state;
        const std::vector<Box>* entities;
    };
    inline Box Body(const State& s) {
        if (s.hasBox)
            return s.box;
        return {s.x - kHalfWidth, s.y, s.z - kHalfWidth, s.x + kHalfWidth, s.y + s.collisionHeight,
                s.z + kHalfWidth};
    }
    inline bool Intersects(const Box& a, const Box& b) {
        return a.x1 > b.x0 && a.x0 < b.x1 && a.y1 > b.y0 && a.y0 < b.y1 && a.z1 > b.z0 && a.z0 < b.z1;
    }
    inline Box Offset(const Box& b, double x, double y, double z) {
        return {b.x0 + x, b.y0 + y, b.z0 + z, b.x1 + x, b.y1 + y, b.z1 + z};
    }
    inline Box Expand(Box b, double x, double y, double z) {
        (x < 0 ? b.x0 : b.x1) += x;
        (y < 0 ? b.y0 : b.y1) += y;
        (z < 0 ? b.z0 : b.z1) += z;
        return b;
    }
    // MathHelper 1.8 uses a 65536-entry table built from double-precision sine.
    inline const std::array<float, 65536>& JavaSineTable() {
        static const auto table = [] {
            std::array<float, 65536> a{};
            for (size_t i = 0; i < a.size(); ++i)
                a[i] = static_cast<float>(std::sin(double(i) * std::numbers::pi * 2.0 / 65536.0));
            return a;
        }();
        return table;
    }
    inline uint16_t TrigIndex(float n) {
        if (std::isnan(n))
            return 0;
        if (n >= 2147483648.f)
            return static_cast<uint16_t>(INT32_MAX);
        if (n <= -2147483648.f)
            return static_cast<uint16_t>(INT32_MIN);
        return static_cast<uint16_t>(static_cast<int32_t>(n));
    }
    inline float JavaSin(float rad) {
        return JavaSineTable()[TrigIndex(rad * 10430.378f)];
    }
    inline float JavaCos(float rad) {
        return JavaSineTable()[TrigIndex(rad * 10430.378f + 16384.f)];
    }
    inline int Floor(double x) {
        return static_cast<int>(std::floor(x));
    }
    template <class W, class Visit>
    inline bool VisitCollision(const W& w, const Box& region, Visit visit, bool ignoreLilyPads = false) {
        for (int x = Floor(region.x0); x <= Floor(region.x1); ++x)
            for (int z = Floor(region.z0); z <= Floor(region.z1); ++z) {
                if (!w.CollisionColumnPresent(x, z))
                    continue;
                for (int y = std::max(0, Floor(region.y0) - 1); y <= std::min(255, Floor(region.y1)); ++y) {
                    const auto& shape = w.CollisionQuery(x, y, z);
                    if (shape.Empty() || (ignoreLilyPads && shape.javaLilyPad))
                        continue;
                    auto shift = shape.OffsetAt(x, y, z);
                    for (const auto& box : shape.boxes) {
                        auto b = Offset(box, x + shift.x, y + shift.y, z + shift.z);
                        if (Intersects(region, b) && visit(b))
                            return true;
                    }
                }
            }
        if (const auto* entities = w.CollisionEntityBoxes())
            for (const auto& b : *entities)
                if (Intersects(region, b) && visit(b))
                    return true;
        return false;
    }
    template <class W>
    inline std::vector<Box> Collision(const W& w, const Box& region, bool ignoreLilyPads = false) {
        std::vector<Box> boxes;
        VisitCollision(
            w, region,
            [&](const Box& b) {
                boxes.push_back(b);
                return false;
            },
            ignoreLilyPads);
        return boxes;
    }
    template <class W> inline bool AnyCollision(const W& w, const Box& region) {
        return VisitCollision(w, region, [](const Box&) {
            return true;
        });
    }
    // Protocol 47 Entity.getCollisionBoundingBox is null for living entities and
    // minecarts. Boats return their own AABB; EntityLivingBase's push loop runs
    // only on the logical server. Do not predict mob pushes on the client.
    inline std::optional<Box> SolidEntityBox(std::string_view type, double x, double y, double z,
                                             bool modern = false) {
        if (type != "minecraft:boat")
            return std::nullopt;
        const double halfWidth = modern ? 1.375f / 2.0f : 1.5f / 2.0f;
        const double height = modern ? .5625f : .6f;
        return Box{x - halfWidth, y, z - halfWidth, x + halfWidth, y + height, z + halfWidth};
    }
    inline double Clip(const Box& obstacle, const Box& moving, double delta, int axis) {
        const double lo[3] = {moving.x0, moving.y0, moving.z0}, hi[3] = {moving.x1, moving.y1, moving.z1};
        const double a[3] = {obstacle.x0, obstacle.y0, obstacle.z0},
                     b[3] = {obstacle.x1, obstacle.y1, obstacle.z1};
        for (int i = 0; i < 3; i++)
            if (i != axis && (hi[i] <= a[i] || lo[i] >= b[i]))
                return delta;
        if (delta > 0 && hi[axis] <= a[axis])
            delta = std::min(delta, a[axis] - hi[axis]);
        if (delta < 0 && lo[axis] >= b[axis])
            delta = std::max(delta, b[axis] - lo[axis]);
        return delta;
    }
    struct Travel {
        Box box;
        double x = 0, y = 0, z = 0;
    };
    inline Travel Slide(Box box, double x, double y, double z, const std::vector<Box>& boxes) {
        for (const auto& b : boxes)
            y = Clip(b, box, y, 1);
        box = Offset(box, 0, y, 0);
        for (const auto& b : boxes)
            x = Clip(b, box, x, 0);
        box = Offset(box, x, 0, 0);
        for (const auto& b : boxes)
            z = Clip(b, box, z, 2);
        box = Offset(box, 0, 0, z);
        return {box, x, y, z};
    }
    // Java 1.8 compares two possible step paths, including clearance over the swept horizontal box.
    inline Travel StepPath(Box original, double x, double z, const std::vector<Box>& boxes, bool swept) {
        double up = kStep;
        Box test = swept ? Expand(original, x, 0, z) : original;
        for (const auto& b : boxes)
            up = Clip(b, test, up, 1);
        Box box = Offset(original, 0, up, 0);
        for (const auto& b : boxes)
            x = Clip(b, box, x, 0);
        box = Offset(box, x, 0, 0);
        for (const auto& b : boxes)
            z = Clip(b, box, z, 2);
        box = Offset(box, 0, 0, z);
        double down = -up;
        for (const auto& b : boxes)
            down = Clip(b, box, down, 1);
        box = Offset(box, 0, down, 0);
        return {box, x, down, z};
    }
    inline double HorizontalSq(const Travel& t) {
        return t.x * t.x + t.z * t.z;
    }
    template <class W>
    inline bool Supported(const W& w, const Box& b, double x, double z, double depth = 1.0) {
        return AnyCollision(w, Offset(b, x, -depth, z));
    }
    inline double TowardsZero(double v, double step) {
        return std::abs(v) < step ? 0.0 : v > 0 ? v - step : v + step;
    }
    template <class W> inline void RefreshWater(State& s, const W& w, bool pushedByWater);
    template <class W>
    inline void Move(State& s, const W& w, double x, double y, double z, bool sneak, bool noClip,
                     bool pushedByWater = true, double ledgeDepth = 1.0) {
        const Box original = Body(s);
        const bool wasGround = s.onGround;
        if (!noClip && s.javaWebPending) {
            s.javaWebPending = false;
            x *= .25;
            y *= .05000000074505806;
            z *= .25;
            s.vx = s.vy = s.vz = 0;
            s.fallDistance = 0;
        }
        if (noClip) {
            s.box = Offset(original, x, y, z);
            s.hasBox = true;
            s.x = (s.box.x0 + s.box.x1) * .5;
            s.y = s.box.y0;
            s.z = (s.box.z0 + s.box.z1) * .5;
            return;
        }
        // Sneaking clips requested motion at a ledge rather than shortening the player.
        if (wasGround && sneak) {
            while (x != 0 && !Supported(w, original, x, 0, ledgeDepth))
                x = TowardsZero(x, 0.05);
            while (z != 0 && !Supported(w, original, 0, z, ledgeDepth))
                z = TowardsZero(z, 0.05);
            while (x != 0 && z != 0 && !Supported(w, original, x, z, ledgeDepth)) {
                x = TowardsZero(x, 0.05);
                z = TowardsZero(z, 0.05);
            }
        }
        auto boxes = Collision(w, Expand(original, x, y, z));
        Travel moved = Slide(original, x, y, z, boxes);
        bool stepGround = wasGround || (y < 0 && moved.y != y);
        if (stepGround && (moved.x != x || moved.z != z)) {
            auto candidates = Collision(w, Expand(original, x, kStep, z));
            auto a = StepPath(original, x, z, candidates, true),
                 b = StepPath(original, x, z, candidates, false);
            auto best = HorizontalSq(a) > HorizontalSq(b) ? a : b;
            if (HorizontalSq(best) > HorizontalSq(moved))
                moved = best;
        }
        s.x = (moved.box.x0 + moved.box.x1) * 0.5;
        s.y = moved.box.y0;
        s.z = (moved.box.z0 + moved.box.z1) * 0.5;
        s.horizontalCollisionX = x != moved.x;
        s.horizontalCollisionZ = z != moved.z;
        s.horizontalCollision = s.horizontalCollisionX || s.horizontalCollisionZ;
        s.verticalCollision = y != moved.y;
        s.collision = s.horizontalCollision || s.verticalCollision;
        s.onGround = s.verticalCollision && y < 0;
        const int bx = Floor(s.x), by = Floor(s.y - double(.2f)), bz = Floor(s.z);
        auto floor = w.Query(bx, by, bz);
        if (floor.isAir) {
            auto below = w.Query(bx, by - 1, bz);
            if (below.javaFenceSupport)
                floor = std::move(below);
        }
        // EntityLivingBase.updateFallState calls handleWaterMovement again
        // after moving when the entity was not already in water. This can add
        // current velocity before the landing/collision callbacks.
        s.box = moved.box;
        s.hasBox = true;
        if (!s.inWater)
            RefreshWater(s, w, pushedByWater);
        if (s.onGround)
            s.fallDistance = 0;
        else if (moved.y < 0)
            s.fallDistance = static_cast<float>(double(s.fallDistance) - moved.y);
        if (s.horizontalCollisionX)
            s.vx = 0;
        if (s.horizontalCollisionZ)
            s.vz = 0;
        if (s.verticalCollision) {
            if (floor.surface == 1 && !sneak && s.vy < 0)
                s.vy = -s.vy;
            else if (floor.javaBedBounce && !sneak && s.vy < 0)
                s.vy = -s.vy * double(.66f);
            else if (floor.surface != 1 || sneak)
                s.vy = 0;
        }
        // onEntityCollidedWithBlock (walking on slime) runs before doBlockCollisions,
        // and only when onGround; sneak-edge movement skips walking callbacks.
        if (s.onGround && !(wasGround && sneak) && floor.surface == 1 && !sneak && std::abs(s.vy) < .1) {
            const double factor = .4 + std::abs(s.vy) * .2;
            s.vx *= factor;
            s.vz *= factor;
        }
        // Vanilla invokes block collision callbacks after moving. Web affects the next move.
        const auto& b = moved.box;
        bool callbacksLoaded = true;
        for (int cx = Floor(b.x0 + .001) >> 4; cx <= (Floor(b.x1 - .001) >> 4); ++cx)
            for (int cz = Floor(b.z0 + .001) >> 4; cz <= (Floor(b.z1 - .001) >> 4); ++cz)
                callbacksLoaded &= w.CollisionChunkReady(cx, cz);
        if (callbacksLoaded)
            for (int xx = Floor(b.x0 + .001); xx <= Floor(b.x1 - .001); ++xx)
                for (int zz = Floor(b.z0 + .001); zz <= Floor(b.z1 - .001); ++zz)
                    for (int yy = Floor(b.y0 + .001); yy <= Floor(b.y1 - .001); ++yy) {
                        const auto& shape = w.Query(xx, yy, zz);
                        if (shape.web) {
                            s.javaWebPending = true;
                            s.fallDistance = 0;
                        }
                        if (shape.speedFactor < 1) {
                            s.vx *= .4;
                            s.vz *= .4;
                        }
                    }
    }
    struct Medium {
        bool water = false, lava = false, ladder = false;
        double flowX = 0, flowY = 0, flowZ = 0;
    };
    struct Flow {
        double x = 0, y = 0, z = 0;
    };
    // Vec3.normalize uses MathHelper.sqrt_double, which returns a float.
    inline Flow Normalize(Flow f) {
        const double n = static_cast<float>(std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z));
        return n < 1e-4 ? Flow{} : Flow{f.x / n, f.y / n, f.z / n};
    }
    inline int WaterDecay(const BlockShape& b) {
        return b.fluid == 1 ? (b.fluidDepth >= 8 ? 0 : b.fluidDepth) : -1;
    }
    template <class W> inline Flow WaterFlow(const W& w, int x, int y, int z, uint8_t depth) {
        Flow result;
        constexpr int dirs[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
        const int decay = depth >= 8 ? 0 : depth;
        bool fallingWall = false;
        for (const auto& d : dirs) {
            const auto& neighbor = w.Query(x + d[0], y, z + d[1]);
            int n = WaterDecay(neighbor), delta = 0;
            const bool solid = neighbor.javaMaterialSolid;
            if (n < 0 && !solid) {
                const auto& below = w.Query(x + d[0], y - 1, z + d[1]);
                n = WaterDecay(below);
                if (n >= 0)
                    delta = n - (decay - 8);
            } else if (n >= 0)
                delta = n - decay;
            result.x += d[0] * delta;
            result.z += d[1] * delta;
            if (depth >= 8) {
                const auto above = w.Query(x + d[0], y + 1, z + d[1]);
                const auto wall = [](const BlockShape& b) {
                    return b.fluid != 1 && b.javaMaterialSolid && !b.javaIceMaterial;
                };
                fallingWall |= wall(neighbor) || wall(above);
            }
        }
        if (fallingWall) {
            result = Normalize(result);
            result.y -= 6;
        }
        return Normalize(result);
    }
    template <class W> inline bool HasLiquid(const W& w, const Box& b) {
        for (int x = Floor(b.x0); x <= Floor(b.x1); ++x)
            for (int z = Floor(b.z0); z <= Floor(b.z1); ++z)
                for (int y = Floor(b.y0); y <= Floor(b.y1); ++y)
                    if (w.Query(x, y, z).fluid)
                        return true;
        return false;
    }
    template <class W> inline Medium SenseWater(const W& w, const State& s) {
        Medium m;
        const Box body = Body(s);
        constexpr double vertical = .4f;
        const Box water{body.x0 + .001, body.y0 + vertical + .001, body.z0 + .001,
                        body.x1 - .001, body.y1 - vertical - .001, body.z1 - .001};
        // World.handleMaterialAcceleration scans integer cells; it does not
        // perform a geometric fluid-surface/AABB intersection. In particular
        // the upper comparison uses the integer exclusive maximum Y.
        const int wx0 = Floor(water.x0), wx1 = Floor(water.x1 + 1), wy0 = Floor(water.y0),
                  wy1 = Floor(water.y1 + 1), wz0 = Floor(water.z0), wz1 = Floor(water.z1 + 1);
        bool loaded = true;
        for (int cx = wx0 >> 4; cx <= ((wx1 - 1) >> 4); ++cx)
            for (int cz = wz0 >> 4; cz <= ((wz1 - 1) >> 4); ++cz)
                loaded &= w.CollisionChunkReady(cx, cz);
        if (loaded)
            for (int x = wx0; x < wx1; ++x)
                for (int y = wy0; y < wy1; ++y)
                    for (int z = wz0; z < wz1; ++z) {
                        const auto& shape = w.Query(x, y, z);
                        if (shape.fluid != 1)
                            continue;
                        const auto depth = shape.fluidDepth;
                        const double top = static_cast<float>(y + 1) - (depth >= 8 ? 1.f : depth + 1.f) / 9.f;
                        if (wy1 >= top) {
                            m.water = true;
                            const auto f = WaterFlow(w, x, y, z, depth);
                            m.flowX += f.x;
                            m.flowY += f.y;
                            m.flowZ += f.z;
                        }
                    }
        return m;
    }
    inline void ApplyWater(State& s, const Medium& m, bool pushedByWater) {
        s.inWater = m.water;
        if (!m.water)
            return;
        s.fallDistance = 0;
        if (pushedByWater) {
            const auto flow = Normalize({m.flowX, m.flowY, m.flowZ});
            s.vx += flow.x * .014;
            s.vy += flow.y * .014;
            s.vz += flow.z * .014;
        }
    }
    template <class W> inline void RefreshWater(State& s, const W& w, bool pushedByWater) {
        ApplyWater(s, SenseWater(w, s), pushedByWater);
    }
    template <class W> inline Medium Sense(const W& w, const State& s) {
        Medium m = SenseWater(w, s);
        const Box body = Body(s);
        constexpr double vertical = .4f, horizontal = .1f;
        const Box lava{body.x0 + horizontal, body.y0 + vertical, body.z0 + horizontal,
                       body.x1 - horizontal, body.y1 - vertical, body.z1 - horizontal};
        for (int x = Floor(lava.x0); x < Floor(lava.x1 + 1) && !m.lava; ++x)
            for (int y = Floor(lava.y0); y < Floor(lava.y1 + 1) && !m.lava; ++y)
                for (int z = Floor(lava.z0); z < Floor(lava.z1 + 1) && !m.lava; ++z)
                    m.lava = w.Query(x, y, z).fluid == 2;
        m.ladder = w.Query(Floor(s.x), Floor(s.y), Floor(s.z)).climbable;
        return m;
    }
    template <class W> inline float Friction(const W& w, const State& s) {
        if (!s.onGround)
            return 0.91f;
        const auto& block = w.Query(Floor(s.x), Floor(s.y) - 1, Floor(s.z));
        return block.friction * 0.91f;
    }
    inline void Accelerate(State& s, float forward, float right, float amount, bool modernYaw = false) {
        float length = forward * forward + right * right;
        if (length < 1e-4f)
            return;
        length = std::max(1.0f, std::sqrt(length));
        forward *= amount / length;
        right *= amount / length;
        const float yaw = modernYaw ? s.yaw * .017453292f : (s.yaw * std::numbers::pi_v<float>) / 180.0f;
        const float sn = JavaSin(yaw), cs = JavaCos(yaw);
        s.vx += -right * cs - forward * sn;
        s.vz += forward * cs - right * sn;
    }
    // EntityPlayerSP.pushOutOfBlocks: four samples, in this exact order. It
    // changes one velocity component, never teleports the player or clips mobs.
    template <class W> inline void PushOutOfBlocks(State& s, const W& w) {
        const double radius = double(.6f) * .35, y = Body(s).y0 + .5;
        const auto open = [&](int x, int z) {
            const int iy = Floor(y);
            return !w.Query(x, iy, z).javaNormalCube && !w.Query(x, iy + 1, z).javaNormalCube;
        };
        const auto probe = [&](double px, double pz) {
            const int x = Floor(px), z = Floor(pz);
            if (open(x, z))
                return;
            const double fx = px - x, fz = pz - z;
            double best = 9999;
            int side = -1;
            const auto trySide = [&](int dx, int dz, double distance, int index) {
                if (open(x + dx, z + dz) && distance < best) {
                    best = distance;
                    side = index;
                }
            };
            trySide(-1, 0, fx, 0);
            trySide(1, 0, 1 - fx, 1);
            trySide(0, -1, fz, 2);
            trySide(0, 1, 1 - fz, 3);
            if (side == 0)
                s.vx = -double(.1f);
            else if (side == 1)
                s.vx = double(.1f);
            else if (side == 2)
                s.vz = -double(.1f);
            else if (side == 3)
                s.vz = double(.1f);
        };
        probe(s.x - radius, s.z + radius);
        probe(s.x - radius, s.z - radius);
        probe(s.x + radius, s.z - radius);
        probe(s.x + radius, s.z + radius);
    }
    // S12 replaces motion; S27 explosion motion is additive. Neither changes
    // contact flags, the collision box or the jump timer.
    inline void ApplyVelocity(State& s, const std::array<double, 3>& velocity, bool additive) {
        s.vx = (additive ? s.vx : 0.0) + velocity[0];
        s.vy = (additive ? s.vy : 0.0) + velocity[1];
        s.vz = (additive ? s.vz : 0.0) + velocity[2];
    }
    // EntityPlayer.attackTargetEntityWithCurrentItem calls setSprinting(false)
    // after a successful knockback attack, even if it was not a sprint attack.
    inline void ApplyAttackSlowdown(State& s, bool& sprinting, int& sprintTicks) {
        s.vx *= 0.6;
        s.vz *= 0.6;
        sprinting = false;
        sprintTicks = 0;
    }
    inline void ApplyPositionCorrection(State& s, double x, double y, double z, uint8_t relativeAxes) {
        s.x = x;
        s.y = y;
        s.z = z;
        s.hasBox = false;
        if (!(relativeAxes & 1))
            s.vx = 0;
        if (!(relativeAxes & 2))
            s.vy = 0;
        if (!(relativeAxes & 4))
            s.vz = 0;
        // S08 changes the position, box, and selected motion components only.
        // onGround, collision flags, jump delay, web state and fallDistance survive.
    }
    template <class W>
    inline bool Tick(State& s, const Controls& c, const W& w, const TravelRules& rules = {}) {
        if (c.noClip)
            s.onGround = false;
        if (!rules.variablePose)
            s.collisionHeight = kHeight;
        s.crawling = s.swimming = s.spinAttack = false;
        s.gliding = rules.elytra && !c.flying && !c.noClip;
        auto medium = Sense(w, s);
        // EntityLivingBase.isOnLadder explicitly excludes spectator players.
        if (c.noClip)
            medium.ladder = false;
        ApplyWater(s, medium, !c.flying);
        s.inLava = medium.lava;
        s.onClimbable = medium.ladder;
        if (!c.noClip)
            PushOutOfBlocks(s, w);
        if (c.flying) {
            if (c.sneak)
                s.vy -= 3.0f * c.flySpeed;
            if (c.jump)
                s.vy += 3.0f * c.flySpeed;
        }
        const float airSpeed = s.javaAirSpeed;
        // EntityPlayer updates jumpMovementFactor only after EntityLivingBase travels.
        s.javaAirSpeed = static_cast<float>(double(.02f) + (c.sprint ? double(.02f) * .3 : 0.0));
        if (std::abs(s.vx) < rules.motionEpsilon)
            s.vx = 0;
        if (std::abs(s.vy) < rules.motionEpsilon)
            s.vy = 0;
        if (std::abs(s.vz) < rules.motionEpsilon)
            s.vz = 0;
        if (s.jumpDelay > 0)
            --s.jumpDelay;
        bool jumped = false;
        if (c.jump) {
            if (medium.water || medium.lava)
                s.vy += 0.04f;
            else if (s.onGround && s.jumpDelay == 0) {
                s.vy = 0.42f;
                if (c.jumpBoost)
                    s.vy += 0.1f * c.jumpBoost;
                s.jumpDelay = 10;
                jumped = true;
                if (c.sprint) {
                    const float yaw = s.yaw * 0.017453292f;
                    s.vx -= JavaSin(yaw) * 0.2f;
                    s.vz += JavaCos(yaw) * 0.2f;
                }
            }
        } else if (!c.jump)
            s.jumpDelay = 0;
        float forward = c.forward, right = c.strafe;
        if (c.sneak) {
            forward = static_cast<float>(double(forward) * .3);
            right = static_cast<float>(double(right) * .3);
        }
        if (c.usingItem) {
            forward *= 0.2f;
            right *= 0.2f;
        }
        forward *= .98f;
        right *= .98f;
        if (c.flying) {
            const double oldY = s.vy;
            const float friction = Friction(w, s);
            Accelerate(s, forward, right,
                       s.onGround ? c.speed * (0.16277136f / (friction * friction * friction))
                                  : c.flySpeed * (c.sprint ? 2.0f : 1.0f),
                       rules.modernYaw);
            if (medium.ladder) {
                s.vx = std::clamp(s.vx, -double(.15f), double(.15f));
                s.vz = std::clamp(s.vz, -double(.15f), double(.15f));
                s.vy = std::max(s.vy, -.15);
                if (c.sneak && s.vy < 0)
                    s.vy = 0;
                s.fallDistance = 0;
            }
            Move(s, w, s.vx, s.vy, s.vz, c.sneak && !c.noClip, c.noClip, false, rules.ledgeDepth);
            s.vy = oldY * 0.6;
            s.vx *= friction;
            s.vz *= friction;
            s.fallDistance = 0;
            return jumped;
        }
        const double startY = s.y;
        if (medium.water || medium.lava) {
            float friction = medium.water ? 0.8f : 0.5f, accel = 0.02f;
            if (medium.water) {
                float depth = static_cast<float>(std::clamp(c.depthStrider, 0, 3));
                if (!s.onGround)
                    depth *= 0.5f;
                friction += (0.54600006f - friction) * depth / 3.0f;
                accel += (c.speed - accel) * depth / 3.0f;
            }
            Accelerate(s, forward, right, accel, rules.modernYaw);
            Move(s, w, s.vx, s.vy, s.vz, c.sneak, false, true, rules.ledgeDepth);
            s.vx *= friction;
            s.vz *= friction;
            s.vy *= medium.water ? static_cast<double>(0.8f) : 0.5;
            s.vy -= 0.02;
            if (s.horizontalCollision) {
                auto exit = Offset(Body(s), s.vx, s.vy + double(.6f) - s.y + startY, s.vz);
                if (!AnyCollision(w, exit) && !HasLiquid(w, exit))
                    s.vy = .3f;
            }
            return jumped;
        }
        if (s.gliding) {
            // 1.12.2 travel: the lift is based on the look vector, not input axes.
            if (s.vy > -.5)
                s.fallDistance = 1.f;
            const float pitch = rules.pitch * 0.017453292f;
            const float yaw = -s.yaw * 0.017453292f - std::numbers::pi_v<float>;
            const float cp = -JavaCos(-pitch);
            const double lookX = JavaSin(yaw) * cp, lookY = JavaSin(-pitch), lookZ = JavaCos(yaw) * cp;
            const double horizontal = std::sqrt(lookX * lookX + lookZ * lookZ);
            const double speed = std::sqrt(s.vx * s.vx + s.vz * s.vz);
            const double length = std::sqrt(lookX * lookX + lookY * lookY + lookZ * lookZ);
            const float cosine = JavaCos(pitch);
            const float lift = static_cast<float>(double(cosine) * cosine * std::min(1.0, length / .4));
            s.vy += -.08 + double(lift) * .06;
            if (s.vy < 0 && horizontal > 0) {
                const double dive = s.vy * -.1 * lift;
                s.vy += dive;
                s.vx += lookX * dive / horizontal;
                s.vz += lookZ * dive / horizontal;
            }
            if (pitch < 0 && horizontal > 0) {
                const double climb = speed * -JavaSin(pitch) * .04;
                s.vy += climb * 3.2;
                s.vx -= lookX * climb / horizontal;
                s.vz -= lookZ * climb / horizontal;
            }
            if (horizontal > 0) {
                s.vx += (lookX / horizontal * speed - s.vx) * .1;
                s.vz += (lookZ / horizontal * speed - s.vz) * .1;
            }
            s.vx *= double(.99f);
            s.vy *= double(.98f);
            s.vz *= double(.99f);
            Move(s, w, s.vx, s.vy, s.vz, c.sneak, false, true, rules.ledgeDepth);
            return jumped;
        }
        const float friction = Friction(w, s);
        Accelerate(s, forward, right,
                   s.onGround ? c.speed * (0.16277136f / (friction * friction * friction)) : airSpeed,
                   rules.modernYaw);
        if (medium.ladder) {
            s.vx = std::clamp(s.vx, -double(.15f), double(.15f));
            s.vz = std::clamp(s.vz, -double(.15f), double(.15f));
            s.vy = std::max(s.vy, -0.15);
            if (c.sneak && s.vy < 0)
                s.vy = 0;
            s.fallDistance = 0;
        }
        double x = s.vx, y = s.vy, z = s.vz;
        Move(s, w, x, y, z, c.sneak, false, true, rules.ledgeDepth);
        if (s.horizontalCollision && w.Query(Floor(s.x), Floor(s.y), Floor(s.z)).climbable)
            s.vy = 0.2;
        // EntityLivingBase uses Java d2i (truncation) for this particular check.
        if (rules.levitation > 0) {
            s.vy += (.05 * rules.levitation - s.vy) * .2;
            s.fallDistance = 0;
        } else if (w.CollisionColumnPresent(static_cast<int>(s.x), static_cast<int>(s.z)))
            s.vy -= .08;
        else
            s.vy = s.y > 0 ? -.1 : 0;
        s.vy *= .98f;
        s.vx *= friction;
        s.vz *= friction;
        return jumped;
    }
}
