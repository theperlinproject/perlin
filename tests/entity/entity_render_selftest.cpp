#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/entity/PersonaAnimation.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/actor/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "util/Nbt.hpp"
#include "client/systems/entity/BlockEntityView.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include <cstdlib>
#include <thread>
#include <tuple>
using namespace perlin;

TEST(EntityRender, ParticleDensity) {
    using namespace particle;
    ParticleSystem particles;
    auto rates = NormalRates();
    rates[size_t(Kind::Smoke)] = 50;
    rates[size_t(Kind::Heart)] = 0;
    const auto hidden = particles.SetDensity(100, rates);
    EXPECT_NE((hidden & (1u << unsigned(Kind::Heart))), 0) << "hide zero-density particles";
    for (int i = 0; i < 100; ++i) {
        particles.Spawn(Kind::Smoke, {});
        particles.Spawn(Kind::Heart, {});
    }
    EXPECT_EQ(particles.Count(), 50) << "per-effect particle density";
    particles.Clear();
    particles.SetDensity(200, NormalRates());
    particles.Spawn(Kind::Smoke, {});
    EXPECT_EQ(particles.Count(), 2) << "double particle rate";
    particles.SetDensity(0, NormalRates());
    particles.Spawn(Kind::Smoke, {});
    EXPECT_EQ(particles.Count(), 2) << "zero particle rate";
}

TEST(EntityRender, BlockDebris) {
    using namespace particle;
    ParticleSystem particles;
    WorldAccess world;
    bool bedrock = true;
    particles.tileFor = [&](uint16_t, int, int, int, int, TileChoice& choice) {
        choice.tile = 7;
        choice.bedrock = bedrock;
        choice.hi.y = 0.5;
        return true;
    };
    particles.Destroy(-2, 64, 3, 1);
    std::vector<Quad> quads;
    particles.Collect(0, world, quads);
    ASSERT_EQ(quads.size(), 100) << "Bedrock default destruction count";
    for (const auto& q : quads) {
        EXPECT_GE(q.centre.x, -2) << "debris starts within the destroyed block";
        EXPECT_LE(q.centre.x, -1);
        EXPECT_GE(q.centre.y, 64);
        EXPECT_LE(q.centre.y, 65);
        EXPECT_GE(q.centre.z, 3);
        EXPECT_LE(q.centre.z, 4);
        EXPECT_TRUE(q.lookAtCamera) << "debris keeps the lit tile colour";
        EXPECT_EQ(q.terrainTile, 7);
        EXPECT_EQ(q.abgr, 0xffffffffu);
        EXPECT_GE(q.half, 0.0375f)
            << "Bedrock size and continuous quarter-tile crop share the first random value";
        EXPECT_LE(q.half, 0.075f);
        EXPECT_NEAR(q.half, (0.0375f + q.u0 * 0.05f), 1e-6f);
        EXPECT_LT(std::abs(q.u1 - q.u0 - 0.25f), 1e-6f);
        EXPECT_GE(q.v0, 0);
        EXPECT_LE(q.v1, 1);
    }
    const auto start = quads.front().centre;
    particles.UpdateDebris(0.01f, world);
    quads.clear();
    particles.Collect(0, world, quads, 1u << static_cast<unsigned>(Kind::Terrain));
    EXPECT_TRUE(quads.empty()) << "terrain particle visibility applies to Bedrock";
    particles.Collect(0, world, quads);
    EXPECT_NE(quads.front().centre, start) << "debris moves between ticks";
    for (int i = 0; i < 21; ++i)
        particles.UpdateDebris(0.1f, world);
    EXPECT_EQ(particles.Count(), 0) << "debris expires";
    particles.Crack(1, 2, 3, 1, 1);
    quads.clear();
    particles.Collect(0, world, quads);
    ASSERT_EQ(quads.size(), 1) << "one hit particle just above a slab";
    EXPECT_NEAR(quads.front().centre.y, 2.6, 1e-6);
    particles.Clear();
    bedrock = false;
    particles.Destroy(0, 0, 0, 1);
    EXPECT_EQ(particles.Count(), 64) << "Java style retains its existing grid";
}

TEST(EntityRender, BlockDebrisLandsOnTheShapeOfABlock) {
    using namespace particle;
    ParticleSystem particles;
    WorldAccess world;
    // A slab fills the lower half of its cell.
    world.inBlock = [](const glm::dvec3& at) {
        return at.y >= 2.0 && at.y < 2.5;
    };
    particles.tileFor = [](uint16_t, int, int, int, int, TileChoice& choice) {
        choice.bedrock = true;
        choice.hi.y = 0.5;
        return true;
    };
    for (int i = 0; i < 100; ++i)
        particles.Crack(1, 2, 3, 1, 1);
    std::vector<Quad> quads;
    bool rested = false;
    for (int frame = 0; frame < 60; ++frame) {
        particles.UpdateDebris(0.02f, world);
        quads.clear();
        particles.Collect(0, world, quads);
        for (const Quad& q : quads) {
            ASSERT_GE(q.centre.y, 2.5) << "debris fell into the slab";
            rested = rested || q.centre.y < 2.65;
        }
    }
    EXPECT_TRUE(rested) << "debris hovers over the slab";
}

TEST(EntityRender, FireworksBurstInTheirColours) {
    using namespace particle;
    auto explosion = nbt::Value::Make(nbt::Compound);
    auto colours = nbt::Value::Make(nbt::ByteArray);
    colours.bytes = {15};
    explosion.Set("FireworkColor", colours);
    explosion.SetByte("FireworkTrail", 0);
    auto explosions = nbt::Value::Make(nbt::List);
    explosions.listType = nbt::Compound;
    explosions.list = {explosion};
    auto fireworks = nbt::Value::Make(nbt::Compound);
    fireworks.Set("Explosions", explosions);
    auto rocket = nbt::Value::Make(nbt::Compound);
    rocket.Set("Fireworks", fireworks);
    auto item = nbt::Value::Make(nbt::Compound);
    item.Set("tag", rocket);
    ASSERT_EQ(ReadFireworkBlasts(rocket).size(), 1);
    const auto blasts = ReadFireworkBlasts(item);
    ASSERT_EQ(blasts.size(), 1) << "the whole item holds the same data";
    EXPECT_EQ(blasts[0].shape, FireworkBlast::Shape::SmallBall);
    EXPECT_EQ(blasts[0].colours, std::vector<glm::vec3>{glm::vec3(240 / 255.0f)});
    EXPECT_FALSE(blasts[0].trail);

    ParticleSystem particles;
    particles.SetDensity(100, NormalRates());
    const WorldAccess world;
    particles.AddFirework({{0, 80, 0}, {}, std::make_shared<std::vector<FireworkBlast>>(blasts)});
    particles.Tick(world, {});
    EXPECT_EQ(particles.Count(), 99) << "the shell of a small ball and its flash";
    std::vector<Quad> quads;
    particles.Collect(0.5f, world, quads);
    ASSERT_FALSE(quads.empty());
    EXPECT_EQ(quads.front().abgr & 0xFFFFFFu, 0xF0F0F0u);
    for (int i = 0; i < 10; ++i)
        particles.Tick(world, {});
    EXPECT_EQ(particles.Count(), 98) << "the flash is short";
    for (int i = 0; i < 60; ++i)
        particles.Tick(world, {});
    EXPECT_EQ(particles.Count(), 0) << "sparks burn out";
}

