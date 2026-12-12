#include "client/systems/blocks/BlockModels.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace {
    bool CheckModel(const perlin::BlockModels& models, const perlin::ModelEntry* entry, size_t faceCount,
                    const std::array<float, 3>& lo, const std::array<float, 3>& hi) {
        if (!entry || entry->groups.size() != 1 || entry->groups.front().size() != 1)
            return false;
        const auto& quads = models.Variant(entry->groups.front().front().variant);
        if (quads.size() != faceCount)
            return false;
        std::array<float, 3> min{1, 1, 1}, max{};
        for (const auto& q : quads) {
            if (q.cull != -1 || q.tex >= models.Textures().size())
                return false;
            for (const auto& pos : q.pos)
                for (size_t axis = 0; axis < 3; ++axis) {
                    min[axis] = std::min(min[axis], pos[axis]);
                    max[axis] = std::max(max[axis], pos[axis]);
                }
        }
        return min == lo && max == hi;
    }
}

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "resources/data/blocks/block_models.bin";
    perlin::BlockModels m;
    if (!m.Loaded() && !m.Load(path)) {
        std::printf("FAIL: cannot load %s\n", path);
        return 1;
    }
    if (m.BlockCount() < 10000 || m.Textures().size() < 500) {
        std::printf("FAIL: too few models (%zu blocks, %zu textures)\n", m.BlockCount(), m.Textures().size());
        return 1;
    }
    // Inventory meshes must be separate from placed-block states. A lone
    // fence post is not a valid Java fence inventory icon.
    if (m.ItemModelCount() < 700) {
        std::printf("FAIL: missing Java inventory models (%zu)\n", m.ItemModelCount());
        return 1;
    }
    for (const char* name :
         {"oak_fence", "oak_stairs", "oak_fence_gate", "mossy_cobblestone_wall", "spruce_planks"}) {
        const auto* model = m.FindItem(name);
        if (!model || model->groups.empty()) {
            std::printf("FAIL: missing Java inventory mesh for %s\n", name);
            return 1;
        }
        size_t faces = 0;
        for (const auto& group : model->groups)
            for (const auto& choice : group)
                faces += m.Variant(choice.variant).size();
        if (faces < 4) {
            std::printf("FAIL: incomplete Java inventory mesh for %s\n", name);
            return 1;
        }
    }
    const auto* core = m.FindItem("heavy_core");
    if (core != m.Find(-1125181862) || !CheckModel(m, core, 6, {0.25f, 0, 0.25f}, {0.75f, 0.5f, 0.75f})) {
        std::puts("FAIL: heavy core item and block must share the half-size cuboid");
        return 1;
    }
    const auto& coreFaces = m.Variant(core->groups.front().front().variant);
    for (const auto& face : coreFaces) {
        const float u0 = face.dir == 0 ? 8.0f : 0.0f;
        const float v0 = face.dir > 1 ? 8.0f : 0.0f;
        if (m.Textures()[face.tex] != "textures/blocks/heavy_core" ||
            std::any_of(std::begin(face.uv), std::end(face.uv), [&](const auto& uv) {
                return (uv[0] != u0 && uv[0] != u0 + 8) || (uv[1] != v0 && uv[1] != v0 + 8);
            })) {
            std::puts("FAIL: heavy core face must use its native texture region");
            return 1;
        }
    }
    const auto* bell = m.FindItem("bell");
    if (bell != m.Find(-1475096837) || !CheckModel(m, bell, 30, {0, 0, 0.25f}, {1, 13.0f / 16, 0.75f}) ||
        !CheckModel(m, m.Find(3873952), 18, {0.25f, 0.25f, 0.25f}, {0.75f, 1, 0.75f}) ||
        !CheckModel(m, m.Find(622340948), 18, {0.25f, 0.25f, 0}, {0.75f, 15.0f / 16, 13.0f / 16}) ||
        !CheckModel(m, m.Find(1374847711), 18, {0.25f, 0.25f, 0}, {0.75f, 15.0f / 16, 1})) {
        std::puts("FAIL: bell model must include the body and the appropriate mount");
        return 1;
    }

    struct PillarCase {
        const char* name;
        int32_t hash;
        unsigned capFace;
    };
    const PillarCase pillars[] = {
        {"basalt", 1581894931, 0},          {"basalt", 526588360, 4},
        {"basalt", -1657765794, 2},         {"polished_basalt", 2090385247, 0},
        {"polished_basalt", 1035078676, 4}, {"polished_basalt", -1149275478, 2},
    };
    for (const auto& test : pillars) {
        const auto* entry = m.Find(test.hash);
        if (!entry || entry->groups.size() != 1 || entry->groups.front().size() != 1) {
            std::printf("FAIL: missing %s axis model\n", test.name);
            return 1;
        }
        const auto& faces = m.Variant(entry->groups.front().front().variant);
        unsigned directions = 0;
        for (const auto& face : faces) {
            const bool cap = face.dir / 2 == test.capFace / 2;
            if (face.dir > 5 || face.cull != face.dir || face.tex >= m.Textures().size() ||
                m.Textures()[face.tex] !=
                    std::string("textures/blocks/") + test.name + (cap ? "_top" : "_side")) {
                std::printf("FAIL: wrong %s face texture or culling\n", test.name);
                return 1;
            }
            directions |= 1u << face.dir;
        }
        if (faces.size() != 6 || directions != 0b111111) {
            std::printf("FAIL: incomplete %s model\n", test.name);
            return 1;
        }
    }

    size_t quads = 0;
    // The previous random negative-hash scan could visit no entries at all.
    // Verify the actual inventory meshes, including their texture references.
    for (const char* name :
         {"oak_fence", "oak_stairs", "oak_fence_gate", "mossy_cobblestone_wall", "spruce_planks"}) {
        const auto* model = m.FindItem(name);
        for (const auto& group : model->groups)
            for (const auto& choice : group)
                for (const auto& q : m.Variant(choice.variant)) {
                    ++quads;
                    if (q.tex != 0xFFFF && q.tex >= m.Textures().size()) {
                        std::printf("FAIL: item %s has invalid texture index\n", name);
                        return 1;
                    }
                    for (const auto& v : q.pos)
                        for (const float coordinate : v)
                            if (!std::isfinite(coordinate) || coordinate < -1.5f || coordinate > 2.5f) {
                                std::printf("FAIL: item %s has invalid vertex\n", name);
                                return 1;
                            }
                }
    }
    for (int32_t h = -2147483647; h < 0; h += 9973) {
        const auto* e = m.Find(h);
        if (!e)
            continue;
        for (const auto& g : e->groups)
            for (const auto& c : g)
                for (const auto& q : m.Variant(c.variant)) {
                    quads++;
                    for (auto& v : q.pos)
                        for (float f : v)
                            if (!std::isfinite(f) || f < -1.5f || f > 2.5f) {
                                std::printf("FAIL: bad vertex %f\n", f);
                                return 1;
                            }
                    if (q.dir > 5 || q.shadeDir > 5 || q.cull > 5) {
                        std::printf("FAIL: bad direction\n");
                        return 1;
                    }
                    if (q.tex != 0xFFFF && q.tex >= m.Textures().size()) {
                        std::printf("FAIL: bad texture index\n");
                        return 1;
                    }
                }
    }
    std::printf("models_selftest ok (%zu sampled quads)\n", quads);
    return 0;
}
