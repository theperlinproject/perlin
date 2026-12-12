#include "world/movement/java/1.20.1/Pistons.hpp"

#include "network/java/1.20.1/Java1201Traits.hpp"
#include "world/movement/java/1.20.1/Physics.hpp"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace perlin::physics::java1201 {
    namespace {
        using java::v763::Contact;

        enum class PushRule { Air, Move, Destroy, Block, PushOnly };

        struct PushRange {
            uint16_t end;
            PushRule rule;
        };

        struct PistonStates {
            std::array<uint16_t, 6> base;
            std::array<uint16_t, 6> extended;
            std::array<uint16_t, 6> moving;
            std::array<uint16_t, 6> shortHead;
            std::array<uint16_t, 6> head;
        };

#include "world/movement/java/1.20.1/PushRules.inc"

        constexpr PistonCell directions[] = {
            {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0},
        };

        PistonCell Step(PistonCell position, int face) {
            for (int i = 0; i < 3; ++i)
                position[i] += directions[face][i];

            return position;
        }

        int MotionFace(const MovingBlock& block) {
            return block.extending ? block.direction : block.direction ^ 1;
        }

        PushRule Rule(const PistonWorld& world, PistonCell position) {
            const auto [x, y, z] = position;
            if (y < world.bottom || y >= world.top || !world.border.ContainsCell(x, z))
                return PushRule::Block;

            const auto range =
                std::ranges::upper_bound(pushRules, world.state(position), {}, &PushRange::end);
            return range == std::end(pushRules) ? PushRule::Block : range->rule;
        }

        Contact Material(uint16_t state) {
            const auto* traits = java::v763::Properties(state);
            return traits ? traits->contact : Contact::Normal;
        }

        bool Adhesive(Contact type) {
            return type == Contact::Slime || type == Contact::Honey;
        }

        // Resolve every connected line before writing anything. An obstruction in a
        // side branch vetoes the whole push, including the original line.
        bool Resolve(const PistonWorld& world, PistonCell base, int face, bool extending,
                     std::vector<PistonCell>& moved, std::vector<PistonCell>& broken) {
            const auto front = Step(base, face);
            const auto start = extending ? front : Step(front, face);
            const int travel = extending ? face : face ^ 1;
            const auto initial = Rule(world, start);

            if (initial == PushRule::Air)
                return true;

            if (extending && initial == PushRule::Destroy) {
                broken.push_back(start);
                return true;
            }

            if (initial != PushRule::Move && !(extending && initial == PushRule::PushOnly))
                return false;

            moved.push_back(start);
            for (size_t i = 0; i < moved.size(); ++i) {
                const auto cell = moved[i];
                const auto contact = Material(world.state(cell));

                for (int side = 0; side < 6; ++side) {
                    const bool leading = side == travel;
                    if (!leading && !Adhesive(contact))
                        continue;

                    const auto neighbor = Step(cell, side);
                    if ((!extending && neighbor == front) ||
                        std::ranges::find(moved, neighbor) != moved.end())
                        continue;

                    if (neighbor == base) {
                        if (leading)
                            return false;

                        continue;
                    }

                    const auto rule = Rule(world, neighbor);
                    if (rule == PushRule::Air)
                        continue;

                    if (leading) {
                        if (rule == PushRule::Block)
                            return false;

                        if (rule == PushRule::Destroy) {
                            broken.push_back(neighbor);
                            continue;
                        }
                    } else {
                        if (rule != PushRule::Move)
                            continue;

                        const auto other = Material(world.state(neighbor));
                        if (Adhesive(other) && other != contact)
                            continue;
                    }

                    if (moved.size() == 12)
                        return false;

                    moved.push_back(neighbor);
                }
            }

            return true;
        }

        double& Plane(Box& box, int face) {
            switch (face) {
            case 0:
                return box.y0;
            case 1:
                return box.y1;
            case 2:
                return box.z0;
            case 3:
                return box.z1;
            case 4:
                return box.x0;
            default:
                return box.x1;
            }
        }

        std::vector<Box> MovingShape(const MovingBlock& block, bool pushing) {
            const auto [x, y, z] = block.position;
            const auto face = block.direction;
            auto state = block.state;
            if (block.source) {
                // The entity sweep and the block collision query switch rod length at different times.
                const bool shortRod =
                    pushing ? !block.extending && block.tick > 0 : block.extending == (block.tick < 2);

                state = shortRod ? normal.shortHead[face] : normal.head[face];
            }

            auto boxes = Collision(state, x, z).boxes;
            const auto [dx, dy, dz] = directions[MotionFace(block)];
            const double offset = std::min<int>(block.tick, 2) * 0.5 - 1.0;
            for (auto& box : boxes)
                box = box.Offset(dx * offset, dy * offset, dz * offset);

            return boxes;
        }
    }

    std::vector<PistonChange> PlanPiston(const PistonWorld& world, PistonCell base, bool adhesive,
                                         uint8_t action, uint8_t direction) {
        if (direction >= 6 || action > 2)
            return {};

        const auto& states = adhesive ? sticky : normal;
        const bool extending = action == 0;
        const auto front = Step(base, direction);
        const auto expected = extending ? states.base[direction] : states.extended[direction];
        if (world.state(base) != expected)
            return {};

        std::vector<PistonChange> result;
        if (!extending && adhesive && world.motion) {
            // A short pulse can reverse the head while the payload is still extending.
            const auto payload = world.motion(Step(front, direction));
            if (payload && payload->extending && payload->direction == direction) {
                const uint16_t released = payload->source ? 0 : payload->state;
                result.push_back({payload->position, released, {}});
            }
        }

        std::vector<PistonCell> moved;
        std::vector<PistonCell> broken;
        if (extending || (adhesive && action == 1 && result.empty())) {
            if (!Resolve(world, base, direction, extending, moved, broken)) {
                if (extending)
                    return {};

                moved.clear();
                broken.clear();
            }
        }

        const int travel = extending ? direction : direction ^ 1;
        for (auto position : broken)
            result.push_back({position, 0, {}});

        for (auto position : moved) {
            const auto behind = Step(position, travel ^ 1);
            if ((extending && position == front) || std::ranges::find(moved, behind) != moved.end())
                continue;

            result.push_back({position, 0, {}});
        }

        for (auto position : std::views::reverse(moved)) {
            const auto target = Step(position, travel);
            MovingBlock payload{target, world.state(position), direction, extending, false};
            result.push_back({target, normal.moving[direction], payload});
        }

        if (extending)
            result.push_back({base, states.extended[direction], {}});
        else if (moved.empty())
            result.push_back({front, 0, {}});

        const auto source = extending ? front : base;
        const auto state = extending ? states.head[direction] : states.base[direction];
        result.push_back(
            {source, states.moving[direction], MovingBlock{source, state, direction, extending, true}});
        return result;
    }

    BlockShape PistonCollision(const MovingBlock& block) {
        BlockShape shape;
        if (block.direction >= 6)
            return shape;

        shape.isAir = false;
        shape.boxes = MovingShape(block, false);
        if (!block.source || block.extending)
            return shape;

        if (block.tick >= 2) {
            shape.boxes = Collision(block.state, 0, 0).boxes;
            return shape;
        }

        // The retracting rod overlaps the stationary base. Clip the hidden part of the rod.
        const auto face = block.direction;
        auto base = Collision(normal.extended[face], 0, 0).boxes;
        for (auto& box : shape.boxes) {
            auto& back = Plane(box, face ^ 1);
            const double edge = Plane(base.front(), face);
            back = face & 1 ? std::max(back, edge) : std::min(back, edge);
        }

        shape.boxes.insert(shape.boxes.end(), base.begin(), base.end());
        return shape;
    }
}

