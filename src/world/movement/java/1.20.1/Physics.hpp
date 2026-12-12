#pragma once

#include "world/movement/java/1.8.9/Physics.hpp"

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

    bool OverlapsBlock(const State& player, uint16_t wireState, int x, int y, int z, bool descending,
                       bool leatherBoots);

    bool Underwater(const State& state, const World& world);
    bool UpdateSprint(const State& state, const SprintInput& input, bool& sprinting, int& tapTicks);

    struct Passenger {
        double offset = 0;
        bool animal = false;
        bool shulker = false;
    };

    Passenger PassengerFor(std::string_view type, bool baby, bool marker);
    std::array<double, 3> BoatSeat(float yaw, bool chest, bool bamboo, bool multiple, bool driver,
                                   Passenger rider = {-0.35, false, false});
    std::array<float, 2> PaddleAngles(float phase, float partialTick, bool right);

    float BoatRiderYaw(float riderYaw, float boatYaw);

    enum class BoatMedium { Unknown, Air, Land, Water, Submerged, Flowing };

    struct BoatMotion {
        BoatMedium medium = BoatMedium::Unknown;
        double previousVerticalSpeed = 0;
        float turn = 0;
    };

    struct BoatControls {
        bool left = false;
        bool right = false;
        bool forward = false;
        bool back = false;
        bool noGravity = false;

        std::array<bool, 2> Paddles() const;
    };

    void TickBoat(State& boat, BoatMotion& motion, const World& world, const BoatControls& input);

    struct AttackInput {
        bool charged = false;
        bool sprinting = false;
        bool blind = false;
        bool riding = false;
        bool sword = false;
        float speed = 0;
        int knockback = 0;
    };

    struct AttackResult {
        bool accepted = false;
        bool critical = false;
        bool sweep = false;
        int knockback = 0;
    };

    AttackResult PredictAttack(const State& state, const AttackInput& input, std::string_view target);

    using Velocity = std::array<double, 3>;
    Velocity LivingKnockback(Velocity motion, bool onGround, double resistance, double strength, double x,
                             double z);
    Velocity ObjectKnockback(Velocity motion, int level, float yaw);
    bool WithinSweep(const State& player, const Box& primary, const Box& candidate);

    float AttackStrength(uint64_t ticks, double speed, float partial = 0.5f);

    void Tick(State& state, const java189::Controls& controls, const TravelInput& input, const World& world);
}
