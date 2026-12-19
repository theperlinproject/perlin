#pragma once

#include "util/JsonValue.hpp"

#include <cstdint>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace perlin::itemcooldown {
    enum class Type : uint8_t { Use, Attack };

    struct Definition {
        std::string category;
        Type type = Type::Use;
        int32_t durationTicks = 0;
    };

    inline std::string CategoryKey(std::string_view category) {
        if (category.contains(':'))
            return std::string(category);
        return "minecraft:" + std::string(category);
    }

    // These four items override Item::getCooldownCategory in the matched client.
    // Definition-shaped registry data can supply further categories.
    inline std::optional<Definition> BuiltinDefinition(std::string_view name) {
        if (name == "minecraft:ender_pearl")
            return Definition{"ender_pearl", Type::Use, 20};
        if (name == "minecraft:goat_horn")
            return Definition{"goat_horn"};
        if (name == "minecraft:ice_bomb")
            return Definition{"ice_bomb"};
        if (name == "minecraft:shield")
            return Definition{"shield"};
        return std::nullopt;
    }

    // Accept the documented item-definition shape when a server exposes it in
    // registry NBT. The protocol metadata leaves component payloads opaque.
    inline std::optional<Definition> ComponentDefinition(const json::Value* component) {
        if (!component || !component->IsObject())
            return std::nullopt;
        const json::Value* category = component->Find("category");
        if (!category || !category->IsString())
            return std::nullopt;
        Definition out{category->StringOrEmpty()};
        if (const json::Value* type = component->Find("type")) {
            if (!type->IsString())
                return std::nullopt;
            if (type->StringOrEmpty() == "attack")
                out.type = Type::Attack;
            else if (type->StringOrEmpty() != "use")
                return std::nullopt;
        }
        if (const json::Value* duration = component->Find("duration"); duration && duration->IsNumber()) {
            // The native getter multiplies its float seconds by20, then
            // truncates toward zero. Malformed/out-of-range values retain the
            // default rather than invoking an undefined C++ conversion.
            const float ticks = static_cast<float>(duration->NumberOr(0)) * 20.0f;
            if (std::isfinite(ticks) && static_cast<double>(ticks) >= std::numeric_limits<int32_t>::min() &&
                static_cast<double>(ticks) <= std::numeric_limits<int32_t>::max())
                out.durationTicks = static_cast<int32_t>(ticks);
        }
        return out;
    }

    class State {
    public:
        void Start(std::string_view category, int32_t ticks) {
            const std::string key = CategoryKey(category);
            remaining[key] = ticks;
            total[key] = std::max(ticks, 0);
        }

        int32_t Remaining(std::string_view category) const {
            const auto it = remaining.find(CategoryKey(category));
            return it == remaining.end() ? 0 : it->second;
        }

        float Progress(std::string_view category) const {
            const std::string key = CategoryKey(category);
            const auto left = remaining.find(key);
            const auto full = total.find(key);
            if (left == remaining.end() || full == total.end() || full->second <= 0 || left->second <= 0)
                return 0.0f;
            return std::clamp(static_cast<float>(left->second) / static_cast<float>(full->second), 0.0f,
                              1.0f);
        }

        bool Active(std::string_view category) const {
            return Remaining(category) > 0;
        }

        void Tick() {
            for (auto& [category, ticks] : remaining)
                if (ticks > 0)
                    --ticks;
        }

        void Clear() {
            remaining.clear();
            total.clear();
        }

    private:
        std::map<std::string, int32_t, std::less<>> remaining;
        std::map<std::string, int32_t, std::less<>> total;
    };
}
