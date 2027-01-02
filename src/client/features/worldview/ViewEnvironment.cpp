#include "client/features/worldview/Waterline.hpp"
#include "client/features/worldview/ViewEnvironment.hpp"
#include "client/systems/multiplayer/SessionPolicy.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/renderer/WeatherClimate.hpp"

namespace perlin::worldview {
    namespace {
        float SegmentBoxEntry(const glm::vec3& a, const glm::vec3& b, const glm::vec3& lo,
                              const glm::vec3& hi) {
            float enter = 0.0f, leave = 1.0f;
            for (int i = 0; i < 3; ++i) {
                const float d = b[i] - a[i];
                if (d == 0.0f) {
                    if (a[i] < lo[i] || a[i] > hi[i])
                        return 2.0f;
                    continue;
                }
                float t0 = (lo[i] - a[i]) / d, t1 = (hi[i] - a[i]) / d;
                if (t0 > t1)
                    std::swap(t0, t1);
                enter = std::max(enter, t0);
                leave = std::min(leave, t1);
                if (enter > leave)
                    return 2.0f;
            }
            return enter;
        }

        struct CameraBlock {
            glm::ivec3 cell;
            std::vector<physics::Box> boxes;
        };

        // The rays of one camera cross mostly the same blocks.
        const std::vector<physics::Box>& CameraBoxes(std::vector<CameraBlock>& seen,
                                                     const BlockRegistry& palette, const Level& level,
                                                     const LevelCollision& col, glm::ivec3 cell) {
            for (const CameraBlock& block : seen)
                if (block.cell == cell)
                    return block.boxes;
            physics::BlockShape shape = col.Query(cell.x, cell.y, cell.z);
            bool loaded = false;
            const std::string& name = palette.Name(level.GetBlock(cell.x, cell.y, cell.z, loaded));
            if (name.ends_with("copper_grate"))
                shape.boxes.clear();
            else if (name == "minecraft:soul_sand" || name == "minecraft:mud")
                shape.boxes = {{0, 0, 0, 1, 1, 1}};
            seen.push_back({cell, std::move(shape.boxes)});
            return seen.back().boxes;
        }

        std::optional<glm::vec3> CameraClip(std::vector<CameraBlock>& seen, const BlockRegistry& palette,
                                            const Level& level, const LevelCollision& col, glm::vec3 from,
                                            glm::vec3 to) {
            glm::ivec3 cell(static_cast<int>(std::floor(from.x)), static_cast<int>(std::floor(from.y)),
                            static_cast<int>(std::floor(from.z)));
            const glm::ivec3 last(static_cast<int>(std::floor(to.x)), static_cast<int>(std::floor(to.y)),
                                  static_cast<int>(std::floor(to.z)));
            const glm::vec3 d = to - from;
            glm::ivec3 step;
            glm::vec3 next, delta;
            for (int i = 0; i < 3; ++i) {
                step[i] = d[i] > 0.0f ? 1 : (d[i] < 0.0f ? -1 : 0);
                delta[i] = step[i] != 0 ? std::abs(1.0f / d[i]) : std::numeric_limits<float>::infinity();
                const float edge =
                    step[i] > 0 ? static_cast<float>(cell[i] + 1) : static_cast<float>(cell[i]);
                next[i] = step[i] != 0 ? (edge - from[i]) / d[i] : std::numeric_limits<float>::infinity();
            }
            for (int visited = 0; visited < 200; ++visited) {
                float best = 2.0f;
                for (const physics::Box& b : CameraBoxes(seen, palette, level, col, cell)) {
                    const glm::vec3 lo(static_cast<float>(cell.x + b.x0), static_cast<float>(cell.y + b.y0),
                                       static_cast<float>(cell.z + b.z0));
                    const glm::vec3 hi(static_cast<float>(cell.x + b.x1), static_cast<float>(cell.y + b.y1),
                                       static_cast<float>(cell.z + b.z1));
                    best = std::min(best, SegmentBoxEntry(from, to, lo, hi));
                }
                if (best <= 1.0f)
                    return from + d * best;
                if (cell == last)
                    break;
                const int axis = next.x < next.y ? (next.x < next.z ? 0 : 2) : (next.y < next.z ? 1 : 2);
                if (next[axis] > 1.0f)
                    break;
                cell[axis] += step[axis];
                next[axis] += delta[axis];
            }
            return std::nullopt;
        }
    }

    ViewEnvironment::ViewEnvironment(Deps d)
        : modHost(d.modHost), blockRegistry(d.blockRegistry), lightCache(d.lightCache),
          replayStudio(d.replayStudio), camera(d.camera), debugOverlay(d.debugOverlay),
          replayCtl(d.replayCtl), dimensionChanged(std::move(d.dimensionChanged)) {}

    void ViewEnvironment::UpdateWorldTime(FrameContext& f, const FrameLoop& loop) {
        auto& live = f.live;
        auto& worldTicks = f.worldTicks;
        worldTicks = loop.preview ? loop.previewTicks : frame::kNoonTick;
        if (live)
            live->World().GetTicks(worldTicks);
        if (replayCtl.Playing()) {
            float forcedTicks = 0;
            if (replayStudio.TimeOfDayAt(replayCtl.TimeMs(), forcedTicks))
                worldTicks = forcedTicks;
        }
        modHost.ModClientTime(worldTicks);
    }

