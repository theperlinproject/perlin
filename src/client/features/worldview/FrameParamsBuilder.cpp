#include "client/systems/attachable/BedrockHandAnimation.hpp"
#include "client/systems/config/RenderResolution.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/gfx/BedrockLighting.hpp"
#include "client/systems/hand/HandMotion.hpp"
#include "client/systems/hand/JumpTilt.hpp"
#include "client/systems/renderer/WeatherVisuals.hpp"
#include "client/systems/renderer/BetaSky.hpp"
#include "world/level/lighting/LightRegistry.hpp"
#include "client/features/worldview/FrameParamsBuilder.hpp"
#include "client/features/interaction/PlayerInteraction.hpp"
#include "client/features/mods/ModVisuals.hpp"
#include "client/features/worldview/LocalPlayerView.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/ui/GuiScale.hpp"
#include "util/Angles.hpp"
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <cmath>

namespace perlin::worldview {
    FrameParamsBuilder::FrameParamsBuilder(Deps d)
        : serverPacks(d.serverPacks), debugOverlay(d.debugOverlay), modHost(d.modHost),
          replayStudio(d.replayStudio), view(d.view), options(d.options), fogDefs(d.fogDefs),
          camera(d.camera), player(d.player), blockLight(d.blockLight), rainLevel(d.rainLevel),
          previousRainLevel(d.previousRainLevel), thunderLevel(d.thunderLevel),
          previousThunderLevel(d.previousThunderLevel), shaderPackCache(d.shaderPackCache),
          replayCtl(d.replayCtl) {}

