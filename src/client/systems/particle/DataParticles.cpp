#include <bit>
#include <chrono>
#include <molang/gpu.hpp>
#include "client/systems/particle/DataParticles.hpp"

#include <array>
#include <cstring>
#include <deque>
#include <span>
#include "client/systems/gfx/Frustum.hpp"
#include "render/UiPrimitives.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <utility>

#include "util/FileIo.hpp"
#include "util/Strings.hpp"
#include "util/StableOwnerCompaction.hpp"

namespace perlin::particle {
    namespace fs = std::filesystem;
    using Json = json::Value;
    using ExprPtr = std::shared_ptr<molang::Expr>;

    namespace {
        enum Motion {
            Expire,
            RelPos0,
            RelPos1,
            RelPos2,
            Accel0,
            Accel1,
            Accel2,
            Drag,
            CollideRadius,
            RotAccel,
            RotDrag,
            CollisionEnabled,
            Angle,
            MotionCount
        };
        enum Slot {
            Size0,
            Size1,
            Uv0,
            Uv1,
            UvSize0,
            UvSize1,
            BaseUv0,
            BaseUv1,
            SizeUv0,
            SizeUv1,
            MaxFrame,
            Fps,
            Color0,
            Color1,
            Color2,
            Color3,
            Interpolant,
            SlotCount
        };
        constexpr float kDeg = 0.017453292519943295f;
        constexpr size_t kMaxEmitters = 1024;
        constexpr size_t kMaxBirths = kMaxEmitters / 4;
        constexpr size_t kMaxSounds = 32;
        // Each block of an explosion takes two emitters.
        constexpr size_t kMaxExplosionBlocks = kMaxEmitters / 4;

        ExprPtr Ex(const Json* j) {
            if (!j)
                return nullptr;
            if (j->IsNumber())
                return molang::Expr::Constant(j->NumberOr());
            if (j->IsBool())
                return molang::Expr::Constant(j->BoolOr() ? 1.0 : 0.0);
            if (!j->IsString())
                return nullptr;
            auto expression = molang::Expr::Parse(j->StringOrEmpty());
            // Compiles the batch while loading, not when the first particles are drawn.
            (void)expression->Batch();
            return expression;
        }

        double Num(const ExprPtr& e, molang::Scope& scope, double fallback) {
            return e ? e->Number(scope) : fallback;
        }

        void Vec(const Json* j, ExprPtr* out, int n) {
            if (!j || !j->IsArray())
                return;
            for (int i = 0; i < n && i < static_cast<int>(j->ArrayOrEmpty().size()); i++)
                out[i] = Ex(&j->ArrayOrEmpty()[static_cast<size_t>(i)]);
        }

        std::string StripVariable(const std::string& name) {
            for (const char* prefix : {"variable.", "v."})
                if (name.starts_with(prefix))
                    return name.substr(std::string(prefix).size());
            return name;
        }

        // Servers send plain numbers, wrapped numbers and structs ("member_array").
        std::optional<molang::Value> ServerValue(const Json& json, int depth = 0) {
            if (json.IsNumber())
                return molang::Value::Num(json.NumberOr());
            const Json* inner = json.Find("value");
            if (!inner || depth > 4)
                return std::nullopt;
            if (!inner->IsArray())
                return ServerValue(*inner, depth + 1);
            molang::Value result = molang::Value::Struct();
            for (const Json& member : inner->ArrayOrEmpty()) {
                const Json* name = member.Find("name");
                const Json* value = member.Find("value");
                if (!name || !name->IsString() || !value)
                    continue;
                std::string_view key = name->StringOrEmpty();
                if (key.starts_with('.'))
                    key.remove_prefix(1);
                if (auto parsed = ServerValue(*value, depth + 1); parsed && !key.empty())
                    result.MemberRef(molang::Intern(key)) = std::move(*parsed);
            }
            return result;
        }

        molang::VariableTable ServerVariables(const std::string& text) {
            molang::VariableTable variables;
            Json json;
            std::string error;
            if (text.empty() || !Json::Parse(text, json, error))
                return variables;
            const auto take = [&](const std::string& name, const Json& value) {
                if (auto parsed = ServerValue(value))
                    variables[StripVariable(name)] = std::move(*parsed);
            };
            if (json.IsObject()) {
                for (const auto& [name, value] : json.ObjectOrEmpty())
                    take(name, value);
            } else if (json.IsArray()) {
                for (const Json& item : json.ArrayOrEmpty()) {
                    const Json* name = item.Find("name");
                    const Json* value = item.Find("value");
                    if (name && value && name->IsString())
                        take(name->StringOrEmpty(), *value);
                }
            }
            return variables;
        }

        bool ParseHex(const std::string& text, glm::vec4& out) {
            std::string h = text;
            if (!h.empty() && h[0] == '#')
                h.erase(0, 1);
            if (h.size() != 6 && h.size() != 8)
                return false;
            std::array<float, 4> channel{};
            const size_t count = h.size() / 2;
            for (size_t i = 0; i < count; i++) {
                int value = 0;
                if (!str::Parse(std::string_view(h).substr(i * 2, 2), value, 16))
                    return false;
                channel[i] = static_cast<float>(value) / 255.0f;
            }
            if (count == 4)
                out = {channel[1], channel[2], channel[3], channel[0]};
            else
                out = {channel[0], channel[1], channel[2], 1.0f};
            return true;
        }

        uint32_t Pack(const glm::vec4& c) {
            const auto b = [](float v) {
                return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            return (b(c.a) << 24) | (b(c.b) << 16) | (b(c.g) << 8) | b(c.r);
        }
    }

    double DataParticles::Rand() const {
        return std::uniform_real_distribution<double>(0.0, 1.0)(rng);
    }

    std::string DataParticles::PackKey(const std::vector<std::string>& dirs) {
        std::string k;
        for (const std::string& d : dirs) {
            k += d;
            k += '|';
            std::error_code ec;
            size_t count = 0;
            for (const auto& e : fs::directory_iterator(fs::path(d) / "particles", ec))
                if (e.is_regular_file())
                    count++;
            k += std::to_string(count);
            k += ';';
        }
        return k;
    }

    void DataParticles::Configure(const std::vector<std::string>& dirs, const std::string& reserve) {
        requestedDirs = dirs;
        requestedReserve = reserve;
        if (pending.valid()) {
            PollConfiguration();
            return;
        }
        loadingDirs = dirs;
        loadingReserve = reserve;
        pending = std::async(std::launch::async, [dirs, reserve, current = key] {
            Loaded loaded;
            loaded.key = PackKey(dirs) + '|' + reserve;
            if (loaded.key == current)
                return loaded;
            loaded.changed = true;
            if (!reserve.empty())
                LoadDirectory(reserve, loaded.defs);
            for (auto& [identifier, def] : loaded.defs)
                def.reserve = true;
            for (const std::string& d : dirs)
                LoadDirectory(d, loaded.defs);
            return loaded;
        });
    }

    void DataParticles::PollConfiguration() {
        if (!pending.valid() || pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        Loaded loaded = pending.get();
        if (loadingDirs != requestedDirs || loadingReserve != requestedReserve) {
            // The profile or server changed while the previous scan was in flight.
            Configure(std::vector(requestedDirs), std::string(requestedReserve));
            return;
        }
        if (loaded.changed && loaded.key != key) {
            key = std::move(loaded.key);
            defs = std::move(loaded.defs);
            emitters.clear();
            particles.clear();
            births.clear();
            motionMask.fill(0);
        }
    }

    void DataParticles::ConfigureNow(const std::vector<std::string>& dirs, const std::string& reserve) {
        Configure(dirs, reserve);
        while (pending.valid()) {
            pending.wait();
            PollConfiguration();
        }
    }

    void DataParticles::LoadDirectory(const std::string& dir, DefMap& out) {
        std::error_code ec;
        if (fs::is_regular_file(dir, ec)) {
            LoadFile(dir, out);
            return;
        }
        const fs::path root = fs::path(dir) / "particles";
        if (!fs::exists(root, ec))
            return;
        std::vector<fs::path> files;
        for (const auto& e :
             fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec))
            if (e.is_regular_file() && e.path().extension() == ".json")
                files.push_back(e.path());
        std::ranges::sort(files);
        for (const fs::path& f : files)
            LoadFile(f.string(), out);
    }

    void DataParticles::LoadTint(const Json& color, Def& d) {
        if (color.IsArray()) {
            Vec(&color, d.color, 4);
            d.hasColor = true;
            return;
        }
        const Json* stops = color.Find("gradient");
        if (!stops)
            return;
        d.interpolant = Ex(color.Find("interpolant"));
        const auto add = [&](float at, const Json& value) {
            GradientStop stop;
            stop.at = at;
            if (value.IsArray()) {
                Vec(&value, stop.channel, 4);
                for (int i = 0; i < 4; i++) {
                    if (!stop.channel[i] || !stop.channel[i]->IsConstant())
                        continue;
                    stop.color[i] = static_cast<float>(stop.channel[i]->ConstantValue());
                    stop.channel[i].reset();
                }
            } else if (!value.IsString() || !ParseHex(value.StringOrEmpty(), stop.color)) {
                return;
            }
            d.gradient.stops.push_back(std::move(stop));
        };
        if (stops->IsObject()) {
            for (const auto& [at, value] : stops->ObjectOrEmpty())
                if (const auto position = str::ParseDouble(at, false))
                    add(static_cast<float>(*position), value);
        } else if (stops->IsArray()) {
            const auto& list = stops->ArrayOrEmpty();
            for (size_t i = 0; i < list.size(); i++)
                add(list.size() > 1 ? static_cast<float>(i) / static_cast<float>(list.size() - 1) : 0.0f,
                    list[i]);
        }
        if (d.gradient.stops.size() == 1) {
            // A single stop is a plain colour, which the batched path evaluates.
            const GradientStop& only = d.gradient.stops.front();
            for (int i = 0; i < 4; i++)
                d.color[i] = only.channel[i] ? only.channel[i] : molang::Expr::Constant(only.color[i]);
            d.hasColor = true;
            d.gradient.stops.clear();
        }
        std::ranges::sort(d.gradient.stops, {}, &GradientStop::at);
        d.hasGradient = !d.gradient.stops.empty();
        d.gradient.dynamic = std::ranges::any_of(d.gradient.stops, [](const GradientStop& stop) {
            return std::ranges::any_of(stop.channel, [](const ExprPtr& e) {
                return e != nullptr;
            });
        });
    }

    namespace {
        auto MotionChannels(const auto& d, bool collide) {
            static const ExprPtr none;
            std::array<const ExprPtr*, MotionCount> exprs = {&d.particleExpire,
                                                             d.parametric ? &d.relPos[0] : &none,
                                                             d.parametric ? &d.relPos[1] : &none,
                                                             d.parametric ? &d.relPos[2] : &none,
                                                             d.dynamic ? &d.accel[0] : &none,
                                                             d.dynamic ? &d.accel[1] : &none,
                                                             d.dynamic ? &d.accel[2] : &none,
                                                             d.dynamic ? &d.drag : &none,
                                                             collide ? &d.collideRadius : &none,
                                                             d.dynamic ? &d.rotAccel : &none,
                                                             d.dynamic ? &d.rotDrag : &none,
                                                             collide ? &d.collisionEnabled : &none,
                                                             &d.angle};
            return exprs;
        }

