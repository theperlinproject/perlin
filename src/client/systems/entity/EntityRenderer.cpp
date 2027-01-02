#include <chrono>
#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/ActorJobs.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/actor/EntityMotion.hpp"
#include "client/systems/actor/ProjectileMotion.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include "client/systems/entity/MinecartCargo.hpp"
#include <string_view>
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/entity/NametagGlyphMesh.hpp"
#include "client/systems/actor/ClassicVisuals.hpp"
#include "client/systems/text/FontTexture.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "world/level/block/Blocks.hpp"
#include "world/movement/java/1.20.1/Physics.hpp"
#include "client/systems/entity/CapeGeometry.hpp"
#include "client/systems/entity/CapePhysics.hpp"

#include <cstdio>
#include "util/Env.hpp"
#include "util/ThreadPool.hpp"
#include "client/systems/diagnostics/FrameProfiler.hpp"
#include "util/Paths.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/actor/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/Glint.hpp"

#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"
#include "client/systems/text/TextTokens.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <atomic>
#include <map>
#include <string>
#include <unordered_set>
#include <deque>
#include <cmath>
#include <ranges>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/resources/Brand.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/sprites/ClientBadge.hpp"
#include "util/Strings.hpp"
#include "util/Angles.hpp"

namespace perlin::entity {
    using namespace std::string_view_literals;
    using attachable::Animation;
    using attachable::Pose;
    using molang::Value;

    EntityRenderer::EntityRenderer(ui::UiAssets& uiAssets, ui::McFont& font, BlockRegistry& palette,
                                   ServerPacks& packs, material::Registry& materials)
        : uiAssets(uiAssets), font(font), palette(palette), materials(materials), assets(packs, materials) {}
    EntityRenderer::~EntityRenderer() = default;

    void EntityRenderer::Initialize(RenderContext& r) {
        renderer = &r;
        decoding.Start();
    }

    const ActorLook& EntityRenderer::LookOf(const Entity& e) {
        auto& known = looks[e.javaEdition];
        const auto it = known.find(e.type);
        return it != known.end()
                   ? it->second
                   : known.emplace(e.type, ResolveActorLook(e.type, e.javaEdition)).first->second;
    }

    glm::dvec3 EntityRenderer::SeatPosition(const Entity& v, bool playerRider) {
        return SeatPosition(v, playerRider, v.pos, v.yaw);
    }

    glm::dvec3 EntityRenderer::SeatPosition(const Entity& v, bool playerRider, glm::dvec3 pos, float yaw) {
        float sx = 0, sy = 0, sz = 0;
        if (!assets.Seat(v.type, sx, sy, sz))
            sy = -0.2f;
        const double yawRad = glm::radians(static_cast<double>(yaw));
        const glm::dvec3 forward(-std::sin(yawRad), 0.0, std::cos(yawRad)),
            side(std::cos(yawRad), 0.0, std::sin(yawRad));
        const ActorLook& look = LookOf(v);
        const double lift = look.Vehicle() ? 0.1 : playerRider ? -look.playerSeatDrop : 0.0;
        return pos + side * static_cast<double>(sx) + forward * static_cast<double>(sz) +
               glm::dvec3(0.0, sy + lift, 0.0);
    }

    void EntityRenderer::ResolveSeats(std::vector<Entity>& entities, bool bedrockAnimations) {
        ridden.clear();
        for (const Entity& e : entities)
            if (e.vehicleUid != 0)
                ridden.try_emplace(e.vehicleUid, entities.size());
        // Most frames have no mounted actors. Do not allocate an index in that case.
        if (ridden.empty())
            return;
        // Only index requested vehicles, even when the lobby contains hundreds of actors.
        for (size_t i = 0; i < entities.size(); i++)
            if (auto it = ridden.find(entities[i].uniqueId); it != ridden.end())
                it->second = i;
        const bool nativePlayers = bedrock::UsePlayerPose(false, false, bedrockAnimations);
        for (Entity& e : entities) {
            if (e.vehicleUid == 0)
                continue;
            const auto it = ridden.find(e.vehicleUid);
            if (it == ridden.end() || it->second == entities.size())
                continue;
            Entity& v = entities[it->second];
            v.ridden = true;
            v.riddenByPlayer |= e.isPlayer;
            e.vehicleType = v.type;
            const ActorLook& look = LookOf(e);
            const ActorLook& vehicle = LookOf(v);
            // The server, not the chosen animations, decides where a Bedrock rider sits.
            const bool serverSeated = look.nativeActions;
            const bool playerSeated = serverSeated && e.isPlayer;
            const bool nativeRider = nativePlayers && playerSeated;
            const float mountYaw = nativePlayers ? v.BodyYaw() : v.yaw;
            const float prevMountYaw = nativePlayers ? v.PrevBodyYaw() : v.prevYaw;

            float turn = 0;
            if (e.javaSeat && (vehicle.mount == Mount::Boat || vehicle.mount == Mount::ChestBoat)) {
                const auto rider = physics::java1201::PassengerFor(e.type, e.Has(flag::Baby), e.NoBox());
                const bool chest = vehicle.mount == Mount::ChestBoat;
                const bool bamboo = v.variant == 8;
                const auto seat = *e.javaSeat;
                const auto now =
                    physics::java1201::BoatSeat(v.yaw, chest, bamboo, seat.multiple, seat.first, rider);
                const auto before =
                    physics::java1201::BoatSeat(v.prevYaw, chest, bamboo, seat.multiple, seat.first, rider);
                if (rider.animal && (seat.multiple || chest))
                    turn = e.runtimeId % 2 == 0 ? 90.f : 270.f;

                e.pos = v.pos + glm::dvec3(now[0], now[1], now[2]);
                e.prevPos = v.prevPos + glm::dvec3(before[0], before[1], before[2]);
                e.headYaw = physics::java1201::BoatRiderYaw(e.headYaw, v.yaw) + turn;
                e.prevHeadYaw = physics::java1201::BoatRiderYaw(e.prevHeadYaw, v.prevYaw) + turn;
            } else if (e.javaSeat &&
                       (vehicle.mount == Mount::Minecart || vehicle.mount == Mount::CargoMinecart)) {
                const auto rider = physics::java1201::PassengerFor(e.type, e.Has(flag::Baby), e.NoBox());
                const double height =
                    rider.shulker && vehicle.mount == Mount::Minecart ? 0.1875 : rider.offset;
                e.pos = v.pos + glm::dvec3(0, height, 0);
                e.prevPos = v.prevPos + glm::dvec3(0, height, 0);
            } else if (look.centredOnCarrier && v.isPlayer) {
                // A player acting as a projectile carrier tracks the centre of
                // primed TNT at eye level. DrawWorldBlock expects its feet.
                constexpr double halfHeight = 0.98 / 2.0;
                const glm::dvec3 offset(0, kPlayerEye - halfHeight, 0);
                e.pos = v.pos + offset;
                e.prevPos = v.prevPos + offset;
            } else {
                if (nativeRider)
                    e.riderRootYOffset = bedrock::RiderRootYOffset(v.type);
                // Servers let hidden players carry arrows and other actors, without naming a seat.
                const bool carried = serverSeated && v.isPlayer && !e.isPlayer;
                if ((serverSeated && e.riderSeatOffset) || carried) {
                    const auto seat = e.riderSeatOffset.value_or(std::array<float, 3>{});
                    e.pos = motion::BedrockRiderSeat(v.pos, v.isPlayer, mountYaw, seat, e.isPlayer);
                    e.prevPos =
                        motion::BedrockRiderSeat(v.prevPos, v.isPlayer, prevMountYaw, seat, e.isPlayer);
                } else if (!playerSeated) {
                    e.pos = SeatPosition(v, e.isPlayer, v.pos, mountYaw);
                    e.prevPos = SeatPosition(v, e.isPlayer, v.prevPos, prevMountYaw);
                }
                if (playerSeated) {
                    e.yaw = e.riderRotation.BodyYaw(mountYaw, e.headYaw, v.hasMobMotion);
                    e.prevYaw = e.riderRotation.BodyYaw(prevMountYaw, e.prevHeadYaw, v.hasMobMotion);
                } else if (e.hasMobMotion && v.hasMobMotion) {
                    e.bodyYaw = BodyWithinReach(v.bodyYaw, e.headYaw, 85.0f);
                    e.prevBodyYaw = BodyWithinReach(v.prevBodyYaw, e.prevHeadYaw, 85.0f);
                }
            }

            e.flags |= flag::Riding;
            e.onGround = true;
            if (vehicle.Vehicle() && !playerSeated) {
                e.yaw = v.yaw + turn;
                e.prevYaw = v.prevYaw + turn;
            }
        }
    }

