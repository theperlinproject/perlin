#include "client/systems/multiplayer/session/ServerUiState.hpp"

namespace perlin::session {
    bool ServerUiState::ScoreKey::operator<(const ScoreKey& o) const {
        return objective != o.objective ? objective < o.objective : id < o.id;
    }

    void ServerUiState::CloseFormsLocked() {
        pendingForms.clear();
        formClosed = true;
    }

}