        auto AppearanceChannels(const auto& d) {
            static const ExprPtr none;
            std::array<const ExprPtr*, SlotCount> exprs = {
                &d.size[0],   &d.size[1],   &d.uv[0],     &d.uv[1],     &d.uvSize[0],  &d.uvSize[1],
                &d.baseUv[0], &d.baseUv[1], &d.sizeUv[0], &d.sizeUv[1], &d.maxFrame,   &d.fps,
                &d.color[0],  &d.color[1],  &d.color[2],  &d.color[3],  &d.interpolant};
            if (d.scaleRandom >= 0)
                exprs[Size0] = exprs[Size1] = &none;
            if (d.gradientRandom >= 0)
                exprs[Interpolant] = &none;
            return exprs;
        }
    }

    void DataParticles::PreparedChannels::Compile(std::span<const ExprPtr* const> channels) {
        for (const auto* expression : channels) {
            if (*expression && !(*expression)->IsConstant() &&
                std::ranges::find(sources, *expression) == sources.end())
                sources.push_back(*expression);
        }
        if (!sources.empty()) {
            graph = molang::FloatProgram::Compile(sources);
            if (graph)
                graph->PrepareNative();
        }
    }

    DataParticles::Event DataParticles::ReadEvent(const Json& from) {
        Event event;
        if (const Json* child = from.Find("particle_effect")) {
            if (const Json* effect = child->Find("effect"))
                event.effect = effect->StringOrEmpty();
            if (const Json* setup = child->Find("pre_effect_expression"))
                event.setup = setup->StringOrEmpty();
            if (const Json* type = child->Find("type")) {
                event.bound = type->StringOrEmpty() == "emitter_bound";
                event.single = type->StringOrEmpty().starts_with("particle");
            }
        }
        if (const Json* sound = from.Find("sound_effect"))
            if (const Json* name = sound->Find("event_name"))
                event.sound = name->StringOrEmpty();
        event.expression = Ex(from.Find("expression"));
        if (const Json* weight = from.Find("weight"))
            event.weight = static_cast<float>(std::max(weight->NumberOr(1), 0.0));
        if (const Json* parts = from.Find("sequence"))
            for (const Json& part : parts->ArrayOrEmpty())
                event.sequence.push_back(ReadEvent(part));
        if (const Json* parts = from.Find("randomize"))
            for (const Json& part : parts->ArrayOrEmpty())
                event.randomize.push_back(ReadEvent(part));
        return event;
    }

