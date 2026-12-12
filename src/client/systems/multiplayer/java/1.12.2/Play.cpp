#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "network/java/1.12.2/Java1122Extras.hpp"
#include "network/java/1.12.2/Java1122Sounds.hpp"
#include "util/Log.hpp"
#include <algorithm>
#include <bit>
#include <cmath>

namespace perlin {
    java::v1122::AdvancementState java::Screens::Advancements() const {
        std::lock_guard lock(game.worldExtraMutex);
        return game.javaPlay.advancements1122;
    }

    bool java::Screens::SelectAdvancementTab(const std::optional<std::string>& tab) {
        if (!game.IsJava1122())
            return false;
        if (tab) {
            std::lock_guard lock(game.worldExtraMutex);
            auto found = game.javaPlay.advancements1122.definitions.find(*tab);
            if (found == game.javaPlay.advancements1122.definitions.end() || !found->second.parent.empty())
                return false;
        }
        return game.javaPackets.Send1122(java::v1122::SelectAdvancement(tab));
    }

    bool java::Screens::SetRecipeBookSettings(bool open, bool filter) {
        if (!game.IsJava1122() || !game.javaPackets.Send1122(java::v1122::RecipeSettings(open, filter)))
            return false;
        std::lock_guard lock(game.worldExtraMutex);
        game.javaPlay.recipeBookOpen1122 = open;
        game.javaPlay.recipeBookFilter1122 = filter;
        return true;
    }

    bool java::Screens::MarkRecipeShown(uint32_t recipe) {
        if (!game.IsJava1122())
            return false;
        {
            std::lock_guard lock(game.worldExtraMutex);
            if (!game.javaPlay.highlightedRecipes1122.contains(recipe))
                return false;
        }
        if (!game.javaPackets.Send1122(java::v1122::RecipeShown(recipe)))
            return false;
        std::lock_guard lock(game.worldExtraMutex);
        game.javaPlay.highlightedRecipes1122.erase(recipe);
        return true;
    }

    bool java::Screens::RequestRecipe(uint8_t window, uint32_t recipe, bool all) {
        if (!game.IsJava1122())
            return false;
        {
            std::lock_guard lock(game.worldExtraMutex);
            if (!game.javaPlay.recipes1122.contains(recipe))
                return false;
        }
        return game.javaPackets.Send1122(java::v1122::RequestRecipe(window, recipe, all));
    }

