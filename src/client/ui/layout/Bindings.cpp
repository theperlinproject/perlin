#include "client/ui/layout/Evaluator.hpp"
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
    std::string Evaluator::ControlName(std::string control) {
        const auto first = control.find_first_not_of(" ('\"\t");
        if (first == std::string::npos)
            return {};
        const auto last = control.find_last_not_of(" )'\"\t");
        return control.substr(first, last - first + 1);
    }

    const LNode* Evaluator::FindControl(const std::string& name, bool siblingOnly) const {
        if (siblingOnly) {
            const auto* scope = activeScope ? activeScope->parent : nullptr;
            if (!scope)
                return nullptr;
            if (scope->owner && scope->owner->id == name)
                return scope->owner;
            if (const auto it = scope->direct.find(name); it != scope->direct.end())
                return it->second;
            // Sibling scope includes descendants of the neighboring controls,
            // but must not escape to an unrelated factory row or ancestor.
            if (const auto it = scope->names.find(name); it != scope->names.end())
                return it->second;
            return nullptr;
        }
        for (const NameScope* scope = activeScope; scope; scope = scope->parent)
            if (auto it = scope->names.find(name); it != scope->names.end())
                return it->second;
        return nullptr;
    }

    void Evaluator::WrapFinal(LNode& n) {
        const float scale = FontScale(n);
        const FontKind font = LabelFont(n);
        int lines = 1;
        float width = 0;
        n.lines.clear();
        if (n.text.empty())
            return;

        const float wrap = std::max(n.w, n.textWidth) + 0.01f;
        WrapLines(n.text, scale, font, wrap, n.lines);
        (void)lines;
        (void)width;
    }

    void Evaluator::WrapLines(const std::string& text, float scale, FontKind font, float wrapWidth,
                              std::vector<std::string>& out) const {
        const auto measure = [&](const std::string& s) {
            return Measure(s, scale, font);
        };
        for (std::string& l : WrapLabelText(text, wrapWidth, measure))
            out.push_back(std::move(l));
    }

    bool Evaluator::Lookup(const LNode& n, const std::string& name, const Vars* vars,
                           json::Value& out) const {
        if (name.empty())
            return false;
        if (name[0] == '#') {
            if (const json::Value* v = n.bag.Find(name)) {
                out = *v;
                return true;
            }
            if (n.rawChatIndex >= 0 && (name == "#text" || name == "#chat_text") &&
                data.CollectionValue("chat_text_grid", n.rawChatIndex, "#chat_text", out))
                return true;
            // View bindings can read native properties, not only explicitly bound values.
            if (name == "#index" && n.index >= 0) {
                out = json::Value(n.index);
                return true;
            }
            if (name == "#collection_name" && !n.collection.empty()) {
                out = json::Value(n.collection);
                return true;
            }
            if (name == "#visible") {
                out = json::Value(n.visible);
                return true;
            }
            if (name == "#enabled") {
                out = json::Value(n.enabled);
                return true;
            }
            if (const auto* value = n.p.Find(name.substr(1)); value && !value->IsNull()) {
                out = *value;
                return true;
            }
            if (const auto* value = n.src->props.Find(name.substr(1));
                value && !value->IsNull() &&
                !(value->IsString() && !value->string.empty() && value->string[0] == '#')) {
                out = *value;
                return true;
            }
            // A view expression on a collection item can read its model row even
            // if an explicit binding uses the native "none" update condition.
            if (n.index >= 0 && !n.collection.empty() &&
                data.CollectionValue(n.collection, n.index, name, out))
                return true;
            return data.Global(name, out);
        }
        if (name[0] == '$' && vars) {
            auto it = vars->find(name);
            if (it != vars->end()) {
                out = it->second;
                return true;
            }
        }
        return false;
    }

    json::Value Evaluator::Resolve(const LNode& n, const json::Value& v, const Vars* vars) const {
        if (!v.IsString())
            return v;
        const std::string& s = v.string;
        if (s.empty())
            return v;
        if (s[0] == '#' || (s[0] == '$' && s.find_first_of(" ()") == std::string::npos)) {
            json::Value out;
            if (Lookup(n, s, vars, out))
                return out;
            return s[0] == '#' ? json::Value() : v;
        }
        if (IsExpression(s)) {
            ExprEnv env;
            env.binding = [&](const std::string& name, json::Value& out) {
                return Lookup(n, name, vars, out);
            };
            env.variable = [&](const std::string& name, json::Value& out) {
                return Lookup(n, name, vars, out);
            };
            json::Value result;
            if (EvalExpression(s, env, result))
                return result;
            return json::Value();
        }
        return v;
    }

    void Evaluator::ApplyBindings(LNode& n, const std::vector<Collection>& collections, const Vars* vars,
                                  bool parentVisible) {
        if (const json::Value* bag = n.src->props.Find("property_bag"); bag && bag->IsObject())
            for (const auto& member : bag->object)
                if (!n.bag.Find(member.first))
                    n.bag.Set(member.first, ResolveValue(n, member.second, vars));
        // Visibility-driving and unconditional bindings are evaluated first.
        // This makes conditional reads independent of their declaration order.
        bool hasGated = false;
        for (int pass = 0; pass == 0 || (pass == 1 && hasGated); ++pass) {
            for (size_t bi = 0; bi < n.src->bindings.size(); ++bi) {
                const auto& b = n.src->bindings[bi];
                if (!b.IsObject())
                    continue;
                // An authored expression is not itself a true boolean. Resolve it
                // against this instance before deciding whether to skip the binding.
                if (const auto* ignored = b.Find("ignored")) {
                    const auto flag = ResolveValue(n, *ignored, vars);
                    if ((flag.IsBool() || flag.IsNumber()) && Truthy(flag))
                        continue;
                }
                const std::string condition =
                    b.Find("binding_condition") ? b.Find("binding_condition")->StringOr("always") : "always";
                if (condition == "none")
                    continue;
                const bool gated = condition == "visible" || condition == "always_when_visible" ||
                                   condition == "visibility_changed";
                if (gated)
                    hasGated = true;
                if (gated != (pass == 1))
                    continue;
                bool visible = parentVisible;
                if (gated || condition == "once") {
                    if (const auto* v = n.bag.Find("#visible"))
                        visible = visible && Truthy(*v);
                    else if (const auto* v = n.src->props.Find("visible")) {
                        const auto resolved = Resolve(n, *v, vars);
                        visible = visible && (resolved.IsNull() || Truthy(resolved) ||
                                              (resolved.IsString() && resolved.string.empty()));
                    }
                }
                AnimHost::BindingRec* rec = nullptr;
                if ((gated || condition == "once") && services.anim) {
                    auto& state = services.anim->bindingRecs;
                    const std::string key = n.instanceKey + "|binding:" + std::to_string(bi);
                    if (state.size() < 131072 || state.contains(key)) {
                        rec = &state[key];
                        if (rec->seen != services.anim->epoch) {
                            rec->previousVisible = rec->seen + 1 == services.anim->epoch && rec->visible;
                            rec->seen = services.anim->epoch;
                        }
                        rec->visible = visible;
                    }
                }
                const auto apply = [&](const std::string& target, json::Value value) {
                    if (rec) {
                        rec->value = value;
                        rec->hasValue = true;
                        rec->updated = services.anim->epoch;
                    }
                    n.bag.Set(target, std::move(value));
                };
                const auto skip = [&](const std::string& target) {
                    bool blocked = condition == "always_when_visible" && !visible;
                    if (rec) {
                        if (condition == "once")
                            blocked = rec->hasValue;
                        else if (condition == "visible")
                            blocked = !visible || (rec->previousVisible && rec->hasValue);
                        else if (condition == "visibility_changed")
                            blocked = visible == rec->previousVisible && rec->hasValue;
                        if (blocked && rec->hasValue)
                            n.bag.Set(target, rec->value);
                    } else if (condition == "visible")
                        blocked = !visible;
                    return blocked;
                };
                const std::string type =
                    b.Find("binding_type") ? b.Find("binding_type")->StringOr("global") : "global";

                if (type == "none")
                    continue;
                if (type == "collection_details") {
                    const auto* name = b.Find("binding_collection_name");
                    const std::string wanted = name ? name->StringOr(n.collection) : n.collection;
                    for (auto it = collections.rbegin(); it != collections.rend(); ++it) {
                        if (it->name != wanted)
                            continue;
                        const auto* prefix = b.Find("binding_collection_prefix");
                        n.bag.Set("#collection_name", json::Value(it->name));
                        n.bag.Set("#index", json::Value(it->index));
                        n.bag.Set("#collection_prefix", prefix ? *prefix : json::Value(""));
                        break;
                    }
                    continue;
                }
                if (type == "view") {
                    const json::Value* expr = b.Find("source_property_name");
                    const json::Value* target = b.Find("target_property_name");
                    if (!expr || !expr->IsString() || !target || !target->IsString())
                        continue;
                    if (skip(target->string))
                        continue;
                    const LNode* source = &n;
                    if (const json::Value* sc = b.Find("source_control_name");
                        sc && sc->IsString() && !sc->string.empty()) {

                        const std::string control = ControlName(sc->string);
                        if (control != n.id) {
                            source = FindControl(control, b.Find("resolve_sibling_scope") &&
                                                              Truthy(*b.Find("resolve_sibling_scope")));
                            if (!source) {
                                // A missing cross-control source must not expose the default visible label.
                                // The deferred binding pass can restore visibility once its source exists.
                                if (target->string == "#visible")
                                    n.bag.Set("#visible", json::Value(false));
                                continue;
                            }
                        }
                    }
                    json::Value result;
                    std::string text = expr->string;
                    if (!IsExpression(text) && !text.empty() && text[0] == '#') {
                        if (!Lookup(*source, text, vars, result))
                            continue;
                    } else if (!IsExpression(text) && !text.empty() && text[0] == '$') {
                        if (!Lookup(*source, text, vars, result))
                            continue;
                    } else {
                        ExprEnv env;
                        env.binding = [&](const std::string& name, json::Value& out) {
                            return Lookup(*source, name, vars, out);
                        };
                        env.variable = [&](const std::string& name, json::Value& out) {
                            return Lookup(*source, name, vars, out);
                        };
                        if (!EvalExpression(text, env, result))
                            continue;
                    }

                    if (result.IsString() && result.string.size() > 1 && result.string[0] == '#' &&
                        result.string != target->string)
                        if (const json::Value* named = n.bag.Find(result.string))
                            result = *named;
                    apply(target->string, std::move(result));
                    continue;
                }
                const json::Value* nameJson = b.Find("binding_name");
                if (!nameJson || !nameJson->IsString())
                    continue;
                const std::string name = nameJson->string;
                std::string target = name;
                if (const json::Value* o = b.Find("binding_name_override"); o && o->IsString())
                    target = o->string;
                if (skip(target))
                    continue;
                json::Value value;
                bool have = false;

                int row = -1;
                std::string rowCollection;
                if (type == "collection") {
                    const json::Value* c = b.Find("binding_collection_name");
                    rowCollection = c && c->IsString() ? c->string : std::string();
                    for (size_t i = collections.size(); i-- > 0;)
                        if (collections[i].name == rowCollection) {
                            row = collections[i].index;
                            break;
                        }
                }
                if (IsExpression(name)) {

                    ExprEnv env;
                    env.binding = [&](const std::string& nm, json::Value& out) {
                        if (row >= 0 && data.CollectionValue(rowCollection, row, nm, out))
                            return true;
                        return Lookup(n, nm, vars, out);
                    };
                    env.variable = [&](const std::string& nm, json::Value& out) {
                        return Lookup(n, nm, vars, out);
                    };
                    have = EvalExpression(name, env, value);

                    if (have && value.IsString() && value.string.size() > 1 && value.string[0] == '#') {
                        const std::string named = value.string;
                        have = row >= 0 ? data.CollectionValue(rowCollection, row, named, value)
                                        : data.Global(named, value);
                    }
                } else if (type == "collection") {
                    const json::Value* c = b.Find("binding_collection_name");
                    const std::string collection = c && c->IsString() ? c->string : std::string();
                    for (size_t i = collections.size(); i-- > 0;)
                        if (collections[i].name == collection) {
                            have = data.CollectionValue(collection, collections[i].index, name, value);
                            break;
                        }
                } else {
                    have = data.Global(name, value);
                }
                if (have)
                    apply(target, std::move(value));
                else if (target == "#visible")
                    n.bag.Set(target, json::Value(false));
            }
        }
    }

    json::Value Evaluator::ResolveValue(const LNode& n, const json::Value& v, const Vars* vars) const {
        if (v.IsArray()) {
            auto out = json::Value::MakeArray();
            out.array.reserve(v.array.size());
            for (const auto& element : v.array)
                out.array.push_back(ResolveValue(n, element, vars));
            return out;
        }
        return Resolve(n, v, vars);
    }

    bool Evaluator::Dynamic(const json::Value& v) {
        if (v.IsString())
            return !v.string.empty() && (v.string[0] == '#' || v.string[0] == '$' || IsExpression(v.string));
        if (v.IsArray())
            return std::ranges::any_of(v.array, [](const auto& e) {
                return Dynamic(e);
            });
        return false;
    }

    void Evaluator::ResolveProps(LNode& n, const Vars* vars, bool dynamicOnly) {
        if (!dynamicOnly)
            n.p.object.reserve(n.src->props.object.size());
        for (const auto& [key, v] : n.src->props.object) {
            if (key == "controls" || key == "bindings")
                continue;
            // On the second dependency pass only dynamic properties need refreshing.
            const bool dynamic = Dynamic(v);
            if (dynamicOnly && !dynamic)
                continue;
            auto resolved = dynamic ? ResolveValue(n, v, vars) : v;
            if (dynamicOnly)
                n.p.Set(key, std::move(resolved));
            else
                n.p.object.emplace_back(key, std::move(resolved));
        }
        // A view/collection binding may supply a property absent from the original JSON.
        for (const auto& [key, value] : n.bag.object) {
            if (key.size() < 2 || key[0] != '#' || value.IsNull())
                continue;
            const std::string prop = key.substr(1);
            // #text is also used as a scratch binding by chat cards. Do not
            // overwrite an explicitly different bound text expression.
            if (prop == "text") {
                const auto* declared = n.src->props.Find("text");
                if (declared && declared->IsString() && declared->string != "#text" && Dynamic(*declared))
                    continue;
            }
            if (prop == "texture" || prop == "texture_file_system" || prop == "uv" || prop == "uv_size" ||
                prop == "color" || prop == "size" || prop == "max_size" || prop == "min_size" ||
                prop == "enabled" || prop == "keep_ratio" || prop == "fill" || prop == "grayscale" ||
                prop == "bilinear" || prop == "allow_debug_missing_texture" || prop == "text" ||
                prop == "layer" || prop == "visible" || prop == "anchor_from" || prop == "anchor_to" ||
                prop == "clip_ratio" || prop == "font_scale_factor" || prop == "font_size" ||
                prop == "text_alignment" || prop == "shadow" || prop == "line_padding" ||
                prop == "locked_color" || prop == "locked_alpha")
                n.p.Set(prop, value);
        }
    }

    std::string Evaluator::ResolveText(LNode& n, const Vars* vars) {
        const json::Value* t = n.p.Find("text");
        std::string text;
        if (t && t->IsString())
            text = t->string;
        else if (t && t->IsNumber())
            text = t->Dump();
        if (!t || t->IsNull()) {
            json::Value b;

            if (Lookup(n, "#text", vars, b))
                text = b.IsString() ? b.string : (b.IsNull() ? std::string() : b.Dump());
        }
        if (n.Bool("localize", true) && services.localize && !text.empty() && !text.contains(' ') &&
            text.contains('.'))
            text = services.localize(text);
        return text;
    }

}
