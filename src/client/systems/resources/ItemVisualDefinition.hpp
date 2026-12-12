#pragma once

#include "util/JsonValue.hpp"
#include "util/Strings.hpp"
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::itemvisual {
    inline std::string IconKey(const json::Value* icon, int depth = 0) {
        if (!icon || depth > 5)
            return {};
        if (icon->IsString())
            return icon->string;
        if (!icon->IsObject())
            return {};
        for (const char* key : {"textures", "default", "texture", "value", "path"}) {
            std::string result = IconKey(icon->Find(key), depth + 1);
            if (!result.empty())
                return result;
        }
        return {};
    }

    inline std::string BlockIcon(const json::Value* placer) {
        if (!placer)
            return {};
        const auto* block = placer->Find("block");
        if (!block)
            return {};
        std::string result;
        if (block->IsString())
            result = block->string;
        else if (block->IsObject()) {
            for (const char* key : {"name", "identifier"}) {
                const auto* value = block->Find(key);
                if (value && value->IsString() && !value->string.empty()) {
                    result = value->string;
                    break;
                }
            }
        }
        if (!result.empty() && !result.contains(':'))
            result = "minecraft:" + result;
        return result;
    }

    // The explicit component wins. Older servers sometimes only send a namespaced
    // item identifier and use a flattened namespace for their atlas key.
    inline std::vector<std::string> IconCandidates(std::string_view id, std::string_view explicitIcon) {
        std::vector<std::string> keys;
        auto add = [&](std::string candidate) {
            if (!candidate.empty() && std::find(keys.begin(), keys.end(), candidate) == keys.end())
                keys.push_back(std::move(candidate));
        };
        add(std::string(explicitIcon));
        if (!explicitIcon.empty() && explicitIcon.contains(':'))
            add(std::string(str::StripAnyNamespace(explicitIcon)));
        add(std::string(id));
        std::string flat(id);
        std::replace(flat.begin(), flat.end(), ':', '_');
        add(flat);
        std::replace(flat.begin(), flat.end(), '.', '_');
        add(std::move(flat));
        add(std::string(str::StripAnyNamespace(id)));
        return keys;
    }

    inline std::string FallbackBlock(std::string_view id, std::string_view placedBlock) {
        if (!placedBlock.empty())
            return std::string(placedBlock);
        // Swim's throwing TNT is a server item, not the vanilla TNT block. This
        // is only a visual fallback when its resource pack provides no usable icon.
        if (id == "swimcore.pvp:throwing_tnt")
            return "minecraft:tnt";
        return {};
    }
}
