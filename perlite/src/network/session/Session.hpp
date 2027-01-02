#pragma once
#include "world/level/GeneratorProfile.hpp"
#include "world/level/BetaPortal.hpp"
#include "network/session/ClientView.hpp"
#include "server/player/DamageCause.hpp"
#include "server/player/PlayerBody.hpp"
#include "util/Nbt.hpp"
#include "world/level/BlockPos.hpp"
#include "world/level/chunk/Chunk.hpp"

#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace perlin::server {
    struct ChunkEntry;
    class Server;

    // A player on the server: the client on one side, the player's entity on the other, and between
    // them the login, the position and the chunks around it.
    class Session : public ClientView, public PlayerBody {
    public:
        static constexpr double kEyeHeight = 1.62;

        using DamageCause = server::DamageCause;
        const worldgen::Mechanics& Rules() const;
        uint64_t WorldTick() const;

        Session(Server& server, std::shared_ptr<Connection> connection, uint64_t runtimeId);
        ~Session() override;

        void Tick();
        // Between two ticks: sends what the last packets and the finished chunks gave.
        void Serve();
        void OnEmbeddedPause(bool paused);
        void Close() override;

        // Packets of the login and of the chunk stream.
        void OnRequestSettings(std::span<const uint8_t> body);
        void OnLogin(std::span<const uint8_t> body);
        void OnClientHandshake();
        void OnPackResponse(std::span<const uint8_t> body);
        void OnPackChunkRequest(std::span<const uint8_t> body);
        void OnChunkRadius(std::span<const uint8_t> body);
        void OnInitialized();

        // Where the player is; the height is that of the eyes.
        double X() const {
            return posX;
        }
        double Y() const {
            return posY;
        }
        double Z() const {
            return posZ;
        }
        float Yaw() const {
            return yaw;
        }
        float Pitch() const {
            return pitch;
        }
        // The client says where it is. An impossible place is ignored.
        void SetPosition(double x, double y, double z, float pitch, float yaw);
        void Teleport(double x, double y, double z);
        void Teleport(double x, double y, double z, float yaw, float pitch);
        void SetVelocity(double x, double y, double z);
        void LaunchFromWind(double x, double y, double z);
        void SwitchDimension(int dimension, double x, double y, double z);
        // The client still loads the other dimension.
        bool ChangingDimension() const {
            return awaitingDimensionAck;
        }
        void ConfirmDimension() {
            awaitingDimensionAck = false;
        }
        // False for an input that is older than the last one.
        bool TakeInputTick(uint64_t tick);
        bool AcceptMovement(double x, double y, double z, bool teleportAck);
        bool InReach(int x, int y, int z) const;
        bool CanAct() const {
            return !Dead() && !Visitor() && !Spectator() && !ChangingDimension();
        }
        bool CanBuild() const {
            return CanAct() && !Get<player::GameMode>().Is(player::GameMode::Adventure);
        }
        // More than a tenth of a block away from where it last said so.
        bool MovedSinceReport();
        // Not idle.
        void NoteActive() {
            lastActive = Clock::now();
        }
        bool TakeMoved() {
            return std::exchange(moved, false);
        }
        BetaPortal betaPortal;
        int portalTicks = 0;
        int portalCooldown = 0;

        int ChunkRadius() const {
            return radius;
        }
        std::optional<ChunkPos> ChunkFlightLead() const;
        bool WantsChunk(ChunkPos pos) const;
        bool HasSent(ChunkPos pos) const {
            return sent.contains(pos);
        }
        void PrepareChunk(ChunkEntry& entry, ChunkPos pos);
        // Sends a chunk the player already has again, after many of its blocks changed at once.
        void ResendChunk(ChunkEntry& entry, ChunkPos pos) {
            SendChunk(entry, pos);
        }
        void CorrectBlock(int x, int y, int z);

        // The other players.
        const std::array<uint8_t, 16>& UuidBytes() const {
            return uuid;
        }
        void SetSkin(const proto::Skin& skin);
        void ShowPlayer(const Session& other);
        void HidePlayer(const Session& other);
        void ShowArmor(const Session& wearer);
        void SendMove(const Session& other, uint8_t mode);

        // What the player's own client shows of them.
        void SendAttributes();
        void SendAbilities();
        void SendCommands();
        void SendRespawn(double x, double y, double z);
        // Tells everyone how the player looks: burning, sneaking, asleep.
        void ShowLook();

        void SendInventory();
        void SendSlot(int slot);
        void SendHeldSlot();
        void SendHeldSelection();
        void SendArmorSlot(int slot);
        void SendEnchantOffers();
        // All the slots a request may have touched, after one that was refused.
        void ResyncStackWindows();
        void OpenWindow(int window, proto::WindowType type, int x, int y, int z);
        void SendWindowContents(proto::ContainerSlotType type, const std::vector<ItemStack>& slots);
        void SendWindowData(int property, int value);
        void CloseWindowFromServer();
        int OpenWindowId() const {
            return openWindow;
        }
        proto::WindowType OpenWindowType() const {
            return openType;
        }
        void ClearWindow() {
            openWindow = -1;
            openType = proto::WindowType::Inventory;
        }
        std::optional<BlockPos> openContainer; // the block whose window is open

        bool Damage(float amount, DamageCause cause, double fromX, double fromZ,
                    const std::string& source = {}, Session* attacker = nullptr, float knockback = 0.4f,
                    bool piercesShield = false);
        void Kill();
        void SetHealth(float value);
        void DamageHeld(int amount);
        void AddEffect(int id, int amplifier, int ticks, bool particles = true, bool ambient = false);
        bool RemoveEffect(int id);
        void ClearEffects();
        void AddExperience(int points);
        void AddLevels(int levels);
        void SetGameMode(int mode);
        bool SetFlySpeedLevel(int level);
        void SetOperator(bool op);
        void SetSpawnPoint(int x, int y, int z);
        std::set<std::string>& Tags() {
            return tags;
        }

        std::string StorageId() const;
        std::string NameId() const;
        // The player whose game runs this server. Their name changes with the account.
        bool OwnsWorld() const;
        nbt::Value SaveState() const;
        void LoadState(const nbt::Value& root);

    private:
        void Handle(uint32_t id, std::span<const uint8_t> body) override;

        void CompleteLogin();
        void SendResourcePacks();
        void SendStartGame();
        void SendWorldSetup();

        void LetGo();
        void StreamChunks();
        void SendChunk(ChunkEntry& entry, ChunkPos pos);
        proto::LevelChunkPacket ChunkPacket(ChunkPos pos) const;
        bool SealChunk(ChunkEntry& entry, ChunkPos pos);
        void PublishCenter(bool force);

        Server& server;

        // BuildPlatform from the client's DeviceOS; 0 is not a valid value, -1 means Unknown.
        int32_t buildPlatform = -1;
        std::array<uint8_t, 16> uuid{};
        proto::Skin skin;
        std::set<std::string> tags;

        double posX = 0.5, posY = 0, posZ = 0.5;
        float pitch = 0, yaw = 0;
        double reportedX = 0, reportedY = 0, reportedZ = 0;
        bool moved = false;
        uint64_t inputTick = 0;
        // The last input tick above zero. Old test clients send zero.
        uint64_t lastInputTick = 0;
        Clock::time_point teleportDeadline{};
        bool awaitingDimensionAck = false;
        Clock::time_point dimensionChangedAt;

        int openWindow = -1;
        proto::WindowType openType = proto::WindowType::Inventory;

        int32_t radius = 0;
        ChunkPos center{0, 0};
        bool centerSent = false;
        int streamRadius = 0;
        size_t streamCursor = 0;
        std::vector<ChunkPos> streamOffsets;
        double streamMotionX = 0, streamMotionZ = 0;
        bool spawnSent = false;
        std::unordered_set<ChunkPos, ChunkPosHash> sent;

        Clock::time_point lastActive = Clock::now();
        Clock::time_point lastHeartbeat = Clock::now();
        Clock::time_point stateSince = Clock::now();
    };
}
