#pragma once
#include "client/systems/attachable/Attachable.hpp"
#include "client/systems/entity/PluginCull.hpp"
#include "client/systems/entity/ActorOutline.hpp"
#include "client/systems/entity/AnimationSet.hpp"
#include "client/systems/entity/HurtOverlay.hpp"
#include "client/systems/entity/ItemTumble.hpp"
#include "client/systems/entity/NametagLayout.hpp"
#include "client/systems/multiplayer/session/ScriptShapes.hpp"
#include <atomic>
#include <unordered_set>
#include "client/systems/text/FontTexture.hpp"
#include "client/systems/entity/TextureDecodes.hpp"
#include "client/systems/resources/TextureAnimation.hpp"
#include <mutex>
#include <optional>
#include <span>
#include "client/systems/particle/DataParticles.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "client/systems/entity/ActorLook.hpp"
#include "client/systems/entity/EntityAssets.hpp"
#include "client/systems/actor/EntityTracker.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/hud/HudState.hpp"

#include <algorithm>
#include <array>
#include "client/systems/entity/BlockEntityMeshes.hpp"
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>
#include "util/BoundedVectorPool.hpp"
#include "world/level/Dimension.hpp"

namespace perlin {
    class BlockRegistry;
    class HandRenderer;
}

namespace perlin::ui {
    class UiAssets;
}

namespace perlin::entity {
    class EntityRenderer {
    public:
        EntityRenderer(ui::UiAssets& uiAssets, ui::McFont& font, BlockRegistry& palette, ServerPacks& packs,
                       material::Registry& materials);
        ~EntityRenderer();
        void Initialize(RenderContext& renderer);
        std::pair<float, float> HitBox(const Entity& e) const;

        struct ParticleRequest {
            std::string effect;
            glm::dvec3 at{0.0};
            std::string preScript;
            int levelEvent = 0;
        };
        std::vector<ParticleRequest> TakeParticleRequests() {
            return std::exchange(particleRequests, {});
        }
        glm::dvec3 SeatPosition(const Entity& vehicle, bool playerRider = true);

        glm::dvec3 SeatPosition(const Entity& vehicle, bool playerRider, glm::dvec3 pos, float yaw);
        bool CollisionBoxOf(const std::string& type, float& width, float& height) const {
            return assets.CollisionBox(type, width, height);
        }
        void SetItemRenderer(HandRenderer* items) {
            itemRenderer = items;
        }
        void ResolveSeats(std::vector<Entity>& entities, bool bedrockAnimations);
        void ResolveTargets(std::vector<Entity>& entities, double partialTick);
        void Shutdown();
        void ClearCaches();
        void ResetReplayViews();
        void PrepareAssets();
        RenderResources Resources() const {
            return assets.Resources();
        }
        void SetPackSettings(ActivePackSettings settings) {
            assets.packSettings = std::move(settings);
        }

        // Since the last call: built, and kept because of FrameIn::poseRates.
        std::pair<uint32_t, uint32_t> TakePoseWork() {
            return {posesBuilt.exchange(0), posesKept.exchange(0)};
        }
        struct FrameIn {
            std::optional<ItemPhysics> itemPhysics;
            ItemTune itemTune;
            float hurtSeconds = 0.5f;
            // Whether armor flashes too. Empty when the look of the game decides.
            std::optional<bool> hurtArmor;
            // The colours that a mod gives to the hurt flash.
            struct HurtTint {
                std::optional<std::array<float, 4>> body, armor;
            } hurtTint;
            ThreadPool* frameWorkers = nullptr;
            bool bedrockAnimations = false;
            bool betaAnimations = false;
            // Only read for the first person: place its hands as the pack of the server does, but draw nothing.
            bool packHandsOnly = false;
            bool damageTint = true;
            const float* HurtColor(float remaining, const float (&layerColor)[4]) const {
                if (!damageTint || remaining <= 0.0f)
                    return nullptr;
                if (bedrockAnimations)
                    return kBedrockHurtColor;
                return layerColor[3] > 0.0f ? layerColor : nullptr;
            }
            double time = 0;
            float dt = 0.016f;