namespace perlin::physics::java1201 {
    namespace {
        // While the piston moves an entity, Java suppresses the moving part of all
        // pistons travelling in that direction. Retraction still has a solid base.
        class PushWorld final : public World {
        public:
            PushWorld(const World& world, std::span<const MovingBlock> moving, int direction);

            BlockShape Query(int x, int y, int z) const override;
            bool CollisionColumnPresent(int x, int z) const override;
            const std::vector<Box>* CollisionEntityBoxes() const override;

        private:
            const World& world;
            std::span<const MovingBlock> moving;
            int direction;
        };

        PushWorld::PushWorld(const World& world, std::span<const MovingBlock> moving, int direction)
            : world(world), moving(moving), direction(direction) {}

        BlockShape PushWorld::Query(int x, int y, int z) const {
            for (const auto& block : moving) {
                if (block.position != PistonCell{x, y, z} || MotionFace(block) != direction)
                    continue;

                if (!block.extending && block.source)
                    return Collision(normal.extended[block.direction], x, z);

                return {};
            }

            return world.CollisionQuery(x, y, z);
        }

        bool PushWorld::CollisionColumnPresent(int x, int z) const {
            return world.CollisionColumnPresent(x, z);
        }

        const std::vector<Box>* PushWorld::CollisionEntityBoxes() const {
            return world.CollisionEntityBoxes();
        }

