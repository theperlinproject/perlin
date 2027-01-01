#include "client/systems/camera/CameraEffects.hpp"
#include "client/systems/camera/Camera.hpp"
#include "client/systems/renderer/gpu/passes/CameraSpace.hpp"

#include <gtest/gtest.h>
#include <cmath>

namespace {
    using namespace perlin;

    bool Near(float actual, float expected, float epsilon = 0.0002f) {
        return std::isfinite(actual) && std::abs(actual - expected) <= epsilon;
    }
    bool At(glm::vec3 actual, glm::vec3 expected) {
        return Near(actual.x, expected.x) && Near(actual.y, expected.y) && Near(actual.z, expected.z);
    }
    CameraPreset Free(std::string name = "minecraft:free") {
        CameraPreset result;
        result.name = std::move(name);
        result.parent = result.name == "minecraft:free" ? "" : "minecraft:free";
        return result;
    }
    CameraSet SetAt(glm::vec3 position, glm::vec2 rotation = {0, 0}) {
        CameraSet result;
        result.presetIndex = 0;
        result.position = position;
        result.rotation = rotation;
        return result;
    }
    float PictureCorner(const Camera& camera) {
        const glm::vec4 corner = glm::inverse(camera.Projection()) * glm::vec4(1, 1, 0, 1);
        return glm::length(glm::vec3(corner) / corner.w);
    }
    TEST(Camera, KeepsTheWholePictureOutOfAWall) {
        Camera camera;
        camera.aspect = 16.0f / 9.0f;
        for (const float fov : {30.0f, 70.0f, 110.0f}) {
            camera.fov = fov;
            camera.nearPlane = Camera::kNearest;
            EXPECT_GT(camera.RoomForView(), PictureCorner(camera)) << fov;
            // With a render distance of 128 chunks the near plane is at 0.12 blocks.
            for (const float wall : {0.2f, 0.25f, 0.3f, 0.5f}) {
                camera.nearPlane = camera.NearPlaneFor(0.12f, wall);
                EXPECT_GT(wall, PictureCorner(camera)) << fov << " " << wall;
            }
            EXPECT_FLOAT_EQ(camera.NearPlaneFor(0.12f, 0.0f), Camera::kNearest);
            EXPECT_FLOAT_EQ(camera.NearPlaneFor(0.12f, 2.0f), 0.12f);
        }
        camera.fov = 30.0f;
        EXPECT_FLOAT_EQ(camera.RoomForView(), 0.1f);
        camera.fov = 140.0f;
        EXPECT_LT(camera.RoomForView(), 0.18f);
    }
    TEST(CameraEffects, PresetsAndPersistence) {
        double clock = 0;
        CameraEffects fx([&] {
            return clock;
        });
        auto parent = Free("example:base");
        parent.positionComponents[1] = 64;
        parent.positionComponents[2] = 3;
        parent.rotationComponents[0] = 10;
        auto child = Free("example:child");
        child.parent = parent.name;
        child.positionComponents[0] = 2;
        child.rotationComponents[1] = 90;
        fx.SetPresets({child, parent, Free()});
        CameraSet set;
        set.presetIndex = 0;
        CameraPose player{{900, 80, 900}, 45, 20};
        fx.Set(set);
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {2, 64, 3}))
            << "inherit each position and rotation component independently";
        EXPECT_TRUE(Near(fx.Pose().pitch, -10));
        EXPECT_TRUE(Near(fx.Pose().yaw, 180));
        player.position += glm::vec3(10);
        player.yaw += 25;
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {2, 64, 3}))
            << "a free camera does not follow player movement or rotation";
        EXPECT_TRUE(Near(fx.Pose().yaw, 180));
        EXPECT_FALSE(fx.PlayerEffectsEnabled()) << "free camera excludes player visual effects by default";
        EXPECT_TRUE(At(fx.PlayerPose().position, player.position))
            << "player audio position stays distinct from free view";
        set.position = glm::vec3(100, 90, 80);
        set.rotation = glm::vec2(15, 45);
        fx.Set(set);
        fx.Tick(player, {});
        fx.Clear();
        EXPECT_FALSE(fx.PoseActive()) << "clear restores normal camera";
        EXPECT_EQ(fx.PresetKind(), CameraEffects::Kind::None);
        set.position.reset();
        set.rotation.reset();
        fx.Set(set);
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {100, 90, 80}))
            << "clear preserves per-preset position and rotation overrides";
        EXPECT_TRUE(Near(fx.Pose().yaw, 135));
        set.useDefault = true;
        set.position = glm::vec3(-100);
        set.rotation = glm::vec2(50);
        fx.Set(set);
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {2, 64, 3}))
            << "native default wins over position and rotation in the same instruction";
        EXPECT_TRUE(Near(fx.Pose().yaw, 180));
        set = {};
        set.presetIndex = 2;
        fx.Set(set);
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {0, 0, 0})) << "built-in free defaults to zero";
        EXPECT_TRUE(Near(fx.Pose().yaw, 90));
        set.presetIndex = 999;
        fx.Set(set);
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {0, 0, 0}))
            << "unknown runtime ID leaves the active camera intact";
        child.parent = parent.name;
        parent.parent = child.name;
        fx.SetPresets({child, parent});
        set.presetIndex = 0;
        fx.Set(set);
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {0, 0, 0}))
            << "cyclic inheritance cannot activate a partial preset";
        fx.Reset();
        EXPECT_FALSE(fx.PoseActive()) << "session reset clears preset state";
        EXPECT_FALSE(fx.PresetAt(0));
        EXPECT_TRUE(fx.PlayerEffectsEnabled());
        fx.SetPresets({Free()});
        fx.Set(CameraSet{.presetIndex = 0});
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {0, 0, 0})) << "rejoining does not restore old preset overrides";
    }
    TEST(CameraEffects, ClearEndsTheFovOfTheServer) {
        double clock = 0;
        CameraEffects fx([&] {
            return clock;
        });
        fx.SetPresets({Free()});
        fx.Set(SetAt({5, 64, 0}));
        fx.SetFov(60, 0, 0, false);
        EXPECT_TRUE(Near(fx.Fov(90), 60));
        fx.Clear();
        EXPECT_TRUE(Near(fx.Fov(90), 90)) << "the FOV of the player returns with their camera";
        EXPECT_TRUE(Near(fx.Fov(75), 75)) << "and follows the options again";
        fx.SetFov(60, 2, 0, false);
        clock = 1;
        EXPECT_TRUE(Near(fx.Fov(90), 75));
        fx.Clear();
        EXPECT_TRUE(Near(fx.Fov(90), 90)) << "a FOV that still eases ends at once";
        clock = 3;
        EXPECT_TRUE(Near(fx.Fov(90), 90));
    }
    TEST(CameraEffects, FreeCamerasIgnoreGameplayFov) {
        CameraEffects fx;
        EXPECT_TRUE(fx.GameplayAffectsFov());
        CameraPreset player;
        player.name = "minecraft:first_person";
        fx.SetPresets({Free(), player});
        fx.Set(SetAt({5, 64, 0}));
        EXPECT_FALSE(fx.GameplayAffectsFov()) << "speed does not zoom a cinematic";
        CameraSet set;
        set.presetIndex = 1;
        fx.Set(set);
        EXPECT_TRUE(fx.GameplayAffectsFov());
        fx.StartSpline({.totalTime = 2, .curve = {{0, 64, 0}, {5, 64, 0}}});
        EXPECT_FALSE(fx.GameplayAffectsFov());
        fx.Clear();
        EXPECT_TRUE(fx.GameplayAffectsFov());
    }
    TEST(CameraEffects, EasingAndFov) {
        double clock = 0;
        CameraEffects fx([&] {
            return clock;
        });
        fx.SetPresets({Free()});
        CameraPose player{{0, 64, 0}, 90, 0};
        CameraPose thirdPerson{{-5, 64, 0}, 0, 0};
        auto set = SetAt({5, 64, 0});
        set.hasEase = true;
        set.easeDuration = 2;
        fx.Set(set);
        fx.Tick(player, {}, thirdPerson);
        EXPECT_TRUE(At(fx.Pose().position, {-5, 64, 0}))
            << "easing starts at the displayed third-person view";
        EXPECT_TRUE(Near(fx.Pose().yaw, 0));
        clock = 1;
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {0, 64, 0})) << "linear transition midpoint";
        EXPECT_TRUE(Near(fx.Pose().yaw, 45));
        set.position = glm::vec3(20, 64, 0);
        fx.Set(set);
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {0, 64, 0}))
            << "interrupting an ease keeps the current displayed position";
        clock = 2;
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {10, 64, 0}))
            << "replacement ease starts from the interrupted pose";
        clock = 3;
        fx.Tick(player, {});
        EXPECT_TRUE(At(fx.Pose().position, {20, 64, 0})) << "transition reaches its endpoint";

        clock = 0;
        fx.Reset();
        fx.SetFov(90, 2, 0, false);
        EXPECT_TRUE(Near(fx.Fov(70), 70)) << "FOV ease begins at the user's FOV";
        clock = 1;
        EXPECT_TRUE(Near(fx.Fov(70), 80)) << "FOV linear midpoint";
        clock = 1.5;
        fx.SetFov(110, 2, 0, false);
        EXPECT_TRUE(Near(fx.Fov(70), 85)) << "interrupted FOV samples current time, not the previous frame";
        clock = 2.5;
        EXPECT_TRUE(Near(fx.Fov(70), 97.5f)) << "replacement FOV ease retains continuity";
        fx.SetFov(0, 1, 0, true);
        clock = 3;
        EXPECT_TRUE(Near(fx.Fov(70), 83.75f)) << "fov_clear eases toward the configured view";
        clock = 3.5;
        EXPECT_TRUE(Near(fx.Fov(70), 70)) << "completed FOV clear follows subsequent settings";
        EXPECT_TRUE(Near(fx.Fov(100), 100));
        fx.SetFov(120, 0, 0, false);
        EXPECT_TRUE(Near(fx.Fov(70), 110)) << "native FOV target clamps at 110 degrees";
        fx.SetFov(1, 0, 0, false);
        EXPECT_TRUE(Near(fx.Fov(70), 30)) << "native FOV target clamps at 30 degrees";
        fx.Reset();
        EXPECT_TRUE(Near(fx.Fov(75), 75)) << "session reset cannot leak a completed FOV override";

        const float expected[] = {0.25f, 0.0625f, 0.4375f, 0.125f};
        const int kinds[] = {0, 2, 3, 4};
        for (size_t i = 0; i < 4; ++i) {
            clock = 0;
            fx.Reset();
            fx.SetFov(110, 1, kinds[i], false);
            fx.Fov(70);
            clock = 0.25;
            EXPECT_TRUE(Near(fx.Fov(70), 70 + 40 * expected[i])) << "independent quarter-time easing sample";
        }
        for (int kind = 0; kind < 33; ++kind) {
            clock = 0;
            fx.Reset();
            fx.SetFov(90, 1, kind, false);
            EXPECT_TRUE(Near(fx.Fov(70), 70)) << "registered easing starts at the initial FOV";
            clock = 0.37;
            EXPECT_TRUE(std::isfinite(fx.Fov(70))) << "registered easing stays finite";
            clock = 1;
            EXPECT_TRUE(Near(fx.Fov(70), 90)) << "registered easing ends at the requested FOV";
        }
        clock = 0;
        fx.Reset();
        fx.SetFov(110, 1, 1, false);
        fx.Fov(70);
        clock = 0.25;
        EXPECT_TRUE(Near((fx.Fov(70) - 70) / 40, 0.6633367f)) << "native spring quarter-time sample";
        clock = 0.5;
        EXPECT_TRUE(Near((fx.Fov(70) - 70) / 40, 1.0510158f)) << "native spring overshoots at its midpoint";
        clock = 0.75;
        EXPECT_TRUE(Near((fx.Fov(70) - 70) / 40, 0.9863451f)) << "native spring returns toward its target";
    }
    TEST(CameraEffects, FadeAndReset) {
        double clock = 0;
        CameraEffects fx([&] {
            return clock;
        });
        fx.Fade(2, 1, 2, {0.25f, 0.5f, 0.75f});
        EXPECT_TRUE(fx.Fading()) << "fade starts transparent";
        EXPECT_TRUE(Near(fx.Tint().a, 0));
        clock = 1;
        EXPECT_TRUE(Near(fx.Tint().a, 0.5f)) << "fade opacity advances without needing a render tick";
        fx.Fade(0.5f, 3, 0.5f, {1, 0, 0});
        clock = 1.25;
        EXPECT_TRUE(Near(fx.Tint().a, 0.75f))
            << "overlapping fade accelerates from current opacity and retains the old color";
        EXPECT_TRUE(At(glm::vec3(fx.Tint()), {0.25f, 0.5f, 0.75f}));
        clock = 4;
        EXPECT_TRUE(Near(fx.Tint().a, 1)) << "overlapping fade holds until both fades can finish";
        clock = 4.75;
        EXPECT_TRUE(Near(fx.Tint().a, 0.5f)) << "overlapping fade combines its end time";
        clock = 5;
        EXPECT_FALSE(fx.Fading()) << "fade ends transparent";
        EXPECT_TRUE(Near(fx.Tint().a, 0));
        fx.Fade(0, 0, 0, {0, 0, 0});
        EXPECT_TRUE(Near(fx.Tint().a, 1)) << "zero-time fade receives its minimum hold";
        clock = 5.49;
        EXPECT_TRUE(Near(fx.Tint().a, 1)) << "minimum fade duration is half a second";
        clock = 5.5;
        EXPECT_FALSE(fx.Fading()) << "minimum fade expires at the half-second boundary";
        fx.Fade(0, 0, 4, {0, 0, 1});
        clock = 7.5;
        EXPECT_TRUE(Near(fx.Tint().a, 0.5f)) << "old fade is halfway through fading out";
        fx.Fade(1, 0, 1, {1, 0, 0});
        clock = 8;
        EXPECT_TRUE(Near(fx.Tint().a, 0.75f))
            << "native keyframe merge uses a full new fade-in interval during fade-out";
        clock = 8.5;
        EXPECT_TRUE(Near(fx.Tint().a, 1)) << "merged fade reaches full opacity at its new keyframe";
        clock = 9.5;
        EXPECT_FALSE(fx.Fading()) << "merged fade-out ends at the combined keyframe endpoint";
        fx.Fade(0, 10, 0, {1, 1, 1});
        fx.Shake(1, 10, 0);
        fx.Attach(42);
        fx.Target(43, {});
        fx.Reset();
        EXPECT_FALSE(fx.Fading()) << "session reset removes every transient camera effect";
        EXPECT_FALSE(fx.Shaking());
        EXPECT_EQ(fx.AttachedUid(), 0);
        EXPECT_EQ(fx.TargetUid(), 0);
        EXPECT_TRUE(Near(fx.Tint().a, 0));
        fx.Fade(0.00005f, 0.5f, 0, {0, 0, 0});
        EXPECT_TRUE(Near(fx.Tint().a, 1)) << "native fade evaluator uses its keyframe time epsilon";
    }
    TEST(CameraEffects, FocusAndOrbit) {
        double clock = 0;
        CameraEffects fx([&] {
            return clock;
        });
        auto preset = Free();
        preset.rotationSpeed = 90;
        fx.SetPresets({preset});
        fx.Set(SetAt({0, 0, 0}));
        TrackedEntity entity{{10, 0, 0}, {10, 1, 0}, 180, -20};
        EntityLookup lookup = [&](int64_t uid, TrackedEntity& result) {
            result = entity;
            return uid == 42;
        };
        fx.Tick({}, lookup);
        fx.Target(42, {});
        clock = 0.1;
        fx.Tick({}, lookup);
        EXPECT_TRUE(Near(fx.Pose().yaw, 81)) << "default 360-degree limits permit leftward focus tracking";
        clock = 0.2;
        fx.Tick({}, lookup);
        EXPECT_TRUE(Near(fx.Pose().yaw, 72)) << "limited-speed tracking accumulates across frames";
        preset.snapToTarget = true;
        fx.SetPresets({preset});
        fx.Set(SetAt({0, 0, 0}));
        fx.Target(42, {});
        clock = 0.3;
        fx.Tick({}, lookup);
        EXPECT_TRUE(Near(fx.Pose().yaw, 0))
            << "snap_to_target uses the first tracking frame, not zero frame time";
        preset.verticalLimit = glm::vec2(100, 180);
        preset.rotationSpeed = 0;
        fx.SetPresets({preset});
        fx.Set(SetAt({0, 0, 0}));
        entity.center = {0, 10, 1};
        fx.Target(42, {});
        fx.Tick({}, lookup);
        EXPECT_GT(fx.Pose().pitch, 80) << "vertical focus limits use down=0, horizon=90, up=180";
        entity.center = {2000, 0, 0};
        fx.Tick({}, lookup);
        EXPECT_EQ(fx.TargetUid(), 0) << "target beyond 1024 blocks is removed";

        CameraPreset orbit;
        orbit.name = "minecraft:follow_orbit";
        orbit.controlScheme = 1;
        fx.SetPresets({orbit});
        CameraSet set;
        set.presetIndex = 0;
        fx.Set(set);
        CameraPose player{{0, 1.62f, 0}, 90, 0};
        fx.Tick(player, lookup, {}, glm::vec3(0, 0.9f, 0));
        EXPECT_TRUE(At(fx.Pose().position, {0, 0.9f, -10}))
            << "orbit uses the entity center and default ten-block radius";
        EXPECT_TRUE(fx.ApplyLook(90, 0))
            << "camera-relative orbit consumes camera look independently of actor facing";
        player.position.x = 20;
        fx.Tick(player, lookup, {}, glm::vec3(20, 0.9f, 0));
        EXPECT_TRUE(At(fx.Pose().position, {30, 0.9f, 0})) << "orbit rotates around the moving pivot";
        EXPECT_TRUE(Near(fx.Pose().yaw, 180));
        fx.SetControlScheme(2);
        EXPECT_EQ(fx.ControlScheme(), 0) << "orbit rejects unsupported camera-relative-strafe controls";
        fx.SetControlScheme(3);
        EXPECT_TRUE(fx.ApplyLook(10, 0)) << "player-relative orbit keeps mouse look on the camera";
        fx.SetControlScheme({});
        orbit.name = "minecraft:fixed_boom";
        orbit.rotation = glm::vec2(0, 0);
        fx.SetPresets({orbit});
        fx.Clear();
        fx.Set(set);
        fx.Tick(player, lookup, {}, glm::vec3(20, 0.9f, 0));
        const auto fixed = fx.Pose();
        EXPECT_TRUE(fx.ApplyLook(90, 30))
            << "camera-relative fixed boom consumes actor look without orbiting";
        player.yaw = 270;
        fx.Tick(player, lookup, {}, glm::vec3(20, 0.9f, 0));
        EXPECT_TRUE(At(fx.Pose().position, fixed.position))
            << "fixed boom preserves orientation while the actor turns";
        EXPECT_TRUE(Near(fx.Pose().yaw, fixed.yaw));
        fx.SetPresets({Free()});
        fx.Set(SetAt({100, 100, 100}));
        fx.Attach(42);
        fx.Tick(player, lookup);
        EXPECT_TRUE(At(fx.Pose().position, {100, 100, 100}))
            << "native entity attachment does not move a stationary free camera";
        fx.SetPresets({orbit});
        fx.Set(CameraSet{.presetIndex = 0});
        fx.Tick(player, lookup);
        EXPECT_TRUE(At(fx.Pose().position, entity.center + glm::vec3(0, 0, -10)))
            << "stored attachment changes the pivot of a subsequently selected boom camera";
        fx.Detach();
        fx.Tick(player, lookup, {}, glm::vec3(20, 0.9f, 0));
        EXPECT_TRUE(At(fx.Pose().position, {20, 0.9f, -10}))
            << "detach restores the boom camera's player pivot";
    }
    TEST(CameraEffects, SplinesAndMatrices) {
        double clock = 0;
        CameraEffects fx([&] {
            return clock;
        });
        CameraSpline spline;
        spline.name = "example:path";
        spline.type = "linear";
        spline.totalTime = 2;
        spline.curve = {{0, 0, 0}, {20, 10, 0}};
        spline.rotation = {{{0, 350, 0}, 0, 0}, {{20, 10, 60}, 2, 0}};
        fx.SetSplines({spline});
        EXPECT_TRUE(fx.FindSpline(spline.name).has_value()) << "named spline lookup is atomic";
        EXPECT_FALSE(fx.FindSpline("missing"));
        fx.StartSpline(spline);
        fx.Tick({}, {});
        clock = 1;
        fx.Tick({}, {});
        EXPECT_TRUE(At(fx.Pose().position, {10, 5, 0}))
            << "native spline rotation linearly mixes all three components, including a long yaw turn";
        EXPECT_TRUE(Near(fx.Pose().pitch, -10));
        EXPECT_TRUE(Near(fx.Pose().yaw, 270));
        EXPECT_TRUE(Near(fx.Pose().roll, 30));
        clock = 2;
        fx.Tick({}, {});
        EXPECT_TRUE(At(fx.Pose().position, {20, 10, 0})) << "spline reaches the final control point";
        spline.progress = {{0, 0, 2}, {1, 2, 0}};
        spline.rotation[0].ease = 2;
        clock = 3;
        fx.StartSpline(spline);
        clock = 4;
        fx.Tick({}, {});
        EXPECT_TRUE(At(fx.Pose().position, {5, 2.5f, 0}))
            << "progress and rotation segments use the preceding keyframe's easing function";
        EXPECT_TRUE(Near(fx.Pose().pitch, -5));
        EXPECT_TRUE(Near(fx.Pose().yaw, 355));
        EXPECT_TRUE(Near(fx.Pose().roll, 15));
        fx.Clear();
        EXPECT_FALSE(fx.PoseActive()) << "clear cancels an animation";
        for (float pitch : {-90.0f, 90.0f}) {
            Camera camera;
            camera.pitch = pitch;
            const auto matrix = camera.ViewProjection();
            SCOPED_TRACE("exactly vertical command cameras have a finite view matrix");

            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    EXPECT_TRUE(std::isfinite(matrix[c][r]));
        }
    }
    TEST(CameraEffects, CameraAtFarCoordinates) {
        Camera nearCamera;
        nearCamera.yaw = 121.45114f;
        nearCamera.pitch = 33.388508f;
        nearCamera.viewEffect = glm::translate(glm::mat4(1), glm::vec3(0.02f, -0.07f, 0.0f));
        Camera farCamera = nearCamera;
        farCamera.x += 96960;
        farCamera.z -= 96960;
        glm::mat4 nearView, farView, proj;
        nearCamera.Matrices(nearView, proj);
        farCamera.Matrices(farView, proj);
        EXPECT_EQ(glm::mat3(nearView), glm::mat3(farView))
            << "moving far from the origin does not perturb camera rotation";
        const glm::vec3 vertex(3.0f, 68.0f, 2.0f);
        const glm::vec3 farVertex = vertex + glm::vec3(96960, 0, -96960);
        const glm::vec4 nearClip =
            nearCamera.RelativeViewProjection() * glm::vec4(vertex - nearCamera.EyePosition(), 1);
        const glm::vec4 farClip =
            farCamera.RelativeViewProjection() * glm::vec4(farVertex - farCamera.EyePosition(), 1);
        EXPECT_EQ(nearClip, farClip)
            << "terrain projects identically at the origin and distant SkyWars coordinates";
    }

    TEST(CameraEffects, CommandBounds) {
        double clock = 0;
        CameraEffects fx([&] {
            return clock;
        });
        CameraPreset boom;
        boom.name = "minecraft:fixed_boom";
        boom.rotation = glm::vec2(0);
        fx.SetPresets({boom});
        CameraSet set;
        set.presetIndex = 0;
        set.offset = glm::vec2(128, -128);
        set.entityOffset = glm::vec3(-128, 128, 128);
        fx.Set(set);
        fx.Tick({}, {}, {}, glm::vec3(0));
        EXPECT_TRUE(At(fx.Pose().position, {-128, 0, 54}))
            << "received view and entity offsets are bounded to64 per component";
        set = CameraSet{.presetIndex = 0};
        set.removeIgnoreStartingValues = true;
        fx.Set(set);
        fx.Tick({}, {}, {}, glm::vec3(0));
        EXPECT_TRUE(At(fx.Pose().position, {-128, 0, 54}))
            << "removeIgnoreStartingValues alone does not reset offsets";
        set.useDefault = true;
        set.removeIgnoreStartingValues = false;
        fx.Set(set);
        fx.Tick({}, {}, {}, glm::vec3(0));
        EXPECT_TRUE(At(fx.Pose().position, {-128, 0, 54}))
            << "default without the starting-values flag preserves offset overrides";
        set.removeIgnoreStartingValues = true;
        fx.Set(set);
        fx.Tick({}, {}, {}, glm::vec3(0));
        EXPECT_TRUE(At(fx.Pose().position, {0, 0, -10}))
            << "default with the starting-values flag restores original offsets";
        set = CameraSet{.presetIndex = 0};
        set.rotation = glm::vec2(123, 0);
        fx.Set(set);
        fx.Tick({}, {}, {}, glm::vec3(0));
        EXPECT_TRUE(Near(fx.Pose().pitch, -90)) << "received Set pitch is clamped to90 degrees";
        fx.SetPresets({Free()});
        fx.Set(SetAt({1, 2, 3}));
        set = CameraSet{.presetIndex = 0};
        set.offset = glm::vec2(20, 30);
        fx.Set(set);
        fx.Tick({}, {});
        EXPECT_TRUE(At(fx.Pose().position, {1, 2, 3}))
            << "boom offset instructions do not translate a stationary free camera";
    }
}

