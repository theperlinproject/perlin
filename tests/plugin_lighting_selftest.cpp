#include "world/level/lighting/PluginLighting.hpp"
#include <cstdio>
#include <cstdlib>
using namespace perlin;
#define CHECK(...)                                                                                           \
    do {                                                                                                     \
        if (!(__VA_ARGS__)) {                                                                                \
            std::fprintf(stderr, "lighting failure at %d: %s\n", __LINE__, #__VA_ARGS__);                    \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (false)
int main() {
    PluginLighting lights;
    bool changed = false;
    auto expect = [&](int e, int o) {
        int em = 2, op = 15;
        lights.Apply("minecraft:stone", em, op);
        CHECK(em == e && op == o);
    };
    expect(2, 15);
    CHECK(lights.Replace("b", {{"stone", 12, 3}}, changed) && changed);
    expect(12, 3);
    CHECK(lights.Replace("a", {{"minecraft:stone", 0, -1}}, changed) && changed);
    expect(0, 3);
    CHECK(lights.Replace("a", {{"stone", 0, -1}}, changed) && !changed);
    CHECK(!lights.Replace("a", {{"stone", 16, -1}}, changed));
    expect(0, 3);
    CHECK(!lights.Replace("a", {{"stone", 1, -1}, {"minecraft:stone", 2, 0}}, changed));
    expect(0, 3);
    CHECK(!lights.Replace("a", {{"minecraft:air", 15, 0}}, changed));
    CHECK(!lights.Replace("a", {{"bad:thing:other", 1, 1}}, changed));
    CHECK(!lights.Replace("a", {{"stone", -1, -1}}, changed));
    CHECK(lights.SetFullbright("a", true));
    CHECK(!lights.SetFullbright("b", true));
    CHECK(lights.Fullbright() && lights.OwnFullbright("a") && lights.OwnFullbright("b"));
    CHECK(lights.Drop("a"));
    expect(12, 3);
    CHECK(lights.Fullbright());
    CHECK(!lights.OwnFullbright("a"));
    CHECK(lights.Drop("b"));
    expect(2, 15);
    CHECK(!lights.Fullbright());
    CHECK(!lights.Drop("b"));
    CHECK(lights.Rules("b").empty());
    std::vector<PluginLightRule> max;
    for (size_t i = 0; i < PluginLighting::MaxRules; i++)
        max.push_back({"test:block" + std::to_string(i), 15, -1});
    for (size_t i = 0; i < PluginLighting::MaxTotal / PluginLighting::MaxRules; i++)
        CHECK(lights.Replace(std::to_string(i), max, changed));
    CHECK(!lights.Replace("overflow", {{"stone", 15, -1}}, changed));
    CHECK(lights.Replace("0", {}, changed));
    CHECK(lights.Replace("overflow", {{"stone", 15, -1}}, changed));
    max.push_back({"test:extra", 1, 1});
    CHECK(!lights.Replace("0", max, changed));
    std::puts("plugin lighting ownership, precedence, validation and limits passed");
}
