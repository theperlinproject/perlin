#include "client/systems/multiplayer/session/WorldState.hpp"
#include "util/SimClock.hpp"

namespace perlin::session {

    std::string WorldState::Name() const {
        std::lock_guard lock(settingsMutex);
        return name;
    }

    bool WorldState::HasSpawn() const {
        return haveWorldSpawn;
    }

    void WorldState::GetSpawn(int out[3]) const {
        out[0] = spawn[0];
        out[1] = spawn[1];
        out[2] = spawn[2];
    }

    bool WorldState::IsEmbeddedPaused() const {
        return embeddedPaused.load();
    }

    AdventureSettings WorldState::Adventure() const {
        std::lock_guard<std::mutex> lk(settingsMutex);
        return adventure;
    }

    WorldSettings WorldState::Settings() const {
        std::lock_guard<std::mutex> lk(settingsMutex);
        return settings;
    }

    int WorldState::DimensionId() const {
        return dimensionId;
    }

    bool WorldState::DimensionChanging() const {
        return dimAckPending.load();
    }

    float WorldState::RainTarget() const {
        return rainTarget;
    }

    float WorldState::ThunderTarget() const {
        return thunderTarget;
    }

    bool WorldState::Flat() const {
        return flatWorld;
    }

    uint64_t WorldState::Serial() const {
        return serial.load(std::memory_order_acquire);
    }

    bool WorldState::Hardcore() const {
        return hardcore;
    }

    bool WorldState::GetTicks(double& outTicks) const {
        std::lock_guard lock(timeMutex);
        if (timeTotal < 0)
            return false;
        double advance = 0.0;
        if (ClockRunning() && timeAt.time_since_epoch().count() != 0)
            advance = std::chrono::duration<double, std::milli>(SimClock::Now() - timeAt).count() / 50.0;
        outTicks = static_cast<double>(timeTotal) + advance;
        return true;
    }

    bool WorldState::GetTime(int64_t& outDay, int& outTicksOfDay) const {
        std::lock_guard lock(timeMutex);
        if (timeTotal < 0)
            return false;
        int64_t adv =
            ClockRunning()
                ? std::chrono::duration_cast<std::chrono::milliseconds>(SimClock::Now() - timeAt).count() / 50
                : 0;
        int64_t total = timeTotal + adv;
        outDay = total / 24000;
        outTicksOfDay = static_cast<int>(total % 24000);
        return true;
    }

    bool WorldState::ClockRunning() const {
        return dayCycleRunning && !clockPaused && !embeddedPaused;
    }

    void WorldState::CommitElapsedTicks() {
        const auto now = SimClock::Now();
        if (timeTotal >= 0 && ClockRunning() && timeAt.time_since_epoch().count() != 0)
            timeTotal += std::chrono::duration_cast<std::chrono::milliseconds>(now - timeAt).count() / 50;
        timeAt = now;
    }
}
