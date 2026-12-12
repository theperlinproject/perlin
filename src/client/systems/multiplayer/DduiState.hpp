#pragma once
#include "util/JsonValue.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perlin::ui {
    // DDUI dropdowns use server-assigned values, not row indices.
    struct DduiOption {
        json::Value label;
        double value = 0;
    };
    std::vector<DduiOption> ReadDduiOptions(const json::Value& items);
    int DduiOptionIndex(const std::vector<double>& values, double selected);
    struct DduiScreen {
        std::string screenId;
        uint32_t formId = 0;
        std::optional<uint32_t> dataInstanceId;
        std::string StoreName() const;
    };
    // A data store property is versioned separately from each scalar path.
    // The caller serializes network and render-thread accesses.
    class DduiState {
    public:
        struct Version {
            uint32_t property = 0, path = 0;
        };
        bool Change(std::string_view name, std::string_view property, uint32_t generation, json::Value value);
        bool Update(std::string_view name, std::string_view property, std::string_view path, Version version,
                    json::Value value);
        bool Remove(std::string_view name, std::string_view property);
        const json::Value* Read(std::string_view name, std::string_view property) const;
        std::optional<Version> Next(std::string_view name, std::string_view property,
                                    std::string_view path) const;
        // Protocol 2259 and later send a store flattened: every leaf is a variable
        // named "minecraft.<store>.<path>" with its own update count, and a rawtext
        // text field is a JSON string beside a "<path>.__is_object" marker. The
        // leaves rebuild the tree under (store, kVariableProperty), so screens read
        // it the same way as a property sent whole.
        static constexpr std::string_view kVariableProperty = "modalForm";
        bool SetVariable(std::string_view variable, uint32_t count, json::Value value);
        bool RemoveVariable(std::string_view variable);
        // The update count to send with a write to this leaf, if it exists.
        std::optional<uint32_t> NextVariable(std::string_view store, std::string_view path) const;
        static std::string VariableName(std::string_view store, std::string_view path);
        uint64_t Revision() const {
            return revision;
        }
        void Clear();
        static const json::Value* At(const json::Value& root, std::string_view path);

    private:
        struct Property {
            json::Value value;
            uint32_t generation = 0;
            std::map<std::string, uint32_t, std::less<>> paths;
            std::map<std::string, bool, std::less<>> rawText;
        };
        using Key = std::pair<std::string, std::string>;
        std::map<Key, Property> properties;
        uint64_t revision = 0;
    };
}