    void DataParticles::LoadFile(const std::string& path, DefMap& defs) {
        std::string text;
        Json doc;
        std::string error;
        if (!file::Read(path, text) || !Json::Parse(text, doc, error))
            return;
        const Json* effect = doc.Find("particle_effect");
        if (!effect || !effect->IsObject())
            return;
        const Json* desc = effect->Find("description");
        const Json* idj = desc ? desc->Find("identifier") : nullptr;
        if (!idj || !idj->IsString())
            return;
        Def d;
        d.identifier = idj->StringOrEmpty();
        if (const Json* brp = desc->Find("basic_render_parameters")) {
            if (const Json* m = brp->Find("material")) {
                const std::string material = m->StringOr("");
                d.blend = material.contains("add") ? 1 : (material.contains("blend") ? 2 : 0);
            }
            if (const Json* t = brp->Find("texture"))
                d.texture = t->StringOr(d.texture);
        }
        if (const Json* curves = effect->Find("curves"); curves && curves->IsObject())
            for (const auto& [name, c] : curves->ObjectOrEmpty()) {
                Curve curve;
                curve.name = StripVariable(name);
                curve.symbol = molang::Intern(curve.name);
                if (const Json* t = c.Find("type"))
                    curve.type = t->StringOr("linear");
                curve.input = Ex(c.Find("input"));
                curve.range = Ex(c.Find("horizontal_range"));
                if (const Json* nodes = c.Find("nodes"); nodes && nodes->IsArray())
                    for (const Json& n : nodes->ArrayOrEmpty())
                        curve.nodes.push_back(Ex(&n));
                if (curve.input && curve.nodes.size() >= 2)
                    d.curves.push_back(std::move(curve));
            }
        const Json* comps = effect->Find("components");
        if (!comps || !comps->IsObject())
            return;
        const auto comp = [&](const char* name) {
            return comps->Find(std::string("minecraft:") + name);
        };
        std::unordered_map<std::string, std::shared_ptr<const Event>> events;
        if (const Json* list = effect->Find("events"))
            for (const auto& [name, event] : list->ObjectOrEmpty())
                events.emplace(name, std::make_shared<const Event>(ReadEvent(event)));
        const auto named = [&events](const Json* names) {
            Events found;
            const auto add = [&](const Json& name) {
                if (const auto event = events.find(name.StringOrEmpty()); event != events.end())
                    found.push_back(event->second);
            };
            if (names && names->IsArray())
                std::ranges::for_each(names->ArrayOrEmpty(), add);
            else if (names)
                add(*names);
            return found;
        };
        const auto moments = [&named](const Json* times) {
            std::vector<Moment> found;
            if (times)
                for (const auto& [at, names] : times->ObjectOrEmpty())
                    if (const auto seconds = str::ParseDouble(at, false))
                        found.push_back({*seconds, named(&names)});
            return found;
        };
        if (const Json* c = comp("emitter_lifetime_events")) {
            d.created = named(c->Find("creation_event"));
            d.expired = named(c->Find("expiration_event"));
            d.timeline = moments(c->Find("timeline"));
        }
        if (const Json* c = comp("particle_lifetime_events")) {
            d.particleCreated = named(c->Find("creation_event"));
            d.particleExpired = named(c->Find("expiration_event"));
            d.particleTimeline = moments(c->Find("timeline"));
        }
        if (const Json* c = comp("emitter_rate_instant")) {
            d.rateKind = 0;
            d.instantCount = Ex(c->Find("num_particles"));
            if (!d.instantCount)
                d.instantCount = molang::Expr::Constant(10);
        }
        if (const Json* c = comp("emitter_rate_steady")) {
            d.rateKind = 1;
            d.steadyRate = Ex(c->Find("spawn_rate"));
            d.steadyMax = Ex(c->Find("max_particles"));
        }
        if (const Json* c = comp("emitter_rate_manual")) {
            d.rateKind = 2;
            d.steadyMax = Ex(c->Find("max_particles"));
        }
        if (const Json* c = comp("emitter_lifetime_once")) {
            d.lifeKind = 0;
            d.activeTime = Ex(c->Find("active_time"));
        }
        if (const Json* c = comp("emitter_lifetime_looping")) {
            d.lifeKind = 1;
            d.activeTime = Ex(c->Find("active_time"));
            d.sleepTime = Ex(c->Find("sleep_time"));
        }
        if (const Json* c = comp("emitter_lifetime_expression")) {
            d.lifeKind = 2;
            d.activation = Ex(c->Find("activation_expression"));
            d.expiration = Ex(c->Find("expiration_expression"));
        }
        if (const Json* c = comp("emitter_initialization")) {
            if (const Json* e = c->Find("creation_expression"))
                d.creation.push_back(Ex(e));
            if (const Json* e = c->Find("per_update_expression"))
                d.perUpdate.push_back(Ex(e));
        }
        if (const Json* c = comp("emitter_local_space")) {
            d.localPosition = c->Find("position") && c->Find("position")->BoolOr(false);
            d.localRotation = c->Find("rotation") && c->Find("rotation")->BoolOr(false);
            d.localVelocity = c->Find("velocity") && c->Find("velocity")->BoolOr(false);
        }
        const auto direction = [&](const Json* c) {
            if (const Json* dj = c->Find("direction")) {
                if (dj->IsString()) {
                    d.dirMode = dj->StringOrEmpty() == "inwards" ? 1 : 0;
                } else if (dj->IsArray()) {
                    d.dirMode = 2;
                    Vec(dj, d.dir, 3);
                }
            }
        };
        if (const Json* c = comp("emitter_shape_point")) {
            d.shape = 0;
            Vec(c->Find("offset"), d.offset, 3);
            direction(c);
        } else if (const Json* c = comp("emitter_shape_sphere")) {
            d.shape = 1;
            Vec(c->Find("offset"), d.offset, 3);
            d.radius = Ex(c->Find("radius"));
            direction(c);
        } else if (const Json* c = comp("emitter_shape_box")) {
            d.shape = 2;
            Vec(c->Find("offset"), d.offset, 3);
            Vec(c->Find("half_dimensions"), d.halfDim, 3);
            direction(c);
        } else if (const Json* c = comp("emitter_shape_disc")) {
            d.shape = 3;
            Vec(c->Find("offset"), d.offset, 3);
            Vec(c->Find("plane_normal"), d.normal, 3);
            d.radius = Ex(c->Find("radius"));
            direction(c);
        } else if (const Json* c = comp("emitter_shape_custom")) {
            d.shape = 4;
            Vec(c->Find("offset"), d.offset, 3);
            direction(c);
        } else if (const Json* c = comp("emitter_shape_entity_aabb")) {
            d.shape = 0;
            direction(c);
        }
        if (const Json* c = comp("particle_initial_spin")) {
            d.spin = Ex(c->Find("rotation"));
            d.spinRate = Ex(c->Find("rotation_rate"));
        }
        if (const Json* c = comp("particle_initial_speed")) {
            if (c->IsArray())
                Vec(c, d.speed, 3);
            else
                d.speed[0] = Ex(c);
        }
        if (const Json* c = comp("particle_lifetime_expression")) {
            d.particleLife = Ex(c->Find("max_lifetime"));
            d.particleExpire = Ex(c->Find("expiration_expression"));
        }
        if (const Json* c = comp("particle_motion_dynamic")) {
            d.dynamic = true;
            Vec(c->Find("linear_acceleration"), d.accel, 3);
            d.drag = Ex(c->Find("linear_drag_coefficient"));
            d.rotAccel = Ex(c->Find("rotation_acceleration"));
            d.rotDrag = Ex(c->Find("rotation_drag_coefficient"));
        }
        if (const Json* c = comp("particle_motion_parametric")) {
            d.parametric = true;
            d.angle = Ex(c->Find("rotation"));
            Vec(c->Find("relative_position"), d.relPos, 3);
        }
        if (const Json* c = comp("particle_motion_collision")) {
            const Json* en = c->Find("enabled");
            d.collisionEnabled = Ex(en);
            d.collide = !en || (en->IsBool() ? en->BoolOr() : en->IsNumber() ? en->NumberOr() != 0 : true);
            d.collideRadius = Ex(c->Find("collision_radius"));
            if (const Json* r = c->Find("coefficient_of_restitution"))
                d.restitution = static_cast<float>(r->NumberOr(0));
            if (const Json* r = c->Find("collision_drag"))
                d.collideDrag = static_cast<float>(r->NumberOr(0));
            if (const Json* r = c->Find("expire_on_contact"))
                d.expireOnContact = r->BoolOr(false);
            if (const Json* list = c->Find("events")) {
                const auto add = [&](const Json& contact) {
                    const Json* speed = contact.Find("min_speed");
                    for (const auto& event : named(contact.Find("event")))
                        d.contacts.push_back({speed ? speed->NumberOr() : 0.0, event});
                };
                if (list->IsArray())
                    std::ranges::for_each(list->ArrayOrEmpty(), add);
                else
                    add(*list);
            }
        }
        if (const Json* c = comp("particle_appearance_billboard")) {
            Vec(c->Find("size"), d.size, 2);
            // Resolve the pack strings once, keeping explicit axis modes ahead of velocity.
            if (const Json* f = c->Find("facing_camera_mode")) {
                const auto mode = f->StringOr("rotate_xyz");
                if (mode == "rotate_y" || mode == "lookat_y")
                    d.facing = Def::Facing::Upright;
                else if (mode == "emitter_transform_xy")
                    d.facing = Def::Facing::XY;
                else if (mode == "emitter_transform_xz")
                    d.facing = Def::Facing::XZ;
                else if (mode == "emitter_transform_yz")
                    d.facing = Def::Facing::YZ;
                else if (mode.starts_with("direction_"))
                    d.facing = Def::Facing::Direction;
            }
            if (const Json* dj = c->Find("direction")) {
                if (const Json* m = dj->Find("mode");
                    m && d.facing == Def::Facing::Camera && m->StringOr("") == "derive_from_velocity")
                    d.facing = Def::Facing::Direction;
                if (const Json* m = dj->Find("min_speed_threshold"))
                    d.minSpeed = static_cast<float>(m->NumberOr(0.01));
            }
            if (const Json* uv = c->Find("uv")) {
                if (const Json* w = uv->Find("texture_width"))
                    d.texW = static_cast<float>(w->NumberOr(16));
                if (const Json* h = uv->Find("texture_height"))
                    d.texH = static_cast<float>(h->NumberOr(16));
                Vec(uv->Find("uv"), d.uv, 2);
                Vec(uv->Find("uv_size"), d.uvSize, 2);
                if (const Json* fb = uv->Find("flipbook")) {
                    d.flipbook = true;
                    Vec(fb->Find("base_UV"), d.baseUv, 2);
                    Vec(fb->Find("size_UV"), d.sizeUv, 2);
                    if (const Json* st = fb->Find("step_UV");
                        st && st->IsArray() && st->ArrayOrEmpty().size() >= 2) {
                        d.stepUv[0] = static_cast<float>(st->ArrayOrEmpty()[0].NumberOr(0));
                        d.stepUv[1] = static_cast<float>(st->ArrayOrEmpty()[1].NumberOr(0));
                    }
                    d.fps = Ex(fb->Find("frames_per_second"));
                    d.maxFrame = Ex(fb->Find("max_frame"));
                    if (const Json* s = fb->Find("stretch_to_lifetime"))
                        d.stretch = s->BoolOr(false);
                    if (const Json* s = fb->Find("loop"))
                        d.loop = s->BoolOr(false);
                }
            }
        }
        if (const Json* c = comp("particle_initialization")) {
            d.particleUpdate = Ex(c->Find("per_update_expression"));
            d.particleRender = Ex(c->Find("per_render_expression"));
        }
        if (const Json* c = comp("particle_appearance_tinting")) {
            if (const Json* color = c->Find("color"))
                LoadTint(*color, d);
        }
        // Conservative classification: no curves (which may evaluate scripts),
        // and no variables, queries, assignments or random calls in this phase.
        const auto constant = [](const ExprPtr& x) {
            return !x || x->IsConstant();
        };
        const auto allConstant = [&](const auto& expressions) {
            return std::ranges::all_of(expressions, constant);
        };
        if (allConstant(d.size) && d.curves.empty()) {
            const auto extent = [](const ExprPtr& x) {
                return x ? std::abs(static_cast<float>(x->ConstantValue())) : 0.1f;
            };
            d.fixedRadius = extent(d.size[0]) + extent(d.size[1]) + 0.125f;
        }
        d.constantMotion = d.curves.empty() && d.particleTimeline.empty() && !d.particleUpdate &&
                           constant(d.particleExpire) && allConstant(d.relPos) && allConstant(d.accel) &&
                           constant(d.drag) && constant(d.collideRadius) && constant(d.angle) &&
                           constant(d.collisionEnabled) && constant(d.rotAccel) && constant(d.rotDrag);
        d.constantAppearance = d.curves.empty() && !d.particleUpdate && !d.particleRender &&
                               allConstant(d.size) && allConstant(d.uv) && allConstant(d.uvSize) &&
                               allConstant(d.baseUv) && allConstant(d.sizeUv) && constant(d.maxFrame) &&
                               constant(d.fps) && constant(d.interpolant) && allConstant(d.color) &&
                               !d.gradient.dynamic;
        d.constantEmitter = d.curves.empty() && d.perUpdate.empty() && constant(d.activeTime) &&
                            constant(d.sleepTime) && constant(d.activation) && constant(d.expiration) &&
                            constant(d.instantCount) && constant(d.steadyRate) && constant(d.steadyMax);
        d.constantSpawn = d.curves.empty() && allConstant(d.offset) && allConstant(d.halfDim) &&
                          allConstant(d.normal) && constant(d.radius) && allConstant(d.dir) &&
                          allConstant(d.speed) && constant(d.particleLife) && constant(d.spin) &&
                          constant(d.spinRate);
        // An RNG-only spawn consumes exactly the same stream but needs no symbol table.
        d.independentSpawn = d.curves.empty();
        for (const auto& expression :
             {d.offset[0], d.offset[1], d.offset[2], d.halfDim[0], d.halfDim[1], d.halfDim[2], d.normal[0],
              d.normal[1], d.normal[2], d.radius, d.dir[0], d.dir[1], d.dir[2], d.speed[0], d.speed[1],
              d.speed[2], d.particleLife, d.spin, d.spinRate}) {
            if (!expression || expression->IsConstant())
                continue;
            const auto& t = expression->GetTraits();
            if (t.readsVariables || t.writesVariables || t.readsQueries || t.readsContext || t.readsArrays ||
                t.entityAccess || t.readsAnimationState || t.strings || t.loops) {
                d.independentSpawn = false;
                break;
            }
        }
        // The expressions for different phases can share a source. Classify
        // once, before any worker sees this immutable definition.
        const auto bind = [](auto& values, uint32_t& mask, const auto& list) {
            for (size_t i = 0; i < list.size(); ++i) {
                if (list[i] && list[i]->IsConstant()) {
                    values[i] = list[i]->ConstantValue();
                    mask |= 1u << i;
                }
            }
        };
        static_assert(MotionCount == 13 && SlotCount == 17);
        bind(d.motionValues, d.motionConstants,
             std::array{d.particleExpire, d.relPos[0], d.relPos[1], d.relPos[2], d.accel[0], d.accel[1],
                        d.accel[2], d.drag, d.collideRadius, d.rotAccel, d.rotDrag, d.collisionEnabled,
                        d.angle});
        bind(d.appearanceValues, d.appearanceConstants,
             std::array{d.size[0], d.size[1], d.uv[0], d.uv[1], d.uvSize[0], d.uvSize[1], d.baseUv[0],
                        d.baseUv[1], d.sizeUv[0], d.sizeUv[1], d.maxFrame, d.fps, d.color[0], d.color[1],
                        d.color[2], d.color[3], d.interpolant});
        if (d.curves.empty() && !d.particleUpdate && !d.particleRender && !d.gradient.dynamic) {
            const auto randomIndex = [](molang::Symbol id) {
                for (int i = 0; i < 4; ++i)
                    if (id == molang::Intern("particle_random_" + std::to_string(i + 1)))
                        return i;
                return -1;
            };
            if (d.size[0] && d.size[0] == d.size[1]) {
                if (auto scale = molang::gpu::CompileUnitLinear(*d.size[0])) {
                    d.scaleRandom = randomIndex(scale->input);
                    d.multiplier = scale->multiplier;
                    d.bias = scale->bias;
                }
            }
            if (d.hasGradient && d.interpolant) {
                if (auto x = molang::gpu::CompileUnitLinear(*d.interpolant);
                    x && x->multiplier == 1 && x->bias == 0)
                    d.gradientRandom = randomIndex(x->input);
            }
            if (d.scaleRandom >= 0 || d.gradientRandom >= 0) {
                // Never skip a script that could modify these variables.
                const auto readOnly = [](const ExprPtr& x) {
                    return !x || !x->GetTraits().writesVariables;
                };
                if (!std::ranges::all_of(d.color, readOnly) || !std::ranges::all_of(d.uv, readOnly) ||
                    !std::ranges::all_of(d.uvSize, readOnly) || !std::ranges::all_of(d.baseUv, readOnly) ||
                    !std::ranges::all_of(d.sizeUv, readOnly) || !std::ranges::all_of(d.size, readOnly) ||
                    !readOnly(d.fps) || !readOnly(d.maxFrame) || !readOnly(d.interpolant))
                    d.scaleRandom = d.gradientRandom = -1;
            }
        }
        // Inline scale and cached gradients need neither group rows nor scopes.
        if (d.scaleRandom >= 0 || d.gradientRandom >= 0) {
            d.constantAppearance = (d.scaleRandom >= 0 || allConstant(d.size)) &&
                                   (d.gradientRandom >= 0 || constant(d.interpolant)) && allConstant(d.uv) &&
                                   allConstant(d.uvSize) && allConstant(d.baseUv) && allConstant(d.sizeUv) &&
                                   constant(d.maxFrame) && constant(d.fps) && allConstant(d.color);
        }
        // Evaluate invariant channels once with exactly the same float conversions
        // as the scalar path. Dynamic flipbooks and RGB lighting remain per particle.
        const auto fixedValue = [](const ExprPtr& expr, float fallback) {
            return expr ? static_cast<float>(expr->ConstantValue()) : fallback;
        };
        d.staticUv = !d.flipbook && allConstant(d.uv) && allConstant(d.uvSize) && d.texW > 0 && d.texH > 0;
        if (d.staticUv) {
            const float u = fixedValue(d.uv[0], 0);
            const float v = d.uv[0] ? fixedValue(d.uv[1], 0) : 0;
            const float uw = d.uv[0] ? fixedValue(d.uvSize[0], d.texW) : d.texW;
            const float vh = d.uv[0] ? fixedValue(d.uvSize[1], d.texH) : d.texH;
            d.insetUv = {(u + .02f) / d.texW, (v + .02f) / d.texH, (u + uw - .02f) / d.texW,
                         (v + vh - .02f) / d.texH};
        }
        // Keep the original time and loop calculation. Only the UV rectangle
        // depends solely on the integer frame for these bounded flipbooks.
        if (d.flipbook && allConstant(d.baseUv) && allConstant(d.sizeUv) && constant(d.maxFrame) &&
            d.texW > 0 && d.texH > 0) {
            const double frames = d.maxFrame ? d.maxFrame->ConstantValue() : 1.;
            if (frames >= 1 && frames <= 256 && frames == std::floor(frames)) {
                d.frameUv.reserve(static_cast<size_t>(frames));
                const float uw = fixedValue(d.sizeUv[0], d.texW);
                const float vh = fixedValue(d.sizeUv[1], d.texH);
                for (size_t i = 0; i < static_cast<size_t>(frames); ++i) {
                    float u = fixedValue(d.baseUv[0], 0);
                    float v = fixedValue(d.baseUv[1], 0);
                    u += d.stepUv[0] * static_cast<float>(i);
                    v += d.stepUv[1] * static_cast<float>(i);
                    d.frameUv.push_back({(u + .02f) / d.texW, (v + .02f) / d.texH, (u + uw - .02f) / d.texW,
                                         (v + vh - .02f) / d.texH});
                }
            }
        }
        d.staticTint = !d.hasGradient && allConstant(d.color);
        if (d.staticTint) {
            glm::vec4 color(1.f);
            if (d.hasColor)
                for (int channel = 0; channel < 4; ++channel)
                    color[channel] = fixedValue(d.color[channel], 1.f);
            if (!d.blend)
                color.a = 1.f;
            d.tint = {color, Pack(color)};
        }
        // The layout without a collision callback is checked at binding.
        if (!d.constantMotion && !d.particleUpdate)
            d.motionPlan.Compile(MotionChannels(d, d.dynamic && d.collide));
        if (!d.constantAppearance && !d.gradient.dynamic && !d.particleUpdate && !d.particleRender)
            d.appearancePlan.Compile(AppearanceChannels(d));
        d.valid = true;
        defs[d.identifier] = std::move(d);
    }