            float partialTick = 1.0f;
            bool replay = false;
            // Whether solid blocks hide a box completely. Its actor keeps its name, which shows through
            // walls, but needs no pose and no draw.
            std::function<bool(uint64_t id, const glm::dvec3& lo, const glm::dvec3& hi)> behindBlocks;
            // How long the models that appear for the first time may take. Once it is used up, the others
            // wait for the next frames. Zero draws them all at once.
            double newModelsMs = 0.0;
            // The local game is paused: hold every pose, cape, hurt flash and
            // limb swing exactly where it was.
            bool paused = false;
            PlayerModel playerModel = PlayerModel::Bedrock;
            bool bedrockOffhandParity = false;
            glm::dvec3 camera{0.0};
            std::function<glm::vec3(const glm::dvec3&)> light;
            std::function<glm::ivec2(const glm::dvec3&)> lightLevels;
            bool firstPerson = true;
            bool spectatorView = false;
            float maxDistance = 96.0f;
            float cameraYaw = 0, cameraPitch = 0;
            double worldTicks = 0;
            const Frustum* frustum = nullptr;
            std::function<bool(int, int, int)> sectionReached;
            bool outline = false;
            struct Crack {
                int x = 0, y = 0, z = 0, stage = 0;
                std::vector<std::array<float, 6>> boxes;
            };
            std::vector<Crack> cracks;
            std::function<double(double, double, double)> groundY;
            bool chunkBorders = false;
            std::optional<std::array<double, 4>> javaBorder;
            bool hitboxes = false;
            bool ownNametag = false;
            bool ownLeftHanded = false;
            bool nametagBackground = true;
            bool nametagShadow = false;
            bool perlinBadges = true;
            bool ownPerlinBadge = true;
            bool nametags = true;
            bool nametagDepth = false;
            std::function<std::optional<std::string>(const Entity&, bool, bool, bool)> javaNameTag;
            uint64_t pointedEntity = 0;
            SkinParts ownParts;
            glm::vec3 ownPose{0.0f};
            struct ModLine {
                glm::dvec3 a, b;
                uint32_t colour = 0xFFFFFFFFu;
                float width = 1.0f;
            };
            const std::vector<ModLine>* modLines = nullptr;
            ScriptShapes* scriptShapes = nullptr;
            int dimension = 0;
            using ModVariables = std::unordered_map<uint64_t, std::vector<std::pair<std::string, double>>>;
            const ModVariables* modVariables = nullptr;
            struct VariableWatch {
                uint64_t actor = 0, world = 0, sequence = 0;
                std::vector<std::string> names;
                std::mutex mutex;
                std::vector<std::pair<std::string, double>> values;
            };
            using Watches = std::unordered_map<uint64_t, std::vector<std::shared_ptr<VariableWatch>>>;
            const Watches* watches = nullptr;
            struct ModBone {
                std::string bone;
                bool replace = false;
                glm::vec3 rotation{0.0f}, position{0.0f}, scale{1.0f};
            };
            const std::unordered_map<uint64_t, std::vector<ModBone>>* modBones = nullptr;

            struct ModStyle {
                bool hidden = false;
                glm::vec3 scale{1.0f};
                float tint[4] = {1, 1, 1, 1};
                float alpha = 1;    // below one the whole actor lets the world through
                float emissive = 0; // from the light around it to full brightness
                std::string texture;
                int nameTag = 0;
                std::string nameText;
            };
            // Also called from the frame workers.
            std::function<const ModStyle*(const Entity&)> modStyle;
            // Null when no plugin runs.
            PluginCull* pluginCull = nullptr;
            // How seldom plugins want the poses of actors built.
            struct PoseRate {
                std::string type; // empty is every type
                double distanceSquared = 0, seconds = 0;
            };
            std::span<const PoseRate> poseRates;

            struct ModMesh {
                std::vector<UiVertex> vertices;
                glm::dvec3 origin{0.0};
                uint32_t texture = 0;
                bool depthTest = true;
                uint32_t mesh = 0; // a mesh that its owner keeps, in place of the vertices
            };
            const std::vector<ModMesh>* modMeshes = nullptr;

