#include "client/systems/multiplayer/session/ServerUiState.hpp"

namespace perlin::session {
    bool ServerUiState::ScoreKey::operator<(const ScoreKey& o) const {
        return objective != o.objective ? objective < o.objective : id < o.id;
    }

    void ServerUiState::CloseFormsLocked() {
        pendingForms.clear();
        formClosed = true;
    }

    bool ServerUiState::ReadDduiScreen(const ui::DduiScreen& screen, json::Value& out,
                                       uint64_t& revision) const {
        std::lock_guard lock(mutex);
        const auto* value = dduiState.Read(screen.StoreName(), ui::DduiState::kVariableProperty);
        if (!value || !value->IsObject() || !openDdui.contains(screen.formId))
            return false;
        if (revision != dduiState.Revision())
            out = *value;
        revision = dduiState.Revision();
        return true;
    }

    bool ServerUiState::DduiScreenIsOpen(uint32_t id) const {
        std::lock_guard lock(mutex);
        return openDdui.contains(id);
    }

    GuiDataState::Flash ServerUiState::PickItemFlash() const {
        std::lock_guard lock(mutex);
        return guiData.GetFlash();
    }

    InventoryUiOptions ServerUiState::InventoryOptions() const {
        std::lock_guard lock(mutex);
        return inventoryUiOptions;
    }

    FurnaceUiOptions ServerUiState::FurnaceOptions(int type) const {
        std::lock_guard lock(mutex);
        return type >= 1 && type <= 3 ? furnaceUiOptions[static_cast<size_t>(type - 1)] : FurnaceUiOptions{};
    }

    std::vector<LocatorWaypoint> ServerUiState::LocatorWaypoints() const {
        std::lock_guard lock(locatorMutex);
        return locatorWaypoints;
    }

    std::map<int64_t, std::optional<glm::vec3>> ServerUiState::TrackedPlayerLocations() const {
        std::lock_guard lock(locatorMutex);
        return trackedPlayerLocations;
    }

    uint32_t ServerUiState::CommandsVersion() const {
        std::lock_guard<std::mutex> lk(commandMutex);
        return commandVersion;
    }

    std::vector<ui::CommandInfo> ServerUiState::Commands() const {
        std::lock_guard<std::mutex> lk(commandMutex);
        return commands;
    }

    std::vector<TabPlayer> ServerUiState::PlayerList() const {
        std::lock_guard<std::mutex> lk(tabMutex);
        return tabPlayers;
    }

    std::vector<std::string> ServerUiState::PlayerNames() const {
        std::lock_guard<std::mutex> lk(tabMutex);
        std::vector<std::string> out;
        out.reserve(tabPlayers.size() + chatCompletions.size());
        for (const auto& p : tabPlayers)
            out.push_back(p.name);
        out.insert(out.end(), chatCompletions.begin(), chatCompletions.end());
        return out;
    }

    uint32_t ServerUiState::HiddenHud() const {
        return hiddenHud.load();
    }

    CommandResult ServerUiState::LastCommandResult() const {
        std::lock_guard lock(commandMutex);
        return commandResult;
    }
}