TEST(EntityRender, JavaTotemParticles) {
    using namespace particle;
    ParticleSystem particles;
    glm::dvec3 feet(10, 64, -3);
    bool present = true;
    WorldAccess world;
    world.entityPosition = [&](uint64_t id) -> std::optional<glm::dvec3> {
        EXPECT_EQ(id, 9);
        return present ? std::optional(feet) : std::nullopt;
    };
    world.lightLevels = [](const glm::dvec3&) {
        return glm::ivec2(0, 0);
    };
    std::vector<Quad> quads;
    particles.AddTotem(9, feet, 0.6f, 1.8f);
    particles.Tick(world, {});
    particles.Collect(0, world, quads);
    // Two rounds of 16 tries, of which the part inside a sphere remains.
    ASSERT_GT(quads.size(), 5);
    ASSERT_LE(quads.size(), 32);
    for (const Quad& q : quads) {
        EXPECT_LE(std::abs(q.centre.x - feet.x), 0.15);
        EXPECT_LE(std::abs(q.centre.y - (feet.y + 0.9)), 0.45);
        EXPECT_LE(std::abs(q.centre.z - feet.z), 0.15);
        EXPECT_NEAR(q.v0, 11.0f / 16.0f, 0.001f) << "the glitter row of the sheet";
        EXPECT_NEAR(q.u0, 7.0f / 16.0f, 0.001f);
        EXPECT_EQ(q.blockLight, 15);
        EXPECT_EQ(q.skyLight, 15);
        EXPECT_EQ(q.abgr >> 24, 255u);
        EXPECT_GE(q.half, 0.075f);
        EXPECT_LE(q.half, 0.15f);
        const uint32_t red = q.abgr & 255, green = q.abgr >> 8 & 255, blue = q.abgr >> 16 & 255;
        EXPECT_GE(green, 101);
        EXPECT_LE(blue, 52);
        EXPECT_TRUE(red <= 78 || (red >= 152 && red <= 205 && green >= 152))
            << "green, or one in four yellow";
    }

    // The emitter follows the entity, and stays where the entity was last seen.
    const auto newest = [&](glm::dvec3 at) {
        quads.clear();
        particles.Tick(world, {});
        particles.Collect(0, world, quads);
        ASSERT_FALSE(quads.empty());
        EXPECT_LE(std::abs(quads.back().centre.x - at.x), 0.15);
    };
    feet.x = 40;
    newest(feet);
    present = false;
    newest(feet);
    const size_t before = particles.Count();
    for (int i = 0; i < 26; ++i)
        particles.Tick(world, {});
    const size_t all = particles.Count();
    EXPECT_GT(all, before);
    particles.Tick(world, {});
    EXPECT_EQ(particles.Count(), all) << "30 rounds, two of them in the first tick";
    for (int i = 0; i < 80; ++i)
        particles.Tick(world, {});
    EXPECT_EQ(particles.Count(), 0) << "no particle outlives 72 ticks";
}

TEST(EntityRender, JavaTotemParticlesFallAndFade) {
    using namespace particle;
    ParticleSystem particles;
    WorldAccess world;
    particles.Spawn(Kind::Totem, {0, 100, 0}, {0.5, 0.2, 0});
    std::vector<Quad> quads;
    glm::dvec3 at(0, 100, 0), velocity(0.5, 0.2, 0);
    float lowest = 1.0f;
    for (int tick = 1; tick <= 59; ++tick) {
        particles.Tick(world, {});
        quads.clear();
        particles.Collect(1, world, quads);
        ASSERT_EQ(quads.size(), 1);
        velocity.y -= 0.04 * 1.25;
        at += velocity;
        velocity *= 0.6;
        EXPECT_NEAR(glm::distance(quads[0].centre, at), 0.0, 1e-4);
        const float alpha = static_cast<float>(quads[0].abgr >> 24) / 255.0f;
        if (tick <= 30)
            EXPECT_EQ(alpha, 1.0f);
        EXPECT_LE(alpha, lowest);
        lowest = alpha;
    }
    // Half of the light is left when the particle vanishes.
    EXPECT_GE(lowest, 0.5f);
    EXPECT_LE(lowest, 0.62f);
}

TEST(EntityRender, JavaParticles) {
    using namespace particle;
    using java::ParticleSprite;
    const auto pixels = JavaParticlePixels();
    ASSERT_EQ(pixels.size(), javaSheetWidth * javaSheetHeight * 4) << "Java particle sheet dimensions";
    for (int row = 1; row < 8; ++row) {
        size_t visible = 0;
        for (int y = row * 32; y < (row + 1) * 32; ++y) {
            for (int x = 0; x < 32; ++x)
                visible += pixels[4 * (y * javaSheetWidth + x) + 3] != 0;
        }

        EXPECT_GT(visible, 0) << "particle mask has detail and transparency";
        EXPECT_LT(visible, 1024);
    }

    java::ParticleBurst burst;
    burst.sprite = ParticleSprite::Shriek;
    burst.delay = 2;
    ParticleSystem particles;
    WorldAccess world;
    std::vector<Quad> quads;
    EXPECT_EQ(particles.SpawnJavaBurst(burst, 0, {}, 1), 1) << "spawn delayed shriek";
    particles.Tick(world, {});
    particles.Collect(0.5f, world, quads);
    EXPECT_TRUE(quads.empty()) << "hidden during shriek delay";
    particles.Tick(world, {});
    particles.Tick(world, {});
    particles.Collect(1, world, quads);
    ASSERT_EQ(quads.size(), 2) << "shriek faces, rise and growth";
    EXPECT_EQ(quads[0].shriekFace, 1);
    EXPECT_EQ(quads[1].shriekFace, -1);
    EXPECT_EQ(quads[0].terrainTile, javaParticleSheet);
    EXPECT_EQ(quads[0].centre.y, 0.1);
    EXPECT_EQ(quads[0].half, 0.85f * (2.f / 30.f * 0.75f));
    for (int i = 0; i < 30; ++i)
        particles.Tick(world, {});

    EXPECT_FALSE(particles.Count()) << "shriek expires after delay and lifetime";

    burst = {};
    burst.sprite = ParticleSprite::SonicBoom;
    burst.offset[0] = 1;
    burst.speed = 1;
    particles.SpawnJavaBurst(burst, 0, {}, 1);
    for (int i = 0; i < 8; ++i)
        particles.Tick(world, {});

    quads.clear();
    particles.Collect(0, world, quads);
    ASSERT_EQ(quads.size(), 1) << "stationary sonic boom advances frames";
    EXPECT_EQ(quads[0].centre.x, 0);
    EXPECT_EQ(quads[0].half, 1.5f);
    EXPECT_EQ(quads[0].u0, (7 * 32 + 0.5f) / javaSheetWidth);

    particles.Clear();
    burst.sprite = ParticleSprite::SculkCharge;
    burst.roll = -0.75f;
    particles.SpawnJavaBurst(burst, 0, {}, 1);
    particles.Tick(world, {});
    quads.clear();
    particles.Collect(1, world, quads);
    ASSERT_EQ(quads.size(), 1) << "charge retains velocity and rotation";
    EXPECT_EQ(quads[0].roll, burst.roll);
    EXPECT_EQ(quads[0].centre.x, 1);

    particles.Clear();
    burst.sprite = ParticleSprite::Sweep;
    particles.SpawnJavaBurst(burst, 0, {}, 1);
    quads.clear();
    particles.Collect(0, world, quads);
    ASSERT_EQ(quads.size(), 1) << "sweep scale";
    EXPECT_EQ(quads[0].half, 0.5f);
    for (int i = 0; i < 5; ++i)
        particles.Tick(world, {});

    EXPECT_FALSE(particles.Count()) << "sweep expires";
    particles.AddJavaCrit(1, {}, 0.6f, 1.8f, true);
    EXPECT_GT(particles.Count(), 0) << "critical emitter starts immediately";
    EXPECT_LE(particles.Count(), 16);
    particles.Clear();
    particles.Tick(world, {});
    EXPECT_FALSE(particles.Count()) << "reset clears pending emissions";
}

