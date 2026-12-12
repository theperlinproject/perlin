#include "client/systems/multiplayer/GameSession.hpp"
#include "util/SimClock.hpp"
#include <chrono>
#include <mutex>

namespace perlin {

    bool session::WorldState::ClockRunning() const {
        return dayCycleRunning && !clockPaused && !embeddedPaused;
    }

    void session::WorldState::CommitElapsedTicks() {
        const auto now = SimClock::Now();
        if (timeTotal >= 0 && ClockRunning() && timeAt.time_since_epoch().count() != 0)
            timeTotal += std::chrono::duration_cast<std::chrono::milliseconds>(now - timeAt).count() / 50;
        timeAt = now;
    }

    void GameSession::NoteTime(int64_t v) {
        std::lock_guard lock(worldState.timeMutex);
        worldState.timeTotal = v >= 0 ? v : ((v % 24000) + 24000) % 24000;
        worldState.timeAt = SimClock::Now();
    }

    void GameSession::NoteClock(int64_t time, bool paused) {
        std::lock_guard lock(worldState.timeMutex);
        worldState.timeTotal = time;
        worldState.clockPaused = paused;
        worldState.timeAt = SimClock::Now();
    }

    void GameSession::SetEmbeddedPaused(bool paused) {
        std::lock_guard lock(worldState.timeMutex);
        if (worldState.embeddedPaused == paused)
            return;
        worldState.CommitElapsedTicks();
        worldState.embeddedPaused = paused;
    }

    void GameSession::SetDayCycle(bool running) {
        std::lock_guard lock(worldState.timeMutex);
        worldState.CommitElapsedTicks();
        worldState.dayCycleRunning = running;
    }

    bool GameSession::GetWorldTicks(double& outTicks) const {
        std::lock_guard lock(worldState.timeMutex);
        if (worldState.timeTotal < 0)
            return false;
        double advance = 0.0;
        if (worldState.ClockRunning() && worldState.timeAt.time_since_epoch().count() != 0)
            advance =
                std::chrono::duration<double, std::milli>(SimClock::Now() - worldState.timeAt).count() / 50.0;
        outTicks = static_cast<double>(worldState.timeTotal) + advance;
        return true;
    }

    bool GameSession::GetWorldTime(int64_t& outDay, int& outTicksOfDay) const {
        std::lock_guard lock(worldState.timeMutex);
        if (worldState.timeTotal < 0)
            return false;
        int64_t adv =
            worldState.ClockRunning()
                ? std::chrono::duration_cast<std::chrono::milliseconds>(SimClock::Now() - worldState.timeAt)
                          .count() /
                      50
                : 0;
        int64_t total = worldState.timeTotal + adv;
        outDay = total / 24000;
        outTicksOfDay = static_cast<int>(total % 24000);
        return true;
    }

}
