#include "network/session/Session.hpp"

#include "server/Server.hpp"
#include "server/player/component/Fall.hpp"
#include "server/player/component/SpawnPoint.hpp"
#include "server/player/component/Stride.hpp"
#include "server/player/component/WindLaunch.hpp"
#include "world/level/block/Blocks.hpp"

#include <cmath>

namespace perlin::server {
    void Session::SetPosition(double x, double y, double z, float newPitch, float newYaw) {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(newPitch) ||
            !std::isfinite(newYaw))
            return;
        if (std::abs(x) > 3.0e7 || std::abs(z) > 3.0e7 || std::abs(y) > 1.0e5)
            return;
        if (awaitingDimensionAck) {
            if (Clock::now() - dimensionChangedAt < std::chrono::seconds(15))
                return;
            awaitingDimensionAck = false;
        }
        const bool changed = x != posX || y != posY || z != posZ || newPitch != pitch || newYaw != yaw;
        if (changed)
            NoteActive();
        moved = moved || changed;
        streamMotionX = x - posX;
        streamMotionZ = z - posZ;
        posX = x;
        posY = y;
        posZ = z;
        pitch = newPitch;
        yaw = newYaw;
        if (state == State::InGame || state == State::Loading)
            PublishCenter(false);
    }

    bool Session::TakeInputTick(uint64_t tick) {
        if (tick != 0 && tick <= lastInputTick)
            return false;
        inputTick = tick;
        lastInputTick = tick == 0 ? lastInputTick : tick;
        return true;
    }

    bool Session::AcceptMovement(double x, double y, double z, bool teleportAck) {
        if (teleportDeadline == Clock::time_point{})
            return true;
        // Packets already in transit at teleport time describe the old world
        // position. Old clients can also confirm by reaching the destination.
        const double dx = x - posX, dy = y - posY, dz = z - posZ;
        if (!teleportAck && dx * dx + dy * dy + dz * dz > 4.0 && Clock::now() < teleportDeadline)
            return false;
        teleportDeadline = {};
        return true;
    }

    bool Session::MovedSinceReport() {
        if (std::abs(posX - reportedX) + std::abs(posY - reportedY) + std::abs(posZ - reportedZ) <= 0.1)
            return false;
        reportedX = posX;
        reportedY = posY;
        reportedZ = posZ;
        return true;
    }

    bool Session::InReach(int x, int y, int z) const {
        const double dx = x + 0.5 - posX, dy = y + 0.5 - posY, dz = z + 0.5 - posZ;
        return dx * dx + dy * dy + dz * dz <= 12.0 * 12.0;
    }

    void Session::Teleport(double x, double y, double z, float newYaw, float newPitch) {
        yaw = newYaw;
        pitch = newPitch;
        Teleport(x, y, z);
    }

    void Session::Teleport(double x, double y, double z) {
        LetGo();
        StopFalling();
        Get<player::Stride>() = {.x = x, .z = z};
        streamMotionX = streamMotionZ = 0;
        posX = x;
        posY = y;
        posZ = z;
        proto::MovePlayerPacket m;
        m.runtimeId = runtimeId;
        m.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
        m.pitch = pitch;
        m.yaw = yaw;
        m.headYaw = yaw;
        m.mode = proto::MovePlayerPacketMode::Teleport;
        m.teleport = proto::MovePlayerPacketTeleport{};
        if (lastInputTick)
            teleportDeadline = Clock::now() + std::chrono::milliseconds(750);
        Send(m);
        PublishCenter(false);
    }

    void Session::SetVelocity(double x, double y, double z) {
        proto::SetEntityMotionPacket p;
        p.runtimeEntityId = runtimeId;
        p.velocity = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
        p.tick = inputTick;
        Send(p);
    }

    void Session::LaunchFromWind(double x, double y, double z) {
        if (Dead() || Spectator())
            return;
        Get<player::Fall>() = {.distance = 0, .onGround = false};
        Put(player::WindLaunch{posY});
        SetVelocity(x, y, z);
    }

    void Session::SendRespawn(double x, double y, double z) {
        proto::RespawnPacket p;
        p.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
        p.state = 1;
        p.runtimeEntityId = runtimeId;
        Send(p);
    }

    void Session::SetSpawnPoint(int x, int y, int z) {
        Put(player::SpawnPoint{x, y, z});
        if (state == State::InGame)
            SendSpawnPosition(x, y, z, false);
    }

    void Session::CorrectBlock(int x, int y, int z) {
        const BlockPos at{dimension, x, y, z};
        const auto block = server.blocks.Read(at);
        if (!block)
            return;
        const auto& registry = BlockRegistry::Instance();
        SendBlockUpdate(x, y, z, registry.Hash(*block));
        SendBlockUpdate(x, y, z, registry.Hash(server.blocks.ReadLiquid(at)), 1);
    }
}