    void EntityRenderer::ResolveTargets(std::vector<Entity>& entities, double partialTick) {
        for (Entity& e : entities) {
            if (e.targetUid == 0 || !LookOf(e).watchesTarget)
                continue;
            const auto target = std::ranges::find(entities, e.targetUid, &Entity::uniqueId);
            if (target == entities.end())
                continue;
            const double eyes = target->isPlayer ? kPlayerEye : HitBox(*target).second * 0.85;
            e.targetEye = target->InterpolatedPosition(partialTick) + glm::dvec3(0.0, eyes, 0.0);
        }
    }

    EntityRenderer::Reactions EntityRenderer::ReactionTicks(uint64_t runtimeId) const {
        const auto it = views.find(runtimeId);
        if (it == views.end() || !it->second)
            return {};
        const auto ticks = [](double seconds) {
            return static_cast<int>(std::ceil(seconds * 20.0));
        };
        const View& view = *it->second;
        return {ticks(view.hurtTimer), ticks(view.deathTime),
                view.usingSince ? ticks(view.now - *view.usingSince) : 0};
    }

    std::pair<float, float> EntityRenderer::HitBox(const Entity& e) const {
        const float scale = e.scale > 0.0f ? e.scale : 1.0f;
        if (e.javaEdition && e.NoBox())
            return {0.f, 0.f};
        if (e.boxWidth > 0.0f && e.boxHeight > 0.0f)
            return {e.boxWidth * scale, e.boxHeight * scale};
        std::pair<float, float> box;
        if (e.isPlayer) {
            box = PlayerBox(e);
        } else if (e.isItem) {
            box = {0.25f, 0.25f};
        } else {
            float w = 0.6f, h = 1.8f;
            assets.CollisionBox(e.type, w, h);
            box = {w * scale, h * scale};
        }
        if (e.boxWidth > 0.0f)
            box.first = e.boxWidth * scale;
        if (e.boxHeight > 0.0f)
            box.second = e.boxHeight * scale;
        return box;
    }

    std::shared_ptr<EntityRenderer::SkinCache> EntityRenderer::SkinFor(const attachable::Geometry& geometry,
                                                                       bool bedrockStyle) {
        // Called from frame workers while poses are built in parallel. GPU
        // resources are released on the render thread in BeginFrame.
        auto& cache = skinCache[bedrockStyle];
        const auto current = [&](const SkinCache& skin) {
            return skin.bones == geometry.bones.size() && skin.textureWidth == geometry.textureWidth &&
                   skin.textureHeight == geometry.textureHeight;
        };
        {
            std::lock_guard lock(sharedMutex);
            if (const auto known = cache.find(&geometry); known != cache.end() && current(*known->second))
                return known->second;
        }
        // Built without the lock, so that models that appear together do not wait for each other.
        auto skin = std::make_shared<SkinCache>();
        attachable::BuildSkin(geometry, true, skin->vertices, skin->boxes,
                              bedrockStyle ? attachable::BoxLayout::Bedrock : attachable::BoxLayout::Java);
        skin->bones = geometry.bones.size();
        skin->textureWidth = geometry.textureWidth;
        skin->textureHeight = geometry.textureHeight;
        std::lock_guard lock(sharedMutex);
        auto& slot = cache[&geometry];
        if (slot && current(*slot))
            return slot;
        if (slot && slot->gpu)
            retiredSkins.push_back(std::exchange(slot->gpu, 0));
        slot = std::move(skin);
        return slot;
    }

    void EntityRenderer::DropSkins() {
        skinUnsupported = false;
        for (auto& map : skinCache) {
            for (auto& [geometry, skin] : map) {
                if (renderer && skin && skin->gpu)
                    renderer->UiDestroySkin(skin->gpu);
                if (skin)
                    skin->gpu = 0;
            }
            map.clear();
        }
    }

    void EntityRenderer::PrepareAssets() {
        if (itemRenderer)
            itemRenderer->PrepareAttachables();
        const auto before = assets.Revision();
        assetsReady = assets.ConfigureAsync(uiAssets.VanillaRoot());
        if (assets.Revision() != before) {
            ClearCaches();
            warned.clear();
        }
    }

    void EntityRenderer::ResetReplayViews() {
        views.clear();
        dollViews.clear();
        handView.reset();
        packHands.reset();
        lastViewFrame = nextViewExpiry = 0;
    }

    void EntityRenderer::PlayTextures() {
        const uint64_t tick = TextureTick();
        if (!renderer || tick == playedTick)
            return;
        playedTick = tick;
        for (auto& [texture, frames, shown] : playing)
            if (frames->Write(tick, shown))
                renderer->UiUpdateTexture(texture, 0, 0, frames->animation->width, frames->animation->height,
                                          shown.data(), frames->animation->width * 4);
    }

    void EntityRenderer::ClearCaches() {
        DropSkins();
        playing.clear();
        if (renderer) {
            for (auto& [path, id] : textures)
                if (id)
                    renderer->UiDestroyTexture(id);
            for (auto& [idKey, map] : mapTextures)
                if (map.texture)
                    renderer->UiDestroyTexture(map.texture);
            for (auto& [s, id] : skinTextures)
                if (id)
                    renderer->UiDestroyTexture(id);
            for (auto& [s, id] : faceTextures)
                if (id)
                    renderer->UiDestroyTexture(id);
            for (auto& [s, id] : capeModelTextures)
                if (id)
                    renderer->UiDestroyTexture(id);
            for (auto& [s, id] : capeTextures)
                if (id)
                    renderer->UiDestroyTexture(id);
            for (auto& [tile, id] : particleTiles)
                if (id)
                    renderer->UiDestroyTexture(id);
            if (particleSheet)
                renderer->UiDestroyTexture(particleSheet);
            if (armorGlintTexture)
                renderer->UiDestroyTexture(armorGlintTexture);
            for (uint32_t m : pendingMeshes)
                renderer->UiDestroyMesh(m);
        }
        tagLayouts.clear();
        particleTiles.clear();
        particleBatchPool.Clear();
        particleIdleFrames = 0;
        particleSheet = 0;
        armorGlintTexture = 0;
        particleSheetTried = false;
        decoding.Clear();
        textures.clear();
        mapTextures.clear();
        skinTextures.clear();
        faceTextures.clear();
        capeTextures.clear();
        capeModelTextures.clear();
        pendingMeshes.clear();
        views.clear();
        dollViews.clear();
        handView.reset();
        packHands.reset();
        looks = {};
        lastViewFrame = nextViewExpiry = 0;
        blockEntityPieces.entries.clear();
        menuBlockEntityPieces.entries.clear();
        skinGeometry.clear();
        for (auto& cache : voxelGeometry)
            cache.clear();
        skinOwners.clear();
        capeFrame.clear();
        capeModelFrame.clear();
        for (auto& geometry : orbGeometry)
            geometry = {};
    }

    void EntityRenderer::ForgetSkinGeometry(const attachable::Geometry* geometry) {
        for (auto& map : skinCache) {
            const auto it = map.find(geometry);
            if (it == map.end())
                continue;
            if (renderer && it->second && it->second->gpu)
                renderer->UiDestroySkin(it->second->gpu);
            if (it->second)
                it->second->gpu = 0;
            map.erase(it);
        }
    }

