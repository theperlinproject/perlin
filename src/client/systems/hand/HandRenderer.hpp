#pragma once
#include "client/systems/config/Options.hpp"
#include "client/systems/hand/HandAnim.hpp"
#include "client/systems/attachable/Attachable.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/model/HudState.hpp"
#include "client/systems/model/MapMarker.hpp"
#include "client/systems/sprites/ItemDisplay.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace perlin::ui {
    class UiAssets;
}

namespace perlin {
    struct WalkBob {
        float walkDist = 0, walkDistO = 0;
        float bedrockDist = 0, bedrockDistO = 0;
        float bedrockBob = 0, bedrockBobO = 0;
        float bob = 0, oBob = 0;
        float pitch = 0, oPitch = 0;
        void Tick(double moved, double horizontalVelocity, bool onGround, bool swimming, double movedY,
                  bool sneaking);
    };

    glm::mat4 BobViewMatrix(const WalkBob& bob, float partial, float strength);

    class HandRenderer {
    public:
        HandRenderer();
        void UnloadLevelResources();
        void Initialize(RenderContext& renderer);
        void Shutdown();

        struct TickIn {
            float yaw = 0;
            float pitch = 0;
            ui::HudItem main, off;
            bool survival = true;
            bool sneaking = false;
            bool useHeld = false;
            bool eating = false;
            int consumeTicks = -1;
            bool useOff = false;
            bool javaEdition = false;
            bool java1122 = false;
            bool offhandParity = false;
            int slot = 0;
            int swingTicks = 6;
            int bedrockSwingTicks = 6;
            int bedrockOffSwingTicks = 6;
            // getCooledAttackStrength(1.0F) on 1.9+ Java: the main hand sinks after a hit
            // and rises with the cooldown (equippedProgress target = strength cubed).
            float attackStrength = 1.0f;
        };
        static bool ModernItem(const std::string& name);
        int EatTicks() const {
            return eatTicks;
        }
        bool Scoping() const {
            return scoping;
        }
        void RenderScope(int width, int height, float partial, bool bedrockStyle);
        void Tick(const TickIn& in, const HandSettings& settings);
        void Swing(const HandSettings& settings);
        void SwingOffhand() {
            offSwing.Start();
            bedrockSwing.Start(true);
        }
        void Attack(const HandSettings& settings, bool resetsCooldown);
        void SpearJab(std::string_view itemName);
        float SpearJabProgress(float partial) const {
            return spearJabSwing.Progress(partial);
        }
        bool SpearJabActive() const {
            return spearJabSwing.swinging;
        }
        float SwingProgress(float partial) const;
        float SwingDuration() const;
        float OffSwingProgress(float partial) const {
            return offSwing.Progress(partial);
        }
        struct SwingState {
            float progress;
            float seconds;
            bool offhand;
        };
        SwingState BedrockSwing(float partial) const;
        bool UseOffhandAnim() const {
            return useOffhandAnim;
        }
        void ForceSwingProgress(float progress) {
            forcedSwing = progress;
        }

        struct FrameIn {
            bool javaEdition = false;
            bool bedrockAnimations = false;
            bool spinAttack = false;
            bool mainRigRendered = false;
            std::string_view equippedOffhand;
            float partial = 0;
            float yaw = 0, pitch = 0;
            float aspect = 16.0f / 9.0f;
            glm::vec3 light{1.0f};
            bool slimArm = false;
            bool leftSleeve = true, rightSleeve = true;
            glm::mat4 viewEffect{1.0f};
            const LoadedSkin* skin = nullptr;
            uint64_t skinSerial = 0;
            bool skins3d = false;
            float hurt = 0.0f;
            float spearRecoil = 0.0f;
            float offhandSpearRecoil = 0.0f;
            float breathingBob = 0.0f;
            double lifeSeconds = 0;
            struct MapPaper {
                uint32_t texture = 0;
                std::vector<MapMarker> markers;
            };
            std::function<MapPaper(int64_t)> map;
        };
        void Render(const FrameIn& in, const HandSettings& settings);

