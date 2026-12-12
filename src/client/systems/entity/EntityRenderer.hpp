#pragma once
#include <unordered_set>
#include "client/systems/text/FontTexture.hpp"
#include <optional>
#include <span>
#include "client/systems/particle/DataParticles.hpp"
#include "client/systems/config/Options.hpp"
#include "client/systems/particle/ParticleSystem.hpp"
#include "client/systems/entity/EntityAssets.hpp"
#include "client/systems/model/EntityTracker.hpp"
#include "client/systems/gfx/RenderContext.hpp"

#include <array>
#include "client/systems/entity/BlockEntityMeshes.hpp"
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>
#include "util/BoundedVectorPool.hpp"

namespace perlin {
    class HandRenderer;
}

namespace perlin::ui {
    class UiAssets;
}

namespace perlin::entity {
    class EntityRenderer {
    public:
        EntityRenderer();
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
        glm::dvec3 SeatPosition(const Entity& vehicle, bool playerRider = true) const;

        glm::dvec3 SeatPosition(const Entity& vehicle, bool playerRider, glm::dvec3 pos, float yaw) const;
        bool CollisionBoxOf(const std::string& type, float& width, float& height) const {
            return assets.CollisionBox(type, width, height);
        }
        void SetItemRenderer(HandRenderer* items) {
            itemRenderer = items;
        }
        void ResolveSeats(std::vector<Entity>& entities) const;
        mutable std::unordered_set<int64_t> ridden; // entities with a passenger this frame
        void Shutdown();
        void ClearCaches();
        void ResetReplayViews();
        void PrepareAssets();

        struct FrameIn {
            bool bedrockAnimations = false;
            double time = 0;
            float dt = 0.016f;

            float partialTick = 1.0f;
            bool replay = false;
            glm::dvec3 camera{0.0};
            std::function<glm::vec3(const glm::dvec3&)> light;
            std::function<glm::ivec2(const glm::dvec3&)> lightLevels;
            bool firstPerson = true;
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
            bool nametags = true;
            bool nametagDepth = false;
            std::function<std::optional<std::string>(const Entity&, bool, bool, bool)> javaNameTag;
            uint64_t javaPointedEntity = 0;
            SkinParts ownParts;
            glm::vec3 ownPose{0.0f};
            struct ModLine {
                glm::dvec3 a, b;
                uint32_t colour = 0xFFFFFFFFu;
                float width = 1.0f;
            };
            const std::vector<ModLine>* modLines = nullptr;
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
                std::string texture;
                int nameTag = 0;
                std::string nameText;
            };
            std::function<const ModStyle*(const Entity&)> modStyle;

            struct ModMesh {
                std::vector<UiVertex> vertices;
                glm::dvec3 origin{0.0};
                uint32_t texture = 0;
                bool depthTest = true;
            };
            const std::vector<ModMesh>* modMeshes = nullptr;

            struct AttachedMesh {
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

            bool screenFire = false;
            particle::DataWorld dataWorld;
            std::function<bool(int, std::vector<uint8_t>&)> tilePixels;
            struct MapView {
                int width = 0, height = 0;
                std::vector<uint32_t> pixels;
                uint64_t revision = 0;
            };
            std::function<std::optional<MapView>(int64_t)> worldMap;
            glm::dvec3 playerPos{0.0};
            float pixelScale = 0;
            float lineWidthPx = 2.5f;
            glm::dvec3 outlineLo{0.0}, outlineHi{0.0};
            std::vector<std::pair<glm::dvec3, glm::dvec3>> outlineShape;
            bool blobShadows = true;

            float ownAttackTime = -1.0f;
            float ownSwingDuration = 0.3f;
            bool ownUseOffhand = false;
            bool selfShadow = false;
            int capePhysics = 1;
        };
        void Render(const std::vector<Entity>& entities, const FrameIn& in);
        void RenderBlockEntities(const std::vector<BlockEntityDraw>& draws, const FrameIn& in);