TEST(EntityRender, CriticalHitsUseTheirCellsOfTheSheet) {
    using namespace particle;
    constexpr float cell = 1.0f / 16.0f;
    const auto expectCell = [](ParticleSystem& particles, int column, int row) {
        std::vector<Quad> quads;
        particles.Collect(0, {}, quads);
        ASSERT_FALSE(quads.empty());
        for (const Quad& quad : quads) {
            EXPECT_NEAR(quad.u0, column * cell, 0.001f);
            EXPECT_NEAR(quad.v0, row * cell, 0.001f);
        }
        particles.Clear();
    };

    ParticleSystem particles;
    particles.AddJavaCrit(1, {}, 0.6f, 1.8f, false);
    expectCell(particles, 1, 4);
    particles.AddJavaCrit(1, {}, 0.6f, 1.8f, true);
    expectCell(particles, 2, 4);

    java::ParticleBurst burst;
    burst.id = 9;
    particles.SpawnJavaBurst(burst, 0, {}, 1);
    expectCell(particles, 1, 4);
    burst.id = 10;
    particles.SpawnJavaBurst(burst, 0, {}, 1);
    expectCell(particles, 2, 4);
    burst.id = 3;
    particles.SpawnJavaBurst(burst, 0, {}, 1);
    expectCell(particles, 7, 10);
}

TEST(EntityRender, JavaImpulsePrediction) {
    entity::EntityTracker tracker;
    tracker.AddPlayer(2, 22, "uuid", "Remote", {}, 0, 0, 0, 0, "", true);
    tracker.SetJavaKnockbackResistance(2, 0.3123456789);
    entity::Entity target;
    EXPECT_TRUE(tracker.Find(2, target)) << "preserve double knockback resistance";
    EXPECT_EQ(target.javaKnockbackResistance, 0.3123456789);
    const glm::dvec3 impulse{0, 0.4, 0.5};
    EXPECT_TRUE(tracker.PredictJavaImpulse(target, impulse)) << "predict living target velocity";
    EXPECT_TRUE(tracker.Find(2, target)) << "predicted velocity is visible";
    EXPECT_EQ(target.vel, impulse);

    tracker.SetMotion(2, impulse);
    EXPECT_FALSE(tracker.PredictJavaImpulse(target, {}))
        << "server motion wins even when numerically unchanged";
    EXPECT_TRUE(tracker.Find(2, target)) << "find target after motion";
    tracker.SetJavaKnockbackResistance(2, 1.5);
    EXPECT_FALSE(tracker.PredictJavaImpulse(target, {})) << "resistance update invalidates an old hit";
    EXPECT_TRUE(tracker.Find(2, target)) << "resistance upper limit";
    EXPECT_EQ(target.javaKnockbackResistance, 1);

    tracker.RemoveRuntime(2);
    tracker.AddPlayer(2, 23, "other", "Other", {}, 0, 0, 0, 0, "", true);
    EXPECT_FALSE(tracker.PredictJavaImpulse(target, {})) << "discard impulse after runtime ID reuse";
}

TEST(EntityRender, Java189VehiclesFollowTheServerSlowly) {
    entity::EntityTracker tracker;
    tracker.UseJavaSystems(java::Version::Release189);
    const auto add = [&](uint64_t id, const char* type) {
        tracker.AddEntity(id, static_cast<int64_t>(id), type, {}, 0, 0, 0, 0, 1, 0, 0, 0, true);
    };
    const auto at = [&](uint64_t id) {
        entity::Entity found;
        EXPECT_TRUE(tracker.Find(id, found));
        return found.pos.x;
    };
    add(1, "minecraft:boat");
    add(2, "minecraft:minecart");
    add(3, "minecraft:pig");
    tracker.TickInterpolation();
    tracker.SetMotion(1, {0.5, 0, 0});
    for (uint64_t id = 1; id <= 3; ++id)
        tracker.MoveJava(id, {id == 1 ? 8.0 : 15.0, 0, 0}, true, true, std::nullopt, std::nullopt, false);
    for (int tick = 1; tick <= 8; ++tick) {
        tracker.TickInterpolation();
        EXPECT_NEAR(at(1), tick, 1e-9) << "a boat takes eight ticks";
        EXPECT_NEAR(at(2), std::min(tick * 3, 15), 1e-9) << "a minecart takes five";
        EXPECT_NEAR(at(3), std::min(tick * 5, 15), 1e-9) << "a mob takes three";
    }
    tracker.TickInterpolation();
    EXPECT_DOUBLE_EQ(at(1), 8.5) << "an empty boat drifts on";
    tracker.TickInterpolation();
    EXPECT_DOUBLE_EQ(at(1), 8.5 + 0.5 * 0.9900000095367432);

    tracker.MoveJava(3, {15.03, 0, 0}, false, true, 0.f, 0.f, false);
    for (int tick = 0; tick < 3; ++tick)
        tracker.TickInterpolation();
    EXPECT_DOUBLE_EQ(at(3), 15) << "the client ignores a teleport this short";
    tracker.MoveJava(3, {1, 0, 0}, true, true, std::nullopt, std::nullopt, false);
    for (int tick = 0; tick < 3; ++tick)
        tracker.TickInterpolation();
    EXPECT_DOUBLE_EQ(at(3), 16.03) << "but still counts from it";
}

