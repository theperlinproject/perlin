#include "client/systems/multiplayer/bedrock/inventory/Actions.hpp"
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
        bool FindNbtInt(const std::vector<uint8_t>& nbt, const char* name, int& out) {
            const size_t n = std::strlen(name);
            for (size_t i = 0; i + n + 3 <= nbt.size(); i++) {
                if (nbt[i] != 0x03)
                    continue;
                if (i + 3 + n + 4 <= nbt.size() && nbt[i + 1] == n && nbt[i + 2] == 0 &&
                    std::memcmp(&nbt[i + 3], name, n) == 0) {
                    int32_t v;
                    std::memcpy(&v, &nbt[i + 3 + n], 4);
                    out = v;
                    return true;
                }
                if (i + 2 + n < nbt.size() && nbt[i + 1] == n && std::memcmp(&nbt[i + 2], name, n) == 0) {
                    uint32_t raw = 0;
                    int shift = 0;
                    size_t p = i + 2 + n;
                    while (p < nbt.size() && shift < 35) {
                        const uint8_t b = nbt[p++];
                        raw |= static_cast<uint32_t>(b & 0x7f) << shift;
                        if (!(b & 0x80))
                            break;
                        shift += 7;
                    }
                    out = static_cast<int>((raw >> 1) ^ (~(raw & 1) + 1));
                    return true;
                }
            }
            return false;
        }

        bool FindNbtString(const std::vector<uint8_t>& nbt, const char* name, std::string& out) {
            const size_t n = std::strlen(name);
            for (size_t i = 0; i + n + 4 <= nbt.size(); i++) {
                if (nbt[i] != 0x08)
                    continue;
                size_t p = 0;
                if (nbt[i + 1] == n && nbt[i + 2] == 0 && std::memcmp(&nbt[i + 3], name, n) == 0)
                    p = i + 3 + n;
                else if (nbt[i + 1] == n && std::memcmp(&nbt[i + 2], name, n) == 0)
                    p = i + 2 + n;
                else
                    continue;
                size_t len = 0;
                if (p + 2 <= nbt.size() && nbt[i + 2] == 0 && nbt[i + 1] == n) {
                    len = nbt[p] | (static_cast<size_t>(nbt[p + 1]) << 8);
                    p += 2;
                } else {
                    int shift = 0;
                    while (p < nbt.size() && shift < 35) {
                        const uint8_t b = nbt[p++];
                        len |= static_cast<size_t>(b & 0x7f) << shift;
                        if (!(b & 0x80))
                            break;
                        shift += 7;
                    }
                }
                if (len == 0 || p + len > nbt.size() || len > 256)
                    continue;
                out.assign(reinterpret_cast<const char*>(&nbt[p]), len);
                return true;
            }
            return false;
        }

        bool Contains(const std::vector<uint8_t>& bytes, const char* text) {
            const size_t n = std::strlen(text);
            if (bytes.size() < n)
                return false;
            return std::search(bytes.begin(), bytes.end(), text, text + n) != bytes.end();
        }

        bool IsChargedCrossbow(const GameSession::ItemStackInfo& item,
                               const std::map<int, std::string>& registry) {
            if (item.Empty() || item.name != "minecraft:crossbow" || item.chargedItemCount <= 0 ||
                item.chargedItemName.empty() || item.chargedItemName == "minecraft:air")
                return false;
            // Native loaded-state detection checks a resolved non-null item,
            // without restricting it to the vanilla projectile whitelist.
            return std::ranges::any_of(registry, [&](const auto& entry) {
                return entry.first != 0 && entry.second == item.chargedItemName;
            });
        }

    }
    void GameSession::ResetPlayerState() {
        ResetLocalPlayer();
        connectionState.shieldItemId = -1;
        ResetServerGui();
        cameraEffects.Reset();
        {
            std::lock_guard locatorLock(serverUi.locatorMutex);
            serverUi.locatorWaypoints.clear();
            serverUi.trackedPlayerLocations.clear();
        }
        {
            std::lock_guard lock(worldState.settingsMutex);
            worldState.screenAnimation = {};
        }
        std::lock_guard lock(statusMutex);
        inventoryState.ResetRevisions();
        playerState.vitals = Vitals{};
        ResetActiveEffectsLocked();
        inventoryState.itemCooldowns.Clear();
        inventoryState.itemCooldownDefinitions.clear();
        inventory = InventoryView{};
        ResetContainerStateLocked();
        for (ItemV4& raw : inventoryState.inventoryRaw)
            raw = ItemV4{};
        for (ItemV4& raw : inventoryState.extraRaw)
            raw = ItemV4{};
        ForgetInventoryRequestsLocked(false);
        motionState.ridingUid = 0;
        playerState.immobile = false;
        inventoryState.recipes.clear();
        ResetCreativeCatalogLocked();
        inventoryState.craftedRecipe = -1;
        serverUi.titleText = TitleText{};
    }

    GameSession::Vitals GameSession::GetVitals() const {
        std::lock_guard lock(statusMutex);
        Vitals current = playerState.vitals;
        current.regeneration = current.hungerEffect = current.poison = current.wither = false;
        const uint64_t now = LastAuthTick();
        for (const ActiveEffect& effect : playerState.activeEffects) {
            if (physics::bds::StatusEffectTicksAt(effect.duration, effect.appliedTick, now) == 0)
                continue;
            switch (effect.id) {
            case 10:
                current.regeneration = true;
                break;
            case 17:
                current.hungerEffect = true;
                break;
            case 19:
                current.poison = true;
                break;
            case 20:
                current.wither = true;
                break;
            default:
                break;
            }
        }
        return current;
    }

    GameSession::InventoryView GameSession::GetInventory() const {
        std::lock_guard lock(statusMutex);
        return inventory;
    }

    void GameSession::TickItemCooldowns() {
        std::lock_guard lock(statusMutex);
        inventoryState.itemCooldowns.Tick();
        for (auto it = javaPlay.cooldowns1122.begin(); it != javaPlay.cooldowns1122.end();) {
            if (--it->second <= 0)
                it = javaPlay.cooldowns1122.erase(it);
            else
                ++it;
        }
    }

    int32_t GameSession::ItemCooldownTicks(std::string_view itemName) const {
        std::lock_guard lock(statusMutex);
        if (IsJava1122()) {
            for (const auto& [id, ticks] : javaPlay.cooldowns1122)
                if (java::v1122::ItemName(id, 0) == itemName)
                    return ticks;
            return 0;
        }
        const auto it = inventoryState.itemCooldownDefinitions.find(itemName);
        return it == inventoryState.itemCooldownDefinitions.end()
                   ? 0
                   : inventoryState.itemCooldowns.Remaining(it->second.category);
    }

    bool GameSession::ItemUseOnCooldown(std::string_view itemName) const {
        if (IsJava1122())
            return ItemCooldownTicks(itemName) > 0;
        std::lock_guard lock(statusMutex);
        const auto it = inventoryState.itemCooldownDefinitions.find(itemName);
        return it != inventoryState.itemCooldownDefinitions.end() &&
               it->second.type == itemcooldown::Type::Use &&
               inventoryState.itemCooldowns.Active(it->second.category);
    }

    bool GameSession::HeldItemUseOnCooldown() const {
        if (IsJava1122()) {
            std::lock_guard lock(statusMutex);
            return javaPlay.cooldowns1122.contains(
                javaPlay.inventory.player[useOffhand ? 45 : 36 + std::clamp(inventory.selected, 0, 8)].id);
        }
        std::lock_guard lock(statusMutex);
        const int selected = std::clamp(inventory.selected, 0, 8);

        if (IsJava()) {
            const auto& item = useOffhand ? inventory.offhand : inventory.hotbar[selected];
            return javaPlay.modern && inventoryState.itemCooldowns.Active(item.name);
        }

        const ItemV4& item = useOffhand ? inventoryState.extraRaw[kInvOffhand - kInvArmor0]
                                        : inventoryState.inventoryRaw[selected];
        return ItemOnCooldownLocked(item, itemcooldown::Type::Use);
    }

    bool GameSession::HeldItemIsChargedCrossbow() const {
        std::lock_guard lock(statusMutex);
        const auto& item =
            useOffhand ? inventory.offhand : inventory.hotbar[std::clamp(inventory.selected, 0, 8)];
        return IsChargedCrossbow(item, inventoryState.itemNames);
    }

    bool GameSession::CanStartUsingHeldItem(bool inWaterOrRain) const {
        std::lock_guard lock(statusMutex);
        const int selected = std::clamp(inventory.selected, 0, 8);
        const auto& item = useOffhand ? inventory.offhand : inventory.hotbar[selected];
        if (item.Empty())
            return false;
        if (item.name == "minecraft:crossbow")
            return !IsChargedCrossbow(item, inventoryState.itemNames);
        if (item.name != "minecraft:trident")
            return true;
        const ItemV4& raw = useOffhand ? inventoryState.extraRaw[kInvOffhand - kInvArmor0]
                                       : inventoryState.inventoryRaw[selected];
        const auto* nbt = bedrock::actions::NbtOf(raw);
        if (!nbt)
            return true;
        const ItemNbtInfo parsed = ParseItemNbt(*nbt);
        if (!parsed.ok)
            return true;
        // TridentItem::use reads the low signed short of the root IntTag.
        // The matched builtin is registered with maximum damage 250.
        const int16_t damage =
            parsed.damageTagType == 3 ? std::bit_cast<int16_t>(static_cast<uint16_t>(parsed.damage)) : 0;
        if (damage >= 250)
            return false;
        // EnchantUtils::getEnchantLevel uses the active "ench" list, not
        // StoredEnchantments, and selects the first matching enchantment.
        for (const auto& [id, level] : parsed.activeEnchants)
            if (id == 30)
                return level == 0 || inWaterOrRain;
        return true;
    }

    int GameSession::HeldItemEnchantLevel(int id) const {
        std::lock_guard lock(statusMutex);
        const int selected = std::clamp(inventory.selected, 0, 8);
        if (IsJava()) {
            for (const auto& [enchant, level] : inventory.hotbar[selected].enchants)
                if (enchant == id)
                    return level;
            return 0;
        }
        const ItemV4& raw = useOffhand ? inventoryState.extraRaw[kInvOffhand - kInvArmor0]
                                       : inventoryState.inventoryRaw[selected];
        if (raw.networkId == 0 || raw.count == 0)
            return 0;
        const auto* nbt = bedrock::actions::NbtOf(raw);
        if (!nbt)
            return 0;
        const ItemNbtInfo parsed = ParseItemNbt(*nbt);
        if (parsed.ok)
            for (const auto& [enchant, level] : parsed.activeEnchants)
                if (enchant == id)
                    return level;
        return 0;
    }

    bool GameSession::ItemOnCooldownLocked(const ItemV4& item,
                                           std::optional<itemcooldown::Type> action) const {
        if (item.networkId == 0 || item.count == 0)
            return false;
        const auto name = inventoryState.itemNames.find(item.networkId);
        if (name == inventoryState.itemNames.end())
            return false;
        const auto definition = inventoryState.itemCooldownDefinitions.find(name->second);
        return definition != inventoryState.itemCooldownDefinitions.end() &&
               (!action || definition->second.type == *action) &&
               inventoryState.itemCooldowns.Active(definition->second.category);
    }

    std::vector<GameSession::ServerMovementEffect> GameSession::TakeMovementEffects() {
        std::lock_guard lock(statusMutex);
        std::vector<ServerMovementEffect> effects;
        effects.swap(playerState.pendingMovementEffects);
        return effects;
    }

    std::vector<GameSession::EffectUpdate> GameSession::TakeEffectUpdates() {
        std::lock_guard lock(statusMutex);
        std::vector<EffectUpdate> updates;
        updates.swap(playerState.pendingEffectUpdates);
        return updates;
    }

    int GameSession::WaterWalkSpeedEnchant() const {
        std::lock_guard lock(statusMutex);
        int level = 0;
        for (const auto& item : inventory.armor)
            for (const auto& [id, enchantLevel] : item.enchants)
                if (id == (IsJava() ? 8 : 7))
                    level = std::max(level, enchantLevel);
        return level;
    }

    int GameSession::SoulSpeedEnchant() const {
        std::lock_guard lock(statusMutex);
        int level = 0;

        for (const auto& [id, enchantLevel] : inventory.armor[3].enchants)
            if (id == 36)
                level = std::max(level, enchantLevel);
        return level;
    }

    int GameSession::SwiftSneakEnchant() const {
        std::lock_guard lock(statusMutex);
        int level = 0;

        for (const auto& [id, enchantLevel] : inventory.armor[2].enchants)
            if (id == 37)
                level = std::max(level, enchantLevel);
        return level;
    }

    namespace {
        std::vector<physics::AttributeModifierValue>
        ModifierValues(const std::vector<PlayerAttributesEntryModifiersEntry>& modifiers) {
            std::vector<physics::AttributeModifierValue> values;
            values.reserve(modifiers.size());
            for (const auto& m : modifiers)
                values.push_back({m.amount, m.operation, m.operand});
            return values;
        }

        bool IsSprintModifier(const PlayerAttributesEntryModifiersEntry& m) {
            static constexpr std::string_view kSprintUuid = "d208fc00-42aa-4aad-9276-d5446530de43";
            if (m.id.size() != kSprintUuid.size() || m.name != "Sprinting speed boost" || m.operation != 2 ||
                m.operand != 2)
                return false;
            for (size_t i = 0; i < kSprintUuid.size(); ++i)
                if (std::tolower(static_cast<unsigned char>(m.id[i])) != kSprintUuid[i])
                    return false;
            return true;
        }
    }

    void GameSession::ApplyMovementAttribute(const PlayerAttributesEntry& entry) {
        ApplyMovementAttribute(playerState.movementState, entry);
    }

    void GameSession::ApplyAttributeUpdate(const AttributeUpdate& update) {
        std::lock_guard lock(playerState.attrMutex);
        for (const PlayerAttributesEntry& entry : update.attributes) {
            if (!IsMovementAttribute(entry.name))
                continue;
            playerState.ownAttributes[entry.name] = entry.current;
            if (entry.name == "minecraft:movement") {
                playerState.movementAttribute = entry;
                ApplyMovementAttribute(entry);
            }
        }
    }

    float GameSession::PredictedMovementSpeed(bool sprinting, std::optional<float> freezeStrength,
                                              std::span<const EffectState> effects) {
        std::lock_guard lock(playerState.attrMutex);
        return PredictedMovementSpeed(playerState.movementState, sprinting, freezeStrength, effects);
    }

    float GameSession::PredictedMovementSpeed(bool sprinting, std::optional<float> freezeStrength,
                                              MovementAttributeState& snapshot,
                                              std::span<const EffectState> effects) {
        std::lock_guard lock(playerState.attrMutex);
        const float result =
            PredictedMovementSpeed(playerState.movementState, sprinting, freezeStrength, effects);
        snapshot = playerState.movementState;
        return result;
    }

    void GameSession::ApplyMovementAttribute(MovementAttributeState& state,
                                             const PlayerAttributesEntry& entry) {
        state.known = true;
        state.modifiers = entry.modifiers;
        for (auto& effect : state.speedEffects)
            effect.owned = false;
        const float baseMin = std::fmin(entry.defaultMax, entry.defaultMin);
        state.base = {baseMin, entry.defaultMax,
                      entry.defaultMax < entry.default_ ? entry.defaultMax
                                                        : std::fmax(entry.default_, baseMin)};
        state.limits = {std::fmin(entry.max, entry.min), entry.max};
        state.value = physics::ClampAttribute(entry.current, state.limits[0], state.limits[1],
                                              ModifierValues(state.modifiers));
    }

    float GameSession::PredictedMovementSpeed(MovementAttributeState& state, bool sprinting,
                                              std::optional<float> freezeStrength,
                                              std::span<const EffectState> effects) {

        std::optional<float> freeze;
        if (freezeStrength && std::fabs(*freezeStrength) > 0.00000011920929f)
            freeze = *freezeStrength * -0.05f;
        const auto effectLevel = [&](const physics::bds::EffectSpeedModifier& modifier) {
            const auto effect = std::ranges::find(effects, modifier.effectId, &EffectState::id);
            return effect == effects.end() ? 0 : effect->amplifier + 1;
        };
        if (!state.known) {
            const float factor = 0.3f + 1.0f;
            float value = freeze ? *freeze + 0.1f : 0.1f;
            for (const auto& modifier : physics::bds::kEffectSpeedModifiers)
                if (const int level = effectLevel(modifier))
                    value *= modifier.amountPerLevel * static_cast<float>(level) + 1.0f;
            return sprinting ? factor * value : value;
        }

        const auto withFreeze = [&](float value) {
            if (!freezeStrength)
                return value;
            const auto isFreeze = [](const PlayerAttributesEntryModifiersEntry& m) {
                return m.name == "Freeze effect";
            };
            std::optional<float> sent;
            for (const auto& m : state.modifiers)
                if (isFreeze(m))
                    sent = m.amount;
            if (sent == freeze)
                return value;
            std::vector<PlayerAttributesEntryModifiersEntry> modifiers = state.modifiers;
            std::erase_if(modifiers, isFreeze);
            auto values = ModifierValues(modifiers);
            if (freeze)
                values.push_back({*freeze, 0, 2});
            std::array<float, 2> limits = state.limits;
            return physics::RecalculateAttribute(state.base, values, value, limits);
        };
        bool effectsChanged = false;
        for (size_t i = 0; i < physics::bds::kEffectSpeedModifiers.size(); ++i) {
            const auto& modifier = physics::bds::kEffectSpeedModifiers[i];
            effectsChanged |= state.speedEffects[i].Sync(state.modifiers, modifier, effectLevel(modifier));
        }
        const bool present = std::ranges::any_of(state.modifiers, IsSprintModifier);
        if (sprinting == present && !effectsChanged)
            return withFreeze(state.value);
        if (sprinting && !present) {
            PlayerAttributesEntryModifiersEntry boost;
            boost.id = "d208fc00-42aa-4aad-9276-d5446530de43";
            boost.name = "Sprinting speed boost";
            boost.amount = 0.3f;
            boost.operation = 2;
            boost.operand = 2;
            boost.serializable = false;
            state.modifiers.push_back(boost);
        } else if (!sprinting) {
            std::erase_if(state.modifiers, IsSprintModifier);
        }
        state.value = physics::RecalculateAttribute(state.base, ModifierValues(state.modifiers), state.value,
                                                    state.limits);
        return withFreeze(state.value);
    }

    GameSession::TitleText GameSession::GetTitleText() const {
        std::lock_guard lock(statusMutex);
        return serverUi.titleText.Snapshot(TitleText::Clock::now());
    }

    bool GameSession::SelectHotbarSlot(int slot) {
        if (slot < 0 || slot > 8)
            return false;
        if (IsJava()) {
            // InventoryPlayer.currentItem only; C09 is sent by syncCurrentPlayItem at the start
            // of the next tick or before the next interaction.
            std::lock_guard lock(statusMutex);
            inventory.selected = slot;
            return true;
        }
        MobEquipmentPacket p;
        {
            std::lock_guard lock(statusMutex);
            inventory.selected = slot;
            p.item = inventoryState.inventoryRaw[slot];
        }
        p.runtimeEntityId = motionState.runtimeId;
        p.slot = static_cast<uint8_t>(slot);
        p.selectedSlot = static_cast<uint8_t>(slot);
        p.windowId = WindowID::Inventory;
        return Send(p);
    }

    bool GameSession::SendSwingArm(const char* source) {
        if (IsJava())
            return SendJavaSwing();
        const auto now = std::chrono::steady_clock::now();
        if (now - motionState.lastSwingAt < std::chrono::milliseconds(150))
            return false;
        motionState.lastSwingAt = now;
        AnimatePacket p;
        p.actionId = AnimatePacketActionId::SwingArm;
        p.runtimeEntityId = motionState.runtimeId;
        p.hasSwingSource = true;
        p.swingSource = source;
        p.hand = useOffhand || attackOffhand ? 1 : 0;
        return Send(p);
    }

    void GameSession::InjectClientPacket(uint32_t id, const std::vector<uint8_t>& body) {
        const net::context::ScopedSettings codecScope(PacketCodecSettings());
        if (!observers.replayMode)
            return;
        if (!observers.replayClientReady) {
            observers.replayClientReady = true;
            observers.replayClientDispatcher.On<AnimatePacket>([this](const AnimatePacket& p) {
                if (p.actionId != AnimatePacketActionId::SwingArm)
                    return;
                ReplayClientEvent e;
                e.kind = ReplayClientEvent::Kind::Swing;
                observers.replayClientEvents.push_back(e);
            });
            observers.replayClientDispatcher.On<MobEquipmentPacket>([this](const MobEquipmentPacket& p) {
                ReplayClientEvent e;
                e.kind = ReplayClientEvent::Kind::Hotbar;
                e.slot = p.selectedSlot;
                observers.replayClientEvents.push_back(e);
            });
            observers.replayClientDispatcher.On<PlayerActionPacket>([this](const PlayerActionPacket& p) {
                ReplayClientEvent e;
                e.kind = ReplayClientEvent::Kind::BlockAction;
                e.action = static_cast<uint32_t>(p.action);
                e.x = p.position.x;
                e.y = p.position.y;
                e.z = p.position.z;
                e.face = p.face;
                observers.replayClientEvents.push_back(e);
            });
            observers.replayClientDispatcher.On<PlayerAuthInputPacket>([this](const auto& p) {
                const auto each = [&](const auto& list) {
                    for (const auto& a : list) {
                        ReplayClientEvent e;
                        e.kind = ReplayClientEvent::Kind::BlockAction;
                        e.action = static_cast<uint32_t>(a.action);
                        e.x = a.position.x;
                        e.y = a.position.y;
                        e.z = a.position.z;
                        e.face = a.face;
                        observers.replayClientEvents.push_back(e);
                    }
                };
                if constexpr (requires { p.blockAction.has_value(); }) {
                    if (p.blockAction.has_value())
                        each(*p.blockAction);
                } else {
                    each(p.blockAction);
                }
            });
        }
        observers.replayClientDispatcher.Dispatch(id, body.data(), body.size());
    }

    GameSession::ItemStackInfo GameSession::ConvertItemStack(const ItemV4& raw) {
        ItemStackInfo info;
        if (raw.networkId == 0 || raw.count == 0)
            return info;
        auto it = inventoryState.itemNames.find(raw.networkId);
        info.name = it == inventoryState.itemNames.end() ? std::string("minecraft:unknown") : it->second;
        if (it == inventoryState.itemNames.end()) {
            static std::set<int> reported;
            if (reported.insert(raw.networkId).second)
                Log("items", "unknown network id {} (registry has {} items)", raw.networkId,
                    inventoryState.itemNames.size());
        }
        info.networkId = raw.networkId;
        info.count = raw.count;
        info.aux = static_cast<int>(raw.metadata);
        info.blockRuntimeId = raw.blockRuntimeId;
        if (raw.blockRuntimeId != 0 && it != inventoryState.itemNames.end()) {
            auto& pal = BlockPalette::Instance();
            const uint16_t local = pal.InternRuntime(static_cast<int32_t>(raw.blockRuntimeId));
            const int32_t hash = pal.NetworkId(local);
            if (local != 0 && pal.Name(local).empty() && pal.LearnName(hash, it->second)) {
                Log("blocks", "learned {} for block id {} from an item stack", it->second, hash);
                blockNamesLearned = true;
            }
        }
        if (const auto* with = std::get_if<ItemExtraDataWithBlockingTick>(&raw.extra))
            info.canDestroy = with->canDestroy;
        else if (const auto* without = std::get_if<ItemExtraDataWithoutBlockingTick>(&raw.extra))
            info.canDestroy = without->canDestroy;
        if (const auto* nbt = bedrock::actions::NbtOf(raw)) {
            int damage = 0;
            FindNbtString(*nbt, "Name", info.customName);
            if (FindNbtInt(*nbt, "Damage", damage))
                info.damage = std::max(0, damage);
            const ItemNbtInfo parsed = ParseItemNbt(*nbt);
            if (parsed.ok) {
                info.nbtTags = parsed.tagCount;
                info.hasColor = parsed.hasColor;
                info.color = parsed.color;
                info.enchants = parsed.enchants;
                info.lore = parsed.lore;
                info.chargedItemName = parsed.chargedItemName;
                info.chargedItemCount = parsed.chargedItemCount;
                // A charged projectile has its own Name and Damage fields.
                // Successful structured parsing takes precedence over byte
                // searches that cannot distinguish nested item metadata.
                info.customName = parsed.customName;
                info.damage = parsed.hasDamage ? std::max(0, parsed.damage) : 0;
            }
            info.enchanted = !info.enchants.empty() || Contains(*nbt, "ench") ||
                             Contains(*nbt, "Enchantments") || Contains(*nbt, "StoredEnchantments") ||
                             Contains(*nbt, "minecraft:enchantments");
        }
        static const char* const kAlwaysGlint[] = {"minecraft:enchanted_golden_apple",
                                                   "minecraft:experience_bottle", "minecraft:nether_star",
                                                   "minecraft:end_crystal", "minecraft:enchanted_book"};
        for (const char* name : kAlwaysGlint)
            if (info.name == name)
                info.enchanted = true;
        return info;
    }

    void GameSession::RegisterPlayerStateHandlers() {
        RegisterInventoryHandlers();
        RegisterContainerHandlers();
        RegisterEquipmentHandlers();
        RegisterHudHandlers();
    }
}