            // What plugins put over the look of an actor. Colours are red, green, blue and alpha.
            struct ModLook {
                float overlay[4] = {0, 0, 0, 0};
                float alpha = 1.0f, armorAlpha = 1.0f;
                bool fullbright = false, wireframe = false;
                uint32_t texture = 0;
                // Width in pixels, none at zero.
                float outlineWidth = 0.0f;
                uint32_t outlineColour = 0xFFFFFFFFu;
                bool outlineThroughWalls = false;
            };
            std::function<std::optional<ModLook>(const Entity&)> modLook;
            // Leans a doll around its middle, in degrees.
            float dollPitch = 0.0f;
            struct ModTag {
                bool hidden = false, self = false;
                std::string text;
                float scale = 1.0f, dy = 0.0f;
                std::optional<uint32_t> background;
            };
            std::function<const ModTag*(const Entity&)> modTag;
            struct ModText {
                ScriptShapes::Label label;
                // The position is an offset from this actor.
                std::optional<uint64_t> actor;
                double maxDistance = 0.0;
            };
            const std::vector<ModText>* modTexts = nullptr;
            struct ModItem {
                ui::HudItem item;
                glm::dvec3 at{0.0};
                glm::mat3 pose{1.0f};
                int light = -1;
            };
            const std::vector<ModItem>* modItems = nullptr;

            struct SpringMotion {
                glm::dvec3 previous{0}, bend{0}, velocity{0};
                double time = -1;
            };
            struct AttachedMesh {
                std::shared_ptr<SpringMotion> spring;
                std::string bone;
                glm::vec3 offset{0};
                float stiffness = 0, damping = 0, gravity = 0, maxAngle = 0;
                mutable std::optional<glm::mat4> anchorModel;
                std::vector<UiVertex> vertices;
                uint64_t entity = 0;
                int anchor = 0;
                uint32_t texture = 0;
                bool depthTest = true;
                bool hideInFirstPerson = true;
            };
            const std::vector<AttachedMesh>* attachedMeshes = nullptr;
            uint32_t outlineColor = 0x66000000u;
            bool skins3d = false;
            const std::vector<particle::Quad>* particles = nullptr;
            const particle::DataParticles* dataParticles = nullptr;

            struct FireSprite {
                glm::dvec3 pos{0.0};
                uint64_t runtimeId = 0;
                float width = 0.6f, height = 1.8f;
                bool soul = false;
            };
            const std::vector<FireSprite>* fire = nullptr;
            particle::DataWorld dataWorld;
            std::function<bool(int, std::vector<uint8_t>&)> tilePixels;
            struct MapView {
                int width = 0, height = 0;
                const std::vector<uint32_t>& pixels;
                uint64_t revision = 0;
            };
            std::function<std::optional<MapView>(int64_t)> worldMap;
            glm::dvec3 playerPos{0.0};
            float pixelScale = 0;
            float lineWidthPx = 2.5f;
            bool bedrockOutline = false;
            bool bedrockStyle = false;
            // Blocks in motion are as dark as the terrain of this dimension.
            Dimension terrainFaces = Dimension::Overworld;
            bool upscaledOutline = false;
            glm::dvec3 outlineLo{0.0}, outlineHi{0.0};
            std::vector<std::pair<glm::dvec3, glm::dvec3>> outlineShape;
            bool blobShadows = true;

            float ownAttackTime = -1.0f;
            float ownSwingDuration = 0.3f;
            float ownRangedUseTicks = -1.0f;
            float ownConsumeTicks = -1.0f;
            bool ownAttackOffhand = false;
            bool ownUseOffhand = false;
            bool ownSpyglassScope = false;
            bool selfShadow = false;
            int capePhysics = 1;
            bool providerElytra = true;
            std::string ownUsedItem;
        };
        struct SceneCounts {
            size_t considered = 0, drawn = 0;
        };
        SceneCounts Render(const std::vector<Entity>& entities, const FrameIn& in,
                           std::span<const Entity> sceneActors = {});
        void DrawCracks(const FrameIn& in, const std::vector<BlockEntityDraw>& draws);
        // A part of the world inside a menu.
        struct MenuScene {
            glm::mat4 toScreen{1.0f}; // from blocks after `origin` to pixels
            glm::dvec3 origin{0.0};
            std::array<int, 4> clip{};
            UiLayer layer = UiLayer::Gui;
        };
        void RenderBlockEntities(const std::vector<BlockEntityDraw>& draws, const FrameIn& in,
                                 const MenuScene* menu = nullptr);
        // Draws an actor in full light where it stands. Its name and what it throws are left out.
        void RenderInMenu(const Entity& e, const FrameIn& in, const MenuScene& menu);
        uint32_t MapTexture(int64_t id, int width, int height, const std::vector<uint32_t>& pixels,
                            uint64_t revision);

