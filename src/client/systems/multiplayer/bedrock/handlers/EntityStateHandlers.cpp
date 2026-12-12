#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "client/systems/attachable/Molang.hpp"
#include "util/Strings.hpp"

#include <cmath>

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void GameSession::RegisterEntityStateHandlers() {
        On<PlayerListPacket>([this](const PlayerListPacket& p) {
            for (const PlayerRecord& r : p.records) {
                const std::string key = UuidKey(r.uuid);
                if (r.type == PlayerRecordType::Add) {
                    auto skin = ConvertSkin(r.skinData);
                    entities.SetSkin(key, skin);
                    std::lock_guard<std::mutex> lk(serverUi.tabMutex);
                    bool found = false;
                    for (TabPlayer& t : serverUi.tabPlayers)
                        if (t.uuid == key) {
                            t.name = r.username;
                            t.skin = skin;
                            found = true;
                        }
                    if (!found) {
                        TabPlayer tp{key, r.username, skin};
                        tp.uid = r.entityUniqueId;
                        serverUi.tabPlayers.push_back(std::move(tp));
                    }
                    for (TabPlayer& t : serverUi.tabPlayers)
                        if (t.uuid == key) {
                            t.uid = r.entityUniqueId;
                            if (const auto pm = serverUi.permByUid.find(t.uid);
                                pm != serverUi.permByUid.end())
                                t.perm = pm->second;
                        }
                } else {
                    entities.RemoveSkin(key);
                    std::lock_guard<std::mutex> lk(serverUi.tabMutex);
                    serverUi.tabPlayers.erase(std::remove_if(serverUi.tabPlayers.begin(),
                                                             serverUi.tabPlayers.end(),
                                                             [&](const TabPlayer& t) {
                                                                 return t.uuid == key;
                                                             }),
                                              serverUi.tabPlayers.end());
                }
            }
        });

        On<PlayerSkinPacket>([this](const PlayerSkinPacket& p) {
            const std::string key = UuidKey(p.uuid);
            auto skin = ConvertSkin(p.skin);
            entities.SetSkin(key, skin, false);
            std::lock_guard<std::mutex> lk(serverUi.tabMutex);
            for (TabPlayer& t : serverUi.tabPlayers)
                if (t.uuid == key)
                    t.skin = skin;
        });

        On<MobEquipmentPacket>([this](const MobEquipmentPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId)
                return;
            std::string name;
            if (const auto it = inventoryState.itemNames.find(p.item.networkId);
                p.item.networkId != 0 && it != inventoryState.itemNames.end())
                name = it->second;
            if (static_cast<int>(p.windowId) == 119)
                entities.SetOffHand(p.runtimeEntityId, name, static_cast<int>(p.item.metadata));
            else
                entities.SetHeld(p.runtimeEntityId, name, static_cast<int>(p.item.metadata));
        });

        On<MobArmorEquipmentPacket>([this](const MobArmorEquipmentPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId)
                return;
            const ItemV4* items[] = {&p.helmet, &p.chestplate, &p.leggings, &p.boots};
            for (int slot = 0; slot < 4; ++slot) {
                const auto item = ConvertItemStack(*items[slot]);
                const int64_t color = item.hasColor ? static_cast<int64_t>(item.color & 0xFFFFFFu) : -1;
                entities.SetArmor(p.runtimeEntityId, slot, item.name, color, item.enchanted);
            }
        });

        On<AnimateEntityPacket>([this](const AnimateEntityPacket& p) {
            constexpr size_t maxIdentifier = 256;
            constexpr size_t maxExpression = 1024;
            if (p.animation.empty() || p.animation.size() > maxIdentifier ||
                p.nextState.size() > maxIdentifier || p.controller.size() > maxIdentifier ||
                p.stopCondition.size() > maxExpression || !std::isfinite(p.blendOutTime) ||
                p.runtimeEntityIds.empty())
                return;

            auto animation = std::make_shared<entity::ServerAnimation>();
            animation->animation = str::Lower(p.animation);
            animation->controller = str::Lower(p.controller);
            animation->nextState = str::Lower(p.nextState);
            animation->blendOutTime = std::max(p.blendOutTime, 0.0f);
            if (!p.stopCondition.empty()) {
                auto expression = molang::Expr::Parse(p.stopCondition);
                if (!expression->Ok())
                    return;
                animation->stop = std::move(expression);
            }
            entities.PlayServerAnimation(p.runtimeEntityIds, motionState.runtimeId, animation);
        });

        On<AnimatePacket>([this](const AnimatePacket& p) {
            if (p.actionId == AnimatePacketActionId::SwingArm &&
                !(motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId))
                entities.Swing(p.runtimeEntityId);
            if (p.actionId == AnimatePacketActionId::CriticalHit ||
                p.actionId == AnimatePacketActionId::MagicCriticalHit) {
                entity::Entity e;
                if (!entities.Find(p.runtimeEntityId, e))
                    return;
                ParticleEvent pe;
                pe.name = p.actionId == AnimatePacketActionId::CriticalHit
                              ? "minecraft:critical_hit_emitter"
                              : "minecraft:magic_critical_hit_emitter";
                pe.x = e.pos.x;
                pe.y = e.pos.y + 1.0;
                pe.z = e.pos.z;
                PushParticle(std::move(pe));
            }
        });

        On<EntityEventPacket>([this](const EntityEventPacket& p) {
            if (p.eventId == EntityEventPacketEventId::ArrowShake)
                entities.ArrowShake(p.runtimeEntityId);
            if (p.eventId == EntityEventPacketEventId::HurtAnimation &&
                !(motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId))
                entities.Hurt(p.runtimeEntityId);
            if (p.eventId == EntityEventPacketEventId::DeathAnimation &&
                !(motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId))
                entities.Die(p.runtimeEntityId);

            if (p.eventId == EntityEventPacketEventId::ArmSwing &&
                !(motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId))
                entities.Swing(p.runtimeEntityId);
        });

        On<UpdateAttributesPacket>([this](const UpdateAttributesPacket& p) {
            if (motionState.runtimeId == 0 || p.runtimeEntityId != motionState.runtimeId) {
                for (const PlayerAttributesEntry& a : p.attributes) {
                    entities.SetAttribute(p.runtimeEntityId, a.name, a.min, a.current, a.max);
                    if (a.name == "minecraft:health")
                        entities.SetHealth(p.runtimeEntityId, a.current);
                }
                return;
            }
            {
                std::lock_guard lk(playerState.attrMutex);
                if (!p.attributes.empty())
                    playerState.pendingAttributeUpdates.push_back({p.tick, p.attributes});
                for (const PlayerAttributesEntry& a : p.attributes) {
                    // The movement consumer compares stamped values with its
                    // saved frame before deciding whether live prediction
                    // should be replaced. Health and other actor data remain
                    // immediately available to their existing consumers.
                    if (!IsMovementAttribute(a.name))
                        playerState.ownAttributes[a.name] = a.current;
                }
            }
            for (const PlayerAttributesEntry& a : p.attributes) {
                if (a.name == "minecraft:health") {
                    const bool recent = std::chrono::steady_clock::now() - playerState.lastHurtAt <
                                        std::chrono::milliseconds(250);
                    if (playerState.lastHealth >= 0.0f && a.current < playerState.lastHealth - 0.01f &&
                        a.current > 0.0f && !recent)
                        NoteHurt();
                    playerState.lastHealth = a.current;
                    std::lock_guard<std::mutex> lk(playerState.deathMutex);
                    if (a.current > 0.0f && playerState.deathPending) {
                        playerState.deathPending = false;
                        playerState.deathCause.clear();
                    } else if (a.current <= 0.0f) {
                        playerState.deathPending = true;
                    }
                }
            }
        });

        On<EntityEventPacket>([this](const EntityEventPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId &&
                p.eventId == EntityEventPacketEventId::ChargedItem)
                playerState.chargedItemUseReset = true;
            if (motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId &&
                p.eventId == EntityEventPacketEventId::HurtAnimation)
                NoteHurt();
            if (motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId &&
                p.eventId == EntityEventPacketEventId::DeathAnimation) {
                Log("bedrock", "own death animation");
                std::lock_guard<std::mutex> lk(playerState.deathMutex);
                if (playerState.lastHealth <= 0.01f)
                    playerState.deathPending = true;
            }
        });

        On<EntityEventPacket>([this](const EntityEventPacket& p) {
            const char* event = nullptr;
            const char* direct = nullptr;
            switch (p.eventId) {
            case EntityEventPacketEventId::HurtAnimation:
                event = "hurt";
                break;
            case EntityEventPacketEventId::DeathAnimation:
                event = "death";
                break;
            case EntityEventPacketEventId::ElderGuardianCurse:
                event = "elderguardian.curse";
                break;
            case EntityEventPacketEventId::EatingItem:
                event = "eat";
                break;
            case EntityEventPacketEventId::WitchDrinkPotion:
                event = "drink";
                break;
            case EntityEventPacketEventId::PlayerAddXpLevels:
                direct = "random.levelup";
                break;
            case EntityEventPacketEventId::CreeperPrimeFuse:
                direct = "random.fuse";
                break;
            case EntityEventPacketEventId::ConsumeTotem:
                direct = "random.totem";
                break;
            default:
                break;
            }
            if (!event && !direct)
                return;
            SoundRequest r;
            const bool self = motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId;
            if (self && (p.eventId == EntityEventPacketEventId::EatingItem))
                return;
            if (self) {
                r.entityType = "minecraft:player";
                r.x = motionState.pose.x;
                r.y = motionState.pose.y;
                r.z = motionState.pose.z;
            } else {
                entity::Entity e;
                if (!entities.Find(p.runtimeEntityId, e))
                    return;
                r.entityType = e.type;
                r.x = static_cast<float>(e.pos.x);
                r.y = static_cast<float>(e.pos.y);
                r.z = static_cast<float>(e.pos.z);
                r.baby = e.Has(entity::flag::Baby);
            }
            if (direct) {
                r.kind = SoundRequest::Kind::Named;
                r.name = direct;
                r.entityType.clear();
            } else {
                r.kind = SoundRequest::Kind::Level;
                r.name = event;
            }
            PushSound(std::move(r));
        });

        On<SpawnParticleEffectPacket>([this](const SpawnParticleEffectPacket& p) {
            ParticleEvent pe;
            pe.name = p.particleName;
            if (p.molangVariables)
                pe.molang = *p.molangVariables;
            pe.x = p.position.x;
            pe.y = p.position.y;
            pe.z = p.position.z;
            PushParticle(std::move(pe));
        });

        On<EntityEventPacket>([this](const EntityEventPacket& p) {
            if (p.eventId != EntityEventPacketEventId::ConsumeTotem)
                return;
            glm::dvec3 at{motionState.pose.x, motionState.pose.y - 0.72,
                          motionState.pose.z}; // local pose is eye position
            if (motionState.runtimeId != 0 && p.runtimeEntityId == motionState.runtimeId) {
                std::lock_guard<std::mutex> lk(worldState.settingsMutex);
                worldState.screenAnimation = {kTotemScreenAnimation, std::chrono::steady_clock::now()};
            } else {
                entity::Entity e;
                if (!entities.Find(p.runtimeEntityId, e))
                    return;
                at = {e.pos.x, e.pos.y + 0.9, e.pos.z};
            }
            ParticleEvent pe;
            pe.event = 20065;
            pe.x = at.x;
            pe.y = at.y;
            pe.z = at.z;
            PushParticle(std::move(pe));
        });

        On<SetEntityLinkPacket>([this](const SetEntityLinkPacket& p) {
            const int64_t rider =
                p.link.riderEntityId == 0 ? static_cast<int64_t>(motionState.uniqueId) : p.link.riderEntityId;
            entities.SetVehicle(rider, p.link.type == 0 ? 0 : p.link.riddenEntityId);
            if (rider == static_cast<int64_t>(motionState.uniqueId)) {
                motionState.ridingUid = p.link.type == 0 ? 0 : p.link.riddenEntityId;
                motionState.ridingDriver = p.link.type == 1;
            }
            if (PERLIN_ENV("PERLIN_NETWORK_DEBUG"))
                Log("bedrock", "link rider={} vehicle={} type={}", rider, p.link.riddenEntityId,
                    int(p.link.type));
        });
    }
}
