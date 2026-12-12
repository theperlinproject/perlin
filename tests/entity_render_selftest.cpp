#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/entity/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "client/systems/entity/BlockEntityView.hpp"
#include "world/level/block/BlockPalette.hpp"
#include <algorithm>
#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include <cstdlib>
#include <iostream>
#include <thread>
using namespace perlin;
static void Check(bool ok, const char* why) {
    if (!ok) {
        std::cerr << why << '\n';
        std::exit(1);
    }
}

static void TestJavaParticles() {
    using namespace particle;
    using java::ParticleSprite;
    const auto pixels = JavaParticlePixels();
    Check(pixels.size() == javaSheetWidth * javaSheetHeight * 4, "Java particle sheet dimensions");
    for (int row = 1; row < 8; ++row) {
        size_t visible = 0;
        for (int y = row * 32; y < (row + 1) * 32; ++y) {
            for (int x = 0; x < 32; ++x)
                visible += pixels[4 * (y * javaSheetWidth + x) + 3] != 0;
        }

        Check(visible > 0 && visible < 1024, "particle mask has detail and transparency");
    }

    java::ParticleBurst burst;
    burst.sprite = ParticleSprite::Shriek;
    burst.delay = 2;
    ParticleSystem particles;
    WorldAccess world;
    std::vector<Quad> quads;
    Check(particles.SpawnJavaBurst(burst, 0, {}, 1) == 1, "spawn delayed shriek");
    particles.Tick(world, {});
    particles.Collect(0.5f, world, quads);
    Check(quads.empty(), "hidden during shriek delay");
    particles.Tick(world, {});
    particles.Tick(world, {});
    particles.Collect(1, world, quads);
    Check(quads.size() == 2 && quads[0].shriekFace == 1 && quads[1].shriekFace == -1 &&
              quads[0].terrainTile == javaParticleSheet && quads[0].centre.y == 0.1 &&
              quads[0].half == 0.85f * (2.f / 30.f * 0.75f),
          "shriek faces, rise and growth");
    for (int i = 0; i < 30; ++i)
        particles.Tick(world, {});

    Check(!particles.Count(), "shriek expires after delay and lifetime");

    burst = {};
    burst.sprite = ParticleSprite::SonicBoom;
    burst.offset[0] = 1;
    burst.speed = 1;
    particles.SpawnJavaBurst(burst, 0, {}, 1);
    for (int i = 0; i < 8; ++i)
        particles.Tick(world, {});

    quads.clear();
    particles.Collect(0, world, quads);
    Check(quads.size() == 1 && quads[0].centre.x == 0 && quads[0].half == 1.5f &&
              quads[0].u0 == (7 * 32 + 0.5f) / javaSheetWidth,
          "stationary sonic boom advances frames");

    particles.Clear();
    burst.sprite = ParticleSprite::SculkCharge;
    burst.roll = -0.75f;
    particles.SpawnJavaBurst(burst, 0, {}, 1);
    particles.Tick(world, {});
    quads.clear();
    particles.Collect(1, world, quads);
    Check(quads.size() == 1 && quads[0].roll == burst.roll && quads[0].centre.x == 1,
          "charge retains velocity and rotation");

    particles.Clear();
    burst.sprite = ParticleSprite::Sweep;
    particles.SpawnJavaBurst(burst, 0, {}, 1);
    quads.clear();
    particles.Collect(0, world, quads);
    Check(quads.size() == 1 && quads[0].half == 0.5f, "sweep scale");
    for (int i = 0; i < 5; ++i)
        particles.Tick(world, {});

    Check(!particles.Count(), "sweep expires");
    particles.AddJavaCrit(1, {}, 0.6f, 1.8f, true);
    Check(particles.Count() > 0 && particles.Count() <= 16, "critical emitter starts immediately");
    particles.Clear();
    particles.Tick(world, {});
    Check(!particles.Count(), "reset clears pending emissions");
}

static void TestJavaImpulsePrediction() {
    entity::EntityTracker tracker;
    tracker.AddPlayer(2, 22, "uuid", "Remote", {}, 0, 0, 0, 0, "", true);
    tracker.SetJavaKnockbackResistance(2, 0.3123456789);
    entity::Entity target;
    Check(tracker.Find(2, target) && target.javaKnockbackResistance == 0.3123456789,
          "preserve double knockback resistance");
    const glm::dvec3 impulse{0, 0.4, 0.5};
    Check(tracker.PredictJavaImpulse(target, impulse), "predict living target velocity");
    Check(tracker.Find(2, target) && target.vel == impulse, "predicted velocity is visible");

    tracker.SetMotion(2, impulse);
    Check(!tracker.PredictJavaImpulse(target, {}), "server motion wins even when numerically unchanged");
    Check(tracker.Find(2, target), "find target after motion");
    tracker.SetJavaKnockbackResistance(2, 1.5);
    Check(!tracker.PredictJavaImpulse(target, {}), "resistance update invalidates an old hit");
    Check(tracker.Find(2, target) && target.javaKnockbackResistance == 1, "resistance upper limit");

    tracker.RemoveRuntime(2);
    tracker.AddPlayer(2, 23, "other", "Other", {}, 0, 0, 0, 0, "", true);
    Check(!tracker.PredictJavaImpulse(target, {}), "discard impulse after runtime ID reuse");
}