TEST(EntityRender, JavaVehiclePrediction) {
    entity::EntityTracker tracker;
    tracker.UseJavaSystems(java::Version::Release1201);
    tracker.AddEntity(1, 21, "minecraft:boat", {}, 0, 0, 0, 0, 1, 0, 0, 0, true);
    tracker.AddPlayer(2, 22, "uuid", "Passenger", {}, 0, 0, 0, 0, "");
    tracker.SetVehicle(22, 21, entity::JavaPassengerSeat{false, true});

    entity::Entity passenger;
    EXPECT_TRUE(tracker.Find(2, passenger)) << "remote player occupies the second boat seat";
    EXPECT_EQ(passenger.vehicleUid, 21);
    ASSERT_TRUE(passenger.javaSeat);
    EXPECT_TRUE(passenger.javaSeat->multiple);
    EXPECT_FALSE(passenger.javaSeat->first);
    tracker.SetVehicle(22, 0);
    EXPECT_TRUE(tracker.Find(2, passenger)) << "dismount clears the passenger seat";
    EXPECT_FALSE(passenger.javaSeat);
    EXPECT_FALSE(passenger.vehicleUid);

    entity::Entity mount;
    EXPECT_TRUE(tracker.Find(1, mount)) << "missing boat";
    const std::array<bool, 2> paddles{true, false};
    EXPECT_TRUE(tracker.PredictJavaVehicle(mount, {1, 2, 3}, {0, 0, 1}, 10, 0, false, paddles))
        << "driver prediction rejected";
    entity::Entity predicted;
    EXPECT_TRUE(tracker.Find(1, predicted)) << "predicted hull and paddle state must be visible immediately";
    EXPECT_EQ(predicted.pos, glm::dvec3(1, 2, 3));
    EXPECT_EQ(predicted.yaw, 10);
    EXPECT_EQ(predicted.props.at("java_left_paddle"), 1);
    EXPECT_EQ(predicted.props.at("java_right_paddle"), 0);

    tracker.TickInterpolation();
    EXPECT_TRUE(tracker.Find(1, predicted)) << "only active paddles progress";
    EXPECT_EQ(predicted.javaRowing[0], 0.3926991f);
    EXPECT_EQ(predicted.javaRowing[1], 0);
    tracker.SetProperty(1, "java_left_paddle", 0);
    tracker.TickInterpolation();
    EXPECT_TRUE(tracker.Find(1, predicted)) << "inactive paddles reset";
    EXPECT_EQ(predicted.javaRowing[0], 0);

    tracker.CorrectJavaVehicle(1, {4, 5, 6}, 20, 0);
    EXPECT_FALSE(tracker.PredictJavaVehicle(predicted, {}, {}, 0, 0, false))
        << "stale prediction after correction";
    entity::Entity corrected;
    EXPECT_TRUE(tracker.Find(1, corrected)) << "vehicle correction must skip ordinary interpolation";
    EXPECT_EQ(corrected.pos, glm::dvec3(4, 5, 6));
    EXPECT_EQ(corrected.prevPos, corrected.pos);
    EXPECT_EQ(corrected.yaw, 20);

    tracker.RemoveRuntime(1);
    tracker.AddEntity(1, 21, "minecraft:boat", {}, 0, 0, 0, 0, 1, 0, 0, 0, true);
    EXPECT_FALSE(tracker.PredictJavaVehicle(mount, {}, {}, 0, 0, false))
        << "stale prediction after runtime ID reuse";
}

TEST(EntityRender, LocalProperties) {
    entity::EntityTracker tracker;
    entity::Entity local;
    tracker.SetSelf(42, "first");
    tracker.SetProperty(42, "test:word", 16777215);
    tracker.SetPropertyText(42, "test:mode", "green");
    tracker.SetProperty(43, "test:word", 0);
    tracker.CopyLocalPresentation(local);
    EXPECT_TRUE(local.props.contains("test:word"))
        << "local properties should survive without a tracked actor";
    EXPECT_EQ(local.props.find("test:word")->second, 16777215);
    EXPECT_TRUE(local.propText.contains("test:mode"));
    EXPECT_EQ(local.propText.find("test:mode")->second, "green");
    tracker.SetSelf(44, "second");
    tracker.CopyLocalPresentation(local);
    EXPECT_FALSE(local.props.contains("test:word")) << "properties should not transfer to a different player";
    EXPECT_FALSE(local.propText.contains("test:mode"));
    tracker.SetProperty(44, "test:word", 1);
    tracker.Clear();
    tracker.CopyLocalPresentation(local);
    EXPECT_FALSE(local.props.contains("test:word")) << "world clear should discard the local properties";
}

