#include "client/systems/attachable/Molang.hpp"
#include "util/StableOwnerCompaction.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>
using namespace perlin;
using namespace perlin::molang;
static size_t checks = 0;
static void Check(bool value) {
    ++checks;
    if (!value) {
        std::cerr << "FAILED check " << checks << '\n';
        std::exit(1);
    }
}
struct Owner {
    uint64_t id = 0;
    bool done = false;
    std::string data;
};
struct Particle {
    size_t emitter;
    uint64_t id;
};
int main() {
    std::mt19937 rng(213);
    auto expr = Expr::Parse("array.frames[v.index]");
    Scope old, shared;
    for (int round = 0; round < 1000; ++round) {
        auto table = std::make_shared<ArrayTable>();
        auto& frames = (*table)["array.frames"];
        for (unsigned i = 0, n = rng() % 32; i < n; ++i)
            frames.push_back(i % 2 ? Value::Str("geometry.long_model_name_" + std::to_string(i))
                                   : Value::Num(i));
        old.arrays.clear();
        for (const auto& [name, values] : *table)
            old.arrays[name] = values;
        shared.UseArrays(table);
        table.reset(); // scope must keep the definition alive
        for (int i = -5; i < 36; ++i) {
            old.variables["index"] = shared.variables["index"] = Value::Num(i);
            const auto a = expr->Eval(old), b = expr->Eval(shared);
            Check(a.n == b.n && a.s == b.s && a.isString == b.isString);
        }
    }
    std::weak_ptr<const ArrayTable> prior = shared.sharedArrays;
    Scope copied = shared;
    shared.UseArrays(nullptr);
    Check(!prior.expired());
    Check(!shared.FindArray("array.frames"));
    copied.UseArrays(nullptr);
    Check(prior.expired());
    for (auto text : {"0.5", "1+2*3", "-(3/4)", "1<2", "!0"}) {
        auto e = Expr::Parse(text);
        Check(e->Ok() && e->IsConstant());
        Scope a, b;
        b.variables["particle_age"] = Value::Num(99);
        Check(std::bit_cast<uint64_t>(e->Number(a)) == std::bit_cast<uint64_t>(e->Number(b)));
    }
    for (auto text :
         {"v.particle_age", "t.x", "q.life_time", "math.random(0,1)", "v.a=1;v.a", "array.frames[1]"}) {
        auto e = Expr::Parse(text);
        Check(e->Ok() && !e->IsConstant());
    }
    std::vector<Owner> owners;
    std::vector<Particle> particles;
    std::vector<size_t> remap;
    uint64_t next = 1;
    for (int round = 0; round < 20000; ++round) {
        for (unsigned n = rng() % 6; n > 0; --n) {
            const auto index = owners.size();
            owners.push_back({next++, false, "owner data"});
            for (unsigned k = rng() % 10; k > 0; --k)
                particles.push_back({index, owners.back().id});
        }
        for (auto& o : owners)
            o.done = (rng() % 5) == 0;
        std::erase_if(particles, [&](const Particle& p) {
            return owners[p.emitter].done;
        });
        auto expected = owners;
        std::erase_if(expected, [](const Owner& o) {
            return o.done;
        });
        const auto priorSize = owners.size(), priorCapacity = remap.capacity();
        CompactParticleOwners(owners, particles, remap, [](const Owner& o) {
            return o.done;
        });
        Check(owners.size() == expected.size());
        if (owners.size() == priorSize)
            Check(remap.capacity() == priorCapacity);
        for (size_t i = 0; i < owners.size(); ++i)
            Check(owners[i].id == expected[i].id && owners[i].data == expected[i].data);
        for (const auto& p : particles)
            Check(p.emitter < owners.size() && owners[p.emitter].id == p.id);
    }
    // Model the actual controller array-copy path with a representative large array.
    auto table = std::make_shared<ArrayTable>();
    for (int i = 0; i < 16; ++i)
        for (int j = 0; j < 24; ++j)
            (*table)["array." + std::to_string(i)].push_back(
                Value::Str("textures/entity/long_server_model_texture_" + std::to_string(j)));
    constexpr int repeats = 30000;
    auto t0 = std::chrono::steady_clock::now();
    size_t count = 0;
    for (int i = 0; i < repeats; ++i) {
        old.arrays.clear();
        for (const auto& [name, values] : *table)
            old.arrays[name] = values;
        count += old.FindArray("array.0")->size();
    }
    auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < repeats; ++i) {
        shared.UseArrays(table);
        count += shared.FindArray("array.0")->size();
    }
    auto t2 = std::chrono::steady_clock::now();
    Check(count == size_t(repeats) * 48);
    std::cout << "array copy / shared (ms): " << std::chrono::duration<double, std::milli>(t1 - t0).count()
              << " / " << std::chrono::duration<double, std::milli>(t2 - t1).count() << '\n';
    std::cout << "fps_v13_selftest passed " << checks << " checks\n";
}