        struct FpState {
            const float* armHurtColor = nullptr;
            float attackTime = 0, armHeight = 1, offArmHeight = 1;
            bool bob = true, using_ = false, blocking = false;
            float usedTicks = 0;
            glm::mat4 viewEffect{1.0f};
            glm::vec3 light{1.0f};
        };
        bool RenderFirstPerson(const Entity& self, const FrameIn& in, const FpState& fp);
        // The hands of the last first person when a pack moves them, else nothing.
        const attachable::RigHands* PackHands() const {
            return packHands ? &*packHands : nullptr;
        }
        bool PackMovesPlayer() const {
            return assetsReady && assets.PackMovesPlayer();
        }
        bool ServerPackMovesPlayer() const {
            return assetsReady && assets.ServerPackMovesPlayer();
        }
        bool PackSwingsHand() const {
            return assetsReady && assets.PackSwingsHand();
        }
        enum class DollTarget { Overlay, PaperDoll, HudActor };
        void RenderDoll(const Entity& doll, const FrameIn& in, float cx, float feetY, float pxPerBlock,
                        const int clip[4], std::optional<float> facing = std::nullopt,
                        DollTarget target = DollTarget::Overlay);

        // As drawn: what is left of the hurt flash, and how long the death and the use of an item last.
        struct Reactions {
            int hurt = 0, death = 0, use = 0;
        };
        Reactions ReactionTicks(uint64_t runtimeId) const;

        size_t Drawn() const {
            return drawn;
        }
        size_t Considered() const {
            return considered;
        }
        size_t Unrenderable() const {
            return unrenderable;
        }
        size_t Culled() const {
            return culled;
        }

    private:
        std::vector<ParticleRequest> particleRequests;
        HandRenderer* itemRenderer = nullptr;
        std::unordered_map<int64_t, size_t>
            ridden; // vehicle UID to frame index, or entities.size() if absent
        std::array<std::unordered_map<std::string, ActorLook>, 2> looks;
        const ActorLook& LookOf(const Entity& e);
        struct View;
        struct SkinCache {
            std::vector<SkinVertex> vertices;
            std::vector<attachable::SkinBox> boxes;
            size_t bones = 0;
            float textureWidth = 0, textureHeight = 0;
            uint32_t gpu = 0;
            struct CpuPose {
                std::array<float, 20> values{};
                std::vector<glm::mat4> bones;
                std::vector<UiVertex> vertices;
                FaceShading shading = FaceShading::None;
                bool flat = false, valid = false;
            } cpu;
        };
        std::unordered_map<const attachable::Geometry*, std::shared_ptr<SkinCache>> skinCache[2];
        std::shared_ptr<SkinCache> SkinFor(const attachable::Geometry& geometry, bool bedrockStyle);
        void DropSkins();
        void ForgetSkinGeometry(const attachable::Geometry* geometry);
        bool skinUnsupported = false;
        struct Layer {
            std::vector<attachable::Quad> quads;
            MeshSphere* quadSphere = nullptr;
            std::shared_ptr<SkinCache> skin;
            std::vector<glm::mat4> bones;
            // Model-space bounds depend only on the immutable skin and pose.
            mutable bool skinBoundsReady = false;
            mutable std::array<float, 4> skinBounds{0, 0, 0, -1};
            mutable glm::vec3 skinLo{0.0f}, skinHi{0.0f};
            void MeasureSkin() const;
            std::string texture;
            // The picture and the palette of an armour trim.
            std::string trim, trimPalette;
            bool translucent = false;
            float tint[4] = {1, 1, 1, 1};
            bool ignoreLighting = false;
            float lightMultiplier = 1.0f;

            float overlay[4] = {0, 0, 0, 0};
            float hurtColor[4] = {1.0f, 0.0f, 0.0f, 1.0f - 178.0f / 255.0f};
            float fireColor[4] = {0, 0, 0, 0};
            bool hasOverlay = false, hasFireColor = false;

            float uvOffset[2] = {0, 0}, uvScale[2] = {1, 1};
            bool uvAnim = false;
            MaterialInfo material;
            uint32_t maskRgb = 0xFFFFFF;