TEST(EntityRender, BlockEntityDraws) {
    using entity::BlockEntityDraw;
    using entity::BlockEntityModel;
    auto& palette = BlockPalette::Instance();
    const auto block = [&](const std::string& name, StateList states = {}) {
        return palette.Registry().Intern(name, std::move(states));
    };
    const auto put = [](BlockEntityStore& store, int x, const char* text) {
        json::Value nbt;
        std::string error;
        EXPECT_TRUE(json::Value::Parse(text, nbt, error)) << "invalid block entity fixture";
        store.Set(x, 60, 0, nbt);
    };
    glm::dvec3 camera(0.5, 60.5, 0.5);
    const auto draw = [&](const BlockEntityStore& store, const std::vector<SpecialBlock>& blocks) {
        std::vector<BlockEntityDraw> draws;
        entity::BuildBlockEntityDraws(blocks, store, palette, physics::bedrockShulkerLid, 0.5f, camera,
                                      draws);
        return draws;
    };
    const StateList south{{"minecraft:cardinal_direction", std::string("south")}};

    for (const auto& [name, single, doubled] :
         {std::tuple{"minecraft:chest", BlockEntityModel::Chest, BlockEntityModel::DoubleChest},
          std::tuple{"minecraft:trapped_chest", BlockEntityModel::TrappedChest,
                     BlockEntityModel::DoubleTrappedChest},
          std::tuple{"minecraft:waxed_weathered_copper_chest", BlockEntityModel::WeatheredCopperChest,
                     BlockEntityModel::DoubleWeatheredCopperChest}}) {
        const auto id = block(name, south);
        const std::vector<SpecialBlock> pair{{0, 60, 0, id}, {1, 60, 0, id}};
        BlockEntityStore store;
        const auto apart = draw(store, pair);
        ASSERT_EQ(apart.size(), 2) << "adjacent chests stay single until the server pairs them";
        EXPECT_EQ(apart[0].model, single);
        EXPECT_EQ(apart[1].model, single);
        put(store, 1, R"({"id":"Chest","pairx":0,"pairz":0})");
        const auto joined = draw(store, pair);
        ASSERT_EQ(joined.size(), 1) << "one half draws a paired chest";
        EXPECT_EQ(joined[0].model, doubled);
        EXPECT_EQ(joined[0].origin.x, 0);
    }

    BlockEntityStore store;
    const auto skull = block("minecraft:skeleton_skull"), sign = block("minecraft:oak_hanging_sign"),
               banner = block("minecraft:standing_banner"),
               statue = block("minecraft:waxed_oxidized_copper_golem_statue", south);
    const auto blank = draw(store, {{0, 60, 0, sign},
                                    {1, 60, 0, block("minecraft:standing_sign")},
                                    {2, 60, 0, block("minecraft:darkoak_wall_sign")},
                                    {3, 60, 0, block("minecraft:cherry_standing_sign")}});
    ASSERT_EQ(blank.size(), 4) << "a sign without text still has a board";
    EXPECT_EQ(blank[0].signTexture, "textures/entity/oak_hanging_sign");
    EXPECT_EQ(blank[1].signTexture, "textures/entity/sign");
    EXPECT_EQ(blank[2].signTexture, "textures/entity/sign_darkoak");
    EXPECT_EQ(blank[3].signTexture, "textures/entity/cherry_sign");
    put(store, 0, R"({"id":"Sign","FrontText":{"Text":"front"},"BackText":{"Text":"back"}})");
    put(store, 1, R"({"id":"Skull","SkullType":5})");
    put(store, 2,
        R"({"id":"Banner","Base":1,"Patterns":[{"Pattern":"bs","Color":3},{"Pattern":"?","Color":4}]})");
    const auto draws =
        draw(store, {{0, 60, 0, sign}, {1, 60, 0, skull}, {2, 60, 0, banner}, {3, 60, 0, statue}});
    ASSERT_EQ(draws.size(), 4) << "hanging sign text";
    EXPECT_EQ(draws[0].kind, BlockEntityDraw::Kind::Sign);
    EXPECT_TRUE(draws[0].hanging);
    EXPECT_EQ(draws[0].front, "front");
    EXPECT_EQ(draws[0].back, "back");
    EXPECT_EQ(draws[1].model, BlockEntityModel::DragonHead) << "the server's skull type wins over the block";
    EXPECT_EQ(draws[2].model, BlockEntityModel::StandingBanner) << "banner base and known patterns";
    EXPECT_EQ(draws[2].color, 14);
    ASSERT_EQ(draws[2].patterns.size(), 1);
    EXPECT_EQ(draws[2].patterns[0],
              (std::pair{std::string("textures/entity/banner/banner_stripe_bottom"), 12}));
    EXPECT_EQ(draws[3].model, BlockEntityModel::OxidizedCopperGolem) << "waxed statues keep their oxidation";

    camera.z = 32.5;
    const auto readable = draw(store, {{0, 60, 0, sign}});
    ASSERT_EQ(readable.size(), 1);
    EXPECT_EQ(readable[0].front, "front");
    EXPECT_EQ(readable[0].back, "back");
    camera.z = 33.5;
    const auto unreadable = draw(store, {{0, 60, 0, sign}});
    ASSERT_EQ(unreadable.size(), 1);
    EXPECT_TRUE(unreadable[0].front.empty());
    EXPECT_TRUE(unreadable[0].back.empty());
    camera.z = 65.5;
    const auto distant = draw(store, {{0, 60, 0, sign}, {1, 60, 0, skull}});
    ASSERT_EQ(distant.size(), 1) << "only the sign board remains beyond the model range";
    EXPECT_EQ(distant[0].kind, BlockEntityDraw::Kind::Sign);
    EXPECT_EQ(distant[0].signTexture, "textures/entity/oak_hanging_sign");
    camera.z = 64.5;
    EXPECT_EQ(draw(store, {{0, 60, 0, statue}}).size(), 1) << "models are drawn up to 64 blocks away";
    camera.z = 0.5;

    put(store, 4, R"({"id":"ShulkerBox","facing":4})");
    store.SetLidOpen(4, 60, 0, true);
    store.TickLid({4, 60, 0}, 1.0f);
    const auto boxes =
        draw(store, {{4, 60, 0, block("minecraft:light_gray_shulker_box")},
                     {5, 60, 0, block("minecraft:undyed_shulker_box")},
                     {6, 60, 0, block("minecraft:black_shulker_box", {{"facing_direction", 3}})}});
    ASSERT_EQ(boxes.size(), 3);
    EXPECT_EQ(boxes[0].model, BlockEntityModel::ShulkerBox);
    EXPECT_EQ(boxes[0].face, 4) << "a Bedrock shulker box takes its direction from the block entity";
    EXPECT_EQ(boxes[0].color, 8);
    EXPECT_EQ(boxes[0].lid, 0.875f) << "a Bedrock lid slows down between two ticks";
    EXPECT_EQ(boxes[1].face, 1) << "a shulker box without data points up";
    EXPECT_EQ(boxes[1].color, -1);
    EXPECT_EQ(boxes[1].lid, 0);
    EXPECT_EQ(boxes[2].face, 3) << "a Java shulker box takes its direction from the block";
    EXPECT_EQ(boxes[2].color, 15);
}

TEST(EntityRender, PersonaFace) {
    entity::PersonaAnimation animation;
    entity::PersonaFace face;
    EXPECT_EQ(animation.Offset(face, 42, 1), 0) << "static Persona face uses the first frame";
    face.frames = 4;
    EXPECT_EQ(animation.Offset(face, 42, 0.5f), 0.75f)
        << "Persona face advances seven frames per second and wraps vertically";
    EXPECT_EQ(animation.Offset(face, 42, 0.6f), 0);
    face.frames = 2;
    face.blinking = true;
    EXPECT_EQ(animation.Offset(face, 42, 1), 0)
        << "blinking uses the lower half briefly instead of cycling continuously";
    EXPECT_EQ(animation.Offset(face, 42, 41), 0.5f);
    EXPECT_EQ(animation.Offset(face, 42, 41.25f), 0);
}

TEST(EntityRender, HurtColor) {
    entity::EntityRenderer::FrameIn frame;
    constexpr float layerColor[4] = {0.5f, 0.25f, 0.125f, 0.6f};
    EXPECT_EQ(frame.HurtColor(0.5f, layerColor), layerColor)
        << "Java keeps the layer color and uncolored first-person arms";
    EXPECT_FALSE(entity::ArmHurtColor(false, true, true));
    frame.bedrockAnimations = true;
    const auto* hurt = frame.HurtColor(0.5f, layerColor);
    EXPECT_TRUE(hurt) << "Bedrock uses a constant native hurt color for the body and arms";
    EXPECT_EQ(hurt[0], 1.0f);
    EXPECT_EQ(hurt[1], 0.0f);
    EXPECT_EQ(hurt[2], 0.0f);
    EXPECT_EQ(hurt[3], 0.25f);
    EXPECT_EQ(frame.HurtColor(0.001f, layerColor), hurt);
    EXPECT_EQ(entity::ArmHurtColor(true, true, true), hurt);
    EXPECT_FALSE(frame.HurtColor(0.0f, layerColor)) << "the hurt overlay ends with the damage timer";
    EXPECT_FALSE(entity::ArmHurtColor(true, true, false));
    frame.damageTint = false;
    EXPECT_FALSE(frame.HurtColor(1.0f, layerColor))
        << "disabling hurt tint also suppresses Bedrock arm color";
    EXPECT_FALSE(entity::ArmHurtColor(true, false, true));
}

TEST(EntityRender, PackAnimationsAreOptIn) {
    EXPECT_TRUE(anim::ClassicFirstPerson(false)) << "Bedrock defaults to Java-style animations";
    EXPECT_TRUE(anim::ClassicThirdPerson(false));
    EXPECT_FALSE(anim::ClassicFirstPerson(true)) << "Bedrock pack animations are opt-in";
    EXPECT_FALSE(anim::ClassicThirdPerson(true));
    anim::gThirdPersonStyle.store(1);
    EXPECT_TRUE(anim::ClassicThirdPerson(true)) << "a plugin can explicitly select classic animations";
    anim::gThirdPersonStyle.store(0);
}