namespace perlin {
    void GameSession::ClearCrack(int x, int y, int z) {
        std::lock_guard lock(blockChanges.crackMutex);
        std::erase_if(blockChanges.crackStates, [&](const CrackState& c) {
            return c.x == x && c.y == y && c.z == z;
        });
        blockChanges.lastClearedCrack[0] = x;
        blockChanges.lastClearedCrack[1] = y;
        blockChanges.lastClearedCrack[2] = z;
        blockChanges.lastClearedAt = std::chrono::steady_clock::now();
    }

    std::vector<GameSession::BlockCrack> GameSession::Cracks() {
        std::lock_guard lock(blockChanges.crackMutex);
        const auto now = std::chrono::steady_clock::now();
        std::vector<BlockCrack> out;
        for (auto it = blockChanges.crackStates.begin(); it != blockChanges.crackStates.end();) {
            const double age = std::chrono::duration<double>(now - it->since).count();
            if (age > (it->javaBreaker ? 20.0 : 15.0)) {
                it = blockChanges.crackStates.erase(it);
                continue;
            }
            if (it->javaBreaker) {
                out.push_back({it->x, it->y, it->z, it->javaStage});
                ++it;
                continue;
            }
            const double raw = it->progress + it->perSecond * age;
            if (raw > 1.25) {
                it = blockChanges.crackStates.erase(it);
                continue;
            }
            const double progress = std::clamp(raw, 0.0, 1.0);
            out.push_back({it->x, it->y, it->z, std::min(9, static_cast<int>(progress * 10.0))});
            ++it;
        }
        return out;
    }
}