    bool DataParticles::Has(const std::string& identifier) const {
        const auto it = defs.find(identifier);
        return it != defs.end() && !it->second.reserve;
    }

    size_t DataParticles::Count() const {
        return particles.size();
    }

    void DataParticles::Clear() {
        emitters.clear();
        particles.clear();
        births.clear();
        sounds.clear();
        motionMask.fill(0);
    }

    namespace {
        // Built-in particle variables, interned once.
        const std::array<molang::Symbol, 12>& ParticleSymbols() {
            static const std::array<molang::Symbol, 12> symbols = {
                molang::Intern("emitter_age"),       molang::Intern("emitter_lifetime"),
                molang::Intern("emitter_random_1"),  molang::Intern("emitter_random_2"),
                molang::Intern("emitter_random_3"),  molang::Intern("emitter_random_4"),
                molang::Intern("particle_age"),      molang::Intern("particle_lifetime"),
                molang::Intern("particle_random_1"), molang::Intern("particle_random_2"),
                molang::Intern("particle_random_3"), molang::Intern("particle_random_4")};
            return symbols;
        }

        uint64_t Mix(uint64_t h, double v) {
            uint64_t bits;
            std::memcpy(&bits, &v, sizeof bits);
            return (h ^ bits) * 0x100000001b3ull;
        }

        // Whether a time lies in [from, to), in any round of a cycle.
        bool Reached(double at, double from, double to, double cycle = 0.0) {
            if (cycle > 0.0 && from > at)
                at += std::ceil((from - at) / cycle) * cycle;
            return at >= from && at < to;
        }

        // Curve evaluation shared by the scalar and batched paths.
        template <class Node> double CurveValue(const std::string& type, int n, double t, Node&& node) {
            if (type == "catmull_rom" && n >= 4) {
                const double span = std::clamp(t, 0.0, 1.0) * (n - 3);
                const int seg = std::min(static_cast<int>(span), n - 4);
                const double f = span - seg;
                const double p0 = node(seg), p1 = node(seg + 1), p2 = node(seg + 2), p3 = node(seg + 3);
                return 0.5 * ((2 * p1) + (-p0 + p2) * f + (2 * p0 - 5 * p1 + 4 * p2 - p3) * f * f +
                              (-p0 + 3 * p1 - 3 * p2 + p3) * f * f * f);
            }
            const double span = std::clamp(t, 0.0, 1.0) * (n - 1);
            const int seg = std::min(static_cast<int>(span), n - 2);
            const double f = span - seg;
            const double a = node(seg), b = node(seg + 1);
            return a + (b - a) * f;
        }
    }

    // Particles by definition. The memory stays for the next frame.
    struct DataParticles::Groups {
        std::unordered_map<const Def*, Group> map;
        const Def* lastDef = nullptr;
        Group* last = nullptr;

        void Restart() {
            lastDef = nullptr;
            for (auto& [def, g] : map) {
                g.indices.clear();
                g.batched = false;
            }
        }
        // Neighbouring particles mostly share their definition.
        Group& Of(const Def* def) {
            if (def != lastDef) {
                last = &map[def];
                lastDef = def;
            }
            return *last;
        }
        void DropUnused() {
            lastDef = nullptr;
            std::erase_if(map, [](const auto& entry) {
                return entry.second.indices.empty();
            });
        }
    };

    void DataParticles::Prepare(molang::Scope& scope, const Emitter& e, const Particle* p) const {
        const auto& sym = ParticleSymbols();
        auto& vars = scope.variables;
        vars.reserve(sym.size() + e.variables.size() + e.def->curves.size());
        uint64_t seed = Mix(e.randomPrefix, e.age);
        if (p) {
            // Emitter variables are read through the parent table; writes and
            // curve results stay in this particle's scope.
            scope.parent = &e.variables;
            const double values[12] = {e.age,        e.lifetime,   e.random[0],  e.random[1],
                                       e.random[2],  e.random[3],  p->age,       p->lifetime,
                                       p->random[0], p->random[1], p->random[2], p->random[3]};
            vars.AssignNumbers(sym, values);
            for (float r : p->random)
                seed = Mix(seed, r);
            seed = Mix(seed, p->age);
        } else {
            scope.parent = nullptr;
            vars = e.variables;
            vars.SetNumber(sym[0], e.age);
            vars.SetNumber(sym[1], e.lifetime);
            for (size_t i = 0; i < 4; i++)
                vars.SetNumber(sym[2 + i], e.random[i]);
        }
        // Per-scope random state: distinct for every particle and frame, and
        // independent of evaluation order or thread.
        scope.random.Seed(seed);
        for (const Curve& c : e.def->curves) {
            const double range = c.range ? c.range->Number(scope) : 1.0;
            const double t = range != 0.0 ? c.input->Number(scope) / range : 0.0;
            const double value = CurveValue(c.type, static_cast<int>(c.nodes.size()), t, [&](int i) {
                return c.nodes[static_cast<size_t>(i)]->Number(scope);
            });
            vars.SetNumber(c.symbol, value);
        }
    }

    bool DataParticles::EvaluateGroup(const Def& d, Group& g, std::span<const ExprPtr* const> exprs) const {
        auto& indices = g.indices;
        auto& results = g.results;
        auto& scalarLanes = g.scalarLanes;
        const size_t n = indices.size();
        const auto& sym = ParticleSymbols();
        if (!std::equal(g.sources.begin(), g.sources.end(), exprs.begin(), exprs.end(),
                        [](const ExprPtr& a, const ExprPtr* b) {
                            return a == *b;
                        })) {
            g.sources.clear();
            g.channels.clear();
            g.redirect.resize(exprs.size());
            std::vector<ExprPtr> unique;
            for (size_t i = 0; i < exprs.size(); ++i) {
                const auto& e = *exprs[i];
                g.sources.push_back(e);
                if (!e || e->IsConstant())
                    continue;
                const auto found = std::find(unique.begin(), unique.end(), e);
                g.redirect[i] = static_cast<size_t>(found - unique.begin());
                if (found == unique.end()) {
                    unique.push_back(e);
                    g.channels.push_back(i);
                }
            }
            const auto& prepared = exprs.size() == MotionCount ? d.motionPlan : d.appearancePlan;
            g.graph = unique == prepared.sources ? prepared.graph : molang::FloatProgram::Compile(unique);
            g.fields.clear();
            if (g.graph) {
                for (const auto& input : g.graph->Inputs()) {
                    if (input.kind != molang::BatchInput::Kind::Variable) {
                        g.graph.reset();
                        break;
                    }
                    g.fields.push_back(
                        static_cast<size_t>(std::find(sym.begin(), sym.end(), input.id) - sym.begin()));
                }
            }
            if (g.graph) {
                g.inputs.resize(g.fields.size());
                g.reads.resize(g.fields.size());
                g.outputs.resize(unique.size());
                g.writes.resize(unique.size());
            }
        }
        const auto pure = [](const ExprPtr& e) {
            if (!e || e->IsConstant())
                return true;
            const auto* sig = e->Batch();
            return sig && sig->outputs.empty() && !e->GetTraits().random;
        };
        for (const ExprPtr* e : exprs)
            if (!pure(*e))
                return false;
        for (const Curve& c : d.curves) {
            if (!pure(c.input) || !pure(c.range) || c.nodes.size() < 2)
                return false;
            for (const ExprPtr& node : c.nodes)
                if (!node || !node->IsConstant())
                    return false;
        }
        // A deque keeps earlier columns in place while later ones are added.
        thread_local std::deque<std::pair<molang::Symbol, std::vector<double>>> columns;
        thread_local std::vector<double> zeros;
        // Retain column storage across groups. Only the current prefix is live.
        size_t used = 0;
        const auto acquire = [&](molang::Symbol id) -> std::vector<double>& {
            if (used == columns.size())
                columns.emplace_back();
            auto& entry = columns[used++];
            entry.first = id;
            entry.second.resize(n);
            return entry.second;
        };
        scalarLanes.assign(n, 0);
        const auto gather = [&](auto& values, size_t field, molang::Symbol id) {
            for (size_t k = 0; k < n; ++k) {
                const Particle& p = particles[indices[k]];
                if (field >= 6 && field < 12) {
                    values[k] = field == 6 ? p.age : field == 7 ? p.lifetime : p.random[field - 8];
                    continue;
                }
                if (k && !scalarLanes[k - 1] && particles[indices[k - 1]].emitter == p.emitter) {
                    values[k] = values[k - 1];
                    continue;
                }
                const Emitter& e = emitters[p.emitter].e;
                if (field < 6) {
                    values[k] = field == 0 ? e.age : field == 1 ? e.lifetime : e.random[field - 2];
                } else if (const molang::Value* v = e.variables.Find(id)) {
                    if (v->IsNumber())
                        values[k] = v->n;
                    else {
                        values[k] = 0;
                        scalarLanes[k] = 1;
                    }
                } else {
                    values[k] = 0;
                }
            }
        };
        const auto column = [&](molang::Symbol id) -> const double* {
            for (size_t i = used; i > 0; --i)
                if (columns[i - 1].first == id)
                    return columns[i - 1].second.data();
            auto& values = acquire(id);
            gather(values, static_cast<size_t>(std::find(sym.begin(), sym.end(), id) - sym.begin()), id);
            return values.data();
        };
        const auto evaluate = [&](const ExprPtr& e, std::vector<double>& out, double fallback) {
            out.resize(n);
            if (!e) {
                std::fill(out.begin(), out.end(), fallback);
                return;
            }
            if (e->IsConstant()) {
                std::fill(out.begin(), out.end(), e->ConstantValue());
                return;
            }
            const auto* sig = e->Batch();
            thread_local std::vector<const double*> inputs;
            inputs.clear();
            for (const auto& input : sig->inputs) {
                if (input.kind != molang::BatchInput::Kind::Variable)
                    zeros.resize(n, 0.0);
                inputs.push_back(input.kind == molang::BatchInput::Kind::Variable ? column(input.id)
                                                                                  : zeros.data());
            }
            molang::BatchColumns cols;
            cols.count = n;
            cols.inputs = inputs;
            e->EvaluateColumns(cols, out);
        };
        for (const Curve& c : d.curves) {
            thread_local std::vector<double> input, range, nodes;
            evaluate(c.range, range, 1.0);
            evaluate(c.input, input, 0.0);
            nodes.resize(c.nodes.size());
            for (size_t i = 0; i < nodes.size(); ++i)
                nodes[i] = c.nodes[i]->ConstantValue();
            auto& values = acquire(c.symbol);
            for (size_t k = 0; k < n; ++k) {
                const double t = range[k] != 0.0 ? input[k] / range[k] : 0.0;
                values[k] = CurveValue(c.type, static_cast<int>(nodes.size()), t, [&](int i) {
                    return nodes[static_cast<size_t>(i)];
                });
            }
        }
        if (g.graph) {
            for (size_t i = 0; i < g.fields.size(); ++i) {
                auto& values = g.inputs[i];
                values.resize(n);
                const auto id = g.graph->Inputs()[i].id;
                if (d.curves.empty())
                    gather(values, g.fields[i], id);
                else
                    std::copy_n(column(id), n, values.data());
                g.reads[i] = values.data();
            }
            for (size_t i = 0; i < g.outputs.size(); ++i) {
                g.outputs[i].resize(n);
                g.writes[i] = g.outputs[i].data();
            }
            return g.graph->Run(n, g.reads, g.writes);
        }
        results.resize(exprs.size());
        for (size_t i : g.channels)
            evaluate(*exprs[i], results[i], 0.0);
        return true;
    }

