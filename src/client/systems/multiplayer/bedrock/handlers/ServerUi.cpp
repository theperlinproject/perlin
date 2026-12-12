#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/i18n/Lang.hpp"
#include "network/java/JavaLegacyText.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>

namespace perlin {
    using namespace proto;

    namespace {
        json::Value StoreValue(const DataStoreValue& v) {
            if (auto x = std::get_if<bool>(&v.data))
                return json::Value(*x);
            if (auto x = std::get_if<double>(&v.data))
                return json::Value(*x);
            if (auto x = std::get_if<std::string>(&v.data))
                return json::Value(*x);
            return {};
        }
    }

    void bedrock::Handlers::BindServerUi(GameSession& game) {
        game.On<ClientboundDataStorePacket>([&game](const ClientboundDataStorePacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard lock(uiState.mutex);
            for (const auto& e : p.updates) {
                switch (e.changeType) {
                case DataStoreChangeEntryChangeType::Change:
                    uiState.dduiState.SetVariable(e.variableName, e.updateCount, StoreValue(e.newValue));
                    break;
                case DataStoreChangeEntryChangeType::Update:
                    uiState.dduiState.SetVariable(e.variableName, e.updateCount, StoreValue(e.value));
                    break;
                case DataStoreChangeEntryChangeType::Removal:
                    uiState.dduiState.RemoveVariable(e.variableName);
                    break;
                }
            }
        });
        game.On<ClientboundDataDrivenUiShowScreenPacket>(
            [&game](const ClientboundDataDrivenUiShowScreenPacket& p) {
                auto& uiState = game.serverUi;

                bool busy = false;
                {
                    std::lock_guard lock(uiState.mutex);
                    if (uiState.openDdui.contains(p.formId))
                        return;
                    busy = uiState.openDdui.size() >= 16;
                    if (!busy) {
                        uiState.openDdui.insert(p.formId);
                        uiState.pendingDdui.push_back({p.screenId, p.formId, p.dataInstanceId});
                    }
                }
                if (busy) {
                    ServerboundDataDrivenScreenClosedPacket reply;
                    reply.formId = p.formId;
                    reply.closeReason = "UserBusy";
                    game.Send(reply);
                }
            });
        game.On<ClientboundDataDrivenUiCloseScreenPacket>(
            [&game](const ClientboundDataDrivenUiCloseScreenPacket& p) {
                auto& uiState = game.serverUi;

                if (p.formId) {
                    game.CloseDduiScreen(*p.formId, "ProgrammaticClose");
                    return;
                }
                {
                    std::lock_guard lock(uiState.mutex);
                    uiState.openDdui.clear();
                    uiState.pendingDdui.clear();
                }
                ServerboundDataDrivenScreenClosedPacket reply;
                reply.closeReason = "ProgrammaticCloseAll";
                game.Send(reply);
            });
        game.On<ClientboundDataDrivenUiReloadPacket>([&game](const ClientboundDataDrivenUiReloadPacket&) {
            auto& uiState = game.serverUi;

            // Invalidate visible snapshots. Ore UI resource reloading requires its own renderer.
            std::lock_guard lock(uiState.mutex);
            uiState.pendingDdui.clear();
            uiState.openDdui.clear();
            uiState.dduiState.Clear();
        });
        game.On<PlayerLocationPacket>([&game](const PlayerLocationPacket& p) {
            std::optional<glm::vec3> position;
            if (p.type == PlayerLocationPacketType::Coordinates) {
                if (!p.position)
                    return;
                if (!std::isfinite(p.position->x) || !std::isfinite(p.position->y) ||
                    !std::isfinite(p.position->z)) {
                    game.lastError = "Invalid PlayerLocation coordinates";
                    game.SetDisconnectInfo(static_cast<int>(DisconnectFailReason::BadPacket), game.lastError,
                                           false);
                    game.state = GameSession::State::Failed;
                    return;
                }
                position = glm::vec3{p.position->x, p.position->y, p.position->z};
            } else if (p.type != PlayerLocationPacketType::TypeHide) {
                return;
            }
            std::lock_guard lock(game.serverUi.locatorMutex);
            game.serverUi.trackedPlayerLocations[p.entityUniqueId] = position;
        });

        game.On<GuiDataPickItemPacket>([&game](const GuiDataPickItemPacket& p) {
            const std::string name = i18n::Tr(p.itemName);
            std::lock_guard lock(game.serverUi.mutex);
            game.serverUi.guiData.Pick(name, p.itemEffects, p.hotbarSlot);
        });

        game.On<SetPlayerInventoryOptionsPacket>([&game](const SetPlayerInventoryOptionsPacket& p) {
            auto& uiState = game.serverUi;

            if (game.motionState.RuntimeId() == 0)
                return;
            std::lock_guard lock(uiState.mutex);
            uiState.inventoryUiOptions = {static_cast<int32_t>(p.leftTab),
                                          static_cast<int32_t>(p.rightTab),
                                          p.filtering,
                                          static_cast<int32_t>(p.layout),
                                          static_cast<int32_t>(p.craftingLayout),
                                          uiState.inventoryUiOptions.serial + 1};
        });

        game.On<SetPlayerFurnaceOptionsPacket>([&game](const SetPlayerFurnaceOptionsPacket& p) {
            if (game.motionState.RuntimeId() == 0)
                return;
            const int type = static_cast<int>(p.furnaceType);
            if (type < 1 || type > 3)
                return;
            std::lock_guard lock(game.serverUi.mutex);
            auto& options = game.serverUi.furnaceUiOptions[static_cast<size_t>(type - 1)];
            options = {p.furnaceOptions.leftFurnaceTab, p.furnaceOptions.filtering, p.furnaceOptions.layout,
                       options.serial + 1};
        });

        game.On<ModalFormRequestPacket>([&game](const ModalFormRequestPacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.pendingForms.push_back({p.formId, p.data});
            if (uiState.pendingForms.size() > 16)
                uiState.pendingForms.pop_front();
        });

        game.On<ClientboundCloseFormPacket>([&game](const ClientboundCloseFormPacket&) {
            std::lock_guard lock(game.serverUi.mutex);
            game.serverUi.CloseFormsLocked();
        });

        game.On<ServerSettingsResponsePacket>([&game](const ServerSettingsResponsePacket& p) {
            std::lock_guard<std::mutex> lk(game.serverUi.mutex);
            game.serverUi.pendingForms.push_back({p.formId, p.data});
        });

        game.On<BossEventPacket>([&game](const BossEventPacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            auto it = std::ranges::find_if(uiState.bossBars, [&](const session::BossBar& b) {
                return b.id == p.targetEntityId;
            });
            switch (p.type) {
            case BossEventPacketType::ShowBar: {
                session::BossBar bar;
                bar.id = p.targetEntityId;
                bar.title = p.title;
                bar.progress = std::clamp(p.progress, 0.0f, 1.0f);
                bar.color = static_cast<uint8_t>(p.color);
                bar.overlay = static_cast<uint8_t>(p.overlay);
                if (it != uiState.bossBars.end())
                    *it = bar;
                else
                    uiState.bossBars.push_back(bar);
                break;
            }
            case BossEventPacketType::HideBar:
                if (it != uiState.bossBars.end())
                    uiState.bossBars.erase(it);
                break;
            case BossEventPacketType::SetBarProgress:
                if (it != uiState.bossBars.end())
                    it->progress = std::clamp(p.progress, 0.0f, 1.0f);
                break;
            case BossEventPacketType::SetBarTitle:
                if (it != uiState.bossBars.end())
                    it->title = p.title;
                break;
            case BossEventPacketType::UpdateProperties:
                if (it != uiState.bossBars.end()) {
                    it->progress = std::clamp(p.progress, 0.0f, 1.0f);
                    it->color = static_cast<uint8_t>(p.color);
                    it->overlay = static_cast<uint8_t>(p.overlay);
                }
                break;
            case BossEventPacketType::Texture:
                if (it != uiState.bossBars.end()) {
                    it->color = static_cast<uint8_t>(p.color);
                    it->overlay = static_cast<uint8_t>(p.overlay);
                }
                break;
            default:
                break;
            }
        });

        game.On<SetDisplayObjectivePacket>([&game](const SetDisplayObjectivePacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.scoreboardCache.Invalidate();
            session::ServerUiState::Objective& o = uiState.objectives[p.objectiveName];
            o.name = p.objectiveName;
            o.display = p.displayName;
            o.sortOrder = p.sortOrder;
            if (p.displaySlot == "sidebar")
                uiState.sidebarObjective = p.objectiveName;
        });

        game.On<RemoveObjectivePacket>([&game](const RemoveObjectivePacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.scoreboardCache.Invalidate();
            uiState.objectives.erase(p.objectiveName);
            if (uiState.sidebarObjective == p.objectiveName)
                uiState.sidebarObjective.clear();
            for (auto it = uiState.scoreValues.begin(); it != uiState.scoreValues.end();)
                it = it->first.objective == p.objectiveName ? uiState.scoreValues.erase(it) : std::next(it);
        });

        game.On<SetScoreboardIdentityPacket>([&game](const SetScoreboardIdentityPacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            for (const auto& e : p.entries) {
                if (p.action == SetScoreboardIdentityPacketAction::RegisterIdentity && e.entityUniqueId)
                    uiState.scoreIdentities[e.scoreboardId] = *e.entityUniqueId;
                else
                    uiState.scoreIdentities.erase(e.scoreboardId);
            }
        });

        game.On<SetScorePacket>([&game](const SetScorePacket& p) {
            auto& uiState = game.serverUi;

            // Fake-player sidebar rows (including timers) need no roster
            // copy. Keep the original lock ordering for real identities.
            using Type = SetScorePacketEntriesEntryEntryType;
            const bool needsPlayers = std::ranges::any_of(p.entries, [](const auto& e) {
                return e.entryType != Type::Remove && e.entryType != Type::FakePlayer;
            });
            const std::vector<session::TabPlayer> players =
                needsPlayers ? game.serverUi.PlayerList() : std::vector<session::TabPlayer>{};
            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.scoreboardCache.Invalidate();
            for (const auto& e : p.entries) {
                const std::string objective = e.objectiveName ? *e.objectiveName : e.objectiveName2;
                session::ServerUiState::ScoreKey key{objective, e.scoreboardId};
                if (e.entryType == SetScorePacketEntriesEntryEntryType::Remove) {
                    uiState.scoreValues.erase(key);
                    continue;
                }
                session::ServerUiState::ScoreValue v;
                v.score = e.score;
                v.entity = e.entityUniqueId;
                if (e.entryType == SetScorePacketEntriesEntryEntryType::FakePlayer) {
                    v.name = e.customName;
                } else {
                    int64_t uid = e.entityUniqueId;
                    if (const auto id = uiState.scoreIdentities.find(e.scoreboardId);
                        id != uiState.scoreIdentities.end())
                        uid = id->second;
                    for (const session::TabPlayer& tp : players)
                        if (tp.uid == uid) {
                            v.name = tp.name;
                            break;
                        }
                    if (v.name.empty())
                        v.name = e.customName;
                }
                uiState.scoreValues[key] = std::move(v);
            }
        });

        game.On<ToastRequestPacket>([&game](const ToastRequestPacket& p) {
            auto& uiState = game.serverUi;

            std::lock_guard<std::mutex> lk(uiState.mutex);
            uiState.toasts.push_back({p.title, p.message});
            if (uiState.toasts.size() > 8)
                uiState.toasts.pop_front();
        });

        game.On<UpdateClientInputLocksPacket>([&game](const UpdateClientInputLocksPacket& p) {
            game.playerState.inputLocks = p.locks;
        });

        game.On<SetHealthPacket>([&game](const SetHealthPacket& p) {
            std::lock_guard<std::mutex> lk(game.playerState.attrMutex);
            game.playerState.ownAttributes["minecraft:health"] = static_cast<float>(p.health);
        });

        game.On<SetHudPacket>([&game](const SetHudPacket& p) {
            uint32_t mask = 0;
            if (p.visibility == SetHudPacketVisibility::Hide)
                for (const auto& e : p.elements)
                    mask |= 1u << (static_cast<uint32_t>(e) & 31);
            game.serverUi.hiddenHud = mask;
        });
    }
}
