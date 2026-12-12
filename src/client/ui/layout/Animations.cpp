#include "client/ui/layout/Dimensions.hpp"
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
    namespace {
        double Ease(const std::string& name, double t) {
            t = std::clamp(t, 0.0, 1.0);
            if (name.empty() || name == "linear")
                return t;
            const bool in = !name.starts_with("in_out_") && name.starts_with("in_");
            const bool out = name.starts_with("out_");
            const bool inOut = name.starts_with("in_out_");
            std::string kind = name;
            if (inOut)
                kind = name.substr(7);
            else if (in)
                kind = name.substr(3);
            else if (out)
                kind = name.substr(4);
            constexpr double kPi = 3.14159265358979323846;
            auto easeIn = [&](double x) -> double {
                if (kind == "sine")
                    return 1 - std::cos(x * kPi / 2);
                if (kind == "quad")
                    return x * x;
                if (kind == "cubic")
                    return x * x * x;
                if (kind == "quart")
                    return x * x * x * x;
                if (kind == "quint")
                    return x * x * x * x * x;
                if (kind == "expo")
                    return x == 0 ? 0 : std::pow(2.0, 10 * x - 10);
                if (kind == "circ")
                    return 1 - std::sqrt(1 - x * x);
                if (kind == "back") {
                    const double c1 = 1.70158;
                    return (c1 + 1) * x * x * x - c1 * x * x;
                }
                if (kind == "elastic") {
                    if (x == 0 || x == 1)
                        return x;
                    return -std::pow(2.0, 10 * x - 10) * std::sin((x * 10 - 10.75) * (2 * kPi / 3));
                }
                if (kind == "bounce") {
                    const double y = 1 - x;
                    const double n1 = 7.5625, d1 = 2.75;
                    double b;
                    if (y < 1 / d1)
                        b = n1 * y * y;
                    else if (y < 2 / d1) {
                        const double z = y - 1.5 / d1;
                        b = n1 * z * z + 0.75;
                    } else if (y < 2.5 / d1) {
                        const double z = y - 2.25 / d1;
                        b = n1 * z * z + 0.9375;
                    } else {
                        const double z = y - 2.625 / d1;
                        b = n1 * z * z + 0.984375;
                    }
                    return 1 - b;
                }
                if (kind == "spring") {
                    return 1 - std::exp(-6 * x) * std::cos(x * 2 * kPi * 2);
                }
                return x;
            };
            if (kind == "spring")
                return std::clamp(1 - std::exp(-6 * t) * std::cos(t * 4 * kPi), -0.5, 1.5);
            if (in)
                return easeIn(t);
            if (out)
                return 1 - easeIn(1 - t);
            if (inOut)
                return t < 0.5 ? easeIn(t * 2) / 2 : 1 - easeIn((1 - t) * 2) / 2;
            return t;
        }

        json::Value LerpJson(const json::Value& a, const json::Value& b, double t) {
            if (a.IsArray() && b.IsArray()) {
                json::Value out = json::Value::MakeArray();
                for (size_t i = 0; i < std::min(a.array.size(), b.array.size()); i++)
                    out.Push(LerpJson(a.array[i], b.array[i], t));
                return out;
            }
            if (a.IsNumber() && b.IsNumber())
                return json::Value(a.number + (b.number - a.number) * t);
            // Interpolate dimensions without dropping the units. In particular,
            // 100%c -> 0 folds a notification using its own child extent rather
            // than the viewport; mixed px/percent transitions retain both terms.
            const Dim ad = ParseDim(a), bd = ParseDim(b);
            if (ad.empty() || bd.empty())
                return t < 1 ? a : b;
            std::array<double, Term::Fill> terms{};
            for (const Term& term : ad) {
                if (term.kind >= Term::Fill)
                    return t < 1 ? a : b;
                terms[term.kind] += term.value * term.sign * (1 - t);
            }
            for (const Term& term : bd) {
                if (term.kind >= Term::Fill)
                    return t < 1 ? a : b;
                terms[term.kind] += term.value * term.sign * t;
            }
            constexpr const char* units[] = {"px", "%", "%c", "%cm", "%sm", "%x", "%y"};
            std::string value;
            for (size_t i = 0; i < terms.size(); ++i) {
                if (std::abs(terms[i]) < 0.000001)
                    continue;
                if (!value.empty())
                    value += terms[i] < 0 ? " - " : " + ";
                else if (terms[i] < 0)
                    value += '-';
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.6f", std::abs(terms[i]));
                value += buf;
                value += units[i];
            }
            return value.empty() ? json::Value(0.0) : json::Value(std::move(value));
        }

    }
    void Evaluator::RunAnimation(const std::string& ref, const std::string& ns, const std::string& key,
                                 LNode* n, std::unordered_map<std::string, json::Value>& out,
                                 const Vars* vars, const json::Value* inlineHead) {
        AnimHost* host = services.anim;
        if (!host || (!inlineHead && (!services.animDef || ref.empty())))
            return;
        struct Step {
            json::Value def;
            double duration = 0;
            std::shared_ptr<const AsepriteAnimation> sprite;
        };
        std::vector<Step> chain;
        std::unordered_map<std::string, size_t> visited;
        size_t loopStart = SIZE_MAX;
        std::string cur = ref, currentNs = ns;
        json::Value inlineDef = inlineHead ? *inlineHead : json::Value();
        while ((!cur.empty() || inlineDef.IsObject()) && chain.size() < 64) {
            if (!cur.empty()) {
                const auto hit = visited.find(cur);
                if (hit != visited.end()) {
                    loopStart = hit->second;
                    break;
                }
                visited[cur] = chain.size();
            }
            json::Value def = inlineDef.IsObject() ? std::move(inlineDef)
                              : services.animDef   ? services.animDef(cur, currentNs)
                                                   : json::Value();
            inlineDef = {};
            if (vars)
                def = Substitute(def, *vars);
            if (!def.IsObject())
                break;
            Step s;
            const std::string type = def.Find("anim_type") ? def.Find("anim_type")->StringOr("") : "";
            if (type.empty())
                break;
            s.duration =
                std::clamp(def.Find("duration") ? def.Find("duration")->NumberOr(0) : 0.0, 0.0, 86400.0);
            if (type == "aseprite_flip_book" && n && services.textureAnimation) {
                s.sprite = services.textureAnimation(n->Str("texture"));
                if (s.sprite)
                    s.duration = s.sprite->duration;
            } else if (type == "flip_book" && s.duration <= 0) {
                const double fps =
                    std::clamp(def.Find("fps") ? def.Find("fps")->NumberOr(1) : 1.0, 0.01, 1000.0);
                const double frames = std::clamp(
                    def.Find("frame_count") ? def.Find("frame_count")->NumberOr(1) : 1.0, 1.0, 16384.0);
                s.duration = frames / fps;
            }
            if ((type == "flip_book" || type == "aseprite_flip_book") && def.Find("reversible") &&
                Truthy(*def.Find("reversible")))
                s.duration *= 2;
            if (const auto dot = cur.find('.'); dot != std::string::npos)
                currentNs = cur.substr(cur.starts_with('@') ? 1 : 0, dot - (cur.starts_with('@') ? 1 : 0));
            const auto* next = def.Find("next");
            cur = next && next->IsString() ? next->string : std::string();
            if (next && next->IsObject())
                inlineDef = *next;
            const bool loop = (type == "aseprite_flip_book" || type == "flip_book") &&
                              (!def.Find("looping") || Truthy(*def.Find("looping")));
            if (cur.empty() && !inlineDef.IsObject() && loop && s.duration > 0)
                loopStart = chain.size();
            s.def = std::move(def);
            chain.push_back(std::move(s));
        }
        if (chain.empty())
            return;
        auto& rec = host->recs[key];
        if (rec.seen == 0 || rec.step >= chain.size()) {
            rec = AnimHost::Rec{};
            rec.start = rec.lastTick = rec.activation =
                host->now - (n ? std::max(0.0, n->initialAnimationAge) : 0.0);
        }
        rec.seen = host->epoch;
        if (n)
            rec.ownerKey = n->instanceKey;
        double delta = std::max(0.0, host->now - rec.lastTick);
        rec.lastTick = host->now;
        auto eventSerial = [&](const std::string& name) -> uint64_t {
            const auto it = host->eventSerials.find(name);
            return it == host->eventSerials.end() ? 0 : it->second;
        };
        auto str = [](const json::Value& v, const char* field) {
            const auto* x = v.Find(field);
            return x ? x->StringOr("") : std::string();
        };
        const auto& head = chain.front().def;
        const auto& activeDef = chain[rec.step].def;
        const std::string resetName = n ? n->Str("animation_reset_name") : std::string();
        const auto reset =
            std::max(eventSerial(resetName), std::max(eventSerial(str(head, "animation_reset_name")),
                                                      eventSerial(str(activeDef, "reset_event"))));
        if (reset > rec.resetSerial && (!head.Find("resettable") || Truthy(*head.Find("resettable")))) {
            rec.resetSerial = reset;
            rec.step = 0;
            rec.stepElapsed = 0;
            rec.started = rec.finished = false;
            rec.written.clear();
            rec.initial.clear();
            rec.destroyName.clear();
            rec.activation = host->now;
            delta = 0;
        }
        // Repeated play events can restart a completed head. An event with the
        // same timestamp still has its own serial (e.g. two button presses).
        const std::string headPlay = str(head, "play_event");
        const auto play = eventSerial(headPlay);
        if (rec.started && play > rec.playSerial &&
            (!head.Find("resettable") || Truthy(*head.Find("resettable")))) {
            rec.step = 0;
            rec.stepElapsed = 0;
            rec.started = rec.finished = false;
            rec.written.clear();
            rec.initial.clear();
            rec.activation = host->now;
            delta = 0;
            rec.transitionEvent.clear();
        }
        auto currentOf = [&](const std::string& type) -> json::Value {
            if (const auto it = rec.written.find(type); it != rec.written.end())
                return it->second;
            if (n) {
                const auto* v = n->Get(type == "clip" ? "clip_ratio" : type.c_str());
                if (v && (v->IsArray() || v->IsNumber()))
                    return *v;
            }
            if (type == "alpha")
                return json::Value(1.0);
            if (type == "clip")
                return json::Value(0.0);
            auto z = json::Value::MakeArray();
            const size_t count = type == "color" ? 4 : 2;
            for (size_t i = 0; i < count; ++i)
                z.Push(json::Value(type == "color" ? 1.0 : 0.0));
            return z;
        };
        for (int transitions = 0; !rec.finished && transitions < 64; ++transitions) {
            const auto& step = chain[rec.step];
            const auto& def = step.def;
            const std::string type = str(def, "anim_type");
            const std::string gate = str(def, "play_event");
            if (!rec.started) {
                if (!gate.empty()) {
                    const uint64_t serial = eventSerial(gate);
                    if (serial <= rec.playSerial)
                        break;
                    const double eventTime = host->events.at(gate);
                    // Initial screen entry may have been dispatched before the
                    // first evaluation; later chain links cannot use stale events.
                    if (rec.step != 0 && eventTime < rec.activation)
                        break;
                    rec.playSerial = serial;
                    if (gate.starts_with("screen.")) {
                        rec.transitionEvent = gate;
                        // A screen event owns one finite traversal of its chain, not
                        // unrelated decorative loops or a later event-gated step.
                        double duration = 0;
                        for (size_t i = rec.step; i < chain.size(); ++i) {
                            if (i != rec.step && !str(chain[i].def, "play_event").empty())
                                break;
                            duration += chain[i].duration;
                        }
                        rec.transitionUntil = eventTime + duration;
                    }
                    delta = std::min(delta, std::max(0.0, host->now - eventTime));
                }
                rec.started = true;
                rec.initial.clear();
                rec.initial[type] = currentOf(type);
                const auto startEvent = str(def, "start_event");
                if (!startEvent.empty())
                    host->Fire(startEvent);
            }
            const double d = step.duration;
            const double elapsed = std::min(d, rec.stepElapsed + delta);
            double sample = elapsed;
            if ((type == "flip_book" || type == "aseprite_flip_book") && def.Find("reversible") &&
                Truthy(*def.Find("reversible")) && d > 0)
                sample = elapsed <= d / 2 ? elapsed : d - elapsed;
            if (type == "aseprite_flip_book" && step.sprite) {
                if (const auto* frame = step.sprite->Sample(sample, false)) {
                    auto uv = json::Value::MakeArray();
                    uv.Push(json::Value(frame->x));
                    uv.Push(json::Value(frame->y));
                    rec.written["uv"] = std::move(uv);
                    if (n && !n->Get("uv_size")) {
                        auto size = json::Value::MakeArray();
                        size.Push(json::Value(frame->w));
                        size.Push(json::Value(frame->h));
                        rec.written["uv_size"] = std::move(size);
                    }
                }
            } else if (type == "flip_book") {
                const double fps =
                    std::clamp(def.Find("fps") ? def.Find("fps")->NumberOr(1) : 1.0, 0.01, 1000.0);
                const int frames = static_cast<int>(std::clamp(
                    def.Find("frame_count") ? def.Find("frame_count")->NumberOr(1) : 1.0, 1.0, 16384.0));
                const int frame = static_cast<int>(
                    std::clamp(std::floor(sample * fps), 0.0, static_cast<double>(frames - 1)));
                double ix = 0, iy = 0, sx = 0, sy = 0;
                if (const auto* uv = def.Find("initial_uv"); uv && uv->IsArray() && uv->array.size() >= 2) {
                    ix = uv->array[0].NumberOr(0);
                    iy = uv->array[1].NumberOr(0);
                }
                if (const auto* fs = def.Find("frame_step"); fs && fs->IsArray() && fs->array.size() >= 2) {
                    sx = fs->array[0].NumberOr(0);
                    sy = fs->array[1].NumberOr(0);
                } else if (const auto* fs = def.Find("frame_step"); fs && fs->IsNumber()) {
                    if (str(def, "orientation") == "vertical")
                        sy = fs->number;
                    else
                        sx = fs->number;
                } else if (n) {
                    const auto* uv = n->Get("uv_size");
                    if (uv && uv->IsArray() && uv->array.size() >= 2) {
                        if (str(def, "orientation") == "vertical")
                            sy = uv->array[1].NumberOr(0);
                        else
                            sx = uv->array[0].NumberOr(0);
                    }
                }
                auto uv = json::Value::MakeArray();
                uv.Push(json::Value(ix + sx * frame));
                uv.Push(json::Value(iy + sy * frame));
                rec.written["uv"] = std::move(uv);
            } else if (type == "alpha" || type == "offset" || type == "size" || type == "uv" ||
                       type == "color" || type == "clip") {
                const auto *from = def.Find("from"), *to = def.Find("to");
                const auto a = from ? *from : rec.initial[type];
                const auto b = to ? *to : a;
                auto value =
                    elapsed >= d ? b : LerpJson(a, b, Ease(str(def, "easing"), d > 0 ? elapsed / d : 1));
                if (type == "alpha" && value.IsNumber() && def.Find("scale_from_starting_alpha") &&
                    Truthy(*def.Find("scale_from_starting_alpha")))
                    value.number *= n ? n->Num("alpha", 1) : 1;
                rec.written[type] = std::move(value);
            }
            if (elapsed < d) {
                rec.stepElapsed = elapsed;
                host->animating = true;
                // A wait may precede an alpha/size/offset/clip animation. Record
                // that finite transition on its owner, not on unrelated controls.
                // Decorative flipbooks/loops must not postpone form validation forever.
                if (n && (loopStart == SIZE_MAX || rec.step < loopStart)) {
                    const size_t limit = std::min(chain.size(), loopStart);
                    for (size_t j = rec.step; j < limit; ++j) {
                        const auto& pending = chain[j].def;
                        if (j != rec.step && !str(pending, "play_event").empty())
                            break;
                        const auto property = str(pending, "anim_type");
                        if (property == "alpha" || property == "size" || property == "offset" ||
                            property == "clip") {
                            n->layoutAnimationPending = true;
                            break;
                        }
                    }
                }
                break;
            }
            delta = std::max(0.0, delta - (d - rec.stepElapsed));
            const auto end = str(def, "end_event");
            if (!end.empty())
                host->Fire(end);
            const auto* destroy = def.Find("destroy_at_end");
            if (destroy && n) {
                const std::string name =
                    destroy->IsBool() && destroy->boolean ? n->id : destroy->StringOr("");
                // Native destroy_at_end identifies an ancestor, not all rows
                // that happen to use the same template name.
                for (const auto* scope = activeScope; !name.empty() && scope; scope = scope->parent) {
                    if (scope->owner && scope->owner->id == name) {
                        rec.destroyName = scope->owner->instanceKey;
                        break;
                    }
                }
                if (!rec.destroyName.empty()) {
                    host->destroyed.insert(rec.destroyName);
                    rec.finished = true;
                    host->animating = true;
                    break;
                }
            }
            if (rec.step + 1 < chain.size())
                ++rec.step;
            else if (loopStart != SIZE_MAX) {
                if (loopStart == rec.step && d > 0) {
                    delta = std::fmod(delta, d);
                    rec.stepElapsed = 0;
                    rec.activation = host->now - delta;
                    continue; // A running loop does not require a new play event.
                }
                rec.step = loopStart;
            } else {
                rec.finished = true;
                if (def.Find("reset_on_end") && Truthy(*def.Find("reset_on_end")))
                    rec.written.clear();
                break;
            }
            rec.stepElapsed = 0;
            rec.started = false;
            rec.activation = host->now - delta;
            if (transitions == 63)
                host->animating = true;
        }
        for (const auto& [prop, value] : rec.written)
            out.insert_or_assign(prop, value);
    }

    void Evaluator::ApplyAnimations(LNode& n, const std::string& instanceKey, const Vars* vars) {
        if (!services.anim || !n.src)
            return;
        std::unordered_set<std::string> seen;
        std::unordered_map<std::string, json::Value> out;
        std::unordered_map<std::string, uint64_t> priorities;
        auto run = [&](const json::Value& v, const std::string& slot) {
            std::string key;
            std::unordered_map<std::string, json::Value> changes;
            if (v.IsString() && v.string.starts_with('@') && seen.insert(v.string).second) {
                key = instanceKey + "|" + v.string;
                RunAnimation(v.string, n.src->ns, key, &n, changes, vars);
            } else if (v.IsObject() && v.Find("anim_type")) {
                key = instanceKey + "|inline:" + slot;
                RunAnimation("", n.src->ns, key, &n, changes, vars, &v);
            }
            if (key.empty())
                return;
            const auto rec = services.anim->recs.find(key);
            const auto serial = rec == services.anim->recs.end() ? 0 : rec->second.playSerial;
            for (auto& [prop, value] : changes) {
                if (serial < priorities[prop])
                    continue;
                priorities[prop] = serial;
                out.insert_or_assign(prop, std::move(value));
            }
        };
        if (const auto* list = n.Get("anims"); list && list->IsArray())
            for (size_t i = 0; i < list->array.size(); ++i)
                run(list->array[i], "anims:" + std::to_string(i));
        for (const char* key : {"alpha", "offset", "size", "uv", "color", "clip_ratio"})
            if (const auto* v = n.Get(key))
                run(*v, key);
        for (auto& [type, value] : out) {
            if (type == "clip") {
                if (value.IsNumber())
                    n.bag.Set("#clip_ratio", value);
            } else
                n.p.Set(type, value);
        }
    }

    std::string Evaluator::AnimKey(const LNode& n) const {
        return n.instanceKey.empty() ? n.id : n.instanceKey;
    }

    float Evaluator::AnimatedAlpha(const std::string& reference, std::string_view path) const {
        json::Value v;
        if (IsHudTextBackdrop(reference, path) && data.Global("#hud_text_background_alpha", v) &&
            v.IsNumber())
            return static_cast<float>(v.number);
        if (reference.contains("chat") && data.Global("#chat_alpha", v) && v.IsNumber())
            return static_cast<float>(v.number);
        if (HasPersistentHudTextBackdrop(reference) || HasPersistentHudTextBackdrop(path))
            return 1.0f;
        if (reference.contains("item_name") && data.Global("#item_name_alpha", v) && v.IsNumber())
            return static_cast<float>(v.number);
        if (reference.contains("actionbar") && data.Global("#actionbar_alpha", v) && v.IsNumber())
            return static_cast<float>(v.number);
        if (reference.contains("title") && data.Global("#title_alpha", v) && v.IsNumber())
            return static_cast<float>(v.number);
        return 1.0f;
    }

}
