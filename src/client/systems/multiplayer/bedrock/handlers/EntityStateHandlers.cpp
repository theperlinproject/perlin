#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "client/systems/attachable/Molang.hpp"
#include "util/Strings.hpp"

#include <cmath>

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void bedrock::Handlers::BindEntityState(GameSession& game) {
        game.On<PlayerListPacket>([&game](const PlayerListPacket& p) {
            auto& uiState = game.serverUi;

            for (const PlayerRecord& r : p.records) {
                const std::string key = UuidKey(r.uuid);
                if (r.type == PlayerRecordType::Add) {
                    auto skin = ConvertSkin(r.skinData);
                    game.entities.SetSkin(key, skin);
                    std::lock_guard<std::mutex> lk(uiState.tabMutex);
                    bool found = false;
                    for (session::TabPlayer& t : uiState.tabPlayers)
                        if (t.uuid == key) {
                            t.name = r.username;
                            t.skin = skin;
                            found = true;
                        }
                    if (!found) {
                        session::TabPlayer tp{key, r.username, skin};
                        tp.uid = r.entityUniqueId;
                        uiState.tabPlayers.push_back(std::move(tp));
                    }
                    for (session::TabPlayer& t : uiState.tabPlayers)
                        if (t.uuid == key) {
                            t.uid = r.entityUniqueId;
                            if (const auto pm = uiState.permByUid.find(t.uid); pm != uiState.permByUid.end())
                                t.perm = pm->second;
                        }
                } else {
                    game.entities.RemoveSkin(key);
                    std::lock_guard<std::mutex> lk(uiState.tabMutex);
                    uiState.tabPlayers.erase(std::remove_if(uiState.tabPlayers.begin(),
                                                            uiState.tabPlayers.end(),
                                                            [&](const session::TabPlayer& t) {
                                                                return t.uuid == key;
                                                            }),
                                             uiState.tabPlayers.end());
                }
            }
        });

        game.On<PlayerSkinPacket>([&game](const PlayerSkinPacket& p) {
            const std::string key = UuidKey(p.uuid);
            auto skin = ConvertSkin(p.skin);
            game.entities.SetSkin(key, skin, false);
            std::lock_guard<std::mutex> lk(game.serverUi.tabMutex);
            for (session::TabPlayer& t : game.serverUi.tabPlayers)
                if (t.uuid == key)
                    t.skin = skin;
        });

        game.On<MobEquipmentPacket>([&game](const MobEquipmentPacket& p) {
            if (game.motionState.runtimeId != 0 && p.runtimeEntityId == game.motionState.runtimeId)
                return;
            std::string name;
            if (const auto it = game.inventoryState.itemNames.find(p.item.networkId);
                p.item.networkId != 0 && it != game.inventoryState.itemNames.end())
                name = it->second;
            if (static_cast<int>(p.windowId) == 119)
                game.entities.SetOffHand(p.runtimeEntityId, name, static_cast<int>(p.item.metadata));
            else
                game.entities.SetHeld(p.runtimeEntityId, name, static_cast<int>(p.item.metadata));
        });

        game.On<MobArmorEquipmentPacket>([&game](const MobArmorEquipmentPacket& p) {
            if (game.motionState.runtimeId != 0 && p.runtimeEntityId == game.motionState.runtimeId)
                return;
            const ItemV4* items[] = {&p.helmet, &p.chestplate, &p.leggings, &p.boots};
            for (int slot = 0; slot < 4; ++slot) {
                const auto item = game.inventoryState.ConvertItemStack(*items[slot]);
                const int64_t color = item.hasColor ? static_cast<int64_t>(item.color & 0xFFFFFFu) : -1;
                game.entities.SetArmor(p.runtimeEntityId, slot, item.name, color, item.enchanted);
            }
        });

        game.On<AnimateEntityPacket>([&game](const AnimateEntityPacket& p) {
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
            game.entities.PlayServerAnimation(p.runtimeEntityIds, game.motionState.runtimeId, animation);
        });

        game.On<AnimatePacket>([&game](const AnimatePacket& p) {
            if (p.actionId == AnimatePacketActionId::SwingArm &&
                !(game.motionState.runtimeId != 0 && p.runtimeEntityId == game.motionState.runtimeId))
                game.entities.Swing(p.runtimeEntityId);
            if (p.actionId == AnimatePacketActionId::CriticalHit ||
                p.actionId == AnimatePacketActionId::MagicCriticalHit) {
                entity::Entity e;
                if (!game.entities.Find(p.runtimeEntityId, e))
                    return;
                session::ParticleEvent pe;
                pe.name = p.actionId == AnimatePacketActionId::CriticalHit
                              ? "minecraft:critical_hit_emitter"
                              : "minecraft:magic_critical_hit_emitter";
                pe.x = e.pos.x;
                pe.y = e.pos.y + 1.0;
                pe.z = e.pos.z;
                game.PushParticle(std::move(pe));
            }
        });

        game.On<EntityEventPacket>([&game](const EntityEventPacket& p) {
            auto& entities = game.entities;
            auto& motion = game.motionState;

            if (p.eventId == EntityEventPacketEventId::ArrowShake)
                entities.ArrowShake(p.runtimeEntityId);
            if (p.eventId == EntityEventPacketEventId::HurtAnimation &&
                !(motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId))
                entities.Hurt(p.runtimeEntityId);
            if (p.eventId == EntityEventPacketEventId::DeathAnimation &&
                !(motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId))
                entities.Die(p.runtimeEntityId);

            if (p.eventId == EntityEventPacketEventId::ArmSwing &&
                !(motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId))
                entities.Swing(p.runtimeEntityId);
        });

        game.On<UpdateAttributesPacket>([&game](const UpdateAttributesPacket& p) {
            auto& player = game.playerState;

            if (game.motionState.runtimeId == 0 || p.runtimeEntityId != game.motionState.runtimeId) {
                for (const PlayerAttributesEntry& a : p.attributes) {
                    game.entities.SetAttribute(p.runtimeEntityId, a.name, a.min, a.current, a.max);
                    if (a.name == "minecraft:health")
                        game.entities.SetHealth(p.runtimeEntityId, a.current);
                }
                return;
            }
            {
                std::lock_guard lk(player.attrMutex);
                if (!p.attributes.empty())
                    player.pendingAttributeUpdates.push_back({p.tick, p.attributes});
                for (const PlayerAttributesEntry& a : p.attributes) {
                    // The movement consumer compares stamped values with its
                    // saved frame before deciding whether live prediction
                    // should be replaced. Health and other actor data remain
                    // immediately available to their existing consumers.
                    if (!game.IsMovementAttribute(a.name))
                        player.ownAttributes[a.name] = a.current;
                }
            }
            for (const PlayerAttributesEntry& a : p.attributes) {
                if (a.name == "minecraft:health") {
                    const bool recent =
                        std::chrono::steady_clock::now() - player.lastHurtAt < std::chrono::milliseconds(250);
                    if (player.lastHealth >= 0.0f && a.current < player.lastHealth - 0.01f &&
                        a.current > 0.0f && !recent)
                        game.NoteHurt();
                    player.lastHealth = a.current;
                    std::lock_guard<std::mutex> lk(player.deathMutex);
                    if (a.current > 0.0f && player.deathPending) {
                        player.deathPending = false;
                        player.deathCause.clear();
                    } else if (a.current <= 0.0f) {
                        player.deathPending = true;
                    }
                }
            }
        });

        game.On<EntityEventPacket>([&game](const EntityEventPacket& p) {
            auto& motion = game.motionState;
            auto& player = game.playerState;

            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId &&
                p.eventId == EntityEventPacketEventId::ChargedItem)
                player.chargedItemUseReset = true;
            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId &&
                p.eventId == EntityEventPacketEventId::HurtAnimation)
                game.NoteHurt();
            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId &&
                p.eventId == EntityEventPacketEventId::DeathAnimation) {
                Log("bedrock", "own death animation");
                std::lock_guard<std::mutex> lk(player.deathMutex);
                if (player.lastHealth <= 0.01f)
                    player.deathPending = true;
            }
        });

        game.On<EntityEventPacket>([&game](const EntityEventPacket& p) {
            auto& motion = game.motionState;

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
            session::SoundRequest r;
            const bool self = motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId;
            if (self && (p.eventId == EntityEventPacketEventId::EatingItem))
                return;
            if (self) {
                r.entityType = "minecraft:player";
                r.x = motion.pose.x;
                r.y = motion.pose.y;
                r.z = motion.pose.z;
            } else {
                entity::Entity e;
                if (!game.entities.Find(p.runtimeEntityId, e))
                    return;
                r.entityType = e.type;
                r.x = static_cast<float>(e.pos.x);
                r.y = static_cast<float>(e.pos.y);
                r.z = static_cast<float>(e.pos.z);
                r.baby = e.Has(entity::flag::Baby);
            }
            if (direct) {
                r.kind = session::SoundRequest::Kind::Named;
                r.name = direct;
                r.entityType.clear();
            } else {
                r.kind = session::SoundRequest::Kind::Level;
                r.name = event;
            }
            game.PushSound(std::move(r));
        });

        game.On<SpawnParticleEffectPacket>([&game](const SpawnParticleEffectPacket& p) {
            session::ParticleEvent pe;
            pe.name = p.particleName;
            if (p.molangVariables)
                pe.molang = *p.molangVariables;
            pe.x = p.position.x;
            pe.y = p.position.y;
            pe.z = p.position.z;
            game.PushParticle(std::move(pe));
        });

        game.On<EntityEventPacket>([&game](const EntityEventPacket& p) {
            auto& motion = game.motionState;

            if (p.eventId != EntityEventPacketEventId::ConsumeTotem)
                return;
            glm::dvec3 at{motion.pose.x, motion.pose.y - 0.72, motion.pose.z}; // local pose is eye position
            if (motion.runtimeId != 0 && p.runtimeEntityId == motion.runtimeId) {
                std::lock_guard<std::mutex> lk(game.worldState.settingsMutex);
                game.worldState.screenAnimation = {GameSession::kTotemScreenAnimation,
                                                   std::chrono::steady_clock::now()};
            } else {
                entity::Entity e;
                if (!game.entities.Find(p.runtimeEntityId, e))
                    return;
                at = {e.pos.x, e.pos.y + 0.9, e.pos.z};
            }
            session::ParticleEvent pe;
            pe.event = 20065;
            pe.x = at.x;
            pe.y = at.y;
            pe.z = at.z;
            game.PushParticle(std::move(pe));
        });

        game.On<SetEntityLinkPacket>([&game](const SetEntityLinkPacket& p) {
            auto& motion = game.motionState;

            const int64_t rider =
                p.link.riderEntityId == 0 ? static_cast<int64_t>(motion.uniqueId) : p.link.riderEntityId;
            game.entities.SetVehicle(rider, p.link.type == 0 ? 0 : p.link.riddenEntityId);
            if (rider == static_cast<int64_t>(motion.uniqueId)) {
                motion.ridingUid = p.link.type == 0 ? 0 : p.link.riddenEntityId;
                motion.ridingDriver = p.link.type == 1;
            }
            if (PERLIN_ENV("PERLIN_NETWORK_DEBUG"))
                Log("bedrock", "link rider={} vehicle={} type={}", rider, p.link.riddenEntityId,
                    int(p.link.type));
        });
    }
}
