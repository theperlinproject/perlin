#include "client/systems/multiplayer/GameSession.hpp"

namespace perlin {
    void GameSession::SelectJava189() {
        SelectJavaVersion(java::Version::Release189);
    }

    bool GameSession::IsJava1122() const {
        return javaSession && javaSession->Protocol() == java::Version::Release1122;
    }

    bool GameSession::IsJava() const {
        return static_cast<bool>(javaSession);
    }

    void GameSession::SetJavaAuthorization(java::Connection::Authorize authorize) {
        javaPlay.authorize = std::move(authorize);
    }

    void GameSession::SetJavaProfileTextures(java::Textures textures) {
        javaPlay.ownTextures = std::move(textures);
    }

    std::array<double, 3> GameSession::JavaPosition() const {
        return javaPlay.position;
    }

    void GameSession::SetJavaLocalAppearance(bool enabled) {
        javaPlay.localAppearance = enabled;
    }

    bool GameSession::JavaInvulnerable() const {
        return javaPlay.invulnerable;
    }

    void GameSession::JavaAdjustFlySpeed(float delta) {
        playerState.flySpeed = std::clamp(playerState.flySpeed + delta, 0.0f, 0.2f);
        ++playerState.abilitiesSeq;
    }

    int GameSession::TakeJavaSprintState() {
        return javaPlay.sprintState.exchange(-1);
    }

    float GameSession::JavaMovementSpeed() const {
        std::lock_guard lock(playerState.attrMutex);
        return javaPlay.movementAttribute.Speed();
    }

    void GameSession::SetJavaSprintingAttribute(bool sprint) {
        std::lock_guard lock(playerState.attrMutex);
        javaPlay.movementAttribute.SetSprinting(sprint);
    }

    void GameSession::SetJavaLookBlock(std::optional<std::array<int, 3>> block) {
        std::lock_guard lock(worldExtraMutex);
        javaPlay.lookBlock = block;
    }

    float GameSession::JavaReportedYaw() const {
        return javaSession ? javaSession->ReportedYaw() : 0.f;
    }
}
