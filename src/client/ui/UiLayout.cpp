#include "client/ui/layout/Evaluator.hpp"
#include "client/ui/layout/Dimensions.hpp"
#include "client/ui/UiLayout.hpp"
#include "client/ui/BackdropPolicy.hpp"
#include "client/ui/LabelText.hpp"
#include "client/ui/TenFont.hpp"
#include "client/ui/UiExpr.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <bit>
#include <initializer_list>
#include <optional>
#include <unordered_map>

namespace perlin::ui::layout {
    Evaluator::Evaluator(const UiData& data, const UiServices& services) : data(data), services(services) {}

    std::unique_ptr<LNode> Evaluator::Instantiate(const Node& node,
                                                  const std::vector<Collection>& outerCollections,
                                                  const Vars* factoryVars, int parentLayer,
                                                  float inheritedAlpha, bool parentEnabled,
                                                  bool parentVisible, const char* runtimeName) {
        auto n = std::make_unique<LNode>();
        n->src = &node;
        n->type = node.type;
        n->id = runtimeName ? runtimeName : node.name;
        NameScope scope{activeScope, n.get()};
        ScopeGuard guard{activeScope, scope};
        scope.names[n->id] = n.get();
        scope.names[node.name] = n.get();
        const auto finish = [&]() -> std::unique_ptr<LNode> {
            if (scope.parent) {
                // Do not export pointers to children pruned by a deferred visibility binding.
                if (n->visible) {
                    for (const auto& [name, ptr] : scope.names)
                        scope.parent->names.insert_or_assign(name, ptr);
                }
                scope.parent->names.insert_or_assign(n->id, n.get());
                scope.parent->direct.insert_or_assign(n->id, n.get());
            }
            return std::move(n);
        };

        // A factory may be limited to one wrapper even when its descendants bind
        // arbitrary explicit rows. Never let the wrapper's row zero mask these rows.
        std::vector<Collection> scoped = outerCollections;
        if (const json::Value* cn = node.props.Find("collection_name");
            cn && cn->IsString() && !cn->string.empty() && node.type != "grid") {
            if (scoped.empty() || scoped.back().name != cn->string)
                scoped.push_back({cn->string, -1});
        }
        if (const json::Value* ci = node.props.Find("collection_index"); ci && ci->IsNumber()) {
            std::string collection;
            if (const auto* cn = node.props.Find("collection_name"); cn && cn->IsString())
                collection = cn->string;
            if (collection.empty())
                for (const auto& binding : node.bindings) {
                    const auto* type = binding.Find("binding_type");
                    const auto* name = binding.Find("binding_collection_name");
                    if (type &&
                        (type->StringOr("") == "collection_details" ||
                         (scoped.empty() && type->StringOr("") == "collection")) &&
                        name && name->IsString()) {
                        collection = name->string;
                        break;
                    }
                }
            const int index = static_cast<int>(std::clamp(ci->number, -1.0, 1048576.0));
            auto found = std::find_if(scoped.rbegin(), scoped.rend(), [&](const Collection& c) {
                return collection.empty() || c.name == collection;
            });
            if (found != scoped.rend()) {
                const std::string name = found->name;
                scoped.push_back({name, index});
            } else if (!collection.empty()) {
                scoped.push_back({collection, index});
            }
        }
        const std::vector<Collection>& collections = scoped;
        if (!collections.empty()) {
            n->collection = collections.back().name;
            n->index = collections.back().index;
        }
        // Include the full collection ancestry, not only the innermost row.
        // Nested factories otherwise share animation/once-binding state.
        n->instanceKey = node.path.empty() ? node.name : node.path;
        for (const auto& c : collections) {
            n->instanceKey +=
                "|" + c.name + ":" + (c.identity.empty() ? std::to_string(c.index) : c.identity);
            if (!c.identity.empty())
                n->initialAnimationAge = c.age;
        }
        // Chat factory callbacks inject the original unwrapped line as
        // #text for descendants, including packs without a collection binding.
        for (auto it = collections.rbegin(); it != collections.rend(); ++it) {
            if (it->name != "chat_text_grid")
                continue;
            n->rawChatIndex = it->index;
            break;
        }
        std::optional<Vars> instanceVars;
        if (!node.conditionalVariables.empty()) {
            instanceVars.emplace(factoryVars ? *factoryVars : Vars{});
            for (const auto& condition : node.conditionalVariables) {
                const auto* requiresValue = condition.Find("requires");
                if (requiresValue && !Truthy(ResolveValue(*n, *requiresValue, &*instanceVars)))
                    continue;
                for (const auto& [key, value] : condition.object) {
                    if (!key.starts_with('$'))
                        continue;
                    const auto split = key.find('|');
                    const auto name = key.substr(0, split);
                    if (split != std::string::npos && key.substr(split + 1) == "default" &&
                        instanceVars->contains(name))
                        continue;
                    instanceVars->insert_or_assign(name, ResolveValue(*n, value, &*instanceVars));
                }
            }
        }
        const Vars* vars = instanceVars ? &*instanceVars : factoryVars;
        bool deferredView = false;
        for (const json::Value& b : node.bindings) {
            if (!b.IsObject() || !b.Find("binding_type") || b.Find("binding_type")->StringOr("") != "view")
                continue;
            const json::Value* sc = b.Find("source_control_name");
            if (sc && sc->IsString() && !sc->string.empty() && sc->string != node.name)
                deferredView = true;
        }
        ApplyBindings(*n, collections, vars, parentVisible);
        ResolveProps(*n, vars);
        n->enabled = parentEnabled && n->Bool("enabled", true);

        if (const json::Value* ignored = n->p.Find("ignored"); ignored && Truthy(*ignored))
            return nullptr;

        bool visible = true;
        if (const json::Value* v = n->p.Find("visible"))
            visible = Truthy(*v) || (v->IsString() && v->string.empty());

        if (const json::Value* v = n->bag.Find("#visible"))
            visible = Truthy(*v);
        n->visible = visible;
        if (services.anim && services.anim->destroyed.contains(n->instanceKey)) {
            services.anim->destroyedSeen.insert(n->instanceKey);
            return nullptr;
        }
        if (visible)
            ApplyAnimations(*n, AnimKey(*n), vars);

        n->layer = parentLayer + static_cast<int>(n->Num("layer", 0));
        float alpha = 1.0f;
        if (const json::Value* a = n->p.Find("alpha")) {
            if (a->IsNumber())
                alpha = static_cast<float>(a->number);
            else if (a->IsString() && !a->string.empty() && a->string[0] == '@') {
                const bool known = a->string.contains("background") || a->string.contains("item_name") ||
                                   a->string.contains("actionbar") || a->string.contains("title") ||
                                   a->string.contains("chat");
                if (!known && services.anim && services.animDef) {
                    std::unordered_map<std::string, json::Value> out;
                    RunAnimation(a->string, n->src->ns, AnimKey(*n) + "|" + a->string, n.get(), out, vars);
                    const auto it = out.find("alpha");
                    alpha = it != out.end() && it->second.IsNumber() ? static_cast<float>(it->second.number)
                                                                     : 1.0f;
                } else {
                    alpha = AnimatedAlpha(a->string, n->instanceKey);
                }
            }
        }
        if (const json::Value* a = n->bag.Find("#alpha"); a && a->IsNumber())
            alpha = static_cast<float>(a->number);
        alpha = std::clamp(alpha, 0.0f, 1.0f);
        n->alpha = inheritedAlpha * alpha;
        const bool propagate = n->Bool("propagate_alpha", false) ||
                               (n->bag.Find("#propagateAlpha") && Truthy(*n->bag.Find("#propagateAlpha")));
        n->descendantAlpha = inheritedAlpha * (propagate ? alpha : 1.0f);

        if (n->type == "label") {
            n->text = ResolveText(*n, vars);
        }
        // A parent can depend on one of its descendants. Do not discard
        // that subtree before the deferred source has had a chance to bind.
        if (!n->visible && !deferredView)
            return finish();

        auto addKid = [&](std::unique_ptr<LNode> kid) {
            if (kid)
                n->kids.push_back(std::move(kid));
        };
        // Evaluate source siblings first while preserving authored paint/layout order.
        // Cyclic references are bounded and never recursively instantiate forever.
        const size_t childCount = node.children.size();
        const bool ordered = childCount > 1 && std::ranges::any_of(node.children, [](const auto& child) {
                                 return std::ranges::any_of(child->bindings, [](const auto& b) {
                                     return b.Find("source_control_name") != nullptr;
                                 });
                             });
        if (!ordered) {
            for (const auto& child : node.children)
                addKid(Instantiate(*child, collections, vars, n->layer, n->descendantAlpha, n->enabled,
                                   parentVisible && n->visible));
        } else {
            std::vector<std::unique_ptr<LNode>> built(childCount);
            std::vector<uint8_t> marks(childCount, 0);
            std::unordered_map<std::string, size_t> childNames;
            for (size_t i = 0; i < childCount; ++i)
                childNames.try_emplace(node.children[i]->name, i);
            auto buildChild = [&](auto&& self, size_t i) -> void {
                if (marks[i])
                    return;
                marks[i] = 1;
                for (const auto& binding : node.children[i]->bindings) {
                    const auto* source = binding.Find("source_control_name");
                    if (!source || !source->IsString())
                        continue;
                    const auto found = childNames.find(ControlName(source->string));
                    if (found != childNames.end() && found->second != i && !marks[found->second])
                        self(self, found->second);
                }
                built[i] = Instantiate(*node.children[i], collections, vars, n->layer, n->descendantAlpha,
                                       n->enabled, parentVisible && n->visible);
                marks[i] = 2;
            };
            for (size_t i = 0; i < childCount; ++i)
                buildChild(buildChild, i);
            for (auto& child : built)
                addKid(std::move(child));
        }
        if (deferredView) {
            ApplyBindings(*n, collections, vars, parentVisible);
            ResolveProps(*n, vars, true);
            n->enabled = parentEnabled && n->Bool("enabled", true);

            if (n->type == "label")
                n->text = ResolveText(*n, vars);
            bool nowVisible = true;
            if (const json::Value* v = n->p.Find("visible"))
                nowVisible = Truthy(*v) || (v->IsString() && v->string.empty());
            if (const json::Value* v = n->bag.Find("#visible"))
                nowVisible = Truthy(*v);
            n->visible = nowVisible;
            if (!nowVisible) {
                n->visible = false;
                n->kids.clear();
                return finish();
            }
        }

        if (node.gridTemplate) {
            int cols = 1, rows = 1;
            GridDimensions(*n, cols, rows);
            const std::string collection = n->Str("collection_name");
            int count = std::max(0, cols * rows);
            if (!collection.empty())
                count = std::min(count, data.CollectionSize(collection));

            if (const std::string rescale = n->Str("grid_rescaling_type");
                rescale == "horizontal" || rescale == "vertical") {
                int maxItems = -1;
                if (const json::Value* m = n->bag.Find("#maximum_grid_items"); m && m->IsNumber())
                    maxItems = static_cast<int>(std::clamp(m->NumberOr(0), -1.0, 16384.0));
                else if (const json::Value* m = n->p.Find("maximum_grid_items"); m && m->IsNumber())
                    maxItems = static_cast<int>(std::clamp(m->NumberOr(0), -1.0, 16384.0));
                if (collection.empty())
                    count = std::max(0, maxItems);
                else
                    count = maxItems >= 0 ? std::min(maxItems, data.CollectionSize(collection))
                                          : data.CollectionSize(collection);
            }
            count = std::clamp(count, 0, 16384);
            for (int i = 0; i < count; i++) {
                std::vector<Collection> inner = collections;
                if (!collection.empty())
                    inner.push_back({collection, i});
                addKid(Instantiate(*node.gridTemplate, inner, vars, n->layer, n->descendantAlpha, n->enabled,
                                   parentVisible && n->visible));
            }
        }
        if (!node.factoryControls.empty()) {
            std::string name = node.name;
            int limit = 16384;
            const json::Value* f = n->p.Find("factory");
            if (f && f->IsObject()) {
                if (const json::Value* fn = f->Find("name"); fn && fn->IsString())
                    name = fn->string;
                if (const auto* max = f->Find("max_children_size"); max && max->IsNumber())
                    limit = static_cast<int>(std::clamp(max->number, 0.0, 16384.0));
            }
            if (const auto* max = n->p.Find("max_children_size"); max && max->IsNumber())
                limit = std::min(limit, static_cast<int>(std::clamp(max->number, 0.0, 16384.0)));
            const auto compile = [&](const FactoryControl& entry) -> std::shared_ptr<Node> {
                if (entry.second)
                    return entry.second;
                if (entry.deferred && services.factoryTemplate)
                    return services.factoryTemplate(*entry.deferred);
                return {};
            };
            int generated = 0;
            bool expanded = false;
            if (const json::Value* count = n->bag.Find("#collection_length");
                count && count->IsNumber() && node.factoryControls.size() == 1) {
                const std::string c = n->Str("collection_name");
                const int total =
                    static_cast<int>(std::clamp(count->number, 0.0, static_cast<double>(limit)));
                expanded = true;
                for (int i = 0; i < total; i++) {
                    std::vector<Collection> inner = collections;
                    if (!inner.empty() && inner.back().name == c && inner.back().index < 0)
                        inner.back().index = i;
                    else if (!c.empty())
                        inner.push_back({c, i});
                    auto tmpl = compile(node.factoryControls.front());
                    if (!tmpl)
                        break;
                    auto kid = Instantiate(*tmpl, inner, vars, n->layer, n->descendantAlpha, n->enabled,
                                           parentVisible && n->visible);
                    if (kid) {
                        kid->fromFactory = true;
                        ++generated;
                    }
                    addKid(std::move(kid));
                }
            }
            if (const json::Value* ids = n->bag.Find("#collection_length"); ids && ids->IsArray()) {
                expanded = true;
                int index = 0;
                for (const json::Value& id : ids->array) {
                    if (generated >= limit)
                        break;
                    if (id.IsString())
                        for (const auto& entry : node.factoryControls)
                            if (entry.first == id.string) {
                                std::vector<Collection> inner = collections;
                                if (const std::string c = n->Str("collection_name"); !c.empty())
                                    inner.push_back({c, index});
                                auto tmpl = compile(entry);
                                if (!tmpl)
                                    break;
                                auto kid = Instantiate(*tmpl, inner, vars, n->layer, n->descendantAlpha,
                                                       n->enabled, parentVisible && n->visible);
                                if (kid) {
                                    kid->fromFactory = true;
                                    ++generated;
                                }
                                addKid(std::move(kid));
                                break;
                            }
                    index++;
                }
            }
            if (!expanded)
                for (const FactoryItem& item : data.Factory(name)) {
                    if (generated >= limit)
                        break;
                    for (const auto& entry : node.factoryControls)
                        if (entry.first == item.id) {
                            std::vector<Collection> inner = collections;
                            if (!item.collection.empty())
                                inner.push_back({item.collection, item.index, item.identity, item.age});
                            Vars combined = vars ? *vars : Vars{};
                            for (const auto& [key, val] : item.vars)
                                combined.insert_or_assign(key, val);
                            auto tmpl = compile(entry);
                            if (!tmpl)
                                break;
                            auto kid = Instantiate(*tmpl, inner, &combined, n->layer, n->descendantAlpha,
                                                   n->enabled, parentVisible && n->visible,
                                                   name == "chat_item_factory" ? "chat_grid_item" : nullptr);
                            if (kid) {
                                kid->fromFactory = true;
                                ++generated;
                            }
                            addKid(std::move(kid));
                            break;
                        }
                }
        }
        return finish();
    }
}
namespace perlin::ui {
    std::unique_ptr<LNode> EvaluateTree(const Node& root, const UiData& data, const UiServices& services,
                                        float guiW, float guiH) {
        layout::Evaluator evaluator(data, services);
        if (AnimHost* host = services.anim) {
            host->epoch++;
            host->animating = false;
            const std::string key = root.ns + "." + (root.path.empty() ? root.name : root.path);
            if (host->rootKey != key) {
                const bool switching = !host->rootKey.empty();
                host->rootKey = key;
                if (switching) {
                    host->recs.clear();
                    host->bindingRecs.clear();
                    host->events.clear();
                    host->eventSerials.clear();
                }
                host->Fire("screen.entrance_push");
            }
            host->destroyed.clear();
            host->destroyedSeen.clear();
            for (const auto& rec : host->recs)
                if (rec.second.finished && !rec.second.destroyName.empty())
                    host->destroyed.insert(rec.second.destroyName);
        }
        auto tree = evaluator.Instantiate(root, {}, nullptr, 0, 1.0f);
        if (AnimHost* host = services.anim)
            for (auto it = host->recs.begin(); it != host->recs.end();)
                it = (it->second.seen != host->epoch &&
                      (it->second.destroyName.empty() ||
                       !host->destroyedSeen.contains(it->second.destroyName)))
                         ? host->recs.erase(it)
                         : std::next(it);
        if (AnimHost* host = services.anim)
            std::erase_if(host->bindingRecs, [&](const auto& entry) {
                return host->epoch - entry.second.seen > 600;
            });
        if (!tree)
            return nullptr;
        if (AnimHost* host = services.anim; host && host->events.contains("screen.exit_pop")) {
            std::unordered_set<std::string> visible;
            const auto visit = [&](const auto& self, const LNode& node) -> void {
                if (!node.visible)
                    return;
                visible.insert(node.instanceKey);
                for (const auto& child : node.kids)
                    self(self, *child);
            };
            visit(visit, *tree);
            for (auto& [key, rec] : host->recs)
                if (rec.transitionEvent == "screen.exit_pop" && !visible.contains(rec.ownerKey))
                    rec.transitionUntil = host->now;
        }
        evaluator.Measure(*tree, guiW, guiH, layout::kUnknown, layout::kUnknown, layout::kUnknown,
                          layout::kUnknown, true);
        tree->w = guiW;
        tree->h = guiH;
        evaluator.Place(*tree, 0, 0);
        evaluator.FitScrollbars(*tree);
        return tree;
    }
}
