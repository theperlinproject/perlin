#pragma once
#include "util/JsonValue.hpp"
#include <optional>

namespace perlin::java::v1122 {
    struct ForgeStatus {
        std::vector<std::pair<std::string, std::string>> mods;
    };
    inline std::optional<ForgeStatus> ReadForgeStatus(const json::Value& status) {
        const auto* info = status.Find("modinfo");
        if (!info || !info->IsObject())
            return std::nullopt;
        const auto* type = info->Find("type");
        if (!type || type->StringOr("") != "FML")
            return std::nullopt;
        ForgeStatus result;
        const auto* list = info->Find("modList");
        if (!list || !list->IsArray())
            return result;
        for (const auto& entry : list->array) {
            if (result.mods.size() == 4096)
                break;
            const auto* id = entry.Find("modid");
            const auto* version = entry.Find("version");
            if (id && id->IsString() && !id->string.empty() && id->string.size() <= 256 && version &&
                version->IsString() && version->string.size() <= 256)
                result.mods.emplace_back(id->string, version->string);
        }
        return result;
    }
}