TEST(EntityRender, LegacyAndInheritedGeometry) {
    attachable::GeometryLibrary geometries;
    geometries.Load(R"({"format_version":"1.12.0","minecraft:geometry":[
      {"description":{"identifier":"geometry.test:rig","texture_width":64,"texture_height":32},"bones":[{"name":"head"},{"name":"hat"}]},
      {"description":{"identifier":"geometry.test.child:geometry.test:rig"},"bones":[{"name":"eye","parent":"head"}]}]})");
    const auto* modern = geometries.Find("geometry.test:rig");
    ASSERT_TRUE(modern) << "modern independent hat inherited head";
    ASSERT_EQ(modern->bones.size(), 2);
    EXPECT_EQ(modern->bones[1].parent, -1);
    const auto* child = geometries.Find("geometry.test.child:geometry.test:rig");
    ASSERT_TRUE(child) << "inherited atlas dimensions lost";
    EXPECT_EQ(child->textureHeight, 32);
    EXPECT_EQ(child->bones.size(), 3);
    geometries.Load(
        R"({"format_version":"1.8.0","geometry.test.legacy":{"bones":[{"name":"head"},{"name":"hat"}]}})");
    const auto* legacy = geometries.Find("geometry.test.legacy");
    ASSERT_TRUE(legacy) << "legacy implicit hat binding lost";
    EXPECT_EQ(legacy->bones[1].parent, 0);
}

TEST(EntityRender, SkinnedSpriteHasDepth) {
    Texture sprite;
    sprite.width = 3;
    sprite.height = 1;
    sprite.pixels = {255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0};
    const auto mesh = attachable::ExtrudeSprite(sprite, 0, 0, 3, 1, 3, 1, 0.5f);
    EXPECT_EQ(mesh.size(), 10) << "sprite emitted transparent pixels or shared interior walls";
    bool front = false, back = false;
    for (const auto& q : mesh) {
        front |= q.n.z > 0;
        back |= q.n.z < 0;
        for (const auto& p : q.p)
            EXPECT_EQ(std::abs(p.z), 0.25f) << "orb lost its depth";
    }
    EXPECT_TRUE(front) << "orb is one-sided";
    EXPECT_TRUE(back);
}

