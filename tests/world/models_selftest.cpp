#include "client/systems/blocks/BlockModels.hpp"
#include "../support/TestData.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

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

class BlockModelsTest : public testing::Test {
protected:
    void SetUp() override {
        ASSERT_TRUE(m.Loaded() || m.Load(perlin::test::sourcePath("resources/data/blocks/block_models.bin")));
    }
    perlin::BlockModels m;
};

TEST_F(BlockModelsTest, HasEveryBlockAndItem) {
    EXPECT_GE(m.BlockCount(), 10000);
    ASSERT_GE(m.Textures().size(), 500);
    // Inventory meshes must be separate from placed-block states. A lone
    // fence post is not a valid Java fence inventory icon.
    EXPECT_GE(m.ItemModelCount(), 700) << "missing Java inventory models";
    for (const char* name :
         {"oak_fence", "oak_stairs", "oak_fence_gate", "mossy_cobblestone_wall", "spruce_planks"}) {
        const auto* model = m.FindItem(name);
        ASSERT_TRUE(model) << "missing Java inventory mesh for " << name;
        ASSERT_FALSE(model->groups.empty()) << "missing Java inventory mesh for " << name;
        size_t faces = 0;
        for (const auto& group : model->groups)
            for (const auto& choice : group)
                faces += m.Variant(choice.variant).size();
        ASSERT_GE(faces, 4) << "incomplete Java inventory mesh for " << name;
    }
}

TEST_F(BlockModelsTest, HeavyCoreIsHalfSize) {
    const auto* core = m.FindItem("heavy_core");
    EXPECT_EQ(core, m.Find(-1125181862)) << "heavy core item and block must share the half-size cuboid";
    EXPECT_TRUE(CheckModel(m, core, 6, {0.25f, 0, 0.25f}, {0.75f, 0.5f, 0.75f}));
    const auto& coreFaces = m.Variant(core->groups.front().front().variant);
    for (const auto& face : coreFaces) {
        const float u0 = face.dir == 0 ? 8.0f : 0.0f;
        const float v0 = face.dir > 1 ? 8.0f : 0.0f;
        if (m.Textures()[face.tex] != "textures/blocks/heavy_core" ||
            std::any_of(std::begin(face.uv), std::end(face.uv), [&](const auto& uv) {
                return (uv[0] != u0 && uv[0] != u0 + 8) || (uv[1] != v0 && uv[1] != v0 + 8);
            })) {
            std::puts("FAIL: heavy core face must use its native texture region");
            FAIL();
        }
    }
}

TEST_F(BlockModelsTest, BellsHaveBodyAndMount) {
    const auto* bell = m.FindItem("bell");
    EXPECT_EQ(bell, m.Find(-1475096837)) << "bell model must include the body and the appropriate mount";
    EXPECT_TRUE(CheckModel(m, bell, 30, {0, 0, 0.25f}, {1, 13.0f / 16, 0.75f}));
    EXPECT_TRUE(CheckModel(m, m.Find(3873952), 18, {0.25f, 0.25f, 0.25f}, {0.75f, 1, 0.75f}));
    EXPECT_TRUE(CheckModel(m, m.Find(622340948), 18, {0.25f, 0.25f, 0}, {0.75f, 15.0f / 16, 13.0f / 16}));
    EXPECT_TRUE(CheckModel(m, m.Find(1374847711), 18, {0.25f, 0.25f, 0}, {0.75f, 15.0f / 16, 1}));
}

TEST_F(BlockModelsTest, PillarsTurnTheirCaps) {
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
        ASSERT_TRUE(entry) << "missing " << test.name << " axis model";
        ASSERT_EQ(entry->groups.size(), 1) << "missing " << test.name;
        ASSERT_EQ(entry->groups.front().size(), 1) << "missing " << test.name;
        const auto& faces = m.Variant(entry->groups.front().front().variant);
        unsigned directions = 0;
        for (const auto& face : faces) {
            const bool cap = face.dir / 2 == test.capFace / 2;
            ASSERT_LE(face.dir, 5) << "wrong " << test.name << " face texture or culling";
            ASSERT_EQ(face.cull, face.dir);
            ASSERT_LT(face.tex, m.Textures().size());
            ASSERT_EQ(m.Textures()[face.tex],
                      std::string("textures/blocks/") + test.name + (cap ? "_top" : "_side"));
            directions |= 1u << face.dir;
        }
        ASSERT_EQ(faces.size(), 6) << "incomplete " << test.name << " model";
        ASSERT_EQ(directions, 0b111111) << "incomplete " << test.name;
    }
}