    void ViewEnvironment::UpdateThirdPersonDistance(GameSession* live, const LevelRenderer& levelRenderer,
                                                    float dt) {
        constexpr float desired = 4.0f;
        if (camera.mode == PerspectiveMode::FirstPerson) {
            camera.thirdPersonDistance = -1.0f;
            camera.avoidanceVelocity = 0.0f;
            return;
        }
        float target = desired;
        if (live && !live->Spectator()) {
            const LevelCollision col(live->NetLevel(), &levelRenderer.Blocks());
            const glm::vec3 pivot(camera.x, camera.y, camera.z);
            const glm::vec3 dir =
                camera.mode == PerspectiveMode::ThirdPersonBack ? -camera.Direction() : camera.Direction();
            const glm::vec3 wanted = pivot + dir * desired;
            const float nearClip = Camera::kNearest;
            float best = std::numeric_limits<float>::max();
            std::vector<CameraBlock> seen;
            seen.reserve(32);
            const float room = camera.RoomForView();
            const auto look = [&](const glm::vec3& o) {
                const glm::vec3 from = pivot + o;
                if (const auto hit = CameraClip(seen, blockRegistry, live->NetLevel(), col, from, wanted + o))
                    best = std::min(std::max(nearClip, glm::length(*hit - from) - nearClip), best);
            };
            // The corners of a box around the eye, and its middle for thin things such as a fence post.
            look(glm::vec3(0.0f));
            for (int i = 0; i < 8; ++i)
                look({(i & 1) ? room : -room, (i & 2) ? room : -room, (i & 4) ? room : -room});
            target = desired < best ? desired : std::max(best, 0.0f);
        }
        camera.thirdPersonDistance = target;
        camera.avoidanceVelocity = 0.0f;
        if (target >= 0.0f)
            return;
        if (camera.thirdPersonDistance > target) {
            camera.thirdPersonDistance = target;
            camera.avoidanceVelocity = 0.0f;
        }
        constexpr float k = 4.0f;
        const float x0 = camera.thirdPersonDistance - target;
        const float a = x0 * k;
        const float b = camera.avoidanceVelocity + a;
        const float c = -k * dt;
        const float e = std::exp(c);
        camera.avoidanceVelocity = ((c * b + b) - a) * e;
        camera.thirdPersonDistance = ((dt * b) + x0) * e + target;
    }

    void ViewEnvironment::FitNearPlane(GameSession* live, const LevelRenderer& levelRenderer, float wanted) {
        camera.nearPlane = wanted;
        if (!live || wanted <= Camera::kNearest)
            return;
        // Beyond this, no block can touch the picture.
        const float reach = wanted * camera.CornerReach() + 0.01f;
        const LevelCollision col(live->NetLevel(), &levelRenderer.Blocks());
        const glm::dvec3 eye = camera.ExactEye();
        const glm::ivec3 from(glm::floor(eye - static_cast<double>(reach)));
        const glm::ivec3 to(glm::floor(eye + static_cast<double>(reach)));
        double closest = reach;
        for (int x = from.x; x <= to.x; ++x)
            for (int y = from.y; y <= to.y; ++y)
                for (int z = from.z; z <= to.z; ++z)
                    for (const physics::Box& b : col.Query(x, y, z).boxes) {
                        const glm::dvec3 cell(x, y, z);
                        const glm::dvec3 lo = cell + glm::dvec3(b.x0, b.y0, b.z0);
                        const glm::dvec3 hi = cell + glm::dvec3(b.x1, b.y1, b.z1);
                        closest = std::min(closest, glm::length(glm::clamp(eye, lo, hi) - eye));
                    }
        camera.nearPlane = camera.NearPlaneFor(wanted, static_cast<float>(closest));
    }

