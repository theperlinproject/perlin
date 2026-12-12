#include "util/Log.hpp"
#include "client/systems/multiplayer/bedrock/handlers/HandlerSupport.hpp"
#include "client/systems/model/EffectData.hpp"

namespace perlin {
    using namespace proto;
    using namespace handlers;

    void bedrock::Handlers::BindPlayerRule(GameSession& game) {
        game.On<UpdateAbilitiesPacket>([&game](const UpdateAbilitiesPacket& p) {
            auto& uiState = game.serverUi;
            auto& player = game.playerState;

            {
                std::lock_guard<std::mutex> lk(uiState.tabMutex);
                uiState.permByUid[p.entityUniqueId] = static_cast<int>(p.permissionLevel);
                for (session::TabPlayer& t : uiState.tabPlayers)
                    if (t.uid == p.entityUniqueId)
                        t.perm = static_cast<int>(p.permissionLevel);
            }
            if (game.motionState.runtimeId == 0 || p.entityUniqueId != game.motionState.uniqueId)
                return;
            // SerializedAbilitiesData replaces each named layer. Its resolved
            // value comes from the highest set layer, independent of wire order.
            // A later record for the same layer replaces that entire layer,
            // including abilities omitted by its allowed mask.
            std::array<const AbilityLayers*, 6> layers{};
            AbilityLayers permissions;
            const auto permission = static_cast<unsigned>(p.permissionLevel);
            if (permission <= 2) {
                permissions.allowed = 0xffu;
                permissions.enabled = permission == 2 ? 0xffu : permission == 1 ? 0x3fu : 0u;
                layers[1] = &permissions;
            }
            for (const AbilityLayers& layer : p.abilities) {
                const auto type = static_cast<unsigned>(layer.type);
                layers[type < layers.size() ? type : 1] = &layer;
            }
            const auto source = [&](unsigned bit) -> const AbilityLayers* {
                for (size_t i = layers.size(); i-- > 0;)
                    if (layers[i] && (layers[i]->allowed & (1u << bit)))
                        return layers[i];
                return nullptr;
            };
            const auto enabled = [&](unsigned bit) {
                const auto* layer = source(bit);
                return layer && (layer->enabled & (1u << bit)) != 0;
            };
            player.mayFly = enabled(10);
            player.mayMine = enabled(1);
            player.instabuild = enabled(11);
            player.isFlying = enabled(9);
            player.noClip = enabled(17);
            // An unset ability resolves to the native null ability's zero
            // value; it does not retain the previous packet's speed.
            const auto* fly = source(13);
            const auto* vertical = source(19);
            const auto* walk = source(14);
            player.flySpeed = fly ? fly->flySpeed : 0.0f;
            player.vFlySpeed = vertical ? vertical->verticalFlySpeed : 0.0f;
            player.walkSpeed = walk ? walk->walkSpeed : 0.0f;
            ++player.abilitiesSeq;
            if (PERLIN_ENV("PERLIN_NETWORK_DEBUG"))
                Log("bedrock", "abilities mayFly={} flying={} noclip={} fly={}", player.mayFly,
                    player.isFlying, player.noClip, player.flySpeed);
        });

        game.On<UpdatePlayerGameTypePacket>([&game](const UpdatePlayerGameTypePacket& p) {
            if (game.motionState.uniqueId != 0 && p.playerUniqueId != game.motionState.uniqueId)
                return;
            game.playerState.gameType = static_cast<int>(p.gamemode);
            int worldGameType;
            {
                std::lock_guard<std::mutex> lk(game.worldState.settingsMutex);
                worldGameType = game.worldState.settings.worldGameMode;
            }
            game.ApplyGameTypeAbilities(worldGameType);
        });
        game.On<SetDefaultGameTypePacket>([&game](const SetDefaultGameTypePacket& p) {
            const int mode = static_cast<int>(p.gamemode);
            {
                std::lock_guard<std::mutex> lk(game.worldState.settingsMutex);
                game.worldState.settings.worldGameMode = mode;
            }
            if (game.playerState.gameType == 5)
                game.ApplyGameTypeAbilities(mode);
        });

        game.On<UpdateAdventureSettingsPacket>([&game](const UpdateAdventureSettingsPacket& p) {
            std::lock_guard<std::mutex> lk(game.worldState.settingsMutex);
            game.worldState.adventure = {p.noPvm, p.noMvp, p.immutableWorld, p.showNameTags, p.autoJump};
        });

        game.On<OnScreenTextureAnimationPacket>([&game](const OnScreenTextureAnimationPacket& p) {
            auto& world = game.worldState;

            ui::EffectInfo info;
            if (p.animationType > 0x7fffffffu || !ui::GetEffectInfo(static_cast<int>(p.animationType), info))
                return;
            std::lock_guard<std::mutex> lk(world.settingsMutex);
            if (world.screenAnimation.effect != GameSession::kTotemScreenAnimation)
                world.screenAnimation = {static_cast<int>(p.animationType), std::chrono::steady_clock::now()};
        });

        game.On<ShowCreditsPacket>([&game](const ShowCreditsPacket& p) {
            if (p.status == 0 &&
                (game.motionState.runtimeId == 0 || p.runtimeEntityId == game.motionState.runtimeId))
                game.worldState.creditsRequested = true;
        });

        game.On<SetPlayerGameTypePacket>([&game](const SetPlayerGameTypePacket& p) {
            game.playerState.gameType = static_cast<int>(p.gamemode);
            int worldGameType;
            {
                std::lock_guard<std::mutex> lk(game.worldState.settingsMutex);
                worldGameType = game.worldState.settings.worldGameMode;
            }
            game.ApplyGameTypeAbilities(worldGameType);
        });

        game.On<NetworkStackLatencyPacket>([&game](const NetworkStackLatencyPacket& p) {
            if (p.needsResponse)
                game.bedrockSession.SendLatencyReply(p.timestamp);
        });

        game.On<CommandOutputPacket>([&game](const CommandOutputPacket& p) {
            auto& uiState = game.serverUi;

            {
                std::lock_guard lock(uiState.commandMutex);
                ++uiState.commandResult.received;
                uiState.commandResult.success = p.successCount;
                uiState.commandResult.output.clear();
                for (const auto& message : p.output) {
                    uiState.commandResult.output += message.messageId;
                    for (const auto& parameter : message.parameters)
                        uiState.commandResult.output += " " + parameter;
                    uiState.commandResult.output += '\n';
                }
            }
            std::cout << "[bedrock] CommandOutput success=" << p.successCount << " msgs=" << p.output.size();
            for (size_t i = 0; i < p.output.size() && i < 4; i++) {
                std::cout << " [" << p.output[i].messageId;
                for (size_t j = 0; j < p.output[i].parameters.size() && j < 4; j++)
                    std::cout << " '" << p.output[i].parameters[j].substr(0, 40) << "'";
                std::cout << "]";
            }
            std::cout << std::endl;
        });
    }
}