    void EntityRenderer::PruneSkinCaches() {
        for (auto it = skinOwners.begin(); it != skinOwners.end();) {
            if (!it->second.expired()) {
                ++it;
                continue;
            }
            const uint64_t serial = it->first;
            capeFrame.erase(serial);
            capeModelFrame.erase(serial);
            for (auto* cache : {&skinTextures, &faceTextures, &capeTextures, &capeModelTextures}) {
                const auto texture = cache->find(serial);
                if (texture != cache->end()) {
                    if (texture->second)
                        renderer->UiDestroyTexture(texture->second);
                    cache->erase(texture);
                }
            }
            if (const auto geometry = skinGeometry.find(serial); geometry != skinGeometry.end()) {
                geometry->second.value.ForEach([&](const auto& g) {
                    ForgetSkinGeometry(&g);
                });
                skinGeometry.erase(geometry);
            }
            for (auto& cache : voxelGeometry)
                if (const auto geometry = cache.find(serial); geometry != cache.end()) {
                    ForgetSkinGeometry(&geometry->second.value);
                    cache.erase(geometry);
                }
            it = skinOwners.erase(it);
        }
    }

    void EntityRenderer::Shutdown() {
        ClearCaches();
        decoding.Shutdown();
        renderer = nullptr;
    }

    uint32_t EntityRenderer::TextureFor(const Entity& e, const std::string& key) {
        if (e.isPlayer && e.skin) {
            const SkinData& s = *e.skin;
            if (key == "default" && s.skinWidth > 0) {
                auto& id = skinTextures[s.serial];
                if (!id)
                    id = renderer->UiCreateTexture(s.skinWidth, s.skinHeight, s.skinRgba.data(), false);
                return id;
            }
            if (key == "persona_face" && s.face) {
                auto& id = faceTextures[s.serial];
                if (!id)
                    id = renderer->UiCreateTexture(s.face->width, s.face->height, s.face->rgba.data(), false,
                                                   s.face->frames > 1);
                return id;
            }
            if ((key == "cape" || key == "capemodel") && s.capeWidth > 0 && s.capeHeight > 0) {
                const bool model = key == "capemodel";
                auto& id = (model ? capeModelTextures : capeTextures)[s.serial];
                const size_t size = static_cast<size_t>(s.capeWidth) * s.capeHeight * 4;
                const uint8_t* pixels = s.capeRgba.data();
                if (s.capeFrames && s.capeFrames->size() >= size) {
                    using namespace std::chrono;
                    const auto time =
                        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
                    const auto frame = static_cast<size_t>(time / 100) % (s.capeFrames->size() / size);
                    auto& last = (model ? capeModelFrame : capeFrame)[s.serial];
                    if (id && last == frame)
                        return id;
                    last = frame;
                    pixels = s.capeFrames->data() + frame * size;
                } else if (id || s.capeRgba.size() < size) {
                    return id;
                }
                std::vector<uint8_t> swapped;
                if (model) {
                    swapped.assign(pixels, pixels + size);
                    const int sc = std::max(1, s.capeWidth / 64);
                    for (int y = sc; y < 17 * sc && y < s.capeHeight; y++)
                        for (int x = 0; x < 10 * sc && 12 * sc + x < s.capeWidth; x++) {
                            const size_t a = (static_cast<size_t>(y) * static_cast<size_t>(s.capeWidth) +
                                              static_cast<size_t>(sc + x)) *
                                             4;
                            const size_t b = (static_cast<size_t>(y) * static_cast<size_t>(s.capeWidth) +
                                              static_cast<size_t>(12 * sc + x)) *
                                             4;
                            for (int c = 0; c < 4; c++)
                                std::swap(swapped[a + static_cast<size_t>(c)],
                                          swapped[b + static_cast<size_t>(c)]);
                        }
                    pixels = swapped.data();
                }
                if (!id)
                    id = renderer->UiCreateTexture(s.capeWidth, s.capeHeight, pixels, false);
                else
                    renderer->UiUpdateTexture(id, 0, 0, s.capeWidth, s.capeHeight, pixels, s.capeWidth * 4);
                return id;
            }
        }
        if (e.isPlayer && key == "default") {
            const std::string path =
                e.skin && e.skin->slim ? "textures/entity/alex" : "textures/entity/steve";
            auto it = textures.find(path);
            if (it == textures.end()) {
                Texture t;
                uint32_t id = 0;
                if (uiAssets.Image(path, t) && t.width > 0)
                    id = renderer->UiCreateTexture(t.width, t.height, t.pixels.data(), false);
                it = textures.emplace(path, id).first;
            }
            return it->second;
        }
        return 0;
    }

    namespace {
        double gEntityProf[7] = {};
        // Summed across frame workers: CPU spent building poses, and how many.
        std::atomic<uint64_t> gPoseNs{0}, gPoseBuilds{0};
        int gEntityProfFrames = 0;
        bool EntityProfileEnabled() {
            return diagnostics::Profile().enabled;
        }
        struct EntityProfileScope {
            explicit EntityProfileScope(int index) : index(index), enabled(EntityProfileEnabled()) {
                if (enabled)
                    start = std::chrono::steady_clock::now();
            }
            ~EntityProfileScope() {
                if (enabled)
                    gEntityProf[index] +=
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                            .count();
            }
            int index;
            bool enabled;
            std::chrono::steady_clock::time_point start;
        };
    }

    bool EntityRenderer::BeginFrame() {
        if (!renderer)
            return false;
        decoding.BeginFrame();
        PlayTextures();
        PruneSkinCaches();
        for (uint32_t skin : std::exchange(retiredSkins, {}))
            renderer->UiDestroySkin(skin);
        for (uint32_t mesh : pendingMeshes)
            renderer->UiDestroyMesh(mesh);
        pendingMeshes.clear();
        const std::string& root = uiAssets.VanillaRoot();
        if (root.empty() || !assetsReady)
            return false;
        drawn = considered = unrenderable = culled = 0;
        if (itemRenderer)
            itemRenderer->BeginWorldItems();
        tags.clear();
        return true;
    }

    // Models of servers can be far larger than the hit box, and a model that was never built could be too.
    EntityRenderer::ActorReach EntityRenderer::DrawnReach(const Entity& e, const PreparedActor& actor) const {
        constexpr float kUnbuilt = 4.0f;
        const auto [w, h] = e.isItem ? std::pair(0.5f, 0.5f) : HitBox(e);
        const float r = std::max(w, h) * 0.5f + 0.75f + (e.isItem ? 0.0f : 0.5f * h);
        ActorReach reach{r, 0.5f, std::max(h, 0.5f) + r};
        if (e.isItem || actor.look->model != ActorModel::Rig)
            return reach;
        const bool built = !actor.view->cachedLayers.empty();
        const ActorReach model = built ? ReachOf(e, actor, true) : ActorReach{kUnbuilt, kUnbuilt, kUnbuilt};
        reach.around = std::max(reach.around, model.around);
        reach.below = std::max(reach.below, model.below);
        reach.above = std::max(reach.above, model.above);
        return reach;
    }

    bool EntityRenderer::BehindBlocks(const Entity& e, const PreparedActor& actor, const FrameIn& in) const {
        if (!in.behindBlocks || !actor.view || e.isSelf || e.isItem || actor.hidden || actor.style ||
            actor.plugin != PluginCull::Actor::Draw || actor.look->model != ActorModel::Rig)
            return false;
        // Only a model that was built once tells how large it is.
        const View& v = *actor.view;
        if (!v.init || v.cachedLayers.empty())
            return false;
        constexpr double kMargin = 0.2; // moves and swings until it is asked again
        const auto reach = ReachOf(e, actor, true);
        const double around = reach.around + kMargin;
        const glm::dvec3 lo = v.pos - glm::dvec3(around, reach.below + kMargin, around);
        const glm::dvec3 hi = v.pos + glm::dvec3(around, reach.above + kMargin, around);
        if (in.frustum && !in.frustum->Visible(static_cast<float>(lo.x), static_cast<float>(lo.y),
                                               static_cast<float>(lo.z), static_cast<float>(hi.x),
                                               static_cast<float>(hi.y), static_cast<float>(hi.z)))
            return false;
        return in.behindBlocks(e.runtimeId, lo, hi);
    }

