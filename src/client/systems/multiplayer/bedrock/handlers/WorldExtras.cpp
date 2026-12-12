#include "client/systems/camera/BuiltinCameraPresets.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/CameraEasing.hpp"
#include "client/systems/multiplayer/NbtJson.hpp"
#include "util/Env.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <iostream>

namespace perlin {
    using namespace proto;

    void bedrock::Session::ParsePropertySchema(const std::vector<uint8_t>& bytes) {
        if (bytes.empty())
            return;
        json::Value root;
        if (!NetworkNbtToJson(bytes, root))
            return;
        const json::Value* type = root.Find("type");
        const json::Value* list = root.Find("properties");
        if (!type || !type->IsString() || !list || !list->IsArray())
            return;
        std::vector<PropertyDef> defs;
        for (const json::Value& entry : list->array) {
            PropertyDef d;
            if (const json::Value* n = entry.Find("name"))
                d.name = n->StringOr("");
            if (const json::Value* t = entry.Find("type"))
                d.type = static_cast<int>(t->NumberOr(0));
            if (const json::Value* v = entry.Find("enum"); v && v->IsArray())
                for (const json::Value& item : v->array)
                    d.values.push_back(item.StringOr(""));
            defs.push_back(std::move(d));
        }
        std::lock_guard<std::mutex> lk(propertyMutex);
        propertySchemas[type->string] = std::move(defs);
    }

    void bedrock::Session::ApplyEntityProperties(uint64_t rid, const std::string& type,
                                                 const EntityProperties& props) {
        if (props.ints.empty() && props.floats.empty())
            return;
        std::lock_guard<std::mutex> lk(propertyMutex);
        const auto schema = propertySchemas.find(type);
        if (schema == propertySchemas.end())
            return;
        const std::vector<PropertyDef>& defs = schema->second;
        for (const EntityPropertiesIntsEntry& i : props.ints) {
            if (i.index >= defs.size() || defs[i.index].name.empty())
                continue;
            const PropertyDef& d = defs[i.index];
            game.entities.SetProperty(rid, d.name, static_cast<float>(i.value));
            if (d.type == 3 && i.value >= 0 && static_cast<size_t>(i.value) < d.values.size())
                game.entities.SetPropertyText(rid, d.name, d.values[static_cast<size_t>(i.value)]);
        }
        for (const EntityPropertiesFloatsEntry& f : props.floats)
            if (f.index < defs.size() && !defs[f.index].name.empty())
                game.entities.SetProperty(rid, defs[f.index].name, f.value);
    }

    namespace {
        template <class Points, class Progress, class Rotation>
        CameraSpline SplineFrom(const std::string& name, float total, const std::string& type,
                                const Points& curve, const Progress& progress, const Rotation& rotation) {
            CameraSpline sp;
            sp.name = name;
            sp.type = type;
            sp.totalTime = total;
            for (const auto& c : curve)
                sp.curve.emplace_back(c.x, c.y, c.z);
            for (const auto& k : progress) {
                CameraSpline::Progress q;
                q.value = k.value;
                q.time = k.time;
                if (k.hasEaseType && k.easeType)
                    q.ease = CameraEaseIndex(*k.easeType);
                sp.progress.push_back(q);
            }
            for (const auto& k : rotation) {
                CameraSpline::Rotation q;
                q.value = {k.value.x, k.value.y, k.value.z};
                q.time = k.time;
                if (k.hasEaseType && k.easeType)
                    q.ease = CameraEaseIndex(*k.easeType);
                sp.rotation.push_back(q);
            }
            return sp;
        }

        void StartPacketSpline(CameraEffects& camera, CameraSpline spline) {
            for (char& c : spline.type)
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            if (spline.type != "catmullrom" && spline.type != "linear")
                return;
            camera.StartSpline(spline);
        }
    }

