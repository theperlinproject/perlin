#include "client/systems/multiplayer/DduiState.hpp"
#include <charconv>
#include <cmath>

namespace perlin::ui {
    namespace {
        bool Newer(uint32_t a, uint32_t b) {
            return a != b && (a - b) < 0x80000000u;
        }
        template <class V> V* Locate(V& root, std::string_view path) {
            V* node = &root;
            while (!path.empty()) {
                // Native data stores can also contain literal keys such as layout[0].
                if (auto* exact = node->Find(path))
                    return exact;
                if (path.front() == '.') {
                    path.remove_prefix(1);
                    continue;
                }
                size_t end = 0;
                std::string_view key;
                if (path.front() == '[') {
                    end = path.find(']');
                    if (end == std::string_view::npos)
                        return nullptr;
                    key = path.substr(1, end - 1);
                    ++end;
                } else {
                    end = path.find_first_of(".[");
                    if (end == std::string_view::npos)
                        end = path.size();
                    key = path.substr(0, end);
                    // Prefer the longest existing literal segment at this level.
                    for (size_t k = path.size(); k-- > end;) {
                        if ((path[k] == '.' || path[k] == '[') && node->Find(path.substr(0, k))) {
                            key = path.substr(0, k);
                            end = k;
                            break;
                        }
                    }
                }
                if (key.empty())
                    return nullptr;
                if (node->IsArray()) {
                    size_t i = 0;
                    const auto r = std::from_chars(key.data(), key.data() + key.size(), i);
                    if (r.ec != std::errc{} || r.ptr != key.data() + key.size() || i >= node->array.size())
                        return nullptr;
                    node = &node->array[i];
                } else
                    node = node->Find(key);
                if (!node)
                    return nullptr;
                path.remove_prefix(end);
            }
            return node;
        }
        bool Scalar(const json::Value& v) {
            return v.IsBool() || v.IsString() || (v.IsNumber() && std::isfinite(v.number));
        }
        constexpr std::string_view kVariablePrefix = "minecraft.";
        constexpr std::string_view kObjectMarker = ".__is_object";
        // "minecraft.custom_form_data_3.layout[0].toggled" -> store and path.
        bool SplitVariable(std::string_view variable, std::string_view& store, std::string_view& path) {
            if (!variable.starts_with(kVariablePrefix))
                return false;
            variable.remove_prefix(kVariablePrefix.size());
            const size_t end = variable.find_first_of(".[");
            if (end == 0 || end == std::string_view::npos)
                return false;
            store = variable.substr(0, end);
            path = variable.substr(end);
            if (path.front() == '.')
                path.remove_prefix(1);
            return !path.empty();
        }
        // The leaf at path, creating objects on the way. A bracket index names a
        // decimal key, as the game's path parser reads it on an object.
        json::Value* Ensure(json::Value& root, std::string_view path) {
            json::Value* node = &root;
            while (!path.empty()) {
                if (path.front() == '.') {
                    path.remove_prefix(1);
                    continue;
                }
                std::string_view key;
                size_t end = 0;
                if (path.front() == '[') {
                    end = path.find(']');
                    if (end == std::string_view::npos || end == 1)
                        return nullptr;
                    key = path.substr(1, end - 1);
                    ++end;
                } else {
                    end = path.find_first_of(".[");
                    if (end == std::string_view::npos)
                        end = path.size();
                    key = path.substr(0, end);
                }
                if (!node->IsObject())
                    *node = json::Value::MakeObject();
                json::Value* next = node->Find(key);
                if (!next) {
                    if (node->object.size() >= 16384)
                        return nullptr;
                    next = &node->Set(key, json::Value{});
                }
                node = next;
                path.remove_prefix(end);
            }
            return node;
        }
        // The game names list entries with brackets: "layout.0.toggled" is "layout[0].toggled".
        std::string CanonicalPath(std::string_view path) {
            std::string out;
            size_t i = 0;
            while (i < path.size()) {
                size_t end = path.find_first_of(".[", i + 1);
                if (end == std::string_view::npos)
                    end = path.size();
                const auto segment = path.substr(i, end - i);
                if (segment.size() > 1 && segment.front() == '.' &&
                    segment.find_first_not_of("0123456789", 1) == std::string_view::npos) {
                    out += '[';
                    out += segment.substr(1);
                    out += ']';
                } else
                    out += segment;
                i = end;
            }
            return out;
        }
        // A rawtext field arrives as its JSON text; screens read the object.
        void ApplyRawText(json::Value& leaf) {
            if (!leaf.IsString())
                return;
            json::Value parsed;
            std::string error;
            if (json::Value::Parse(leaf.string, parsed, error) && parsed.IsObject())
                leaf = std::move(parsed);
        }
    }
    std::vector<DduiOption> ReadDduiOptions(const json::Value& items) {
        std::vector<DduiOption> out;
        auto add = [&](const json::Value& item) {
            const auto* label = item.Find("label");
            const auto* value = item.Find("value");
            const auto number = value && value->IsNumber() && std::isfinite(value->number)
                                    ? value->number
                                    : static_cast<double>(out.size());
            if (out.size() < 16384)
                out.push_back({label ? *label : item, number});
        };
        for (const auto& item : items.array)
            add(item);
        for (size_t i = 0; i < items.object.size(); ++i) {
            const auto* item = items.Find(std::to_string(i));
            add(item ? *item : items.object[i].second);
        }
        return out;
    }
    int DduiOptionIndex(const std::vector<double>& values, double selected) {
        for (size_t i = 0; i < values.size(); ++i)
            if (values[i] == selected)
                return static_cast<int>(i);
        return -1;
    }
    std::string DduiScreen::StoreName() const {
        const auto id = dataInstanceId.value_or(formId);
        if (screenId == "minecraft:custom_form")
            return "custom_form_data_" + std::to_string(id);
        if (screenId == "minecraft:message_box")
            return "message_box_data_" + std::to_string(id);
        return {};
    }
    bool DduiState::Change(std::string_view name, std::string_view property, uint32_t generation,
                           json::Value value) {
        const Key key{std::string(name), std::string(property)};
        auto it = properties.find(key);
        if (it != properties.end() && !Newer(generation, it->second.generation))
            return false;
        if (it == properties.end() && properties.size() >= 4096)
            return false;
        properties.insert_or_assign(key, Property{std::move(value), generation, {}, {}});
        ++revision;
        return true;
    }
    bool DduiState::Update(std::string_view name, std::string_view property, std::string_view path,
                           Version version, json::Value value) {
        auto it = properties.find({std::string(name), std::string(property)});
        if (it == properties.end() || it->second.generation != version.property || !Scalar(value))
            return false;
        auto& p = it->second;
        const auto seen = p.paths.find(path);
        if (seen != p.paths.end() && !Newer(version.path, seen->second))
            return false;
        auto* target = Locate(p.value, path);
        if (!target || (!target->IsNull() && target->type != value.type))
            return false;
        if (seen == p.paths.end() && p.paths.size() >= 16384)
            return false;
        *target = std::move(value);
        p.paths[std::string(path)] = version.path;
        ++revision;
        return true;
    }
    bool DduiState::Remove(std::string_view name, std::string_view property) {
        if (property.empty()) {
            const auto before = properties.size();
            std::erase_if(properties, [&](const auto& item) {
                return item.first.first == name;
            });
            if (before == properties.size())
                return false;
        } else if (!properties.erase({std::string(name), std::string(property)}))
            return false;
        ++revision;
        return true;
    }
    const json::Value* DduiState::Read(std::string_view name, std::string_view property) const {
        auto it = properties.find({std::string(name), std::string(property)});
        return it == properties.end() ? nullptr : &it->second.value;
    }
    std::optional<DduiState::Version> DduiState::Next(std::string_view name, std::string_view property,
                                                      std::string_view path) const {
        auto it = properties.find({std::string(name), std::string(property)});
        if (it == properties.end())
            return std::nullopt;
        const auto* target = Locate(it->second.value, path);
        if (!target || !Scalar(*target))
            return std::nullopt;
        auto count = it->second.paths.find(path);
        return Version{it->second.generation, count == it->second.paths.end() ? 1u : count->second + 1u};
    }
    bool DduiState::SetVariable(std::string_view variable, uint32_t count, json::Value value) {
        std::string_view store, path;
        if (!SplitVariable(variable, store, path) || !Scalar(value))
            return false;
        const Key key{std::string(store), std::string(kVariableProperty)};
        auto it = properties.find(key);
        if (it == properties.end()) {
            if (properties.size() >= 4096)
                return false;
            it = properties.emplace(key, Property{json::Value::MakeObject(), 0, {}, {}}).first;
        }
        auto& p = it->second;
        const auto seen = p.paths.find(path);
        if (seen != p.paths.end() && !Newer(count, seen->second))
            return false;
        if (seen == p.paths.end() && p.paths.size() >= 16384)
            return false;
        if (path.ends_with(kObjectMarker)) {
            const auto field = path.substr(0, path.size() - kObjectMarker.size());
            const bool object = value.IsBool() && value.boolean;
            p.rawText[std::string(field)] = object;
            if (object)
                if (auto* leaf = Locate(p.value, field))
                    ApplyRawText(*leaf);
        } else {
            auto* leaf = Ensure(p.value, path);
            if (!leaf)
                return false;
            *leaf = std::move(value);
            if (const auto raw = p.rawText.find(path); raw != p.rawText.end() && raw->second)
                ApplyRawText(*leaf);
        }
        p.paths[std::string(path)] = count;
        ++revision;
        return true;
    }
    bool DduiState::RemoveVariable(std::string_view variable) {
        std::string_view store, path;
        if (!SplitVariable(variable, store, path))
            return false;
        auto it = properties.find({std::string(store), std::string(kVariableProperty)});
        if (it == properties.end())
            return false;
        auto& p = it->second;
        p.paths.erase(std::string(path));
        if (path.ends_with(kObjectMarker)) {
            p.rawText.erase(std::string(path.substr(0, path.size() - kObjectMarker.size())));
        } else {
            const size_t split = path.find_last_of(".[");
            json::Value* parent =
                split == std::string_view::npos ? &p.value : Locate(p.value, path.substr(0, split));
            std::string_view key = split == std::string_view::npos ? path : path.substr(split + 1);
            if (!key.empty() && key.back() == ']')
                key.remove_suffix(1);
            if (!parent || !parent->Erase(key))
                return false;
        }
        if (p.paths.empty())
            properties.erase(it);
        ++revision;
        return true;
    }
    std::optional<uint32_t> DduiState::NextVariable(std::string_view store, std::string_view path) const {
        auto it = properties.find({std::string(store), std::string(kVariableProperty)});
        if (it == properties.end())
            return std::nullopt;
        const auto* target = Locate(it->second.value, path);
        if (!target || !Scalar(*target))
            return std::nullopt;
        const auto count = it->second.paths.find(CanonicalPath(path));
        return count == it->second.paths.end() ? 1u : count->second + 1u;
    }
    std::string DduiState::VariableName(std::string_view store, std::string_view path) {
        const std::string canonical = CanonicalPath(path);
        std::string name(kVariablePrefix);
        name += store;
        if (!canonical.empty() && canonical.front() != '[')
            name += '.';
        name += canonical;
        return name;
    }
    const json::Value* DduiState::At(const json::Value& root, std::string_view path) {
        return Locate(root, path);
    }
    void DduiState::Clear() {
        properties.clear();
        ++revision;
    }
}