    EntityRenderer::ActorVisibility EntityRenderer::CheckActorVisibility(const Entity& e,
                                                                         const PreparedActor& actor,
                                                                         const FrameIn& in) const {
        const glm::dvec3& pos = actor.view->pos;
        const glm::dvec3 delta = pos - in.camera;
        ActorVisibility visibility;
        visibility.distanceSquared = glm::dot(delta, delta);
        visibility.tooFar = visibility.distanceSquared > static_cast<double>(in.maxDistance) * in.maxDistance;
        if (visibility.tooFar || !in.frustum || (e.isSelf && in.firstPerson))
            return visibility;
        const ActorReach reach = visibility.reach = DrawnReach(e, actor);
        const glm::vec3 at(pos);
        visibility.outsideFrustum =
            !in.frustum->Visible(at.x - reach.around, at.y - reach.below, at.z - reach.around,
                                 at.x + reach.around, at.y + reach.above, at.z + reach.around);
        return visibility;
    }

    bool EntityRenderer::InUnreachedSection(const Entity& e, const PreparedActor& actor,
                                            const ActorReach& reach, const FrameIn& in) {
        if (!in.sectionReached || e.isSelf || e.isPlayer || !e.nameTag.empty() || actor.look->predictedFlight)
            return false;
        const auto section = [](double position) {
            return static_cast<int>(std::floor(static_cast<float>(position))) >> 4;
        };
        // Feet on a path or a carpet can stand in the section of the ground, which no view reaches.
        const glm::dvec3& pos = actor.view->pos;
        for (int y = section(pos.y - reach.below); y <= section(pos.y + reach.above); ++y)
            for (int z = section(pos.z - reach.around); z <= section(pos.z + reach.around); ++z)
                for (int x = section(pos.x - reach.around); x <= section(pos.x + reach.around); ++x)
                    if (in.sectionReached(x, y, z))
                        return false;
        return true;
    }

    void EntityRenderer::QueueBlobShadow(const Entity& e, const ActorLook& look, const View& v,
                                         bool modelHidden, const FrameIn& in) {
        if (!in.blobShadows || modelHidden || e.spectator || e.Has(flag::Invisible) || !look.blobShadow ||
            e.NoBox() || (e.isSelf && in.firstPerson))
            return;
        if (e.isItem) {
            DrawShadow(v.pos, 0.15f, 0.75f, in);
        } else if (!e.dying || v.deathTime < v.deathSeconds - 0.1f) {
            const float scale = e.scale > 0 ? e.scale : 1.0f;
            const auto hb = HitBox(e);
            DrawShadow(v.pos, std::min(hb.first / scale, 1.4f) * 0.8f * scale, 1.0f, in);
        }
    }

    void EntityRenderer::QueueNameTag(const Entity& e, const ActorLook& look, const View& v,
                                      const FrameIn::ModStyle* style, double distanceSquared,
                                      const FrameIn& in) {
        const bool java = bool(in.javaNameTag);
        const FrameIn::ModTag* mod = in.modTag ? in.modTag(e) : nullptr;
        const bool renamed = mod && !mod->text.empty();
        if (mod && mod->hidden)
            return;
        const bool pointed = in.pointedEntity == e.runtimeId;
        const bool shown = e.ShowsName(pointed) || (style && style->nameTag == 2 && !e.HiddenByMetadata());
        if (!in.nametags || e.isItem || e.dying || e.spectator || (!java && !renamed && !shown) ||
            (e.isSelf && (in.firstPerson || (!in.ownNametag && !(mod && mod->self)))))
            return;
        double range = java ? (e.Has(flag::Sneaking) ? 32. : 64.) : (renamed ? 64. : e.nameTagDistance);
        if (in.pluginCull && in.pluginCull->nameTagRange >= 0.0f)
            range = in.pluginCull->nameTagRange;
        if (distanceSquared >= range * range)
            return;
        std::optional<std::string> javaLabel;
        if (java)
            javaLabel = in.javaNameTag(e, pointed, distanceSquared < 100., ridden.contains(e.uniqueId));
        if (java && !javaLabel && !renamed)
            return;
        const std::string_view label = renamed                         ? std::string_view(mod->text)
                                       : style && style->nameTag == 1  ? std::string_view{}
                                       : style && style->nameTag == 2  ? std::string_view(style->nameText)
                                       : java                          ? std::string_view(*javaLabel)
                                       : e.isSelf && e.nameTag.empty() ? std::string_view(e.name)
                                                                       : std::string_view(e.nameTag);
        if (label.empty())
            return;
        const auto hb = HitBox(e);
        Tag t;
        t.runtimeId = e.runtimeId;
        t.text = java ? std::string(label) : ui::ExpandTextTokens(std::string(label));
        // Scores show from near and not over somebody who carries a rider.
        constexpr double scoreRange = 10.0;
        if (!java && !renamed && !e.scoreTag.empty() && (!style || style->nameTag == 0) &&
            distanceSquared < scoreRange * scoreRange && !ridden.contains(e.uniqueId) &&
            t.text != e.scoreTag && !t.text.ends_with("\n" + e.scoreTag) &&
            !t.text.ends_with("\n§r" + e.scoreTag))
            t.text += "\n§r" + e.scoreTag;
        // Servers float texts with an actor whose box they sent as nothing. The model it has does not count.
        const bool noHeight = !java && e.boxSent && e.boxHeight == 0.0f;
        const double labelHeight =
            noHeight || (java && look.labelAtSentHeight && e.boxSent) ? e.boxHeight : hb.second;
        t.at = v.pos + glm::dvec3(0.0, labelHeight + 0.5, 0.0);
        t.sneaking = e.Has(flag::Sneaking);
        if (java && t.sneaking)
            t.at.y -= 0.25;
        if (mod) {
            t.at.y += mod->dy;
            t.scale = mod->scale;
            t.background = mod->background;
        }
        if (in.perlinBadges && e.isPlayer &&
            (e.isSelf ? in.ownPerlinBadge : e.skin && brand::IsPerlinSkinId(e.skin->skinId)))
            t.badgeName = e.name.empty() ? std::string(" ") : e.name;
        tags.push_back(std::move(t));
    }

    void EntityRenderer::SetPackLightAt(const glm::dvec3& at, const FrameIn& in) {
        if (renderer->JavaPackDrawing() && in.lightLevels) {
            const glm::ivec2 l = in.lightLevels(at);
            itemRenderer->SetPackLight(l.x, l.y);
        }
    }

    void EntityRenderer::DrawBlockEntity(const Entity& e, const ActorLook& look, const View& v,
                                         const FrameIn& in) {
        ui::HudItem item;
        const bool tnt = look.model == ActorModel::PrimedTnt;
        if (tnt) {
            item.name = "minecraft:tnt";
        } else {
            const uint16_t local = palette.Intern(e.variant);
            item.name = palette.Name(local);
            item.blockRuntimeId = e.variant;
        }
        item.count = 1;
        if (item.name.empty() || item.name == "minecraft:air")
            return;
        const glm::dvec3 centre = v.pos + glm::dvec3(0.0, 0.5, 0.0);
        glm::vec3 light(1.0f);
        if (in.light)
            light = in.light(centre);
        float scale = 1.0f, whiteFlash = 0.0f;
        if (tnt) {
            const float left =
                std::max(0.0f, e.fuseTicks >= 0 ? static_cast<float>(e.fuseTicks) - in.partialTick
                                                : 80.0f - static_cast<float>((in.time - v.born) * 20.0));
            scale = classic::TntScale(left);
            if (anim::ClassicThirdPerson(in.bedrockAnimations))
                whiteFlash = classic::TntFlash(left);
            else if (classic::TntFlash(left) > 0.0f)
                light = glm::min(light * 1.8f + glm::vec3(0.35f), glm::vec3(2.0f));
        }
        SetPackLightAt(centre, in);
        itemRenderer->SetPackEntity(e.type.c_str());
        if (!tnt)
            itemRenderer->SetTerrainFaces(in.terrainFaces);
        itemRenderer->DrawWorldBlock(item, v.pos, scale, light, whiteFlash);
        itemRenderer->SetTerrainFaces({});
        itemRenderer->SetPackEntity(nullptr);
        itemRenderer->SetPackLight(-1, -1);
        drawn++;
    }

