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

    void bedrock::Handlers::BindEquipment(GameSession& game) {
        game.On<ClientStartItemCooldownPacket>([&game](const ClientStartItemCooldownPacket& p) {
            if (game.motionState.runtimeId == 0)
                return;
            std::lock_guard lock(game.statusMutex);
            game.inventoryState.itemCooldowns.Start(p.category, p.duration);
            ++game.inventoryState.itemCooldownRevisions[itemcooldown::CategoryKey(p.category)];
        });

        game.On<PlayerHotbarPacket>([&game](const PlayerHotbarPacket& p) {
            if (game.motionState.runtimeId == 0 || !p.selectSlot || p.selectedSlot > 8)
                return;
            std::lock_guard lock(game.statusMutex);
            game.inventory.selected = static_cast<int>(p.selectedSlot);
        });

        game.On<MobEquipmentPacket>([&game](const MobEquipmentPacket& p) {
            if (game.motionState.runtimeId == 0 || p.runtimeEntityId != game.motionState.runtimeId ||
                p.windowId != WindowID::Inventory || p.selectedSlot > 8)
                return;
            std::lock_guard lock(game.statusMutex);
            // The native local-player branch only selects the hotbar slot.
            // InventorySlot/Content own item replacement; equipment updates for
            // remote actors are handled separately by EntityStateHandlers.
            game.inventory.selected = p.selectedSlot;
        });

        game.On<MobArmorEquipmentPacket>([&game](const MobArmorEquipmentPacket& p) {
            if (game.motionState.runtimeId != 0 && p.runtimeEntityId != game.motionState.runtimeId)
                return;
            std::lock_guard lock(game.statusMutex);
            const ItemV4* items[]{&p.helmet, &p.chestplate, &p.leggings, &p.boots};
            for (int slot = 0; slot < 4; slot++) {
                game.inventory.armor[slot] = game.inventoryState.ConvertItemStack(*items[slot]);
                game.inventoryState.extraRaw[inventory::kArmor0 - 36 + slot] = *items[slot];
                ++game.inventoryState.itemSlotRevisions[inventory::kArmor0 + slot];
            }
        });

        game.On<PlayerArmorDamagePacket>([&game](const PlayerArmorDamagePacket& p) {
            auto& items = game.inventoryState;

            if (game.motionState.runtimeId == 0 || items.legacyInventory)
                return;
            std::lock_guard lock(game.statusMutex);
            for (const ArmorDamageEntry& entry : p.entries) {
                const int slot = static_cast<int>(entry.armorSlot);
                if (slot < 0 || slot >= 4)
                    continue;
                ItemV4& raw = items.extraRaw[inventory::kArmor0 - 36 + slot];
                if (SetItemDamage(raw, entry.damage)) {
                    game.inventory.armor[slot] = items.ConvertItemStack(raw);
                    ++items.itemSlotRevisions[inventory::kArmor0 + slot];
                }
            }
        });

        game.On<UpdateAttributesPacket>([&game](const UpdateAttributesPacket& p) {
            if (game.motionState.runtimeId != 0 && p.runtimeEntityId != game.motionState.runtimeId)
                return;
            std::lock_guard lock(game.statusMutex);
            for (const PlayerAttributesEntry& a : p.attributes) {
                const std::string name = a.name.starts_with("minecraft:") ? a.name.substr(10) : a.name;
                if (name == "health") {
                    game.playerState.vitals.health = a.current;
                    game.playerState.vitals.maxHealth = a.max > 0 ? a.max : 20.0f;
                    game.playerState.vitals.known = true;
                } else if (name == "player.hunger") {
                    game.playerState.vitals.hunger = a.current;
                } else if (name == "player.saturation") {
                    game.playerState.vitals.saturation = a.current;
                } else if (name == "absorption") {
                    game.playerState.vitals.absorption = a.current;
                } else if (name == "player.level") {
                    game.playerState.vitals.level = static_cast<int>(a.current);
                } else if (name == "player.experience") {
                    game.playerState.vitals.xpProgress = std::clamp(a.current, 0.0f, 1.0f);
                }
            }
        });

        game.On<MovementEffectPacket>([&game](const MovementEffectPacket& p) {
            if (game.motionState.runtimeId == 0 || p.runtimeId != game.motionState.runtimeId)
                return;

            const auto type = static_cast<uint32_t>(p.effectType);
            if (type > 1)
                return;
            std::lock_guard lock(game.statusMutex);
            game.playerState.pendingMovementEffects.push_back({type, p.effectDuration, p.tick});
        });

        game.On<MobEffectPacket>([&game](const MobEffectPacket& p) {
            auto& player = game.playerState;

            if (game.motionState.runtimeId == 0 || p.runtimeEntityId != game.motionState.runtimeId)
                return;
            if (p.eventId != MobEffectPacketEventId::Add && p.eventId != MobEffectPacketEventId::Update &&
                p.eventId != MobEffectPacketEventId::Remove)
                return;
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("effect", "id={} event={} duration={} serverTick={} afterAuthTick={}", p.effectId,
                    static_cast<int>(p.eventId), p.duration, p.tick, game.motionState.LastAuthTick());
            const bool on = p.eventId != MobEffectPacketEventId::Remove;
            std::lock_guard lock(game.statusMutex);
            player.pendingEffectUpdates.push_back(
                {p.tick, p.effectId, p.amplifier, on, p.duration, p.ambient, p.particles});
            auto existing = std::find_if(player.activeEffects.begin(), player.activeEffects.end(),
                                         [&](const session::LocalPlayerState::ActiveEffect& effect) {
                                             return effect.id == p.effectId;
                                         });
            if (!on) {
                if (existing != player.activeEffects.end())
                    player.activeEffects.erase(existing);
                return;
            }

            const uint64_t now = game.motionState.LastAuthTick();
            const uint64_t stamp = p.tick != 0 ? p.tick : now;
            physics::bds::StatusEffectValue value{p.amplifier,
                                                  physics::bds::StatusEffectTicksAt(p.duration, stamp, now),
                                                  p.ambient, p.particles};
            if (existing != player.activeEffects.end()) {
                const int32_t remaining =
                    physics::bds::StatusEffectTicksAt(existing->duration, existing->appliedTick, now);
                if (remaining != 0)
                    value = physics::bds::MergeStatusEffect(
                        {existing->amplifier, remaining, existing->ambient, existing->particles}, value);
            }

            // The packet tick corrects history and shortens an already old
            // duration. Even a future-stamped effect begins its live countdown
            // immediately; the future timestamp is not an expiry-clock origin.
            session::LocalPlayerState::ActiveEffect effect;
            effect.id = p.effectId;
            effect.amplifier = value.amplifier;
            effect.duration = value.duration;
            effect.appliedTick = now;
            effect.ambient = value.ambient;
            effect.particles = value.particles;
            if (existing != player.activeEffects.end())
                *existing = effect;
            else
                player.activeEffects.push_back(effect);
        });

        game.On<SetEntityDataPacket>([&game](const SetEntityDataPacket& p) {
            auto& motion = game.motionState;
            auto& player = game.playerState;

            if (motion.runtimeId != 0 && p.runtimeEntityId != motion.runtimeId)
                return;
            std::lock_guard lock(game.statusMutex);
            for (const MetadataDictionaryEntry& e : p.metadata) {
                int value = 0;
                if (e.key == MetadataDictionaryEntryKey::Flags && IntegerOf(e, value)) {
                    player.vitals.onFire = (value & 1) != 0;
                    if (motion.runtimeId != 0) {
                        player.immobile = (value & (1 << 16)) != 0;
                        const bool usingItem = (value & (1 << 4)) != 0;
                        const bool wasUsingItem = player.serverUsingItem.exchange(usingItem);
                        // Flag snapshots also arrive for unrelated actor updates.
                        if (usingItem || wasUsingItem)
                            player.serverStoppedUsingItem = !usingItem;
                    }
                } else if (e.key == MetadataDictionaryEntryKey::Air && IntegerOf(e, value))
                    player.vitals.air = value;
                else if (e.key == MetadataDictionaryEntryKey::MaxAirdataMaxAir && IntegerOf(e, value) &&
                         value > 0)
                    player.vitals.maxAir = value;
            }
        });
    }

    void bedrock::Handlers::BindHud(GameSession& game) {
        game.On<LocatorBarPacket>([&game](const LocatorBarPacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard lock(uiState.locatorMutex);
            for (const LocatorBarWaypoint& entry : p.waypoints) {
                const auto it =
                    std::ranges::find_if(uiState.locatorWaypoints, [&](const session::LocatorWaypoint& w) {
                        return w.id == entry.groupHandle.bytes;
                    });
                if (entry.action == LocatorBarWaypointAction::Remove) {
                    if (it != uiState.locatorWaypoints.end())
                        uiState.locatorWaypoints.erase(it);
                    continue;
                }
                session::LocatorWaypoint* target = nullptr;
                if (it != uiState.locatorWaypoints.end()) {
                    target = &*it;
                } else {
                    uiState.locatorWaypoints.push_back({});
                    target = &uiState.locatorWaypoints.back();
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

        game.On<SetTitlePacket>([&game](const SetTitlePacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard lock(game.statusMutex);
            const auto now = std::chrono::steady_clock::now();
            switch (p.type) {
            case SetTitlePacketType::Clear:
                uiState.titleText.Clear(now);
                break;
            case SetTitlePacketType::Reset:
                uiState.titleText.Reset(now);
                break;
            case SetTitlePacketType::SetTitle:
                uiState.titleText.SetTitle(p.text, now);
                break;
            case SetTitlePacketType::SetTitleJson:
                uiState.titleText.SetTitle(ui::FormatRawText(p.text), now);
                break;
            case SetTitlePacketType::SetSubtitle:
                uiState.titleText.SetSubtitle(p.text, now);
                break;
            case SetTitlePacketType::SetSubtitleJson:
                uiState.titleText.SetSubtitle(ui::FormatRawText(p.text), now);
                break;
            case SetTitlePacketType::ActionBarMessage:
                uiState.titleText.SetAction(p.text, now);
                break;
            case SetTitlePacketType::ActionBarMessageJson:
                uiState.titleText.SetAction(ui::FormatRawText(p.text), now);
                break;
            case SetTitlePacketType::SetDurations:
                uiState.titleText.Durations(p.fadeInTime, p.stayTime, p.fadeOutTime, now);
                break;
            default:
                break;
            }
        });

        game.OnPartial<TextPacket>([&game](const TextPacket& t) {
            if (t.type == TextPacketType::Popup || t.type == TextPacketType::Tip ||
                t.type == TextPacketType::JukeboxPopup) {
                std::lock_guard lock(game.statusMutex);
                game.serverUi.titleText.SetAction(t.message, TitleTextState::Clock::now());
            }
        });
    }

}