    void DataParticles::EvictOldestEmitters() {
        // Emitters are stored oldest first. Dropping a block of them at once keeps a busy
        // scene from compacting on every spawn.
        const uint64_t first = emitters[emitters.size() / 4].id;
        CompactParticleOwners(emitters, particles, ownerRemap, [first](const Live& live) {
            return live.id < first;
        });
        std::erase_if(particles, [this](const Particle& p) {
            return p.emitter >= emitters.size();
        });
        motionMask.fill(0);
        for (size_t i = 0; i < particles.size(); ++i)
            if (!particles[i].def->constantMotion)
                MarkMotion(i, true);
    }

    bool DataParticles::Spawn(const std::string& identifier, const glm::dvec3& at,
                              const std::string& molangVariables, const std::string& preScript) {
        return SpawnEmitter(identifier, at, ServerVariables(molangVariables), preScript);
    }

    bool DataParticles::SpawnNamed(const std::string& identifier, const glm::dvec3& at,
                                   const std::string& molangVariables,
                                   const std::optional<ActorAnchor>& anchor) {
        if (!SpawnEmitter(identifier, at, ServerVariables(molangVariables), {}, true, anchor))
            return false;
        // An effect that waits for the game to emit gets one particle, as its name is asked for once.
        if (Live& live = emitters.back(); live.e.def->rateKind == 2) {
            SpawnOne(live);
            live.e.done = true;
        }
        return true;
    }

    bool DataParticles::SpawnEmitter(const std::string& identifier, const glm::dvec3& at,
                                     molang::VariableTable variables, const std::string& preScript,
                                     bool reserve, const std::optional<ActorAnchor>& anchor) {
        const auto it = defs.find(identifier);
        if (it == defs.end() || (it->second.reserve && !reserve))
            return false;
        if (emitters.size() >= kMaxEmitters)
            EvictOldestEmitters();
        Live live;
        live.id = nextEmitter++;
        live.e.def = &it->second;
        live.e.origin = at;
        live.e.anchor = anchor;
        live.e.variables = std::move(variables);
        for (float& i : live.e.random) {
            i = static_cast<float>(Rand());
            live.e.randomPrefix = Mix(live.e.randomPrefix, i);
        }
        molang::Scope scope;
        Prepare(scope, live.e, nullptr);
        if (!preScript.empty()) {
            auto& parsed = preScripts[preScript];
            if (!parsed)
                parsed = molang::Expr::Parse(preScript);
            if (parsed)
                parsed->Eval(scope);
        }
        const Def& d = it->second;
        for (const ExprPtr& c : d.creation)
            if (c)
                c->Eval(scope);
        live.e.variables = scope.variables;
        live.e.lifetime = d.activeTime ? d.activeTime->Number(scope) : 10.0;
        emitters.push_back(std::move(live));
        Fire(d.created, emitters.back().e, nullptr);
        return true;
    }

    void DataParticles::Fire(const Events& events, Emitter& e, const Particle* p) {
        if (events.empty())
            return;
        molang::Scope scope;
        Prepare(scope, e, p);
        for (const auto& event : events)
            Run(*event, scope, e, p ? p->pos : e.origin);
    }

    void DataParticles::Run(const Event& event, molang::Scope& scope, Emitter& e, const glm::dvec3& at) {
        if (event.expression) {
            event.expression->Eval(scope);
            const auto& builtin = ParticleSymbols();
            for (auto it = scope.variables.begin(); it != scope.variables.end(); ++it)
                if (std::ranges::find(builtin, it.id()) == builtin.end())
                    e.variables.Ref(it.id()) = it->second;
        }
        if (!event.effect.empty() && births.size() < kMaxBirths) {
            Birth birth{event.effect, event.setup, at, std::nullopt, event.single};
            if (event.bound && e.anchor)
                birth.anchor = ActorAnchor{e.anchor->actor, e.anchor->offset + at - e.origin};
            births.push_back(std::move(birth));
        }
        if (!event.sound.empty() && sounds.size() < kMaxSounds)
            sounds.push_back({event.sound, at});
        for (const Event& part : event.sequence)
            Run(part, scope, e, at);
        double roll = 0;
        for (const Event& part : event.randomize)
            roll += part.weight;
        roll *= Rand();
        for (const Event& part : event.randomize) {
            roll -= part.weight;
            if (roll < 0) {
                Run(part, scope, e, at);
                break;
            }
        }
    }

    void DataParticles::SpawnBirths() {
        const auto due = std::exchange(births, {});
        for (const Birth& birth : due) {
            if (!SpawnEmitter(birth.effect, birth.at, {}, birth.setup, true, birth.anchor))
                continue;
            Live& live = emitters.back();
            if (birth.single && live.e.def->rateKind == 2) {
                SpawnOne(live);
                live.e.done = true;
            }
        }
    }

    std::vector<EffectSound> DataParticles::TakeSounds() {
        return std::exchange(sounds, {});
    }

    molang::VariableTable DataParticles::EventVariables(int particle, int data) {
        const auto group = [](std::initializer_list<std::pair<const char*, double>> members) {
            molang::Value value = molang::Value::Struct();
            for (const auto& [name, number] : members)
                value.MemberRef(molang::Intern(name)) = molang::Value::Num(number);
            return value;
        };
        const auto channel = [data](int shift) {
            return static_cast<double>((static_cast<uint32_t>(data) >> shift) & 0xFF) / 255.0;
        };
        switch (particle) {
        case 3:  // critical hit
        case 42: // enchanting table
        case 73: // soul
        case 84: // sculk soul
            return {{"direction", group({{"x", 0}, {"y", 0}, {"z", 0}})}};
        case 82: // electric spark
            return {{"direction", group({{"x", 0.05}, {"y", 0.05}, {"z", 0.05}})}};
        case 44: // note
            return {{"note_color", group({{"r", 0.35}, {"g", 0.913}, {"b", 1}, {"a", 1}})}};
        case 33: // falling dust
        case 34: // spells
        case 35:
        case 36:
        case 57: // coloured flame
        case 58: // sparkler
            return {{"color",
                     group({{"r", channel(16)}, {"g", channel(8)}, {"b", channel(0)}, {"a", channel(24)}})}};
        default:
            return {};
        }
    }

