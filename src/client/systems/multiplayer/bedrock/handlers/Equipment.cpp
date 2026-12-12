#include "network/java/1.12.2/Java1122Registry.hpp"
#include "client/systems/text/ChatFormat.hpp"
#include <set>
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "client/systems/multiplayer/ItemDamage.hpp"
#include <array>
#include "util/Env.hpp"
#include <cstdlib>
#include "client/systems/multiplayer/GameSession.hpp"
#include "world/movement/PlayerPhysics.hpp"
#include "world/movement/PerlinStatusEffect.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string_view>
#include "util/Log.hpp"

namespace perlin {
    using namespace proto;

    namespace {
        bool IntegerOf(const MetadataDictionaryEntry& e, int& out) {
            bool found = false;
            std::visit(
                [&](const auto& v) {
                    using T = std::decay_t<decltype(v)>;
                    if constexpr (std::is_same_v<T, int64_t>) {
                        out = static_cast<int>(v);
                        found = true;
                    } else if constexpr (std::is_same_v<T, std::monostate> || std::is_same_v<T, float>) {
                    } else {
                        std::visit(
                            [&](const auto& inner) {
                                using U = std::decay_t<decltype(inner)>;
                                if constexpr (std::is_same_v<U, int8_t> || std::is_same_v<U, int16_t> ||
                                              std::is_same_v<U, int32_t> || std::is_same_v<U, int64_t>) {
                                    out = static_cast<int>(inner);
                                    found = true;
                                }
                            },
                            v);
                    }
                },
                e.value);
            return found;
        }
    }

    void GameSession::RegisterEquipmentHandlers() {
        On<ClientStartItemCooldownPacket>([this](const ClientStartItemCooldownPacket& p) {
            if (motionState.runtimeId == 0)
                return;
            std::lock_guard lock(statusMutex);
            inventoryState.itemCooldowns.Start(p.category, p.duration);
            ++inventoryState.itemCooldownRevisions[itemcooldown::CategoryKey(p.category)];
        });

        On<PlayerHotbarPacket>([this](const PlayerHotbarPacket& p) {
            if (motionState.runtimeId == 0 || !p.selectSlot || p.selectedSlot > 8)
                return;
            std::lock_guard lock(statusMutex);
            inventory.selected = static_cast<int>(p.selectedSlot);
        });

        On<MobEquipmentPacket>([this](const MobEquipmentPacket& p) {
            if (motionState.runtimeId == 0 || p.runtimeEntityId != motionState.runtimeId ||
                p.windowId != WindowID::Inventory || p.selectedSlot > 8)
                return;
            std::lock_guard lock(statusMutex);
            // The native local-player branch only selects the hotbar slot.
            // InventorySlot/Content own item replacement; equipment updates for
            // remote actors are handled separately by EntityStateHandlers.
            inventory.selected = p.selectedSlot;
        });

        On<MobArmorEquipmentPacket>([this](const MobArmorEquipmentPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeEntityId != motionState.runtimeId)
                return;
            std::lock_guard lock(statusMutex);
            const ItemV4* items[]{&p.helmet, &p.chestplate, &p.leggings, &p.boots};
            for (int slot = 0; slot < 4; slot++) {
                inventory.armor[slot] = ConvertItemStack(*items[slot]);
                inventoryState.extraRaw[kInvArmor0 - 36 + slot] = *items[slot];
                ++inventoryState.itemSlotRevisions[kInvArmor0 + slot];
            }
        });

        On<PlayerArmorDamagePacket>([this](const PlayerArmorDamagePacket& p) {
            if (motionState.runtimeId == 0 || inventoryState.legacyInventory)
                return;
            std::lock_guard lock(statusMutex);
            for (const ArmorDamageEntry& entry : p.entries) {
                const int slot = static_cast<int>(entry.armorSlot);
                if (slot < 0 || slot >= 4)
                    continue;
                ItemV4& raw = inventoryState.extraRaw[kInvArmor0 - 36 + slot];
                if (SetItemDamage(raw, entry.damage)) {
                    inventory.armor[slot] = ConvertItemStack(raw);
                    ++inventoryState.itemSlotRevisions[kInvArmor0 + slot];
                }
            }
        });

