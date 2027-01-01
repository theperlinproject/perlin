#pragma once
#include "client/systems/entity/CrowdPose.hpp"
#include "client/systems/entity/EntityHost.hpp"
#include "client/systems/actor/EntityTraits.hpp"
#include "client/systems/entity/PersonaAnimation.hpp"
#include "client/systems/attachable/Attachable.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/entity/ItemTumble.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/entity/ServerAnimationPlayer.hpp"
#include "client/systems/entity/CapePhysics.hpp"
#include "client/systems/hand/HandAnim.hpp"
#include <deque>

namespace perlin::entity {
    struct EntityRenderer::View {
        uint64_t trackingBatch = 0;
        bool modelDrawn = false; // its skin, geometry and textures are loaded
        bool init = false;
        float poseMicroseconds = 0.0f; // what its last pose took
        EntityTraits traits;
        glm::dvec3 pos{0.0}, lastPos{0.0};
        float yaw = 0, headYaw = 0, pitch = 0;
        uint32_t hurtSerial = 0, swingSerial = 0;
        float walkDistance = 0;
        bedrock::PlayerGait gait;
        float lastFacing = 0;
        float limbSwing = 0, limbAmount = 0;
        float groundSpeed = 0, verticalSpeed = 0;
        PersonaAnimation personaAnimation;
        float capeFlap = 0;
        glm::dvec3 cloak{0.0}, cloakPrev{0.0}, tickPos{0.0}, tickPosPrev{0.0};
        double limbAcc = 0;
        float limbSpd = 0, limbSpdPrev = 0, limbPos = 0, limbPosPrev = 0;
        float bob = 0, bobPrev = 0, walkDist = 0, walkDistPrev = 0, capeX = 6.0f, capeZ = 0.0f;
        glm::mat4 itemR{1.0f}, itemL{1.0f}, headItem{1.0f};
        std::array<bedrock::SpearAttachmentMotion, 2> spearAttachment;
        bool hasItemR = false, hasItemL = false, hasHeadItem = false;
        bool attachedItem[2] = {false, false};
        std::shared_ptr<attachable::Attachables::Instance> heldAnimation[2];
        // The shield is raised: its item renders with the Java "using_item" model (shield_blocking).
        bool blockingShield = false;
        bool fp = false;
        std::optional<double> usingSince;
        bedrock::HeldItemUse nativeItemUse;
        hand::Swing remotePlayerSwing;
        float attackTime = 0, hurtTimer = 0, deathTime = 0, deathSeconds = 1, deathFall = 90;
        double born = 0, lastSeen = 0, now = 0;
        float dt = 0;
        std::optional<glm::vec2> flightAngles;
        bedrock::SwimBlend swimBlend;
        double swimTime = 0;
        float glideTime = 0, yawSpeed = 0, standAmount = 0, sitAmount = 0, swimAmount = 0, lieAmount = 0,
              swellAmount = 0;
        glm::vec3 glideVelocity{0};
        bedrock::ElytraAnimation elytra;
        molang::Scope scope;
        // Answers the items in front of the camera after the body was posed.
        std::optional<EntityHost> scriptHost;
        // Reuse local bone transforms only when every float input matches.
        // Parent/world transforms and animation expressions still run every frame.
        attachable::BoneMatrixMemo boneMemo;
        std::vector<std::string> localVariableNames;
        bool initialised = false;
        // One for every entry of the definition's animate list.
        std::vector<attachable::Playback> playing;
        double posedAt = -1;
        std::vector<std::pair<std::string, glm::mat4>> springBones;
        // The clips and controllers of the definition's animate list. Reloading the assets clears every view.
        struct {
            const void* def = nullptr;
            bool classic = false, ownRig = false;
            uint64_t skinSerial = 0, serial = 0;
            std::vector<attachable::Playable> animate;
        } routes;
        ServerAnimationPlayer serverAnimations;
        // A published skin has an immutable serial. Its library and voxel meshes
        // survive while the skin is live, and a pack reload clears every view.
        struct Rig {
            uint64_t serial = 0;
            bool isPlayer = false, builtin = false;
            const attachable::GeometryLibrary* library = nullptr;
            const attachable::Geometry* player = nullptr;
            std::array<const attachable::Geometry*, 2> voxels{};
            const attachable::Geometry* bind = nullptr;
            bool classic = false;
            const attachable::Geometry* body = nullptr;
            bool bedrockStyle = false;
            std::shared_ptr<SkinCache> skin;
        } rig;
        std::vector<EntityRenderer::Layer> cachedLayers;
        uint64_t spawnSerial = 0, cachedSkinSerial = 0;
        int cachedVariant = 0, cachedMarkVariant = 0;
        bool cachedClassic = true;
        CrowdPose crowdPose;
        bool cachedBuiltinPlayer = false;
        float cachedScale = 1.0f;
        glm::vec3 axisScale{1.0f};
        double cacheTime = -1e9;
        struct ArmorMemo {
            std::string item, geometryId, texture;
            ExprPtr parentSetup;
            uint64_t generation = 0;
            bool builtinPlayer = false, isPlayer = false, native = false, found = false, valid = false;
        };
        std::array<ArmorMemo, 4> armorMemo;
        glm::mat4 armR{1.0f}, armL{1.0f};
        bool hasArmR = false, hasArmL = false, isolatedRightArm = false;
        java::PlayerBodyClock body;
        double bodyTickAt = -1.0;
        CapeChain cape;
        ItemTumble tumble;
        std::optional<java::HeadTicks> headTicks;
        std::optional<java::PlayerPose> classicLimbs;
    };

}
