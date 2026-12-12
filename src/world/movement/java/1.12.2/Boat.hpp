#pragma once

#include "world/movement/java/1.8.9/Physics.hpp"
#include <limits>

namespace perlin::physics::java1122 {
    enum class BoatMedium { Water, Submerged, FlowingWater, Land, Air };
    struct BoatControls {
        bool left = false, right = false, forward = false, back = false;
        std::array<bool, 2> Paddles() const {
            return {forward || (right && !left), forward || (left && !right)};
        }
    };
    struct BoatState {
        double x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0;
        double lastVerticalVelocity = 0;
        float yaw = 0, pitch = 0, turn = 0;
        BoatMedium medium = BoatMedium::Air;
        bool onGround = false;
        static constexpr double width = 1.375, height = .5625;
        Box Bounds() const {
            constexpr double half = width / 2;
            return {x - half, y, z - half, x + half, y + height, z + half};
        }
    };
    struct BoatContact {
        BoatMedium medium = BoatMedium::Air;
        double surface = 0;
        float slipperiness = 0;
    };
    template <class W>
    inline float BoatWaterHeight(const W& world, int x, int y, int z, const BlockShape& cell) {
        if ((cell.fluidDepth & 7) == 0 && world.Query(x, y + 1, z).fluid == 1)
            return 1.f;
        return cell.fluidLevel;
    }
    template <class W>
    inline double BoatWaterSurface(const W& world, int x, int y, int z, const BlockShape& cell) {
        return double(float(y) + BoatWaterHeight(world, x, y, z, cell));
    }
    template <class W> inline double BoatWaterLevelAbove(const BoatState& boat, const W& world) {
        const auto box = boat.Bounds();
        const int end = static_cast<int>(std::ceil(box.y1 - boat.lastVerticalVelocity));
        // Legitimate boat motion crosses only a few layers; limit work on corrupt positions.
        const int start = java189::Floor(box.y1);
        for (int y = start; y < end && y < start + 256; ++y) {
            float height = 0;
            for (int x = java189::Floor(box.x0); x < std::ceil(box.x1) && height < 1.f; ++x)
                for (int z = java189::Floor(box.z0); z < std::ceil(box.z1) && height < 1.f; ++z) {
                    const auto cell = world.Query(x, y, z);
                    if (cell.fluid == 1)
                        height = std::max(height, BoatWaterHeight(world, x, y, z, cell));
                }
            if (height < 1.f)
                return double(float(y) + height);
        }
        return double(end + 1);
    }
    template <class W> inline BoatContact SenseBoat(const BoatState& boat, const W& world) {
        const auto box = boat.Bounds();
        BoatContact out;
        const double top = box.y1 + .001;
        using java189::Floor;
        for (int x = Floor(box.x0); x < std::ceil(box.x1); ++x)
            for (int z = Floor(box.z0); z < std::ceil(box.z1); ++z)
                for (int y = Floor(box.y1); y < std::ceil(top); ++y) {
                    const auto cell = world.Query(x, y, z);
                    if (cell.fluid != 1 || BoatWaterSurface(world, x, y, z, cell) <= top)
                        continue;
                    out.medium = cell.fluidDepth == 0 ? BoatMedium::Submerged : BoatMedium::FlowingWater;
                    out.surface = box.y1;
                    if (out.medium == BoatMedium::FlowingWater)
                        return out;
                }
        if (out.medium == BoatMedium::Submerged)
            return out;
        out.surface = -std::numeric_limits<double>::infinity();
        for (int x = Floor(box.x0); x < std::ceil(box.x1); ++x)
            for (int z = Floor(box.z0); z < std::ceil(box.z1); ++z)
                for (int y = Floor(box.y0); y < std::ceil(box.y0 + .001); ++y) {
                    const auto cell = world.Query(x, y, z);
                    if (cell.fluid != 1)
                        continue;
                    const auto surface = BoatWaterSurface(world, x, y, z, cell);
                    out.surface = std::max(out.surface, surface);
                    if (surface > box.y0)
                        out.medium = BoatMedium::Water;
                }
        if (out.medium == BoatMedium::Water)
            return out;
        // Average slipperiness of blocks touching a thin slice immediately below the hull.
        const Box below{box.x0, box.y0 - .001, box.z0, box.x1, box.y0, box.z1};
        float total = 0;
        int count = 0;
        for (int x = Floor(below.x0); x <= Floor(below.x1); ++x)
            for (int z = Floor(below.z0); z <= Floor(below.z1); ++z)
                for (int y = Floor(below.y0) - 1; y <= Floor(below.y1); ++y) {
                    const auto cell = world.Query(x, y, z);
                    if (cell.javaLilyPad)
                        continue;
                    for (const auto& shape : cell.boxes)
                        if (java189::Intersects(below, shape.Offset(x, y, z))) {
                            total += cell.friction;
                            ++count;
                            break;
                        }
                }
        if (count) {
            out.medium = BoatMedium::Land;
            out.slipperiness = total / float(count);
        }
        return out;
    }
    // Protocol-340 boat buoyancy and control: the reference applies drag before
    // the turn/rowing acceleration, then moves with no automatic step height.
    inline void AccelerateBoat(BoatState& boat, const BoatControls& input, const BoatContact& contact) {
        double gravity = -double(.04f), buoyancy = 0;
        float drag = .9f;
        switch (contact.medium) {
        case BoatMedium::Water:
            buoyancy = (contact.surface - boat.y) / BoatState::height;
            break;
        case BoatMedium::Submerged:
            buoyancy = double(.01f);
            drag = .45f;
            break;
        case BoatMedium::FlowingWater:
            gravity = -.0007;
            break;
        case BoatMedium::Land:
            drag = contact.slipperiness;
            break;
        case BoatMedium::Air:
            break;
        }
        const bool waterEntry = boat.medium == BoatMedium::Air && contact.medium != BoatMedium::Air &&
                                contact.medium != BoatMedium::Land;
        if (waterEntry) {
            boat.y = contact.surface - BoatState::height + .101;
            boat.vy = boat.lastVerticalVelocity = 0;
        } else {
            boat.vx *= double(drag);
            boat.vz *= double(drag);
            boat.turn *= drag;
            boat.vy += gravity;
            if (buoyancy > 0)
                boat.vy = (boat.vy + buoyancy * .06153846016296973) * .75;
        }
        boat.medium = waterEntry ? BoatMedium::Water : contact.medium;
        if (input.left)
            boat.turn -= 1.f;
        if (input.right)
            boat.turn += 1.f;
        float thrust = 0;
        if (input.left != input.right && !input.forward && !input.back)
            thrust += .005f;
        boat.yaw += boat.turn;
        if (input.forward)
            thrust += .04f;
        if (input.back)
            thrust -= .005f;
        boat.vx += double(java189::JavaSin(-boat.yaw * .017453292f) * thrust);
        boat.vz += double(java189::JavaCos(boat.yaw * .017453292f) * thrust);
    }
    template <class W> inline void TickBoat(BoatState& boat, const BoatControls& input, const W& world) {
        auto contact = SenseBoat(boat, world);
        if (boat.medium == BoatMedium::Air && contact.medium != BoatMedium::Air &&
            contact.medium != BoatMedium::Land)
            contact.surface = BoatWaterLevelAbove(boat, world);
        AccelerateBoat(boat, input, contact);
        const auto bounds = boat.Bounds();
        const auto boxes =
            java189::Collision(world, java189::Expand(bounds, boat.vx, boat.vy, boat.vz), true);
        const auto moved = java189::Slide(bounds, boat.vx, boat.vy, boat.vz, boxes);
        boat.x = (moved.box.x0 + moved.box.x1) * .5;
        boat.y = moved.box.y0;
        boat.z = (moved.box.z0 + moved.box.z1) * .5;
        boat.lastVerticalVelocity = boat.vy;
        boat.onGround = boat.vy < 0 && boat.vy != moved.y;
        if (boat.vx != moved.x)
            boat.vx = 0;
        if (boat.vy != moved.y)
            boat.vy = 0;
        if (boat.vz != moved.z)
            boat.vz = 0;
    }
    inline std::array<double, 3> BoatSeat(const BoatState& boat, int index, int count) {
        const float offset = count > 1 ? (index == 0 ? .2f : -.6f) : 0.f;
        const float angle = -boat.yaw * .017453292f - 1.5707964f;
        return {boat.x + double(offset) * java189::JavaCos(angle), boat.y + double(float(-.1 - .35)),
                boat.z - double(offset) * java189::JavaSin(angle)};
    }
}