    bool DataParticles::SpawnBedrockEvent(int event, const glm::dvec3& at, int data, bool reserve) {
        const auto named = [&](const char* id, const std::string& variables = {}) {
            return SpawnEmitter(id, at, ServerVariables(variables), {}, reserve);
        };
        // Level events with the particle flag carry a particle type, not a block ID.
        if (event >= 0x4000 && event < 0x4100) {
            static constexpr auto identifiers = [] {
                std::array<const char*, 256> ids{};
                ids[2] = "minecraft:basic_bubble_particle_manual";
                ids[3] = "minecraft:basic_crit_particle";
                ids[5] = "minecraft:basic_smoke_particle";
                ids[6] = "minecraft:explosion_manual";
                ids[7] = "minecraft:water_evaporation_manual";
                ids[8] = "minecraft:basic_flame_particle";
                ids[9] = "minecraft:candle_flame_particle";
                ids[10] = "minecraft:lava_particle";
                ids[11] = "minecraft:basic_smoke_particle";
                ids[13] = "minecraft:rising_border_dust_particle";
                ids[16] = "minecraft:large_explosion";
                ids[17] = "minecraft:huge_explosion_emitter";
                ids[18] = "minecraft:breeze_wind_explosion_emitter";
                ids[19] = "minecraft:mobflame_single";
                ids[20] = "minecraft:heart_particle";
                ids[22] = "minecraft:mycelium_dust_particle";
                ids[24] = "minecraft:mob_portal";
                ids[26] = "minecraft:water_splash_particle_manual";
                ids[28] = "minecraft:water_drip_particle";
                ids[29] = "minecraft:lava_drip_particle";
                ids[30] = "minecraft:honey_drip_particle";
                ids[31] = "minecraft:stalactite_water_drip_particle";
                ids[32] = "minecraft:stalactite_lava_drip_particle";
                ids[33] = "minecraft:falling_dust";
                ids[34] = ids[35] = ids[36] = "minecraft:mobspell_emitter";
                ids[39] = "minecraft:rain_splash_particle";
                ids[40] = "minecraft:villager_angry";
                ids[41] = "minecraft:villager_happy";
                ids[42] = "minecraft:enchanting_table_particle";
                ids[44] = "minecraft:note_particle";
                ids[45] = "minecraft:witchspell_emitter";
                ids[48] = "minecraft:endrod";
                ids[49] = "minecraft:dragon_breath_lingering";
                ids[50] = "minecraft:llama_spit_smoke";
                ids[51] = "minecraft:totem_manual";
                ids[57] = "minecraft:colored_flame_particle";
                ids[58] = "minecraft:sparkler_emitter";
                ids[60] = "minecraft:bubble_column_up_particle";
                ids[61] = "minecraft:bubble_column_down_particle";
                ids[62] = "minecraft:sneeze";
                ids[63] = "minecraft:shulker_bullet";
                ids[64] = "minecraft:bleach";
                ids[65] = "minecraft:dragon_destroy_block";
                ids[66] = "minecraft:mycelium_dust_particle";
                ids[67] = "minecraft:falling_border_dust_particle";
                ids[68] = "minecraft:campfire_smoke_particle";
                ids[69] = "minecraft:campfire_tall_smoke_particle";
                ids[70] = "minecraft:dragon_breath_fire";
                ids[71] = "minecraft:dragon_breath_trail";
                ids[72] = "minecraft:blue_flame_particle";
                ids[73] = "minecraft:soul_particle";
                ids[74] = "minecraft:obsidian_tear_particle";
                ids[75] = "minecraft:portal_reverse_particle";
                ids[76] = "minecraft:snowflake_particle";
                ids[77] = "minecraft:vibration_signal";
                ids[79] = "minecraft:spore_blossom_shower_particle";
                ids[80] = "minecraft:spore_blossom_ambient_particle";
                ids[81] = "minecraft:wax_particle";
                ids[82] = "minecraft:electric_spark_particle";
                ids[83] = "minecraft:shriek_particle";
                ids[84] = "minecraft:sculk_soul_particle";
                ids[85] = "minecraft:sonic_explosion";
                ids[87] = "minecraft:cherry_leaves_particle";
                ids[88] = "minecraft:dust_plume";
                ids[89] = "minecraft:white_smoke_particle";
                ids[91] = "minecraft:wind_explosion_emitter";
                ids[95] = "minecraft:pale_oak_leaves_particle";
                ids[98] = "minecraft:green_flame_particle";
                ids[99] = "minecraft:pause_mob_growth";
                ids[100] = "minecraft:reset_mob_growth";
                ids[101] = "minecraft:sulfur_cube_goo";
                ids[102] = "minecraft:orange_poplar_leaves_particle";
                ids[103] = "minecraft:red_poplar_leaves_particle";
                ids[104] = "minecraft:yellow_poplar_leaves_particle";
                ids[105] = "minecraft:ice_ball_break_particle";
                return ids;
            }();
            const char* id = identifiers[event - 0x4000];
            if (!id || !SpawnEmitter(id, at, EventVariables(event - 0x4000, data), {}, reserve))
                return false;
            // A manual emitter has no autonomous emission rate. The event is its trigger.
            Live& live = emitters.back();
            // The explosion seed is a level event. Run one active interval of its
            // looping emitter, without changing persistent pack emitters.
            live.e.singleCycle = event == 0x4011 && live.e.def->lifeKind == 1;
            // Instant events with zero active time still fire at creation. Run the normal
            // update once so the count expression sees the emitter's initialized variables.
            live.e.eventBurst = live.e.def->rateKind == 0 && live.e.lifetime == 0.0;
            if (live.e.def->rateKind == 2) {
                SpawnOne(live);
                live.e.done = true;
            }
            return true;
        }
        switch (event) {
        case 2019:
            return SpawnEmitter("minecraft:egg_destroy_emitter", at + glm::dvec3(0.5, 0, 0.5), {}, {},
                                reserve);
        case 2020:
            return named("minecraft:ice_evaporation_emitter");
        case 2022:
            return named("minecraft:knockback_roar_particle");
        case 3610:
            return named("minecraft:breeze_wind_explosion_emitter");
        case 3614:
            return named("minecraft:wind_explosion_emitter");
        case 3611:
        case 3615:
            return named(event == 3611 ? "minecraft:trial_spawner_detection"
                                       : "minecraft:trial_spawner_detection_charged",
                         R"({"variable.player_count":)" + std::to_string(data) + "}");
        default:
            return false;
        }
    }

    bool DataParticles::SpawnBlockExplosion(const BlockExplosion& explosion) {
        static const std::string puffEffect = "minecraft:explosion_particle";
        constexpr int smokeEvent = 0x4005;
        if (!Has(puffEffect))
            return false;
        // A larger blast keeps an even sample of its blocks instead of only the first ones.
        const size_t stride = 1 + explosion.blocks.size() / kMaxExplosionBlocks;
        for (size_t i = 0; i < explosion.blocks.size(); i += stride) {
            const auto puff = MakeExplosionPuff(explosion, explosion.blocks[i], [this] {
                return Rand();
            });
            molang::Value velocity = molang::Value::Struct();
            velocity.MemberRef(molang::Intern("x")) = molang::Value::Num(puff.velocity.x);
            velocity.MemberRef(molang::Intern("y")) = molang::Value::Num(puff.velocity.y);
            velocity.MemberRef(molang::Intern("z")) = molang::Value::Num(puff.velocity.z);
            SpawnEmitter(puffEffect, puff.puff, {{"velocity", std::move(velocity)}});
            SpawnBedrockEvent(smokeEvent, puff.smoke, 0);
        }
        return true;
    }

    void DataParticles::SpawnOne(Live& live, int limit) {
        const int n = density.Emit();
        for (int i = 0; i < n && live.e.alive < limit; ++i)
            SpawnSample(live);
    }
    void DataParticles::SpawnSample(Live& live) {
        Emitter& e = live.e;
        const Def& d = *e.def;
        if (particles.size() >= particleLimit)
            return;
        Particle p;
        p.def = &d;
        p.emitterId = live.id;
        p.emitter = static_cast<size_t>(&live - emitters.data());
        for (float& i : p.random)
            i = static_cast<float>(Rand());
        molang::Scope& scope = spawnScope;
        if (!d.constantSpawn) {
            if (d.independentSpawn) {
                uint64_t seed = Mix(e.randomPrefix, e.age);
                for (float r : p.random)
                    seed = Mix(seed, r);
                scope.random.Seed(Mix(seed, p.age));
            } else {
                Prepare(scope, e, &p);
            }
        }
        glm::dvec3 offset(Num(d.offset[0], scope, 0), Num(d.offset[1], scope, 0), Num(d.offset[2], scope, 0));
        glm::dvec3 local(0.0);
        const auto unit = [&]() {
            glm::dvec3 v(Rand() * 2 - 1, Rand() * 2 - 1, Rand() * 2 - 1);
            for (int i = 0; i < 8 && glm::dot(v, v) > 1.0; i++)
                v = glm::dvec3(Rand() * 2 - 1, Rand() * 2 - 1, Rand() * 2 - 1);
            const double len = glm::length(v);
            return len > 1e-6 ? v / len : glm::dvec3(0.0, 1.0, 0.0);
        };
        if (d.shape == 1) {
            const double r = Num(d.radius, scope, 1.0);
            local = unit() * r * std::cbrt(Rand());
        } else if (d.shape == 2) {
            local = glm::dvec3((Rand() * 2 - 1) * Num(d.halfDim[0], scope, 0),
                               (Rand() * 2 - 1) * Num(d.halfDim[1], scope, 0),
                               (Rand() * 2 - 1) * Num(d.halfDim[2], scope, 0));
        } else if (d.shape == 3) {
            glm::dvec3 n(Num(d.normal[0], scope, 0), Num(d.normal[1], scope, 1), Num(d.normal[2], scope, 0));
            if (glm::dot(n, n) < 1e-9)
                n = {0, 1, 0};
            n = glm::normalize(n);
            glm::dvec3 a = std::fabs(n.y) < 0.99 ? glm::normalize(glm::cross(n, glm::dvec3(0, 1, 0)))
                                                 : glm::dvec3(1, 0, 0);
            const glm::dvec3 b = glm::cross(n, a);
            const double r = Num(d.radius, scope, 1.0) * std::sqrt(Rand());
            const double ang = Rand() * 6.283185307179586;
            local = a * (std::cos(ang) * r) + b * (std::sin(ang) * r);
        }
        p.pos = e.origin + offset + local;
        glm::dvec3 dir(0.0);
        if (d.dirMode == 2) {
            dir = {Num(d.dir[0], scope, 0), Num(d.dir[1], scope, 0), Num(d.dir[2], scope, 0)};
        } else if (glm::dot(local, local) > 1e-12) {
            dir = glm::normalize(local);
            if (d.dirMode == 1)
                dir = -dir;
        } else {
            dir = unit();
        }
        if (d.speed[1] || d.speed[2]) {
            p.vel = {Num(d.speed[0], scope, 0), Num(d.speed[1], scope, 0), Num(d.speed[2], scope, 0)};
        } else {
            if (glm::dot(dir, dir) > 1e-12)
                dir = glm::normalize(dir);
            p.vel = dir * Num(d.speed[0], scope, 0);
        }
        p.lifetime = std::max(0.05, Num(d.particleLife, scope, 1.0));
        p.rotation = static_cast<float>(Num(d.spin, scope, 0)) * kDeg;
        p.rotationRate = static_cast<float>(Num(d.spinRate, scope, 0)) * kDeg;
        if (d.gradientRandom >= 0) {
            auto color = GradientColor(d, p.random[d.gradientRandom], scope);
            if (d.blend == 0)
                color.a = 1;
            p.gradientTint = {color, Pack(color)};
        }
        p.simpleMotion = d.constantMotion && !(d.dynamic && d.collide);
        particles.push_back(std::move(p));
        if (!d.constantMotion)
            MarkMotion(particles.size() - 1, true);
        e.alive++;
        Fire(d.particleCreated, e, &particles.back());
    }

    void DataParticles::MarkMotion(size_t index, bool active) {
        const uint64_t bit = uint64_t{1} << (index % 64);
        auto& word = motionMask[index / 64];
        word = active ? word | bit : word & ~bit;
    }

    void DataParticles::RemoveParticle(size_t index) {
        const size_t tail = particles.size() - 1;
        particles[index] = particles.back();
        MarkMotion(index, !particles[index].def->constantMotion);
        MarkMotion(tail, false);
        particles.pop_back();
    }

    void DataParticles::Update(float dt, const DataWorld& world) {
        FollowActors(world);
        Advance(dt, world);
        SpawnBirths();
    }

    void DataParticles::FollowActors(const DataWorld& world) {
        if (!world.actor)
            return;
        bool carries = false;
        for (Live& live : emitters) {
            Emitter& e = live.e;
            e.carried = glm::dvec3(0.0);
            if (!e.anchor)
                continue;
            const auto at = world.actor(e.anchor->actor);
            if (!at) {
                e.anchor.reset();
                e.done = true;
                continue;
            }
            const glm::dvec3 origin = *at + e.anchor->offset;
            if (e.def->localPosition) {
                e.carried = origin - e.origin;
                carries = true;
            }
            e.origin = origin;
        }
        if (!carries)
            return;
        for (Particle& p : particles)
            if (p.emitter < emitters.size() && emitters[p.emitter].id == p.emitterId)
                p.pos += emitters[p.emitter].e.carried;
    }