TEST(CameraPrecision, KeepsThePositionFarFromTheMiddleOfTheWorld) {
    perlin::Camera camera;
    camera.Place({100000.123456, 70.5, -250000.654321});
    EXPECT_DOUBLE_EQ(camera.ExactEye().x, 100000.123456);
    EXPECT_DOUBLE_EQ(camera.ExactEye().z, -250000.654321);
    EXPECT_EQ(camera.EyePosition(), glm::vec3(camera.ExactEye()));
    camera.x = 12.0f;
    EXPECT_DOUBLE_EQ(camera.ExactEye().x, 12.0) << "a position set by hand counts";
    EXPECT_DOUBLE_EQ(camera.ExactEye().z, -250000.654321);
}

TEST(CameraPrecision, ObjectsAreDrawnFromTheExactCamera) {
    const glm::dvec3 eye(300000.01, 64.0, 0.0);
    const glm::vec3 rounded(eye), rest(eye - glm::dvec3(rounded));
    const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(300002.0f, 64.0f, 1.0f));
    const auto from = perlin::gpu::FromCamera(model, glm::value_ptr(rounded), glm::value_ptr(rest));
    EXPECT_NEAR(from[3].x, 1.99, 1e-4);
    EXPECT_NEAR(from[3].z, 1.0, 1e-6);
}