    void bedrock::Handlers::BindWorldExtra(GameSession& game) {
        game.On<SyncEntityPropertyPacket>([&game](const SyncEntityPropertyPacket& p) {
            game.bedrockSession.ParsePropertySchema(p.nbt.bytes);
        });

        game.On<ChangeMobPropertyPacket>([&game](const ChangeMobPropertyPacket& p) {
            auto& entities = game.entities;

            entity::Entity e;
            if (p.property.empty() || !entities.FindUnique(p.entityUniqueId, e))
                return;
            if (!p.stringValue.empty()) {
                entities.SetPropertyText(e.runtimeId, p.property, p.stringValue);
                return;
            }
            entities.SetProperty(e.runtimeId, p.property,
                                 p.floatValue != 0.0f ? p.floatValue
                                 : p.boolValue        ? 1.0f
                                                      : static_cast<float>(p.intValue));
        });

        game.On<BlockEntityDataPacket>([&game](const BlockEntityDataPacket& p) {
            auto& chunks = game.chunkPipeline;

            json::Value json;
            if (!NetworkNbtToJson(p.nbt.bytes, json) || !json.IsObject())
                return;
            std::lock_guard commitLock(chunks.commitMutex);
            if (!chunks.ChunkInputCurrent())
                return;
            const int y = static_cast<int32_t>(p.position.y);
            game.blockEntities.Set(p.position.x, y, p.position.z, json);
            chunks.RecordChunkBlockEntityUpdate(p.position.x, y, p.position.z);
        });

        game.On<OpenSignPacket>([&game](const OpenSignPacket& p) {
            game.QueueSignEditor(p.position.x, p.position.y, p.position.z, p.isFront);
        });

        game.On<TickSyncPacket>([&game](const TickSyncPacket& p) {
            TickSyncPacket reply;
            reply.requestTime = p.requestTime;
            reply.responseTime = static_cast<int64_t>(game.motionState.serverTick);
            game.Send(reply);
        });

        game.On<ContainerSetDataPacket>([&game](const ContainerSetDataPacket& p) {
            std::lock_guard<std::mutex> lk(game.worldExtraMutex);
            game.serverUi.windowData[static_cast<int>(p.windowId)][p.property] = p.value;
        });

        game.On<ClientboundMapItemDataPacket>([&game](const ClientboundMapItemDataPacket& p) {
            std::lock_guard<std::mutex> lk(game.worldExtraMutex);
            session::MapView& m = game.serverUi.maps[p.mapId];
            m.locked = p.locked;
            if (p.width && p.height && p.pixels) {
                const int w = *p.width, h = *p.height;
                const int ox = p.xOffset ? *p.xOffset : 0, oy = p.yOffset ? *p.yOffset : 0;
                if (w > 0 && h > 0 && static_cast<size_t>(w) * h <= p.pixels->size()) {
                    if (m.pixels.empty())
                        m.pixels.assign(128 * 128, 0);
                    for (int y = 0; y < h; y++) {
                        for (int x = 0; x < w; x++) {
                            const int tx = ox + x, ty = oy + y;
                            if (tx < 0 || ty < 0 || tx >= m.width || ty >= m.height)
                                continue;
                            m.pixels[static_cast<size_t>(ty) * m.width + tx] =
                                static_cast<uint32_t>((*p.pixels)[static_cast<size_t>(y) * w + x]);
                        }
                    }
                    m.revision++;
                }
            }
        });

        game.On<NpcDialoguePacket>([&game](const NpcDialoguePacket& p) {
            std::lock_guard<std::mutex> lk(game.worldExtraMutex);
            session::NpcDialogueView v;
            v.entityId = p.entityId;
            v.dialogue = p.dialogue;
            v.screenName = p.screenName;
            v.npcName = p.npcName;
            v.actionJson = p.actionJson;
            v.open = static_cast<int>(p.actionType) == 0;
            game.serverUi.npcDialogues.push_back(std::move(v));
        });

        game.On<UpdateTradePacket>([&game](const UpdateTradePacket& p) {
            std::lock_guard<std::mutex> lk(game.worldExtraMutex);
            session::TradeView t;
            t.windowId = static_cast<int>(p.windowId);
            t.title = p.displayName;
            t.offers = p.offers.bytes;
            t.villagerUid = static_cast<int64_t>(p.villagerUniqueId);
            t.newUi = p.newTradingUi;
            game.serverUi.pendingTrade = std::move(t);
        });

        game.On<CameraShakePacket>([&game](const CameraShakePacket& p) {
            if (p.action == CameraShakePacketAction::Stop)
                game.cameraEffects.StopShake();
            else if (p.action == CameraShakePacketAction::Add)
                game.cameraEffects.Shake(p.intensity, p.duration, p.type);
        });

        game.On<PlayerFogPacket>([&game](const PlayerFogPacket& p) {
            game.cameraEffects.SetFog(p.stack);
        });

        game.On<ClientboundControlsSchemePacket>([&game](const ClientboundControlsSchemePacket& p) {
            if (game.motionState.runtimeId != 0)
                game.cameraEffects.SetControlScheme(static_cast<int>(p.scheme));
        });

        game.On<CameraPresetsPacket>([&game](const CameraPresetsPacket& p) {
            std::vector<CameraPreset> list;
            for (const auto& c : p.presets) {
                CameraPreset r;
                r.name = c.name;
                r.parent = c.parent;
                r.positionComponents = {c.position.x, c.position.y, c.position.z};
                r.rotationComponents = {c.rotation.x, c.rotation.y};
                if (c.position.x && c.position.y && c.position.z)
                    r.position = glm::vec3(*c.position.x, *c.position.y, *c.position.z);
                if (c.rotation.x && c.rotation.y)
                    r.rotation = glm::vec2(*c.rotation.x, *c.rotation.y);
                if (c.offset)
                    r.offset = glm::vec2(c.offset->x, c.offset->z);
                if (c.entityOffset)
                    r.entityOffset = glm::vec3(c.entityOffset->x, c.entityOffset->y, c.entityOffset->z);
                if (c.rotationSpeed)
                    r.rotationSpeed = *c.rotationSpeed;
                if (c.snapToTarget)
                    r.snapToTarget = *c.snapToTarget;
                if (c.continueTargeting)
                    r.continueTargeting = *c.continueTargeting;
                if (c.trackingRadius)
                    r.trackingRadius = *c.trackingRadius;
                if (c.radius)
                    r.radius = *c.radius;
                r.yawLimitMin = c.yawLimitMin;
                r.yawLimitMax = c.yawLimitMax;
                r.playerEffects = c.playerEffects;
                if (c.aimAssist) {
                    auto& assist = r.aimAssist.emplace();
                    assist.presetId = c.aimAssist->presetId;
                    if (c.aimAssist->targetMode)
                        assist.targetMode = static_cast<int>(*c.aimAssist->targetMode);
                    if (c.aimAssist->angle)
                        assist.angle = glm::vec2(c.aimAssist->angle->x, c.aimAssist->angle->z);
                    assist.distance = c.aimAssist->distance;
                }
                if (c.startingRotation)
                    r.startingRotation = glm::vec2(c.startingRotation->x, c.startingRotation->z);
                r.applyStartingRotation = c.applyInheritedStartingRotation;
                if (c.controlScheme)
                    r.controlScheme = static_cast<int>(*c.controlScheme);
                if (c.audioListener)
                    r.audioListener = *c.audioListener;
                if (c.horizontalRotationLimit)
                    r.horizontalLimit = glm::vec2(c.horizontalRotationLimit->x, c.horizontalRotationLimit->z);
                if (c.verticalRotationLimit)
                    r.verticalLimit = glm::vec2(c.verticalRotationLimit->x, c.verticalRotationLimit->z);
                list.push_back(std::move(r));
            }
            // Built-in cameras exist even when the server has no custom
            // camera definitions (for example, the embedded Perlite server).
            // Keep the packet's authoritative order whenever it is populated.
            if (list.empty()) {
                for (const auto name : camera::kBuiltinPresets) {
                    CameraPreset preset;
                    preset.name = std::string(name);
                    list.push_back(std::move(preset));
                }
            }
            if (PERLIN_ENV("PERLIN_TRACE_CAMERA"))
                Log("camera", "received {} camera presets ({} built-in fallback entries)", p.presets.size(),
                    p.presets.empty() ? list.size() : 0);
            game.cameraEffects.SetPresets(std::move(list));
        });

        game.On<CameraSplinePacket>([&game](const CameraSplinePacket& p) {
            std::vector<CameraSpline> list;
            for (const auto& d : p.splines)
                list.push_back(SplineFrom(d.name, d.totalTime, d.splineType.value_or("catmullrom"),
                                          d.controlPoints, d.progressKeyFrames, d.rotationKeyFrames));
            game.cameraEffects.SetSplines(std::move(list));
        });

        game.On<CameraInstructionPacket>([&game](const CameraInstructionPacket& p) {
            if (PERLIN_ENV("PERLIN_TRACE_CAMERA"))
                Log("camera", "instruction: set={} clear={} fade={} fov={} target={} spline={}",
                    static_cast<bool>(p.instructionSet), p.clear.value_or(false), static_cast<bool>(p.fade),
                    static_cast<bool>(p.fov), static_cast<bool>(p.target), static_cast<bool>(p.spline));
            if (p.clear && *p.clear)
                game.cameraEffects.Clear();
            if (p.fade) {

                float in = 1.0f, wait = 0.5f, out = 1.0f;
                if (p.fade->timeData) {
                    in = p.fade->timeData->fadeInDuration;
                    wait = p.fade->timeData->waitDuration;
                    out = p.fade->timeData->fadeOutDuration;
                }
                const Vec3F c = p.fade->colorRgb ? *p.fade->colorRgb : Vec3F{};
                game.cameraEffects.Fade(in, wait, out, {c.x, c.y, c.z});
            }
            if (p.fov)
                game.cameraEffects.SetFov(p.fov->fieldOfView, p.fov->easeTime,
                                          CameraEaseIndex(p.fov->easeType, net::context::Protocol()),
                                          p.fov->clear);
            if (p.target) {
                std::optional<glm::vec3> off;
                if (p.target->offset)
                    off = glm::vec3(p.target->offset->x, p.target->offset->y, p.target->offset->z);
                game.cameraEffects.Target(p.target->entityUniqueId, off);
            }
            if (p.removeTarget && *p.removeTarget)
                game.cameraEffects.RemoveTarget();
            if (p.attachToEntity)
                game.cameraEffects.Attach(*p.attachToEntity);
            if (p.detachFromEntity && *p.detachFromEntity)
                game.cameraEffects.Detach();
            if (p.instructionSet) {
                const auto& s = *p.instructionSet;
                CameraSet set;
                set.presetIndex = s.runtimeId;
                if (s.position)
                    set.position = glm::vec3(s.position->x, s.position->y, s.position->z);
                if (s.rotation)
                    set.rotation = glm::vec2(s.rotation->x, s.rotation->z);
                if (s.facing)
                    set.facing = glm::vec3(s.facing->x, s.facing->y, s.facing->z);
                if (s.offset)
                    set.offset = glm::vec2(s.offset->x, s.offset->z);
                if (s.entityOffset)
                    set.entityOffset = glm::vec3(s.entityOffset->x, s.entityOffset->y, s.entityOffset->z);
                set.useDefault = s.default_ && *s.default_;
                set.removeIgnoreStartingValues = s.removeIgnoreStartingValues;
                if (s.easeData) {
                    set.hasEase = true;
                    set.easeType = static_cast<int>(s.easeData->type);
                    set.easeDuration = s.easeData->duration;
                }
                if (PERLIN_ENV("PERLIN_TRACE_CAMERA") && !game.cameraEffects.PresetAt(set.presetIndex))
                    Log("camera", "ignored set instruction: unregistered runtime preset index {}",
                        set.presetIndex);
                game.cameraEffects.Set(set);
            }
            if (p.spline) {
                const auto& d = *p.spline;
                if (d.loadFromJson.value_or(false)) {
                    // Named playback uses the complete registered definition, including its
                    // duration. A missing definition leaves the active camera unchanged.
                    if (auto registered =
                            game.cameraEffects.FindSpline(d.splineIdentifier.value_or(std::string())))
                        StartPacketSpline(game.cameraEffects, std::move(*registered));
                } else {
                    StartPacketSpline(game.cameraEffects,
                                      SplineFrom(d.splineIdentifier.value_or(std::string()), d.totalTime,
                                                 d.splineType.value_or("catmullrom"), d.curve,
                                                 d.progressKeyFrames, d.rotationOptions));
                }
            }
        });
    }

}
