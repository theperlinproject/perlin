#include "client/ui/UiReference.hpp"
#include <deque>
#include <optional>
#include "client/ui/JsonUi.hpp"
#include "client/ui/UiExpr.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
namespace perlin::ui {
    using reference::SplitName;
    namespace {
        bool IsNameChar(char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
        }

        std::string Literal(const json::Value& v, bool expression) {
            switch (v.type) {
            case json::Value::Type::Bool:
                return v.boolean ? "true" : "false";
            case json::Value::Type::Number:
                return v.Dump();

            case json::Value::Type::String:
                return expression && !(v.string.size() > 1 && v.string[0] == '#') ? "'" + v.string + "'"
                                                                                  : v.string;
            case json::Value::Type::Null:
                return expression ? "null" : "";
            default:
                return v.Dump();
            }
        }

        struct VarScope {
            const Vars& local;
            const Vars* globals = nullptr;
            const json::Value* Find(const std::string& name) const {
                if (auto it = local.find(name); it != local.end())
                    return &it->second;
                if (globals)
                    if (auto it = globals->find(name); it != globals->end())
                        return &it->second;
                return nullptr;
            }
        };

        json::Value SubstituteImpl(const json::Value& value, const VarScope& vars,
                                   std::unordered_set<std::string>* unresolved, int depth) {
            if (depth > 16)
                return value;
            switch (value.type) {
            case json::Value::Type::String: {
                const std::string& s = value.string;
                if (!s.contains('$'))
                    return value;
                if (s.size() > 1 && s[0] == '$' && std::all_of(s.begin() + 1, s.end(), [](char c) {
                        return IsNameChar(c);
                    })) {
                    const json::Value* found = vars.Find(s);
                    if (!found) {
                        if (unresolved)
                            unresolved->insert(s);
                        return value;
                    }
                    return SubstituteImpl(*found, vars, unresolved, depth + 1);
                }
                const bool expression = IsExpression(s);
                std::string out;
                for (size_t i = 0; i < s.size();) {
                    if (s[i] != '$') {
                        out += s[i++];
                        continue;
                    }
                    size_t j = i + 1;
                    while (j < s.size() && IsNameChar(s[j]))
                        j++;
                    const std::string name = s.substr(i, j - i);
                    const json::Value* found = name.size() > 1 ? vars.Find(name) : nullptr;
                    if (found) {
                        out += Literal(SubstituteImpl(*found, vars, unresolved, depth + 1), expression);
                    } else {
                        if (unresolved && name.size() > 1)
                            unresolved->insert(name);
                        out += name;
                    }
                    i = j;
                }
                return json::Value(out);
            }
            case json::Value::Type::Array: {
                json::Value out = json::Value::MakeArray();
                out.array.reserve(value.array.size());
                for (const json::Value& v : value.array)
                    out.array.push_back(SubstituteImpl(v, vars, unresolved, depth));
                return out;
            }
            case json::Value::Type::Object: {
                json::Value out = json::Value::MakeObject();
                for (const auto& member : value.object) {
                    if (!member.first.empty() && member.first[0] == '$') {
                        out.object.emplace_back(member.first, member.second);
                        continue;
                    }
                    out.object.emplace_back(member.first,
                                            SubstituteImpl(member.second, vars, unresolved, depth));
                }
                return out;
            }
            default:
                return value;
            }
        }
    }

    json::Value Substitute(const json::Value& value, const Vars& vars,
                           std::unordered_set<std::string>* unresolved) {
        return SubstituteImpl(value, VarScope{vars}, unresolved, 0);
    }

    namespace {
        struct Layer {
            const json::Value* json;
            std::string ns;
        };

        struct ChildEntry {
            std::string key;
            const json::Value* value;
            std::string ns;
        };

        class Builder {
        public:
            Builder(UiLibrary& library, BuildReport& report, const Vars& globals, bool deferFactories = false)
                : library(library), report(report), globals(globals), deferFactories(deferFactories) {}