    void FrameParamsBuilder::PrepareView(FrameContext& f, const Stage& stage) {
        auto& live = f.live;
        auto& worldTicks = f.worldTicks;
        auto& partial = f.partial;
        auto& rain = f.rain;
        auto& thunder = f.thunder;
        auto& dimension = f.dimension;
        auto& env = f.env;
        auto& handViewEffect = f.handViewEffect;
        auto& viewProjection = f.viewProjection;
        auto& frustum = f.frustum;
        auto& eye = f.eye;
        auto& graphics = f.graphics;
        auto& damage = stage.loop.damage;
        f.handPartial = f.replayTicks ? static_cast<float>(replayStudio.ActorPartialTick()) : partial;
        rain = glm::mix(previousRainLevel, rainLevel, partial);
        thunder = glm::mix(previousThunderLevel, thunderLevel, partial) * rain;
        modHost.ModClientWeather(rain, thunder);
        int precipOverride = 0;
        float precipIntensity = 0.0f;
        if (modHost.ModClientPrecipitation(precipOverride, precipIntensity)) {
            if (precipOverride == 1) {
                f.eyePrecipitation = 0;
                rain = 0.0f;
                thunder = 0.0f;
            } else if (precipOverride == 2) {
                f.eyePrecipitation = 1;
                rain = std::max(rain, precipIntensity);
            } else if (precipOverride == 3) {
                f.eyePrecipitation = 2;
                rain = std::max(rain, precipIntensity);
            }
        }
        if (replayCtl.Playing() && replayStudio.Scene().weather != 0) {
            rain = replayStudio.Scene().weather >= 2 ? 1.0f : 0.0f;
            thunder = replayStudio.Scene().weather == 3 ? 1.0f : 0.0f;
        }

        if (f.sceneStorm)
            rain = thunder = 1.0f;
        EnvironmentInput envIn;
        envIn.ticks = worldTicks;
        envIn.rain = rain;
        envIn.thunder = thunder;
        if (live)
            envIn.dimension = static_cast<Dimension>(std::clamp(live->World().DimensionId(), 0, 2));
        dimension = envIn.dimension;
        const auto* tints = options.BedrockRendering() && stage.levelRenderer.Tints().Ready()
                                ? &stage.levelRenderer.Tints()
                                : nullptr;
        if (live || (stage.loop.preview && tints)) {
            const std::string_view root =
                tints ? std::string_view(tints->ResourceRoot()) : std::string_view{};
            if (root != fogRoot || std::chrono::steady_clock::now() - fogCheck > std::chrono::seconds(2)) {
                fogCheck = std::chrono::steady_clock::now();
                fogRoot = root;
                auto dirs = serverPacks.Overlays();
                if (!fogRoot.empty())
                    dirs.insert(dirs.begin(), fogRoot);
                fogDefs.Configure(dirs);
                // Hud::Update already observes server pack generations. A second
                // invalidation here discarded the newly prepared textures and item index.
            }
        }
        f.biomeFog = {};
        f.fogType = f.eyeInLava ? FogType::Lava : f.underwater ? FogType::Water : FogType::Air;
        if (options.BedrockRendering()) {
            if (f.eyeInLava && live && live->Camera().PlayerEffectsEnabled()) {
                for (const auto& effect : live->Player().EffectsAt(live->Movement().LastAuthTick()))
                    if (effect.id == 12)
                        f.fogType = FogType::LavaResistance;
            } else if (f.eyeInPowderSnow) {
                f.fogType = FogType::PowderSnow;
            } else if (f.fogType == FogType::Air && rain > 0 && dimension == Dimension::Overworld &&
                       f.eyePrecipitation != 0) {
                f.fogType = FogType::Weather;
            }
        }
        if (tints) {
            const auto* biome = tints->Appearance(f.eyeBiome);
            if (biome && biome->sky)
                envIn.biomeSkyColor = glm::make_vec3(biome->sky->data());
            if (biome && !biome->fog.empty() && (live || stage.loop.preview)) {
                f.biomeFog = fogDefs.Resolve({biome->fog}, f.fogType);
                if (f.fogType == FogType::Air || f.fogType == FogType::Weather) {
                    // Only the environment pass should apply time of day to biome air color.
                    envIn.biomeFogColor = f.biomeFog.color;
                    f.biomeFog.color.reset();
                } else {
                    envIn.biomeFogColor = fogDefs.Resolve({biome->fog}, FogType::Air).color;
                }
            }
        }
        env = environment.Sample(envIn);
        if (dimension == Dimension::Overworld && (options.BetaRendering() || options.BetaLighting())) {
            const auto beta = BetaSky::Sample(worldTicks, rain, thunder);
            if (options.BetaRendering())
                beta.Apply(env, rain, thunder, f.eyeClimate ? f.eyeClimate->temperature : 0.5f);
            if (options.BetaLighting())
                env.skyLightFactor = beta.skylight;
        }
        if (options.BedrockRendering() && dimension == Dimension::Overworld) {
            const auto sky = SampleBedrockSky(worldTicks);
            env.sunAngle = env.starAngle = sky.angle;
            env.moonAngle = sky.angle + glm::pi<float>();
            env.sunriseColor = sky.horizon;
        }
        const bool playerEffects = !live || live->Camera().PlayerEffectsEnabled();

        glm::mat4 cameraBob(1.0f), handBob(1.0f), jumpMatrix(1.0f);
        const auto& hand = modHost.ModHand();
        const bool bedrockHands = !anim::ClassicFirstPerson(options.BedrockAnimations());
        const bool firstPersonEffects = live && playerEffects && !f.bedrockSleepTime &&
                                        camera.mode == PerspectiveMode::FirstPerson &&
                                        !modHost.CameraDetachActive();
        if (firstPersonEffects) {
            const auto& bob = player.Bob();
            const float alpha = player.PartialTick();
            if (hand.viewBobbing) {
                cameraBob = BobViewMatrix(bob, alpha, hand.bobStrength);
                handBob = hand.handBob == 1.0f ? cameraBob
                                               : BobViewMatrix(bob, alpha, hand.bobStrength * hand.handBob);
                if (bedrockHands) {
                    const float distance = bob.BedrockDistance(alpha);
                    const float amount = std::lerp(bob.bedrockBobO, bob.bedrockBob, alpha) * hand.bobStrength;
                    handBob = entity::bedrock::HandView(distance, amount * hand.handBob);
                    if (options.BedrockAnimations())
                        cameraBob = entity::bedrock::CameraBob(distance, amount, camera.pitch);
                }
            }
            const float pitch = jump_tilt::Angle(options.jumpTilt, bob.oPitch, bob.pitch, alpha);
            jumpMatrix = glm::rotate(glm::mat4(1.0f), glm::radians(pitch), glm::vec3(1, 0, 0));
        }
        const auto& hurtFlash = modHost.ModVisuals().hurtFlash;
        const float hurtShake = hurtFlash ? hurtFlash->shake : 1.0f;
        const glm::mat4 hurtMatrix = live && playerEffects
                                         ? damage.ViewMatrix(partial, options.damageTilt, hurtShake)
                                         : glm::mat4(1.0f);
        camera.viewEffect = hurtMatrix * (hand.bobCamera ? cameraBob : glm::mat4(1.0f)) * jumpMatrix;
        if (live) {
            camera.viewEffect = live->Camera().ShakeMatrix() * camera.viewEffect;
            if (live->Camera().PoseActive()) {
                const float roll = live->Camera().Pose().roll;
                camera.viewEffect =
                    glm::rotate(glm::mat4(1.0f), glm::radians(roll), glm::vec3(0, 0, 1)) * camera.viewEffect;
            }
        }
        handViewEffect = hurtMatrix * (hand.bobHand ? handBob : glm::mat4(1.0f)) * jumpMatrix;
        {
            camera.farPlane = std::max(static_cast<float>(options.renderDistance * 16) * 1.6f,
                                       static_cast<float>(GraphicsSettings::From(options).cloudRange * 16));
            camera.nearPlane = std::clamp(0.05f + (camera.farPlane - 1500.0f) * 0.00004f, 0.05f,
                                          camera.farPlane > 8000.0f ? 0.4f : 0.25f);
        }
        if (replayCtl.Playing()) {
            if (replayStudio.FovOverride() > 0)
                camera.fov = replayStudio.FovOverride();
            if (replayStudio.Roll() != 0.0f)
                camera.viewEffect = glm::rotate(glm::mat4(1.0f), glm::radians(replayStudio.Roll()),
                                                glm::vec3(0.0f, 0.0f, 1.0f)) *
                                    camera.viewEffect;
        }
        if (live && live->World().betaWorld && playerEffects && view.portalTime > 0) {
            const float t = view.portalTime;
            const float scale = 5.0f / (t * t + 5.0f) - t * 0.04f;
            const auto angle = glm::radians(static_cast<float>(std::fmod(f.gameSeconds * 400, 360.0)));
            const auto rotation = glm::rotate(glm::mat4(1), angle, glm::normalize(glm::vec3(0, 1, 1)));
            const auto warp = glm::scale(rotation, glm::vec3(1.0f / (scale * scale), 1, 1));
            camera.viewEffect = warp * glm::transpose(rotation) * camera.viewEffect;
        }
        modHost.ApplyModCamera(camera.fov, camera.viewEffect);
        // Server and mod cameras can supply an absolute FOV. Magnify the
        // resolved lens once, before both projection and frustum extraction.
        if (!replayCtl.Playing())
            camera.fov = stage.loop.zoom.Fov(camera.fov);
        viewProjection = camera.ViewProjection();
        {
            std::lock_guard lock(modHost.modAdv.mutex);
            std::memcpy(modHost.modAdv.viewProjection.data(), &viewProjection[0][0], sizeof(float) * 16);
        }
        frustum = Frustum::FromViewProjection(viewProjection);
        eye = camera.EyePosition();
        graphics = GraphicsSettings::From(options);
        modHost.NoteCullView(frustum, eye, stage.levelRenderer.EffectiveDistance());
    }

