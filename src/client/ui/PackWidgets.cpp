#include "client/ui/PackWidgets.hpp"

#include <algorithm>
#include <utility>

namespace perlin::ui {
    namespace {
        constexpr std::string_view prefix = "widget:";
        constexpr const char* toggleState = "#toggle_state";
        constexpr const char* defaultTextProperty = "#item_name";

        bool startsOn(const LNode& toggle) {
            const auto* state = toggle.bag.Find(toggleState);
            return state && state->IsBool() ? state->BoolOr() : toggle.Bool("toggle_default_state", false);
        }
    }

    bool PackWidgets::ownedByGame(const LNode& toggle, const UiData& data) {
        return toggle.src && std::ranges::any_of(toggle.src->bindings, [&](const json::Value& binding) {
                   const auto* name = binding.Find("binding_name");
                   const auto* target = binding.Find("binding_name_override");
                   if (!name || (target ? target : name)->StringOrEmpty() != toggleState) {
                       return false;
                   }
                   json::Value value;
                   return data.Global(std::string(name->StringOrEmpty()), value);
               });
    }

    std::string PackWidgets::command(const LNode& node) {
        const bool toggle = node.type == "toggle" && !node.Bool("radio_toggle_group", false);
        if (!node.enabled || (!toggle && node.type != "edit_box")) {
            return {};
        }
        return std::string(prefix) + node.instanceKey;
    }

    const LNode* PackWidgets::find(const LNode& screen, std::string_view command) {
        if (!command.starts_with(prefix)) {
            return nullptr;
        }
        command.remove_prefix(prefix.size());
        return findNodeIf(screen, [&](const LNode& node) {
            return node.instanceKey == command;
        });
    }

    bool PackWidgets::isOn(std::string_view command) const {
        const auto it = properties.find(command.substr(prefix.size()));
        if (it == properties.end()) {
            return false;
        }
        const auto state = it->second.find(toggleState);
        return state != it->second.end() && state->second.BoolOr();
    }

    void PackWidgets::turnOff(std::string_view command) {
        properties[std::string(command.substr(prefix.size()))].insert_or_assign(toggleState,
                                                                               json::Value(false));
    }

    bool PackWidgets::press(const LNode& screen, std::string_view command) {
        const LNode* widget = find(screen, command);
        if (!widget) {
            return false;
        }
        if (widget->type != "edit_box") {
            properties[widget->instanceKey].insert_or_assign(toggleState, json::Value(!startsOn(*widget)));
            return true;
        }
        const std::string text = widget->Str("text_control", "display_text");
        const LNode* linked = findNodeIf(*widget, [&](const LNode& node) {
            return node.type == "label" && node.id == text;
        });
        if (!linked) {
            return false;
        }
        const auto* bag = linked->src ? linked->src->props.Find("property_bag") : nullptr;
        const auto* field = bag ? bag->Find("#property_field") : nullptr;
        box = widget->instanceKey;
        label = linked->instanceKey;
        property = field ? field->StringOr(defaultTextProperty) : defaultTextProperty;
        limit = static_cast<size_t>(std::clamp(widget->Num("max_length", 256), 0.0, 4096.0));
        return true;
    }

    bool PackWidgets::stopEditing() {
        return !std::exchange(box, {}).empty();
    }

    void PackWidgets::applyEdit() {
        properties[label].insert_or_assign(property, json::Value(editedText()));
    }

    void PackWidgets::readText(const LNode& node, std::string& text, bool& focused) const {
        if (const auto it = typed.find(node.instanceKey); it != typed.end()) {
            text = it->second;
        }
        focused = node.instanceKey == box;
    }

    void PackWidgets::clear() {
        properties.clear();
        typed.clear();
        box.clear();
    }

    bool PackWidgets::bind(UiServices& services) const {
        if (services.controlOverrides) {
            return false;
        }
        services.controlOverrides = [this](std::string_view control) -> const Vars* {
            const auto it = properties.find(control);
            return it == properties.end() ? nullptr : &it->second;
        };
        return true;
    }
}