TEST(EntityRender, SkeletonAimsItsBow) {
    entity::EntityTracker tracker;
    tracker.AddEntity(7, 9, "minecraft:skeleton", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.SetHeld(7, "minecraft:bow");
    tracker.SetTarget(7, -9007199254740993ll);
    tracker.SetFlagsExtended(7, (1ull << 60) | entity::flag::FacingTargetToRangeAttack);
    entity::Entity actor;
    EXPECT_TRUE(tracker.Find(7, actor)) << "missing skeleton";
    entity::QueryContext context;
    context.e = &actor;
    const auto query = [&](const char* name) {
        molang::Value out;
        EXPECT_TRUE(entity::EvalEntityQuery(context, name, {}, out)) << "unknown skeleton query";
        return out.Truthy();
    };
    EXPECT_TRUE(query("has_target")) << "bow state discarded";
    EXPECT_TRUE(query("facing_target_to_range_attack"));
    EXPECT_TRUE(actor.AimingBow());
    EXPECT_FALSE(query("is_charging")) << "ranged aim confused with charge attack";
    tracker.SetFlagsExtended(7, 0);
    tracker.SetFlags(7, entity::flag::Charging);
    tracker.Find(7, actor);
    EXPECT_FALSE(query("facing_target_to_range_attack")) << "attack transitions remained latched";
    EXPECT_TRUE(query("is_charging"));
    tracker.SetTarget(7, -1);
    tracker.Find(7, actor);
    EXPECT_FALSE(query("has_target")) << "invalid target still activates bow controller";
}

TEST(EntityRender, ProjectilesFaceForward) {
    entity::Entity actor;
    entity::QueryContext context;
    context.e = &actor;
    const auto query = [&](const char* name) {
        molang::Value out;
        EXPECT_TRUE(entity::EvalEntityQuery(context, name, {}, out)) << "unknown skeleton query";
        return out.Truthy();
    };

    // With the regular entity Z reflection, the arrow tip (-Z) and trident
    // prongs (+Y) must both lead their tails for ascending and descending shots.
    for (const bool java : {false, true}) {
        context.java = java;
        actor.type = "minecraft:arrow";
        for (const float pitch : {-30.f, 0.f, 30.f}) {
            context.pitch = pitch;
            molang::Value target;
            ASSERT_TRUE(entity::EvalEntityQuery(context, "target_x_rotation", {}, target));
            const auto mirror = glm::scale(glm::mat4(1), glm::vec3(1, 1, -1));
            const auto arrow = entity::motion::OrientModel(mirror, actor.type, pitch, 1, java);
            const auto body = attachable::EulerZYX({-static_cast<float>(target.n), 0, 0});
            const glm::vec4 expected(0, -std::sin(glm::radians(pitch)), std::cos(glm::radians(pitch)), 0);
            EXPECT_LT(glm::length(arrow * body * glm::vec4(0, 0, -1, 0) - expected), 1e-5f);
            if (!java) {
                const auto trident =
                    entity::motion::OrientModel(mirror, "minecraft:thrown_trident", pitch, 1, false);
                EXPECT_LT(glm::length(trident * glm::vec4(0, 1, 0, 0) - expected), 1e-5f);
            }
        }
    }
    context.java = false;
    actor.type = "minecraft:arrow";
    actor.arrowShakeTicks = 7;
    EXPECT_TRUE(query("shake_time")) << "Bedrock arrow animation lost its hit event";
    context.classic = true;
    EXPECT_FALSE(query("shake_time")) << "classic shake was applied twice";
    context = {};
    context.e = &actor;
}

TEST(EntityRender, RemotePlayersDrawBows) {
    entity::EntityTracker tracker;

    tracker.AddPlayer(8, 10, "uuid", "Giant", {}, 0, 0, 0, 0, "");
    entity::Entity remoteBow;
    remoteBow.isPlayer = true;
    remoteBow.mainHand = "minecraft:bow";
    remoteBow.flags = entity::flag::UsingItem;
    EXPECT_TRUE(remoteBow.AimingBow()) << "Bedrock player bow use must not require a mob ranged attack flag";
    remoteBow.flags = 0;
    EXPECT_FALSE(remoteBow.AimingBow()) << "releasing the bow clears the remote player pose";
    remoteBow.flags = entity::flag::UsingItem;
    remoteBow.mainHand = "minecraft:diamond_sword";
    EXPECT_FALSE(remoteBow.AimingBow()) << "sword use must not activate the bow pose";
}

TEST(EntityRender, LocalActorStateReachesQueries) {
    entity::QueryContext context;
    const auto query = [&](const char* name) {
        molang::Value out;
        EXPECT_TRUE(entity::EvalEntityQuery(context, name, {}, out)) << "unknown skeleton query";
        return out.Truthy();
    };
    entity::Entity self;
    self.isSelf = self.isPlayer = true;
    self.flags = entity::flag::Sneaking;
    self.flagsExtended = entity::flag::LayingDown.bit;
    self.SetFlag(entity::flag::Blocking);
    EXPECT_TRUE(self.Has(entity::flag::Blocking))
        << "blocking must set the extended word without setting the lower saddle bit";
    EXPECT_TRUE(self.Has(entity::flag::LayingDown));
    EXPECT_EQ(self.flags, entity::flag::Sneaking);
    EXPECT_FALSE(self.Has(entity::flag::Saddled));
    self.SetFlag(entity::flag::UsingItem);
    EXPECT_TRUE(self.Has(entity::flag::UsingItem))
        << "setting a lower-word flag must preserve the extended word";
    EXPECT_TRUE(self.Has(entity::flag::Sneaking));
    EXPECT_EQ(self.flagsExtended, (entity::flag::LayingDown.bit | entity::flag::Blocking.bit));
    self.flags = self.flagsExtended = 0;
    context.e = &self;
    EXPECT_FALSE(query("is_spectator")) << "normal local player has the wrong render state";
    EXPECT_FALSE(query("is_sleeping"));
    self.flags = entity::flag::Invisible | entity::flag::Gliding | entity::flag::Sneaking;
    self.sleeping = true;
    EXPECT_TRUE(query("is_invisible")) << "local actor state did not reach animation queries";
    EXPECT_TRUE(query("is_gliding"));
    EXPECT_TRUE(query("is_sneaking"));
    EXPECT_TRUE(query("is_sleeping"));
    EXPECT_FALSE(query("is_spectator")) << "ordinary invisibility selected the spectator model";
    self.spectator = true;
    EXPECT_TRUE(query("is_spectator")) << "an invisible spectator did not select the spectator model";
    EXPECT_TRUE(query("is_invisible"));
    self.spectator = self.sleeping = false;
    self.flags = 0;
    EXPECT_FALSE(query("is_spectator")) << "local render state stayed active after it was cleared";
    EXPECT_FALSE(query("is_sleeping"));
    EXPECT_FALSE(query("is_invisible"));
    EXPECT_FALSE(query("is_gliding"));
    EXPECT_FALSE(query("is_sneaking"));
}

TEST(EntityRender, PlayerBodyPitch) {
    using entity::java::PlayerBodyPitch;
    EXPECT_EQ(PlayerBodyPitch(false, 0.0f, 15.0f), 0.0f) << "standing player was tilted";
    EXPECT_EQ(PlayerBodyPitch(false, 0.25f, 0.0f), -22.5f) << "glide tilt did not ease in";
    EXPECT_EQ(PlayerBodyPitch(false, 0.5f, 0.0f), -90.0f) << "level glide did not become horizontal";
    EXPECT_EQ(PlayerBodyPitch(false, 2.0f, 15.0f), -105.0f)
        << "glide tilt did not follow pitch or cap its easing";
    EXPECT_EQ(PlayerBodyPitch(true, 0.0f, 15.0f), -90.0f) << "sleeping player was upright";
}

TEST(EntityRender, MetadataScale) {
    entity::EntityTracker tracker;
    tracker.AddEntity(7, 9, "minecraft:skeleton", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    entity::Entity actor;
    entity::QueryContext context;

    tracker.AddPlayer(8, 10, "uuid", "Giant", {}, 0, 0, 0, 0, "");

    using entity::java::PlayerBodyPitch;

    context.e = &actor;
    tracker.SetScale(8, 2.0f);
    entity::Entity giant;
    EXPECT_TRUE(tracker.Find(8, giant)) << "missing scaled player";
    EXPECT_EQ(entity::ModelScale(giant, 0.9375f), 1.875f) << "player model ignores the metadata scale";
    EXPECT_EQ(entity::PlayerBox(giant).second, 3.6f) << "player name tag height ignores the metadata scale";
    tracker.SetScale(7, 0.5f);
    tracker.Find(7, actor);
    EXPECT_EQ(entity::ModelScale(actor, 0.0f), 0.5f) << "mob model ignores the metadata scale";
    tracker.SetScale(7, 0.0f);
    tracker.Find(7, actor);
    EXPECT_EQ(entity::ModelScale(actor, 1.0f), 1.0f) << "zero scale collapsed the model matrix";
}

TEST(EntityRender, CushionsHaveNoDeathAnimation) {
    entity::EntityTracker tracker;
    entity::Entity actor;

    tracker.AddEntity(15, 16, "minecraft:cushion", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.Die(15);
    EXPECT_TRUE(tracker.Find(15, actor)) << "cushion started a mob death animation";
    EXPECT_FALSE(actor.dying);
    tracker.SetHealth(15, 0.0f);
    EXPECT_TRUE(tracker.Find(15, actor)) << "zero health started a cushion death animation";
    EXPECT_EQ(actor.health, 0.0f);
    EXPECT_FALSE(actor.dying);
    tracker.Remove(16);
    EXPECT_FALSE(tracker.Find(15, actor)) << "broken cushion was retained for a death poof";
}

TEST(EntityRender, CorpsesStayUntilTheirAnimationEnds) {
    entity::EntityTracker tracker;
    entity::Entity actor;

    using entity::java::PlayerBodyPitch;

    tracker.AddEntity(11, 12, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.Remove(12);
    EXPECT_FALSE(tracker.Find(11, actor)) << "living entity outlived its removal";
    tracker.AddEntity(11, 12, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.Die(11);
    tracker.Remove(12);
    EXPECT_TRUE(tracker.Find(11, actor)) << "dying entity vanished before its death animation";
    EXPECT_TRUE(actor.dying);
    EXPECT_FALSE(tracker.FindUnique(12, actor)) << "removed corpse still resolves by unique id";
    tracker.SetHealth(11, 20.0f);
    tracker.Find(11, actor);
    EXPECT_TRUE(actor.dying) << "removed corpse stood back up";
    tracker.AddEntity(13, 14, "minecraft:cow", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.SetHealth(13, 0.0f);
    tracker.AddEntity(13, 14, "minecraft:cow", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.Find(13, actor);
    EXPECT_FALSE(actor.dying) << "respawned entity kept its death pose";
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    const auto alive = tracker.Snapshot();
    EXPECT_TRUE(std::ranges::none_of(alive, [](const entity::Entity& e) {
        return e.runtimeId == 11;
    })) << "corpse was never removed";
    EXPECT_TRUE(std::ranges::any_of(alive, [](const entity::Entity& e) {
        return e.runtimeId == 13;
    })) << "respawned entity was removed with the corpses";
}

TEST(EntityRender, DecoratedPotsTurnAndShowTheirSherds) {
    using entity::BlockEntityDraw;

    auto& palette = BlockPalette::Instance();
    const auto parse = [](const char* text) {
        json::Value nbt;
        std::string error;
        EXPECT_TRUE(json::Value::Parse(text, nbt, error)) << "invalid pot fixture";
        return nbt;
    };
    BlockEntityStore store;
    store.Set(0, 60, 0, parse(R"({"id":"DecoratedPot","sherds":["a","b","c","d"]})"));
    store.Set(1, 60, 0,
              parse(R"({"id":"minecraft:decorated_pot","sherds":["north","west","east","south"]})"));

    std::vector<SpecialBlock> pots;
    for (const int32_t direction : {0, 1, 2, 3})
        pots.push_back({direction, 60, 0,
                        palette.Registry().Intern("minecraft:decorated_pot", {{"direction", direction}})});
    std::vector<BlockEntityDraw> draws;
    entity::BuildBlockEntityDraws(pots, store, palette, {}, 1.0f, {0, 60, 0}, draws);
    ASSERT_EQ(draws.size(), 4);
    const float yaws[] = {-90.0f, 180.0f, 90.0f, 0.0f};
    for (size_t i = 0; i < draws.size(); ++i) {
        EXPECT_EQ(draws[i].kind, BlockEntityDraw::Kind::DecoratedPot);
        EXPECT_EQ(draws[i].yaw, yaws[i]) << "direction " << i;
    }
    EXPECT_EQ(draws[0].sherds, (std::array<std::string, 4>{"a", "b", "c", "d"}));
    EXPECT_EQ(draws[1].sherds, (std::array<std::string, 4>{"west", "south", "north", "east"}));

    entity::BlockEntityPieces pieces;
    entity::BlockEntityScene scene;
    scene.bedrockStyle = true;
    const auto batches = entity::BuildBlockEntityBatches({draws[3]}, scene, pieces);
    ASSERT_TRUE(batches.models.contains("textures/blocks/decorated_pot_base"));
    ASSERT_TRUE(batches.models.contains("textures/blocks/decorated_pot_side"));
    EXPECT_EQ(batches.models.at("textures/blocks/decorated_pot_base").vertices.size(), size_t{14 * 4});
    EXPECT_EQ(batches.models.at("textures/blocks/decorated_pot_side").vertices.size(), size_t{4 * 4});
}

TEST(EntityRender, PistonArmsAndTheBlocksTheyMove) {
    using entity::BlockEntityDraw;
    using entity::BlockEntityModel;
    auto& palette = BlockPalette::Instance();
    const StateList south{{"facing_direction", int32_t{2}}};
    const auto piston = palette.Registry().Intern("minecraft:piston", south);
    const auto sticky = palette.Registry().Intern("minecraft:sticky_piston", south);
    const auto head = palette.Registry().Intern("minecraft:piston_arm_collision", south);
    const auto moving = palette.Registry().Intern("minecraft:moving_block");
    palette.Registry().AddGameStates("minecraft:stone", {});
    const auto put = [](BlockEntityStore& store, int z, const char* text) {
        json::Value nbt;
        std::string error;
        EXPECT_TRUE(json::Value::Parse(text, nbt, error)) << error;
        store.Set(0, 60, z, nbt);
    };
    const auto draw = [&](const BlockEntityStore& store, const std::vector<SpecialBlock>& blocks) {
        std::vector<BlockEntityDraw> draws;
        entity::BuildBlockEntityDraws(blocks, store, palette, {}, 1.0f, {0, 60, 0}, draws);
        return draws;
    };

    BlockEntityStore store;
    auto draws = draw(store, {{0, 60, 0, piston}, {5, 60, 0, sticky}});
    ASSERT_EQ(draws.size(), 2);
    EXPECT_EQ(draws[0].model, BlockEntityModel::PistonArm);
    EXPECT_EQ(draws[1].model, BlockEntityModel::StickyPistonArm);
    EXPECT_EQ(draws[0].lid, 0.0f);
    EXPECT_EQ(entity::BlockEntityCentre(draws[0]), glm::dvec3(0.5, 60.5, 0.875)) << "2 is south";
    draws = draw(store, {{0, 60, 1, head}, {0, 60, 0, piston}});
    ASSERT_EQ(draws.size(), 1) << "the piston draws its head";
    EXPECT_EQ(draws[0].lid, 1.0f) << "a server without data shows the head";

    put(store, 0, R"({"id":"PistonArm","State":0,"Progress":0.0,"LastProgress":0.0})");
    put(store, 0, R"({"id":"PistonArm","State":1,"Progress":0.0,"LastProgress":0.0})");
    put(store, 2, R"({"id":"MovingBlock","expanding":1,"pistonPosX":0,"pistonPosY":60,"pistonPosZ":0,
                      "movingBlock":{"name":"minecraft:stone","states":{}}})");
    const std::vector<SpecialBlock> pushing{{0, 60, 2, moving}, {0, 60, 0, piston}};
    for (const float way : {0.0f, 0.5f, 1.0f, 1.0f}) {
        draws = draw(store, pushing);
        ASSERT_EQ(draws.size(), 2);
        EXPECT_EQ(draws[0].lid, way);
        EXPECT_EQ(draws[1].kind, BlockEntityDraw::Kind::MovingBlock);
        EXPECT_EQ(palette.Registry().Name(draws[1].block), "minecraft:stone");
        EXPECT_EQ(draws[1].origin, glm::dvec3(0, 60, 1 + way)) << "the block comes from the cell before";
        store.TickPistons();
    }
    put(store, 0, R"({"id":"PistonArm","State":3,"Progress":1.0,"LastProgress":1.0})");
    store.TickPistons();
    EXPECT_EQ(draw(store, {{0, 60, 0, piston}})[0].lid, 0.5f);
    store.RemoveChunk(0, 0);
    EXPECT_FALSE(store.PistonArm(0, 60, 0, 1.0f));
}

TEST(EntityRender, BedsAndNamedChests) {
    using entity::java::PlayerBodyPitch;

    auto& palette = BlockPalette::Instance();
    const StateList footStates = {{"direction", int32_t{0}}, {"head_piece_bit", false}};
    auto headStates = footStates;
    headStates[1].second = true;
    const auto makeBed = [&](const auto& states) {
        return palette.Registry().Intern("minecraft:bed", states);
    };
    const auto foot = makeBed(footStates), head = makeBed(headStates);
    BlockEntityStore store;
    json::Value nbt;
    std::string error;
    EXPECT_TRUE(json::Value::Parse("{\"id\":\"Bed\",\"color\":3}", nbt, error)) << "invalid bed fixture";
    store.Set(0, 61, 1, nbt);
    EXPECT_TRUE(json::Value::Parse(R"({"id":"Chest","CustomName":"§a§r§b§rShop"})", nbt, error))
        << "invalid named chest fixture";
    store.Set(1, 61, 1, nbt);
    BlockEntity chest;
    EXPECT_TRUE(store.Get(1, 61, 1, chest)) << "chest title formatting was lost";
    EXPECT_EQ(chest.customName, "§a§r§b§rShop");
    EXPECT_TRUE(json::Value::Parse(R"({"id":"Chest"})", nbt, error)) << "invalid unnamed chest fixture";
    store.Set(1, 61, 1, nbt);
    EXPECT_TRUE(store.Get(1, 61, 1, chest)) << "replacement chest kept a stale name";
    EXPECT_TRUE(chest.customName.empty());
    std::vector<SpecialBlock> specials = {{0, 61, 0, foot}, {0, 61, 1, head}, {0, 71, 1, foot}};
    std::vector<entity::BlockEntityDraw> draws;
    entity::BuildBlockEntityDraws(specials, store, palette, {}, 1.0f, {0, 61, 0}, draws);
    ASSERT_EQ(draws.size(), 2) << "bed halves duplicated or different beds collided";
    EXPECT_EQ(draws.front().color, 3) << "bed head colour was lost";
}
