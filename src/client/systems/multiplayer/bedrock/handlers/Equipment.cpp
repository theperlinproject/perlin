#include "client/systems/multiplayer/bedrock/handlers/Handlers.hpp"
#include "client/systems/mods/ActorWatch.hpp"
#include "client/systems/text/ChatFormat.hpp"
#include <set>
#include "client/systems/multiplayer/ItemNbtInfo.hpp"
#include "client/systems/multiplayer/ItemDamage.hpp"
#include <array>
#include "util/Env.hpp"
#include <cstdlib>
#include "client/systems/multiplayer/bedrock/GameSession.hpp"
#include "world/movement/PlayerPhysics.hpp"
#include "world/movement/StatusEffect.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string_view>
#include "util/Log.hpp"
#include <utility>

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
            if (game.Movement().runtimeId == 0)
                return;
            game.Cooldowns().running.Start(p.category, p.duration);
            ++game.inventoryState.itemCooldownRevisions[itemcooldown::CategoryKey(p.category)];
        });

        game.On<PlayerHotbarPacket>([&game](const PlayerHotbarPacket& p) {
            if (game.Movement().runtimeId == 0 || !p.selectSlot || p.selectedSlot > 8 ||
                game.bedrockPlayer.KeepsNewerSlot(static_cast<int>(p.selectedSlot)))
                return;
            game.Carried().inventory.selected = static_cast<int>(p.selectedSlot);
        });

        game.On<MobEquipmentPacket>([&game](const MobEquipmentPacket& p) {
            if (game.Movement().runtimeId == 0 || p.runtimeEntityId != game.Movement().runtimeId ||
                p.windowId != WindowID::Inventory || p.selectedSlot > 8)
                return;
            // The native local-player branch only selects the hotbar slot.
            // InventorySlot/Content own item replacement; equipment updates for
            // remote actors are handled separately by EntityStateHandlers.
            game.Carried().inventory.selected = p.selectedSlot;
        });

        game.On<MobArmorEquipmentPacket>([&game](const MobArmorEquipmentPacket& p) {
            if (game.Movement().runtimeId != 0 && p.runtimeEntityId != game.Movement().runtimeId)
                return;
            const ItemV4* items[]{&p.helmet, &p.chestplate, &p.leggings, &p.boots};
            for (int slot = 0; slot < 4; slot++) {
                game.Carried().inventory.armor[slot] = game.inventoryState.ConvertItemStack(*items[slot]);
                game.inventoryState.extraRaw[inventory::kArmor0 - 36 + slot] = *items[slot];
                ++game.inventoryState.itemSlotRevisions[inventory::kArmor0 + slot];
            }
        });

        game.On<PlayerArmorDamagePacket>([&game](const PlayerArmorDamagePacket& p) {
            auto& items = game.inventoryState;

            if (game.Movement().runtimeId == 0 || items.legacyInventory)
                return;
            for (const ArmorDamageEntry& entry : p.entries) {
                const int slot = static_cast<int>(entry.armorSlot);
                if (slot < 0 || slot >= 4)
                    continue;
                ItemV4& raw = items.extraRaw[inventory::kArmor0 - 36 + slot];
                if (SetItemDamage(raw, entry.damage)) {
                    game.Carried().inventory.armor[slot] = items.ConvertItemStack(raw);
                    ++items.itemSlotRevisions[inventory::kArmor0 + slot];
                }
            }
        });

        game.On<UpdateAttributesPacket>([&game](const UpdateAttributesPacket& p) {
            if (game.Movement().runtimeId != 0 && p.runtimeEntityId != game.Movement().runtimeId)
                return;
            for (const PlayerAttributesEntry& a : p.attributes) {
                const std::string name = a.name.starts_with("minecraft:") ? a.name.substr(10) : a.name;
                if (name == "health") {
                    game.Player().vitals.health = a.current;
                    game.Player().vitals.maxHealth = a.max > 0 ? a.max : 20.0f;
                    game.Player().vitals.known = true;
                } else if (name == "player.hunger") {
                    game.Player().vitals.hunger = a.current;
                } else if (name == "player.saturation") {
                    game.Player().vitals.saturation = a.current;
                } else if (name == "absorption") {
                    game.Player().vitals.absorption = a.current;
                } else if (name == "player.level") {
                    game.Player().vitals.level = static_cast<int>(a.current);
                } else if (name == "player.experience") {
                    game.Player().vitals.xpProgress = std::clamp(a.current, 0.0f, 1.0f);
                }
            }
        });

        game.On<MovementEffectPacket>([&game](const MovementEffectPacket& p) {
            if (game.Movement().runtimeId == 0 || p.runtimeId != game.Movement().runtimeId)
                return;

            const auto type = static_cast<uint32_t>(p.effectType);
            if (type > 1)
                return;
            game.Player().pendingMovementEffects.push_back({type, p.effectDuration, p.tick});
        });

        game.On<MobEffectPacket>([&game](const MobEffectPacket& p) {
            auto& player = game.Player();

            if (p.eventId != MobEffectPacketEventId::Add && p.eventId != MobEffectPacketEventId::Update &&
                p.eventId != MobEffectPacketEventId::Remove)
                return;
            const bool on = p.eventId != MobEffectPacketEventId::Remove;
            if (game.Movement().runtimeId == 0 || p.runtimeEntityId != game.Movement().runtimeId) {
                // The local input tick cannot date an effect on another actor.
                const auto duration = on ? std::optional<int32_t>{p.duration} : std::nullopt;
                game.Entities().SetSwingEffect(p.runtimeEntityId, p.effectId, p.amplifier, duration);
                mods::ActorWatch::Get().EffectSent(p.runtimeEntityId, p.effectId, p.amplifier, p.duration,
                                                   on);
                return;
            }
            const uint64_t now = game.Movement().LastAuthTick();
            const uint64_t stamp = p.tick != 0 ? p.tick : now;
            if (PERLIN_ENV("PERLIN_BLOCK_DEBUG"))
                Log("effect", "id={} event={} duration={} serverTick={} afterAuthTick={}", p.effectId,
                    static_cast<int>(p.eventId), p.duration, p.tick, now);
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
            auto& motion = game.Movement();
            auto& player = game.Player();

            if (motion.runtimeId != 0 && p.runtimeEntityId != motion.runtimeId)
                return;
            for (const MetadataDictionaryEntry& e : p.metadata) {
                int value = 0;
                if (e.key == MetadataDictionaryEntryKey::Flags && IntegerOf(e, value)) {
                    player.vitals.onFire = (value & 1) != 0;
                    if (motion.runtimeId != 0) {
                        player.immobile = (value & (1 << 16)) != 0;
                        const bool usingItem = (value & (1 << 4)) != 0;
                        player.ObserveServerItemUse(usingItem);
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
            auto& uiState = game.ServerUi();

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
            auto& uiState = game.ServerUi();

            const auto now = std::chrono::steady_clock::now();
            switch (p.type) {
            case SetTitlePacketType::Clear:
                uiState.titleText.Clear(now);
                break;
            case SetTitlePacketType::Reset:
                uiState.titleText.Reset(now);
                break;
            case SetTitlePacketType::SetTitle:
                uiState.titleText.SetTitle(p.text, now, TitleTextState::SubtitleTime::Own);
                break;
            case SetTitlePacketType::SetTitleJson:
                uiState.titleText.SetTitle(ui::FormatRawText(p.text), now, TitleTextState::SubtitleTime::Own);
                break;
            case SetTitlePacketType::SetSubtitle:
                uiState.titleText.SetSubtitle(p.text, now, TitleTextState::SubtitleTime::Own);
                break;
            case SetTitlePacketType::SetSubtitleJson:
                uiState.titleText.SetSubtitle(ui::FormatRawText(p.text), now,
                                              TitleTextState::SubtitleTime::Own);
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
            if (t.type == TextPacketType::Tip) {
                game.ServerUi().titleText.SetTip(t.message, TitleTextState::Clock::now());
            } else if (t.type == TextPacketType::JukeboxPopup) {
                // Packs take this text apart, so it is changed only when it names a translation.
                game.ServerUi().titleText.SetJukebox(
                    t.needsTranslation
                        ? ui::FormatTextPacket(static_cast<int>(TextPacketType::Translation), true, {},
                                               t.message, t.parameters)
                        : t.message,
                    TitleTextState::Clock::now());
            } else if (t.type == TextPacketType::Popup) {
                game.ServerUi().titleText.SetAction(t.message, TitleTextState::Clock::now());
            }
        });
    }

}