    bool java::PlayPackets::Decode1122(uint32_t id, java::Reader& in) {
        auto& uiState = game.serverUi;
        auto& play = game.javaPlay;
        auto& motion = game.motionState;
        auto& entities = game.entities;

        switch (id) {
        case 0x10c: {
            java::v1122::BossUpdate update;
            if (!java::v1122::ReadBossUpdate(in, update))
                return false;
            std::lock_guard lock(uiState.mutex);
            const auto key = java_session_detail::HexUuid(update.uuid);
            auto existing = play.bossIds.find(key);
            if (update.action == 0) {
                if (existing == play.bossIds.end())
                    existing = play.bossIds.emplace(key, ++play.bossSerial).first;
                std::erase_if(uiState.bossBars, [&](const perlin::session::BossBar& bar) {
                    return bar.id == existing->second;
                });
                uiState.bossBars.push_back(
                    {existing->second, java::ChatText(update.title), std::clamp(update.health, 0.f, 1.f),
                     static_cast<uint8_t>(update.color), static_cast<uint8_t>(update.overlay)});
            } else if (existing != play.bossIds.end()) {
                if (update.action == 1) {
                    std::erase_if(uiState.bossBars, [&](const perlin::session::BossBar& bar) {
                        return bar.id == existing->second;
                    });
                    play.bossIds.erase(existing);
                } else {
                    for (auto& bar : uiState.bossBars)
                        if (bar.id == existing->second) {
                            if (update.action == 2)
                                bar.progress = std::clamp(update.health, 0.f, 1.f);
                            if (update.action == 3)
                                bar.title = java::ChatText(update.title);
                            if (update.action == 4) {
                                bar.color = static_cast<uint8_t>(update.color);
                                bar.overlay = static_cast<uint8_t>(update.overlay);
                            }
                        }
                }
            }
            // Sky/fog/music flags are parsed but not yet hooked up to rendering/audio.
            return true;
        }
        case 0x117: {
            const auto item = in.Var(), ticks = in.Var();
            if (!java::v1122::Complete(in) || item > 32767 || ticks > 0x7fffffffu)
                return false;
            std::lock_guard lock(game.statusMutex);
            if (ticks)
                play.cooldowns1122[static_cast<int>(item)] = static_cast<int>(ticks);
            else
                play.cooldowns1122.erase(static_cast<int>(item));
            return true;
        }
        case 0x129: {
            std::array<double, 3> pos{};
            if (!java::v1122::ReadEntityPosition(in, pos))
                return false;
            const float yaw = in.F32(), pitch = in.F32();
            if (!java::v1122::Complete(in) || !std::isfinite(yaw) || !std::isfinite(pitch))
                return false;
            if (const auto vehicle = motion.ridingUid.load(); vehicle && motion.ridingDriver.load()) {
                entities.CorrectJavaVehicle(vehicle, {pos[0], pos[1], pos[2]}, yaw, pitch);
                return Send1122(java::v1122::VehiclePosition({pos, yaw, pitch}));
            }
            return true;
        }
        case 0x12b: {
            const int window = std::bit_cast<int8_t>(in.U8());
            const auto recipe = in.Var();
            if (!java::v1122::Complete(in))
                return false;
            std::lock_guard lock(game.worldExtraMutex);
            play.lastRecipe1122 = std::pair{window, recipe};
            return true;
        }
        case 0x131: {
            java::v1122::RecipesUpdate update;
            if (!java::v1122::ReadRecipes(in, update))
                return false;
            std::lock_guard lock(game.worldExtraMutex);
            play.recipeBookOpen1122 = update.open;
            play.recipeBookFilter1122 = update.filter;
            if (update.action == 0) {
                play.recipes1122.clear();
                play.highlightedRecipes1122.clear();
                play.highlightedRecipes1122.insert(update.highlighted.begin(), update.highlighted.end());
            }
            for (auto recipe : update.recipes) {
                if (update.action == 2) {
                    play.recipes1122.erase(recipe);
                    play.highlightedRecipes1122.erase(recipe);
                } else {
                    play.recipes1122.insert(recipe);
                    if (update.action == 1)
                        play.highlightedRecipes1122.insert(recipe);
                }
            }
            return true;
        }
        case 0x137: {
            bool present;
            if (!java::v1122::ReadBool(in, present))
                return false;
            auto tab = present ? in.String() : std::string{};
            if (!java::v1122::Complete(in))
                return false;
            std::lock_guard lock(game.worldExtraMutex);
            play.advancementTab1122 = std::move(tab);
            return true;
        }
        case 0x143: {
            java::v1122::PassengerUpdate update;
            if (!java::v1122::ReadPassengers(in, update))
                return false;
            std::vector<uint64_t> old;
            entities.Visit([&](const entity::Entity& e) {
                if (e.vehicleUid == update.vehicle &&
                    std::ranges::find(update.riders, e.runtimeId) == update.riders.end())
                    old.push_back(e.runtimeId);
            });
            for (auto eid : old)
                entities.SetVehicle(eid, 0);
            for (auto eid : update.riders)
                if (eid != motion.runtimeId)
                    entities.SetVehicle(eid, update.vehicle);
            const auto self = std::ranges::find(update.riders, motion.runtimeId);
            if (self != update.riders.end()) {
                motion.javaPassengerIndex = static_cast<int>(self - update.riders.begin());
                motion.javaPassengerCount = static_cast<int>(update.riders.size());
                motion.ridingUid = update.vehicle;
                motion.ridingDriver = self == update.riders.begin();
            } else if (motion.ridingUid.load() == update.vehicle) {
                motion.DismountJava();
            }
            return true;
        }
        case 0x149: {
            const auto soundId = in.Var(), category = in.Var();
            perlin::session::SoundRequest sound;
            sound.x = std::bit_cast<int32_t>(in.U32()) / 8.f;
            sound.y = std::bit_cast<int32_t>(in.U32()) / 8.f;
            sound.z = std::bit_cast<int32_t>(in.U32()) / 8.f;
            sound.volume = in.F32();
            sound.pitch = in.F32();
            if (!java::v1122::Complete(in) || category > 9 || !std::isfinite(sound.volume) ||
                !std::isfinite(sound.pitch))
                return false;
            if (soundId < java::v1122::Sounds.size() && sound.volume > 0) {
                sound.name = java::v1122::Sounds[soundId];
                sound.serverInitiated = true;
                game.PushSound(std::move(sound));
            }
            return true;
        }
        case 0x14d: {
            java::v1122::AdvancementUpdate update;
            if (!java::v1122::ReadAdvancements(in, update))
                return false;
            std::lock_guard lock(game.worldExtraMutex);
            play.advancements1122.Apply(std::move(update));
            return true;
        }
        case 0x11f: { // 340 uses a signed 64-bit keepalive, not a VarInt.
            auto reply = java::v1122::KeepAliveReply(in);
            return reply && Send1122(*reply);
        }
        case 0x120:
            return game.javaWorld.ReadColumn1122(in);
        case 0x11d: { // Explicit unload, distinct from an empty full column.
            const int x = std::bit_cast<int32_t>(in.U32()), z = std::bit_cast<int32_t>(in.U32());
            if (!in.ok || in.Remaining() || !java_session_detail::SaneColumn(x, z))
                return false;
            game.netLevel.RemoveChunk(x, z);
            game.blockEntities.RemoveChunk(x, z);
            game.javaWorld.RefreshColumnBorder(x, z);
            return true;
        }
        case 0x13d: // Attach Entity is leash-only in 340.
            in.U32();
            in.U32();
            return in.ok;
        default:
            Log("java", "unimplemented protocol 340 packet handler {}", id);
            return false;
        }
    }
}
