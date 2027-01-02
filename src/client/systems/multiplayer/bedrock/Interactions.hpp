#pragma once
#include "client/systems/actor/Emote.hpp"
#include "client/systems/multiplayer/session/PlayerActions.hpp"
#include "client/systems/multiplayer/session/Views.hpp"
#include "protocol/Packets.hpp"
#include "world/level/block/PlacementState.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <utility>

namespace perlin {
    class Level;
}

namespace perlin::bedrock {
    class GameSession;

    // The level as the rules of placing read it.
    PlacementLevel LevelForPlacing(const Level& level, int dimension);

    class Interactions final : public perlin::session::PlayerActions {
    public:
        explicit Interactions(GameSession& game);
        // Shows what a placement does until the server answers.
        bool PredictPlacement(const PlacementPlan& plan);
        // The game waits for the server to show the charge; showing it at once keeps the next click correct.
        bool PredictAnchorCharge(int x, int y, int z);
        // A door, a trapdoor or a fence gate moves at the click, before the server answers.
        bool PredictSwing(int x, int y, int z);
        void EndItemUseOn() override;
        // False when the server sent this block before it could have seen the newest prediction there.
        bool ConfirmPlace(int x, int y, int z, int32_t runtimeId);
        // A block of the server, and what becomes of the water in its cell.
        void ReceiveBlock(int x, int y, int z, uint16_t id);
        // The water that the server puts around a block.
        void ReceiveLiquid(int x, int y, int z, uint16_t id);
        void ExpirePredictions();
        void NoteUnknownBlock(int32_t networkId);
        bool SendPredictionSync();
        bool SendPlayerAction(uint32_t action, int x, int y, int z, int face);
        void QueueMotion(perlin::session::ServerMotion motion);
        // Tells the server what the player holds, when that is not what it heard last.
        bool ReportEquipment();
        // A server that corrects the inventory after a use also selects the slot of that use again. True
        // when the player has moved on since: the newer slot stays, and the server hears it again.
        bool KeepsNewerSlot(int serverSlot);
        // The player that StartGame creates has not told the server anything yet.
        void ForgetReports() {
            reported = {};
            lastUse = {};
        }

        bool SendMove(const movement::MoveInput& input) override;
        bool SendSwingArm(const char* source) override;
        // The server asked the player's own arm to swing.
        void SwingForServer(std::string_view source, bool offhand);
        void SendEmote(emotes::Id id);
        bool SendBreakAction(uint32_t action, int bx, int by, int bz, int face) override;
        bool RequestRespawn() override;
        bool StopSleeping() override;
        bool SendUseItemOnBlock(int bx, int by, int bz, int face, const float click[3], const float eye[3],
                                int use, const int dest[3], bool repeat) override;
        bool SendUseItemInAir(const float eye[3], bool held) override;
        bool SendSpearAttack(const float eye[3], const float aimPoint[3]) override;
        bool SendReleaseItem(const float eye[3]) override;
        bool SendAttackEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]) override;
        bool SendInteractEntity(uint64_t targetRuntimeId, const float eye[3], const float click[3]) override;
        bool SendLeaveVehicle() override;
        bool SendPickBlock(int bx, int by, int bz) override;
        bool SendPickEntity(uint64_t runtimeId) override;
        void PointAt(uint64_t runtimeId, const std::array<float, 3>& point) override;
        bool SendCreditsFinished() override;
        bool DropSelected(int count) override;

    private:
        struct Pointed {
            uint64_t entity = 0;
            std::array<float, 3> point{};
        };
        struct Reports {
            uint64_t entity = 0;
            std::pair<int16_t, uint32_t> item{};
            int slot = 0;
            proto::ItemV4 held, offhand;
        };

        struct SlotOfUse {
            int slot = -1;
            std::chrono::steady_clock::time_point at;
        };

        void ReportPointedEntity();
        void NoteUse(int slot);
        bool SendEquipment(const proto::ItemV4& item, uint8_t slot, uint8_t selected, proto::WindowID window);
        bool ShowPrediction(int x, int y, int z, uint16_t id, uint16_t previous, uint64_t generation);
        void RecordPrediction(int x, int y, int z, uint16_t id);
        void TickPredictionSync();
        int SwingTicks() const;
        bool Swing(std::string_view source, bool offhand);
        bool SendBreakTransaction(int x, int y, int z, int face);
        GameSession& game;
        Pointed pointed;
        Reports reported;
        SlotOfUse lastUse;
        // Set while a predicted block may still wait for its answer.
        bool predicting = false;
    };
}