            std::unique_ptr<Node>
            Build(const std::string& key, const json::Value& overrides, const std::string& ns,
                  const Vars& parentVars, const std::string& parentPath, int depth,
                  const std::vector<std::pair<std::string, const json::Value*>>* pending = nullptr) {
                if (depth > 64)
                    return nullptr;
                // A control key may be a variable containing both the instance
                // name and its inheritance reference (e.g. $button_control_name).
                // Resolve it before splitting; renaming an empty panel later
                // loses the entire referenced control and its input bindings.
                std::string resolvedKey = key;
                if (key.contains('$')) {
                    const auto value = Sub(json::Value(key), parentVars, &report.unresolvedVariables);
                    if (value.IsString() && !value.string.empty())
                        resolvedKey = value.string;
                }
                std::string ref;
                std::string name = SplitName(resolvedKey, &ref);
                if (!ref.empty() && ref.contains('$')) {
                    const json::Value resolved =
                        Sub(json::Value(ref), parentVars, &report.unresolvedVariables);
                    ref = resolved.StringOr("");
                }
                if (!ref.empty() && ref[0] == '@')
                    ref.erase(0, 1);

                std::vector<Layer> layers;
                if (!ref.empty())
                    ResolveChain(ref, ns, layers, 0);
                layers.push_back({&overrides, ns});

                std::unordered_map<std::string, std::vector<std::pair<std::string, const json::Value*>>>
                    childPatches;
                const auto routePatch = [&](const std::string& rel, const json::Value* patch) {
                    const size_t slash = rel.find('/');
                    if (slash == std::string::npos) {
                        layers.push_back({patch, ns});
                        return;
                    }
                    childPatches[rel.substr(0, slash)].emplace_back(rel.substr(slash + 1), patch);
                };
                if (pending)
                    for (const auto& entry : *pending)
                        routePatch(entry.first, entry.second);

                std::string defName = name;
                std::string defNs = ns;
                if (!ref.empty()) {
                    const size_t dot = ref.rfind('.');
                    defName = dot == std::string::npos ? ref : ref.substr(dot + 1);
                    if (dot != std::string::npos)
                        defNs = ref.substr(0, dot);
                }
                const auto applyNested = [&](const std::string& lookupNs) {
                    const auto* nested = library.Nested(lookupNs);
                    if (!nested)
                        return;
                    const auto found = nested->find(defName);
                    if (found == nested->end())
                        return;
                    for (const auto& entry : found->second) {

                        const size_t slash = entry.first.find('/');
                        if (slash == std::string::npos)
                            childPatches[entry.first].emplace_back(std::string(), entry.second);
                        else
                            childPatches[entry.first.substr(0, slash)].emplace_back(
                                entry.first.substr(slash + 1), entry.second);
                    }
                };
                applyNested(ns);
                if (defNs != ns)
                    applyNested(defNs);

                std::optional<Vars> ownVars;
                auto writable = [&]() -> Vars& {
                    if (!ownVars)
                        ownVars.emplace(parentVars);
                    return *ownVars;
                };
                std::unordered_set<std::string> chainDefaults;
                std::vector<json::Value> runtimeConditions;
                for (const Layer& layer : layers) {
                    if (!layer.json->IsObject())
                        continue;
                    for (const auto& member : layer.json->object) {
                        if (member.first.empty() || member.first[0] != '$')
                            continue;
                        AssignVariable(writable(), member.first, member.second, &chainDefaults);
                    }
                    if (const json::Value* conditional = layer.json->Find("variables")) {
                        if (!conditional->IsArray())
                            continue;
                        for (const json::Value& entry : conditional->array) {
                            if (!entry.IsObject())
                                continue;
                            bool apply = true;
                            if (const json::Value* requiresJson = entry.Find("requires")) {
                                json::Value condition = Sub(*requiresJson, ownVars ? *ownVars : parentVars,
                                                            &report.unresolvedVariables);
                                if (condition.IsString() && UsesBindings(condition.string)) {
                                    // The native factory supplies these variables only when it creates
                                    // an instance. Preserve the conditional instead of folding nulls.
                                    json::Value deferred = json::Value::MakeObject();
                                    deferred.Set("requires", condition);
                                    for (const auto& [key, value] : entry.object)
                                        if (key.starts_with('$'))
                                            deferred.Set(
                                                key, Sub(value, ownVars ? *ownVars : parentVars, nullptr));
                                    runtimeConditions.push_back(std::move(deferred));
                                    continue;
                                }
                                if (condition.IsString() && IsExpression(condition.string)) {
                                    ExprEnv env;
                                    json::Value result;
                                    apply = EvalExpression(condition.string, env, result) && Truthy(result);
                                } else {
                                    apply = Truthy(condition);
                                }
                            }
                            if (!apply)
                                continue;
                            for (const auto& member : entry.object)
                                if (!member.first.empty() && member.first[0] == '$')
                                    AssignVariable(writable(), member.first, member.second, &chainDefaults);
                        }
                    }
                }
                const Vars& vars = ownVars ? *ownVars : parentVars;

                std::vector<std::pair<const std::string*, const json::Value*>> propRefs;
                std::vector<const json::Value*> bindingList;
                std::vector<ChildEntry> childList;
                std::deque<json::Value> substitutedLists;
                for (const Layer& layer : layers) {
                    if (!layer.json->IsObject())
                        continue;
                    for (const auto& member : layer.json->object) {
                        const std::string& k = member.first;
                        if (k.empty() || k[0] == '$' || k == "variables" || k == "modifications" ||
                            k == "namespace")
                            continue;
                        if (k == "controls") {

                            childList.clear();

                            if (member.second.IsString() && !member.second.string.empty() &&
                                member.second.string[0] == '$')
                                MergeChildren(childList,
                                              substitutedLists.emplace_back(
                                                  Sub(member.second, vars, &report.unresolvedVariables)),
                                              layer.ns);
                            else
                                MergeChildren(childList, member.second, layer.ns);
                        } else if (k == "bindings") {
                            // Like controls, bindings is a whole-property override.
                            // An explicit empty list removes inherited bindings.
                            bindingList.clear();
                            const json::Value* list = &member.second;
                            if (list->IsString() && !list->string.empty() && list->string[0] == '$')
                                list = &substitutedLists.emplace_back(
                                    Sub(member.second, vars, &report.unresolvedVariables));
                            if (list->IsArray())
                                for (const json::Value& b : list->array)
                                    bindingList.push_back(&b);
                        } else {
                            auto existing = std::ranges::find_if(propRefs, [&](const auto& p) {
                                return *p.first == k;
                            });
                            if (existing != propRefs.end())
                                existing->second = &member.second;
                            else
                                propRefs.emplace_back(&k, &member.second);
                        }
                    }
                }

                if (name.size() > 1 && name[0] == '$') {
                    const json::Value resolved =
                        Sub(json::Value(name), ownVars ? *ownVars : parentVars, nullptr);
                    if (resolved.IsString() && !resolved.string.empty() && !resolved.string.contains('$'))
                        name = resolved.string;
                }
                auto node = std::make_unique<Node>();
                node->name = name;
                node->path = parentPath.empty() ? name : parentPath + "/" + name;
                node->ns = ns;
                node->conditionalVariables = std::move(runtimeConditions);
                report.nodes++;

                json::Value substituted = json::Value::MakeObject();
                substituted.object.reserve(propRefs.size());
                for (const auto& [k, v] : propRefs)
                    substituted.object.emplace_back(*k, Sub(*v, vars, &report.unresolvedVariables));
                if (const json::Value* ignored = substituted.Find("ignored")) {
                    json::Value value = *ignored;
                    if (value.IsString() && IsExpression(value.string) && !UsesBindings(value.string)) {
                        ExprEnv env;
                        json::Value result;
                        if (EvalExpression(value.string, env, result))
                            value = result;
                    }
                    if (value.IsBool() || value.IsNumber() ||
                        (value.IsString() && !IsExpression(value.string) && !value.string.empty() &&
                         value.string[0] != '#')) {
                        if (Truthy(value))
                            return nullptr;
                        substituted.Erase("ignored");
                    }
                }
                node->props = std::move(substituted);
                if (const json::Value* type = node->props.Find("type"))
                    node->type = type->StringOr("panel");
                else
                    node->type = "panel";

                for (const json::Value* b : bindingList)
                    node->bindings.push_back(Sub(*b, vars, &report.unresolvedVariables));

                for (const ChildEntry& entry : childList) {
                    std::vector<std::pair<std::string, const json::Value*>> childPending;
                    if (!childPatches.empty())
                        if (const auto it = childPatches.find(SplitName(entry.key)); it != childPatches.end())
                            childPending = it->second;
                    auto child = Build(entry.key, *entry.value, entry.ns, vars, node->path, depth + 1,
                                       childPending.empty() ? nullptr : &childPending);
                    if (child)
                        node->children.push_back(std::move(child));
                }

                for (const auto& entry : childPatches) {
                    const bool listed = std::ranges::any_of(childList, [&](const ChildEntry& e) {
                        return SplitName(e.key) == entry.first;
                    });
                    if (listed || entry.second.front().second == nullptr)
                        continue;
                    auto child = Build(entry.first, *entry.second.front().second, ns, vars, node->path,
                                       depth + 1, &entry.second);
                    if (child)
                        node->children.push_back(std::move(child));
                }

                if (node->type == "grid") {
                    if (const json::Value* tmpl = node->props.Find("grid_item_template");
                        tmpl && tmpl->IsString() && !tmpl->string.empty()) {
                        std::string base = tmpl->string;
                        if (base[0] == '@')
                            base.erase(0, 1);
                        const size_t dot = base.find('.');
                        const std::string simple = dot == std::string::npos ? base : base.substr(dot + 1);
                        node->gridTemplate = Build(simple + "@" + base, json::Value::MakeObject(), ns, vars,
                                                   node->path, depth + 1);
                    }
                }
                // Many packs give several factory ids to the exact same template.
                // Compile it once per factory/variable scope; evaluated instances stay independent.
                std::unordered_map<std::string, std::shared_ptr<Node>> templates;
                std::unordered_map<std::string, std::shared_ptr<DeferredFactory>> deferredTemplates;
                std::shared_ptr<const Vars> deferredScope;
                const auto addTemplate = [&](const std::string& id, const std::string& key) {
                    if (deferFactories) {
                        auto& descriptor = deferredTemplates[key];
                        if (!descriptor) {
                            descriptor = std::make_shared<DeferredFactory>();
                            descriptor->key = key;
                            descriptor->ns = ns;
                            descriptor->parentPath = node->path;
                            if (!deferredScope)
                                deferredScope = std::make_shared<const Vars>(vars);
                            descriptor->vars = deferredScope;
                            descriptor->depth = depth + 1;
                        }
                        node->factoryControls.push_back({id, {}, descriptor});
                        return;
                    }
                    auto it = templates.find(key);
                    if (it == templates.end()) {
                        std::shared_ptr<Node> value =
                            Build(key, json::Value::MakeObject(), ns, vars, node->path, depth + 1);
                        it = templates.emplace(key, std::move(value)).first;
                    }
                    if (it->second)
                        node->factoryControls.emplace_back(id, it->second);
                };
                const auto parseFactory = [&](const json::Value& factory) {
                    if (const auto* ids = factory.Find("control_ids"); ids && ids->IsObject()) {
                        for (const auto& [id, value] : ids->object) {
                            if (!value.IsString() || value.string.empty())
                                continue;
                            std::string ref;
                            std::string name = SplitName(value.string, &ref);
                            if (ref.empty() && !name.empty()) {
                                ref = name;
                                if (const auto dot = name.find('.'); dot != std::string::npos)
                                    name = name.substr(dot + 1);
                            }
                            if (name.empty())
                                name = id;
                            addTemplate(id, name + "@" + ref);
                        }
                    }
                    if (const auto* n = factory.Find("control_name");
                        n && n->IsString() && !n->string.empty()) {
                        std::string ref = n->string;
                        if (ref[0] == '@')
                            ref.erase(0, 1);
                        const auto dot = ref.find('.');
                        const auto name = dot == std::string::npos ? ref : ref.substr(dot + 1);
                        addTemplate(name, name + "@" + ref);
                    }
                };
                if (node->type == "factory")
                    parseFactory(node->props);
                if (const auto* factory = node->props.Find("factory"); factory && factory->IsObject())
                    parseFactory(*factory);

                // Preserve custom chat factories (kill feeds, cards and toasts).
                // Only the canonical vanilla HUD chat panel is a native renderer.
                for (const auto& child : node->children) {
                    if (node->ns != "hud" || node->name != "chat_panel")
                        break;
                    const json::Value* factory = child->props.Find("factory");
                    const json::Value* name =
                        factory && factory->IsObject() ? factory->Find("name") : nullptr;
                    if (!name || !name->IsString() || name->string != "chat_item_factory")
                        continue;
                    node->type = "custom";
                    node->props.Set("type", json::Value(std::string("custom")));
                    node->props.Set("renderer", json::Value(std::string("chat_renderer")));
                    json::Value zero = json::Value::MakeArray();
                    zero.array = {json::Value(0), json::Value(0)};
                    node->props.Set("size", zero);
                    node->props.Set("max_size", zero);
                    node->children.clear();
                    break;
                }
                return node;
            }