    void EntityRenderer::DrawCargo(const Entity& e, const ActorLook& look, const View& v, const FrameIn& in) {
        if (look.cargo.empty() || !itemRenderer || v.cachedLayers.empty() ||
            v.cachedLayers.front().bones.empty())
            return;
        ui::HudItem item;
        item.name = look.cargo;
        item.count = 1;
        // The block shakes and tilts with the first bone, the floor of the cart.
        glm::mat4 cart = glm::translate(glm::mat4(1.0f), glm::vec3(v.pos));
        cart = glm::rotate(cart, glm::radians(-v.yaw), glm::vec3(0, 1, 0));
        cart = glm::scale(cart, glm::vec3(1, 1, -1) * v.cachedScale / 16.0f) *
               v.cachedLayers.front().bones.front();
        const glm::dvec3 centre = v.pos + glm::dvec3(0.0, 1.0, 0.0);
        SetPackLightAt(centre, in);
        itemRenderer->SetPackEntity(e.type.c_str());
        itemRenderer->DrawWorldBlock(item, cart * CargoCell(look.cargoHeight),
                                     in.light ? in.light(centre) : glm::vec3(1.0f));
        itemRenderer->SetPackEntity(nullptr);
        itemRenderer->SetPackLight(-1, -1);
    }

    void EntityRenderer::DrawDroppedItem(const Entity& e, View& v, const FrameIn& in) {
        static thread_local ui::HudItem item;
        item.name = e.itemName;
        item.headTexture = e.itemHeadTexture;
        item.count = e.itemCount;
        item.aux = e.itemAux;
        item.blockRuntimeId = e.itemBlock;
        item.maxDamage = ui::MaxDurability(e.itemName);
        item.enchanted = e.itemEnchanted;
        item.trim = e.itemTrim;
        const glm::dvec3 centre = v.pos + glm::dvec3(0.0, 0.5, 0.0);
        glm::vec3 light(1.0f);
        if (in.light)
            light = in.light(centre);
        SetPackLightAt(centre, in);
        itemRenderer->SetPackEntity("minecraft:item");
        const float age = static_cast<float>((in.time - v.born) * 20.0);
        std::optional<HandRenderer::LyingItem> lying;
        if (in.itemPhysics) {
            ItemPhysics physics = *in.itemPhysics;
            physics.spinSpeed *= in.itemTune.speed;
            physics.motionInfluence *= in.itemTune.speed;
            v.tumble.advance(physics, static_cast<float>(std::hypot(e.vel.x, e.vel.z)), !e.onGround,
                             in.paused ? v.tumble.at : in.time);
            lying = {v.tumble.spin, v.tumble.sway, in.itemPhysics->yOffset};
        }
        glm::dvec3 feet = v.pos;
        if (in.itemTune.bounce > 0.0f)
            feet.y += v.tumble.hop(!e.onGround, in.time, in.itemTune.bounce);
        itemRenderer->DrawWorldItem(item, feet, lying ? age : age * in.itemTune.speed, e.runtimeId, light,
                                    (e.scale > 0.0f ? e.scale : 1.0f) * in.itemTune.scale, lying);
        itemRenderer->SetPackEntity(nullptr);
        itemRenderer->SetPackLight(-1, -1);
        drawn++;
    }

    void EntityRenderer::DrawExperienceOrb(const Entity& e, const ActorLook& look, const View& v,
                                           const FrameIn& in) {
        const double age = (in.time - v.born) * 20.0;
        View facing = v;
        facing.yaw = 180.0f;
        Layer layer;
        layer.texture = "textures/entity/experience_orb";
        const int icon = std::clamp(e.variant, 0, 10);
        auto& geometry = orbGeometry[icon];
        if (geometry.quads.empty()) {
            Texture atlas;
            if (uiAssets.Image(layer.texture, atlas))
                geometry.quads = attachable::ExtrudeSprite(atlas, (icon % 4) * atlas.width / 4,
                                                           (icon / 4) * atlas.height / 4, atlas.width / 4,
                                                           atlas.height / 4, 4.8f, 4.8f, 1.2f);
        }
        layer.quads.swap(geometry.quads);
        layer.quadSphere = &geometry.sphere;
        facing.yaw = static_cast<float>(age * 2.0 + (e.runtimeId % 360) * 137.0);
        const float t = static_cast<float>(age) * 0.5f;
        layer.tint[0] = (std::sin(t) + 1.0f) * 0.5f;
        layer.tint[1] = 1.0f;
        layer.tint[2] = (std::sin(t + 4.1887903f) + 1.0f) * 0.1f;
        layer.tint[3] = 128.0f / 255.0f;
        layer.translucent = true;
        layer.material.blend = MaterialInfo::Blend::Alpha;
        layer.material.emissive = 2;
        layer.material.hurtTint = false;
        Draw(e, look, facing, std::span<const Layer>(&layer, 1), 1.0f, in);
        layer.quads.swap(geometry.quads);
        drawn++;
    }

    void EntityRenderer::DrawStyledLayers(const Entity& e, const ActorLook& look, const View& v,
                                          const std::vector<Layer>& layers, float scale,
                                          const FrameIn::ModStyle* style, const FrameIn& in) {
        EntityProfileScope profile(1);
        Draw(e, look, v, layers, scale, in, style);
    }

    double EntityRenderer::LayerReuseSeconds(const Entity& e, double dist2) {
        if (e.dying || e.Has(flag::Riding))
            return 0.0;
        return dist2 > 80.0 * 80.0   ? 0.066
               : dist2 > 48.0 * 48.0 ? 0.033
               : dist2 > 24.0 * 24.0 ? 0.016
               : dist2 > 16.0 * 16.0 ? 0.008
                                     : 0.0035;
    }

    bool EntityRenderer::WarnOnce(const std::string& key) {
        std::lock_guard lock(sharedMutex);
        auto& seen = warned[key];
        return !std::exchange(seen, true);
    }

    static bool CrowdEligible(const Entity& e, const ActorLook& look, const EntityRenderer::FrameIn& in) {
        if (e.isSelf || !look.crowdPose || in.replay || e.dying || e.sleeping || e.crawling || e.spectator ||
            e.vehicleUid || e.emote.id != emotes::Id::None ||
            e.Has(flag::Riding | flag::Gliding | flag::Swimming | flag::SpinAttack | flag::UsingItem) ||
            !e.serverAnimations.empty() || !e.molangVariables.empty() || !e.mainHandHeadTexture.empty() ||
            !e.offHandHeadTexture.empty() ||
            (in.attachedMeshes &&
             std::ranges::any_of(*in.attachedMeshes,
                                 [&](const auto& a) {
                                     return a.spring && (a.entity ? a.entity == e.runtimeId : e.isSelf);
                                 })) ||
            (in.modBones && in.modBones->contains(e.runtimeId)) ||
            (in.modVariables && in.modVariables->contains(e.isSelf ? 0 : e.runtimeId)) ||
            (in.watches && in.watches->contains(e.isSelf ? 0 : e.runtimeId)))
            return false;
        return std::ranges::all_of(e.armor, [](const auto& item) {
            return item.empty() || item == "minecraft:air";
        });
    }