        void BeginWorldItems();
        void DrawWorldItem(const ui::HudItem& item, const glm::dvec3& feet, float age, uint64_t seed,
                           const glm::vec3& light, float size = 1.0f);
        void DrawWorldBlock(const ui::HudItem& item, const glm::dvec3& feet, float scale,
                            const glm::vec3& light, float whiteFlash = 0.0f);

        // Third person, at the arm's hand (after ModelPart.translateAndRotate); `raised` selects the in-use
        // model, i.e. shield_blocking.
        void DrawHeldItem(const ui::HudItem& item, const glm::mat4& arm, bool left, const glm::vec3& light,
                          float bowUseTicks = -1.0f, bool raised = false, bool javaEdition = false,
                          bool bedrockAnimations = false, float attackProgress = 0.0f);
        bool DrawBedrockHeld(const ui::HudItem& item, const glm::mat4& model, const glm::vec3& light,
                             bool thirdPerson);
        bool DrawBedrockRanged(const ui::HudItem& item, const glm::mat4& model, const glm::vec3& light,
                               float usedTicks, bool thirdPerson);
        void SetWorldShadowOnly(bool on) {
            worldShadowOnly = on;
        }
        void SetPackLight(int blockLevel, int skyLevel) {
            packBlockLight = static_cast<int8_t>(blockLevel);
            packSkyLight = static_cast<int8_t>(skyLevel);
        }
        void SetPackEntity(const char* type) {
            packEntity = type;
        }
        void SetDollClip(const int* clip, UiLayer layer = UiLayer::Doll) {
            dollClip = clip;
            dollLayer = layer;
        }

        bool PlayerAttachable(attachable::ItemState& state,
                              std::shared_ptr<attachable::Attachables::Instance>& instance,
                              attachable::Frame& out);

        struct RigState {
            float attackTime = 0, armHeight = 1, offArmHeight = 1;
            std::string main, off;
            bool using_ = false, blocking = false, swordBlocking = false;
            float usedTicks = 0;
        };
        RigState Rig(float partial) const;
        float RangedUseTicks(float partial) const;
        float ConsumeTicks(float partial) const;
        bool WantsRig(bool bedrockAnimations, const HandSettings& settings) const;

        bool ArmorAttachable(const std::string& identifier, std::string& geometry, std::string& texture,
                             bool vanillaOnly = false);

        static glm::mat4 Projection(float fovDegrees, float aspect, float farPlane);

    private:
        using Quad = attachable::Quad;
        struct Model {
            std::vector<Quad> quads;
            uint32_t texture = 0;
            bool block = false;
            bool valid = false;
            // A Java special model (shield, chest, banner, ...): its quads already include the item
            // definition's transformation, and further textured pieces live in `parts`.
            bool special = false;
            glm::vec3 tint{1.0f};
            std::vector<Model> parts;
            mutable std::vector<glm::vec3> groupNormals;
            mutable std::vector<uint8_t> quadGroup;
            mutable bool grouped = false, tooManyGroups = false;
        };
        struct ArmModel {
            std::vector<Quad> base, sleeve;
        };