        struct FpState {
            float attackTime = 0, armHeight = 1, offArmHeight = 1;
            bool bob = true, using_ = false, blocking = false;
            float usedTicks = 0;
            glm::mat4 viewEffect{1.0f};
            glm::vec3 light{1.0f};
        };
        bool RenderFirstPerson(const Entity& self, const FrameIn& in, const FpState& fp);
        // hudLayer: the HUD paper doll, drawn with the rest of the HUD and under the debug screen,
        // instead of on top of the GUI like the inventory doll.
        void RenderDoll(const Entity& doll, const FrameIn& in, float cx, float feetY, float pxPerBlock,
                        const int clip[4], std::optional<float> facing = std::nullopt, bool hudLayer = false);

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
                bool shade = false, flat = false, valid = false;
            } cpu;
        };
        std::unordered_map<const attachable::Geometry*, std::shared_ptr<SkinCache>> skinCache[2];
        std::shared_ptr<SkinCache> SkinFor(const attachable::Geometry& geometry, bool mirror);
        void DropSkins();
        void ForgetSkinGeometry(const attachable::Geometry* geometry);
        bool skinUnsupported = false;
        struct Layer {
            std::vector<attachable::Quad> quads;
            std::shared_ptr<SkinCache> skin;
            std::vector<glm::mat4> bones;
            // Model-space bounds depend only on the immutable skin and pose.
            mutable bool skinBoundsReady = false;
            mutable std::array<float, 4> skinBounds{0, 0, 0, -1};
            std::string texture;
            bool translucent = false;
            float tint[4] = {1, 1, 1, 1};
            bool ignoreLighting = false;
            float lightMultiplier = 1.0f;

            float overlay[4] = {0, 0, 0, 0};
            float hurtColor[4] = {1.0f, 0.0f, 0.0f, 0.3f};
            float fireColor[4] = {0, 0, 0, 0};
            bool hasOverlay = false, hasFireColor = false;

            float uvOffset[2] = {0, 0}, uvScale[2] = {1, 1};
            bool uvAnim = false;
            MaterialInfo material;
            uint32_t maskRgb = 0xFFFFFF;

            bool body = true;
            bool glint = false;
        };
        bool Build(const Entity& e, View& v, const FrameIn& in, std::vector<Layer>& layers, float& scale,
                   bool paperDoll = false);
        bool RunAnimations(const Entity& e, View& v, const ClientEntityDef& def, attachable::Pose& pose,
                           const FrameIn& in, const attachable::Geometry* bindGeometry, bool nativePlayer);
        void Draw(const Entity& e, const View& v, std::span<const Layer> layers, float scale,
                  const FrameIn& in, const FrameIn::ModStyle* style = nullptr);
        const FpState* fp = nullptr;
        bool shadowOnlyPass = false;
        void DrawModMeshes(const FrameIn& in);
        void DrawAttachedMeshes(const std::vector<Entity>& entities, const FrameIn& in);
        const glm::mat4* fpModel = nullptr;
        const glm::mat4* dollModel = nullptr;
        const int* dollClip = nullptr;
        UiLayer dollLayer = UiLayer::Doll;
        std::optional<float> dollFacing;
        uint32_t TextureFor(const Entity& e, const std::string& key);
        void Track(const Entity& e, View& v, const FrameIn& in);
        bool BeginFrame();
        void RenderEntity(const Entity& e, const FrameIn& in);
        bool OutsideFrustum(const Entity& e, const View& v, const FrameIn& in);
        void QueueBlobShadow(const Entity& e, const View& v, bool modelHidden, const FrameIn& in);
        void QueueNameTag(const Entity& e, const View& v, const FrameIn::ModStyle* style,
                          const glm::dvec3& delta, const FrameIn& in);
        void SetPackLightAt(const glm::dvec3& at, const FrameIn& in);
        void DrawBlockEntity(const Entity& e, const View& v, const FrameIn& in);
        void DrawDroppedItem(const Entity& e, const View& v, const FrameIn& in);
        void DrawExperienceOrb(const Entity& e, const View& v, const FrameIn& in);
        void DrawStyledLayers(const Entity& e, const View& v, const std::vector<Layer>& layers, float scale,
                              const FrameIn::ModStyle* style, const FrameIn& in);
        static double LayerReuseSeconds(const Entity& e, double dist2);
        void DrawModelEntity(const Entity& e, View& v, const FrameIn::ModStyle* style,
                             const glm::dvec3& delta, const FrameIn& in);
        static void ReportProfile();
        void QueueHitboxes(const std::vector<Entity>& entities, const FrameIn& in);
        void QueueChunkBorders(const FrameIn& in);
        void QueueFishingLines(const std::vector<Entity>& entities, const FrameIn& in);
        void QueueLightning(const std::vector<Entity>& entities, const FrameIn& in);
        void TickPlayerBody(const Entity& e, View& v, float dt, float prevYaw, bool classic);
        void DrawShadow(const glm::dvec3& pos, float radius, float strength, const FrameIn& in);
        uint32_t shadowTexture = 0;
        struct Tag {
            std::string text;
            glm::dvec3 at;
            bool sneaking = false;
            std::string badgeName;
            bool javaEdition = false;
        };
        std::vector<Tag> tags;
        void DrawNametags(const FrameIn& in);
        uint32_t TextureByPath(const std::string& path);
        void DrawPainting(const Entity& e, const FrameIn& in);
        void DrawItemFrame(const Entity& e, const FrameIn& in);
        void DrawParticles(const FrameIn& in);
        int FlipbookFrames(const std::string& name);
        using ParticleBatchPool = BoundedVectorPool<ParticleQuadInstance, 1024 * 1024>;
        ParticleBatchPool particleBatchPool;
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
        EntityAssets assets;
        bool assetsReady = false;
        std::unordered_map<uint64_t, std::unique_ptr<View>> views;
        std::unordered_map<std::string, uint32_t> textures;
        struct DynamicMapTexture {
            uint32_t texture = 0;
            uint64_t revision = 0;
            int width = 0, height = 0;
        };
        std::unordered_map<int64_t, DynamicMapTexture> mapTextures;
        std::unordered_map<uint64_t, uint32_t> skinTextures, capeTextures, capeModelTextures;
        std::unordered_map<uint64_t, std::weak_ptr<const SkinData>> skinOwners;
        void PruneSkinCaches();
        std::unordered_map<uint64_t, std::unique_ptr<attachable::GeometryLibrary>> skinGeometry;
        std::unordered_map<uint64_t, std::unique_ptr<attachable::Geometry>> voxelGeometry;
        attachable::GeometryLibrary capeGeometries;
        bool capeGeometriesTried = false;
        std::vector<uint32_t> pendingMeshes;
        std::array<std::vector<attachable::Quad>, 11> orbGeometry;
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
        void DrawCracks(const FrameIn& in);
        size_t outlineLineStart = 0;
        void DrawLines(const FrameIn& in);
        std::string loadedRoot;
        std::unordered_map<std::string, bool> warned;
    };
}