    bool EntityRenderer::PoseReusable(const Entity& e, const ActorLook& look, const View& v,
                                      const FrameIn& in, double dist2) const {
        const uint64_t skinSerial = e.skin ? e.skin->serial : 0;
        const bool classic = anim::ClassicThirdPerson(in.bedrockAnimations);
        const bool builtinPlayer = e.isPlayer && in.bedrockAnimations && !classic;
        if (v.cachedLayers.empty() || v.cachedClassic != classic || v.cachedSkinSerial != skinSerial ||
            v.cachedBuiltinPlayer != builtinPlayer || v.cachedVariant != e.variant ||
            v.cachedMarkVariant != e.markVariant)
            return false;
        if (in.paused)
            return true;
        const double age = in.time - v.cacheTime;
        if (!in.poseRates.empty() && !e.isSelf && !in.replay && age >= 0) {
            double seconds = 0;
            for (const auto& rate : in.poseRates)
                if (dist2 >= rate.distanceSquared && (rate.type.empty() || rate.type == e.type))
                    seconds = std::max(seconds, rate.seconds);
            if (age < seconds) {
                posesKept.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
        }
        if (e.isPlayer && look.nativeActions && !in.replay && !e.isSelf) {
            const bool eligible = v.attackTime == 0 && !v.usingSince && CrowdEligible(e, look, in);
            if (eligible != v.crowdPose.valid)
                return false;
            if (eligible) {
                if (!v.crowdPose.Matches(e, in.capePhysics))
                    return false;
                if (builtinPlayer || (dist2 > 36 && dist2 <= 48 * 48))
                    return SamePoseSample(e.runtimeId, dist2, v.cacheTime, in.time);
            } else if (builtinPlayer) {
                return false;
            }
        } else if (builtinPlayer) {
            return false;
        }
        if (age < 0)
            return false;
        const double reuseFor = LayerReuseSeconds(e, dist2);
        return reuseFor > 0.0 && age < reuseFor;
    }

    bool EntityRenderer::AdvanceActor(const Entity& e, PreparedActor& actor, const FrameIn& in) {
        View& v = *actor.view;
        AdvanceView(e, v, in);
        actor.visibility = CheckActorVisibility(e, actor, in);
        if ((actor.hidden && !actor.equipment) || actor.visibility.tooFar ||
            actor.visibility.outsideFrustum || e.isItem || actor.look->model != ActorModel::Rig ||
            (actor.style && actor.style->hidden) || actor.plugin != PluginCull::Actor::Draw ||
            actor.behindBlocks)
            return false;
        if (!PoseReusable(e, *actor.look, v, in, actor.visibility.distanceSquared))
            return true;
        actor.pose = PreparedActor::Pose::Reuse;
        return false;
    }

    static float MicrosecondsSince(std::chrono::steady_clock::time_point start) {
        return std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - start).count();
    }