            bool body = true;
            bool armor = false;
            bool glint = false;
        };
        std::vector<Layer> previewLayers;
        void ResolveRig(const Entity& e, View& v, bool builtinPlayer);
        bool Build(const Entity& e, View& v, const FrameIn& in, std::vector<Layer>& layers, float& scale,
                   bool inUi = false);
        // `poseBody` runs after the clips of the actor itself and before those a server plays over them.
        bool RunAnimations(const Entity& e, View& v, const ClientEntityDef& def, attachable::Pose& pose,
                           const attachable::Geometry* bindGeometry, bool nativePlayer, bool ownRig = false,
                           const std::function<void()>& poseBody = {});
        void Draw(const Entity& e, const ActorLook& look, const View& v, std::span<const Layer> layers,
                  float scale, const FrameIn& in, const FrameIn::ModStyle* style = nullptr,
                  bool paperDoll = false);
        struct PreparedActor;
        const FpState* fp = nullptr;
        std::optional<attachable::RigHands> packHands;
        // Apart from the body in the world, which the same pack moves in another way.
        std::unique_ptr<View> handView;
        bool shadowOnlyPass = false;
        void DrawModMeshes(const FrameIn& in);
        void DrawAttachedMeshes(const std::vector<Entity>& entities, const FrameIn& in);
        void RecordActor(const Entity& e, const PreparedActor& actor, bool drawn, PluginCull& cull);
        static void HangingBounds(const Entity& e, glm::dvec3& lo, glm::dvec3& hi);
        const glm::mat4* fpModel = nullptr;
        const glm::mat4* dollModel = nullptr;
        const int* dollClip = nullptr;
        UiLayer dollLayer = UiLayer::Doll;
        std::optional<float> dollFacing;
        bool dollInScene = false;
        View& DollView(const Entity& e, const FrameIn& in);
        void DrawDoll(const Entity& e, const View& v, const FrameIn& in, float scale, const glm::mat4& stand,
                      const int* clip, UiLayer layer, bool paperDoll);
        uint32_t TextureFor(const Entity& e, const std::string& key);
        void Track(const Entity& e, View& v, const FrameIn& in);
        bool BeginFrame();
        // How far a model reaches from the position of its actor, whatever way it faces.
        struct ActorReach {
            float around = 0.0f, below = 0.0f, above = 0.0f;
        };
        struct ActorVisibility {
            double distanceSquared = 0.0;
            bool tooFar = false, outsideFrustum = false;
            ActorReach reach{};
        };
        struct PreparedActor {
            View* view = nullptr;
            const ActorLook* look = nullptr;
            bool hidden = false, equipment = false;
            const FrameIn::ModStyle* style = nullptr;
            ActorVisibility visibility{};
            enum class Pose { Unchecked, Reuse, Built, Failed };
            Pose pose = Pose::Unchecked;
            float scale = 1.0f;
            PluginCull::Actor plugin = PluginCull::Actor::Draw;
            bool behindBlocks = false;
        };
        bool BehindBlocks(const Entity& e, const PreparedActor& actor, const FrameIn& in) const;
        AnimationSet animations;
        void ChooseAnimations(const FrameIn& in) {
            animations =
                entity::ChooseAnimations(in.playerModel, in.bedrockAnimations, in.bedrockOffhandParity);
        }
        PreparedActor PrepareActor(const Entity& e, const ActorLook& look, const FrameIn& in);
        bool AdvanceView(const Entity& e, View& v, const FrameIn& in) const;
        void RenderEntity(const Entity& e, const FrameIn& in, const PreparedActor& actor, bool advanced);
        std::vector<PreparedActor> preparedActors;
        std::vector<size_t> actorJobs;
        mutable std::atomic<uint32_t> posesBuilt{0}, posesKept{0};
        BlockEntityPieces blockEntityPieces, menuBlockEntityPieces;
        uint64_t trackingBatch = 0;
        ActorReach ReachOf(const Entity& e, const PreparedActor& actor, bool measure) const;
        ActorReach DrawnReach(const Entity& e, const PreparedActor& actor) const;
        ActorVisibility CheckActorVisibility(const Entity& e, const PreparedActor& actor,
                                             const FrameIn& in) const;
        static bool InUnreachedSection(const Entity& e, const PreparedActor& actor, const ActorReach& reach,
                                       const FrameIn& in);
        void QueueBlobShadow(const Entity& e, const ActorLook& look, const View& v, bool modelHidden,
                             const FrameIn& in);
        void QueueNameTag(const Entity& e, const ActorLook& look, const View& v,
                          const FrameIn::ModStyle* style, double distanceSquared, const FrameIn& in);
        void SetPackLightAt(const glm::dvec3& at, const FrameIn& in);
        void DrawMovingBlock(const BlockEntityDraw& d, const FrameIn& in);
        void DrawEndPortals(const std::vector<BlockEntityDraw>& draws, const FrameIn& in);
        void DrawBeacons(const std::vector<BlockEntityDraw>& draws, const FrameIn& in);
        std::array<glm::vec3, 16> endPortalColors{};
        void DrawBlockEntity(const Entity& e, const ActorLook& look, const View& v, const FrameIn& in);
        void DrawCargo(const Entity& e, const ActorLook& look, const View& v, const FrameIn& in);
        void DrawDroppedItem(const Entity& e, View& v, const FrameIn& in);
        void DrawExperienceOrb(const Entity& e, const ActorLook& look, const View& v, const FrameIn& in);
        void DrawStyledLayers(const Entity& e, const ActorLook& look, const View& v,
                              const std::vector<Layer>& layers, float scale, const FrameIn::ModStyle* style,
                              const FrameIn& in);
        static double LayerReuseSeconds(const Entity& e, double dist2);
        // Whether the layers cached in v can be drawn again this frame instead of
        // evaluating the pose. Pure apart from reading v, safe on frame workers.
        bool PoseReusable(const Entity& e, const ActorLook& look, const View& v, const FrameIn& in,
                          double dist2) const;
        bool AdvanceActor(const Entity& e, PreparedActor& actor, const FrameIn& in);
        void PrebuildActor(const Entity& e, PreparedActor& actor, const FrameIn& in);
        // Guards the caches Build shares between actors (skins, geometry libraries,
        // warnings, particle requests, the item renderer's attachables).
        mutable std::mutex sharedMutex;
        // The item renderer's attachables keep animation and lookup state of their own.
        std::mutex itemMutex;
        bool WarnOnce(const std::string& key);
        std::vector<uint32_t> retiredSkins;
        uint64_t frameSerial = 0;
        double newModelsSpent = 0.0;
        void DrawModelEntity(const Entity& e, const PreparedActor& actor, double distanceSquared,
                             const FrameIn& in);
        static void ReportProfile();
        void QueueHitboxes(const std::vector<Entity>& entities, const FrameIn& in);
        void QueueChunkBorders(const FrameIn& in);
        void QueueFishingLines(std::span<const Entity* const> hooks, const std::vector<Entity>& entities,
                               const FrameIn& in);
        void DrawLightning(std::span<const Entity* const> bolts, const FrameIn& in);
        static void TickPlayerBody(const Entity& e, View& v, float dt, float prevYaw, PlayerLook look);
        struct EffectMaterial {
            std::string name;
            bool found = false, blending = false;
            MaterialInfo info;
        };
        std::vector<EffectMaterial> effectMaterials;
        uint32_t effectMaterialsFrom = 0;
        const EffectMaterial& EffectMaterialOf(std::string_view name);
        void StyleFromMaterial(UiDraw& draw, std::string_view name);
        void DrawShadow(const glm::dvec3& pos, float radius, float strength, const FrameIn& in);
        uint32_t shadowTexture = 0;
        struct Tag {
            uint64_t runtimeId = 0;
            std::string text;
            glm::dvec3 at;
            bool sneaking = false;
            std::string badgeName;
            // Set for the texts of a server's scripts and of plugins.
            const ScriptShapes::Label* script = nullptr;
            float scale = 1.0f, opacity = 1.0f;
            std::optional<uint32_t> background;
        };
        ScriptShapes::Drawing scriptDrawing;
        void QueueScriptShapes(const std::vector<Entity>& entities, const FrameIn& in);
        std::vector<ScriptShapes::Label> modLabels;
        void QueueModTexts(const std::vector<Entity>& entities, const FrameIn& in);
        void DrawModItems(const FrameIn& in);
        std::vector<FrameIn::ModMesh> outlineMeshes;
        // Shows the posed quads of an actor as edges, or as an outline around all of them.
        struct ModShape {
            ActorOutline outline;
            float nearest = 0.0f;
        };
        ModShape modShape;
        void AddModQuads(const Layer& layer, const glm::mat4& model, const FrameIn::ModLook& look,
                         const float* tint, const FrameIn& in);
        void FinishModOutline(const FrameIn::ModLook& look, const FrameIn& in);
        std::vector<Tag> tags;
        std::vector<NametagLayout> tagLayouts;
        void DrawNametags(const FrameIn& in);
        uint32_t TextureByPath(const std::string& path);
        void DrawPainting(const Entity& e, const FrameIn& in);
        void DrawItemFrame(const Entity& e, const FrameIn& in);
        void DrawParticles(const FrameIn& in);
        int FlipbookFrames(const std::string& name);
        using ParticleBatchPool = BoundedVectorPool<ParticleQuadInstance, 1024 * 1024>;
        ParticleBatchPool particleBatchPool;
        std::vector<UiVertex> particleVertices;
        std::vector<uint32_t> particleIndices;
        std::vector<int8_t> particleLights;
        unsigned particleIdleFrames = 0;
        uint32_t particleSheet = 0;
        uint32_t armorGlintTexture = 0;
        bool particleSheetTried = false;
        std::unordered_map<int, uint32_t> particleTiles;
        std::unordered_map<std::string, uint32_t> particleTextures;