static void TestJavaVehiclePrediction() {
    entity::EntityTracker tracker;
    tracker.AddEntity(1, 21, "minecraft:boat", {}, 0, 0, 0, 0, 1, 0, 0, 0, true);
    tracker.AddPlayer(2, 22, "uuid", "Passenger", {}, 0, 0, 0, 0, "");
    tracker.SetVehicle(22, 21, entity::JavaPassengerSeat{false, true});

    entity::Entity passenger;
    Check(tracker.Find(2, passenger) && passenger.vehicleUid == 21 && passenger.javaSeat &&
              passenger.javaSeat->multiple && !passenger.javaSeat->first,
          "remote player occupies the second boat seat");
    tracker.SetVehicle(22, 0);
    Check(tracker.Find(2, passenger) && !passenger.javaSeat && !passenger.vehicleUid,
          "dismount clears the passenger seat");

    entity::Entity mount;
    Check(tracker.Find(1, mount), "missing boat");
    const std::array<bool, 2> paddles{true, false};
    Check(tracker.PredictJavaVehicle(mount, {1, 2, 3}, {0, 0, 1}, 10, 0, false, paddles),
          "driver prediction rejected");
    entity::Entity predicted;
    Check(tracker.Find(1, predicted) && predicted.pos == glm::dvec3(1, 2, 3) && predicted.yaw == 10 &&
              predicted.props.at("java_left_paddle") == 1 && predicted.props.at("java_right_paddle") == 0,
          "predicted hull and paddle state must be visible immediately");

    tracker.TickInterpolation();
    Check(tracker.Find(1, predicted) && predicted.javaRowing[0] == 0.3926991f && predicted.javaRowing[1] == 0,
          "only active paddles progress");
    tracker.SetProperty(1, "java_left_paddle", 0);
    tracker.TickInterpolation();
    Check(tracker.Find(1, predicted) && predicted.javaRowing[0] == 0, "inactive paddles reset");

    tracker.CorrectJavaVehicle(1, {4, 5, 6}, 20, 0);
    Check(!tracker.PredictJavaVehicle(predicted, {}, {}, 0, 0, false), "stale prediction after correction");
    entity::Entity corrected;
    Check(tracker.Find(1, corrected) && corrected.pos == glm::dvec3(4, 5, 6) &&
              corrected.prevPos == corrected.pos && corrected.yaw == 20,
          "vehicle correction must skip ordinary interpolation");

    tracker.RemoveRuntime(1);
    tracker.AddEntity(1, 21, "minecraft:boat", {}, 0, 0, 0, 0, 1, 0, 0, 0, true);
    Check(!tracker.PredictJavaVehicle(mount, {}, {}, 0, 0, false), "stale prediction after runtime ID reuse");
}

