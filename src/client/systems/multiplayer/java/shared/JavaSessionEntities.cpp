#include "client/systems/multiplayer/GameSession.hpp"
#include "network/java/JavaLegacyText.hpp"
#include "network/java/JavaEntityMetadata.hpp"
#include "network/java/JavaLegacyBlocks.hpp"
#include "network/java/1.12.2/Java1122SessionWire.hpp"
#include "network/java/1.12.2/Java1122Registry.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perlin {
    bool GameSession::JavaAllied(const std::string& member) const {
        std::lock_guard lock(serverUi.mutex);
        const auto* own = javaPlay.teams.Find(playerName);
        return own && javaPlay.teams.Find(member) == own;
    }

    std::optional<std::string> GameSession::JavaNameTag(const entity::Entity& e, bool pointed,
                                                        bool withinScoreRange, bool ridden) const {
        if (e.spectator || e.isItem || e.dying || e.scale <= 0)
            return std::nullopt;
        if (!e.isPlayer) {
            // Render.canRenderName (not living): only always-shown custom names.
            // RenderArmorStand.canRenderName: getAlwaysRenderNameTag, invisible or not.
            // RenderLiving.canRenderName: visible, not ridden, and always shown or pointed at.
            if (e.nameTag.empty())
                return std::nullopt;
            const bool always = e.alwaysShowNameTag.value_or(false);
            static constexpr std::string_view kNotLiving[] = {"minecraft:minecart",
                                                              "minecraft:boat",
                                                              "minecraft:item_frame",
                                                              "minecraft:painting",
                                                              "minecraft:falling_block",
                                                              "minecraft:tnt",
                                                              "minecraft:xp_orb",
                                                              "minecraft:arrow",
                                                              "minecraft:ender_crystal",
                                                              "minecraft:leash_knot",
                                                              "minecraft:snowball",
                                                              "minecraft:egg",
                                                              "minecraft:fireball",
                                                              "minecraft:small_fireball",
                                                              "minecraft:ender_pearl",
                                                              "minecraft:wither_skull",
                                                              "minecraft:potion",
                                                              "minecraft:splash_potion",
                                                              "minecraft:xp_bottle",
                                                              "minecraft:fireworks_rocket",
                                                              "minecraft:eye_of_ender_signal",
                                                              "minecraft:fishing_hook"};
            const bool living = std::ranges::find(kNotLiving, e.type) == std::end(kNotLiving);
            if (e.type == "minecraft:armor_stand" || !living)
                return always ? std::optional<std::string>(java::LegacyDisplayText(e.nameTag)) : std::nullopt;
            if (e.HiddenByMetadata() || ridden || !(always || pointed))
                return std::nullopt;
            return java::LegacyDisplayText(e.nameTag);
        }
        if (e.name.empty())
            return std::nullopt;
        std::lock_guard lock(serverUi.mutex);
        // RendererLivingEntity.canRenderName for another player: a team decides alone;
        // without a team the player must be visible and carry no passenger.
        const auto* team = javaPlay.teams.Find(e.name);
        if (team) {
            if (!javaPlay.teams.NameVisible(e.name, playerName, false))
                return std::nullopt;
        } else if (ridden || (e.HiddenByMetadata() && GameType() != 6))
            return std::nullopt;
        std::string label = javaPlay.teams.Format(e.name);
        if (withinScoreRange && !javaPlay.displayObjectives[2].empty()) {
            auto id = javaPlay.scoreIds.find(e.name);
            auto obj = serverUi.objectives.find(javaPlay.displayObjectives[2]);
            if (id != javaPlay.scoreIds.end() && obj != serverUi.objectives.end()) {
                auto score = serverUi.scoreValues.find({obj->first, id->second});
                if (score != serverUi.scoreValues.end())
                    label += "\n§r" + std::to_string(score->second.score) + " " + obj->second.display;
            }
        }
        return java::LegacyDisplayText(label);
    }
    void GameSession::ApplyJavaMetadata(uint64_t eid, const std::vector<java::Metadata>& metadata) {
        entity::Entity e;
        const bool known = entities.Find(eid, e);
        uint64_t flags = known ? e.flags : 0;
        const bool modern = IsJava1122() || javaPlay.modern;
        const bool local = eid == motionState.runtimeId;
        uint64_t baseMask = 63ull;
        if (modern)
            baseMask = (baseMask & ~uint64_t(entity::flag::UsingItem)) | entity::flag::Gliding;
        if (javaPlay.modern)
            baseMask |= entity::flag::Swimming;
        uint64_t touched = 0;
        if (local && modern) {
            std::lock_guard lock(playerState.attrMutex);
            flags = playerState.ownFlagWords[0];
        }
        bool changed = false;
        for (const auto& m : metadata) {
            if (javaPlay.modern && m.index == 11 && m.type == 1) {
                entities.SetVariant(eid, m.integer, std::nullopt, std::nullopt);
                continue;
            }

            if (javaPlay.modern && m.type == 8 && m.index == 5) {
                entities.SetProperty(eid, "java_no_gravity", m.integer ? 1.f : 0.f);
                continue;
            }

            if (javaPlay.modern && m.type == 8 && (m.index == 12 || m.index == 13)) {
                entities.SetProperty(eid, m.index == 12 ? "java_left_paddle" : "java_right_paddle",
                                     m.integer ? 1.f : 0.f);
                continue;
            }

            if (javaPlay.modern && m.type == 20 && m.index == 6 && e.isPlayer) {
                switch (m.integer) {
                case 1: // Fall flying
                case 3: // Swimming
                case 4: // Spin attack
                    entities.SetBoundingBox(eid, 0.6f, 0.6f);
                    break;
                case 2: // Sleeping
                case 7: // Dying
                    entities.SetBoundingBox(eid, 0.2f, 0.2f);
                    break;
                case 5: // Crouching
                    entities.SetBoundingBox(eid, 0.6f, 1.5f);
                    break;
                default:
                    entities.SetBoundingBox(eid, 0.6f, 1.8f);
                    break;
                }

                continue;
            }

            const bool rocket = javaPlay.modern
                                    ? m.index == 9 && m.type == 19
                                    : m.index == java::v1122::kRocketAttachmentMetadata && m.type == 1;
            if (modern && rocket) {
                std::lock_guard lock(worldExtraMutex);
                if (m.integer > 0 && uint64_t(m.integer) == motionState.runtimeId)
                    javaPlay.attachedRockets.insert(eid);
                else
                    javaPlay.attachedRockets.erase(eid);
                continue;
            }
            if (modern && e.type == "minecraft:boat") {
                if (m.index == java::v1122::kBoatTypeMetadata && m.integer >= 0 && m.integer <= 5)
                    entities.SetVariant(eid, m.integer, std::nullopt, std::nullopt);
                if (m.index == java::v1122::kBoatLeftPaddleMetadata ||
                    m.index == java::v1122::kBoatRightPaddleMetadata)
                    entities.SetProperty(eid,
                                         m.index == java::v1122::kBoatLeftPaddleMetadata
                                             ? "java_left_paddle"
                                             : "java_right_paddle",
                                         m.integer ? 1.f : 0.f);
            }
            if (m.index == 0 && m.type == 0) {
                flags = (flags & ~baseMask) | (static_cast<uint8_t>(m.integer) & baseMask & 63ull);
                if (modern && (m.integer & 0x80))
                    flags |= entity::flag::Gliding;
                if (javaPlay.modern && (m.integer & 0x10))
                    flags |= entity::flag::Swimming;
                touched |= baseMask;
                changed = true;
                if (eid == motionState.runtimeId)
                    javaPlay.sprintState = (m.integer & 8) ? 1 : 0;
            } // EntityPlayerSP.isSprinting reads this flag.
            const auto activeHand = javaPlay.modern ? 8 : java::v1122::kActiveHandMetadata;
            if (modern && m.index == activeHand && m.type == 0) {
                const bool active = (m.integer & 1) != 0;
                flags = active ? flags | entity::flag::UsingItem : flags & ~uint64_t(entity::flag::UsingItem);
                touched |= entity::flag::UsingItem;
                changed = true;
                if (local) {
                    const bool wasActive = playerState.serverUsingItem.exchange(active);
                    if (wasActive && !active)
                        playerState.serverStoppedUsingItem = true;
                } else {
                    entities.SetProperty(eid, "java_active_hand", (m.integer & 2) ? 1.f : 0.f);
                }
            }
            if (m.index == 1 && m.type == 1 && eid == motionState.runtimeId) {
                std::lock_guard lock(statusMutex);
                playerState.vitals.air = std::max(0, m.integer);
            }
            if (m.index == 2 && m.type == 4 && (!e.isPlayer || !m.text.empty()))
                entities.SetNameTag(eid, m.text);
            if (m.index == 3 && m.type == 0)
                entities.SetAlwaysShowNameTag(eid, m.integer != 0);
            if ((m.index == 23 || m.index == 24) && m.type == 4 && e.type == "minecraft:minecart") {
                std::lock_guard lock(worldExtraMutex);
                auto& c = javaPlay.commandMinecarts[eid];
                (m.index == 23 ? c.first : c.second) = m.text;
            }
            // Protocol 47 armor stands have independent small and marker bits.
            // Marker stands are point-sized, including for label placement and targeting.
            if (m.index == 10 && m.type == 0 && e.type == "minecraft:armor_stand") {
                const bool marker = (m.integer & 0x10) != 0, smallStand = (m.integer & 1) != 0;
                entities.SetBoundingBox(eid,
                                        marker       ? 0.f
                                        : smallStand ? .25f
                                                     : .5f,
                                        marker       ? 0.f
                                        : smallStand ? .9875f
                                                     : 1.975f);
            }
            if (m.index == 10 && m.type == 0 && e.isPlayer)
                entities.SetJavaSkinParts(eid, static_cast<uint8_t>(m.integer));
            if (m.index == 6 && m.type == 3 && std::isfinite(m.real)) {
                if (eid == motionState.runtimeId) {
                    std::lock_guard lock(statusMutex);
                    playerState.vitals.health = std::max(0.f, m.real);
                } else
                    entities.SetHealth(eid, m.real);
            }
            if (javaPlay.modern && m.index == 12 && m.type == 0 &&
                (e.type == "minecraft:zombified_piglin" || e.type == "minecraft:zombie_villager" ||
                 e.type == "minecraft:piglin" || e.type == "minecraft:drowned" ||
                 e.type == "minecraft:husk")) {
                flags = m.integer ? flags | entity::flag::Baby : flags & ~uint64_t(entity::flag::Baby);
                touched |= entity::flag::Baby;
                changed = true;
            }
            if (modern && m.index == java::v1122::kBabyMetadata && m.type == 0) {
                flags = m.integer ? flags | entity::flag::Baby : flags & ~uint64_t(entity::flag::Baby);
                touched |= entity::flag::Baby;
                changed = true;
            }
            if (m.index == 12 && m.type == 0 &&
                (e.type == "minecraft:zombie" || e.type == "minecraft:zombie_pigman" ||
                 e.type == "minecraft:pig" || e.type == "minecraft:sheep" || e.type == "minecraft:cow" ||
                 e.type == "minecraft:chicken" || e.type == "minecraft:villager" ||
                 e.type == "minecraft:horse" || e.type == "minecraft:rabbit" ||
                 e.type == "minecraft:mooshroom" || e.type == "minecraft:ocelot" ||
                 e.type == "minecraft:wolf")) {
                const bool baby = (e.type == "minecraft:zombie" || e.type == "minecraft:zombie_pigman")
                                      ? m.integer != 0
                                      : m.integer < 0;
                flags = baby ? (flags | entity::flag::Baby) : (flags & ~entity::flag::Baby);
                changed = true;
            }
            if (m.index == 16 && m.type == 0 && e.type == "minecraft:sheep") {
                entities.SetVariant(eid, std::nullopt, std::nullopt, m.integer & 15);
                flags = (m.integer & 16) ? (flags | entity::flag::Sheared) : (flags & ~entity::flag::Sheared);
                changed = true;
            }
            if (m.index == 16 && m.type == 0 &&
                (e.type == "minecraft:slime" || e.type == "minecraft:magma_cube"))
                entities.SetScale(eid, static_cast<float>(std::clamp(m.integer, 1, 127)));
            if (m.index == 10 && m.type == 5 && e.type == "minecraft:item" && m.item.id >= 0) {
                const auto name = javaPlay.modern ? JavaItemView(m.item).name
                                  : modern        ? java::v1122::ItemName(m.item.id, m.item.damage)
                                                  : java::ItemName(m.item.id, m.item.damage);
                uint32_t block = 0;
                if (m.item.id <= (modern ? 255 : 197))
                    block = static_cast<uint32_t>(blockPalette.RuntimeId(
                        JavaBlock(static_cast<uint16_t>((m.item.id << 4) | (m.item.damage & 15)))));
                entities.AddItem(eid, eid, e.pos, name, m.item.count, m.item.damage, block, false);
            }
            const bool frame = e.type == "minecraft:item_frame" ||
                               (javaPlay.modern && e.type == "minecraft:glow_item_frame");
            if (frame && m.type == 5 && m.index == 8) {
                const auto name = javaPlay.modern ? JavaItemView(m.item).name
                                  : modern        ? java::v1122::ItemName(m.item.id, m.item.damage)
                                                  : java::ItemName(m.item.id, m.item.damage);
                entities.SetHeld(eid, name, m.item.damage);
            }
            if (frame && m.type == 0 && m.index == 9) {
                entities.SetProperty(eid, "item_frame_rotation", static_cast<float>(m.integer & 7));
            }
        }
        if (changed) {
            if (eid == motionState.runtimeId) {
                std::lock_guard lock(playerState.attrMutex);
                const uint64_t mask = modern ? touched : 63ull;
                playerState.ownFlagWords[0] = (playerState.ownFlagWords[0] & ~mask) | (flags & mask);
                playerState.ownFlagWordsKnown[0] = true;
            } else
                entities.SetFlags(eid, flags);
        }
    }
}
