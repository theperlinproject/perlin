#include "world/actor/interaction/Boats.hpp"
#include "world/actor/view/ActorPackets.hpp"

#include "network/session/Session.hpp"
#include "world/actor/access/Body.hpp"
#include "world/actor/access/Level.hpp"
#include "world/actor/component/Components.hpp"
#include "world/actor/mob/MobDef.hpp"
#include "world/actor/view/ActorLook.hpp"
#include "world/inventory/Inventory.hpp"
#include "world/level/block/Blocks.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace perlin::server::actor {
    namespace {
        using Key = proto::MetadataDictionaryEntryKey;
        using Type = proto::MetadataDictionaryEntryType;
        using Entry = proto::MetadataDictionaryEntry;

        template <class Packet> Session::Encoded encoded(const Packet& packet) {
            Session::Encoded out;
            out.id = Packet::kId;
            if (!net::EncodeChecked(packet, out.body)) {
                out.body.clear();
            }
            return out;
        }

        proto::Vec3F vector(const auto& from) {
            return {static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)};
        }

        // A Bedrock boat is 0.375 above its base in the packets.
        proto::Vec3F wirePosition(const entt::registry& world, entt::entity actor) {
            auto at = world.get<Position>(actor);
            if (world.all_of<Boat>(actor))
                at.y += 0.375;
            return vector(at);
        }

        Entry entry(Key key, Type type) {
            Entry out;
            out.key = key;
            out.type = type;
            out.legacyType = static_cast<uint8_t>(type);
            return out;
        }

        Entry longEntry(Key key, int64_t value) {
            auto out = entry(key, Type::Long);
            out.value.template emplace<4>().template emplace<8>(value);
            return out;
        }

        Entry intEntry(Key key, int32_t value) {
            auto out = entry(key, Type::Int);
            out.value.template emplace<4>().template emplace<3>(value);
            return out;
        }

        Entry floatEntry(Key key, float value) {
            auto out = entry(key, Type::Float);
            out.value.template emplace<4>().template emplace<4>(value);
            return out;
        }

        // The turns that clients can tell apart.
        uint8_t angle(float degrees) {
            return static_cast<uint8_t>(static_cast<int>(std::floor(degrees / 360.0f * 256.0f)) & 255);
        }

        std::vector<Entry> metadata(const entt::registry& world, entt::entity actor, const ActorLook& look) {
            std::vector<Entry> out;
            if (const auto* falling = world.try_get<FallingBlock>(actor)) {
                out.push_back(intEntry(Key::Variant, BlockRegistry::Instance().Hash(falling->block)));
            }
            if (const auto* fuse = world.try_get<Fuse>(actor); fuse && world.all_of<PrimedTnt>(actor)) {
                out.push_back(intEntry(Key::FuseLength, std::max(0, fuse->ticks)));
            }
            if (const auto* orb = world.try_get<ExperienceOrb>(actor)) {
                out.push_back(intEntry(Key::ExperienceValue, orb->value));
            }
            auto flags = entry(Key::Flags, Type::Long);
            flags.value.template emplace<1>(static_cast<int64_t>(look.flags));
            out.push_back(flags);
            out.push_back(floatEntry(Key::Scale, look.scale));
            out.push_back(floatEntry(Key::BoundingboxWidth, look.width));
            out.push_back(floatEntry(Key::BoundingboxHeight, look.height));
            if (look.potion) {
                out.push_back(intEntry(Key::PotionAuxValue, *look.potion));
            }
            if (look.variant) {
                out.push_back(intEntry(Key::Variant, *look.variant));
            }
            if (look.color) {
                auto color = entry(Key::Color, Type::Byte);
                color.value.template emplace<4>().template emplace<1>(static_cast<int8_t>(*look.color));
                out.push_back(color);
            }
            const bool creature = world.all_of<Creature>(actor);
            if (creature) {
                auto name = entry(Key::Nametag, Type::String);
                name.value.template emplace<4>().template emplace<5>(look.name);
                out.push_back(name);
            }
            if (look.beam) {
                auto target = entry(Key::BlockTarget, Type::Vec3I);
                target.value.template emplace<4>().template emplace<7>(
                    proto::Vec3I{look.beam->x, look.beam->y, look.beam->z});
                out.push_back(target);
            }
            if (creature || world.all_of<FishingHook>(actor)) {
                // Clients pose a mob on whom it is after: a skeleton draws its bow, a guardian aims.
                out.push_back(longEntry(Key::TargetEid, look.target));
            }
            if (look.owner || world.all_of<Tamed>(actor)) {
                out.push_back(longEntry(Key::OwnerEid, look.owner));
            }
            if (world.all_of<Boat>(actor)) {
                out.push_back(intEntry(Key::HurtTime, look.hurtTime));
                out.push_back(intEntry(Key::HurtDirection, look.hurtDirection));
                out.push_back(intEntry(Key::Health, look.integrity));
            }
            return out;
        }
    }

    bool ActorPackets::visible(entt::entity actor) const {
        return world->valid(actor) && !world->all_of<Hidden>(actor);
    }

    uint64_t ActorPackets::flags(entt::entity actor) const {
        namespace F = proto::FlagsMetadataFlags1;
        uint64_t out = F::HasCollision | F::Breathing | F::CanClimb | F::Walker;
        const auto set = [&](bool on, uint64_t flag) {
            if (on) {
                out |= flag;
            }
        };
        const auto* crystal = world->try_get<EndCrystal>(actor);
        set(!crystal && !world->any_of<Flies, Projectile, FishingHook, Dragon>(actor) &&
                !world->all_of<Swims, InWater>(actor),
            F::AffectedByGravity);
        set(world->all_of<Burning>(actor), F::Onfire);
        set(world->all_of<Baby>(actor), F::Baby);
        set(world->all_of<Target>(actor), F::Angry);
        set(world->all_of<Fuse>(actor), F::Ignited);
        set(world->all_of<Critical>(actor), F::Critical);
        set(crystal && crystal->showBase, F::Showbase);
        set(world->all_of<Sitting>(actor), F::Sitting);
        set(world->all_of<InLove>(actor), F::Inlove);
        set(world->all_of<Sheared>(actor), F::Sheared);
        set(world->all_of<Tamed>(actor), F::Tamed);
        set(world->all_of<CustomName>(actor), F::CanShowNametag);
        // Bedrock boats are stackable: players can stand on their hull.
        set(world->all_of<Boat>(actor), F::Stackable);
        return out;
    }

    ActorLook ActorPackets::look(entt::entity actor) const {
        ActorLook out;
        out.flags = flags(actor);
        const auto body = bodyOf(*world, actor);
        out.scale = body.scale;
        out.width = body.definitionWidth;
        out.height = body.definitionHeight;
        if (const auto* target = world->try_get<Target>(actor)) {
            out.target = static_cast<int64_t>(target->player);
        } else if (const auto* hook = world->try_get<FishingHook>(actor)) {
            out.target = static_cast<int64_t>(hook->hooked);
        }
        if (const auto* shooter = world->try_get<Shooter>(actor)) {
            out.owner = static_cast<int64_t>(shooter->id);
        } else if (const auto* tamed = world->try_get<Tamed>(actor)) {
            out.owner = static_cast<int64_t>(tamed->owner);
        }
        if (const auto* variant = world->try_get<Variant>(actor)) {
            out.variant = variant->value;
        }
        if (const auto* color = world->try_get<Color>(actor)) {
            out.color = color->value;
        }
        if (const auto* potion = world->try_get<Potion>(actor)) {
            out.potion = potion->meta;
        }
        if (world->all_of<EndCrystal>(actor)) {
            // A crystal without a beam points at its own block.
            const auto* beam = world->try_get<Beam>(actor);
            const auto& position = world->get<Position>(actor);
            const auto at = blockAt(position);
            out.beam = beam ? *beam : Beam{at.x, at.y, at.z};
        }
        if (const auto* name = world->try_get<CustomName>(actor)) {
            out.name = name->text;
        }
        if (const auto* boat = world->try_get<Boat>(actor)) {
            out.hurtTime = boat->hurtTime;
            out.hurtDirection = boat->hurtDirection;
            out.integrity = std::max(0, 40 - static_cast<int>(std::ceil(boat->damage)));
        }
        return out;
    }

    int16_t ActorPackets::held(entt::entity actor) const {
        const auto* item = world->try_get<HeldItem>(actor);
        return item ? item->networkId : int16_t{0};
    }

    void ActorPackets::notePose(entt::entity actor, Shown& shown) const {
        const auto& position = world->get<Position>(actor);
        shown.x = static_cast<float>(position.x);
        shown.y = static_cast<float>(position.y);
        shown.z = static_cast<float>(position.z);
        shown.onGround = world->all_of<OnGround>(actor);
        if (const auto* rotation = world->try_get<Rotation>(actor)) {
            shown.yaw = angle(rotation->yaw);
            shown.headYaw = angle(rotation->headYaw);
        }
    }

    bool ActorPackets::moved(entt::entity actor, const Shown& shown) const {
        constexpr float kVisible = 0.005f;
        Shown now;
        notePose(actor, now);
        return std::abs(now.x - shown.x) > kVisible || std::abs(now.y - shown.y) > kVisible ||
               std::abs(now.z - shown.z) > kVisible || now.yaw != shown.yaw || now.headYaw != shown.headYaw ||
               now.onGround != shown.onGround;
    }

    Shown ActorPackets::shownNow(entt::entity actor) const {
        Shown out;
        notePose(actor, out);
        if (world->all_of<Definition>(actor)) {
            out.look = look(actor);
            out.held = held(actor);
        }
        return out;
    }

    void ActorPackets::show(std::span<Session* const> players, entt::entity actor) const {
        const bool dropped = world->all_of<DroppedItem>(actor);
        const auto packet = dropped ? item(actor) : spawn(actor);
        const MobDef* def = dropped ? nullptr : world->get<Definition>(actor).def;
        for (Session* player : players) {
            if (def && def->wireId && player->contentClient) {
                player->SendModChannel("perlin:entity",
                                       std::to_string(world->get<ActorId>(actor).value) + " " + def->id);
            }
            player->SendEncoded(packet);
        }
        // The spawn does not say that the actor stands.
        if (!dropped && world->all_of<OnGround>(actor)) {
            const auto standing = move(actor);
            for (Session* player : players) {
                player->SendEncoded(standing);
            }
        }
        if (!dropped && held(actor)) {
            const auto hand = equipment(actor);
            for (Session* player : players) {
                player->SendEncoded(hand);
            }
        }
    }

    Session::Encoded ActorPackets::item(entt::entity actor) const {
        const auto& item = world->get<DroppedItem>(actor);
        proto::AddItemEntityPacket packet;
        packet.runtimeEntityId = world->get<ActorId>(actor).value;
        packet.entityIdSelf = static_cast<int64_t>(packet.runtimeEntityId);
        packet.item = ToWire(item.stack);
        // A world entity does not occupy an inventory stack-network-ID slot.
        packet.item.hasStackId = false;
        packet.item.stackId.reset();
        packet.isFromFishing = item.fromFishing;
        packet.position = vector(world->get<Position>(actor));
        packet.velocity = vector(world->get<Velocity>(actor));
        return encoded(packet);
    }

    Session::Encoded ActorPackets::spawn(entt::entity actor) const {
        const uint64_t id = world->get<ActorId>(actor).value;
        const MobDef& def = *world->get<Definition>(actor).def;
        const auto& rotation = world->get<Rotation>(actor);
        const auto& health = world->get<Health>(actor);
        proto::AddEntityPacket packet;
        packet.uniqueId = static_cast<int64_t>(id);
        if (const auto* boat = world->try_get<Boat>(actor); boat && boat->driver)
            packet.links.push_back(boatLink(id, boat->driver, true));
        packet.runtimeId = id;
        packet.entityType = def.wireId ? def.wireId : def.id;
        packet.position = wirePosition(*world, actor);
        packet.velocity = vector(world->get<Velocity>(actor));
        packet.pitch = rotation.pitch;
        packet.yaw = packet.bodyYaw = rotation.yaw;
        packet.headYaw = rotation.headYaw;
        proto::EntityAttributesEntry attribute;
        attribute.name = "minecraft:health";
        attribute.min = 0;
        attribute.value = health.current;
        attribute.max = health.max;
        packet.attributes.push_back(attribute);
        attribute.name = "minecraft:movement";
        attribute.value = def.speed;
        attribute.max = std::numeric_limits<float>::max();
        packet.attributes.push_back(attribute);
        packet.metadata = metadata(*world, actor, look(actor));
        return encoded(packet);
    }

    Session::Encoded ActorPackets::move(entt::entity actor) const {
        proto::MoveEntityPacket packet;
        packet.runtimeEntityId = world->get<ActorId>(actor).value;
        packet.flags = world->all_of<OnGround>(actor) ? 1 : 0;
        packet.position = wirePosition(*world, actor);
        if (const auto* rotation = world->try_get<Rotation>(actor)) {
            packet.rotation.pitch = angle(rotation->pitch);
            packet.rotation.yaw = angle(rotation->yaw);
            packet.rotation.headYaw = angle(rotation->headYaw);
        }
        return encoded(packet);
    }

    Session::Encoded ActorPackets::motion(entt::entity actor) const {
        proto::SetEntityMotionPacket packet;
        packet.runtimeEntityId = world->get<ActorId>(actor).value;
        packet.velocity = vector(world->get<Velocity>(actor));
        packet.tick = world->ctx().get<Level>().server.clock.tick;
        return encoded(packet);
    }

    Session::Encoded ActorPackets::data(entt::entity actor, const ActorLook& look) const {
        proto::SetEntityDataPacket packet;
        packet.runtimeEntityId = world->get<ActorId>(actor).value;
        packet.metadata = metadata(*world, actor, look);
        packet.tick = world->ctx().get<Level>().server.clock.tick;
        return encoded(packet);
    }

    Session::Encoded ActorPackets::health(entt::entity actor) const {
        const auto& health = world->get<Health>(actor);
        proto::UpdateAttributesPacket packet;
        packet.runtimeEntityId = world->get<ActorId>(actor).value;
        packet.tick = world->ctx().get<Level>().server.clock.tick;
        proto::PlayerAttributesEntry entry;
        entry.name = "minecraft:health";
        entry.max = entry.defaultMax = entry.default_ = health.max;
        entry.current = std::clamp(health.current, 0.0f, health.max);
        packet.attributes.push_back(entry);
        return encoded(packet);
    }

    Session::Encoded ActorPackets::equipment(entt::entity actor) const {
        ItemStack stack;
        stack.networkId = held(actor);
        stack.count = stack.networkId ? 1 : 0;
        proto::MobEquipmentPacket packet;
        packet.runtimeEntityId = world->get<ActorId>(actor).value;
        packet.item = ToWire(stack);
        packet.item.hasStackId = false;
        packet.item.stackId.reset();
        packet.slot = 0;
        packet.selectedSlot = 0;
        packet.windowId = proto::WindowID::Inventory;
        return encoded(packet);
    }
}