        private:
            UiLibrary& library;
            BuildReport& report;
            const Vars& globals;
            bool deferFactories;

            json::Value Sub(const json::Value& value, const Vars& vars,
                            std::unordered_set<std::string>* unresolved) const {
                return SubstituteImpl(value, VarScope{vars, &globals}, unresolved, 0);
            }

            static std::string DefaultMark(const std::string& name) {
                return std::string("\x01") + "default:" + name;
            }

            void AssignVariable(Vars& vars, const std::string& rawName, const json::Value& value,
                                std::unordered_set<std::string>* chainDefaults = nullptr) {
                std::string name = rawName;
                bool onlyDefault = false;
                const size_t bar = name.find('|');
                if (bar != std::string::npos) {
                    onlyDefault = name.substr(bar + 1) == "default";
                    name = name.substr(0, bar);
                }
                if (onlyDefault) {
                    const bool explicitValue = vars.contains(name) && !vars.contains(DefaultMark(name));
                    if ((explicitValue || globals.contains(name)) &&
                        !(chainDefaults && chainDefaults->count(name)))
                        return;
                    if (chainDefaults)
                        chainDefaults->insert(name);
                    vars[DefaultMark(name)] = json::Value(true);
                } else {
                    if (chainDefaults)
                        chainDefaults->erase(name);
                    vars.erase(DefaultMark(name));
                }
                if (value.IsString() && value.string.contains('$')) {
                    vars[name] = Sub(value, vars, nullptr);
                    return;
                }
                vars[name] = value;
            }