    void DataParticles::Advance(float dt, const DataWorld& world) {
        dt = std::min(dt, 0.1f);
        molang::Scope scope;
        bool simple = true;
        for (Live& live : emitters) {
            Emitter& e = live.e;
            const Def& d = *e.def;
            simple &= d.constantMotion && !(d.dynamic && d.collide && world.solid);
            if (e.done)
                continue;
            if (!d.constantEmitter)
                Prepare(scope, e, nullptr);
            for (const ExprPtr& u : d.perUpdate)
                if (u)
                    u->Eval(scope);
            if (!d.perUpdate.empty() || !d.curves.empty())
                for (auto it = scope.variables.begin(); it != scope.variables.end(); ++it)
                    if (!it->first.starts_with("emitter_"))
                        e.variables.Ref(it.id()) = it->second;
            const double before = e.age;
            e.age += dt;
            bool active = true;
            double cycle = 0.0;
            if (d.lifeKind == 0) {
                active = before < e.lifetime || e.eventBurst;
            } else if (d.lifeKind == 1) {
                const double on = d.activeTime ? d.activeTime->Number(scope) : 10.0;
                const double off = d.sleepTime ? d.sleepTime->Number(scope) : 0.0;
                cycle = std::max(0.001, on + off);
                const double phase = std::fmod(before, cycle);
                active = phase < on;
                if (phase + dt >= cycle)
                    e.fired = false;
            } else if (d.lifeKind == 2) {
                active = !d.activation || d.activation->Number(scope) != 0.0;
                if (d.expiration && d.expiration->Number(scope) != 0.0) {
                    e.done = true;
                    Fire(d.expired, e, nullptr);
                    continue;
                }
            }
            for (const Moment& moment : d.timeline)
                if (Reached(moment.at, before, e.age, cycle))
                    Fire(moment.events, e, nullptr);
            if (active) {
                if (d.rateKind == 0) {
                    if (!e.fired) {
                        e.fired = true;
                        const int n = static_cast<int>(Num(d.instantCount, scope, 1));
                        for (int i = 0; i < n && i < 1024; i++)
                            SpawnOne(live);
                    }
                } else if (d.rateKind == 1) {
                    const double rate = Num(d.steadyRate, scope, 1.0);
                    const int max = static_cast<int>(Num(d.steadyMax, scope, 50.0));
                    e.spawnDebt += rate * dt;
                    while (e.spawnDebt >= 1.0) {
                        e.spawnDebt -= 1.0;
                        if (e.alive < max)
                            SpawnOne(live, max);
                    }
                }
            }
            if ((d.lifeKind == 0 || e.singleCycle) && e.age >= e.lifetime) {
                e.done = true;
                Fire(d.expired, e, nullptr);
            }
        }
        // No index scatter, scratch writes or expression dispatch on constant frames.
        // Keep the original swap removal order and integrate velocity before position.
        const auto integrate = [this, dt](Particle& p, const Def& d, const auto& v) {
            if (d.parametric) {
                p.pos = emitters[p.emitter].e.origin + glm::dvec3(v[RelPos0], v[RelPos1], v[RelPos2]);
            } else if (d.dynamic) {
                const glm::dvec3 acceleration(v[Accel0], v[Accel1], v[Accel2]);
                p.vel += (acceleration - p.vel * v[Drag]) * static_cast<double>(dt);
                p.pos += p.vel * static_cast<double>(dt);
                p.rotationRate += static_cast<float>(v[RotAccel] * dt * kDeg);
                p.rotationRate -= static_cast<float>(v[RotDrag]) * p.rotationRate * dt;
            }
            if (d.angle) {
                p.rotation = static_cast<float>(v[Angle]) * kDeg;
            } else {
                p.rotation += p.rotationRate * dt;
            }
        };
        if (simple) {
            for (size_t i = 0; i < particles.size();) {
                Particle& p = particles[i];
                const auto& d = *p.def;
                const auto& v = d.motionValues;
                const bool valid = p.emitter < emitters.size() && emitters[p.emitter].id == p.emitterId;
                p.age += dt;
                if (!valid || p.age >= p.lifetime || v[Expire] != 0) {
                    if (valid) {
                        auto& owner = emitters[p.emitter].e;
                        owner.alive = std::max(0, owner.alive - 1);
                        Fire(d.particleExpired, owner, &p);
                    }
                    RemoveParticle(i);
                    continue;
                }
                integrate(p, d, v);
                ++i;
            }
            CompactParticleOwners(emitters, particles, ownerRemap, [](const Live& l) {
                return l.e.done && l.e.alive <= 0;
            });
            return;
        }
        // Motion expressions depend only on each particle's own state and its
        // emitter's variables, so every particle of a definition is evaluated
        // in one batch before the sequential update applies the results.
        thread_local Groups groups;
        groups.Restart();
        for (size_t word = 0; word * 64 < particles.size(); ++word) {
            for (auto bits = motionMask[word]; bits; bits &= bits - 1) {
                const size_t i = word * 64 + std::countr_zero(bits);
                Particle& p = particles[i];
                if (p.emitter >= emitters.size() || emitters[p.emitter].id != p.emitterId)
                    continue;
                auto& g = groups.Of(p.def);
                p.motionRow = static_cast<uint16_t>(g.indices.size());
                g.indices.push_back(static_cast<uint32_t>(i));
            }
        }
        groups.DropUnused();
        for (auto& [def, g] : groups.map) {
            const Def& d = *def;
            const bool collide = d.dynamic && d.collide && world.solid;
            const auto exprs = MotionChannels(d, collide);
            g.batched = g.indices.size() >= 4 && !d.particleUpdate && EvaluateGroup(d, g, exprs);
        }
        for (size_t i = 0; i < particles.size();) {
            Particle& p = particles[i];
            const Def& d = *p.def;
            Live* owner = p.emitter < emitters.size() && emitters[p.emitter].id == p.emitterId
                              ? &emitters[p.emitter]
                              : nullptr;
            bool dead = false;
            if (owner && (p.simpleMotion || (d.constantMotion && !world.solid))) {
                p.age += dt;
                if (!(p.age >= p.lifetime) && d.motionValues[Expire] == 0) {
                    integrate(p, d, d.motionValues);
                    ++i;
                    continue;
                }
                owner->e.alive = std::max(0, owner->e.alive - 1);
                Fire(d.particleExpired, owner->e, &p);
                RemoveParticle(i);
                continue;
            }
            if (owner) {
                const Group* group = d.constantMotion ? nullptr : &groups.Of(p.def);
                const uint32_t row = p.motionRow;
                const bool batched = group && group->batched && !group->scalarLanes[row];
                if (!d.constantMotion && !batched)
                    Prepare(scope, owner->e, &p);
                if (d.particleUpdate)
                    d.particleUpdate->Eval(scope);
                const auto value = [&](Motion slot, const ExprPtr& e, double fallback) {
                    if (!e)
                        return fallback;
                    if (d.motionConstants & (1u << slot))
                        return d.motionValues[slot];
                    return batched ? group->Result(slot, row) : e->Number(scope);
                };
                if (d.particleExpire && value(Expire, d.particleExpire, 0) != 0.0)
                    dead = true;
                if (d.parametric) {
                    p.pos = owner->e.origin + glm::dvec3(value(RelPos0, d.relPos[0], 0),
                                                         value(RelPos1, d.relPos[1], 0),
                                                         value(RelPos2, d.relPos[2], 0));
                } else if (d.dynamic) {
                    glm::dvec3 acc(value(Accel0, d.accel[0], 0), value(Accel1, d.accel[1], 0),
                                   value(Accel2, d.accel[2], 0));
                    acc -= p.vel * value(Drag, d.drag, 0);
                    p.vel += acc * static_cast<double>(dt);
                    glm::dvec3 next = p.pos + p.vel * static_cast<double>(dt);
                    if (d.collide && world.solid && value(CollisionEnabled, d.collisionEnabled, 1) != 0) {
                        const double radius = value(CollideRadius, d.collideRadius, 0.01);
                        const double speed = glm::length(p.vel);
                        bool touches = false;
                        for (int axis = 0; axis < 3; axis++) {
                            glm::dvec3 probe = p.pos;
                            probe[axis] = next[axis] + (p.vel[axis] > 0 ? radius : -radius);
                            if (world.solid(static_cast<int>(std::floor(probe.x)),
                                            static_cast<int>(std::floor(probe.y)),
                                            static_cast<int>(std::floor(probe.z)))) {
                                touches = true;
                                next[axis] = p.pos[axis];
                                p.vel[axis] *= -d.restitution;
                                for (int other = 0; other < 3; other++)
                                    if (other != axis)
                                        p.vel[other] *= std::max(0.0f, 1.0f - d.collideDrag * dt);
                                if (d.expireOnContact)
                                    dead = true;
                            }
                        }
                        if (touches && !p.touching)
                            for (const Contact& contact : d.contacts)
                                if (speed >= contact.minSpeed)
                                    Fire({contact.event}, owner->e, &p);
                        p.touching = touches;
                    }
                    p.pos = next;
                    p.rotationRate += static_cast<float>(value(RotAccel, d.rotAccel, 0) * dt * kDeg);
                    p.rotationRate -= static_cast<float>(value(RotDrag, d.rotDrag, 0)) * p.rotationRate * dt;
                }
                if (d.angle) {
                    p.rotation = static_cast<float>(value(Angle, d.angle, 0)) * kDeg;
                } else {
                    p.rotation += p.rotationRate * dt;
                }
            } else {
                dead = true;
            }
            const double before = p.age;
            p.age += dt;
            if (owner)
                for (const Moment& moment : d.particleTimeline)
                    if (Reached(moment.at, before, p.age))
                        Fire(moment.events, owner->e, &p);
            if (p.age >= p.lifetime)
                dead = true;
            if (dead) {
                if (owner) {
                    owner->e.alive = std::max(0, owner->e.alive - 1);
                    Fire(d.particleExpired, owner->e, &p);
                }
                RemoveParticle(i);
            } else {
                i++;
            }
        }
        CompactParticleOwners(emitters, particles, ownerRemap, [](const Live& l) {
            return l.e.done && l.e.alive <= 0;
        });
    }

    glm::vec4 DataParticles::GradientColor(const Def& d, float t, molang::Scope& scope) const {
        const auto color = [&](const GradientStop& stop) {
            glm::vec4 c = stop.color;
            for (int i = 0; i < 4; i++)
                if (stop.channel[i])
                    c[i] = static_cast<float>(stop.channel[i]->Number(scope));
            return c;
        };
        const auto& stops = d.gradient.stops;
        const auto next = std::ranges::upper_bound(stops, t, {}, &GradientStop::at);
        if (next == stops.begin())
            return color(stops.front());
        if (next == stops.end())
            return color(stops.back());
        const auto& from = *std::prev(next);
        const float span = std::max(1e-6f, next->at - from.at);
        return glm::mix(color(from), color(*next), (t - from.at) / span);
    }