    void EntityRenderer::PrebuildActor(const Entity& e, PreparedActor& actor, const FrameIn& in) {
        View& v = *actor.view;
        const auto start = std::chrono::steady_clock::now();
        posesBuilt.fetch_add(1, std::memory_order_relaxed);
        actor.pose = Build(e, v, in, v.cachedLayers, actor.scale) ? PreparedActor::Pose::Built
                                                                  : PreparedActor::Pose::Failed;
        if (!skinUnsupported && !renderer->JavaPackDrawing())
            for (const Layer& layer : v.cachedLayers)
                if (layer.skin && !layer.bones.empty())
                    layer.MeasureSkin();
        v.poseMicroseconds = MicrosecondsSince(start);
        if (EntityProfileEnabled()) {
            gPoseNs.fetch_add(static_cast<uint64_t>(v.poseMicroseconds * 1000.0f), std::memory_order_relaxed);
            gPoseBuilds.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void EntityRenderer::DrawModelEntity(const Entity& e, const PreparedActor& actor, double distanceSquared,
                                         const FrameIn& in) {
        const ActorLook& look = *actor.look;
        View& v = *actor.view;
        auto& layers = v.cachedLayers;
        if (actor.pose == PreparedActor::Pose::Reuse ||
            (actor.pose == PreparedActor::Pose::Unchecked && PoseReusable(e, look, v, in, distanceSquared))) {
            DrawStyledLayers(e, look, v, layers, v.cachedScale, actor.style, in);
            drawn++;
            return;
        }
        const uint64_t skinSerial = e.skin ? e.skin->serial : 0;
        const bool classic = anim::ClassicThirdPerson(in.bedrockAnimations);
        const bool builtinPlayer = e.isPlayer && in.bedrockAnimations && !classic;
        float scale = actor.scale;
        bool built = actor.pose == PreparedActor::Pose::Built;
        if (actor.pose == PreparedActor::Pose::Unchecked) {
            EntityProfileScope profile(0);
            posesBuilt.fetch_add(1, std::memory_order_relaxed);
            const auto start = std::chrono::steady_clock::now();
            built = Build(e, v, in, layers, scale);
            v.poseMicroseconds = MicrosecondsSince(start);
        }
        if (!built) {
            layers.clear();
            v.cacheTime = 0;
            unrenderable++;
            if (assets.Current() && WarnOnce("build:" + e.type)) {
                Log("entity", "cannot render {}{}", e.type,
                    (assets.Entity(e.type, builtinPlayer) ? " (no usable layer)" : " (no definition)"));
            }
            return;
        }
        DrawStyledLayers(e, look, v, layers, scale, actor.style, in);
        v.crowdPose.valid = false;
        if (e.isPlayer && v.attackTime == 0 && !v.usingSince && CrowdEligible(e, look, in))
            v.crowdPose.Capture(e, in.capePhysics);
        v.cachedScale = scale;
        v.cachedSkinSerial = skinSerial;
        v.cachedVariant = e.variant;
        v.cachedMarkVariant = e.markVariant;
        v.cachedClassic = classic;
        v.cachedBuiltinPlayer = builtinPlayer;
        v.cacheTime = in.time;
        drawn++;
    }

    EntityRenderer::PreparedActor EntityRenderer::PrepareActor(const Entity& e, const ActorLook& look,
                                                               const FrameIn& in) {
        const bool shadowOnlySelf = e.isSelf && in.firstPerson;
        const bool modelHidden = PlayerModelHidden(e.flags, e.scale, e.isPlayer, in.spectatorView);
        const auto equipped = [](const auto& item) {
            return !item.empty() && item != "minecraft:air";
        };
        const bool skinAttachables = !e.isPlayer || !e.skin || e.skin->enableAttachables;
        const bool armorVisible = skinAttachables && (!e.isPlayer || !e.skin || !e.skin->hideArmor);
        const auto heldVisible = [&](const std::string& item) {
            if (!equipped(item))
                return false;
            if (skinAttachables || !itemRenderer)
                return true;
            std::lock_guard lock(itemMutex);
            return !itemRenderer->HasBedrockAttachable(item);
        };
        const bool hasEquipment = modelHidden && ((heldVisible(e.mainHand) || heldVisible(e.offHand)) ||
                                                  (armorVisible && std::ranges::any_of(e.armor, equipped)));
        // The layer renderer hides the body but still draws armor and held items.
        // A zero-scale hologram must never become visible through its equipment.
        const bool equipmentVisible = !e.isItem && !shadowOnlySelf &&
                                      RenderHiddenEquipment(e.flags, e.scale, hasEquipment, e.spectator);
        if (modelHidden && !equipmentVisible) {
            const bool namePossible =
                in.nametags &&
                (in.javaNameTag
                     ? (e.isPlayer || (look.labelWhileHidden && e.alwaysShowNameTag.value_or(false)))
                     : (e.ShowsName(in.pointedEntity == e.runtimeId) && !e.nameTag.empty()));
            if (!namePossible)
                return {};
        }
        if (look.WallHung())
            return {nullptr, &look, modelHidden, equipmentVisible};
        auto& slot = views[e.runtimeId];
        if (!slot)
            slot = std::make_unique<View>();
        return {slot.get(), &look, modelHidden, equipmentVisible, in.modStyle ? in.modStyle(e) : nullptr};
    }

    void EntityRenderer::RenderEntity(const Entity& e, const FrameIn& in, const PreparedActor& actor,
                                      bool advanced) {
        const bool shadowOnlySelf = e.isSelf && in.firstPerson;
        const bool hiddenSelf = shadowOnlySelf && (!in.selfShadow || e.spectator);
        if (!hiddenSelf) {
            shadowOnlyPass = shadowOnlySelf;
            considered++;
        }
        const bool modelHidden = actor.hidden, equipmentVisible = actor.equipment;
        if (!actor.view) {
            if (actor.plugin != PluginCull::Actor::Draw)
                return;
            if (actor.look && actor.look->model == ActorModel::ItemFrame)
                DrawItemFrame(e, in);
            else if (actor.look && !modelHidden)
                DrawPainting(e, in);
            return;
        }
        const ActorLook& look = *actor.look;
        View& v = *actor.view;
        v.lastSeen = in.time;
        if (shadowOnlySelf)
            v.hurtTimer = 0.0f;
        // the hidden first-person body keeps being tracked so pose transitions are current in third person
        if (!advanced && !(in.paused && v.init))
            Track(e, v, in);
        if (hiddenSelf) {
            v.hurtSerial = e.hurtSerial;
            v.hurtTimer = 0.0f;
            return;
        }
        const FrameIn::ModStyle* style = actor.style;
        if ((style && style->hidden) || actor.plugin == PluginCull::Actor::Hide)
            return;
        if (e.dying && v.deathTime >= v.deathSeconds)
            return;
        const ActorVisibility visibility = advanced ? actor.visibility : CheckActorVisibility(e, actor, in);
        if (visibility.tooFar)
            return;
        if (visibility.outsideFrustum || (in.frustum && InUnreachedSection(e, actor, visibility.reach, in))) {
            culled++;
            return;
        }
        const bool pluginHides = actor.plugin != PluginCull::Actor::Draw;
        QueueBlobShadow(e, look, v, modelHidden || pluginHides, in);
        QueueNameTag(e, look, v, style, visibility.distanceSquared, in);
        if ((modelHidden && !equipmentVisible) || pluginHides)
            return;
        if (actor.behindBlocks) {
            culled++;
            return;
        }
        if (look.Block() && itemRenderer)
            DrawBlockEntity(e, look, v, in);
        else if (e.isItem) {
            if (itemRenderer)
                DrawDroppedItem(e, v, in);
        } else if (look.model == ActorModel::ExperienceOrb)
            DrawExperienceOrb(e, look, v, in);
        else if (v.modelDrawn || in.newModelsMs <= 0.0) {
            DrawModelEntity(e, actor, visibility.distanceSquared, in);
            DrawCargo(e, look, v, in);
        } else if (newModelsSpent < in.newModelsMs) {
            // A lobby full of players would otherwise load all of their skins in one frame.
            const auto start = std::chrono::steady_clock::now();
            DrawModelEntity(e, actor, visibility.distanceSquared, in);
            DrawCargo(e, look, v, in);
            v.modelDrawn = true;
            newModelsSpent +=
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        }
    }

    // Around the turned model, so the bounds hold for every direction it faces.
    EntityRenderer::ActorReach EntityRenderer::ReachOf(const Entity& e, const PreparedActor& actor,
                                                       bool measure) const {
        const View* v = actor.view;
        const auto [w, h] = HitBox(e);
        float around = std::max(w * 0.5f, 0.25f) + 0.1f, below = 0.1f, above = std::max(h, 0.5f) + 0.1f;
        if (e.isItem || actor.look->model != ActorModel::Rig) {
            around += 0.25f;
            above += 0.4f;
        } else if (!measure || v->cachedLayers.empty()) {
            around += 0.5f;
            above += 0.5f;
        } else {
            const glm::vec3 style = actor.style ? glm::abs(actor.style->scale) : glm::vec3(1.0f);
            const float unit = std::abs(v->cachedScale) / 16.0f;
            const glm::vec3 size = style * glm::abs(v->axisScale) * unit;
            bool loose = false;
            for (const Layer& layer : v->cachedLayers) {
                if (!layer.skin || layer.bones.empty()) {
                    loose = true;
                    continue;
                }
                layer.MeasureSkin();
                const glm::vec3 reach = glm::max(glm::abs(layer.skinLo), glm::abs(layer.skinHi)) * size;
                around = std::max(around, std::sqrt(reach.x * reach.x + reach.z * reach.z));
                above = std::max(above, layer.skinHi.y * size.y);
                below = std::max(below, -layer.skinLo.y * size.y);
            }
            // Items in the hands are drawn without a skin.
            if (loose) {
                around += 0.5f;
                above += 0.25f;
            }
            // The body does not stand upright.
            if (e.dying || e.sleeping || e.Has(flag::Gliding | flag::Swimming | flag::SpinAttack))
                around = below = above = std::sqrt(around * around + above * above);
        }
        return {around, below, above};
    }

    void EntityRenderer::RecordActor(const Entity& e, const PreparedActor& actor, bool drawn,
                                     PluginCull& cull) {
        auto& record = cull.NextActor();
        record.id = e.runtimeId;
        record.type = e.type;
        record.player = e.isPlayer;
        record.self = e.isSelf;
        record.drawn = drawn && !(e.isSelf && shadowOnlyPass);
        record.hidden = actor.plugin != PluginCull::Actor::Draw;
        const View* v = actor.view;
        if (!v) {
            if (actor.look)
                HangingBounds(e, record.lo, record.hi);
            else
                record.lo = record.hi = e.pos;
            return;
        }
        const auto [around, below, above] = ReachOf(e, actor, cull.measure);
        record.lo = v->pos - glm::dvec3(around, below, around);
        record.hi = v->pos + glm::dvec3(around, above, around);
    }

    void EntityRenderer::ReportProfile() {
        if (!EntityProfileEnabled())
            return;
        static const bool reportModes = [] {
            Log("profile", "crowd pose sampling active, shared nametag meshes, actors={}, particle_draw={}",
                !PERLIN_ENV("PERLIN_NO_ACTORS"), !PERLIN_ENV("PERLIN_NO_PARTICLE_DRAW"));
            return true;
        }();
        (void)reportModes;
        // Every 120 frames, or every 5 seconds when the frame rate is low.
        static auto since = std::chrono::steady_clock::now();
        if (++gEntityProfFrames < 120 && std::chrono::steady_clock::now() - since < std::chrono::seconds(5))
            return;
        since = std::chrono::steady_clock::now();
        Log("profile",
            "entity avg ms: build={} draw={} tracking+cull+other={} particle_draw={} nametags={} extras={} "
            "parallel_pose={} pose_cpu={} pose_builds={}",
            gEntityProf[0] / gEntityProfFrames, gEntityProf[1] / gEntityProfFrames,
            std::max(0.0, gEntityProf[2] - gEntityProf[0] - gEntityProf[1] - gEntityProf[6]) /
                gEntityProfFrames,
            gEntityProf[3] / gEntityProfFrames, gEntityProf[4] / gEntityProfFrames,
            gEntityProf[5] / gEntityProfFrames, gEntityProf[6] / gEntityProfFrames,
            static_cast<double>(gPoseNs.exchange(0)) / 1e6 / gEntityProfFrames,
            gPoseBuilds.exchange(0) / gEntityProfFrames);
        std::ranges::fill(gEntityProf, 0.0);
        gEntityProfFrames = 0;
    }

    EntityRenderer::SceneCounts EntityRenderer::Render(const std::vector<Entity>& entities, const FrameIn& in,
                                                       std::span<const Entity> sceneActors) {
        if (!BeginFrame())
            return {};
        ++frameSerial;
        newModelsSpent = 0.0;
        ChooseAnimations(in);
        std::vector<const Entity*> hooks, bolts, crystals;
        const auto draw = [&](std::span<const Entity> actors, bool world) {
            if (actors.empty())
                return;
            frame::ProfileScope actorsScope(frame::Profiler::EntityActors);
            EntityProfileScope profile(2);
            PluginCull* cull = world ? in.pluginCull : nullptr;
            if (cull)
                cull->actorCount = 0;
            const auto prepare = [&](const Entity& e) {
                const ActorLook& look = LookOf(e);
                const auto plugin =
                    cull && cull->actor && !e.isSelf ? cull->actor(e) : PluginCull::Actor::Draw;
                if (world && plugin == PluginCull::Actor::Draw) {
                    if (look.fishingLine && e.ownerUid != 0)
                        hooks.push_back(&e);
                    if (e.beamTarget)
                        crystals.push_back(&e);
                    if (look.lightning)
                        bolts.push_back(&e);
                }
                PreparedActor actor = PrepareActor(e, look, in);
                actor.plugin = plugin;
                actor.behindBlocks = world && BehindBlocks(e, actor, in);
                return actor;
            };
            const auto render = [&](const Entity& e, const PreparedActor& actor, bool advanced) {
                const size_t before = drawn;
                RenderEntity(e, in, actor, advanced);
                if (cull)
                    RecordActor(e, actor, drawn != before, *cull);
            };
            // Diagnostics: PERLIN_SERIAL_ENTITIES compares against the single-threaded pass.
            static const bool serialOnly = PERLIN_ENV("PERLIN_SERIAL_ENTITIES") != nullptr;
            if (!in.frameWorkers || in.paused || actors.size() < 2 || serialOnly) {
                for (const Entity& e : actors)
                    render(e, prepare(e), false);
                return;
            }
            // Resolve and allocate views before dispatch. A duplicate runtime ID
            // needs the original sequential update/draw order for the whole span.
            ++trackingBatch;
            preparedActors.clear();
            preparedActors.reserve(actors.size());
            actorJobs.clear();
            actorJobs.reserve(actors.size());
            bool unique = true;
            const auto parallel = [&](size_t i) {
                return preparedActors[i].view && !actors[i].isSelf && !actors[i].dying;
            };
            for (size_t i = 0; i < actors.size(); ++i) {
                auto& actor = preparedActors.emplace_back(prepare(actors[i]));
                if (actor.view) {
                    if (actor.view->trackingBatch == trackingBatch)
                        unique = false;
                    actor.view->trackingBatch = trackingBatch;
                    if (parallel(i))
                        actorJobs.push_back(i);
                }
            }
            // Smaller groups used to run entirely in draw order. Only move native
            // players ahead of that pass: no section cull or scripted particle cues.
            constexpr size_t kParallelActors = 8;
            const auto nativePlayersOnly = [&] {
                if (animations.thirdPerson != PlayerLook::Bedrock || assets.PackMovesPlayer() ||
                    assets.PlayerExtras())
                    return false;
                return std::ranges::all_of(actorJobs, [&](size_t i) {
                    return actors[i].isPlayer && actors[i].serverAnimations.empty() &&
                           !actors[i].Has(flag::SpinAttack);
                });
            };
            const auto expensive = [&] {
                float microseconds = 0.0f;
                for (const size_t i : actorJobs)
                    microseconds += preparedActors[i].view->poseMicroseconds;
                return actorJobs.size() >= 2 && microseconds >= 2 * kHelperMicroseconds;
            };
            const bool advance = unique && (actorJobs.size() >= kParallelActors || expensive() ||
                                            (actorJobs.size() >= kPosesPerHelper && nativePlayersOnly()));
            if (advance) {
                frame::ProfileScope poseScope(frame::Profiler::EntityPoses);
                EntityProfileScope pose(6);
                RunActorJobs(
                    *in.frameWorkers, actorJobs,
                    [&](size_t i) {
                        return AdvanceActor(actors[i], preparedActors[i], in);
                    },
                    [&](size_t i) {
                        PrebuildActor(actors[i], preparedActors[i], in);
                    },
                    [&](size_t i) {
                        return preparedActors[i].view->poseMicroseconds;
                    });
            }
            for (size_t i = 0; i < actors.size(); ++i)
                render(actors[i], preparedActors[i], advance && parallel(i));
            preparedActors.clear();
        };
        // Isolate actor work before tracking, pose evaluation, skinning and labels.
        const bool actorsEnabled = !PERLIN_ENV("PERLIN_NO_ACTORS");
        if (actorsEnabled)
            draw(entities, true);
        const auto beforeConsidered = considered, beforeDrawn = drawn;
        if (actorsEnabled)
            draw(sceneActors, false);
        DrawModItems(in);
        const SceneCounts counts{considered - beforeConsidered, drawn - beforeDrawn};
        shadowOnlyPass = false;
        {
            frame::ProfileScope particlesScope(frame::Profiler::EntityParticles);
            EntityProfileScope profile(3);
            if (!PERLIN_ENV("PERLIN_NO_PARTICLE_DRAW"))
                DrawParticles(in);
        }
        {
            frame::ProfileScope labelsScope(frame::Profiler::EntityLabels);
            EntityProfileScope profile(4);
            QueueScriptShapes(entities, in);
            QueueModTexts(entities, in);
            DrawNametags(in);
        }
        {
            EntityProfileScope profile(5);
            // lastSeen only advances during normal playback. The earliest possible
            // expiry is a lower bound even when a view is refreshed between sweeps.
            if (in.time < lastViewFrame || in.time > nextViewExpiry) {
                nextViewExpiry = in.time + 5.0;
                const auto expire = [&](auto& entries) {
                    for (auto it = entries.begin(); it != entries.end();) {
                        const double seen = it->second->lastSeen;
                        if (in.time - seen > 5.0)
                            it = entries.erase(it);
                        else {
                            nextViewExpiry = std::min(nextViewExpiry, seen + 5.0);
                            ++it;
                        }
                    }
                };
                expire(views);
                expire(dollViews);
            }
            lastViewFrame = in.time;
            if (in.hitboxes)
                QueueHitboxes(entities, in);
            if (in.modLines)
                for (const FrameIn::ModLine& l : *in.modLines)
                    lines.push_back({l.a, l.b, l.colour, l.width});
            DrawModMeshes(in);
            if (actorsEnabled)
                DrawAttachedMeshes(entities, in);
            if (in.chunkBorders)
                QueueChunkBorders(in);
            QueueFishingLines(hooks, entities, in);
            DrawLightning(bolts, in);
            for (const auto* crystal : crystals) {
                const auto feet = crystal->InterpolatedPosition(in.partialTick);
                const glm::dvec3 target(*crystal->beamTarget);
                if (glm::all(glm::equal(glm::floor(feet), target)))
                    continue;
                const double phase = in.time * 2.0 + double(crystal->runtimeId % 31);
                const auto from = feet + glm::dvec3(0.0, 1.0 + 0.15 * std::sin(phase), 0.0);
                const auto to = target + glm::dvec3(0.5);
                const auto ray = to - from;
                const double length = glm::length(ray);
                if (!(length > 0.1 && length < 512.0))
                    continue;
                const auto dir = ray / length;
                const auto axis = std::abs(dir.y) < 0.95 ? glm::dvec3(0, 1, 0) : glm::dvec3(1, 0, 0);
                const auto right = glm::normalize(glm::cross(dir, axis));
                const auto up = glm::cross(dir, right);
                lines.push_back({from, to, 0xd0faadffu, 2.5f, 0xd0ffffffu});
                for (int i = 0; i < 8; ++i) {
                    const double angle = phase + i * 0.7853981633974483;
                    const auto offset = right * std::cos(angle) + up * std::sin(angle);
                    lines.push_back(
                        {from + offset * 0.12, to + offset * 0.65, 0x99cd67ffu, 1.2f, 0x66ffddffu});
                }
            }
            if (in.javaBorder) {
                const auto b = *in.javaBorder;
                const double radius = std::clamp<double>(in.maxDistance, 16, 128);
                // World border is rendered only near the camera. Reuse the depth-tested line pass.
                for (int side = 0; side < 4; side++) {
                    const bool fixedX = side % 2 == 0;
                    const double fixed = b[side];
                    const double here = fixedX ? in.camera.x : in.camera.z;
                    if (std::abs(fixed - here) > radius)
                        continue;
                    const double along = fixedX ? in.camera.z : in.camera.x;
                    const double low = std::max(b[fixedX ? 1 : 0], along - radius),
                                 high = std::min(b[fixedX ? 3 : 2], along + radius);
                    if (high <= low)
                        continue;
                    auto point = [&](double t, double y) {
                        return fixedX ? glm::dvec3(fixed, y, t) : glm::dvec3(t, y, fixed);
                    };
                    const double bottom = std::max(0.0, std::floor(in.camera.y - radius)),
                                 top = std::min(256.0, std::ceil(in.camera.y + radius));
                    if (top <= bottom)
                        continue;
                    for (double t = std::ceil(low); t <= high; t += 1)
                        lines.push_back({point(t, bottom), point(t, top), 0x8055aaffu, 1.5f});
                    for (double y = bottom; y <= top; y += 1)
                        lines.push_back({point(low, y), point(high, y), 0x8055aaffu, 1.5f});
                }
            }
            outlineLineStart = lines.size();
            if (in.outline) {
                if (!in.outlineShape.empty())
                    AddShapeOutline(in.outlineShape, in.outlineColor);
                else
                    AddBox(in.outlineLo, in.outlineHi, in.outlineColor);
            }
            DrawLines(in);
        }
        ReportProfile();
        return counts;
    }
}
