// Molang query codes: the code-based entity fast path must return exactly what
// the original string-matching path returns, and expressions evaluated through
// a host with QueryFast must equal evaluation through Query alone.
#include "client/systems/attachable/Molang.hpp"
#include "client/systems/entity/EntityQuery.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace perlin;
using molang::QueryCode;
using molang::Value;
using entity::Entity;

namespace {
    int failures = 0;
    void Check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    }
    bool Same(const Value& a, const Value& b) {
        return a.isString == b.isString && a.s == b.s && (a.n == b.n || (std::isnan(a.n) && std::isnan(b.n)));
    }

    struct SlowHost final : molang::Host, entity::QueryContext {
        bool Query(const std::string& name, const molang::Args& args, Value& out) override {
            return entity::EvalEntityQuery(*this, name, args, out);
        }
    };
    struct FastHost final : molang::Host, entity::QueryContext {
        bool Query(const std::string& name, const molang::Args& args, Value& out) override {
            return entity::EvalEntityQuery(*this, name, args, out);
        }
        bool QueryFast(QueryCode code, const std::string& name, const molang::Args& args,
                       Value& out) override {
            return entity::EvalEntityQueryFast(*this, code, name, args, out);
        }
    };

    template <class H> void Randomize(H& h, Entity& e, std::mt19937& rng) {
        std::uniform_real_distribution<float> f(-400.0f, 400.0f);
        h.e = &e;
        h.dt = f(rng);
        h.partial = f(rng);
        h.limbSwing = f(rng);
        h.walkDistance = f(rng);
        h.limbAmount = f(rng);
        h.groundSpeed = rng() % 3 == 0 ? 0.05f : f(rng);
        h.verticalSpeed = f(rng);
        h.animTime = f(rng);
        h.bodyYaw = f(rng);
        h.headYaw = f(rng);
        h.pitch = f(rng);
        h.life = f(rng);
        h.yawSpeed = f(rng);
        h.timeOfDay = f(rng);
        h.firstPerson = rng() & 1;
        e.onGround = rng() & 1;
        e.health = static_cast<float>(rng() % 3);
        e.flags = rng() & 1 ? ~0ull : 0ull;
    }
}

