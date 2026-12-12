#include "client/features/mods/ModViews.hpp"

namespace perlin::mods {
    namespace {
        template <class Stack> abi::Item CopyItem(const Stack& stack, int damage) {
            abi::Item item;
            if (stack.Empty())
                return item;
            item.name = stack.name;
            item.count = stack.count;
            item.aux = stack.aux;
            item.damage = damage;
            item.enchanted = stack.enchanted;
            item.customName = stack.customName;
            for (const auto& [id, level] : stack.enchants)
                item.enchants.emplace_back(id, level);
            item.lore = stack.lore;
            return item;
        }
    }

    abi::Item ToItem(const session::ItemStackInfo& stack) {
        return CopyItem(stack, stack.damage);
    }

    abi::Item ToItem(const ui::HudItem& stack) {
        return CopyItem(stack, stack.maxDamage > 0 ? stack.aux : 0);
    }

    abi::Entity EntitySummary(const entity::Entity& e) {
        abi::Entity out;
        out.runtimeId = e.runtimeId;
        out.uniqueId = e.uniqueId;
        out.type = e.type;
        out.name = e.name;
        out.nameTag = e.nameTag;
        out.uuid = e.uuid;
        out.x = e.pos.x;
        out.y = e.pos.y;
        out.z = e.pos.z;
        out.yaw = e.yaw;
        out.pitch = e.pitch;
        out.headYaw = e.headYaw;
        out.health = e.health;
        out.scale = e.scale;
        out.onGround = e.onGround;
        out.isPlayer = e.isPlayer;
        out.isItem = e.isItem;
        out.isSelf = e.isSelf;
        out.flags = abi::EntityFlags::from_bits(e.flags);
        out.itemName = e.itemName;
        out.itemCount = e.itemCount;
        out.mainHand = e.mainHand;
        out.offHand = e.offHand;
        for (int i = 0; i < 4; i++)
            out.armor[static_cast<size_t>(i)] = e.armor[i];
        out.vehicleUid = e.vehicleUid;
        out.ownerUid = e.ownerUid;
        out.targetUid = e.targetUid;
        return out;
    }

    abi::Entity EntityDetails(const entity::Entity& e) {
        abi::Entity out = EntitySummary(e);
        out.variant = e.variant;
        out.markVariant = e.markVariant;
        out.color = e.color;
        out.dying = e.dying;
        const auto health = e.attributes.find("minecraft:health");
        out.maxHealth = health != e.attributes.end() ? health->second.max : -1.0f;
        for (const auto& [name, a] : e.attributes)
            out.attributes.push_back({name, a.min, a.value, a.max});
        for (const auto& [key, value] : e.props)
            out.properties.emplace_back(key, value);
        for (const auto& [key, text] : e.propText)
            out.propertyText.emplace_back(key, text);
        return out;
    }
}