    ParticleQuadInstance CustomQuad::Instance(const glm::dvec3& base) const {
        const glm::vec3 c(centre - base);
        return {{{{c.x, c.y, c.z},
                  {right.x, right.y, right.z},
                  {up.x, up.y, up.z},
                  {drawScale.x, drawScale.y, drawScale.z}},
                 abgr,
                 {u0, v0, u1, v1}},
                blockLight,
                skyLight};
    }

    struct DataParticles::QuadOutput {
        std::vector<CustomQuad>* quads = nullptr;
        size_t written = 0;
        const BatchFor* batchFor = nullptr;
        glm::dvec3 base{0.0};
        CustomQuad scratch;
        const Def* last = nullptr;
        std::vector<ParticleQuadInstance>* batch = nullptr;

        CustomQuad& Next(const Def& d) {
            if (batchFor) {
                if (last != &d) {
                    batch = &(*batchFor)(d.texture, d.blend);
                    last = &d;
                }
                return scratch;
            }
            if (written == quads->size())
                quads->emplace_back();
            auto& q = (*quads)[written++];
            q.blend = d.blend;
            if (q.texture != d.texture)
                q.texture = d.texture;
            return q;
        }
    };

    void DataParticles::Collect(const CameraView& cam, const DataWorld& world, std::vector<CustomQuad>& out,
                                Output mode) const {
        QuadOutput output{.quads = &out, .written = mode == Output::Append ? out.size() : 0};
        CollectQuads(cam, world, output);
        out.resize(output.written);
    }

    void DataParticles::CollectInstances(CameraView cam, const DataWorld& world, const glm::dvec3& base,
                                         const BatchFor& batchFor) const {
        cam.instanceBasis = true;
        QuadOutput output{.batchFor = &batchFor, .base = base};
        CollectQuads(cam, world, output);
    }

    void DataParticles::CollectQuads(const CameraView& cam, const DataWorld& world,
                                     QuadOutput& output) const {
        // Appearance expressions are evaluated per definition as batches over
        // every visible particle, without building a scope per particle.
        thread_local Groups groups;
        struct VisibleParticle {
            uint32_t index, row;
            const Group* group;
        };
        thread_local std::vector<VisibleParticle> visible;
        visible.clear();
        visible.reserve(particles.size());
        groups.Restart();

        for (size_t index = 0; index < particles.size(); ++index) {
            const Particle& p = particles[index];
            if (p.emitter >= emitters.size() || emitters[p.emitter].id != p.emitterId) {
                continue;
            }
            // Cull fixed-size billboards before gathering expression columns.
            // Dynamic sizes and scripted curves keep the original evaluation order.
            const float radius = p.def->fixedRadius;
            if (cam.frustum && radius >= 0) {
                const glm::vec3 c(p.pos);
                if (!cam.frustum->Visible(c.x - radius, c.y - radius, c.z - radius, c.x + radius,
                                          c.y + radius, c.z + radius)) {
                    continue;
                }
            }
            if (p.def->constantAppearance) {
                visible.push_back({static_cast<uint32_t>(index), 0, nullptr});
                continue;
            }
            auto& g = groups.Of(p.def);
            visible.push_back({static_cast<uint32_t>(index), static_cast<uint32_t>(g.indices.size()), &g});
            g.indices.push_back(static_cast<uint32_t>(index));
        }
        groups.DropUnused();
        for (auto& [def, g] : groups.map) {
            const Def& d = *def;
            const auto exprs = AppearanceChannels(d);
            g.batched = g.indices.size() >= 4 && !d.gradient.dynamic && !d.particleUpdate &&
                        !d.particleRender && EvaluateGroup(d, g, exprs);
        }
        // Node references survive rehash. DropUnused only erases groups
        // without visible rows. Keep the original blend and script order.
        if (output.quads)
            output.quads->reserve(output.written + visible.size());
        molang::Scope scope;
        const glm::vec3 horizontal(cam.right.x, 0.f, cam.right.z);
        const auto uprightRight =
            glm::dot(horizontal, horizontal) > 0.f ? glm::normalize(horizontal) : horizontal;
        for (const auto& [index, row, group] : visible) {
            const Particle& p = particles[index];
            const Def& d = *p.def;
            const bool batched = group && group->batched && !group->scalarLanes[row];
            if (!d.constantAppearance && !batched)
                Prepare(scope, emitters[p.emitter].e, &p);
            for (const ExprPtr* e : {&d.particleUpdate, &d.particleRender})
                if (*e)
                    (*e)->Eval(scope);
            const auto value = [&](Slot slot, const ExprPtr& e, double fallback) {
                if (!e)
                    return fallback;
                if (d.appearanceConstants & (1u << slot))
                    return d.appearanceValues[slot];
                return batched ? group->Result(slot, row) : e->Number(scope);
            };
            const bool inlineScale = cam.instanceBasis && d.scaleRandom >= 0;
            float w = 1, h = 1;
            if (d.scaleRandom >= 0) {
                if (!inlineScale || cam.frustum) {
                    const float product = p.random[d.scaleRandom] * d.multiplier;
                    w = h = product + d.bias;
                }
            } else {
                w = static_cast<float>(value(Size0, d.size[0], 0.1));
                h = static_cast<float>(value(Size1, d.size[1], 0.1));
            }
            if (cam.frustum && !(d.fixedRadius >= 0)) {
                const float r = std::abs(w) + std::abs(h) + .125f;
                const glm::vec3 c(p.pos);
                if (!cam.frustum->Visible(c.x - r, c.y - r, c.z - r, c.x + r, c.y + r, c.z + r))
                    continue;
            }
            CustomQuad& q = output.Next(d);
            q.centre = p.pos;
            q.blockLight = q.skyLight = -1;
            glm::vec3 right = cam.right, up = cam.up;
            const auto f = d.facing;
            using Facing = Def::Facing;
            if (f == Facing::Upright) {
                right = glm::dot(horizontal, horizontal) > 0.f ? uprightRight : glm::normalize(horizontal);
                up = {0.0f, 1.0f, 0.0f};
            } else if (f == Facing::XY) {
                right = {1, 0, 0};
                up = {0, 1, 0};
            } else if (f == Facing::XZ) {
                right = {1, 0, 0};
                up = {0, 0, 1};
            } else if (f == Facing::YZ) {
                right = {0, 0, 1};
                up = {0, 1, 0};
            } else if (f == Facing::Direction) {
                glm::vec3 v = glm::vec3(p.vel);
                if (glm::dot(v, v) > d.minSpeed * d.minSpeed) {
                    up = glm::normalize(v);
                    glm::vec3 r = glm::cross(up, cam.forward);
                    right = glm::dot(r, r) > 1e-8f ? glm::normalize(r) : cam.right;
                }
            }
            if (p.rotation != 0.0f && f != Facing::XY && f != Facing::XZ && f != Facing::YZ) {
                const float c = std::cos(p.rotation), s = std::sin(p.rotation);
                const glm::vec3 r2 = right * c + up * s, u2 = up * c - right * s;
                right = r2;
                up = u2;
            }
            q.drawScale =
                inlineScale ? glm::vec3(p.random[d.scaleRandom], d.multiplier, d.bias) : glm::vec3(1, 1, 0);
            q.right = inlineScale ? right : right * w;
            q.up = inlineScale ? up : up * h;
            if (!d.frameUv.empty()) {
                const double count = static_cast<double>(d.frameUv.size());
                double frame = d.stretch ? p.age / p.lifetime * count : value(Fps, d.fps, 0.) * p.age;
                frame = d.loop ? std::fmod(frame, count) : std::min(frame, count - 1.);
                const auto& uv = d.frameUv[static_cast<size_t>(std::max(0., frame))];
                q.u0 = uv[0];
                q.v0 = uv[1];
                q.u1 = uv[2];
                q.v1 = uv[3];
            } else if (d.staticUv) {
                q.u0 = d.insetUv[0];
                q.v0 = d.insetUv[1];
                q.u1 = d.insetUv[2];
                q.v1 = d.insetUv[3];
            } else {
                float u = 0, v = 0, uw = d.texW, vh = d.texH;
                if (d.flipbook) {
                    u = static_cast<float>(value(BaseUv0, d.baseUv[0], 0));
                    v = static_cast<float>(value(BaseUv1, d.baseUv[1], 0));
                    uw = static_cast<float>(value(SizeUv0, d.sizeUv[0], d.texW));
                    vh = static_cast<float>(value(SizeUv1, d.sizeUv[1], d.texH));
                    const double maxFrame = std::max(1.0, value(MaxFrame, d.maxFrame, 1.0));
                    double frame = d.stretch ? p.age / p.lifetime * maxFrame : value(Fps, d.fps, 0.0) * p.age;
                    frame = d.loop ? std::fmod(frame, maxFrame) : std::min(frame, maxFrame - 1.0);
                    const double index = std::floor(std::max(0.0, frame));
                    u += d.stepUv[0] * static_cast<float>(index);
                    v += d.stepUv[1] * static_cast<float>(index);
                } else if (d.uv[0]) {
                    u = static_cast<float>(value(Uv0, d.uv[0], 0));
                    v = static_cast<float>(value(Uv1, d.uv[1], 0));
                    uw = static_cast<float>(value(UvSize0, d.uvSize[0], d.texW));
                    vh = static_cast<float>(value(UvSize1, d.uvSize[1], d.texH));
                }
                const float inset = 0.02f;
                q.u0 = (u + inset) / d.texW;
                q.v0 = (v + inset) / d.texH;
                q.u1 = (u + uw - inset) / d.texW;
                q.v1 = (v + vh - inset) / d.texH;
            }
            const Tint* tint = d.gradientRandom >= 0 ? &p.gradientTint : d.staticTint ? &d.tint : nullptr;
            glm::vec4 c(1.0f);
            if (tint) {
                c = tint->color;
            } else if (d.hasGradient) {
                c = GradientColor(d, static_cast<float>(value(Interpolant, d.interpolant, 0.0)), scope);
            } else if (d.hasColor) {
                c = {static_cast<float>(value(Color0, d.color[0], 1)),
                     static_cast<float>(value(Color1, d.color[1], 1)),
                     static_cast<float>(value(Color2, d.color[2], 1)),
                     static_cast<float>(value(Color3, d.color[3], 1))};
            }
            // Alpha-tested materials cut on the texture alone. Vanilla effects such as
            // explosions declare a zero alpha here and are still drawn.
            if (d.blend == 0)
                c.a = 1.0f;
            const bool rgbLight = !world.lightLevels && d.lit && world.light;
            if (world.lightLevels) {
                const glm::ivec2 l = d.lit ? world.lightLevels(p.pos) : glm::ivec2(15, 15);
                q.blockLight = static_cast<int8_t>(l.x);
                q.skyLight = static_cast<int8_t>(l.y);
            } else if (rgbLight) {
                c = glm::vec4(glm::vec3(c) * world.light(p.pos), c.a);
            }
            q.abgr = tint && !rgbLight ? tint->packed : Pack(c);
            if (output.batch)
                output.batch->push_back(q.Instance(output.base));
        }
    }
}
