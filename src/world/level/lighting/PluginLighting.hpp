#pragma once
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace perlin {
    struct PluginLightRule {
        std::string block;
        int emission = -1, opacity = -1;
        bool operator==(const PluginLightRule&) const = default;
    };
    // Caller serializes access. Sorted owners give stable per-field precedence.
    class PluginLighting {
    public:
        static constexpr size_t MaxRules = 256, MaxTotal = 4096;
        static bool Normalize(std::vector<PluginLightRule>& rules) {
            if (rules.size() > MaxRules)
                return false;
            std::set<std::string> seen;
            for (auto& r : rules) {
                if (r.block.empty() || r.block.size() > 160 || r.emission < -1 || r.emission > 15 ||
                    r.opacity < -1 || r.opacity > 15 || (r.emission < 0 && r.opacity < 0))
                    return false;
                if (r.block.find(':') == std::string::npos)
                    r.block = "minecraft:" + r.block;
                auto colon = r.block.find(':');
                if (!colon || colon + 1 == r.block.size() ||
                    r.block.find(':', colon + 1) != std::string::npos ||
                    r.block.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_./:-") !=
                        std::string::npos ||
                    r.block == "minecraft:air" || !seen.insert(r.block).second)
                    return false;
            }
            return true;
        }
        bool Replace(const std::string& owner, std::vector<PluginLightRule> rules, bool& changed) {
            changed = false;
            if (!Normalize(rules))
                return false;
            size_t total = rules.size();
            for (const auto& [key, layer] : layers)
                if (key != owner)
                    total += layer.size();
            if (total > MaxTotal)
                return false;
            auto it = layers.find(owner);
            if (it != layers.end() && it->second == rules)
                return true;
            if (rules.empty()) {
                if (it == layers.end())
                    return true;
                layers.erase(it);
            } else
                layers[owner] = std::move(rules);
            changed = Rebuild();
            return true;
        }
        bool SetFullbright(const std::string& owner, bool value) {
            bool was = Fullbright();
            if (value)
                fullbright.insert(owner);
            else
                fullbright.erase(owner);
            return was != Fullbright();
        }
        bool Drop(const std::string& owner) {
            bool changed = SetFullbright(owner, false);
            if (layers.erase(owner))
                changed = Rebuild() || changed;
            return changed;
        }
        bool Fullbright() const {
            return !fullbright.empty();
        }
        bool OwnFullbright(const std::string& owner) const {
            return fullbright.contains(owner);
        }
        std::vector<PluginLightRule> Rules(const std::string& owner) const {
            auto it = layers.find(owner);
            return it == layers.end() ? std::vector<PluginLightRule>{} : it->second;
        }
        void Apply(const std::string& block, int& emission, int& opacity) const {
            auto it = effective.find(block);
            if (it == effective.end())
                return;
            if (it->second.first >= 0)
                emission = it->second.first;
            if (it->second.second >= 0)
                opacity = it->second.second;
        }

    private:
        bool Rebuild() {
            std::map<std::string, std::pair<int, int>> next;
            for (const auto& [owner, rules] : layers)
                for (const auto& r : rules) {
                    auto& v = next.try_emplace(r.block, -1, -1).first->second;
                    if (v.first < 0)
                        v.first = r.emission;
                    if (v.second < 0)
                        v.second = r.opacity;
                }
            if (next == effective)
                return false;
            effective = std::move(next);
            return true;
        }
        std::map<std::string, std::vector<PluginLightRule>> layers;
        std::map<std::string, std::pair<int, int>> effective;
        std::set<std::string> fullbright;
    };
}