        std::unordered_map<std::string, int> flipbookFrames;
        uint32_t fontTexture = 0;
        uint32_t badgeTexture = 0;
        bool badgeTried = false;
        ui::FontTexture fontSync;

        RenderContext* renderer = nullptr;
        ui::UiAssets& uiAssets;
        ui::McFont& font;
        BlockRegistry& palette;
        material::Registry& materials;
        EntityAssets assets;
        bool assetsReady = false;
        std::unordered_map<uint64_t, std::unique_ptr<View>> views, dollViews;
        double lastViewFrame = 0, nextViewExpiry = 0;
        std::unordered_map<std::string, uint32_t> textures;
        // Those of `textures` that a Java pack animates.
        struct PlayingTexture {
            uint32_t texture = 0;
            std::shared_ptr<const TextureFrames> frames;
            std::vector<uint8_t> shown;
        };
        std::vector<PlayingTexture> playing;
        uint64_t playedTick = 0;
        void PlayTextures();
        // Entity textures decoded (and colour-masked / emissive-split) off the render thread; a
        // layer whose texture is still decoding is skipped until it is ready.
        TextureDecodes decoding;
        struct DynamicMapTexture {
            uint32_t texture = 0;
            uint64_t revision = 0;
            int width = 0, height = 0;
        };
        std::unordered_map<int64_t, DynamicMapTexture> mapTextures;
        std::unordered_map<uint64_t, uint32_t> skinTextures, faceTextures, capeTextures, capeModelTextures;
        std::unordered_map<uint64_t, size_t> capeFrame, capeModelFrame;
        std::unordered_map<uint64_t, std::weak_ptr<const SkinData>> skinOwners;
        void PruneSkinCaches();
        // Map nodes survive rehash. Only the render thread erases them,
        // between worker batches, so unrelated skins can initialize in parallel.
        template <class T> struct GeometryEntry {
            std::once_flag ready;
            T value;
        };
        std::unordered_map<uint64_t, GeometryEntry<attachable::GeometryLibrary>> skinGeometry;
        std::array<std::unordered_map<uint64_t, GeometryEntry<attachable::Geometry>>, 2> voxelGeometry;
        attachable::GeometryLibrary capeGeometries;
        std::once_flag capeGeometriesReady;
        const attachable::Geometry* plainCape = nullptr;
        const attachable::Geometry* shoulderCape = nullptr;
        std::vector<uint32_t> pendingMeshes;
        struct OrbGeometry {
            std::vector<attachable::Quad> quads;
            MeshSphere sphere;
        };
        std::array<OrbGeometry, 11> orbGeometry;
        size_t drawn = 0, considered = 0, unrenderable = 0, culled = 0;
        struct Line {
            glm::dvec3 a, b;
            uint32_t colour;
            float width = 1.0f;
            uint32_t colourEnd = 0;
        };
        std::vector<Line> lines;
        void AddBox(const glm::dvec3& lo, const glm::dvec3& hi, uint32_t colour, float width = 1.0f);
        void AddShapeOutline(const std::vector<std::pair<glm::dvec3, glm::dvec3>>& boxes, uint32_t colour);
        size_t outlineLineStart = 0;
        void DrawLines(const FrameIn& in);
        std::string loadedRoot;
        std::unordered_map<std::string, bool> warned;
    };
}
