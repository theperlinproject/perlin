#pragma once
#include "jsonui/detail/JsonUi.hpp"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace perlin::ui {
    // A selector with one fixed factory entry hosts a whole alternative menu. Either its title comes
    // from the parent form factory, without a local #title_text binding, or it also binds that entry,
    // which is how packs make a menu that is only filled while it is visible.
    inline bool IsFormMenuSelector(const jsonui::engine::Node& panel) {
        if (panel.type != "collection_panel" || !panel.children.empty() || panel.factoryControls.size() != 1)
            return false;
        const auto* bag = panel.props.Find("property_bag");
        const auto* ids = bag ? bag->Find("#collection_length") : nullptr;
        if (!ids || ids->ArrayOrEmpty().size() != 1 ||
            ids->ArrayOrEmpty().front().StringOrEmpty() != panel.factoryControls.front().first)
            return false;
        bool titled = true, bound = false;
        for (const auto& b : panel.bindings) {
            const auto* written = b.Find("binding_name_override");
            bound |= written && written->StringOrEmpty() == "#collection_length";
            const auto* target = b.Find("target_property_name");
            if (!target || (target->StringOrEmpty() != "#visible" && target->StringOrEmpty() != "#enabled"))
                continue;
            const auto* source = b.Find("source_property_name");
            titled &= source && source->StringOrEmpty().contains("#title_text");
        }
        return titled || bound;
    }

    // Precompute which alternative form panels can stay unexpanded. A panel
    // referenced from another route is still a data source when invisible.
    inline void PrepareFormRoutes(jsonui::engine::Node& root) {
        using jsonui::engine::Node;
        for (auto& panel : root.children)
            panel->deferDisabledPanel = false;
        const auto walk = [](auto& self, const Node& n, auto& visit) -> void {
            visit(n);
            for (auto& c : n.children)
                self(self, *c, visit);
            if (n.gridTemplate)
                self(self, *n.gridTemplate, visit);
            for (auto& f : n.factoryControls)
                if (f.second)
                    self(self, *f.second, visit);
        };
        // Resolve siblings locally. A global reference from within the
        // panel itself does not require keeping it alive when disabled.
        const Node* owner = nullptr;
        std::unordered_map<std::string, const Node*> sources;
        bool dynamic = false;
        auto references = [&](const Node& n) {
            for (auto& b : n.bindings) {
                const auto* source = b.Find("source_control_name");
                if (!source || source->StringOrEmpty().empty())
                    continue;
                if (auto* sibling = b.Find("resolve_sibling_scope");
                    sibling && sibling->BoolOr(false) && &n != owner)
                    continue;
                const auto& name = source->StringOrEmpty();
                if (name.find_first_of("($#@/") != std::string::npos)
                    dynamic = true;
                auto [it, added] = sources.try_emplace(name, owner);
                if (!added && it->second != owner)
                    it->second = nullptr;
            }
        };
        references(root);
        for (auto& child : root.children) {
            owner = child.get();
            walk(walk, *child, references);
        }
        if (dynamic)
            return;
        // A deferred template has no inspectable descendants. Keep it live if a named
        // source might only be supplied by a control inside that template.
        std::unordered_set<std::string_view> unresolved;
        for (const auto& source : sources)
            unresolved.insert(source.first);
        if (!unresolved.empty()) {
            auto resolve = [&](const Node& n) {
                unresolved.erase(n.name);
            };
            walk(walk, root, resolve);
        }
        for (auto& panel : root.children) {
            const auto& p = panel->props;
            if (!p.Find("visible") || p.Find("visible")->BoolOr(true) || !p.Find("enabled") ||
                p.Find("enabled")->BoolOr(true) || panel->gridTemplate)
                continue;
            const bool selector = IsFormMenuSelector(*panel);
            if (!selector && !panel->factoryControls.empty())
                continue;
            bool title = selector, visibility = false, enabled = false, independent = true;
            for (auto& b : panel->bindings) {
                if (b.Find("source_control_name"))
                    independent = false;
                // The title is bound here, or read as the form factory hands it down.
                if (auto* name = b.Find("binding_name"))
                    title |= name->StringOrEmpty() == "#title_text";
                if (auto* source = b.Find("source_property_name"))
                    title |= source->StringOrEmpty().contains("#title_text");
                if (auto* target = b.Find("target_property_name")) {
                    visibility |= target->StringOrEmpty() == "#visible";
                    enabled |= target->StringOrEmpty() == "#enabled";
                }
            }
            if (!title || !visibility || !enabled || !independent)
                continue;
            auto check = [&](const Node& n) {
                const auto it = sources.find(n.name);
                if (it != sources.end() && it->second != panel.get())
                    independent = false;
            };
            for (auto& child : panel->children)
                walk(walk, *child, check);
            for (const auto& f : panel->factoryControls) {
                if (f.second)
                    walk(walk, *f.second, check);
                else if (!unresolved.empty())
                    independent = false;
            }
            panel->deferDisabledPanel = independent;
        }
        // A panel can hold a second level of selectors, one per kind of form. Every name that is
        // read was found outside their entries, which are not compiled yet.
        if (!unresolved.empty())
            return;
        const auto deferSelectors = [](const auto& self, Node& n) -> void {
            for (auto& child : n.children) {
                child->deferDisabledPanel |=
                    IsFormMenuSelector(*child) && !child->factoryControls.front().second;
                self(self, *child);
            }
        };
        for (auto& panel : root.children)
            deferSelectors(deferSelectors, *panel);
    }

    inline void WarmFormFactories(jsonui::engine::UiLibrary& library, jsonui::engine::Node& tree,
                                  jsonui::engine::BuildReport& report) {
        using jsonui::engine::Node;
        // The first form should not have to compile its factory on the render thread.
        const auto prepare = [&](const auto& self, Node& n) -> void {
            if (n.name == "server_form_factory" && n.type == "factory") {
                using jsonui::engine::FactoryControl;
                const auto action = std::ranges::find(n.factoryControls, "long_form", &FactoryControl::first);
                if (action != n.factoryControls.end() &&
                    !std::ranges::contains(n.factoryControls, "custom_form", &FactoryControl::first)) {
                    // A pack can replace the action menu while the server still sends vanilla settings.
                    auto fallback = std::make_shared<jsonui::engine::DeferredFactory>();
                    fallback->key = "custom_form@server_form.custom_form";
                    fallback->ns = "server_form";
                    fallback->parentPath = n.path;
                    fallback->vars = n.factoryVariables;
                    if (action->deferred)
                        fallback->depth = action->deferred->depth;
                    n.factoryControls.push_back({"custom_form", {}, std::move(fallback)});
                }
            }
            for (auto& f : n.factoryControls) {
                if (f.first != "long_form" && f.first != "custom_form")
                    continue;
                auto panel = f.second;
                if (!panel && f.deferred)
                    panel = CompileFactory(library, *f.deferred, report);
                if (panel && f.first == "long_form") {
                    PrepareFormRoutes(*panel);
                    // CubeCraft repeats the entire selector table on each route.
                    // Warm only the game picker on its owning panel. PrepareMenu
                    // visits this compiled template when it prepares the root.
                    for (auto& route : panel->children) {
                        const auto* bag = route->props.Find("property_bag");
                        const auto* ids = bag ? bag->Find("#if_true") : nullptr;
                        if (!ids || ids->ArrayOrEmpty().size() != 1 ||
                            ids->ArrayOrEmpty().front().StringOrEmpty() != "game_selector")
                            continue;
                        const auto entry = std::ranges::find(route->factoryControls, "game_selector",
                                                             &jsonui::engine::FactoryControl::first);
                        if (entry != route->factoryControls.end() && entry->deferred && !entry->second)
                            CompileFactory(library, *entry->deferred, report);
                        break;
                    }
                }
            }
            for (auto& child : n.children)
                self(self, *child);
        };
        prepare(prepare, tree);
    }
}
