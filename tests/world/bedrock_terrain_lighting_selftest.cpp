#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/chunk/MeshDemandView.hpp"
#include "client/systems/renderer/chunk/mesh/BlockMesher.hpp"
#include "world/level/block/Blocks.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <optional>

using namespace perlin;

namespace {
    constexpr int kBlockY = 3;

    std::shared_ptr<Tessellator> Build(Level& level, MeshReuse& reuse, TerrainLighting lighting) {
        auto mesh = std::make_shared<Tessellator>();
        mesh->Begin();
        BuildChunkMesh(level, {0, 0}, *mesh, nullptr, nullptr, &reuse, lighting);
        mesh->End();
        reuse.mesh = mesh;
        return mesh;
    }

    bool CheckHorizontalFace(const Tessellator& mesh, int y, float dimming) {
        const uint32_t expected = PackColor(0.6f * dimming, 0.6f * dimming, 0.6f * dimming);
        const auto& vertices = mesh.Vertices();
        for (size_t quad = 0; quad + 3 < vertices.size(); quad += 4) {
            const auto first = vertices.begin() + quad;
            if (std::all_of(first, first + 4, [=](const Vertex& v) {
                    return v.y == y;
                }))
                return std::all_of(first, first + 4, [=](const Vertex& v) {
                    return v.rgba == expected;
                });
        }
        return false;
    }
}

TEST(BedrockTerrainLighting, MaterialOcclusion) {
    BlockAppearance appearance{};
    appearance.ambientOcclusionExponent = 2.0f;
    using mesh_detail::MaterialOcclusion;
    EXPECT_EQ(MaterialOcclusion(0.5f, &appearance, TerrainLighting::Java), 0.5f)
        << "wrong material or profile ambient occlusion override";
    EXPECT_EQ(MaterialOcclusion(0.5f, &appearance, TerrainLighting::Bedrock), 0.5f);
    EXPECT_EQ(MaterialOcclusion(0.5f, &appearance, TerrainLighting::BedrockStyle), 0.25f);
    EXPECT_EQ(MaterialOcclusion(0.5f, &appearance, TerrainLighting::BedrockStyleJavaLighting), 0.5f);
    EXPECT_EQ(MaterialOcclusion(0.5f, &appearance, TerrainLighting::BedrockStyle, 0.0f), 1.0f);
}

TEST(BedrockTerrainLighting, SwitchingTheModeRebuildsTheMesh) {
    Level level;
    level.EnsureChunk(0, 0);
    auto& palette = BlockRegistry::Instance();
    level.SetBlock(4, kBlockY, 4, palette.Intern("minecraft:netherrack"));

    MeshReuse reuse;
    std::optional<TerrainLighting> previous;
    for (TerrainLighting lighting :
         {TerrainLighting::Java, TerrainLighting::BedrockNether, TerrainLighting::BedrockNether,
          TerrainLighting::Bedrock, TerrainLighting::BedrockStyle, TerrainLighting::BedrockStyleNether,
          TerrainLighting::BedrockStyleJavaLighting, TerrainLighting::Java}) {
        const bool nether =
            lighting == TerrainLighting::BedrockNether || lighting == TerrainLighting::BedrockStyleNether;
        const auto mesh = Build(level, reuse, lighting);
        ASSERT_TRUE(CheckHorizontalFace(*mesh, kBlockY + 1, nether ? 0.9f : 1.0f))
            << "wrong horizontal face colours in lighting mode " << static_cast<int>(lighting);
        ASSERT_TRUE(CheckHorizontalFace(*mesh, kBlockY, nether ? 0.9f : 0.5f))
            << "wrong horizontal face colours in lighting mode " << static_cast<int>(lighting);
        ASSERT_EQ((reuse.copied > 0), (previous == lighting))
            << "lighting-mode switches must rebuild cached mesh sections";
        previous = lighting;
    }
}

