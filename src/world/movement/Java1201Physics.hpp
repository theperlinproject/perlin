#pragma once

#include "world/movement/Java189Physics.hpp"

namespace perlin::physics::java1201 {
    struct TravelInput {
        float pitch = 0;
        bool glide = false;
        bool slowFalling = false;
        bool dolphinsGrace = false;
        bool ultraWarm = false;
        bool leatherBoots = false;
        bool soulSpeed = false;
        int swiftSneak = 0;
        int minimumY = -64;
        int levitation = 0;
    };

    struct SprintInput {
        float forward = 0;
        bool previousSneak = false;
        bool previousForward = false;
        bool key = false;
        bool enoughFood = true;
        bool usingItem = false;
        bool blind = false;
        bool underwater = false;
        bool riding = false;
    };

    struct SweepResult {
        Box box;
        double x;
        double y;
        double z;
    };

    SweepResult Sweep(const World& world, Box body, double x, double y, double z);

    BlockShape Collision(uint16_t state, int x, int z);
    std::vector<Box> Selection(uint16_t state, int x, int z);

    bool Underwater(const State& state, const World& world);
    bool UpdateSprint(const State& state, const SprintInput& input, bool& sprinting, int& tapTicks);

    std::array<double, 3> BoatSeat(float yaw, bool chest, bool bamboo, bool multiple, bool driver);

    void TickBoat(State& boat, float& turn, const World& world, float forward, float strafe);

    float AttackStrength(uint64_t ticks, double speed, float partial = 0.5f);

    void Tick(State& state, const java189::Controls& controls, const TravelInput& input, const World& world);
}