            void MergeChildren(std::vector<ChildEntry>& list, const json::Value& controls,
                               const std::string& ns) {
                if (!controls.IsArray())
                    return;
                for (const json::Value& element : controls.array) {
                    if (!element.IsObject())
                        continue;
                    for (const auto& member : element.object) {

                        list.push_back({member.first, &member.second, ns});
                    }
                }
            }

            void ResolveChain(const std::string& ref, const std::string& currentNs, std::vector<Layer>& out,
                              int depth) {
                if (depth > 32)
                    return;
                std::string ns = currentNs;
                std::string name = ref;
                const size_t dot = ref.find('.');
                if (dot != std::string::npos) {
                    ns = ref.substr(0, dot);
                    name = ref.substr(dot + 1);
                }
                const UiLibrary::Def* def = library.Find(ns, name);
                if (!def && dot == std::string::npos)
                    def = library.Find("common", name);
                if (!def) {
                    report.missingControls.insert(ns + "." + name);
                    return;
                }
                std::string parent;
                SplitName(def->key, &parent);
                if (!parent.empty()) {
                    if (parent[0] == '@')
                        parent.erase(0, 1);
                    if (!parent.contains('$'))
                        ResolveChain(parent, def->ns, out, depth + 1);
                }
                out.push_back({def->json, def->ns});
            }
        };
    }

    std::unique_ptr<Node> BuildTree(UiLibrary& library, const std::string& reference, const Vars& rootVars,
                                    BuildReport& report, bool deferFactories) {
        Builder builder(library, report, library.GlobalVariables(), deferFactories);
        const size_t dot = reference.find('.');
        const std::string ns = dot == std::string::npos ? "" : reference.substr(0, dot);
        const std::string name = dot == std::string::npos ? reference : reference.substr(dot + 1);
        Vars vars = rootVars;
        return builder.Build(name + "@" + reference, json::Value::MakeObject(), ns, vars, {}, 0);
    }

    std::shared_ptr<Node> CompileFactory(UiLibrary& library, DeferredFactory& factory, BuildReport& report) {
        if (!factory.attempted) {
            factory.attempted = true;
            Builder builder(library, report, library.GlobalVariables(), true);
            factory.compiled =
                builder.Build(factory.key, json::Value::MakeObject(), factory.ns,
                              factory.vars ? *factory.vars : Vars{}, factory.parentPath, factory.depth);
            factory.vars.reset();
        }
        return factory.compiled;
    }
}