        On<UpdateAttributesPacket>([this](const UpdateAttributesPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeEntityId != motionState.runtimeId)
                return;
            std::lock_guard lock(statusMutex);
            for (const PlayerAttributesEntry& a : p.attributes) {
                const std::string name = a.name.starts_with("minecraft:") ? a.name.substr(10) : a.name;
                if (name == "health") {
                    playerState.vitals.health = a.current;
                    playerState.vitals.maxHealth = a.max > 0 ? a.max : 20.0f;
                    playerState.vitals.known = true;
                } else if (name == "player.hunger") {
                    playerState.vitals.hunger = a.current;
                } else if (name == "player.saturation") {
                    playerState.vitals.saturation = a.current;
                } else if (name == "absorption") {
                    playerState.vitals.absorption = a.current;
                } else if (name == "player.level") {
                    playerState.vitals.level = static_cast<int>(a.current);
                } else if (name == "player.experience") {
                    playerState.vitals.xpProgress = std::clamp(a.current, 0.0f, 1.0f);
                }
            }
        });

        On<MovementEffectPacket>([this](const MovementEffectPacket& p) {
            if (motionState.runtimeId == 0 || p.runtimeId != motionState.runtimeId)
                return;

            const auto type = static_cast<uint32_t>(p.effectType);
            if (type > 1)
                return;
            std::lock_guard lock(statusMutex);
            playerState.pendingMovementEffects.push_back({type, p.effectDuration, p.tick});
        });

        On<MobEffectPacket>([this](const MobEffectPacket& p) {
            if (motionState.runtimeId == 0 || p.runtimeEntityId != motionState.runtimeId)
                return;
            if (p.eventId != MobEffectPacketEventId::Add && p.eventId != MobEffectPacketEventId::Update &&
                p.eventId != MobEffectPacketEventId::Remove)
                return;
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("effect", "id={} event={} duration={} serverTick={} afterAuthTick={}", p.effectId,
                    static_cast<int>(p.eventId), p.duration, p.tick, LastAuthTick());
            const bool on = p.eventId != MobEffectPacketEventId::Remove;
            std::lock_guard lock(statusMutex);
            playerState.pendingEffectUpdates.push_back(
                {p.tick, p.effectId, p.amplifier, on, p.duration, p.ambient, p.particles});
            auto existing = std::find_if(playerState.activeEffects.begin(), playerState.activeEffects.end(),
                                         [&](const ActiveEffect& effect) {
                                             return effect.id == p.effectId;
                                         });
            if (!on) {
                if (existing != playerState.activeEffects.end())
                    playerState.activeEffects.erase(existing);
                return;
            }

            const uint64_t now = LastAuthTick();
            const uint64_t stamp = p.tick != 0 ? p.tick : now;
            physics::bds::StatusEffectValue value{p.amplifier,
                                                  physics::bds::StatusEffectTicksAt(p.duration, stamp, now),
                                                  p.ambient, p.particles};
            if (existing != playerState.activeEffects.end()) {
                const int32_t remaining =
                    physics::bds::StatusEffectTicksAt(existing->duration, existing->appliedTick, now);
                if (remaining != 0)
                    value = physics::bds::MergeStatusEffect(
                        {existing->amplifier, remaining, existing->ambient, existing->particles}, value);
            }

            // The packet tick corrects history and shortens an already old
            // duration. Even a future-stamped effect begins its live countdown
            // immediately; the future timestamp is not an expiry-clock origin.
            ActiveEffect effect;
            effect.id = p.effectId;
            effect.amplifier = value.amplifier;
            effect.duration = value.duration;
            effect.appliedTick = now;
            effect.ambient = value.ambient;
            effect.particles = value.particles;
            if (existing != playerState.activeEffects.end())
                *existing = effect;
            else
                playerState.activeEffects.push_back(effect);
        });

        On<SetEntityDataPacket>([this](const SetEntityDataPacket& p) {
            if (motionState.runtimeId != 0 && p.runtimeEntityId != motionState.runtimeId)
                return;
            std::lock_guard lock(statusMutex);
            for (const MetadataDictionaryEntry& e : p.metadata) {
                int value = 0;
                if (e.key == MetadataDictionaryEntryKey::Flags && IntegerOf(e, value)) {
                    playerState.vitals.onFire = (value & 1) != 0;
                    if (motionState.runtimeId != 0) {
                        playerState.immobile = (value & (1 << 16)) != 0;
                        const bool usingItem = (value & (1 << 4)) != 0;
                        const bool wasUsingItem = playerState.serverUsingItem.exchange(usingItem);
                        // Flag snapshots also arrive for unrelated actor updates.
                        if (usingItem || wasUsingItem)
                            playerState.serverStoppedUsingItem = !usingItem;
                    }
                } else if (e.key == MetadataDictionaryEntryKey::Air && IntegerOf(e, value))
                    playerState.vitals.air = value;
                else if (e.key == MetadataDictionaryEntryKey::MaxAirdataMaxAir && IntegerOf(e, value) &&
                         value > 0)
                    playerState.vitals.maxAir = value;
            }
        });
    }

    void GameSession::RegisterHudHandlers() {
        On<LocatorBarPacket>([this](const LocatorBarPacket& p) {
            std::lock_guard lock(serverUi.locatorMutex);
            for (const LocatorBarWaypoint& entry : p.waypoints) {
                const auto it =
                    std::ranges::find_if(serverUi.locatorWaypoints, [&](const LocatorWaypoint& w) {
                        return w.id == entry.groupHandle.bytes;
                    });
                if (entry.action == LocatorBarWaypointAction::Remove) {
                    if (it != serverUi.locatorWaypoints.end())
                        serverUi.locatorWaypoints.erase(it);
                    continue;
                }
                LocatorWaypoint* target = nullptr;
                if (it != serverUi.locatorWaypoints.end()) {
                    target = &*it;
                } else {
                    serverUi.locatorWaypoints.push_back({});
                    target = &serverUi.locatorWaypoints.back();
                    target->id = entry.groupHandle.bytes;
                }
                const Waypoint& w = entry.waypoint;
                if (w.visible)
                    target->visible = *w.visible;
                if (w.worldPosition) {
                    target->hasPosition = true;
                    target->x = w.worldPosition->position.x;
                    target->y = w.worldPosition->position.y;
                    target->z = w.worldPosition->position.z;
                    target->dimension = w.worldPosition->dimensionId;
                }
                if (w.color) {
                    target->hasColor = true;
                    target->color = *w.color;
                }
                if (w.actorUniqueId) {
                    target->hasActor = true;
                    target->actorId = *w.actorUniqueId;
                }
            }
        });

        On<SetTitlePacket>([this](const SetTitlePacket& p) {
            std::lock_guard lock(statusMutex);
            const auto now = std::chrono::steady_clock::now();
            switch (p.type) {
            case SetTitlePacketType::Clear:
                serverUi.titleText.Clear(now);
                break;
            case SetTitlePacketType::Reset:
                serverUi.titleText.Reset(now);
                break;
            case SetTitlePacketType::SetTitle:
                serverUi.titleText.SetTitle(p.text, now);
                break;
            case SetTitlePacketType::SetTitleJson:
                serverUi.titleText.SetTitle(ui::FormatRawText(p.text), now);
                break;
            case SetTitlePacketType::SetSubtitle:
                serverUi.titleText.SetSubtitle(p.text, now);
                break;
            case SetTitlePacketType::SetSubtitleJson:
                serverUi.titleText.SetSubtitle(ui::FormatRawText(p.text), now);
                break;
            case SetTitlePacketType::ActionBarMessage:
                serverUi.titleText.SetAction(p.text, now);
                break;
            case SetTitlePacketType::ActionBarMessageJson:
                serverUi.titleText.SetAction(ui::FormatRawText(p.text), now);
                break;
            case SetTitlePacketType::SetDurations:
                serverUi.titleText.Durations(p.fadeInTime, p.stayTime, p.fadeOutTime, now);
                break;
            default:
                break;
            }
        });

        OnPartial<TextPacket>([this](const TextPacket& t) {
            if (t.type == TextPacketType::Popup || t.type == TextPacketType::Tip ||
                t.type == TextPacketType::JukeboxPopup) {
                std::lock_guard lock(statusMutex);
                serverUi.titleText.SetAction(t.message, TitleText::Clock::now());
            }
        });
    }

}
