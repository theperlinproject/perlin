#pragma once

#include "network/java/JavaMovement.hpp"
#include "network/java/JavaSlot.hpp"
#include <optional>

namespace perlin::java::v1122 {
    // Protocol 340, not protocol 47. Packet IDs checked against gx$2 in the
    // original 1.12.2 client; field layouts documented at wiki.vg/Protocol.
    enum class Clientbound : uint32_t {
        Explosion = 0x1c,
        UnloadChunk = 0x1d,
        KeepAlive = 0x1f,
        Chunk = 0x20,
        JoinGame = 0x23,
        RelativeMove = 0x26,
        MoveLook = 0x27,
        Look = 0x28,
        Abilities = 0x2c,
        PositionLook = 0x2f,
        Respawn = 0x35,
        Velocity = 0x3e,
        SpawnPosition = 0x46,
        PluginMessage = 0x18
    };
    enum class Serverbound : uint32_t {
        TeleportConfirm = 0x00,
        TabComplete = 0x01,
        Chat = 0x02,
        ClientStatus = 0x03,
        ClientSettings = 0x04,
        ConfirmTransaction = 0x05,
        EnchantItem = 0x06,
        ClickWindow = 0x07,
        CloseWindow = 0x08,
        PluginMessage = 0x09,
        UseEntity = 0x0a,
        KeepAlive = 0x0b,
        Ground = 0x0c,
        Position = 0x0d,
        PositionLook = 0x0e,
        Look = 0x0f,
        VehicleMove = 0x10,
        SteerBoat = 0x11,
        CraftRecipe = 0x12,
        Abilities = 0x13,
        Dig = 0x14,
        EntityAction = 0x15,
        SteerVehicle = 0x16,
        RecipeBookData = 0x17,
        ResourcePackStatus = 0x18,
        AdvancementTab = 0x19,
        HeldItem = 0x1a,
        CreativeSlot = 0x1b,
        UpdateSign = 0x1c,
        Animation = 0x1d,
        Spectate = 0x1e,
        BlockPlace = 0x1f,
        UseItem = 0x20
    };
    enum class Hand : uint32_t { Main = 0, Off = 1 };
    struct Packet {
        Serverbound id;
        Writer body;
    };
    inline Packet InteractEntity(uint32_t entity, Hand hand,
                                 const std::optional<std::array<float, 3>>& point = {}) {
        Packet packet{Serverbound::UseEntity, {}};
        packet.body.Var(entity);
        packet.body.Var(point ? 2 : 0);
        if (point)
            for (float c : *point)
                packet.body.F32(c);
        packet.body.Var(static_cast<uint32_t>(hand));
        return packet;
    }
    inline bool Complete(const Reader& in) {
        return in.ok && !in.Remaining();
    }