    EffectFog FrameParamsBuilder::SightEffects(const FrameContext& f, const Stage& stage) const {
        constexpr int kBlindness = 15;
        EffectFog effects;
        if (!f.live || !f.live->Camera().PlayerEffectsEnabled())
            return effects;
        const auto tick = f.live->Movement().LastAuthTick();
        for (const auto& effect : f.live->Player().EffectsAt(tick))
            if (effect.id == kBlindness)
                effects.blindnessTicks = effect.ticks;
        effects.darkness = stage.loop.darkness.At(f.partial);
        effects.darknessPulse = DarknessPulse(effects.darkness, static_cast<double>(tick) + f.partial);
        return effects;
    }

    FogState FrameParamsBuilder::ComputeFrameFog(FrameContext& f, const Stage& stage) {
        auto& live = f.live;
        auto& underwater = f.underwater;
        auto& eyeInLava = f.eyeInLava;
        auto& eyeBiome = f.eyeBiome;
        auto& rain = f.rain;
        auto& thunder = f.thunder;
        auto& env = f.env;
        auto& eye = f.eye;
        auto& graphics = f.graphics;
        auto& preview = stage.loop.preview;
        auto& waterVisionTime = stage.loop.waterVisionTime;
        FogInput fogInput;
        fogInput.renderDistanceChunks = stage.levelRenderer.EffectiveDistance();
        fogInput.cloudRangeChunks = graphics.cloudRange;
        fogInput.forward = camera.Direction();
        fogInput.cameraY = eye.y;
        if (live && live->World().Flat())
            fogInput.voidDarknessOnsetRange = 1.0f;
        fogInput.rain = rain;
        fogInput.thunder = thunder;
        fogInput.rainFogMultiplier =
            weather_visuals::RainFog(rain, stage.loop.handSky, f.dimension == Dimension::Overworld);
        fogInput.underwater = underwater;
        fogInput.inLava = eyeInLava;
        if (underwater) {
            const float t = static_cast<float>(waterVisionTime);
            fogInput.waterVision = waterVisionTime >= 600
                                       ? 1.0f
                                       : std::clamp(t / 100.0f, 0.0f, 1.0f) * 0.6f +
                                             std::clamp((t - 100.0f) / 500.0f, 0.0f, 1.0f) * 0.39999998f;
            struct WaterFog {
                const char* biome;
                uint32_t rgb;
            };
            static const WaterFog kWaterFog[] = {
                {"cherry_grove", 0x5db7ef},   {"dappled_forest", 0x375154}, {"deep_lukewarm_ocean", 0x041633},
                {"lukewarm_ocean", 0x041633}, {"mangrove_swamp", 0x4d7a60}, {"pale_garden", 0x556980},
                {"sulfur_caves", 0x17543c},   {"swamp", 0x232317},          {"warm_ocean", 0x041f33}};
            uint32_t rgb = 0x050533;
            std::string shortName = eyeBiome.starts_with("minecraft:") ? eyeBiome.substr(10) : eyeBiome;
            for (const WaterFog& w : kWaterFog)
                if (shortName == w.biome)
                    rgb = w.rgb;
            fogInput.waterFogColor = {((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f,
                                      (rgb & 255) / 255.0f};
            if (shortName == "swamp")
                fogInput.waterFogEndScale = 0.85f;
        }
        FogState fog = ComputeFog(env, fogInput);
        if (live || (preview && options.BedrockRendering())) {
            const auto fogStack = live ? live->Camera().FogStack() : std::vector<std::string>{};
            if (!fogStack.empty() || f.biomeFog.color || f.biomeFog.start || f.biomeFog.end) {
                const FogMedium m = fogDefs.Resolve(fogStack, f.fogType, f.biomeFog);
                const float distance = static_cast<float>(fogInput.renderDistanceChunks * 16);
                if (m.start && m.end) {
                    const float start = m.relative ? std::clamp(*m.start, 0.0f, 1.0f) : *m.start;
                    const float end = m.relative ? std::clamp(*m.end, 0.0f, 1.0f) : *m.end;
                    const float scale = m.relative ? distance : 1.0f;
                    fog.environmentalStart = start * scale;
                    fog.environmentalEnd = std::max(end * scale, fog.environmentalStart + 0.01f);
                    fog.skyEnd = std::min(fog.skyEnd, std::max(fog.environmentalEnd, 1.0f));
                }
                if (m.color)
                    fog.color = glm::vec4(*m.color, fog.color.w);
            } else if (live && static_cast<Dimension>(std::clamp(live->World().DimensionId(), 0, 2)) ==
                                   Dimension::Nether) {
                const std::string bn = eyeBiome.starts_with("minecraft:") ? eyeBiome.substr(10) : eyeBiome;
                glm::vec3 tint(0.2f, 0.05f, 0.05f);
                if (bn == "crimson_forest")
                    tint = glm::vec3(0.35f, 0.05f, 0.07f);
                else if (bn == "warped_forest")
                    tint = glm::vec3(0.05f, 0.25f, 0.22f);
                else if (bn == "basalt_deltas")
                    tint = glm::vec3(0.18f, 0.16f, 0.18f);
                else if (bn == "soul_sand_valley")
                    tint = glm::vec3(0.15f, 0.12f, 0.14f);
                fog.color = glm::vec4(tint, fog.color.w);
            }
        }

        if (options.BetaRendering()) {
            if (underwater && !eyeInLava) {
                fog.color = glm::vec4(0.02f, 0.02f, 0.2f, 1.0f);
                fog.environmentalStart = 0.0f;
                fog.environmentalEnd = fog.skyEnd = fog.cloudEnd = 32.0f;
            } else if (eyeInLava) {
                fog.color = glm::vec4(0.6f, 0.1f, 0.0f, 1.0f);
            } else if (f.dimension == Dimension::Nether) {
                fog.color = glm::vec4(0.2f, 0.03f, 0.03f, 1.0f);
                fog.renderDistanceStart = 0.0f;
            } else if (f.dimension == Dimension::Overworld) {
                fog.renderDistanceStart = fog.renderDistanceEnd * 0.25f;
            }
        }
        if (!eyeInLava && f.fogType != FogType::PowderSnow)
            ApplyEffectFog(fog, SightEffects(f, stage),
                           static_cast<float>(fogInput.renderDistanceChunks * 16));
        const auto medium = [&] {
            using enum FogType;
            return f.fogType == Water                                 ? 1
                   : f.fogType == Lava || f.fogType == LavaResistance ? 2
                   : f.fogType == PowderSnow                          ? 3
                                                                      : 0;
        };
        modHost.StyleModFog(fog, medium());
        modHost.ApplyModFog(fog);
        modHost.StyleSceneFog(fog, medium());
        if (replayCtl.Playing()) {
            const auto& scene = replayStudio.Scene();
            if (scene.fog == 1) {
                fog.environmentalStart = fog.environmentalEnd = 100000.0f;
            } else if (scene.fog == 2) {
                fog.environmentalStart = scene.fogDistance * 0.2f;
                fog.environmentalEnd = scene.fogDistance;
                fog.skyEnd = std::min(fog.skyEnd, scene.fogDistance);
            }
            static const glm::vec3 colors[] = {{0, 0, 0},
                                               {0.77f, 0.84f, 0.95f},
                                               {0.96f, 0.66f, 0.39f},
                                               {0.32f, 0.52f, 0.68f},
                                               {0.30f, 0.40f, 0.32f},
                                               {0.50f, 0.35f, 0.60f}};
            if (scene.fogColor > 0 && scene.fogColor < 6)
                fog.color = glm::vec4(colors[scene.fogColor], fog.color.w);
        }
        return fog;
    }

    void FrameParamsBuilder::CollectDynamicLights(FrameContext& f, const Stage& stage) {
        auto& live = f.live;
        auto& dyn = f.dyn;
        auto& dynMode = f.dynMode;
        auto& previewLevel = stage.loop.previewLevel;
        auto& frameEntities = stage.loop.frameEntities;
        dyn.clear();
        dynMode = options.dynamicLights == "fancy" ? 2 : options.dynamicLights == "fast" ? 1 : 0;
        if (dynMode && (live || previewLevel)) {
            const std::vector<entity::Entity>& lightEntities = frameEntities;
            for (const entity::Entity& le : lightEntities)
                if (!le.isSelf || replayCtl.Playing())
                    dynlight::Collect(le, dyn);
            if (!replayCtl.Playing() && interaction::SessionGameMode(live) != ui::GameMode::Spectator) {
                const int own = std::max(dynlight::ItemLevel(player.Equipped().held().name),
                                         dynlight::ItemLevel(player.Equipped().offhand.name));
                if (own > 0) {
                    const auto& p = player.State();
                    const glm::dvec3 origin = live ? glm::dvec3(p.x, p.y + 1.25, p.z)
                                                   : glm::dvec3(camera.x, camera.y - 0.25, camera.z);
                    dyn.push_back({origin, static_cast<float>(own)});
                }
            }
        }
        if (live || previewLevel) {
            modHost.CollectModLights(dyn);
            modHost.CollectSceneLights(dyn);
        }
        if (!dyn.empty()) {
            // Explicit, permitted plugin lights work even with automatic held-item lights off.
            if (!dynMode)
                dynMode = 2;
            if (dynMode == 1) {
                for (auto& light : dyn) {
                    light.pos = glm::floor(light.pos) + glm::dvec3(.5);
                    light.blockAligned = true;
                }
            }
            dynlight::Select(dyn, glm::dvec3(camera.x, camera.y, camera.z), dynMode == 1 ? 4 : 8);
        }
    }

    void FrameParamsBuilder::BuildFrameParams(FrameContext& f, const Stage& stage,
                                              const ScreenState& screen) {
        const FogState fog = ComputeFrameFog(f, stage);
        CollectDynamicLights(f, stage);
        CollectBoatHoles(f, stage);
        FillSettingsParams(f, stage, screen);
        FillPackAndLightParams(f);
        FillCameraParams(f, fog);
        FillUpscaleParams(f, stage, screen);
        FillSkyParams(f, stage);
        FillCloudParams(f, stage);
        FillOverlayParams(f, stage);
        FillTimeAndTileParams(f, stage);
        FillLightmapParams(f, stage);
        modHost.StyleModFrame(f.params);
        modHost.StyleSceneFrame(f.params);
    }

    void FrameParamsBuilder::CollectBoatHoles(FrameContext& f, const Stage& stage) {
        auto& params = f.params;
        params.boatHoleCount = 0;
        struct NearBoat {
            double dist2;
            const entity::Entity* e;
        };
        std::vector<NearBoat> boats;
        const glm::dvec3 cam(camera.x, camera.y, camera.z);
        for (const entity::Entity& e : stage.loop.frameEntities) {
            if (e.type != "minecraft:boat" && e.type != "minecraft:chest_boat")
                continue;
            // Java boats keep their own model origin and heading.
            if (e.javaEdition)
                continue;
            // The snapshot still has the server pose: the model drops 0.375 and turns -90
            // only later, in EntityPass. The mask axis below uses the server yaw.
            const glm::dvec3 p = e.InterpolatedPosition(f.handPartial) - glm::dvec3(0.0, 0.375, 0.0);
            const glm::dvec3 d = p - cam;
            const double dist2 = glm::dot(d, d);
            if (dist2 < 64.0 * 64.0)
                boats.push_back({dist2, &e});
        }
        std::sort(boats.begin(), boats.end(),
                  [](const NearBoat& a, const NearBoat& b) { return a.dist2 < b.dist2; });
        const size_t count = std::min<size_t>(boats.size(), 8);
        // EntityPass draws boats with the player's physics partial tick. Use the same clock, or
        // a moving boat slides out of the mask by part of a tick and water shows in the hull.
        const float partial = static_cast<float>(player.PartialTick());
        for (size_t i = 0; i < count; i++) {
            const entity::Entity& e = *boats[i].e;
            const glm::dvec3 p = e.InterpolatedPosition(partial) - glm::dvec3(0.0, 0.375, 0.0);
            params.boatHoles[i][0] = static_cast<float>(p.x);
            params.boatHoles[i][1] = static_cast<float>(p.y);
            params.boatHoles[i][2] = static_cast<float>(p.z);
            const float yaw = e.prevYaw + math::WrapDegrees(e.yaw - e.prevYaw) * partial;
            // Bedrock yaw 0 heads along +X, which is this mask's long axis.
            params.boatHoles[i][3] = glm::radians(yaw);
        }
        params.boatHoleCount = static_cast<int>(count);
    }

    void FrameParamsBuilder::FillSettingsParams(FrameContext& f, const Stage& stage,
                                                const ScreenState& screen) {
        auto& dynMode = f.dynMode;
        auto& params = f.params;
        params.motionBlur = options.motionBlur;
        params.bloom = options.bloom;
        params.glintSpeed = options.glintSpeed;
        params.glintStrength = options.glintStrength;
#if PERLIN_API_REVISION >= 24
        if (const auto go = modHost.ActiveGlintOverride()) {
            params.glintSpeed *= go->speed;
            params.glintStrength *= go->opacity;
            params.glintScale = go->scale;
            params.glintApplyItems = go->applyItems;
            params.glintApplyArmor = go->applyArmor;
            if (go->color != 0) {
                params.glintColor[0] = ((go->color >> 16) & 0xFF) / 255.0f;
                params.glintColor[1] = ((go->color >> 8) & 0xFF) / 255.0f;
                params.glintColor[2] = (go->color & 0xFF) / 255.0f;
                params.glintColor[3] = ((go->color >> 24) & 0xFF) / 255.0f;
            }
        }
#endif
        params.shadowQuality = options.shadowQuality;
        params.shadowDistance = options.shadowDistance;
        params.shadowEntities = options.ProjectedEntityShadows();
        params.cameraMedium = view.headUnderwater ? 1 : (view.headInLava ? 2 : 0);
        params.waterSurfaceAbove = view.waterSurfaceAbove;
        params.renderDistance = stage.levelRenderer.EffectiveDistance();
        params.fullbright = modHost.ModFullbright();
        params.eyeSkyLight = params.fullbright ? 15 : stage.loop.handSky;
        params.eyeBlockLight = params.fullbright ? 15 : stage.loop.handBlock;
        std::snprintf(params.biome, sizeof(params.biome), "%s", f.eyeBiome.c_str());
        params.thunder = f.thunder;
        if (f.eyeClimate) {
            params.biomePrecipitation = f.dimension == Dimension::Overworld ? f.eyePrecipitation : 0;
            params.biomeTemperature = f.eyeClimate->temperature;
            params.biomeDownfall = f.eyeClimate->downfall;
        } else if (f.dimension == Dimension::Overworld && f.eyePrecipitation != 0) {
            params.biomePrecipitation = f.eyePrecipitation;
        }
        params.menuBlur = static_cast<float>(std::max(0, options.menuBlur) * screen.menuScale);
        modHost.ApplyModPostEffect(params);
        modHost.ApplyModScreenBlur(params, screen.menuScale);
        params.dynMode = dynMode;
        const auto vitals = f.live ? f.live->Player().vitals : session::Vitals{};
        params.playerHealth = vitals.health;
        params.playerMaxHealth = std::max(1.0f, vitals.maxHealth);
        params.playerFood = std::round(vitals.hunger);
        params.playerAir = static_cast<float>(vitals.air);
        params.playerMaxAir = static_cast<float>(std::max(1, vitals.maxAir));
        int armor = 0;
        for (const ui::HudItem& piece : player.Equipped().armor) {
            armor += ui::ArmorPoints(piece.name);
        }
        params.playerArmor = std::min(20, armor);
        params.playerSpectator = f.live && f.live->Spectator();
        params.spectatorInsideBlock = false;
        if (params.playerSpectator) {
            const auto& eye = f.eye;
            bool loaded = false;
            const auto id = f.live->NetLevel().GetBlock(static_cast<int>(std::floor(eye.x)),
                                                        static_cast<int>(std::floor(eye.y)),
                                                        static_cast<int>(std::floor(eye.z)), loaded);
            params.spectatorInsideBlock =
                !loaded || (id && LightRegistry::Instance().Resolve(id).opacity >= kMaxLight);
        }
        params.playerBurning = localPlayerBurns(f) && (!f.live || f.live->Camera().PlayerEffectsEnabled());
        params.playerSneaking = player.Sneaking();
        params.playerSprinting = player.Sprinting();
        params.playerOnGround = player.State().onGround;
        params.playerElytra = player.Gliding();
        params.playerRiding = player.Riding();
        params.playerFeetInWater = player.InWater();
        params.playerSwimming = player.Swimming();
        params.firstPerson = camera.mode == PerspectiveMode::FirstPerson;
        const glm::vec3 look = camera.ViewDirection();
        params.playerLook[0] = look.x;
        params.playerLook[1] = look.y;
        params.playerLook[2] = look.z;
        params.playerVelocity[0] = static_cast<float>(player.State().vx);
        params.playerVelocity[1] = static_cast<float>(player.State().vy);
        params.playerVelocity[2] = static_cast<float>(player.State().vz);
    }

    void FrameParamsBuilder::FillPackAndLightParams(FrameContext& f) {
        auto& dyn = f.dyn;
        auto& params = f.params;
        {
            const std::vector<ShaderSetting>& packSettingList = shaderPackCache.Settings(options.shaderPack);
            for (const ShaderSetting& st : packSettingList) {
                if (st.slot < 0 ||
                    st.slot >= static_cast<int>(sizeof(params.packSettings) / sizeof(params.packSettings[0])))
                    continue;
                const auto found = options.shaderSettings.find(st.id);
                params.packSettings[st.slot] = static_cast<float>(
                    found == options.shaderSettings.end() ? st.def
                                                          : std::clamp(found->second, st.min, st.max));
            }
        }
        params.dynCount = static_cast<int>(dyn.size());
        params.dynColored = std::ranges::any_of(dyn, [](const auto& light) {
            return light.color != glm::vec3(1.0f);
        });
        for (size_t i = 0; i < dyn.size(); i++) {
            params.dynLights[i][0] = static_cast<float>(dyn[i].pos.x - camera.x);
            params.dynLights[i][1] = static_cast<float>(dyn[i].pos.y - camera.y);
            params.dynLights[i][2] = static_cast<float>(dyn[i].pos.z - camera.z);
            params.dynLights[i][3] = dyn[i].level;
            std::copy_n(glm::value_ptr(dyn[i].color), 3, params.dynColors[i]);
            params.dynColors[i][3] = dyn[i].Slope();
        }
    }

    void FrameParamsBuilder::FillCameraParams(FrameContext& f, const FogState& fog) {
        auto& viewProjection = f.viewProjection;
        auto& eye = f.eye;
        auto& graphics = f.graphics;
        auto& params = f.params;
        std::copy_n(glm::value_ptr(viewProjection), 16, params.viewProjection);
        std::copy_n(glm::value_ptr(camera.SkyViewProjection()), 16, params.skyViewProjection);
        std::copy_n(glm::value_ptr(camera.RelativeViewProjection()), 16, params.relativeViewProjection);
        params.hasRelativeViewProjection = true;
        std::copy_n(glm::value_ptr(eye), 3, params.cameraPosition);
        std::copy_n(glm::value_ptr(fog.color), 4, params.fogColor);
        params.environmentalFogStart = fog.environmentalStart;
        params.environmentalFogEnd = fog.environmentalEnd;
        params.renderDistanceFogStart = fog.renderDistanceStart;
        params.renderDistanceFogEnd = fog.renderDistanceEnd;
        params.skyFogEnd = fog.skyEnd;
        params.cloudFogEnd = fog.cloudEnd;
        params.rgss = graphics.rgss;
        params.antiAliasing = options.antiAliasing;
        {
            glm::mat4 viewMatrix, projectionMatrix;
            camera.Matrices(viewMatrix, projectionMatrix);
            std::copy_n(glm::value_ptr(viewMatrix), 16, params.view);
            std::copy_n(glm::value_ptr(projectionMatrix), 16, params.projection);
            const glm::vec3 now(camera.x, camera.y, camera.z);
            if (!haveLastCamera) {
                lastCamera = now;
                haveLastCamera = true;
            }
            params.teleported = glm::distance(now, lastCamera) > 6.0f;
            lastCamera = now;
        }
    }

    void FrameParamsBuilder::FillUpscaleParams(FrameContext& f, const Stage& stage,
                                               const ScreenState& screen) {
        auto& dt = f.dt;
        auto& params = f.params;
        const bool exporting = replayStudio.Exporting();
        float dynamicScale = 1.0f;
        if (!exporting && options.upscalerUserSelected && options.upscaler != "off" &&
            options.upscaleTargetFps > 0) {
            if (lastChange == std::chrono::steady_clock::time_point{})
                lastChange = std::chrono::steady_clock::now();
            frameMs += (static_cast<double>(dt) * 1000.0 - frameMs) * 0.05;
            const double targetMs = 1000.0 / static_cast<double>(options.upscaleTargetFps);
            const auto nowDyn = std::chrono::steady_clock::now();
            if (nowDyn - lastChange > std::chrono::milliseconds(1200)) {
                if (frameMs > targetMs * 1.06 && dynamic > 0.34f) {
                    dynamic = std::max(0.33f, dynamic - 0.05f);
                    lastChange = nowDyn;
                } else if (frameMs < targetMs * 0.85 && dynamic < 0.99f) {
                    dynamic = std::min(1.0f, dynamic + 0.05f);
                    lastChange = nowDyn;
                }
            }
            dynamicScale = dynamic;
        } else {
            dynamic = 1.0f;
            lastChange = {};
        }
        int percent = options.renderResolution;
#ifdef __ANDROID__
        const bool adaptive = f.live && !exporting && !stage.loop.previewLevel && options.androidAdaptive &&
                              platform::AndroidFrameBudget::Available(percent, options.upscalerUserSelected,
                                                                      !options.shaderPack.empty());
        percent = androidBudget.Update(adaptive, f.javaSimulationDt, options.maxFps, percent, screen.thermal,
                                       options.androidThermalThreshold, options.androidThermalFps);
        // Without terrain the scale alone would force an offscreen pass and a full-screen copy.
        if (!f.live && !stage.loop.previewLevel && !options.upscalerUserSelected)
            percent = 100;
#endif
        const auto mode = resolution::Select(percent, options.upscalerUserSelected, options.upscaler,
                                             options.upscaleSharpness, dynamicScale, exporting);
        params.renderScale = mode.scale;
        params.upscaler = mode.upscaler;
        params.upscaleSharpness = mode.sharpness;
        if (replayStudio.Exporting()) {
            // Export resolution is independent of the live window and its performance settings.
            params.renderScale = 1.0f;
            params.upscaler = upscaler::kOff;
            params.frameGen = 1;
            params.frameGenRequested = false;
        } else {
            params.frameGen = screen.frameGen;
            params.frameGenRequested = options.frameGen != "off";
        }
        {
            const glm::mat4 handProjection =
                HandRenderer::Projection(hand::kHandFovDegrees, camera.aspect, camera.farPlane);
            std::copy_n(glm::value_ptr(handProjection), 16, params.handProjection);
            params.cameraNear = camera.nearPlane;
            params.cameraFar = camera.farPlane;
        }
    }

    void FrameParamsBuilder::FillSkyParams(FrameContext& f, const Stage& stage) {
        auto& dt = f.dt;
        auto& worldTicks = f.worldTicks;
        auto& rain = f.rain;
        auto& dimension = f.dimension;
        auto& env = f.env;
        auto& eye = f.eye;
        auto& params = f.params;
        const EffectFog effects = SightEffects(f, stage);
        params.blindness = effects.Blindness();
        params.darkness = effects.darkness;
        params.darknessPulse = effects.darknessPulse;
        // Nothing of the sky is left, only the colour of the fog.
        const bool sightless = effects.Active();
        params.sky.enabled = dimension == Dimension::Overworld && !sightless;
        std::copy_n(glm::value_ptr(env.skyColor), 3, params.sky.skyColor);
        params.sky.sunAngle = env.sunAngle;
        params.sky.moonAngle = env.moonAngle;
        params.sky.starAngle = env.starAngle;
        params.sky.rainBrightness = 1.0f - rain;
        params.sky.starBrightness = env.starBrightness;
        std::copy_n(glm::value_ptr(env.sunriseColor), 4, params.sky.sunrise);
        params.sky.moonPhase = options.BetaRendering() ? 0 : env.moonPhase;
        params.sky.darkDisc =
            eye.y < (f.live && f.live->World().Flat() ? frame::kFlatHorizonHeight : frame::kHorizonHeight);
        params.sky.customCount = 0;
        debugOverlay.state.customSky = !options.customSkies                      ? "off in options"
                                       : stage.levelRenderer.CustomSky().Empty() ? "none loaded"
                                       : !params.sky.enabled && dimension != Dimension::End
                                           ? "loaded, vanilla sky disabled here"
                                           : "loaded";
        params.sky.endSky = dimension == Dimension::End && !sightless;
        params.sky.sunTexture = params.sky.moonTexture = -1;
        if (options.customSkies && (params.sky.enabled || params.sky.endSky) &&
            !stage.levelRenderer.CustomSky().Empty()) {
            sky::Set& custom = stage.levelRenderer.CustomSky();
            const bool end = !params.sky.enabled;
            sky::Inputs skyIn;
            skyIn.worldTime = static_cast<int64_t>(worldTicks);
            constexpr float kTwoPi = 6.28318530717958647692f;
            skyIn.celestialAngle = end ? 0.0f : env.sunAngle / kTwoPi - std::floor(env.sunAngle / kTwoPi);
            skyIn.rain = end ? 0.0f : rain;
            skyIn.thunder = end ? 0.0f : f.thunder;
            skyIn.biome = f.eyeBiome;
            skyIn.eyeY = camera.y;
            skyIn.dt = dt;
            for (const sky::Draw& d : sky::Evaluate(end ? custom.endLayers : custom.layers, skyIn)) {
                if (params.sky.customCount >= SkyFrame::kMaxCustomLayers)
                    break;
                SkyFrame::CustomLayer& out = params.sky.custom[params.sky.customCount++];
                out.texture = d.texture;
                out.cubemap = d.cubemap;
                out.blend = static_cast<uint8_t>(d.blend);
                out.brightness = d.brightness;
                std::copy_n(glm::value_ptr(d.rotation), 16, out.rotation);
            }
            debugOverlay.state.customSky = custom.origin + ": " + std::to_string(custom.layers.size()) +
                                           " overworld, " + std::to_string(custom.endLayers.size()) +
                                           " end layer(s), " + std::to_string(params.sky.customCount) +
                                           " drawn now";
            if (!end) {
                params.sky.sunTexture = custom.sun.texture;
                params.sky.sunBlend = static_cast<uint8_t>(custom.sun.blend);
                params.sky.moonTexture = custom.moon.texture;
                params.sky.moonBlend = static_cast<uint8_t>(custom.moon.blend);
            }
        }
    }

    void FrameParamsBuilder::FillCloudParams(FrameContext& f, const Stage& stage) {
        auto& frameStart = f.frameStart;
        auto& env = f.env;
        auto& graphics = f.graphics;
        auto& params = f.params;
        auto& startedAt = stage.loop.startedAt;
        const glm::vec4 cloudColor = glm::round(glm::clamp(env.cloudColor, 0.0f, 1.0f) * 255.0f) / 255.0f;
        params.cloud.enabled = graphics.clouds && cloudColor.w > 0.0f;
        params.cloud.bedrock = options.BedrockRendering();
        // Bedrock emits exposed vertical faces even with fast graphics.
        params.cloud.fancy = params.cloud.bedrock || graphics.fancyClouds;
        params.cloud.rangeChunks = graphics.cloudRange;
        std::copy_n(glm::value_ptr(cloudColor), 4, params.cloud.color);
        if (params.cloud.bedrock && params.cloud.enabled) {
            std::copy_n(glm::value_ptr(env.cloudColor), 3, params.cloud.color);
            params.cloud.color[3] = 0.7f;
        }
        params.cloud.height = env.cloudHeight;
        if (options.BetaRendering() && f.dimension == Dimension::Overworld) {
            // Keep both faces off the block grid, including on flat canopies.
            params.cloud.height = 108.0f + 0.33f;
            params.cloud.color[3] = 0.8f;
        }
        params.cloud.gameTicks = params.cloud.bedrock
                                     ? f.gameSeconds * 20.0
                                     : std::chrono::duration<double>(frameStart - startedAt).count() * 20.0;
        if (!f.live && !stage.loop.preview) {
            static constexpr float kIdle[4] = {0.075f, 0.078f, 0.086f, 1.0f};
            params.sky.enabled = false;
            params.sky.endSky = false;
            params.sky.customCount = 0;
            params.cloud.enabled = false;
            std::copy_n(kIdle, 3, params.sky.skyColor);
            std::copy_n(kIdle, 4, params.fogColor);
        }
    }

    void FrameParamsBuilder::FillOverlayParams(FrameContext& f, const Stage& stage) {
        auto& params = f.params;
        params.crosshair = false;
        {
            int cw = 0, ch = 0;
            stage.renderer.FramebufferSize(cw, ch);
            params.guiScale = ui::JavaGuiScale(cw, ch, replayStudio.GuiScaleOption(cw, ch));
        }
        const bool playerEffects = !f.live || f.live->Camera().PlayerEffectsEnabled();
        params.portalOverlay = playerEffects ? view.portalTime : 0.0f;
        if (f.live && f.live->World().betaWorld)
            params.portalOverlay = BetaPortal::Opacity(params.portalOverlay);
        const glm::vec4 fade = f.live ? f.live->Camera().Tint() : glm::vec4(0.0f);
        std::copy_n(&fade[0], 4, params.screenTint);
    }

    void FrameParamsBuilder::FillTimeAndTileParams(FrameContext& f, const Stage& stage) {
        auto& frameStart = f.frameStart;
        auto& worldTicks = f.worldTicks;
        auto& params = f.params;
        auto& startedAt = stage.loop.startedAt;
        auto& frameCounter = stage.loop.frameCounter;
        {
            {
                const auto& blocks = stage.levelRenderer.Blocks();
                if (blocks.Ready() &&
                    (tileLibrary != blocks.CacheIdentity() || tileSources != blocks.TileFlagSources())) {
                    tileLibrary = blocks.CacheIdentity();
                    tileSources = blocks.TileFlagSources();
                    const auto readLiquidTiles = [&](const char* name, float& top, float& side) {
                        const auto* app = stage.levelRenderer.Blocks().LookByName(name);
                        top = app && app->top ? static_cast<float>(app->top) : -1.0f;
                        side = app && app->side ? static_cast<float>(app->side) : -1.0f;
                    };
                    const auto* portal = blocks.LookByName("minecraft:portal");
                    portalTile = portal && portal->side ? static_cast<float>(portal->side) : -1.0f;
                    readLiquidTiles("minecraft:water", waterTile, flowTile);
                    readLiquidTiles("minecraft:lava", lavaTile, lavaFlowTile);
                    std::vector<uint8_t> foliage = stage.levelRenderer.Blocks().FoliageFlags();
                    if (foliage != lastFoliage) {
                        stage.renderer.UploadTileFlags(foliage);
                        lastFoliage = std::move(foliage);
                    }
                }
            }
            params.portalTile = f.live && f.live->World().betaWorld ? portalTile : -1.0f;
            params.waterTile = waterTile;
            params.waterFlowTile = flowTile;
            params.lavaTile = lavaTile;
            params.lavaFlowTile = lavaFlowTile;
            params.heldLight = static_cast<float>(options.heldLight);
        }
        params.timeSeconds = std::chrono::duration<float>(frameStart - startedAt).count();
        params.frameIndex = static_cast<uint32_t>(frameCounter++);
        {
            int64_t day = -1;
            int tick = -1;
            if (f.live && f.live->World().GetTime(day, tick)) {
                params.worldDay = static_cast<int>(day);
                params.worldTick = tick;
            } else {
                params.worldDay = static_cast<int>(worldTicks / 24000.0);
                params.worldTick = static_cast<int>(std::fmod(worldTicks, 24000.0));
            }
        }
    }

    void FrameParamsBuilder::FillLightmapParams(FrameContext& f, const Stage& stage) {
        auto& env = f.env;
        auto& params = f.params;
        if (params.fullbright) {
            std::fill_n(params.lightmap, kLightmapBytes, uint8_t{255});
            return;
        }

        const bool bedrock = options.BedrockLighting();
        float nightVision = 0.0f;
        if (f.live && f.live->Camera().PlayerEffectsEnabled()) {
            bool active = false;
            int ticks = 0;
            for (const auto& fx : f.live->Player().EffectsAt(f.live->Movement().LastAuthTick())) {
                if (fx.id == 16 || fx.id == 26) {
                    if (!active || fx.ticks == -1 || (ticks != -1 && fx.ticks > ticks))
                        ticks = fx.ticks;
                    active = true;
                }
            }
            if (active) {
                if (bedrock)
                    nightVision = BedrockNightVision(ticks);
                else if (ticks == -1 || ticks > 200)
                    nightVision = 1.0f;
                else
                    nightVision = std::sin(static_cast<float>(ticks - 1) * 3.1415927f * 0.2f) * 0.3f + 0.7f;
            }
        }
        if (options.BetaLighting()) {
            BuildBetaLightmap(env.skyLightFactor, f.dimension == Dimension::Nether, nightVision,
                              params.lightmap);
            return;
        }
        decltype(lightmapParams) wanted;
        if (bedrock) {
            BedrockLightingInputs inputs;
            inputs.dimension = f.dimension;
            inputs.worldTicks = f.worldTicks;
            inputs.simulationTick = f.live ? f.live->Movement().LastAuthTick() : 0;
            inputs.rain = f.rain;
            inputs.thunder = f.thunder;
            inputs.brightness = options.gamma;
            inputs.nightVision = nightVision;
            if (f.live && f.live->Camera().PlayerEffectsEnabled())
                inputs.darkness = stage.loop.darkness.At(f.partial);
            inputs.partialTick = f.partial;
            inputs.lightningFlash =
                std::ranges::any_of(stage.loop.frameEntities, [](const entity::Entity& e) {
                    return e.type == "minecraft:lightning_bolt";
                });
            wanted = ResolveBedrockLightmap(inputs);
        } else {
            LightmapParams java;
            java.blockFactor = blockLight.Value() + 1.4f;
            java.skyFactor = env.skyLightFactor;
            java.skyLightColor = env.skyLightColor;
            java.ambientColor = env.ambientColor;
            java.blockLightTint = env.blockLightTint;
            java.nightVisionColor = env.nightVisionColor;
            java.nightVisionFactor = nightVision;
            java.brightness = std::max(0.0f, options.gamma - params.darkness);
            java.darknessScale = params.darknessPulse;
            wanted = java;
        }
        if (wanted != lightmapParams) {
            if (const auto* resolved = std::get_if<BedrockLightmapParams>(&wanted))
                BuildBedrockLightmap(*resolved, lightmap.data());
            else
                BuildLightmap(std::get<LightmapParams>(wanted), lightmap.data());
            lightmapParams = wanted;
        }
        std::ranges::copy(lightmap, params.lightmap);
    }
}
