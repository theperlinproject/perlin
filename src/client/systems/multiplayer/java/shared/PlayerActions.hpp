#pragma once

#include "client/systems/multiplayer/session/PlayerActions.hpp"
#include "client/systems/multiplayer/java/Session.hpp"
#include "network/java/JavaTextures.hpp"
#include "network/java/JavaConnection.hpp"

namespace perlin {
    class GameSession;
}

namespace perlin::java {
    class PlayerActions final : public perlin::session::PlayerActions {
    public:
        bool SendMove(const movement::MoveInput& input) override;
        bool SendSwingArm(const char* source) override;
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
        bool SendCreditsFinished() override;
        bool DropSelected(int count) override;

        void SetAuthorization(java::Connection::Authorize authorize);
        void SetProfileTextures(java::Textures textures);
        std::array<double, 3> Position() const;
        bool SendAbilities(bool flying);
        bool UseOnBlock(int x, int y, int z, int face, const float click[3]);
        void SetLocalAppearance(bool enabled);
        // Java 1.8.9 PlayerControllerMP packet operations. Each interaction first calls
        // SyncHeldItem (syncCurrentPlayItem), as the reference controller does.
        void BeginTick();
        void TickAttackCooldown();
        void ResetAttackCooldown();
        bool SprintAttackBonus() const;
        float AttackStrength(float partial = 0.0f, bool* slowAttack = nullptr) const;
        size_t AttachedRocketCount() const;
        void SyncHeldItem();
        bool SendDigging(int action, int x, int y, int z, int face);
        bool SendAttack(uint64_t target);
        bool SendInteractAt(uint64_t target, float x, float y, float z, bool offhand = false);
        bool SendInteract(uint64_t target, bool offhand = false);
        bool SendBlockPlacement(int x, int y, int z, int face, float hitX, float hitY, float hitZ,
                                bool offhand = false);
        bool SendUseItem(bool offhand = false, std::optional<java::PositionLook> current = std::nullopt);
        void SetProfileId(std::string uuid);
        void PrepareChat(const std::string& token);
        int HornInstrument(std::string_view instrument) const;
        void SetItemCooldown(std::string_view name, int ticks);
        bool SendSwing(bool offhand = false);
        bool SendHorseJump(int power);
        bool SendStartElytra();
        bool Invulnerable() const;
        void AdjustFlySpeed(float delta);
        // The local entity data watcher can independently change its sprint bit.
        int TakeSprintState();
        float MovementSpeed() const;
        void SetSprintingAttribute(bool sprint);
        bool RidingHorse() const;
        void SetLookBlock(std::optional<std::array<int, 3>> block);
        // Last C03 rotation sent, unwrapped as EntityPlayerSP.rotationYaw.
        float ReportedYaw() const;
        int PassengerIndex() const;
        int PassengerCount() const;
        void ApplyGameType(int type);
        void ResetAttributesLocked();
        void SendClientSettings();

    private:
        friend class perlin::GameSession;
        explicit PlayerActions(GameSession& game);
        bool SendUse(const std::optional<java::session::BlockHit>& hit, bool offhand);

        GameSession& game;
    };
}
