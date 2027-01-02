#include "network/session/Session.hpp"
#include "network/session/handler/Handlers.hpp"
#include "server/TickRate.hpp"
#include "server/level/SleepCycle.hpp"
#include "server/player/BlockDigging.hpp"
#include "server/player/Equipment.hpp"
#include "server/player/component/Gliding.hpp"
#include "server/player/component/LookChanged.hpp"
#include "server/player/component/Swimming.hpp"

namespace perlin::server::handler {
    namespace {
        using proto::Action;

        // Creative players break at the first hit, the others when the client says that they are through.
        void dig(Action action, const BlockPos& at, int face, Session& who, BlockDigging& digging) {
            switch (action) {
            case Action::StartBreak:
                if (who.Creative()) {
                    digging.Finish(who, at);
                    break;
                }
                [[fallthrough]];
            case Action::CrackBreak:
            case Action::ContinueBreak:
                who.NoteActive();
                if (!who.Creative()) {
                    digging.Start(who, at, face);
                }
                break;
            case Action::AbortBreak:
            case Action::StopBreak:
                digging.Stop(who);
                break;
            case Action::PredictBreak:
                digging.Finish(who, at);
                break;
            case Action::CreativePlayerDestroyBlock:
                if (who.Creative()) {
                    digging.Finish(who, at);
                }
                break;
            default:
                break;
            }
        }
    }

    void digByInput(const proto::PlayerAuthInputPacket& packet, Session& who, BlockDigging& digging) {
        if (!who.CanBuild()) {
            digging.Stop(who);
            if (packet.blockAction) {
                for (const auto& [action, at, face] : *packet.blockAction) {
                    if (action == Action::StartBreak &&
                        digging.Extinguish(who, {who.DimensionId(), at.x, at.y, at.z}, face))
                        continue;
                    if ((action == Action::PredictBreak || action == Action::CreativePlayerDestroyBlock ||
                         (action == Action::StartBreak && who.Creative())) &&
                        who.HasSent(BlockPos{who.DimensionId(), at.x, at.y, at.z}.Chunk()))
                        who.CorrectBlock(at.x, at.y, at.z);
                }
            }
            return;
        }
        // A click in the same packet may break the same block. It knows the tool, so it goes first.
        const auto clicked = [&](const auto& at) {
            if (!packet.transaction ||
                packet.transaction->data.actionType != proto::TransactionUseItemActionType::BreakBlock) {
                return false;
            }
            const auto& target = packet.transaction->data.blockPosition;
            return target.x == at.x && target.y == at.y && target.z == at.z;
        };
        if (packet.blockAction) {
            for (const auto& [action, at, face] : *packet.blockAction) {
                if (action == Action::StartBreak &&
                    digging.Extinguish(who, {who.DimensionId(), at.x, at.y, at.z}, face))
                    continue;
                const bool ends = action == Action::PredictBreak ||
                                  action == Action::CreativePlayerDestroyBlock ||
                                  (action == Action::StartBreak && who.Creative());
                if (!ends || !clicked(at)) {
                    dig(action, {who.DimensionId(), at.x, at.y, at.z}, face, who, digging);
                }
            }
        }
        digging.Update(who);
    }

    bool confirmDimension(const proto::PlayerActionPacket& packet, Session& who, const TickRate& rate) {
        if (packet.action == Action::DimensionChangeAck) {
            who.ConfirmDimension();
            return false;
        }
        return !rate.Paused();
    }

    void act(const proto::PlayerActionPacket& packet, Session& who, Equipment& equipment, SleepCycle& sleep) {
        switch (packet.action) {
        case Action::SwapOffhand:
            equipment.SwapHands(who);
            break;
        case Action::StartSprint:
        case Action::StopSprint:
            who.SetSprinting(who.Rules().sprint && packet.action == Action::StartSprint);
            break;
        case Action::Swimming:
        case Action::StopSwimming:
            who.Set<player::Swimming>(who.Rules().modernPostures && packet.action == Action::Swimming);
            who.Put<player::LookChanged>();
            break;
        case Action::StartGlide:
        case Action::StopGlide:
            who.Set<player::Gliding>(who.Rules().modernPostures && packet.action == Action::StartGlide);
            who.Put<player::LookChanged>();
            break;
        case Action::Jump:
            who.Exhaust(who.Sprinting() ? 0.2f : 0.05f);
            break;
        case Action::StopSleeping:
            sleep.WakeUp(who);
            break;
        default:
            break;
        }
    }

    void digByAction(const proto::PlayerActionPacket& packet, Session& who, BlockDigging& digging) {
        const auto& at = packet.position;
        dig(packet.action, {who.DimensionId(), at.x, at.y, at.z}, packet.face, who, digging);
    }
}
