#include "world/movement/java/1.20.1/Physics.hpp"
#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/EntityHost.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include <string_view>
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/entity/NametagGlyphMesh.hpp"
#include "client/systems/model/ClassicVisuals.hpp"
#include "client/systems/text/FontTexture.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/entity/CapeGeometry.hpp"
#include "client/systems/entity/CapePhysics.hpp"

#include <cstdio>
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Paths.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/entity/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/Glint.hpp"

#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"

#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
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
#include "client/systems/sprites/PerlinBadge.hpp"
#include "util/Strings.hpp"
#include "util/Angles.hpp"

namespace perlin::entity {
    using namespace std::string_view_literals;
    using attachable::Animation;
    using attachable::Pose;
    using molang::Value;

    namespace {

        void ApplyJavaCrouch(attachable::Pose& pose, const attachable::Geometry* g) {
            static const float zs = PERLIN_ENV("PERLIN_ZSIGN")
                                        ? static_cast<float>(std::atof(PERLIN_ENV("PERLIN_ZSIGN")))
                                        : -1.0f;
            const auto find = [&](const char* name) -> const attachable::Bone* {
                if (g)
                    for (const auto& b : g->bones)
                        if (b.name == name)
                            return &b;
                return nullptr;
            };
            const auto pivotOf = [&](const char* name, glm::vec3 fallback) {
                const auto* b = find(name);
                return b ? b->pivot : fallback;
            };
            const auto restOf = [&](const char* name) {
                const auto* b = find(name);
                return b ? b->rotation : glm::vec3(0.0f);
            };
            const auto local = [&](const char* name, const glm::vec3& c, const glm::vec3& rot,
                                   const glm::vec3& pos) {
                return glm::translate(glm::mat4(1.0f), pos) * glm::translate(glm::mat4(1.0f), c) *
                       attachable::EulerZYX(restOf(name) + rot) * glm::translate(glm::mat4(1.0f), -c);
            };
            auto& body = pose["body"];
            const glm::vec3 bodyPivot = pivotOf("body", {0.0f, 24.0f, 0.0f});
            const glm::mat4 oldBody = local("body", bodyPivot, body.rotation, body.position);
            body.rotation.x += 28.64789f;
            body.position.y -= 3.2f;
            const glm::mat4 newBody = local("body", bodyPivot, body.rotation, body.position);
            const glm::mat4 invNew = glm::inverse(newBody);
            const auto refit = [&](const char* name, glm::vec3 fallbackPivot, float down, float extraX) {
                auto& x = pose[name];
                const glm::vec3 c = pivotOf(name, fallbackPivot);
                glm::vec3 rot = x.rotation;
                rot.x += extraX;
                const glm::mat4 desired = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -down, 0.0f)) *
                                          oldBody * local(name, c, rot, x.position);
                const glm::mat4 fit = invNew * desired;
                const float b = std::asin(std::clamp(-fit[0][2], -1.0f, 1.0f));
                const float cc = std::atan2(fit[1][2], fit[2][2]);
                const float a = std::atan2(fit[0][1], fit[0][0]);
                const glm::vec3 euler(-glm::degrees(cc), glm::degrees(b), glm::degrees(a) / zs);
                x.rotation = euler - restOf(name);
                const glm::mat3 r(attachable::EulerZYX(euler));
                const glm::vec3 t(fit[3]);
                x.position = t - c + r * c;
            };
            refit("head", {0.0f, 24.0f, 0.0f}, 4.2f, 0.0f);
            refit("leftarm", {5.0f, 22.0f, 0.0f}, 3.2f, 22.91831f);
            refit("rightarm", {-5.0f, 22.0f, 0.0f}, 3.2f, 22.91831f);
            pose["leftleg"].position.z += 4.0f;
            pose["rightleg"].position.z += 4.0f;
            pose["root"].position.y -= 2.0f;
        }

    }
    namespace {
        bool ClassicRig(const Entity& e, const attachable::Geometry* geometry) {
            if (!e.isPlayer || !geometry ||
                (e.skin && (e.skin->persona || !policy::ClassicName(e.skin->geometryName))))
                return false;
            if (!policy::ClassicName(geometry->id))
                return false;
            // A custom rig may deliberately reuse the stock identifier. Do not
            // impose Java limb transforms on additional independent bones.
            if (e.skin && !e.skin->geometryJson.empty() && !e.skin->legacyUpgraded) {
                for (const auto& b : geometry->bones) {
                    static constexpr std::string_view allowed[] = {"root",
                                                                   "body",
                                                                   "waist",
                                                                   "head",
                                                                   "hat",
                                                                   "jacket",
                                                                   "leftarm",
                                                                   "rightarm",
                                                                   "leftleg",
                                                                   "rightleg",
                                                                   "leftsleeve",
                                                                   "rightsleeve",
                                                                   "leftpants",
                                                                   "rightpants",
                                                                   "leftitem",
                                                                   "rightitem",
                                                                   "cape",
                                                                   "leftarmclothing",
                                                                   "rightarmclothing",
                                                                   "leftlegclothing",
                                                                   "rightlegclothing"};
                    if (std::ranges::find(allowed, std::string_view(b.name)) == std::end(allowed))
                        return false;
                }
            }
            return true;
        }
    }

    namespace {
        const float kAttachDrop = PERLIN_ENV("PERLIN_ATTACH_DROP")
                                      ? static_cast<float>(std::atof(PERLIN_ENV("PERLIN_ATTACH_DROP")))
                                      : -24.0f;
    }

    bool EntityRenderer::Build(const Entity& e, View& v, const FrameIn& in, std::vector<Layer>& layers,
                               float& outScale, bool paperDoll) {
        struct FpPoseGuard {
            FpPoseGuard(bool on) {
                attachable::gFirstPersonPose = on;
            }
            ~FpPoseGuard() {
                attachable::gFirstPersonPose = false;
            }
        } fpPoseGuard(v.fp);
        const ClientEntityDef* def = assets.Entity(e.type);
        if (!def)
            return false;
        EntityHost host;
        host.e = &e;
        host.dt = v.dt;
        host.now = in.time;
        host.partial = in.partialTick;
        host.classic = anim::ClassicThirdPerson(in.bedrockAnimations);
        host.walkDistance = v.walkDistance;
        if (e.isSelf)
            host.swingDuration = in.ownSwingDuration;
        host.limbSwing = v.limbSwing;
        host.limbAmount = v.limbAmount;
        host.groundSpeed = v.groundSpeed;
        host.verticalSpeed = v.verticalSpeed;
        host.capeFlap = v.capeFlap;
        host.bodyYaw = v.yaw;
        host.headYaw = v.headYaw;
        host.pitch = v.pitch;
        host.life = static_cast<float>(in.time - v.born);
        host.dx = static_cast<float>(v.pos.x - v.lastPos.x) * 20.0f;
        host.dy = static_cast<float>(v.pos.y - v.lastPos.y) * 20.0f;
        host.dz = static_cast<float>(v.pos.z - v.lastPos.z) * 20.0f;
        host.yawSpeed = v.yawSpeed;
        host.standAmount = v.standAmount;
        host.sitAmount = v.sitAmount;
        host.swimAmount = v.swimAmount;
        host.swimTime = v.swimTime;
        host.lieAmount = v.lieAmount;
        host.swellAmount = v.swellAmount;
        host.hurtTime = v.hurtTimer * 20.0f;
        host.deathTicks = v.deathTime * 20.0f;
        host.pos = v.pos;
        host.camera = in.camera;
        host.cameraYaw = in.cameraYaw;
        host.cameraPitch = in.cameraPitch;
        host.firstPerson = v.fp;
        {
            host.useOffhand = e.isSelf && in.ownUseOffhand && !e.offHand.empty();
            const std::string& usedItem = host.useOffhand ? e.offHand : e.mainHand;
            float maxUse = usedItem.empty() || usedItem == "minecraft:air" ? 0.0f : 72000.0f;
            if (usedItem == "minecraft:crossbow")
                maxUse = 25.0f;
            else if (ui::IsFood(usedItem))
                maxUse = 32.0f;
            else if (usedItem == "minecraft:spyglass")
                maxUse = 1200.0f;
            host.maxUseTicks = maxUse;
            if (v.fp && fp) {
                host.using_ = fp->using_;
                host.usedTicks = fp->usedTicks;
                host.blocking = fp->blocking;
                host.offArmHeight = fp->offArmHeight;
            } else {
                host.using_ = e.Has(flag::UsingItem) || e.AimingBow();
                host.usedTicks = host.using_ ? static_cast<float>((v.now - v.usingSince) * 20.0) : 0.0f;
                host.blocking =
                    e.Has(flag::Blocking) ||
                    (host.using_ && (usedItem == "minecraft:shield" || e.offHand == "minecraft:shield"));
            }
        }
        v.blockingShield = host.blocking;
        host.timeOfDay = std::fmod(in.worldTicks, 24000.0) / 24000.0;
        host.day = std::floor(in.worldTicks / 24000.0);
        v.scope.host = &host;
        v.scope.queryCache.clear();
        v.scope.cacheQueries = true;
        struct CacheGuard {
            molang::Scope& sc;
            ~CacheGuard() {
                sc.cacheQueries = false;
                sc.queryCache.clear();
            }
        } cacheGuard{v.scope};
        v.hasArmR = v.hasArmL = false;
        v.hasItemR = v.hasItemL = false;
        auto& vars = v.scope.variables;
        for (const auto& name : v.localVariableNames)
            if (!e.molangVariables.contains(name))
                vars.erase(name);
        v.localVariableNames.clear();
        for (const auto& [name, value] : e.molangVariables)
            v.localVariableNames.push_back(name);
        vars["attack_time"] = Value::Num(v.attackTime);
        vars["gliding_speed_value"] = Value::Num(1.0);
        vars["is_first_person"] = Value::Num(v.fp ? 1 : 0);
        if (v.fp && fp) {
            vars["attack_time"] = Value::Num(fp->attackTime);
            vars["player_arm_height"] = Value::Num(fp->armHeight);
            vars["bob_animation"] = Value::Num(fp->bob ? 1 : 0);
            vars["short_arm_offset_right"] = Value::Num(0);
            vars["short_arm_offset_left"] = Value::Num(0);
            vars["is_using_vr"] = Value::Num(0);
            vars["is_vertical_splitscreen"] = Value::Num(0);
            vars["is_horizontal_splitscreen"] = Value::Num(0);
        }
        vars["map_face_icon"] = Value::Num(0);
        vars["player_x_rotation"] = Value::Num(v.pitch);
        vars["is_paperdoll"] = Value::Num(paperDoll);
        vars["is_brandishing_spear"] = Value::Num(0);
        for (const auto& [name, value] : e.molangVariables)
            vars[name] = Value::Num(value);
        if (!v.initialised) {
            v.initialised = true;
            for (const auto& s : def->initialize)
                s->Eval(v.scope);
        }
        for (const auto& [name, value] : e.molangVariables)
            vars[name] = Value::Num(value);
        for (const auto& s : def->preAnimation)
            s->Eval(v.scope);
        for (const auto& [name, value] : e.molangVariables)
            vars[name] = Value::Num(value);
        if (e.isPlayer) {
            vars["swim_amount"] = Value::Num(v.swimAmount);
            vars["is_holding_right"] = Value::Num(e.mainHand.empty() ? 0.0 : 1.0);
            vars["is_holding_left"] = Value::Num(e.offHand.empty() ? 0.0 : 1.0);
            vars["is_holding_spyglass"] =
                Value::Num(e.Has(flag::UsingItem) && e.mainHand == "minecraft:spyglass" ? 1.0 : 0.0);
            vars["is_tooting_goat_horn"] =
                Value::Num(e.Has(flag::UsingItem) && e.mainHand == "minecraft:goat_horn" ? 1.0 : 0.0);
            vars["is_using_brush"] =
                Value::Num(e.Has(flag::UsingItem) && e.mainHand == "minecraft:brush" ? 1.0 : 0.0);
        }

        // Resolve the actual network skin before any bone queries, animations or
        // attachment transforms. Stock skeletons are not a valid bind pose for
        // arbitrary player geometry.
        const attachable::Geometry* playerGeometry = nullptr;
        const attachable::GeometryLibrary* playerGeometryLibrary = nullptr;
        if (e.isPlayer && e.skin) {
            const SkinData& s = *e.skin;
            skinOwners[s.serial] = e.skin;
            const std::string name =
                s.geometryName.empty() && s.slim ? "geometry.humanoid.customSlim" : s.geometryName;
            if (!s.geometryJson.empty() && !s.legacyUpgraded) {
                auto& library = skinGeometry[s.serial];
                if (!library) {
                    library = std::make_unique<attachable::GeometryLibrary>();
                    library->Load(s.geometryJson);
                }
                playerGeometryLibrary = library.get();
                playerGeometry = playerGeometryLibrary->Find(name);
            }
            if (!playerGeometry && !name.empty())
                playerGeometry = assets.geometries.Find(name);
            if (s.legacyUpgraded && playerGeometry && playerGeometry->textureHeight == 32)
                playerGeometry = nullptr;
        }
        const attachable::Geometry* bindGeometry = playerGeometry;
        for (const auto& rcRef : def->renderControllers) {
            if (bindGeometry)
                break;
            if (rcRef.condition && !rcRef.condition->Eval(v.scope).Truthy())
                continue;
            const RenderControllerDef* rc = assets.RenderController(rcRef.id);
            if (!rc || !rc->geometry)
                continue;
            v.scope.UseArrays(rc->arrays);
            const Value g = rc->geometry->Eval(v.scope);
            const auto id = def->geometries.find(AfterDot(g.isString ? g.s : "geometry.default"));
            if (id != def->geometries.end())
                bindGeometry = assets.geometries.Find(id->second);
            if (bindGeometry)
                break;
        }
        Pose pose;
        host.bonePivot = [bindGeometry](const std::string& bone, int axis, double& out) {
            if (!bindGeometry || axis < 0 || axis > 2)
                return false;
            std::string lower = bone;
            for (char& ch : lower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            for (const auto& b : bindGeometry->bones)
                if (b.name == lower) {
                    out = b.pivot[axis];
                    return true;
                }
            return false;
        };
        const bool classicRig = ClassicRig(e, bindGeometry);
        const bool nativePlayer = bedrock::UsePlayerPose(classicRig, v.fp, in.bedrockAnimations);
        if (nativePlayer) {
            if (v.fp && fp) {
                pose["rightarm"] = bedrock::FirstPersonArm(fp->attackTime, 1.0f - fp->armHeight);
            } else {
                const bool eating = host.using_ && ui::IsFood(host.useOffhand ? e.offHand : e.mainHand);
                pose = bedrock::PlayerPose(host, v.attackTime, e.isSelf && in.ownLeftHanded, eating);
            }
        }
        const bool serverPosed = RunAnimations(e, v, *def, pose, in, bindGeometry, nativePlayer);
        if (!serverPosed && e.javaEdition &&
            (e.type == "minecraft:boat" || e.type == "minecraft:chest_boat")) {
            for (int side = 0; side < 2; ++side) {
                const auto angles =
                    physics::java1201::PaddleAngles(e.javaRowing[side], in.partialTick, side == 1);
                auto& paddle = pose[side == 0 ? "paddle_left" : "paddle_right"];
                paddle.rotation.x = glm::degrees(angles[0]) + 11.25f;
                paddle.rotation.y = glm::degrees(angles[1]) - (side == 0 ? 0.f : 180.f);
            }
        }

        if (v.fp && !serverPosed) {
            v.scope.host = nullptr;
            return false;
        }
        if (PERLIN_ENV("PERLIN_POSE_DEBUG"))
            for (const auto& [bn, xf] : pose)
                Log("pose", "{} {} rot {},{},{} pos {},{},{}", e.type, bn, xf.rotation.x, xf.rotation.y,
                    xf.rotation.z, xf.position.x, xf.position.y, xf.position.z);
        bool classicPosed = false;
        const bool javaPose =
            !serverPosed && classicRig && !v.fp && anim::ClassicThirdPerson(in.bedrockAnimations);
        if (javaPose && bindGeometry && v.swimAmount < 0.01f && v.lieAmount < 0.01f &&
            !e.Has(flag::Gliding) && !e.Has(flag::SpinAttack) && !e.sleeping && !e.dying) {
            java::PlayerState ps;
            ps.headYaw = math::WrapDegrees(v.headYaw - v.yaw);
            ps.pitch = v.pitch;
            ps.walk = v.limbSwing;
            ps.speed = std::min(v.limbAmount, 1.0f);
            ps.age = static_cast<float>((v.now - v.born) * 20.0);
            ps.attack = v.attackTime;
            ps.crouching = e.Has(flag::Sneaking) && !e.Has(flag::Riding);
            ps.riding = e.Has(flag::Riding);
            ps.usingItem = host.using_;
            ps.useTicks = host.usedTicks;
            const auto armPose = [&](const std::string& item, bool offhand) {
                using java::ArmPose;
                if (item.empty())
                    return ArmPose::Empty;
                const bool shield = item == "minecraft:shield";
                if (shield && (host.blocking || e.Has(flag::Sneaking)))
                    return ArmPose::Block;
                if (offhand || !host.using_)
                    return ArmPose::Item;
                if (item == "minecraft:bow")
                    return ArmPose::Bow;
                if (item == "minecraft:crossbow")
                    return ArmPose::CrossbowCharge;
                if (item == "minecraft:trident")
                    return ArmPose::Trident;
                if (item == "minecraft:spyglass")
                    return ArmPose::Spyglass;
                if (item == "minecraft:goat_horn")
                    return ArmPose::Horn;
                if (item == "minecraft:brush")
                    return ArmPose::Brush;
                return ArmPose::Item;
            };
            const bool leftMain = e.isSelf && in.ownLeftHanded;
            ps.mainLeft = ps.attackLeft = ps.useLeft = leftMain;
            (leftMain ? ps.left : ps.right) = armPose(e.mainHand, false);
            (leftMain ? ps.right : ps.left) = armPose(e.offHand, true);
            if (e.AimingBow())
                (leftMain ? ps.left : ps.right) = java::ArmPose::Bow;
            const java::PlayerPose jp = java::AnimatePlayerClassic(ps);
            v.classicLimbs = jp;
            const attachable::BoneXform root = pose.count("root") ? pose["root"] : attachable::BoneXform{};
            attachable::Pose posed = pose;
            if (java::ApplyPlayerPose(jp, bindGeometry, posed)) {
                pose = std::move(posed);
                pose["root"] = root;
                if (ps.crouching)
                    pose["root"].position.y -= 2.0f;
                classicPosed = true;
            }
        }
        v.classicPose = classicPosed;
        if (!classicPosed && javaPose && e.Has(flag::Riding) && v.swimAmount < 0.01f && v.lieAmount < 0.01f) {

            pose["rightleg"].rotation = {-81.0f, 18.0f, 0.0f};
            pose["leftleg"].rotation = {-81.0f, -18.0f, 0.0f};
            pose["rightarm"].rotation.x += -36.0f;
            pose["leftarm"].rotation.x += -36.0f;
        }
        if (!classicPosed && javaPose && e.Has(flag::Sneaking) && v.swimAmount < 0.01f &&
            v.lieAmount < 0.01f && !e.Has(flag::Riding))
            ApplyJavaCrouch(pose, bindGeometry);
        if (e.isPlayer && e.isSelf) {
            const SkinParts& parts = in.ownParts;
            const auto hide = [&](bool shown, const char* bone) {
                if (!shown)
                    pose[bone].scale = glm::vec3(0.0f);
            };
            hide(parts.hat, "hat");
            hide(parts.jacket, "jacket");
            hide(parts.leftSleeve, "leftsleeve");
            hide(parts.rightSleeve, "rightsleeve");
            hide(parts.leftPants, "leftpants");
            hide(parts.rightPants, "rightpants");
        }
        if (e.isPlayer && !e.isSelf && e.javaSkinParts) {
            const auto parts = *e.javaSkinParts;
            const auto hide = [&](uint8_t bit, const char* bone) {
                if (!(parts & bit))
                    pose[bone].scale = glm::vec3(0.0f);
            };
            hide(2, "jacket");
            hide(4, "leftsleeve");
            hide(8, "rightsleeve");
            hide(16, "leftpants");
            hide(32, "rightpants");
            hide(64, "hat");
            hide(1, "cape");
        }
        if (e.isPlayer) {
            auto& r = pose["cape"].rotation;
            float simulated = 0.0f;
            for (const float a : v.cape.pitch)
                simulated += a;
            simulated /= static_cast<float>(CapeChain::kSegments);
            r.x = -std::max(v.capeX, simulated);
            r.z = -v.capeZ;
            r.y = v.capeZ;
        }
        if (e.isPlayer && in.capePhysics > 0) {
            pose["cape"].rotation = glm::vec3(0.0f);
            float previousPitch = 0.0f, previousRoll = 0.0f;
            for (int i = 0; i < CapeChain::kSegments; i++) {
                auto& part = pose["part" + std::to_string(i + 1)].rotation;
                part = glm::vec3(-(v.cape.pitch[i] - previousPitch), 0.0f, -(v.cape.roll[i] - previousRoll));
                previousPitch = v.cape.pitch[i];
                previousRoll = v.cape.roll[i];
            }
            const float turned = std::sin(math::WrapDegrees(v.yaw - v.headYaw) * 0.017453292f);
            pose["shoulders"].rotation = glm::vec3(
                0.0f, std::clamp(v.limbAmount, 0.0f, 1.0f) * turned * turned * turned * 60.0f, 0.0f);
        }
        if (in.modBones && !v.fp) {
            const auto found = in.modBones->find(e.isSelf ? 0 : e.runtimeId);
            if (found != in.modBones->end())
                for (const auto& b : found->second) {
                    attachable::BoneXform& xf = pose[b.bone];
                    if (b.replace) {
                        xf.rotation = b.rotation;
                        xf.position = b.position;
                        xf.scale = b.scale;
                    } else {
                        xf.rotation += b.rotation;
                        xf.position += b.position;
                        xf.scale *= b.scale;
                    }
                }
        }
        if (v.fp) {
            static const float px =
                PERLIN_ENV("PERLIN_FPX") ? static_cast<float>(std::atof(PERLIN_ENV("PERLIN_FPX"))) : 1.0f;
            for (auto& [boneName, xf] : pose)
                xf.position.x *= px;
        }

        const float scale =
            ModelScale(e, def->scale ? static_cast<float>(def->scale->Number(v.scope)) : 1.0f);
        outScale = scale;
        for (int axis = 0; axis < 3; axis++) {
            float a = def->scaleAxis[axis] ? static_cast<float>(def->scaleAxis[axis]->Number(v.scope)) : 1.0f;
            if (!std::isfinite(a))
                a = 1.0f;
            v.axisScale[axis] = std::clamp(a, -64.0f, 64.0f);
        }

        const auto addLayer = [&](const std::string& controllerId, bool allowCapeOnly) {
            (void)allowCapeOnly;
            const RenderControllerDef* rc = assets.RenderController(controllerId);
            if (!rc) {
                return;
            }
            v.scope.UseArrays(rc->arrays);
            std::string geometryRef = "geometry.default", textureRef = "texture.default";
            if (rc->geometry) {
                const Value g = rc->geometry->Eval(v.scope);
                if (g.isString)
                    geometryRef = g.s;
            }
            if (!rc->textures.empty()) {
                const Value t = rc->textures.front()->Eval(v.scope);
                if (t.isString)
                    textureRef = t.s;
            }
            std::string geoKey = AfterDot(geometryRef), texKey = AfterDot(textureRef);
            if (controllerId == "controller.render.perlin_implicit_default") {
                if (!def->geometries.contains(geoKey) && def->geometries.size() == 1)
                    geoKey = def->geometries.begin()->first;
                if (!def->textures.contains(texKey) && def->textures.size() == 1)
                    texKey = def->textures.begin()->first;
            }
            const auto geoId = def->geometries.find(geoKey);
            if (geoId == def->geometries.end())
                return;
            std::string geometryId = geoId->second;
            const attachable::Geometry* geometry = e.isPlayer && geoKey == "default" && playerGeometry
                                                       ? playerGeometry
                                                       : assets.geometries.Find(geometryId);
            if (geometry)
                geometryId = geometry->id;
            if (!geometry) {
                if (assets.Current() && !warned[geometryId]) {
                    warned[geometryId] = true;
                    Log("entity", "geometry {} not found for {}", geometryId, e.type);
                }
                return;
            }
            bool voxelizedSkin = false;
            if (in.skins3d && classicRig && geometry == bindGeometry && e.skin && texKey == "default" &&
                !e.skin->skinRgba.empty() && geometry && glm::distance(e.pos, in.playerPos) < 16.0) {
                auto& voxel = voxelGeometry[e.skin->serial];
                if (!voxel)
                    voxel = std::make_unique<attachable::Geometry>(attachable::VoxelizeSkinLayers(
                        *geometry, e.skin->skinRgba.data(), e.skin->skinWidth, e.skin->skinHeight));
                geometry = voxel.get();
                voxelizedSkin = true;
            }
            bool physicsCape = false;
            if (controllerId == "controller.render.player.cape" && e.isPlayer && in.capePhysics > 0) {
                if (!capeGeometriesTried) {
                    capeGeometriesTried = true;
                    std::string capeError;
                    if (!LoadCapeGeometries(capeGeometries, capeError))
                        Log("entity", "cape geometry unavailable: {}", capeError);
                }
                if (const attachable::Geometry* physics = capeGeometries.Find(
                        in.capePhysics == 2 ? kCapeGeometryShoulderId : kCapeGeometryPlainId)) {
                    geometry = physics;
                    geometryId = in.capePhysics == 2 ? kCapeGeometryShoulderId : kCapeGeometryPlainId;
                    physicsCape = true;
                }
            }
            attachable::Pose fittedPose;
            const attachable::Pose* layerPose = &pose;
            if (v.classicPose && geometry != bindGeometry && ClassicRig(e, geometry)) {
                fittedPose = pose;
                if (java::ApplyPlayerPose(v.classicLimbs, geometry, fittedPose)) {
                    for (const char* kept :
                         {"root", "hat", "jacket", "leftsleeve", "rightsleeve", "leftpants", "rightpants"})
                        if (const auto found = pose.find(kept); found != pose.end())
                            fittedPose[kept] = found->second;
                    layerPose = &fittedPose;
                }
            }
            // All attachment anchors and render material groups share the same
            // unmasked transforms. Hidden bones still influence their children.
            std::vector<glm::mat4> layerWorlds;
            attachable::ComputeBoneMatrices(*geometry, *layerPose, nullptr, nullptr, layerWorlds,
                                            &v.boneMemo);
            if (!allowCapeOnly && !v.hasArmR && !v.hasArmL) {
                const glm::mat4 toJava = glm::scale(glm::mat4(1.0f), glm::vec3(16.0f, -16.0f, 16.0f));
                glm::mat4 w;
                glm::vec3 pv;
                if (attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "rightarm", w, pv)) {
                    v.armR = w * glm::translate(glm::mat4(1.0f), pv) * toJava;
                    v.hasArmR = true;
                }
                if (attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "leftarm", w, pv)) {
                    v.armL = w * glm::translate(glm::mat4(1.0f), pv) * toJava;
                    v.hasArmL = true;
                }
                if (e.isPlayer && e.skin && e.skin->slim && anim::ClassicThirdPerson(in.bedrockAnimations)) {
                    glm::mat4 parentWorld;
                    glm::vec3 parentPivot;
                    if (attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "body", parentWorld,
                                                          parentPivot)) {
                        const glm::mat4 toParent = glm::inverse(parentWorld);
                        if (v.hasArmR)
                            v.armR = parentWorld *
                                     glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f)) * toParent *
                                     v.armR;
                        if (v.hasArmL)
                            v.armL = parentWorld *
                                     glm::translate(glm::mat4(1.0f), glm::vec3(-1.0f, 0.0f, 0.0f)) *
                                     toParent * v.armL;
                    }
                }
                v.hasItemR =
                    attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "rightitem", v.itemR, pv);
                if (v.hasItemR)
                    v.itemR = v.itemR * glm::translate(glm::mat4(1.0f), pv);
                v.hasItemL =
                    attachable::BoneWorldFromMatrices(*geometry, layerWorlds, "leftitem", v.itemL, pv);
                if (v.hasItemL)
                    v.itemL = v.itemL * glm::translate(glm::mat4(1.0f), pv);
            }
            Layer layer;
            if (e.isPlayer && e.skin && (texKey == "default" || texKey == "cape")) {
                if (texKey == "cape" && e.skin->capeWidth <= 0)
                    return;
                layer.texture = texKey == "cape" ? (physicsCape ? "#cape" : "#capemodel") : "#skin";
            } else {
                const auto tp = def->textures.find(texKey);
                if (tp == def->textures.end())
                    return;
                layer.texture = tp->second;
            }
            std::vector<std::pair<std::string, bool>> explicitVisibility;
            bool defaultVisible = true;
            std::vector<std::pair<std::string, bool>> rules;
            rules.reserve(rc->parts.size());
            for (const auto& part : rc->parts)
                rules.emplace_back(part.pattern, part.visible ? part.visible->Eval(v.scope).Truthy() : true);
            (void)explicitVisibility;
            (void)defaultVisible;
            const auto worn = [&](int slot) {
                return !e.armor[slot].empty() && e.armor[slot] != "minecraft:air";
            };
            const bool maskSkin = voxelizedSkin && !v.fp && !e.spectator;
            const attachable::BoneFilter filter =
                rules.empty() && !maskSkin && !v.fp
                    ? attachable::BoneFilter()
                    : attachable::BoneFilter([&](const std::string& bone) {
                          if (v.fp && bone != "rightarm" && bone != "rightsleeve" &&
                              bone != "rightarmclothing" &&
                              (e.mainHand.empty() ||
                               (bone != "leftarm" && bone != "leftsleeve" && bone != "leftarmclothing")))
                              return false;
                          if (maskSkin && policy::ArmorCoversSkinLayer(
                                              bone, worn(0), worn(1) && e.armor[1] != "minecraft:elytra",
                                              worn(2), worn(3)))
                              return false;
                          bool visible = true;
                          for (const auto& [pattern, on] : rules)
                              if (policy::BoneMatches(pattern, bone))
                                  visible = on;
                          return visible;
                      });
            std::vector<std::pair<std::string, std::string>> materialRules;
            for (const auto& r : rc->materials) {
                if (!r.value)
                    continue;
                const Value mv = r.value->Eval(v.scope);
                materialRules.emplace_back(r.pattern, str::Lower(AfterDot(mv.isString ? mv.s : "default")));
            }
            const auto materialOf = [&](const std::string& bone) {
                std::string key = "default";
                for (const auto& [pattern, material] : materialRules)
                    if (policy::BoneMatches(pattern, bone))
                        key = material;
                return key;
            };
            std::vector<std::string> groups;
            if (materialRules.empty())
                groups.push_back("default");
            else
                for (const auto& bone : geometry->bones) {
                    const std::string key = materialOf(bone.name);
                    if (std::ranges::find(groups, key) == groups.end())
                        groups.push_back(key);
                }
            if (rc->hasColor) {
                for (int i = 0; i < 4; i++) {
                    v.scope.thisValue = 1.0f;
                    layer.tint[i] = rc->color[i] ? static_cast<float>(rc->color[i]->Number(v.scope)) : 1.0f;
                }
            }
            layer.translucent = rc->translucent;
            layer.ignoreLighting = rc->ignoreLighting;
            layer.lightMultiplier = rc->lightMultiplierExpr
                                        ? static_cast<float>(rc->lightMultiplierExpr->Number(v.scope))
                                        : rc->lightMultiplier;
            const auto rgba = [&](const ExprPtr* exprs, float* out, float fallback) {
                for (int i = 0; i < 4; i++) {
                    v.scope.thisValue = fallback;
                    out[i] = exprs[i] ? static_cast<float>(exprs[i]->Number(v.scope)) : fallback;
                }
            };
            if (rc->hasOverlay) {
                rgba(rc->overlay, layer.overlay, 0.0f);
                layer.hasOverlay = true;
            }
            if (rc->hasHurtColor)
                rgba(rc->hurtColor, layer.hurtColor, 0.0f);
            if (rc->hasFireColor) {
                rgba(rc->fireColor, layer.fireColor, 0.0f);
                layer.hasFireColor = true;
            }
            if (rc->hasUvAnim) {
                for (int i = 0; i < 2; i++) {
                    layer.uvOffset[i] =
                        rc->uvOffset[i] ? static_cast<float>(rc->uvOffset[i]->Number(v.scope)) : 0.0f;
                    layer.uvScale[i] =
                        rc->uvScale[i] ? static_cast<float>(rc->uvScale[i]->Number(v.scope)) : 1.0f;
                }
                layer.uvAnim = true;
            }
            for (const std::string& group : groups) {
                const bool single = groups.size() == 1;
                const attachable::BoneFilter groupFilter =
                    single ? filter : attachable::BoneFilter([&](const std::string& bone) {
                        return materialOf(bone) == group && (!filter || filter(bone));
                    });
                // A single group can take ownership. Multiple groups mask
                // independent copies, never the shared unmasked skeleton.
                std::vector<glm::mat4> bones = single ? std::move(layerWorlds) : layerWorlds;
                if (!attachable::MaskSkinBones(*geometry, groupFilter, bones))
                    continue;
                std::shared_ptr<SkinCache> skin = SkinFor(*geometry, true);
                if (skin->vertices.empty())
                    continue;
                static const bool debug = PERLIN_ENV("PERLIN_ENTITY_DEBUG") != nullptr;
                if (debug && !warned["dbg:" + e.type + controllerId + group]) {
                    warned["dbg:" + e.type + controllerId + group] = true;
                    Log("entity", "{} controller {} geometry {} texture {} material {} quads {} (bones {})",
                        e.type, controllerId, geometryId, layer.texture, group, skin->vertices.size() / 4,
                        geometry->bones.size());
                }
                Layer copy = layer;
                const auto named = def->materials.find(group);
                copy.material =
                    assets.materialLibrary.Find(named != def->materials.end() ? named->second : group);
                if (copy.material.colorMask)
                    copy.maskRgb = DyeColorRgb(e.color);
                copy.skin = std::move(skin);
                copy.bones = std::move(bones);
                layers.push_back(std::move(copy));
            }
        };

        std::unordered_set<std::string> activeControllers;
        for (const auto& rcRef : def->renderControllers) {
            if (rcRef.condition && !rcRef.condition->Eval(v.scope).Truthy())
                continue;
            if (activeControllers.insert(rcRef.id).second)
                addLayer(rcRef.id, false);
        }
        if ((!e.javaSkinParts || (*e.javaSkinParts & 1)) &&
            !activeControllers.contains("controller.render.player.cape") && e.isPlayer && !e.spectator &&
            e.skin && e.skin->capeWidth > 0 && !e.Has(flag::Invisible) && !v.fp &&
            e.armor[1] != "minecraft:elytra" && (!e.isSelf || in.ownParts.cape))
            addLayer("controller.render.player.cape", true);
        if (itemRenderer && e.isPlayer && !e.spectator && !v.fp) {
            const bool swapHands = e.isSelf && in.ownLeftHanded;
            const auto bind = [&](const std::string& name, const glm::mat4& boneWorld, bool left) {
                if (name.empty())
                    return;
                if (classicRig && name.starts_with("minecraft:"))
                    return;
                if (anim::ClassicThirdPerson(in.bedrockAnimations) &&
                    (name == "minecraft:bow"sv || name == "minecraft:crossbow"sv))
                    return;
                attachable::Frame frame;
                attachable::ItemState item;
                item.identifier = name;
                item.mainHand = left == swapHands;
                item.firstPerson = false;
                item.lifeSeconds = in.time - v.born;
                item.partial = in.partialTick;
                item.using_ = host.using_ && item.mainHand != host.useOffhand;
                item.usedTicks = host.usedTicks;
                item.maxUseTicks = host.maxUseTicks;
                item.blocking = host.blocking;
                item.mainHandItem = e.mainHand;
                item.offHandItem = e.offHand;
                if (!itemRenderer->PlayerAttachable(item, v.heldAnimation[left], frame))
                    return;
                for (const attachable::Part& part : frame.parts) {
                    Layer layer;
                    layer.texture = part.texture;
                    const glm::mat4 bone =
                        part.texture.starts_with("textures/entity/")
                            ? boneWorld * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, kAttachDrop, 0.0f))
                            : boneWorld;
                    layer.material = assets.materialLibrary.Find("entity_alphatest");
                    layer.quads = part.quads;
                    for (attachable::Quad& q : layer.quads) {
                        for (glm::vec3& p : q.p)
                            p = glm::vec3(bone * glm::vec4(p, 1.0f));
                        q.n = glm::normalize(glm::mat3(bone) * q.n);
                    }
                    layer.body = false;
                    layers.push_back(std::move(layer));
                }
                v.attachedItem[left ? 1 : 0] = true;
            };
            v.attachedItem[0] = v.attachedItem[1] = false;
            if (v.hasItemR)
                bind(swapHands ? e.offHand : e.mainHand, v.itemR, false);
            if (v.hasItemL)
                bind(swapHands ? e.mainHand : e.offHand, v.itemL, true);
            for (int hand = 0; hand < 2; ++hand)
                if (!v.attachedItem[hand])
                    v.heldAnimation[hand].reset();
        }
        if (itemRenderer && !layers.empty() && !v.fp && !e.spectator) {
            static const int kOrder[4] = {0, 1, 2, 3};
            attachable::BoneWorlds wornBones;
            for (int slot : kOrder) {
                const std::string& item = e.armor[slot];
                if (item.empty())
                    continue;
                std::string geometryId, texture;
                bool found = false;
                if (e.isPlayer)
                    found = itemRenderer->ArmorAttachable(item + ".player", geometryId, texture);
                if (!found)
                    found = itemRenderer->ArmorAttachable(item, geometryId, texture);
                if (PERLIN_ENV("PERLIN_ARMOR_DEBUG"))
                    Log("armor", "{} found={} geo={} tex={}", item, found, geometryId, texture);
                if (!found)
                    continue;
                const attachable::Geometry* geometry = assets.geometries.Find(geometryId);
                if (!geometry && playerGeometryLibrary)
                    geometry = playerGeometryLibrary->Find(geometryId);
                if (!geometry) {
                    if (!warned["armor:" + geometryId]) {
                        warned["armor:" + geometryId] = true;
                        Log("entity", "armour geometry {} not found", geometryId);
                    }
                    continue;
                }
                attachable::Pose elytraPose;
                const attachable::Pose* meshPose = &pose;
                if (item == "minecraft:elytra") {
                    elytraPose = pose;
                    elytraPose["body"].scale *= 1.067f;
                    glm::vec3 pl{4.5f, 4.0f, -2.0f}, rl{15.0f, 0.0f, -13.0f};
                    if (e.Has(flag::Gliding)) {
                        float ratio = 1.0f;
                        const float vy = v.verticalSpeed;
                        const float len = std::sqrt(v.groundSpeed * v.groundSpeed + vy * vy);
                        if (vy < 0.0f && len > 1e-4f)
                            ratio = 1.0f - std::pow(std::min(1.0f, -vy / len), 1.5f);
                        pl = {2.0f, 2.0f, -2.0f};
                        rl = {15.0f + 5.0f * ratio, 0.0f, -15.0f - 75.0f * ratio};
                    } else if (e.Has(flag::Swimming)) {
                        pl = {5.0f, 2.0f, -2.0f};
                        rl = {v.swimAmount * 15.0f, 0.0f, -15.0f};
                    } else if (e.Has(flag::Sneaking)) {
                        pl = {2.0f, 3.0f, -2.0f};
                        rl = {20.0f, -15.0f, -45.0f};
                    }
                    const glm::vec3 pr{-pl.x, pl.y, pl.z};
                    const glm::vec3 rr{rl.x, -rl.y, -rl.z};
                    elytraPose["left_wing"] = {pl, rl, glm::vec3(1.0f, 1.0f, 2.0f)};
                    elytraPose["right_wing"] = {pr, rr, glm::vec3(1.0f, 1.0f, 2.0f)};
                    meshPose = &elytraPose;
                }
                glm::mat4 rootWorld(1.0f);
                glm::vec3 rootPivot(0.0f);
                bool haveRoot = false;
                if (bindGeometry && e.isPlayer)
                    haveRoot = attachable::BoneWorld(*bindGeometry, pose, "root", rootWorld, rootPivot);
                if (bindGeometry && e.isPlayer && wornBones.empty())
                    attachable::ComputeBoneWorlds(*bindGeometry, pose, wornBones);
                const bool attach = !wornBones.empty() && item != "minecraft:elytra";
                std::vector<glm::mat4> bones;
                const size_t shownBones = attachable::SkinBones(
                    *geometry, *meshPose, attachable::BoneFilter(), haveRoot ? &rootWorld : nullptr,
                    attach ? &wornBones : nullptr, bones);
                std::shared_ptr<SkinCache> skin = SkinFor(*geometry, true);
                if (PERLIN_ENV("PERLIN_ARMOR_DEBUG"))
                    Log("armor", "  quads={} bones={} shown={}", skin->vertices.size() / 4,
                        geometry->bones.size(), shownBones);
                if (!shownBones || skin->vertices.empty())
                    continue;
                Layer layer;
                layer.glint = e.armorEnchanted[slot];
                layer.texture = (item == "minecraft:elytra" && e.isPlayer && e.skin && e.skin->capeWidth > 0)
                                    ? std::string("#cape")
                                    : texture;
                layer.material = assets.materialLibrary.Find("entity_alphatest");
                // Leather armour textures are grey and coloured by the dye, as Bedrock's
                // entity_alphatest_change_color does; undyed leather is the default brown (#A06540).
                if (const std::string_view bare = std::string_view(item).substr(item.find(':') + 1);
                    bare.starts_with("leather_") && bare != "leather_horse_armor") {
                    layer.material.colorMask = true;
                    layer.maskRgb =
                        e.armorColor[slot] >= 0 ? static_cast<uint32_t>(e.armorColor[slot]) : 0xA06540u;
                }
                layer.skin = std::move(skin);
                layer.bones = std::move(bones);
                layer.body = false;
                layers.push_back(std::move(layer));
            }
        }
        v.scope.host = nullptr;
        return !layers.empty();
    }

}