TEST(ChunkMeshUpload, SnapshotIncludesLateBorderChangesInDemandOrder) {
    Level level;
    level.EnsureChunk(0, 0);
    level.EnsureChunk(1, -1);
    level.EnsureChunk(-1, 0);
    const auto block = BlockRegistry::Instance().Intern("minecraft:netherrack");
    level.SetBlock(4, kBlockY, 4, block);
    level.SetBlock(-1, kBlockY, 4, block);
    level.MarkBorderLight({{1, -1}, {-1, 0}});
    std::vector<DirtyChunk> dirty;
    ASSERT_TRUE(level.DrainDirty(dirty));
    MeshRequest wanted;
    for (int z = -1; z <= 1; ++z)
        for (int x = -1; x <= 1; ++x) {
            const auto entry = std::ranges::find(dirty, ChunkPos{x, z}, &DirtyChunk::pos);
            if (entry == dirty.end())
                wanted.Missing(0);
            else if (!x && !z)
                wanted.Include(entry->version + 1);
            else
                wanted.Neighbor(entry->borderVersion, entry->streaming, entry->firstSeen);
        }
    MeshUploadInfo upload;
    Tessellator mesh;
    mesh.Begin();
    BuildChunkMesh(level, {0, 0}, mesh, nullptr, nullptr, nullptr, TerrainLighting::BedrockStyle, &upload);
    mesh.End();
    EXPECT_EQ(upload.snapshotKey, wanted.key);
    EXPECT_FALSE(upload.unchanged);
    EXPECT_FALSE(mesh.Empty());
    level.RemoveChunk(0, 0);
    mesh.Begin();
    BuildChunkMesh(level, {0, 0}, mesh, nullptr, nullptr, nullptr, TerrainLighting::BedrockStyle, &upload);
    mesh.End();
    EXPECT_FALSE(upload.snapshotKey);
}

TEST(ChunkMeshUpload, ABorderNotificationOnlyReplacesChangedGeometry) {
    Level level;
    level.EnsureChunk(0, 0);
    level.EnsureChunk(1, 0);
    const auto block = BlockRegistry::Instance().Intern("minecraft:netherrack");
    level.SetBlock(15, kBlockY, 4, block);
    MeshReuse reuse;
    const auto resident = Build(level, reuse, TerrainLighting::BedrockStyle);
    ASSERT_FALSE(resident->Empty());

    MeshUploadInfo upload;
    Tessellator mesh;
    const auto rebuild = [&] {
        mesh.Begin();
        BuildChunkMesh(level, {0, 0}, mesh, nullptr, nullptr, &reuse, TerrainLighting::BedrockStyle, &upload);
        mesh.End();
    };
    level.MarkBorderLight({{1, 0}});
    rebuild();
    ASSERT_TRUE(upload.snapshotKey);
    const auto borderKey = upload.snapshotKey;
    EXPECT_TRUE(upload.unchanged);
    EXPECT_TRUE(mesh.Empty());
    EXPECT_EQ(reuse.mesh, resident);

    level.SetBlock(16, kBlockY, 4, block);
    rebuild();
    EXPECT_FALSE(upload.unchanged);
    EXPECT_NE(upload.snapshotKey, borderKey);
    EXPECT_FALSE(mesh.Empty());
}

