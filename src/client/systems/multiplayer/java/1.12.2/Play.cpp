#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/java/shared/JavaSessionInternal.hpp"
#include "network/Java1122Extras.hpp"
#include "network/Java1122Sounds.hpp"
#include "util/Log.hpp"
#include <algorithm>
#include <bit>
#include <cmath>

namespace perlin {
    bool GameSession::DecodeJava1122Packet(uint32_t id, java::Reader& in) {
        switch (id) {
        case 0x10c: {
            java::v1122::BossUpdate update;
            if (!java::v1122::ReadBossUpdate(in, update)) return false;
            std::lock_guard lock(serverUiMutex);
            const auto key = java_session_detail::HexUuid(update.uuid);
            auto existing = javaBossIds.find(key);
            if (update.action == 0) {
                if (existing == javaBossIds.end()) existing = javaBossIds.emplace(key, ++javaBossSerial).first;
                std::erase_if(bossBars, [&](const BossBar& bar) { return bar.id == existing->second; });
                bossBars.push_back({existing->second, java::ChatText(update.title), std::clamp(update.health, 0.f, 1.f),
                                    static_cast<uint8_t>(update.color), static_cast<uint8_t>(update.overlay)});
            } else if (existing != javaBossIds.end()) {
                if (update.action == 1) {
                    std::erase_if(bossBars, [&](const BossBar& bar) { return bar.id == existing->second; });
                    javaBossIds.erase(existing);
                } else {
                    for (auto& bar : bossBars) if (bar.id == existing->second) {
                        if (update.action == 2) bar.progress = std::clamp(update.health, 0.f, 1.f);
                        if (update.action == 3) bar.title = java::ChatText(update.title);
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
            if (!java::v1122::Complete(in) || item > 32767 || ticks > 0x7fffffffu) return false;
            std::lock_guard lock(statusMutex);
            if (ticks) javaCooldowns1122[static_cast<int>(item)] = static_cast<int>(ticks);
            else javaCooldowns1122.erase(static_cast<int>(item));
            return true;
        }
        case 0x129: {
            std::array<double, 3> pos{};
            if (!java::v1122::ReadEntityPosition(in, pos)) return false;
            const float yaw = in.F32(), pitch = in.F32();
            if (!java::v1122::Complete(in) || !std::isfinite(yaw) || !std::isfinite(pitch)) return false;
            if (const auto vehicle = ridingUid.load(); vehicle && ridingDriver.load()) {
                entities.MoveJava(vehicle, {pos[0], pos[1], pos[2]}, false, true, yaw, pitch, false);
                java::v1122::Packet packet{java::v1122::Serverbound::VehicleMove, {}};
                for (double value : pos) packet.body.F64(value);
                packet.body.F32(yaw); packet.body.F32(pitch);
                return SendJava1122(packet);
            }
            return true;
        }
        case 0x12b: {
            const int window = std::bit_cast<int8_t>(in.U8());
            const auto recipe = in.Var();
            if (!java::v1122::Complete(in)) return false;
            std::lock_guard lock(worldExtraMutex);
            javaLastRecipe1122 = std::pair{window, recipe};
            return true;
        }
        case 0x131: {
            java::v1122::RecipesUpdate update;
            if (!java::v1122::ReadRecipes(in, update)) return false;
            std::lock_guard lock(worldExtraMutex);
            javaRecipeBookOpen1122 = update.open;
            javaRecipeBookFilter1122 = update.filter;
            if (update.action == 0) {
                javaRecipes1122.clear(); javaHighlightedRecipes1122.clear();
                javaHighlightedRecipes1122.insert(update.highlighted.begin(), update.highlighted.end());
            }
            for (auto recipe : update.recipes) {
                if (update.action == 2) { javaRecipes1122.erase(recipe); javaHighlightedRecipes1122.erase(recipe); }
                else { javaRecipes1122.insert(recipe); if (update.action == 1) javaHighlightedRecipes1122.insert(recipe); }
            }
            return true;
        }
        case 0x137: {
            bool present;
            if (!java::v1122::ReadBool(in, present)) return false;
            auto tab = present ? in.String() : std::string{};
            if (!java::v1122::Complete(in)) return false;
            std::lock_guard lock(worldExtraMutex);
            javaAdvancementTab1122 = std::move(tab);
            return true;
        }
        case 0x143: {
            java::v1122::PassengerUpdate update;
            if (!java::v1122::ReadPassengers(in, update)) return false;
            std::vector<uint64_t> old;
            entities.Visit([&](const entity::Entity& e) {
                if (e.vehicleUid == update.vehicle && std::ranges::find(update.riders, e.runtimeId) == update.riders.end())
                    old.push_back(e.runtimeId);
            });
            for (auto eid : old) entities.SetVehicle(eid, 0);
            for (auto eid : update.riders) if (eid != runtimeId) entities.SetVehicle(eid, update.vehicle);
            const auto self = std::ranges::find(update.riders, runtimeId);
            if (self != update.riders.end()) {
                ridingUid = update.vehicle;
                ridingDriver = self == update.riders.begin();
            } else if (ridingUid.load() == update.vehicle) {
                ridingUid = 0; ridingDriver = false;
            }
            return true;
        }
        case 0x149: {
            const auto soundId = in.Var(), category = in.Var();
            SoundRequest sound;
            sound.x = std::bit_cast<int32_t>(in.U32()) / 8.f;
            sound.y = std::bit_cast<int32_t>(in.U32()) / 8.f;
            sound.z = std::bit_cast<int32_t>(in.U32()) / 8.f;
            sound.volume = in.F32(); sound.pitch = in.F32();
            if (!java::v1122::Complete(in) || category > 9 || !std::isfinite(sound.volume) || !std::isfinite(sound.pitch)) return false;
            if (soundId < java::v1122::Sounds.size() && sound.volume > 0) {
                sound.name = java::v1122::Sounds[soundId];
                sound.serverInitiated = true;
                PushSound(std::move(sound));
            }
            return true;
        }
        case 0x14d: {
            java::v1122::AdvancementUpdate update;
            if (!java::v1122::ReadAdvancements(in, update)) return false;
            std::lock_guard lock(worldExtraMutex);
            if (update.reset) javaAdvancements1122.clear();
            for (const auto& name : update.removed) javaAdvancements1122.erase(name);
            javaAdvancements1122.insert(update.added.begin(), update.added.end());
            return true;
        }
        case 0x11f: { // 340 uses a signed 64-bit keepalive, not a VarInt.
            auto reply = java::v1122::KeepAliveReply(in);
            return reply && SendJava1122(*reply);
        }
        case 0x120:
            return JavaColumn1122(in);
        case 0x11d: { // Explicit unload, distinct from an empty full column.
            const int x = std::bit_cast<int32_t>(in.U32()), z = std::bit_cast<int32_t>(in.U32());
            if (!in.ok || in.Remaining() || !java_session_detail::SaneColumn(x, z))
                return false;
            netLevel.RemoveChunk(x, z);
            blockEntities.RemoveChunk(x, z);
            RefreshJavaColumnBorder(x, z);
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
