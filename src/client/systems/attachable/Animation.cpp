#include <cstdlib>
#include "util/Angles.hpp"
#include "client/systems/attachable/Animation.hpp"
#include "client/systems/attachable/KeyframeSearch.hpp"
#include "client/systems/attachable/Geometry.hpp"
#include <cctype>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace perlin::attachable {
    namespace {
        using molang::Expr;

        constexpr float kLeastWeight = std::numeric_limits<float>::epsilon();

        std::shared_ptr<Expr> ParseValue(const Json& v) {
            if (v.IsNumber())
                return Expr::Constant(v.NumberOr());
            if (v.IsString())
                return Expr::Parse(v.StringOrEmpty());
            if (v.IsBool())
                return Expr::Constant(v.BoolOr() ? 1.0 : 0.0);
            return Expr::Constant(0);
        }

        bool ParseVec3(const Json& v, Vec3Expr& out) {
            std::array<std::shared_ptr<Expr>, 3> e;
            if (v.IsArray() && v.ArrayOrEmpty().size() >= 3) {
                for (size_t i = 0; i < 3; i++)
                    e[i] = ParseValue(v.ArrayOrEmpty()[i]);
            } else if (v.IsNumber() || v.IsString() || (v.IsArray() && v.ArrayOrEmpty().size() == 1)) {
                e.fill(ParseValue(v.IsArray() ? v.ArrayOrEmpty()[0] : v));
                out.uniform = true;
            } else {
                return false;
            }
            out.present = true;
            out.dynamicAxes = 0;
            for (int axis = 0; axis < 3; ++axis) {
                if (e[axis]->Ok() && e[axis]->IsConstant())
                    out.fixed[axis] = static_cast<float>(e[axis]->ConstantValue());
                else
                    out.dynamicAxes |= 1u << axis;
            }
            if (out.dynamicAxes)
                out.expressions = std::make_shared<const std::array<std::shared_ptr<Expr>, 3>>(std::move(e));
            else
                out.expressions.reset();
            return true;
        }

        std::vector<AxisTurn> ParseTurns(const Json& v) {
            std::vector<AxisTurn> turns;
            for (const Json& turn : v.ArrayOrEmpty())
                for (const auto& [axis, degrees] : turn.ObjectOrEmpty())
                    if (axis.size() == 1 && axis[0] >= 'x' && axis[0] <= 'z')
                        turns.push_back({axis[0] - 'x', ParseValue(degrees)});
            return turns;
        }

        glm::vec3 EulerAngles(const glm::mat4& m) {
            const float y = std::asin(std::clamp(-m[0][2], -1.0f, 1.0f));
            if (std::abs(m[0][2]) > 0.99999f)
                return glm::degrees(glm::vec3(-std::atan2(-m[2][1], m[1][1]), y, 0.0f));
            return glm::degrees(glm::vec3(-std::atan2(m[1][2], m[2][2]), y, -std::atan2(m[0][1], m[0][0])));
        }

        // Turns every axis the short way.
        void BlendShortest(Pose& pose, const Pose& from, const Pose& to, float amount, float weight) {
            const auto blend = [&](const std::string& bone, const BoneXform& a, const BoneXform& b) {
                BoneXform& x = pose[bone];
                glm::vec3 turn = b.rotation - a.rotation;
                for (int axis = 0; axis < 3; ++axis)
                    turn[axis] = math::WrapDegrees(turn[axis]);
                x.position += glm::mix(a.position, b.position, amount) * weight;
                x.rotation += (a.rotation + turn * amount) * weight;
                x.scale *= glm::mix(glm::vec3(1.0f), glm::mix(a.scale, b.scale, amount), weight);
                x.entityRelativeRotation |= a.entityRelativeRotation || b.entityRelativeRotation;
            };
            for (const auto& [bone, a] : from) {
                const auto b = to.find(bone);
                blend(bone, a, b == to.end() ? BoneXform{} : b->second);
            }
            for (const auto& [bone, b] : to)
                if (!from.contains(bone))
                    blend(bone, {}, b);
        }

        void ParseCues(const Json& v, std::vector<ParticleCue>& out) {
            const auto one = [&](const Json& o) {
                if (!o.IsObject())
                    return;
                ParticleCue cue;
                if (const Json* e = o.Find("effect"))
                    cue.effect = e->StringOr("");
                if (const Json* l = o.Find("locator"))
                    cue.locator = l->StringOr("");
                if (const Json* s = o.Find("pre_effect_script"); s && s->IsString())
                    cue.preScript = s->StringOrEmpty();
                if (!cue.effect.empty())
                    out.push_back(std::move(cue));
            };
            if (v.IsArray())
                for (const Json& item : v.ArrayOrEmpty())
                    one(item);
            else
                one(v);
        }

        void ParseChannel(const Json& v, Channel& out) {
            if (ParseVec3(v, out.constant)) {
                out.present = true;
                return;
            }
            if (!v.IsObject())
                return;
            out.keys.reserve(v.ObjectOrEmpty().size());
            for (const auto& [key, frame] : v.ObjectOrEmpty()) {
                Keyframe k;
                k.time = static_cast<float>(std::atof(key.c_str()));
                if (frame.IsObject()) {
                    if (const Json* mode = frame.Find("lerp_mode"))
                        k.catmullRom = mode->StringOr("") == "catmullrom";
                    if (const Json* pre = frame.Find("pre"))
                        ParseVec3(*pre, k.pre);
                    if (const Json* post = frame.Find("post"))
                        ParseVec3(*post, k.post);
                    if (!k.pre.present)
                        k.pre = k.post;
                    if (!k.post.present)
                        k.post = k.pre;
                } else {
                    ParseVec3(frame, k.post);
                    k.pre = k.post;
                }
                if (k.post.present)
                    out.keys.push_back(std::move(k));
            }
            std::ranges::sort(out.keys, [](const Keyframe& a, const Keyframe& b) {
                return a.time < b.time;
            });
            out.orderedFiniteKeys = std::ranges::all_of(out.keys, [](const Keyframe& k) {
                return std::isfinite(k.time);
            });
            out.present = !out.keys.empty();
        }
    }

    glm::vec3 Vec3Expr::Eval(molang::Scope& scope) const {
        if (!present)
            return glm::vec3(0.0f);
        if (!expressions) {
            scope.thisValue = scope.thisVec[uniform ? 0 : 2];
            return fixed;
        }
        const auto& e = *expressions;
        glm::vec3 out = fixed;
        if (uniform) {
            scope.thisValue = scope.thisVec[0];
            return glm::vec3(static_cast<float>(e[0]->Number(scope)));
        }
        // Constant axes still affect the final observable value of this.
        if (dynamicAxes & 1) {
            scope.thisValue = scope.thisVec[0];
            out.x = static_cast<float>(e[0]->Number(scope));
        }
        if (dynamicAxes & 2) {
            scope.thisValue = scope.thisVec[1];
            out.y = static_cast<float>(e[1]->Number(scope));
        }
        scope.thisValue = scope.thisVec[2];
        if (dynamicAxes & 4)
            out.z = static_cast<float>(e[2]->Number(scope));
        return out;
    }

    namespace {
        // The value of the keys around a time. "read" gives the value of a key, and "start" hears of the
        // share of the key before.
        template <class Read, class Start>
        glm::vec3 Curve(const std::vector<Keyframe>& keys, float time, bool ordered, double& lerpTime,
                        Read&& read, Start&& start) {
            if (time < keys.front().time)
                return read(keys.front().pre);
            if (time >= keys.back().time) {
                lerpTime = 1;
                return read(keys.back().post);
            }
            const size_t i = KeyframeInterval(std::span<const Keyframe>(keys), time, ordered);
            const Keyframe& a = keys[i];
            const Keyframe& b = keys[i + 1];
            const float span = b.time - a.time;
            const float t = span > 0 ? (time - a.time) / span : 0.0f;
            lerpTime = t;
            const glm::vec3 p1 = read(a.post);
            if (!a.catmullRom) {
                start(p1, t);
                return glm::mix(p1, read(b.pre), t);
            }
            // The curve runs through the later value of a key and goes straight on at both ends.
            const glm::vec3 p2 = read(b.post);
            const glm::vec3 p0 = i > 0 ? read(keys[i - 1].post) : 2.0f * p1 - p2;
            const glm::vec3 p3 = i + 2 < keys.size() ? read(keys[i + 2].post) : 2.0f * p2 - p1;
            return 0.5f * (2.0f * p1 + (p2 - p0) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t +
                           (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t * t * t);
        }

        struct RestoreLerp {
            double& value;
            double previous;
            ~RestoreLerp() {
                value = previous;
            }
        };

        bool OnlyNumbers(const Channel& channel) {
            return !channel.constant.expressions && std::ranges::none_of(channel.keys, [](const Keyframe& k) {
                return k.pre.expressions || k.post.expressions;
            });
        }
    }

    glm::vec3 Channel::Eval(molang::Scope& scope, float time, float weight) const {
        if (plain) {
            double lerpTime = 0;
            return keys.empty() ? constant.fixed
                                : Curve(
                                      keys, time, orderedFiniteKeys, lerpTime,
                                      [](const Vec3Expr& value) {
                                          return value.fixed;
                                      },
                                      [](const glm::vec3&, float) {});
        }
        RestoreLerp restore{scope.keyFrameLerpTime, scope.keyFrameLerpTime};
        scope.keyFrameLerpTime = 0;
        if (keys.empty())
            return constant.Eval(scope);
        return Curve(
            keys, time, orderedFiniteKeys, scope.keyFrameLerpTime,
            [&](const Vec3Expr& value) {
                return value.Eval(scope);
            },
            [&](const glm::vec3& p1, float t) {
                for (int axis = 0; axis < 3; ++axis)
                    scope.thisVec[axis] += p1[axis] * (1.0f - t) * weight;
            });
    }

    void AnimationLibrary::LoadAnimations(const std::string& text, AnimationLibrary* superseded) {
        Json doc;
        std::string error;
        if (!Json::Parse(text, doc, error) || !doc.IsObject())
            return;
        const Json* list = doc.Find("animations");
        if (!list || !list->IsObject())
            return;
        for (const auto& [id, def] : list->ObjectOrEmpty()) {
            if (!def.IsObject())
                continue;
            Animation a;
            std::map<std::string, BoneAnimation> sortedBones;
            if (const Json* loop = def.Find("loop")) {
                if (loop->IsBool() && loop->BoolOr())
                    a.loop = Animation::Loop::Yes;
                else if (loop->IsString() && loop->StringOrEmpty() == "hold_on_last_frame")
                    a.loop = Animation::Loop::HoldOnLastFrame;
            }
            if (const Json* len = def.Find("animation_length"))
                a.length = static_cast<float>(len->NumberOr(0));
            a.overridePrevious = def.Find("override_previous_animation") &&
                                 def.Find("override_previous_animation")->BoolOr(false);
            if (const Json* u = def.Find("anim_time_update"))
                a.animTimeUpdate = ParseValue(*u);
            if (const Json* w = def.Find("blend_weight"))
                a.blendWeight = ParseValue(*w);
            if (const Json* d = def.Find("start_delay"))
                a.startDelay = ParseValue(*d);
            // A given length still covers every key but the last one.
            const bool measured = !def.Find("animation_length");
            if (const Json* bones = def.Find("bones"); bones && bones->IsObject()) {
                for (const auto& [name, anim] : bones->ObjectOrEmpty()) {
                    BoneAnimation b;
                    if (const Json* r = anim.Find("rotation")) {
                        b.turns = ParseTurns(*r);
                        if (b.turns.empty())
                            ParseChannel(*r, b.rotation);
                    }
                    const Json* relative = anim.Find("relative_to");
                    const Json* frame = relative ? relative->Find("rotation") : nullptr;
                    b.entityRelativeRotation = frame && frame->StringOr("") == "entity";
                    if (const Json* p = anim.Find("position"))
                        ParseChannel(*p, b.position);
                    if (const Json* s = anim.Find("scale"))
                        ParseChannel(*s, b.scale);
                    std::string lower = name;
                    for (char& c : lower)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    for (const Channel* c : {&b.rotation, &b.position, &b.scale}) {
                        if (measured && !c->keys.empty())
                            a.length = std::max(a.length, c->keys.back().time);
                        else if (c->keys.size() > 1)
                            a.length = std::max(a.length, c->keys[c->keys.size() - 2].time);
                    }
                    sortedBones[lower] = std::move(b);
                }
            }
            Channel* last = nullptr;
            for (auto& [name, bone] : sortedBones)
                for (Channel* c : {&bone.rotation, &bone.position, &bone.scale})
                    if (c->present) {
                        c->plain = OnlyNumbers(*c);
                        last = c;
                    }
            if (last)
                last->plain = false;
            a.bones.entries.reserve(sortedBones.size());
            for (auto& [name, bone] : sortedBones) {
                bone.namePrint = Pose::fingerprint(name);
                a.bones.entries.emplace_back(name, std::move(bone));
            }
            if (const Json* fx = def.Find("particle_effects"); fx && fx->IsObject()) {
                for (const auto& [key, cues] : fx->ObjectOrEmpty()) {
                    std::vector<ParticleCue> list;
                    ParseCues(cues, list);
                    const float time = static_cast<float>(std::atof(key.c_str()));
                    for (ParticleCue& cue : list)
                        a.particles.emplace_back(time, std::move(cue));
                }
                std::ranges::sort(a.particles, [](const auto& x, const auto& y) {
                    return x.first < y.first;
                });
            }
            if (const Json* timeline = def.Find("timeline")) {
                for (const auto& [key, events] : timeline->ObjectOrEmpty()) {
                    const float time = static_cast<float>(std::atof(key.c_str()));
                    if (measured)
                        a.length = std::max(a.length, time);
                    const auto add = [&](const Json& event) {
                        const std::string text = event.StringOr("");
                        if (text.empty() || text.front() == '/' || text.front() == '@')
                            return;
                        if (auto script = Expr::Parse(text); script->Ok())
                            a.scripts.emplace_back(time, std::move(script));
                    };
                    if (events.IsArray())
                        std::ranges::for_each(events.ArrayOrEmpty(), add);
                    else
                        add(events);
                }
                std::ranges::stable_sort(a.scripts, {}, [](const auto& entry) {
                    return entry.first;
                });
            }
            a.source = std::hash<std::string>()(def.Dump());
            animations[id] = std::move(a);
            if (superseded)
                superseded->animations.erase(id);
        }
    }

    const Animation* AnimationLibrary::Find(const std::string& id, const AnimationLibrary* overrides) const {
        if (overrides) {
            if (const auto* animation = overrides->Find(id))
                return animation;
        }
        const auto it = animations.find(id);
        return it == animations.end() ? nullptr : &it->second;
    }

    void AnimationLibrary::LoadControllers(const std::string& text) {
        Json doc;
        std::string error;
        if (!Json::Parse(text, doc, error) || !doc.IsObject())
            return;
        const Json* list = doc.Find("animation_controllers");
        if (!list || !list->IsObject())
            return;
        for (const auto& [id, def] : list->ObjectOrEmpty()) {
            Controller c;
            if (const Json* init = def.Find("initial_state"))
                c.initial = init->StringOr("default");
            if (const Json* states = def.Find("states"); states && states->IsObject()) {
                for (const auto& [name, st] : states->ObjectOrEmpty()) {
                    State s;
                    if (const Json* shortest = st.Find("blend_via_shortest_path"))
                        s.shortestPath = shortest->BoolOr(false);
                    if (const Json* blend = st.Find("blend_transition")) {
                        if (blend->NumberOr(0) > 0) {
                            s.blend.emplace(static_cast<float>(blend->NumberOr()), 0.0f);
                        } else if (blend->IsObject()) {
                            for (const auto& [key, value] : blend->ObjectOrEmpty()) {
                                char* end = nullptr;
                                const float time = std::strtof(key.c_str(), &end);
                                if (end != key.c_str() && *end == 0 && std::isfinite(time) && time >= 0 &&
                                    value.IsNumber())
                                    s.blend[time] = static_cast<float>(value.NumberOr());
                            }
                        }
                        if (!s.blend.empty())
                            s.blend.emplace(0.0f, 1.0f);
                    }
                    const auto readList =
                        [&](const char* key,
                            std::vector<std::pair<std::string, std::shared_ptr<Expr>>>& dest) {
                            const Json* arr = st.Find(key);
                            if (!arr || !arr->IsArray())
                                return;
                            for (const Json& item : arr->ArrayOrEmpty()) {
                                if (item.IsString())
                                    dest.emplace_back(item.StringOrEmpty(), nullptr);
                                else if (item.IsObject())
                                    for (const auto& [target, cond] : item.ObjectOrEmpty())
                                        dest.emplace_back(target, ParseValue(cond));
                            }
                        };
                    readList("animations", s.animations);
                    for (auto& entry : s.animations)
                        for (char& ch : entry.first)
                            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    readList("transitions", s.transitions);
                    for (const char* key : {"on_entry", "on_exit"}) {
                        const Json* arr = st.Find(key);
                        if (!arr || !arr->IsArray())
                            continue;
                        for (const Json& item : arr->ArrayOrEmpty())
                            if (item.IsString())
                                (std::string(key) == "on_entry" ? s.onEntry : s.onExit)
                                    .push_back(Expr::Parse(item.StringOrEmpty()));
                    }
                    if (const Json* fx = st.Find("particle_effects"))
                        ParseCues(*fx, s.particles);
                    c.states[name] = std::move(s);
                }
            }
            for (auto& [name, state] : c.states) {
                // A controller takes only the first successful transition.
                // Filter unknown targets before pruning unreachable edges.
                std::erase_if(state.transitions, [&](const auto& transition) {
                    const auto& condition = transition.second;
                    return !condition || !c.states.contains(transition.first) ||
                           (condition->IsConstant() && condition->ConstantValue() == 0);
                });
                const auto stop = std::ranges::find_if(state.transitions, [](const auto& transition) {
                    return transition.second->IsConstant();
                });
                if (stop != state.transitions.end())
                    state.transitions.erase(std::next(stop), state.transitions.end());
                for (auto& [child, weight] : state.animations)
                    if (weight && weight->IsConstant() && weight->ConstantValue() == 1)
                        weight.reset();
            }
            c.source = std::hash<std::string>()(def.Dump());
            Controller& loaded = controllers[id];
            c.revision = loaded.revision + 1;
            loaded = std::move(c);
        }
    }

    const AnimationLibrary::Controller* AnimationLibrary::FindController(const std::string& id) const {
        const auto it = controllers.find(id);
        return it == controllers.end() ? nullptr : &it->second;
    }

    uint64_t AnimationLibrary::Source(const std::string& id) const {
        if (const Animation* animation = Find(id))
            return animation->source;
        const Controller* controller = FindController(id);
        return controller ? controller->source : 0;
    }

    std::optional<double> ClipPlayback::Advance(const Animation& animation, molang::Scope& scope,
                                                double delta, double& animTime) {
        if (!delay)
            delay = animation.startDelay ? std::max(0.0, animation.startDelay->Number(scope)) : 0.0;
        if (*delay > 0) {
            *delay -= delta;
            if (*delay > 0)
                return std::nullopt;
            delta = -std::exchange(*delay, 0.0);
        }
        animTime = time;
        time = animation.animTimeUpdate ? animation.animTimeUpdate->Number(scope) : time + delta;
        if (!std::isfinite(time))
            time = 0;
        finished = finished || time >= animation.length;
        double shown = time;
        switch (animation.loop) {
        case Animation::Loop::HoldOnLastFrame:
            shown = std::min(time, static_cast<double>(animation.length));
            break;
        case Animation::Loop::No:
            if (time > animation.length)
                return std::nullopt;
            break;
        case Animation::Loop::Yes:
            if (animation.length > 0 && time > animation.length)
                shown = time = std::fmod(time, animation.length);
            break;
        }
        animTime = shown;
        return shown;
    }

    float AnimationLibrary::State::OutgoingWeight(float elapsed) const {
        const auto next = blend.upper_bound(elapsed);
        if (blend.empty() || next == blend.begin())
            return 0;
        if (next == blend.end())
            return std::clamp(blend.rbegin()->second, 0.0f, 1.0f);
        const auto prev = std::prev(next);
        const float fraction = (elapsed - prev->first) / (next->first - prev->first);
        return std::clamp(std::lerp(prev->second, next->second, fraction), 0.0f, 1.0f);
    }

    StateTimeGuard::~StateTimeGuard() {
        scope.stateTime = previous;
    }

    void Playback::StatePlayback::Restart() {
        time = 0;
        finished = false;
        for (Playback& child : children)
            child.Restart();
    }

    // A controller keeps its state and starts that one again.
    void Playback::Restart() {
        finished = false;
        clip = {};
        fired = -1;
        if (const auto running = std::ranges::find(states, state, &StatePlayback::name);
            running != states.end())
            running->Restart();
    }

    void Playback::Play(const Playable& playable, PlaybackFrame& frame, float weight, Pose& pose, int depth) {
        if (!(weight >= kLeastWeight) || depth > 4)
            return;
        if (playable.controller)
            PlayController(*playable.controller, frame, weight, pose, depth);
        else if (playable.animation)
            PlayClip(*playable.animation, frame, weight, pose);
    }

    void Playback::PlayClip(const Animation& animation, PlaybackFrame& frame, float weight, Pose& pose) {
        if (animation.blendWeight)
            weight *= static_cast<float>(animation.blendWeight->Number(frame.scope));
        if (!(weight >= kLeastWeight))
            return;
        const auto time = clip.Advance(animation, frame.scope, frame.delta, frame.animTime);
        finished = clip.finished;
        if (!time && !finished)
            return;
        const double now = time.value_or(animation.length);
        const auto due = [&](float at) {
            return now >= fired ? at > fired && at <= now : at > fired || at <= now;
        };
        if (frame.fire)
            for (const auto& [at, cue] : animation.particles)
                if (due(at))
                    frame.fire(cue);
        for (const auto& [at, script] : animation.scripts)
            if (due(at))
                script->Eval(frame.scope);
        fired = now;
        if (time)
            Apply(animation, frame.scope, static_cast<float>(now), weight, pose);
    }

    void Playback::Enter(const AnimationLibrary::Controller& controller, const std::string& next,
                         PlaybackFrame& frame) {
        previous.clear();
        located = {};
        const bool changed = next != state;
        if (changed) {
            if (const auto left = controller.states.find(state); left != controller.states.end()) {
                for (const auto& script : left->second.onExit)
                    script->Eval(frame.scope);
                if (!left->second.blend.empty())
                    previous = state;
            }
            fade = frame.delta;
            state = next;
        }
        states[IndexOf(state)].Restart();
        frame.scope.stateTime = 0;
        const auto entered = controller.states.find(state);
        if (!changed || entered == controller.states.end())
            return;
        for (const auto& script : entered->second.onEntry)
            script->Eval(frame.scope);
        if (frame.fire)
            for (const ParticleCue& cue : entered->second.particles)
                frame.fire(cue);
    }

    size_t Playback::IndexOf(const std::string& name) {
        const auto found = std::ranges::find(states, name, &StatePlayback::name);
        const auto index = static_cast<size_t>(found - states.begin());
        if (found == states.end())
            states.push_back({.name = name});
        return index;
    }

    void Playback::Locate(const AnimationLibrary::Controller& controller, const PlaybackFrame& frame) {
        if (located.controller == &controller && located.revision == controller.revision &&
            located.source == frame.source && frame.source != 0)
            return;
        const auto find = [&](const std::string& name) {
            const auto found = controller.states.find(name);
            return found == controller.states.end() ? nullptr : &found->second;
        };
        located = {
            &controller, controller.revision, frame.source, find(state), find(previous), IndexOf(state), 0};
        if (located.previous)
            located.leaving = IndexOf(previous);
        const auto name = [&](const AnimationLibrary::State* definition, StatePlayback& playback) {
            if (!definition)
                return;
            playback.children.resize(definition->animations.size());
            for (size_t i = 0; i < playback.children.size(); ++i)
                playback.children[i].playable = frame.find(definition->animations[i].first);
        };
        name(located.state, states[located.playing]);
        name(located.previous, states[located.leaving]);
    }

    void Playback::AdvanceState(const AnimationLibrary::Controller& controller, PlaybackFrame& frame) {
        if (state.empty()) {
            Enter(controller, controller.initial, frame);
            return;
        }
        Locate(controller, frame);
        StatePlayback& running = states[located.playing];
        frame.scope.stateTime = running.time;
        if (frame.delta <= 0 || !located.state)
            return;
        running.time += frame.delta;
        frame.scope.stateTime = frame.animTime = running.time;
        fade += frame.delta;
        frame.allFinished = true;
        frame.anyFinished = false;
        for (const Playback& child : running.children) {
            if (!child.playable.animation && !child.playable.controller)
                continue;
            frame.allFinished = frame.allFinished && child.finished;
            frame.anyFinished = frame.anyFinished || child.finished;
        }
        for (const auto& [target, condition] : located.state->transitions)
            if (condition->Test(frame.scope)) {
                Enter(controller, target, frame);
                return;
            }
    }

    void Playback::PlayState(const AnimationLibrary::State& definition, StatePlayback& running,
                             PlaybackFrame& frame, float weight, Pose& pose, int depth) {
        if (!(weight >= kLeastWeight))
            return;
        running.finished = true;
        for (size_t i = 0; i < definition.animations.size(); ++i) {
            const auto& blend = definition.animations[i].second;
            Playback& child = running.children[i];
            if (!child.playable.animation && !child.playable.controller)
                continue;
            const float share = blend ? static_cast<float>(blend->Number(frame.scope)) : 1.0f;
            child.Play(child.playable, frame, share * weight, pose, depth + 1);
            running.finished = running.finished && child.finished;
        }
    }

    void Playback::PlayController(const AnimationLibrary::Controller& controller, PlaybackFrame& frame,
                                  float weight, Pose& pose, int depth) {
        StateTimeGuard restore{frame.scope};
        AdvanceState(controller, frame);
        Locate(controller, frame);
        if (!located.state)
            return;
        const AnimationLibrary::State& current = *located.state;
        StatePlayback& running = states[located.playing];
        const float outgoing =
            located.previous ? located.previous->OutgoingWeight(static_cast<float>(fade)) : 0.0f;
        if (outgoing < kLeastWeight) {
            if (!previous.empty()) {
                previous.clear();
                located = {};
            }
            PlayState(current, running, frame, weight, pose, depth);
        } else if (StatePlayback& leaving = states[located.leaving]; !located.previous->shortestPath) {
            PlayState(*located.previous, leaving, frame, weight * outgoing, pose, depth);
            PlayState(current, running, frame, weight * (1.0f - outgoing), pose, depth);
        } else {
            Pose from, to;
            PlayState(*located.previous, leaving, frame, 1.0f, from, depth);
            PlayState(current, running, frame, 1.0f, to, depth);
            BlendShortest(pose, from, to, 1.0f - outgoing, weight);
        }
        finished = running.finished;
    }

    void Apply(const Animation& a, molang::Scope& scope, float time, float weight, Pose& pose) {
        if (a.overridePrevious)
            for (const auto& entry : a.bones)
                pose.erase(entry.first);
        // Compiled clip keys are unique. The first layer cannot hit a slot
        // inserted by another bone in the same clip.
        const bool firstLayer = pose.empty();
        for (const auto& [bone, anim] : a.bones) {
            const size_t slot = pose.clipSlot(bone, anim.namePrint, firstLayer);
            BoneXform& x = pose.bone(slot);
            const auto setThis = [&](const glm::vec3& v) {
                scope.thisVec[0] = v.x;
                scope.thisVec[1] = v.y;
                scope.thisVec[2] = v.z;
            };
            const auto sample = [&](const Channel& c, float influence = 0.f) {
                if (c.keys.empty()) {
                    if (c.plain)
                        return c.constant.fixed;
                    if (!c.constant.expressions && c.constant.present) {
                        scope.thisValue = scope.thisVec[c.constant.uniform ? 0 : 2];
                        return c.constant.fixed;
                    }
                    // Single-value expressions need the same lerp scope as keyed
                    // channels but no curve search or interpolation setup.
                    RestoreLerp restore{scope.keyFrameLerpTime, scope.keyFrameLerpTime};
                    scope.keyFrameLerpTime = 0;
                    return c.constant.Eval(scope);
                }
                return c.Eval(scope, time, influence);
            };
            if (anim.rotation.present) {
                if (!anim.rotation.plain)
                    setThis(x.rotation + (pose.skeleton ? pose.restRotation(slot) : glm::vec3(0.f)));
                x.rotation += sample(anim.rotation, weight) * weight;
                x.entityRelativeRotation |= anim.entityRelativeRotation && weight != 0.0f;
            }
            if (!anim.turns.empty()) {
                const glm::vec3 bind = pose.restRotation(slot);
                glm::mat4 turned = EulerZYX(x.rotation + bind);
                scope.thisValue = x.rotation.x + bind.x;
                for (const auto& [axis, degrees] : anim.turns) {
                    glm::vec3 turn(0.0f);
                    turn[axis] = static_cast<float>(degrees->Number(scope)) * weight;
                    turned = turned * EulerZYX(turn);
                    scope.thisValue = 0;
                }
                x.rotation = EulerAngles(turned) - bind;
            }
            if (anim.position.present) {
                if (!anim.position.plain)
                    setThis(pose.skeleton ? x.position + pose.restTranslation(slot) : x.position);
                x.position += sample(anim.position, weight) * weight;
            }
            if (anim.scale.present) {
                if (!anim.scale.plain)
                    setThis(x.scale);
                x.scale *= glm::mix(glm::vec3(1.0f), sample(anim.scale), weight);
            }
        }
    }

    const Bone* Pose::resting(size_t slot) {
        Mark& mark = marks[slot];
        if (skeleton && mark.searched != skeleton) {
            const auto found = std::ranges::find(skeleton->bones, bones[slot].first, &Bone::name);
            mark.rest = found == skeleton->bones.end() ? nullptr : &*found;
            mark.searched = skeleton;
        }
        return skeleton ? mark.rest : nullptr;
    }

    glm::vec3 Pose::restRotation(size_t slot) {
        const Bone* bone = resting(slot);
        return bone ? bone->rotation : glm::vec3(0.0f);
    }

    glm::vec3 Pose::restTranslation(size_t slot) {
        const Bone* bone = resting(slot);
        if (!bone)
            return glm::vec3(0.0f);
        const bool joined = bone->parent >= 0 && bone->parent < static_cast<int>(skeleton->bones.size());
        return bone->pivot -
               (joined ? skeleton->bones[static_cast<size_t>(bone->parent)].pivot : glm::vec3(0, 24, 0));
    }
}