        void Displace(State& player, const World& world, int face, double distance, Velocity& accumulated) {
            const auto& step = directions[face];
            const int axis = step[0] ? 0 : step[1] ? 1 : 2;
            auto& total = accumulated[axis];
            const auto next = std::clamp(total + step[axis] * distance, -0.51, 0.51);
            const auto delta = next - total;
            total = next;
            if (std::abs(delta) <= 1.0e-5)
                return;

            Velocity move{};
            move[axis] = delta;
            const auto result = Sweep(world, java189::Body(player), move[0], move[1], move[2]);
            player.box = result.box;
            player.hasBox = true;
            player.x = (player.box.x0 + player.box.x1) * 0.5;
            player.y = player.box.y0;
            player.z = (player.box.z0 + player.box.z1) * 0.5;
        }

        double Intrusion(Box obstacle, int face, Box body) {
            const double sign = face & 1 ? 1 : -1;
            return sign * (Plane(obstacle, face) - Plane(body, face ^ 1));
        }

        void PushBlock(State& player, const World& world, const MovingBlock& block, Velocity& accumulated) {
            const int face = MotionFace(block);
            const auto [dx, dy, dz] = directions[face];
            const auto [x, y, z] = block.position;
            const auto material = Material(block.state);
            const auto body = java189::Body(player);
            const double sign = face & 1 ? 1 : -1;

            double depth = 0;
            double top = y;
            for (const auto& box : MovingShape(block, true)) {
                auto sweep = box.Offset(x, y, z);
                top = std::max(top, sweep.y1);
                Plane(sweep, face ^ 1) = Plane(sweep, face);
                Plane(sweep, face) += sign * 0.5;
                if (java189::Intersects(sweep, body))
                    depth = std::max(depth, Intrusion(sweep, face, body));
            }

            const auto offset = block.tick * 0.5 - 1.0;
            const auto origin =
                Box{0, 0, 0, 1, 1, 1}.Offset(x + dx * offset, y + dy * offset, z + dz * offset);
            if (material == Contact::Slime && (depth > 0 || java189::Intersects(origin, body))) {
                if (dx)
                    player.vx = dx;
                if (dy)
                    player.vy = dy;
                if (dz)
                    player.vz = dz;
            }

            if (depth > 0) {
                Displace(player, world, face, std::min(depth, 0.5) + 0.01, accumulated);

                if (block.source && !block.extending) {
                    const auto base = Box{0, 0, 0, 1, 1, 1}.Offset(x, y, z);
                    const auto moved = java189::Body(player);
                    const double overlap = Intrusion(base, face ^ 1, moved);
                    if (java189::Intersects(base, moved) && overlap < 1.01)
                        Displace(player, world, face ^ 1, std::min(overlap + 0.01, 0.5) + 0.01, accumulated);
                }
            }

            if (material != Contact::Honey || dy || !player.onGround)
                return;

            const Box region{origin.x0, top, origin.z0, origin.x1, y + 1.5000010000000001, origin.z1};
            if (java189::Intersects(region, java189::Body(player)) && player.x >= region.x0 &&
                player.x <= region.x1 && player.z >= region.z0 && player.z <= region.z1)
                Displace(player, world, face, 0.5, accumulated);
        }
    }

    void PushPlayer(State& player, const World& world, std::span<const MovingBlock> blocks) {
        Velocity accumulated{};
        for (const auto& block : blocks) {
            if (block.direction >= 6 || block.tick >= 2)
                continue;

            const auto [x, y, z] = block.position;
            if (std::abs(x - player.x) > 3 || std::abs(y - player.y) > 4 || std::abs(z - player.z) > 3)
                continue;

            const PushWorld filtered(world, blocks, MotionFace(block));
            PushBlock(player, filtered, block, accumulated);
        }
    }
}