    struct JoinGame {
        int32_t entity = 0, dimension = 0;
        uint8_t mode = 0, difficulty = 0, maxPlayers = 0;
        std::string levelType;
        bool reducedDebug = false;
    };
    inline bool ReadJoinGame(Reader& in, JoinGame& out) {
        JoinGame next;
        next.entity = std::bit_cast<int32_t>(in.U32());
        next.mode = in.U8();
        next.dimension = std::bit_cast<int32_t>(in.U32());
        next.difficulty = in.U8();
        next.maxPlayers = in.U8();
        next.levelType = in.String(64);
        const auto reduced = in.U8();
        if (!Complete(in) || (next.mode & ~0x0bu) || next.difficulty > 3 || reduced > 1 ||
            Utf16Length(next.levelType) > 16)
            return false;
        next.reducedDebug = reduced != 0;
        out = std::move(next);
        return true;
    }
    struct Teleport {
        PositionLook pose;
        uint32_t id = 0;
    };
    inline bool ReadTeleport(Reader& in, const PositionLook& previous, Teleport& out) {
        Teleport next;
        for (auto& c : next.pose.position)
            c = in.F64();
        next.pose.yaw = in.F32();
        next.pose.pitch = in.F32();
        next.pose.relative = in.U8();
        next.id = in.Var();
        if (!Complete(in) || (next.pose.relative & ~31))
            return false;
        for (size_t i = 0; i < 3; ++i)
            if (next.pose.relative & (1u << i))
                next.pose.position[i] += previous.position[i];
        if (next.pose.relative & 8)
            next.pose.yaw += previous.yaw;
        if (next.pose.relative & 16)
            next.pose.pitch += previous.pitch;
        if (!ValidPositionLook(next.pose))
            return false;
        out = next;
        return true;
    }
    inline void ApplyTeleportVelocity(const Teleport& teleport, std::array<double, 3>& velocity) {
        for (size_t i = 0; i < velocity.size(); ++i)
            if (!(teleport.pose.relative & (1u << i)))
                velocity[i] = 0;
    }
    inline Packet PositionPacket(const PositionLook& p, bool ground, bool pos, bool look) {
        Packet packet{pos ? (look ? Serverbound::PositionLook : Serverbound::Position)
                          : (look ? Serverbound::Look : Serverbound::Ground),
                      {}};
        if (pos)
            for (double c : p.position)
                packet.body.F64(c);
        if (look) {
            packet.body.F32(p.yaw);
            packet.body.F32(p.pitch);
        }
        packet.body.U8(ground ? 1 : 0);
        return packet;
    }
    // NetHandlerPlayClient.handlePlayerPosLook: confirm first, then the exact
    // corrected position/rotation with onGround=false; do not update tick history.
    inline std::array<Packet, 2> TeleportReplies(const Teleport& t) {
        Packet confirm{Serverbound::TeleportConfirm, {}};
        confirm.body.Var(t.id);
        return {std::move(confirm), PositionPacket(t.pose, false, true, true)};
    }
    // EntityPlayerSP (bud), walking-player update. Unlike 1.8.9, increment the
    // counter BEFORE testing it and emit a ground-only packet only on a change.
    struct MovementEncoder {
        PositionLook last;
        int positionTicks = 0;
        bool previousGround = false;
        void Reset(const PositionLook& p = {}, bool ground = false) {
            last = p;
            positionTicks = 0;
            previousGround = ground;
        }
        std::optional<Packet> Encode(const PositionLook& p, bool ground) {
            const double x = p.position[0] - last.position[0], y = p.position[1] - last.position[1],
                         z = p.position[2] - last.position[2];
            ++positionTicks;
            const bool moved = x * x + y * y + z * z > 9.0e-4 || positionTicks >= 20;
            const bool looked = p.yaw - last.yaw != 0.f || p.pitch - last.pitch != 0.f;
            std::optional<Packet> packet;
            if (moved || looked || ground != previousGround)
                packet = PositionPacket(p, ground, moved, looked);
            if (moved) {
                last.position = p.position;
                positionTicks = 0;
            }
            if (looked) {
                last.yaw = p.yaw;
                last.pitch = p.pitch;
            }
            previousGround = ground;
            return packet;
        }
    };
    inline std::optional<Packet> KeepAliveReply(Reader& in) {
        const auto id = in.U64();
        if (!Complete(in))
            return std::nullopt;
        Packet packet{Serverbound::KeepAlive, {}};
        packet.body.U64(id);
        return packet;
    }
    struct VelocityUpdate {
        uint32_t entity = 0;
        std::array<double, 3> velocity{};
    };
    inline bool ReadVelocity(Reader& in, VelocityUpdate& out) {
        VelocityUpdate next;
        next.entity = in.Var();
        for (auto& c : next.velocity)
            c = WireVelocity(in.U16());
        if (!Complete(in))
            return false;
        out = next;
        return true;
    }
    inline bool ReadExplosion(Reader& in, std::array<float, 3>& center, float& radius,
                              std::vector<std::array<int8_t, 3>>& offsets, std::array<float, 3>& impulse) {
        std::array<float, 3> pos{}, motion{};
        for (auto& c : pos)
            c = in.F32();
        const float r = in.F32();
        const auto count = in.U32();
        if (!in.ok || in.Remaining() < 12 || count > (in.Remaining() - 12) / 3 || count > 1000000)
            return false;
        std::vector<std::array<int8_t, 3>> blocks(count);
        for (auto& block : blocks)
            for (auto& c : block)
                c = std::bit_cast<int8_t>(in.U8());
        for (auto& c : motion)
            c = in.F32();
        if (!Complete(in) || !std::isfinite(r) || r < 0 ||
            !std::ranges::all_of(
                pos,
                [](float n) {
                    return std::isfinite(n);
                }) ||
            !std::ranges::all_of(
                motion,
                [](float n) {
                    return std::isfinite(n);
                }))
            return false;
        center = pos;
        radius = r;
        offsets = std::move(blocks);
        impulse = motion;
        return true;
    }
    struct Abilities {
        uint8_t flags = 0;
        float flySpeed = .05f, walkSpeed = .1f;
    };
    inline bool ReadAbilities(Reader& in, Abilities& out) {
        Abilities next{in.U8(), in.F32(), in.F32()};
        if (!Complete(in) || (next.flags & ~15) || !std::isfinite(next.flySpeed) ||
            !std::isfinite(next.walkSpeed))
            return false;
        out = next;
        return true;
    }
    inline Packet HandPacket(Serverbound id, Hand hand) {
        Packet result{id, {}};
        result.body.Var(static_cast<uint32_t>(hand));
        return result;
    }
    inline Packet BlockPlace(int x, int y, int z, uint32_t face, Hand hand, float cursorX, float cursorY,
                             float cursorZ) {
        Packet p{Serverbound::BlockPlace, {}};
        p.body.Position(x, y, z);
        p.body.Var(face);
        p.body.Var(static_cast<uint32_t>(hand));
        p.body.F32(cursorX);
        p.body.F32(cursorY);
        p.body.F32(cursorZ);
        return p;
    }
    inline Packet VehiclePosition(const PositionLook& pose) {
        Packet packet{Serverbound::VehicleMove, {}};
        for (double value : pose.position)
            packet.body.F64(value);
        packet.body.F32(pose.yaw);
        packet.body.F32(pose.pitch);
        return packet;
    }
    inline Packet BoatPaddles(bool left, bool right) {
        Packet p{Serverbound::SteerBoat, {}};
        p.body.U8(left);
        p.body.U8(right);
        return p;
    }
    inline Packet RequestRecipe(uint8_t window, uint32_t recipe, bool all) {
        Packet p{Serverbound::CraftRecipe, {}};
        p.body.U8(window);
        p.body.Var(recipe);
        p.body.U8(all);
        return p;
    }
    inline Packet RecipeShown(uint32_t recipe) {
        Packet p{Serverbound::RecipeBookData, {}};
        p.body.Var(0);
        p.body.U32(recipe);
        return p;
    }
    inline Packet RecipeSettings(bool open, bool filter) {
        Packet p{Serverbound::RecipeBookData, {}};
        p.body.Var(1);
        p.body.U8(open);
        p.body.U8(filter);
        return p;
    }
    inline Packet SelectAdvancement(const std::optional<std::string>& tab) {
        Packet p{Serverbound::AdvancementTab, {}};
        p.body.Var(tab ? 0 : 1);
        if (tab)
            p.body.String(*tab);
        return p;
    }
    inline bool ForgeChannel(std::string_view channel) {
        return channel == "FML|HS" || channel == "FML" || channel == "FML|MP" || channel == "FORGE";
    }
    inline bool ReadPluginMessage(Reader& in, std::string& channel, Bytes& data) {
        auto name = in.String(80);
        if (!in.ok || name.empty() || Utf16Length(name) > 20 || in.Remaining() > 1048576)
            return false;
        auto payload = in.Raw(in.Remaining());
        channel = std::move(name);
        data.assign(payload.begin(), payload.end());
        return in.ok;
    }
    // Only implemented serverbound packet layouts are enabled. The registry
    // count is not a claim of implemented packet semantics.
    inline bool ValidateServerbound(uint32_t id, std::span<const uint8_t> body) {
        Reader in{body};
        switch (static_cast<Serverbound>(id)) {
        case Serverbound::TeleportConfirm:
            in.Var();
            break;
        case Serverbound::Chat:
            if (Utf16Length(in.String(1024)) > 256)
                return false;
            break;
        case Serverbound::ClientStatus:
            if (in.Var() > 1)
                return false;
            break;
        case Serverbound::ClientSettings:
            if (Utf16Length(in.String(64)) > 16)
                return false;
            in.U8();
            if (in.Var() > 2 || in.U8() > 1)
                return false;
            in.U8();
            if (in.Var() > 1)
                return false;
            break;
        case Serverbound::UseEntity: {
            in.Var();
            const auto action = in.Var();
            if (action > 2)
                return false;
            if (action == 2)
                for (int i = 0; i < 3; ++i)
                    if (!std::isfinite(in.F32()))
                        return false;
            if (action != 1 && in.Var() > 1)
                return false;
            break;
        }
        case Serverbound::Abilities:
            if ((in.U8() & ~15) || !std::isfinite(in.F32()) || !std::isfinite(in.F32()))
                return false;
            break;
        case Serverbound::Dig:
            if (in.Var() > 6)
                return false;
            in.U64();
            if (in.U8() > 5)
                return false;
            break;
        case Serverbound::EntityAction:
            in.Var();
            if (in.Var() > 8)
                return false;
            in.Var();
            break;
        case Serverbound::SteerVehicle:
            if (!std::isfinite(in.F32()) || !std::isfinite(in.F32()) || (in.U8() & ~3))
                return false;
            break;
        case Serverbound::SteerBoat:
            if (in.U8() > 1 || in.U8() > 1)
                return false;
            break;
        case Serverbound::CraftRecipe:
            in.U8();
            if (in.Var() > 0x7fffffffu || in.U8() > 1)
                return false;
            break;
        case Serverbound::RecipeBookData: {
            const auto action = in.Var();
            if (action == 0) {
                if (in.U32() > 0x7fffffffu)
                    return false;
            } else if (action == 1) {
                if (in.U8() > 1 || in.U8() > 1)
                    return false;
            } else
                return false;
            break;
        }
        case Serverbound::AdvancementTab: {
            const auto action = in.Var();
            if (action == 0) {
                if (in.String().empty())
                    return false;
            } else if (action != 1)
                return false;
            break;
        }
        case Serverbound::HeldItem:
            if (in.U16() > 8)
                return false;
            break;
        case Serverbound::CloseWindow:
            in.U8();
            break;
        case Serverbound::ConfirmTransaction:
            in.U8();
            in.U16();
            if (in.U8() > 1)
                return false;
            break;
        case Serverbound::EnchantItem:
            in.Raw(2);
            break;
        case Serverbound::ClickWindow: {
            in.Raw(6);
            if (in.Var() > 6)
                return false;
            Slot slot;
            if (!ReadSlot(in, slot))
                return false;
            break;
        }
        case Serverbound::CreativeSlot: {
            in.U16();
            Slot slot;
            if (!ReadSlot(in, slot))
                return false;
            break;
        }
        case Serverbound::TabComplete:
            in.String();
            if (in.U8() > 1)
                return false;
            if (const auto target = in.U8(); target > 1)
                return false;
            else if (target)
                in.U64();
            break;
        case Serverbound::ResourcePackStatus:
            if (in.Var() > 3)
                return false;
            break;
        case Serverbound::Spectate:
            in.Raw(16);
            break;
        case Serverbound::UpdateSign:
            in.U64();
            for (int i = 0; i < 4; ++i)
                if (Utf16Length(in.String(1536)) > 384)
                    return false;
            break;
        case Serverbound::KeepAlive:
            in.U64();
            break;
        case Serverbound::Ground:
        case Serverbound::Position:
        case Serverbound::PositionLook:
        case Serverbound::Look: {
            const auto type = static_cast<Serverbound>(id);
            if (type == Serverbound::Position || type == Serverbound::PositionLook)
                for (int i = 0; i < 3; ++i)
                    if (const auto value = in.F64(); !std::isfinite(value))
                        return false;
            if (type == Serverbound::Look || type == Serverbound::PositionLook)
                for (int i = 0; i < 2; ++i)
                    if (!std::isfinite(in.F32()))
                        return false;
            if (in.U8() > 1)
                return false;
            break;
        }
        case Serverbound::VehicleMove:
            for (int i = 0; i < 3; ++i)
                if (!std::isfinite(in.F64()))
                    return false;
            for (int i = 0; i < 2; ++i)
                if (!std::isfinite(in.F32()))
                    return false;
            break;
        case Serverbound::Animation:
        case Serverbound::UseItem:
            if (in.Var() > 1)
                return false;
            break;
        case Serverbound::BlockPlace:
            in.U64();
            if (in.Var() > 5 || in.Var() > 1)
                return false;
            for (int i = 0; i < 3; ++i) {
                const auto v = in.F32();
                if (!std::isfinite(v) || v < 0 || v > 1)
                    return false;
            }
            break;
        case Serverbound::PluginMessage: {
            std::string channel;
            Bytes data;
            if (!ReadPluginMessage(in, channel, data) || ForgeChannel(channel) || data.size() > 32767)
                return false;
            break;
        }
        default:
            return false;
        }
        return Complete(in);
    }
}