    void ViewEnvironment::SampleEyeEnvironment(FrameContext& f, const Stage& stage, bool samplePreview) {
        auto& frameStart = f.frameStart;
        auto& live = f.live;
        auto& underwater = f.underwater;
        auto& eyeInLava = f.eyeInLava;
        auto& eyeBiome = f.eyeBiome;
        auto& previewLevel = stage.loop.previewLevel;
        auto& handLightAt = stage.loop.handLightAt;
        auto& handSky = stage.loop.handSky;
        auto& handBlock = stage.loop.handBlock;
        const bool beta = live && live->World().betaWorld;
        bool inPortalNow = false;
        underwater = eyeInLava = false;
        const Level* eyeLevel = live ? &live->NetLevel() : (samplePreview ? previewLevel.get() : nullptr);
        if (eyeLevel) {
            const glm::vec3 e = camera.EyePosition();
            const int bx = static_cast<int>(std::floor(e.x)), by = static_cast<int>(std::floor(e.y)),
                      bz = static_cast<int>(std::floor(e.z));
            const LevelCollision col(*eyeLevel, &stage.levelRenderer.Blocks());
            const physics::BlockShape cell = col.Query(bx, by, bz);
            f.eyeInPowderSnow = cell.powderSnow;
            if (cell.fluid == 1) {
                float surface = static_cast<float>(by) + cell.fluidLevel;
                for (int k = 1; k <= 64; ++k) {
                    const auto above = col.QueryTerrain(bx, by + k, bz);
                    if (above.fluid != 1)
                        break;
                    surface = static_cast<float>(by + k) + above.fluidLevel;
                }
                underwater = BelowWaterline(surface - e.y, headUnderwater);
                waterSurfaceAbove = std::max(0.0f, surface - e.y);
            }
            if (cell.fluid == 2) {
                const float top = col.Query(bx, by + 1, bz).fluid == 2 ? 1.0f : cell.fluidLevel;
                eyeInLava = e.y < static_cast<float>(by) + top;
            }
            std::optional<BiomeWeather> serverClimate;
            const uint8_t biomeId = eyeLevel->GetBiomeWithWeather(bx, by, bz, serverClimate);
            eyeBiome = stage.levelRenderer.Tints().NameForId(biomeId);
            const bool java = live && live->Rules().fixedBiomeClimate;
            f.eyeClimate =
                ResolveWeatherClimateByName(serverClimate, &stage.levelRenderer.Tints(), eyeBiome, java);
            f.eyePrecipitation = BiomeWeatherKind(*f.eyeClimate, by, java);
            {
                const int fy = static_cast<int>(std::floor(camera.y - 1.62f));
                const int fx = static_cast<int>(std::floor(e.x)), fz = static_cast<int>(std::floor(e.z));
                if (beta) {
                    const auto eye = f.playerViewBeforeOverride ? f.playerViewBeforeOverride->position
                                                                : glm::vec3(camera.x, camera.y, camera.z);
                    const int x = static_cast<int>(std::floor(eye.x));
                    const int y = static_cast<int>(std::floor(eye.y - 1.62f));
                    const int z = static_cast<int>(std::floor(eye.z));
                    inPortalNow = col.Query(x, y, z).portal || col.Query(x, y + 1, z).portal;
                } else {
                    inPortalNow = cell.portal || col.Query(fx, fy, fz).portal;
                }
            }
        }

        headUnderwater = underwater;
        headInLava = eyeInLava;
        if (beta) {
            if (lastDimId >= 0 && lastDimId != live->World().DimensionId())
                betaPortal.Arrive();
            const double ticks = f.gameSeconds * 20.0;
            const auto tick = static_cast<int64_t>(ticks);
            if (lastPortalTick < 0 || tick < lastPortalTick)
                lastPortalTick = tick;
            // A loading stall must not charge a portal while the player is frozen.
            lastPortalTick = std::max(lastPortalTick, tick - 10);
            while (lastPortalTick < tick) {
                previousCharge = betaPortal.charge;
                betaPortal.Tick(inPortalNow);
                ++lastPortalTick;
            }
            portalTime = std::lerp(previousCharge, betaPortal.charge, static_cast<float>(ticks - tick));
        } else {
            const auto nowPortal = std::chrono::steady_clock::now();
            if (lastPortalAt == std::chrono::steady_clock::time_point{})
                lastPortalAt = nowPortal;
            const float portalDt =
                std::min(0.1f, std::chrono::duration<float>(nowPortal - lastPortalAt).count());
            lastPortalAt = nowPortal;
            if (inPortalNow && (live || previewLevel))
                portalTime = std::min(1.0f, portalTime + portalDt * 0.25f);
            else
                portalTime = std::max(0.0f, portalTime - portalDt);
        }
        if (live) {
            const int dim = live->World().DimensionId();
            const uint64_t world = live->World().Serial();
            if (session::WorldTransitionObserved(lastDimId, dim, live->Rules().respawnReplacesWorld,
                                                 lastWorldSerial, world)) {
                dimensionChanged();
            }
            lastDimId = dim;
            lastWorldSerial = world;
        }
        if (!underwater)
            waterSurfaceAbove = 0.0f;
        const bool exporting = replayStudio.Exporting();
        if ((live || previewLevel) &&
            (exporting || frameStart - handLightAt > std::chrono::milliseconds(200))) {
            handLightAt = frameStart;
            const glm::vec3 e = camera.EyePosition();
            const int bx = static_cast<int>(std::floor(e.x)), by = static_cast<int>(std::floor(e.y)),
                      bz = static_cast<int>(std::floor(e.z));
            Level& lightLevel = live ? live->NetLevel() : *previewLevel;
            lightCache.SetDeferRelight(!exporting);
            lightCache.SetUnlimited(exporting);
            const uint8_t packed =
                lightCache.At(lightLevel, bx, by, bz, frameStart, stage.levelRenderer.LightingWorkers());
            handSky = ChunkLighting::Result::Sky(packed);
            handBlock = ChunkLighting::Result::Block(packed);
            debugOverlay.state.sky = handSky;
            debugOverlay.state.block = handBlock;
        }
    }
}
