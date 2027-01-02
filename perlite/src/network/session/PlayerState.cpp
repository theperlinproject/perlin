#include "network/session/GameplayRules.hpp"
#include "network/session/Session.hpp"
#include "server/Server.hpp"
#include "world/actor/interaction/Boats.hpp"
#include "server/player/component/Air.hpp"
#include "server/player/component/AttributesChanged.hpp"
#include "server/player/component/Dead.hpp"
#include "server/player/component/Effects.hpp"
#include "server/player/component/Experience.hpp"
#include "server/player/component/Food.hpp"
#include "server/player/component/Crawling.hpp"
#include "server/player/component/Gliding.hpp"
#include "server/player/component/ItemUse.hpp"
#include "server/player/component/OnFire.hpp"
#include "server/player/component/Permissions.hpp"
#include "server/player/component/RaisedShield.hpp"
#include "server/player/component/Sleeping.hpp"
#include "server/player/component/Swimming.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace perlin::server {
    void Session::SendAttributes() {
        proto::UpdateAttributesPacket p;
        p.runtimeEntityId = runtimeId;
        p.tick = server.clock.tick;
        const auto add = [&](const char* attribute, float min, float max, float current, float fallback) {
            proto::PlayerAttributesEntry a;
            a.name = attribute;
            a.min = a.defaultMin = min;
            a.max = a.defaultMax = max;
            a.current = current;
            a.default_ = fallback;
            p.attributes.push_back(std::move(a));
        };
        const float maxHealth = MaxHealth();
        add("minecraft:health", 0.0f, maxHealth, std::clamp(std::ceil(Health()), 0.0f, maxHealth), 20.0f);
        add("minecraft:player.hunger", 0.0f, 20.0f, static_cast<float>(Food()), 20.0f);
        add("minecraft:player.saturation", 0.0f, 20.0f, Saturation(), 5.0f);
        add("minecraft:player.exhaustion", 0.0f, 5.0f, std::min(Get<player::Food>().exhaustion, 5.0f), 0.0f);
        add("minecraft:player.level", 0.0f, 24791.0f, static_cast<float>(XpLevel()), 0.0f);
        add("minecraft:player.experience", 0.0f, 1.0f, std::clamp(XpProgress(), 0.0f, 1.0f), 0.0f);
        add("minecraft:absorption", 0.0f, 16.0f, std::min(Absorption(), 16.0f), 0.0f);
        const float speed = gameplay::MovementSpeed(Sprinting(), EffectLevel(player::effect::Speed),
                                                    EffectLevel(player::effect::Slowness));
        add("minecraft:movement", 0.0f, 3.4028235e38f, speed, 0.1f);
        Send(p);
    }

    void Session::SendAbilities() {
        namespace F = proto::FlagsAbilitySet;
        uint32_t enabled = 0;
        if (!Visitor() && !Spectator()) {
            if (GameMode() != player::GameMode::Adventure)
                enabled |= F::Build | F::Mine;
            enabled |= F::DoorsAndSwitches | F::OpenContainers | F::AttackPlayers | F::AttackMobs;
        }
        if (Creative())
            enabled |= F::InstantBuild | F::MayFly | F::Invulnerable;
        if (Spectator())
            enabled |= F::MayFly | F::Flying | F::Invulnerable | F::NoClip;
        if (Operator())
            enabled |= F::OperatorCommands;
        proto::UpdateAbilitiesPacket p;
        p.entityUniqueId = static_cast<int64_t>(runtimeId);
        p.permissionLevel = Operator()  ? proto::PermissionLevel::Operator
                            : Visitor() ? proto::PermissionLevel::Visitor
                                        : proto::PermissionLevel::Member;
        p.commandPermission =
            Operator() ? proto::CommandPermissionLevel::Operator : proto::CommandPermissionLevel::Normal;
        proto::AbilityLayers layer;
        layer.type = proto::AbilityLayersType::Base;
        layer.allowed = F::Count - 1;
        layer.enabled = enabled;
        const float speed = Spectator() ? static_cast<float>(FlySpeedLevel()) : 1.0f;
        layer.flySpeed = 0.05f * speed;
        layer.verticalFlySpeed = 1.0f * speed;
        layer.walkSpeed = 0.1f;
        p.abilities.push_back(layer);
        Send(p);
    }

    namespace {
        using Key = proto::MetadataDictionaryEntryKey;
        using Type = proto::MetadataDictionaryEntryType;

        proto::MetadataDictionaryEntry EntryOf(Key key, Type type) {
            proto::MetadataDictionaryEntry e;
            e.key = key;
            e.type = type;
            e.legacyType = static_cast<uint8_t>(type);
            return e;
        }
        proto::MetadataDictionaryEntry ShortEntry(Key key, int value) {
            auto e = EntryOf(key, Type::Short);
            e.value.template emplace<4>().template emplace<2>(static_cast<int16_t>(value));
            return e;
        }
    }

    void Session::ShowLook() {
        namespace F = proto::FlagsMetadataFlags1;
        const int air = Get<player::Air>().ticks;
        const auto* sleep = Find<player::Sleeping>();
        uint64_t flags = F::HasCollision | F::AffectedByGravity | F::CanClimb | F::Walker;
        if (air >= player::Air::kFull || EffectLevel(player::effect::WaterBreathing) > 0)
            flags |= F::Breathing;
        if (Is<player::OnFire>() && EffectLevel(player::effect::FireResistance) == 0)
            flags |= F::Onfire;
        if (Sneaking())
            flags |= F::Sneaking;
        if (Is<player::RaisedShield>() || Is<player::ItemUse>())
            flags |= F::Action;
        if (Sprinting())
            flags |= F::Sprinting;
        if (Is<player::Swimming>())
            flags |= F::Swimming;
        if (Is<player::Gliding>())
            flags |= F::Gliding;
        proto::SetEntityDataPacket p;
        p.runtimeEntityId = runtimeId;
        p.tick = inputTick;
        auto& meta = p.metadata;
        meta.push_back(EntryOf(Key::Flags, Type::Long));
        meta.back().value.template emplace<1>(static_cast<int64_t>(flags));
        meta.push_back(ShortEntry(Key::Air, std::clamp(air, -20, player::Air::kFull)));
        meta.push_back(ShortEntry(Key::MaxAirdataMaxAir, player::Air::kFull));
        meta.push_back(EntryOf(Key::FlagsExtended, Type::Long));
        meta.back().value.template emplace<2>(
            static_cast<int64_t>((sleep ? proto::FlagsMetadataFlags2::Sleeping : 0ull) |
                                 (Is<player::Crawling>() ? proto::FlagsMetadataFlags2::Crawling : 0ull)));
        meta.push_back(EntryOf(Key::PlayerFlags, Type::Byte));
        meta.back().value.template emplace<4>().template emplace<1>(static_cast<int8_t>(sleep ? 2 : 0));
        meta.push_back(EntryOf(Key::PlayerBedPosition, Type::Vec3I));
        meta.back().value.template emplace<4>().template emplace<7>(
            sleep ? proto::Vec3I{sleep->bed.x, sleep->bed.y, sleep->bed.z} : proto::Vec3I{});
        const auto seat = actor::driverSeatOffset(server.actors.In(dimension).World(), Id());
        meta.push_back(EntryOf(Key::RiderSeatPosition, Type::Vec3F));
        meta.back().value.template emplace<4>().template emplace<9>(
            proto::Vec3F{seat[0], seat[1], seat[2]});
        // Bedrock locks a boat rider to the seat: the view turns 90 degrees either side of the bow.
        const bool driving = seat[0] != 0.0f || seat[1] != 0.0f || seat[2] != 0.0f;
        meta.push_back(EntryOf(Key::RiderRotationLocked, Type::Byte));
        meta.back().value.template emplace<4>().template emplace<1>(static_cast<int8_t>(driving ? 1 : 0));
        if (driving) {
            meta.push_back(EntryOf(Key::RiderMaxRotation, Type::Float));
            meta.back().value.template emplace<4>().template emplace<4>(90.0f);
            meta.push_back(EntryOf(Key::RiderMinRotation, Type::Byte));
            meta.back().value.template emplace<4>().template emplace<1>(static_cast<int8_t>(1));
            meta.push_back(EntryOf(Key::RiderSeatRotationOffset, Type::Float));
            meta.back().value.template emplace<4>().template emplace<4>(-90.0f);
        }
        for (Session* s : server.players.In(dimension))
            s->Send(p);
    }

    void Session::SendCommands() {
        proto::AvailableCommandsPacket commands;
        FillAvailableCommands(commands, server.commands.All(), Operator());
        Send(commands);
    }

    bool Session::Damage(float amount, DamageCause cause, double fromX, double fromZ,
                         const std::string& source, Session* attacker, float knockback, bool piercesShield) {
        return server.damage.Deal(*this, amount, cause, fromX, fromZ,
                                  {source, attacker, knockback, piercesShield});
    }

    void Session::Kill() {
        server.damage.Deal(*this, std::numeric_limits<float>::max() / 4.0f, DamageCause::Kill, posX, posZ);
    }

    void Session::SetHealth(float value) {
        server.damage.SetHealth(*this, value);
    }

    void Session::DamageHeld(int amount) {
        server.equipment.DamageHeld(*this, amount);
    }

    void Session::AddEffect(int id, int amplifier, int ticks, bool particles, bool ambient) {
        server.effects.Add(*this, id, amplifier, ticks, particles, ambient);
    }

    bool Session::RemoveEffect(int id) {
        return server.effects.Remove(*this, id);
    }

    void Session::ClearEffects() {
        server.effects.Clear(*this);
    }

    void Session::AddExperience(int points) {
        if (points <= 0 || Dead())
            return;
        auto& xp = Get<player::Experience>();
        const int before = xp.level;
        xp.total += points;
        xp.progress += static_cast<float>(points) / static_cast<float>(xp.ToNext());
        while (xp.progress >= 1.0f) {
            const float left = (xp.progress - 1.0f) * static_cast<float>(xp.ToNext());
            xp.level++;
            xp.progress = left / static_cast<float>(xp.ToNext());
        }
        if (xp.level > before && xp.level % 5 == 0)
            PlaySound("LevelUp", posX, posY, posZ);
        Put<player::AttributesChanged>();
    }

    void Session::AddLevels(int levels) {
        auto& xp = Get<player::Experience>();
        xp.level = std::clamp(xp.level + levels, 0, 24791);
        if (xp.level == 0 && levels < 0)
            xp.progress = 0;
        if (levels > 0 && xp.level % 5 == 0)
            PlaySound("LevelUp", posX, posY, posZ);
        Put<player::AttributesChanged>();
    }

    bool Session::SetFlySpeedLevel(int level) {
        if (!Spectator() || (level != 1 && level != 2 && level != 5 && level != 10 && level != 20))
            return false;
        Get<player::GameMode>().flySpeed = level;
        if (state == State::InGame)
            SendAbilities();
        return true;
    }

    void Session::SetGameMode(int id) {
        using Mode = player::GameMode;
        if (id != Mode::Survival && id != Mode::Creative && id != Mode::Adventure && id != Mode::Spectator)
            return;
        auto& mode = Get<Mode>();
        const int before = std::exchange(mode.id, id);
        if (id == Mode::Spectator && before != Mode::Spectator)
            mode.flySpeed = 1;
        SetSprinting(Sprinting());
        LetGo();
        StopFalling();
        if (state != State::InGame)
            return;
        if (before != id)
            server.events.GameModeChange(*this, before, id);
        proto::SetPlayerGameTypePacket p;
        p.gamemode = static_cast<proto::GameMode>(id);
        Send(p);
        SendAbilities();
    }

    void Session::SetOperator(bool op) {
        auto& permissions = Get<player::Permissions>();
        if (permissions.isOperator == op)
            return;
        permissions.isOperator = op;
        if (op)
            permissions.isVisitor = false;
        if (state != State::InGame)
            return;
        SendAbilities();
        SendCommands();
    }
}