int main() {
    std::mt19937 rng(42);
    const char* names[] = {"anim_time",       "life_time",           "modified_distance_moved",
                           "walk_distance",   "modified_move_speed", "ground_speed",
                           "vertical_speed",  "delta_time",          "frame_alpha",
                           "yaw_speed",       "time_of_day",         "is_on_ground",
                           "is_alive",        "is_moving",           "is_first_person",
                           "head_x_rotation", "head_y_rotation",     "body_y_rotation",
                           "is_baby",         "is_sneaking",         "target_x_rotation",
                           "not_a_query"};
    int resolved = 0;
    for (const char* n : names)
        resolved += molang::ResolveQuery(n) != QueryCode::Unknown;
    Check(resolved == static_cast<int>(QueryCode::Count), "every query code is reachable by name");

    {
        Entity e;
        FastHost host;
        host.e = &e;
        host.firstPerson = true;
        host.limbSwing = 3;
        host.walkDistance = 1;
        host.limbAmount = 2;
        host.swingDuration = 0.25f;
        e.flags = entity::flag::Baby;
        molang::Scope scope;
        scope.host = &host;
        const auto eval = [&](const char* text) {
            return molang::Expr::Parse(text)->Number(scope);
        };
        Check(eval("q.walk_distance") == 1 && eval("q.modified_distance_moved") == 3,
              "separate travel counters");
        Check(eval("q.modified_move_speed") == 1.5, "cap speed before applying baby scale");
        Check(eval("q.is_first_person") == 0, "deprecated first person query");
        Check(eval("q.base_swing_duration") == 0.3 && eval("q.modified_swing_duration") == 0.25,
              "base and modified swing durations in seconds");
        e.mainHand = "minecraft:bow";
        e.offHand = "minecraft:shield";
        Check(eval("q.is_item_name_any('slot.weapon.mainhand', 'minecraft:bow')") == 1,
              "equipment name without a slot index");
        Check(eval("q.is_item_name_any('off_hand', 0, 'shield')") == 1, "offhand with a slot index");
        host.maxUseTicks = 25;
        host.usedTicks = 5;
        Check(eval("q.item_remaining_use_duration") == 0, "idle item");
        host.using_ = true;
        Check(eval("q.is_using_item") == 1, "local use without an actor metadata update");
        Check(eval("q.main_hand_item_use_duration") == 20 && eval("q.main_hand_item_max_duration") == 25,
              "legacy tick counters");
        Check(eval("q.item_in_use_duration") == 100 && eval("q.item_max_use_duration") == 500,
              "26.70 elapsed and maximum scaling");
        Check(eval("q.item_remaining_use_duration") == 1, "time left in seconds");
        Check(eval("q.item_remaining_use_duration(10)") == 8, "normalized time left");
        Check(eval("q.item_remaining_use_duration('main_hand', 10)") == 8, "slot and range");
        Check(eval("q.item_remaining_use_duration('off_hand')") == 0, "inactive slot");
        host.useOffhand = true;
        Check(eval("q.item_remaining_use_duration('off_hand')") == 1, "active offhand");
        Check(eval("q.item_remaining_use_duration('bad')") == 0, "unknown slot");
        host.usedTicks = 30;
        Check(eval("q.item_remaining_use_duration(10)") == 0, "clamp exhausted item use");
    }

    // Direct comparison of both entity paths.
    for (int trial = 0; trial < 2000; trial++) {
        Entity e;
        entity::QueryContext c;
        Randomize(c, e, rng);
        for (const char* n : names) {
            Value slow, fast;
            const bool a = entity::EvalEntityQuery(c, n, {}, slow);
            const bool b = entity::EvalEntityQueryFast(c, molang::ResolveQuery(n), n, {}, fast);
            if (a != b || (a && !Same(slow, fast))) {
                std::fprintf(stderr, "mismatch for %s\n", n);
                Check(false, "fast entity query equals the string path");
                trial = 2000;
                break;
            }
        }
    }

    // Whole-expression equivalence through the evaluator.
    const char* exprs[] = {
        "math.sin(query.anim_time * 180) * 30 + query.modified_distance_moved",
        "query.is_moving ? math.cos(query.walk_distance * 38.17) * 80 * query.modified_move_speed : 0",
        "variable.x = query.ground_speed; return variable.x * 2 + query.head_y_rotation;",
        "query.is_on_ground && query.is_alive ? query.body_y_rotation : -query.head_x_rotation",
        "math.clamp(query.vertical_speed, -1, 1) + query.time_of_day + query.yaw_speed + query.frame_alpha",
        "query.life_time - query.delta_time + (query.is_first_person ? 1 : 0) + query.is_baby",
    };
    for (const char* text : exprs) {
        const auto expr = molang::Expr::Parse(text);
        Check(expr->Ok(), "expression parses");
        for (int trial = 0; trial < 500; trial++) {
            Entity e;
            SlowHost slow;
            FastHost fast;
            std::mt19937 a(static_cast<uint32_t>(trial)), b(static_cast<uint32_t>(trial));
            Randomize(slow, e, a);
            Entity e2 = e;
            Randomize(fast, e2, b);
            molang::Scope ss, fs;
            ss.host = &slow;
            fs.host = &fast;
            if (!Same(expr->Eval(ss), expr->Eval(fs)) || expr->Number(ss) != expr->Number(fs)) {
                std::fprintf(stderr, "expression mismatch: %s\n", text);
                Check(false, "fast host evaluates expressions identically");
                break;
            }
        }
    }

    // Timing (informational): typical walk-cycle expression.
    {
        const auto expr = molang::Expr::Parse(exprs[1]);
        Entity e;
        SlowHost slow;
        FastHost fast;
        std::mt19937 r(1);
        Randomize(slow, e, r);
        fast.e = slow.e;
        static_cast<entity::QueryContext&>(fast) = static_cast<entity::QueryContext&>(slow);
        molang::Scope ss, fs;
        ss.host = &slow;
        fs.host = &fast;
        double sink = 0;
        const auto time = [&](molang::Scope& s) {
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 200000; i++)
                sink += expr->Number(s);
            return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() /
                   200000;
        };
        const double slowNs = time(ss), fastNs = time(fs);
        std::printf("     walk-cycle expression: string path %.1f ns, code path %.1f ns (sink %g)\n", slowNs,
                    fastNs, sink > 0 ? 1.0 : 0.0);
    }
    if (failures)
        return 1;
    std::puts("molang_query_selftest: ok");
    return 0;
}