TEST(ChunkMeshUpload, LeafCullingIsLocalToEachBuild) {
    auto& registry = BlockRegistry::Instance();
    const auto oak = registry.Intern("minecraft:oak_leaves");
    const auto birch = registry.Intern("minecraft:birch_leaves");
    const auto glass = registry.Intern("minecraft:glass");
    mesh_detail::ResetBlockMemo(nullptr);
    mesh_detail::BlockCache cache;
    cache.FillRaw({}, kBlockY - 1, kBlockY + 1, false);
    cache.cells[cache.Idx(4, kBlockY, 4)] = oak;
    ChunkLighting::Result lighting;
    lighting.yBase = cache.yBase;
    lighting.rows = cache.yRows;
    lighting.packed.assign(cache.cells.size(), ChunkLighting::Result::kSkyOnly);
    const auto vertices = [&](bool cull, uint16_t neighbour) {
        cache.cullInnerLeaves = cull;
        cache.cells[cache.Idx(5, kBlockY, 4)] = neighbour;
        Tessellator mesh;
        mesh.Begin();
        mesh_detail::BlockMesher mesher(mesh, cache, nullptr, nullptr, lighting, {0, 0},
                                        LightRegistry::Instance(), TerrainLighting::BedrockStyle);
        mesher.MeshCell(4, kBlockY, 4, 1);
        mesh.End();
        return mesh.Vertices().size();
    };
    EXPECT_EQ(vertices(false, oak), 24u);
    EXPECT_EQ(vertices(true, oak), 20u);
    EXPECT_EQ(vertices(true, birch), 20u);
    EXPECT_EQ(vertices(true, glass), 24u);
    EXPECT_EQ(vertices(false, birch), 24u);
}

TEST(ChunkMeshUpload, LeafOptionInvalidatesAnOtherwiseIdenticalSnapshot) {
    Level level;
    level.EnsureChunk(0, 0);
    level.SetBlock(4, kBlockY, 4, BlockRegistry::Instance().Intern("minecraft:oak_leaves"));
    MeshReuse reuse;
    const auto resident = Build(level, reuse, TerrainLighting::BedrockStyle);
    ASSERT_FALSE(resident->Empty());
    MeshUploadInfo upload;
    Tessellator mesh;
    mesh.Begin();
    BuildChunkMesh(level, {0, 0}, mesh, nullptr, nullptr, &reuse, TerrainLighting::BedrockStyle, &upload,
                   true);
    mesh.End();
    EXPECT_FALSE(upload.unchanged);
    EXPECT_FALSE(mesh.Empty());
}

TEST(ChunkMeshUpload, RestoringAnEmptyColumnRebuildsItsGeometry) {
    Level level;
    level.EnsureChunk(0, 0);
    const auto block = BlockRegistry::Instance().Intern("minecraft:netherrack");
    level.SetBlock(4, kBlockY, 4, block);
    MeshReuse reuse;
    ASSERT_FALSE(Build(level, reuse, TerrainLighting::BedrockStyle)->Empty());
    level.SetBlock(4, kBlockY, 4, 0);
    ASSERT_TRUE(Build(level, reuse, TerrainLighting::BedrockStyle)->Empty());
    level.SetBlock(4, kBlockY, 4, block);
    MeshUploadInfo upload;
    Tessellator mesh;
    mesh.Begin();
    BuildChunkMesh(level, {0, 0}, mesh, nullptr, nullptr, &reuse, TerrainLighting::BedrockStyle, &upload);
    mesh.End();
    EXPECT_FALSE(upload.unchanged);
    EXPECT_FALSE(mesh.Empty());
}

TEST(HangingVines, OnlyTheLastBlockIsTheTip) {
    constexpr auto none = VineFamily::None, weeping = VineFamily::Weeping, twisting = VineFamily::Twisting,
                   cave = VineFamily::Cave;
    EXPECT_TRUE(IsVineTip(weeping, weeping, none));
    EXPECT_FALSE(IsVineTip(weeping, none, weeping));
    EXPECT_TRUE(IsVineTip(twisting, none, twisting));
    EXPECT_FALSE(IsVineTip(twisting, twisting, none));
    EXPECT_TRUE(IsVineTip(cave, cave, weeping)) << "another kind of vine does not go on";
    EXPECT_FALSE(IsVineTip(none, weeping, weeping));
    EXPECT_EQ(VineFamilyOf("minecraft:cave_vines_body_with_berries"), cave);
    EXPECT_EQ(VineFamilyOf("minecraft:vine"), none);
}
