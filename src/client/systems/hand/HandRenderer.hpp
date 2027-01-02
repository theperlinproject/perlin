#pragma once
#include "client/systems/config/Options.hpp"
#include "client/systems/hand/HandAnim.hpp"
#include "client/systems/hand/HandMotion.hpp"
#include "client/systems/hand/HandRules.hpp"
#include "client/systems/hand/JavaHandPose.hpp"
#include "client/systems/hand/ScreenFire.hpp"
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/attachable/Attachable.hpp"
#include "client/systems/resources/SkinLoader.hpp"
#include "client/systems/gfx/BedrockLighting.hpp"
#include "client/systems/gfx/RenderContext.hpp"
#include "client/systems/hud/HudState.hpp"
#include "client/systems/hud/MapMarker.hpp"
#include "client/systems/sprites/ItemDisplay.hpp"

#include <optional>
#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <list>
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
        float bedrockSpeed = 0;
        float bob = 0, oBob = 0;
        float pitch = 0, oPitch = 0;
        void Tick(double moved, double horizontalVelocity, bool onGround, bool swimming, double movedY,
                  bool sneaking);
        // The steps go on at the speed of the last tick until the next one.
        float BedrockDistance(float partial) const;
    };

    glm::mat4 BobViewMatrix(const WalkBob& bob, float partial, float strength);

    class HandRenderer {
    public:
        HandRenderer();
        void UnloadLevelResources();
        void Initialize(RenderContext& renderer);
        void Shutdown();

        using TickIn = hand::TickIn;
        int EatTicks() const {
            return eatTicks;
        }
        bool Scoping() const {
            return use.scoping;
        }
        void RenderScope(int width, int height, float partial, bool bedrockAnimations);
        // `frame` is the flame texture of this tick: a square of RGBA pixels.
        void RenderFire(const hand::ScreenFire& fire, int side, const std::vector<uint8_t>& frame);
        void Tick(const TickIn& in, const HandSettings& settings);
        // The next world starts with its own items, without lowering the last one.
        void ForgetHeldItems() {
            firstTick = true;
        }
        void LowerAfterUse() {
            mainHand.height = 0;
        }
        void Swing(const HandSettings& settings);
        void SwingOffhand() {
            offSwing.Start();
            bedrockSwing.Start(true);
        }
        void SpearJab(std::string_view itemName);
        void CancelSpearJab() {
            spearJabSwing = {};
        }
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
        const std::string& UsedItem() const {
            return usedItemName;
        }
        bool UsePressed() const {
            return usePressed;
        }
        bool UseOffhandAnim() const {
            return useOffhandAnim;
        }

        struct FrameIn {
            const entity::Entity* owner = nullptr;
            const entity::RenderResources* resources = nullptr;
            // Where a pack of the server puts the hands. Java's animations use them only for what it replaces.
            const attachable::RigHands* packHands = nullptr;
            bool bedrockAnimations = false;
            bool betaAnimations = false;
            // The pack replaces the swing.
            bool packSwings = false;
            bool Classic() const {
                return anim::ClassicFirstPerson(bedrockAnimations);
            }
            const float* armHurtColor = nullptr;
            bool spinAttack = false;
            bool mainRigRendered = false;
            float partial = 0;
            float yaw = 0, pitch = 0;
            float aspect = 16.0f / 9.0f;
            glm::vec3 light{1.0f};
            bool leftSleeve = true, rightSleeve = true;
            glm::mat4 viewEffect{1.0f};
            const LoadedSkin* skin = nullptr;
            bool skins3d = false;
            float spearRecoil = 0.0f;
            float offhandSpearRecoil = 0.0f;
            float breathingBob = 0.0f;
            float walkDistance = 0.0f, walkSpeed = 0.0f;
            double lifeSeconds = 0;
            bool Slim() const {
                return skin && skin->slimArms;
            }
            struct MapPaper {
                uint32_t texture = 0;
                std::vector<MapMarker> markers;
            };
            std::function<MapPaper(int64_t)> map;
        };
        // Lets the hands trail the camera and the steps, once per frame before they are drawn.
        void Move(FrameIn& in, const HandSettings& settings);
        void Render(const FrameIn& in, const HandSettings& settings);

        void PrepareAttachables() {
            attachables.PrepareServerIndex();
        }
        // An item that lies flat instead of floating: its turn in radians and its sway in degrees.
        struct LyingItem {
            float spin = 0, sway = 0, yOffset = 0;
        };
        void BeginWorldItems();
        void DrawWorldItem(const ui::HudItem& item, const glm::dvec3& feet, float age, uint64_t seed,
                           const glm::vec3& light, float size = 1.0f,
                           const std::optional<LyingItem>& lying = {});
        void DrawWorldBlock(const ui::HudItem& item, const glm::dvec3& feet, float scale,
                            const glm::vec3& light, float whiteFlash = 0.0f);
        // `cell` leads from a block cell of size 1 to the world.
        void DrawWorldBlock(const ui::HudItem& item, const glm::mat4& cell, const glm::vec3& light,
                            float whiteFlash = 0.0f);
        // Until this is reset, the faces of a world block are as dark as those of the terrain.
        void SetTerrainFaces(std::optional<Dimension> dimension) {
            terrainFaces = dimension;
        }

        // The totem that whirls over the screen in Java Edition. `pose` leads from the space of a "fixed" item
        // to screen pixels.
        // How a block looks in the world, in the space of its cell. Empty until its model is loaded.
        struct WorldLook {
            std::span<const attachable::Quad> quads;
            uint32_t texture = 0;
        };
        WorldLook WorldModel(const ui::HudItem& item);
        void DrawActivatedItem(const ui::HudItem& item, const glm::mat4& pose);

        // Third person, at the arm's hand (after ModelPart.translateAndRotate); `raised` selects the in-use
        // model, i.e. shield_blocking.
        void DrawHeldItem(const ui::HudItem& item, const glm::mat4& arm, bool left, const glm::vec3& light,
                          float bowUseTicks = -1.0f, bool raised = false, bool javaEdition = false,
                          bool bedrockAnimations = false, float attackProgress = 0.0f);
        bool DrawBedrockHeld(const ui::HudItem& item, const glm::mat4& model, const glm::vec3& light,
                             bool thirdPerson);
        bool DrawBedrockRanged(const ui::HudItem& item, const glm::mat4& model, const glm::vec3& light,
                               float usedTicks, bool thirdPerson);
        void SetBedrockRendering(bool enabled) {
            bedrockRendering = enabled;
        }
        void SetWorldShadowOnly(bool on) {
            worldShadowOnly = on;
        }
        void SetPackLight(int blockLevel, int skyLevel) {
            packBlockLight = static_cast<int8_t>(blockLevel);
            packSkyLight = static_cast<int8_t>(skyLevel);
        }
        // Items in the hands of an actor fade and take its overlay colour with it.
        void SetWorldLook(float alpha = 1.0f, const float* overlay = nullptr) {
            worldAlpha = alpha;
            worldOverlay = overlay;
        }
        void SetPackEntity(const char* type) {
            packEntity = type;
        }
        void SetDollClip(const int* clip, UiLayer layer = UiLayer::Doll) {
            dollClip = clip;
            dollLayer = layer;
        }

        bool HasPackModel(const std::string& item) {
            return attachables.HasHeldModel(item);
        }
        bool HasBedrockAttachable(const std::string& item);
        bool PlayerAttachable(attachable::ItemState& state,
                              std::shared_ptr<attachable::Attachables::Instance>& instance,
                              attachable::Frame& out, bool packPose = false, bool bedrockFrames = false,
                              const CrossbowState* crossbow = nullptr);

        struct RigState {
            float attackTime = 0, armHeight = 1, offArmHeight = 1;
            std::string main, off;
            bool using_ = false, blocking = false, swordBlocking = false;
            float usedTicks = 0;
        };
        RigState Rig(float partial) const;
        float RangedUseTicks(float partial) const;
        float ConsumeTicks(float partial) const;
        // `pack`: a pack moves the player, and `packSwings` its hand when it hits.
        bool WantsRig(bool bedrockAnimations, const HandSettings& settings, bool pack = false,
                      bool packSwings = false);
        // Java's animations stay, except for the items and the swing that the pack replaces.
        static bool KeepsJava(bool bedrockAnimations) {
            return anim::ClassicFirstPerson(bedrockAnimations);
        }

        bool ArmorAttachable(const std::string& identifier, std::string& geometry, std::string& texture,
                             entity::ExprPtr& parentSetup, bool vanillaOnly = false);

        static glm::mat4 Projection(float fovDegrees, float aspect, float farPlane);

    private:
        using Quad = attachable::Quad;
        struct Model {
            std::vector<Quad> quads;
            uint32_t texture = 0;
            // Set while a Java pack animates the picture of a flat item.
            std::shared_ptr<const TextureFrames> frames;
            std::vector<uint8_t> shown;
            uint64_t shownTick = 0;
            // Where the item definition places the item that ItemModel was asked for.
            const itemdisplay::Entry* display = nullptr;
            bool block = false;
            bool pendingBlockTexture = false;
            bool valid = false;
            // A Java special model (shield, chest, banner, ...): its quads already include the item
            // definition's transformation, and further textured pieces live in `parts`.
            bool special = false;
            glm::vec3 tint{1.0f};
            int shell = 0; // see ui::special::Part
            std::vector<Model> parts;
            mutable std::vector<glm::vec3> groupNormals;
            mutable std::vector<uint8_t> quadGroup;
            mutable MeshSphere sphere;
            mutable bool grouped = false, tooManyGroups = false, exactGroups = true;
            static constexpr size_t kMaxGroups = 16;
            // Sorts the quads by direction. False when they face more ways than kMaxGroups.
            bool GroupNormals() const;
        };
        struct ArmModel {
            Model base, sleeve;
        };

        void PlayTexture(Model& model);
        bool DrawGeometryItem(const ui::HudItem& item, const glm::mat4& base, bool leftHand, bool firstPerson,
                              attachable::ItemPose pose, const glm::vec3& light);
        void DrawModel(const std::vector<Quad>& quads, uint32_t texture, const glm::mat4& model,
                       const glm::vec3& light, float alphaCutoff, bool glint = false,
                       const Model* cacheable = nullptr, float whiteFlash = 0.0f, bool opaqueHand = false,
                       const float* armHurtColor = nullptr, glm::vec4 tint = glm::vec4(1.0f));
        struct CachedMesh {
            uint32_t mesh = 0;
            std::list<uint64_t>::iterator age;
        };
        std::unordered_map<uint64_t, CachedMesh> meshCache;
        std::unordered_set<uint64_t> meshCandidates;
        std::list<uint64_t> meshAge; // keys of meshCache, oldest use first
        std::vector<UiVertex> meshVertices;
        std::vector<uint32_t> meshIndices;
        void ClearMeshCache();
        void EnsureSleeves3d(const FrameIn& in);
        Model sleeve3d[2];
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
        struct Hand {
            ui::HudItem item;
            hand::ItemLook look;
            float height = 0, oHeight = 0;
        };
        struct Held {
            const ui::HudItem& item;
            const hand::ItemLook& look;
            bool main;
            hand::Motion motion;
        };
        struct Swings {
            float main = 0, off = 0;
        };
        struct Steps;
        struct Pass {
            const FrameIn& in;
            const HandSettings& settings;
            const Steps& steps;
            glm::mat4 view;
            glm::mat4 armView;

            glm::mat4 ArmSpace(bool right) const;
            glm::mat4 AttachmentSpace(bool right) const;
            glm::mat4 ItemOffset(bool right) const;
            glm::mat4 ItemSpace(bool right) const;
            // How large the item of a hand is, along each of its axes.
            glm::mat4 ItemSize(bool main) const;
        };
        // The steps of a frame that differ between the styles.
        struct Steps {
            Swings (HandRenderer::*swings)(float partial) const;
            glm::mat4 (*arm)(glm::mat4 m, const hand::Motion& motion, bool slim, float scale);
            glm::mat4 (*itemSwing)(glm::mat4 m, const hand::Motion& motion);
            void (HandRenderer::*item)(const Pass& pass, const Held& held);
            void (HandRenderer::*hands)(const Pass& pass, Swings swings, glm::vec2 equip);
        };
        static const Steps steps[static_cast<size_t>(hand::Style::Count)];

        Swings SwingPerHand(float partial) const;
        Swings SharedSwing(float partial) const;
        void TickSwings(const TickIn& in, const HandSettings& settings);
        void TickUse(const TickIn& in);
        void TickPoses(const TickIn& in, const HandSettings& settings);
        // Makes the way of a swing longer or shorter without a change to its time.
        static Pass Swung(const Pass& pass, const Held& held);
        void TickHeldItems(const TickIn& in, const HandSettings& settings);
        void DrawJavaHands(const Pass& pass, Swings swings, glm::vec2 equip);
        bool HasOwnModel(const Hand& hand);
        // The hand of a pack before it swings.
        std::optional<glm::mat4> restingPackHand;
        void DrawBedrockHands(const Pass& pass, Swings swings, glm::vec2 equip);
        void DrawHand(const Pass& pass, const Held& held);
        void DrawBedrockItem(const Pass& pass, const Held& held);
        void DrawJava189Item(const Pass& pass, const Held& held);
        void DrawJavaItem(const Pass& pass, const Held& held);
        void DrawPackOrJava189Item(const Pass& pass, const Held& held);
        void DrawPackOrJavaItem(const Pass& pass, const Held& held);
        bool DrawPackItem(const Pass& pass, const Held& held);
        bool DrawPackModel(const Pass& pass, const Held& held);
        bool DrawBedrockSprite(const Pass& pass, const Held& held, const glm::mat4& grip);
        bool DrawMap(const Pass& pass, const Held& held, bool twoHanded);
        void DrawDisplayed(const Pass& pass, const Held& held, glm::mat4 m, bool leftHand,
                           std::string_view sprite = {});
        void DrawArm(const FrameIn& in, bool rightArm, const glm::mat4& model);

        Held MainHeld(const Pass& pass, float swing, float equip) const;
        Held OffHeld(const Pass& pass, float swing, float equip) const;
        bool InUse(const Held& held) const;
        // The shown item is the one in use, not the one it replaces.
        bool ShownInUse(const Held& held) const;
        float ShownUseTicks(const Held& held, float partial) const;
        bool ShieldRaised(const Held& held) const;
        bool SwordRaised(const Held& held) const;
        // The Bedrock arm carries the item, instead of the camera.
        bool HangsOnArm(const Hand& hand, const HandSettings& settings);
        bool MainDrawsBow() const;

        void DrawHeld189(const ui::HudItem& item, const hand::ItemLook& look, const Model& model,
                         const glm::mat4& arm, bool left, const glm::vec3& light);
        uint32_t AttachableTexture(const std::string& path);
        void ClearItems();
        float Unwrap(float yaw);

        RenderContext* renderer = nullptr;

        float worldAlpha = 1.0f;
        const float* worldOverlay = nullptr;
        // The poses that plugins ask for, of the main and of the off hand.
        struct ShownPose {
            HandSettings::HeldPose::Kind kind = HandSettings::HeldPose::Kind::Default;
            int ticks = 0;
        };
        std::array<ShownPose, 2> shownPoses;
        bool usePressed = false;
        bool betaSwing = false;
        hand::Swing armSwing;
        hand::Swing spearJabSwing;
        int spearJabDuration = 19;
        hand::Swing offSwing;
        hand::Swing bedrockSwing;
        int bedrockSwingTicks = 6;
        bool useOffhandAnim = false;
        bool showSwing = true;
        const hand::Rules* rules = &hand::bedrockRules;
        Hand mainHand, offHand;
        std::string equippedOffhand;
        int mainSlot = 0;
        bool firstTick = true;

        float xBob = 0, xBobO = 0, yBob = 0, yBobO = 0;
        float yawUnwrapped = 0, lastYawRaw = 0;
        bool haveYaw = false;
        hand::TurnSway turnSway;
        hand::StepStrength stepStrength;
        double movedAt = 0.0;

        std::unordered_map<std::string, Model> items;
        std::string modelKey;
        uint32_t itemGeneration = 0;
        uint32_t skinTexture = 0;
        uint32_t glintTexture = 0;
        ui::UiAssets& uiAssets;
        attachable::Attachables attachables;
        std::unordered_map<std::string, uint32_t> attachableTextures;
        // What an item asks of its owner when no pack moves the hands.
        molang::VariableTable ownerVariables;
        hand::ItemUse use;
        int eatTicks = 0;
        int consumeTicks = -1;
        int usedTicks = 0;
        bool usedDuringSwing = false;
        std::string usedItemName;
        int usedItemSlot = -1;
        int shieldBlockTicks = 0;
        std::vector<uint32_t> scopeMeshes;
        float scopeScale = 0.5f, oScopeScale = 0.5f;
        uint32_t scopeTexture = 0;
        uint32_t bedrockScopeTexture = 0;
        uint32_t fireTexture = 0, fireMesh = 0;
        std::vector<uint8_t> fireFrame;
        bool BuildSpyglassModel(Model& model);
        int glintWidth = 64;
        uint64_t skinSerialUploaded = ~0ull;
        bool skinFallback = true;
        ArmModel armClassic[2], armSlim[2];
        // The arms of a skin with its own model, right first.
        std::optional<std::array<ArmModel, 2>> modelArms;
        bool armsBuilt = false;
        std::vector<uint32_t> pendingMeshes;
        std::vector<uint32_t> worldMeshes;
        bool worldPass = false;
        std::optional<Dimension> terrainFaces;
        bool bedrockRendering = false;
        bool worldShadowOnly = false;
        std::string currentItem;
        int8_t packBlockLight = -1, packSkyLight = -1;
        const char* packEntity = nullptr;
        const int* dollClip = nullptr;
        UiLayer dollLayer = UiLayer::Doll;
    };
}
