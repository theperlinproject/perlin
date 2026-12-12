#include "client/systems/gfx/Tessellator.hpp"
#include "client/systems/renderer/chunk/ChunkMesher.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <algorithm>
#include <cstdio>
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

int main() {
    Level level;
    level.EnsureChunk(0, 0);
    auto& palette = BlockPalette::Instance();
    level.SetBlock(4, kBlockY, 4, palette.Intern(BlockPalette::HashState("minecraft:netherrack", {})));

    MeshReuse reuse;
    std::optional<TerrainLighting> previous;
    for (TerrainLighting lighting :
         {TerrainLighting::Java, TerrainLighting::BedrockNether, TerrainLighting::BedrockNether,
          TerrainLighting::Bedrock, TerrainLighting::Java}) {
        const bool nether = lighting == TerrainLighting::BedrockNether;
        const auto mesh = Build(level, reuse, lighting);
        if (!CheckHorizontalFace(*mesh, kBlockY + 1, nether ? 0.9f : 1.0f) ||
            !CheckHorizontalFace(*mesh, kBlockY, nether ? 0.9f : 0.5f)) {
            std::fprintf(stderr, "wrong horizontal face colours in lighting mode %d\n",
                         static_cast<int>(lighting));
            return 1;
        }
        if ((reuse.copied > 0) != (previous == lighting)) {
            std::fprintf(stderr, "lighting-mode switches must rebuild cached mesh sections\n");
            return 1;
        }
        previous = lighting;
    }
    return 0;
}