        bool DrawGeometryItem(const ui::HudItem& item, const glm::mat4& base, bool leftHand, bool firstPerson,
                              bool nativePose, const glm::vec3& light);
        void DrawModel(const std::vector<Quad>& quads, uint32_t texture, const glm::mat4& model,
                       const glm::vec3& light, float alphaCutoff, bool glint = false, float redTint = 0.0f,
                       const Model* cacheable = nullptr, float whiteFlash = 0.0f, bool opaqueHand = false);
        struct CachedMesh {
            uint32_t mesh = 0;
            uint64_t used = 0;
        };
        std::unordered_map<uint64_t, CachedMesh> meshCache;
        std::unordered_set<uint64_t> meshCandidates;
        uint64_t meshCacheTick = 0;
        void ClearMeshCache();
        void EnsureSleeves3d(const FrameIn& in);
        std::vector<Quad> sleeve3d[2];
        uint64_t sleeve3dSerial = ~0ull;
        bool sleeve3dFlags = false, sleeve3dValid = false, sleeve3dFallback = true;
        const Model& ItemModel(const ui::HudItem& item,
                               itemdisplay::Context context = itemdisplay::Context::Hand,
                               int crossbowFrame = -1);
        const Model& BedrockHeldModel(const ui::HudItem& item);
        bool BuildSpecialModel(const ui::HudItem& item, const itemdisplay::Entry& display,
                               ui::UiAssets& assets, Model& out);
        void DrawItemModel(const Model& model, const glm::mat4& m, const glm::vec3& light, bool glint,
                           float whiteFlash = 0.0f);
        // The display pose of `model` for transform `t` (ItemTransform.apply, then the local transformation
        // for models that do not carry it already).
        static glm::mat4 DisplayPose(const Model& model, const itemdisplay::Entry& display,
                                     const itemdisplay::Transform& t, bool leftHand);
        void EnsureSkin(const FrameIn& in);
        void BuildArms(bool slim);
        void RenderArm(const FrameIn& in, const HandSettings& s, bool rightArm, float swing, float equip);
        void DrawArm(const FrameIn& in, bool rightArm, const glm::mat4& model);
        bool RenderMap(const FrameIn& in, const HandSettings& settings, const ui::HudItem& item,
                       bool rightArm, bool twoHanded, float swing, float equip);
        void RenderItem(const FrameIn& in, const HandSettings& s, const ui::HudItem& item, bool rightArm,
                        float swing, float equip);
        void RenderClassicItem(const FrameIn& in, const HandSettings& s, const ui::HudItem& item,
                               bool rightArm, float swing, float equip);
        glm::mat4 ClassicItemSpace(const Model& model) const;
        uint32_t AttachableTexture(const std::string& path);
        bool ShieldRaised(const ui::HudItem& item, bool rightArm, const HandSettings& s) const;
        void ClearItems();
        float Unwrap(float yaw);

        RenderContext* renderer = nullptr;

        hand::Swing armSwing;
        hand::Swing spearJabSwing;
        int spearJabDuration = 19;
        hand::Swing offSwing;
        hand::Swing bedrockSwing;
        int bedrockSwingTicks = 6;
        bool useOffhandAnim = false;
        bool modernJavaHands = false;
        bool bedrockOffhandParity = false;
        bool showSwing = true;
        int attackStrengthTicker = 100;
        float forcedSwing = -1.0f;

        float mainHandHeight = 0, oMainHandHeight = 0, offHandHeight = 0, oOffHandHeight = 0;
        ui::HudItem mainShown, offShown;
        int mainSlot = 0;
        bool firstTick = true;

        float xBob = 0, xBobO = 0, yBob = 0, yBobO = 0;
        float yawUnwrapped = 0, lastYawRaw = 0;
        bool haveYaw = false;
        float xRotNow = 0, yRotNow = 0;

        std::unordered_map<std::string, Model> items;
        uint32_t itemGeneration = 0;
        uint32_t skinTexture = 0;
        uint32_t glintTexture = 0;
        ui::UiAssets& uiAssets;
        attachable::Attachables attachables;
        std::unordered_map<std::string, uint32_t> attachableTextures;
        bool useHeld = false;
        int eatTicks = 0;
        int consumeTicks = -1;
        bool eatLatched = false;
        int usedTicks = 0;
        std::string usedItemName;
        int usedItemSlot = -1;
        bool blocking = false;
        int shieldBlockTicks = 0;
        bool swordBlocking = false; // Java 1.8.9 EnumAction.BLOCK of a held sword
        bool javaItems = false;     // the frame draws Java 1.8.9 held items
        bool scoping = false;
        std::vector<uint32_t> scopeMeshes;
        float scopeScale = 0.5f, oScopeScale = 0.5f;
        uint32_t scopeTexture = 0;
        uint32_t bedrockScopeTexture = 0;
        bool BuildSpyglassModel(Model& model);
        int glintWidth = 64;
        uint64_t skinSerialUploaded = ~0ull;
        bool skinFallback = true;
        bool uploadedSlim = false;
        ArmModel armClassic[2], armSlim[2];
        bool armsBuilt = false;
        std::vector<uint32_t> pendingMeshes;
        std::vector<uint32_t> worldMeshes;
        bool worldPass = false;
        bool worldShadowOnly = false;
        std::string currentItem;
        int8_t packBlockLight = -1, packSkyLight = -1;
        const char* packEntity = nullptr;
        const int* dollClip = nullptr;
        UiLayer dollLayer = UiLayer::Doll;
    };
}