int main() {
    TestJavaParticles();
    TestJavaImpulsePrediction();
    TestJavaVehiclePrediction();

    Check(anim::ClassicFirstPerson(false) && anim::ClassicThirdPerson(false),
          "Bedrock defaults to Java-style animations");
    Check(!anim::ClassicFirstPerson(true) && !anim::ClassicThirdPerson(true),
          "Bedrock pack animations are opt-in");
    anim::gThirdPersonStyle.store(1);
    Check(anim::ClassicThirdPerson(true), "a plugin can explicitly select classic animations");
    anim::gThirdPersonStyle.store(0);
    attachable::GeometryLibrary geometries;
    geometries.Load(R"({"format_version":"1.12.0","minecraft:geometry":[
      {"description":{"identifier":"geometry.test:rig","texture_width":64,"texture_height":32},"bones":[{"name":"head"},{"name":"hat"}]},
      {"description":{"identifier":"geometry.test.child:geometry.test:rig"},"bones":[{"name":"eye","parent":"head"}]}]})");
    const auto* modern = geometries.Find("geometry.test:rig");
    Check(modern && modern->bones.size() == 2 && modern->bones[1].parent == -1,
          "modern independent hat inherited head");
    const auto* child = geometries.Find("geometry.test.child:geometry.test:rig");
    Check(child && child->textureHeight == 32 && child->bones.size() == 3, "inherited atlas dimensions lost");
    geometries.Load(
        R"({"format_version":"1.8.0","geometry.test.legacy":{"bones":[{"name":"head"},{"name":"hat"}]}})");
    const auto* legacy = geometries.Find("geometry.test.legacy");
    Check(legacy && legacy->bones[1].parent == 0, "legacy implicit hat binding lost");
    Texture sprite;
    sprite.width = 3;
    sprite.height = 1;
    sprite.pixels = {255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0};
    const auto mesh = attachable::ExtrudeSprite(sprite, 0, 0, 3, 1, 3, 1, 0.5f);
    Check(mesh.size() == 10, "sprite emitted transparent pixels or shared interior walls");
    bool front = false, back = false;
    for (const auto& q : mesh) {
        front |= q.n.z > 0;
        back |= q.n.z < 0;
        for (const auto& p : q.p)
            Check(std::abs(p.z) == 0.25f, "orb lost its depth");
    }
    Check(front && back, "orb is one-sided");

    entity::EntityTracker tracker;
    tracker.AddEntity(7, 9, "minecraft:skeleton", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.SetHeld(7, "minecraft:bow");
    tracker.SetTarget(7, -9007199254740993ll);
    tracker.SetFlagsExtended(7, (1ull << 60) | entity::flag::FacingTargetToRangeAttack);
    entity::Entity actor;
    Check(tracker.Find(7, actor), "missing skeleton");
    entity::QueryContext context;
    context.e = &actor;
    const auto query = [&](const char* name) {
        molang::Value out;
        Check(entity::EvalEntityQuery(context, name, {}, out), "unknown skeleton query");
        return out.Truthy();
    };
    Check(query("has_target") && query("facing_target_to_range_attack") && actor.AimingBow(),
          "bow state discarded");
    Check(!query("is_charging"), "ranged aim confused with charge attack");
    tracker.SetFlagsExtended(7, 0);
    tracker.SetFlags(7, entity::flag::Charging);
    tracker.Find(7, actor);
    Check(!query("facing_target_to_range_attack") && query("is_charging"),
          "attack transitions remained latched");
    tracker.SetTarget(7, -1);
    tracker.Find(7, actor);
    Check(!query("has_target"), "invalid target still activates bow controller");

    // With the regular entity Z reflection, the arrow tip (-Z) and trident
    // prongs (+Y) must both lead their tails for ascending and descending shots.
    for (const float pitch : {-30.f, 0.f, 30.f}) {
        actor.type = "minecraft:arrow";
        context.pitch = pitch;
        molang::Value target;
        Check(entity::EvalEntityQuery(context, "target_x_rotation", {}, target), "missing arrow pitch");
        const auto mirror = glm::scale(glm::mat4(1), glm::vec3(1, 1, -1));
        const auto arrow = entity::motion::OrientModel(mirror, actor.type, pitch, 1, false);
        const auto body = attachable::EulerZYX({-static_cast<float>(target.n), 0, 0});
        const auto trident = entity::motion::OrientModel(mirror, "minecraft:thrown_trident", pitch, 1, false);
        const glm::vec4 expected(0, -std::sin(glm::radians(pitch)), std::cos(glm::radians(pitch)), 0);
        Check(glm::length(arrow * body * glm::vec4(0, 0, -1, 0) - expected) < 1e-5f, "arrow flew tail first");
        Check(glm::length(trident * glm::vec4(0, 1, 0, 0) - expected) < 1e-5f, "trident flew tail first");
    }
    actor.arrowShakeTicks = 7;
    Check(query("shake_time"), "Bedrock arrow animation lost its hit event");
    context.classic = true;
    Check(!query("shake_time"), "classic shake was applied twice");
    context = {};
    context.e = &actor;

    tracker.AddPlayer(8, 10, "uuid", "Giant", {}, 0, 0, 0, 0, "");
    entity::Entity remoteBow;
    remoteBow.isPlayer = true;
    remoteBow.mainHand = "minecraft:bow";
    remoteBow.flags = entity::flag::UsingItem;
    Check(remoteBow.AimingBow(), "Bedrock player bow use must not require a mob ranged attack flag");
    remoteBow.flags = 0;
    Check(!remoteBow.AimingBow(), "releasing the bow clears the remote player pose");
    remoteBow.flags = entity::flag::UsingItem;
    remoteBow.mainHand = "minecraft:diamond_sword";
    Check(!remoteBow.AimingBow(), "sword use must not activate the bow pose");
    entity::Entity self;
    self.isSelf = self.isPlayer = true;
    context.e = &self;
    Check(!query("is_spectator") && !query("is_sleeping"), "normal local player has the wrong render state");
    self.flags = entity::flag::Invisible | entity::flag::Gliding | entity::flag::Sneaking;
    self.sleeping = true;
    Check(query("is_invisible") && query("is_gliding") && query("is_sneaking") && query("is_sleeping"),
          "local actor state did not reach animation queries");
    Check(!query("is_spectator"), "ordinary invisibility selected the spectator model");
    self.spectator = true;
    Check(query("is_spectator") && query("is_invisible"),
          "an invisible spectator did not select the spectator model");
    self.spectator = self.sleeping = false;
    self.flags = 0;
    Check(!query("is_spectator") && !query("is_sleeping") && !query("is_invisible") && !query("is_gliding") &&
              !query("is_sneaking"),
          "local render state stayed active after it was cleared");

    using entity::java::PlayerBodyPitch;
    Check(PlayerBodyPitch(false, 0.0f, 15.0f) == 0.0f, "standing player was tilted");
    Check(PlayerBodyPitch(false, 0.25f, 0.0f) == -22.5f, "glide tilt did not ease in");
    Check(PlayerBodyPitch(false, 0.5f, 0.0f) == -90.0f, "level glide did not become horizontal");
    Check(PlayerBodyPitch(false, 2.0f, 15.0f) == -105.0f,
          "glide tilt did not follow pitch or cap its easing");
    Check(PlayerBodyPitch(true, 0.0f, 15.0f) == -90.0f, "sleeping player was upright");

    context.e = &actor;
    tracker.SetScale(8, 2.0f);
    entity::Entity giant;
    Check(tracker.Find(8, giant), "missing scaled player");
    Check(entity::ModelScale(giant, 0.9375f) == 1.875f, "player model ignores the metadata scale");
    Check(entity::PlayerBox(giant).second == 3.6f, "player name tag height ignores the metadata scale");
    tracker.SetScale(7, 0.5f);
    tracker.Find(7, actor);
    Check(entity::ModelScale(actor, 0.0f) == 0.5f, "mob model ignores the metadata scale");
    tracker.SetScale(7, 0.0f);
    tracker.Find(7, actor);
    Check(entity::ModelScale(actor, 1.0f) == 1.0f, "zero scale collapsed the model matrix");

    tracker.AddEntity(11, 12, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.Remove(12);
    Check(!tracker.Find(11, actor), "living entity outlived its removal");
    tracker.AddEntity(11, 12, "minecraft:zombie", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.Die(11);
    tracker.Remove(12);
    Check(tracker.Find(11, actor) && actor.dying, "dying entity vanished before its death animation");
    Check(!tracker.FindUnique(12, actor), "removed corpse still resolves by unique id");
    tracker.SetHealth(11, 20.0f);
    tracker.Find(11, actor);
    Check(actor.dying, "removed corpse stood back up");
    tracker.AddEntity(13, 14, "minecraft:cow", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.SetHealth(13, 0.0f);
    tracker.AddEntity(13, 14, "minecraft:cow", {}, 0, 0, 0, 0, 1, 0, 0, 0);
    tracker.Find(13, actor);
    Check(!actor.dying, "respawned entity kept its death pose");
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    const auto alive = tracker.Snapshot();
    Check(std::ranges::none_of(alive,
                               [](const entity::Entity& e) {
                                   return e.runtimeId == 11;
                               }),
          "corpse was never removed");
    Check(std::ranges::any_of(alive,
                              [](const entity::Entity& e) {
                                  return e.runtimeId == 13;
                              }),
          "respawned entity was removed with the corpses");

    auto& palette = BlockPalette::Instance();
    using State = BlockPalette::StateValue;
    const std::vector<std::pair<std::string, State>> footStates = {{"direction", {State::Int, 0, ""}},
                                                                   {"head_piece_bit", {State::Bool, 0, ""}}};
    auto headStates = footStates;
    headStates[1].second.i = 1;
    const auto makeBed = [&](const auto& states) {
        const auto hash = BlockPalette::HashState("minecraft:bed", states);
        palette.LearnState(hash, "minecraft:bed", states);
        return palette.Intern(hash);
    };
    const auto foot = makeBed(footStates), head = makeBed(headStates);
    BlockEntityStore store;
    json::Value nbt;
    std::string error;
    Check(json::Value::Parse("{\"id\":\"Bed\",\"color\":3}", nbt, error), "invalid bed fixture");
    store.Set(0, 61, 1, nbt);
    std::vector<SpecialBlock> specials = {{0, 61, 0, foot}, {0, 61, 1, head}, {0, 317, 1, foot}};
    std::vector<entity::BlockEntityDraw> draws;
    entity::BuildBlockEntityDraws(specials, store, draws);
    Check(draws.size() == 2, "bed halves duplicated or different beds collided");
    Check(draws.front().color == 3, "bed head colour was lost");
    std::cout << "entity render regressions passed\n";
}
