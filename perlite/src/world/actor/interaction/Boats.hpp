#pragma once
#include "world/actor/access/Level.hpp"
#include "world/actor/access/Roster.hpp"
#include "world/actor/component/Boat.hpp"
#include "world/actor/component/Position.hpp"
#include "world/actor/component/Rotation.hpp"
#include "world/actor/component/ActorId.hpp"
#include "world/actor/component/Variant.hpp"
#include "network/session/Session.hpp"
#include "server/player/component/LookChanged.hpp"
#include "world/container/ContainerKind.hpp"
#include "world/level/block/Waterlog.hpp"
#include "world/level/levelgen/bedrock/BlockTraits.hpp"
#include <array>
#include <cmath>

namespace perlin::server::actor {
    inline proto::Link boatLink(uint64_t id, uint64_t rider, bool mount) {
        proto::Link link{};
        link.riddenEntityId = static_cast<int64_t>(id);
        link.riderEntityId = static_cast<int64_t>(rider);
        link.type = mount ? 1 : 0;
        return link;
    }

    inline void setDriver(entt::registry& world, entt::entity entity, uint64_t driver) {
        auto& boat = world.get<Boat>(entity);
        if (driver == boat.driver)
            return;
        const uint64_t old = boat.driver;
        proto::SetEntityLinkPacket packet;
        packet.link = boatLink(world.get<ActorId>(entity).value, driver ? driver : old, driver != 0);
        boat.driver = driver;
        auto& level = world.ctx().get<Level>();
        for (uint64_t id : {old, driver}) {
            if (Session* rider = id ? level.player(id) : nullptr)
                rider->Put<player::LookChanged>();
        }
        level.eachPlayer([&](Session* player) { player->Send(packet); });
    }

    // The Bedrock seat metadata of a player that drives this boat, or zero when there is none.
    inline std::array<float, 3> driverSeatOffset(const entt::registry& world, uint64_t driver) {
        if (!driver)
            return {};
        for (const auto [entity, boat, variant] : world.view<const Boat, const Variant>().each()) {
            if (boat.driver != driver)
                continue;
            const bool chest = boat.item.find("chest") != std::string::npos;
            const float y = (variant.value == 7 ? 0.1f : -0.2f) + 1.22001f;
            return {chest ? 0.2f : 0.0f, y, 0.0f};
        }
        return {};
    }

    inline void tickBoats(entt::registry& world) {
        auto& level = world.ctx().get<Level>();
        // A chest boat window closes when its boat is gone.
        for (Session* player : level.players()) {
            if (!player->openBoat)
                continue;
            const auto entity = world.ctx().get<Roster>().find(*player->openBoat);
            if (entity != entt::null && world.valid(entity) && world.all_of<Boat>(entity))
                continue;
            player->CloseWindowFromServer();
            player->openBoat.reset();
            auto& inv = player->Inventory();
            inv.containerKind = container::None;
            inv.container.clear();
        }
        for (auto&& [entity, boat, at] : world.view<Boat, Position>().each()) {
            if (boat.damage > 0.0f)
                boat.damage = std::max(0.0f, boat.damage - 1.0f);
            if (boat.hurtTime > 0)
                --boat.hurtTime;
            if (boat.driver) {
                const auto* rider = level.player(boat.driver);
                if (rider && !rider->Dead())
                    continue;
                setDriver(world, entity, 0);
            }
            if (!level.loaded(at.x, at.z))
                continue;
            const auto cell = blockAt(at.x, at.y - 0.1, at.z);
            const auto block = level.block(cell);
            if (waterlog::IsWater(block)) {
                const int depth = bedrock::Blocks::Get().Int(block, "liquid_depth").value_or(0);
                const double surface = cell.y + (depth >= 8 ? 1.0 : (8 - depth) / 9.0);
                // The position is the model origin, 0.375 below the wire position the game floats.
                at.y += (surface - 0.15 - at.y) * 0.25;
            } else if (!level.solid(at.x, at.y - 0.08, at.z)) {
                at.y -= 0.08;
            }
        }
    }
}