TEST_F(BlockModelsTest, EveryModelIsValid) {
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
                    ASSERT_FALSE(q.tex != 0xFFFF && q.tex >= m.Textures().size())
                        << "item " << name << " has invalid texture index";
                    for (const auto& v : q.pos)
                        for (const float coordinate : v) {
                            ASSERT_TRUE(std::isfinite(coordinate))
                                << "item " << name << " has invalid vertex";
                            ASSERT_GE(coordinate, -1.5f) << "item " << name;
                            ASSERT_LE(coordinate, 2.5f) << "item " << name;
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
                        for (float f : v) {
                            ASSERT_TRUE(std::isfinite(f)) << "bad vertex " << f;
                            ASSERT_GE(f, -1.5f) << "bad vertex";
                            ASSERT_LE(f, 2.5f);
                        }
                    ASSERT_LE(q.dir, 5) << "bad direction";
                    ASSERT_LE(q.shadeDir, 5);
                    ASSERT_LE(q.cull, 5);
                    ASSERT_FALSE(q.tex != 0xFFFF && q.tex >= m.Textures().size()) << "bad texture index";
                }
    }
}

TEST_F(BlockModelsTest, WholeBlocksShowTheirFrontWhereTheyLook) {
    struct FrontCase {
        int32_t hash;
        int face;
        const char* texture;
    };
    // The states of a pumpkin, a loom, a crafter, a bookshelf and two pillars, from block_states.json.
    const FrontCase cases[] = {
        {-446180516, 3, "pumpkin_face_off"},
        {795460305, 4, "pumpkin_face_off"},
        {1890932090, 2, "pumpkin_face_off"},
        {-1477635677, 5, "pumpkin_face_off"},
        {-535508085, 3, "pumpkin_face_on"},
        {-1834292192, 4, "pumpkin_face_on"},
        {909155985, 2, "pumpkin_face_on"},
        {107637426, 5, "pumpkin_face_on"},
        {-674110593, 3, "loom_front"},
        {-612635770, 4, "loom_front"},
        {-551160947, 2, "loom_front"},
        {-489686124, 5, "loom_front"},
        {-340046385, 0, "crafter_north"},
        {392290330, 0, "crafter_north"},
        {-1001166384, 0, "crafter_north"},
        {1018353841, 0, "crafter_north"},
        {-2127543620, 1, "crafter_north"},
        {-2020654617, 1, "crafter_north"},
        {-1470166787, 1, "crafter_north"},
        {-1359834706, 1, "crafter_north"},
        {-966802658, 4, "crafter_north"},
        {172699608, 5, "crafter_north"},
        {-1992078145, 2, "crafter_north"},
        {-133811595, 3, "crafter_north"},
        {-1833473142, 3, "chiseled_bookshelf_empty"},
        {-1894947965, 4, "chiseled_bookshelf_empty"},
        {-1710523496, 2, "chiseled_bookshelf_empty"},
        {-1771998319, 5, "chiseled_bookshelf_empty"},
        {279386582, 0, "bone_block_top"},
        {1334693153, 4, "bone_block_top"},
        {-775919989, 2, "bone_block_top"},
        {1025569707, 0, "huge_fungus/crimson_log_top"},
        {-29736864, 4, "huge_fungus/crimson_log_top"},
        {2080876278, 2, "huge_fungus/crimson_log_top"},
    };
    for (const auto& test : cases) {
        SCOPED_TRACE(test.hash);
        const auto* entry = m.Find(test.hash);
        ASSERT_TRUE(entry);
        bool front = false;
        for (const auto& group : entry->groups)
            for (const auto& q : m.Variant(group.front().variant)) {
                EXPECT_EQ(q.cull, q.dir);
                front |= q.dir == test.face &&
                         m.Textures()[q.tex] == std::string("textures/blocks/") + test.texture;
            }
        EXPECT_TRUE(front);
    }
}

TEST_F(BlockModelsTest, BookshelvesShowTheirBooks) {
    // Looks east and has books in the first and the third slot.
    const auto* shelf = m.Find(118965524);
    ASSERT_TRUE(shelf);
    std::vector<std::array<float, 2>> books;
    for (const auto& group : shelf->groups)
        for (const auto& q : m.Variant(group.front().variant))
            if (m.Textures()[q.tex] == "textures/blocks/chiseled_bookshelf_occupied") {
                EXPECT_EQ(q.dir, 5);
                books.push_back({q.pos[0][1], q.pos[0][2]});
            }
    // The top left corners, for somebody who looks at the front.
    EXPECT_EQ(books, (std::vector<std::array<float, 2>>{{1, 1}, {1, 5.0f / 16}}));
}
