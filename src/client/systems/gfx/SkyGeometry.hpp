#pragma once
#include <cstdint>
#include <vector>

namespace perlin {
    struct Frustum;

    struct PositionVertex {
        float x, y, z;
    };

    struct ColorVertex {
        float x, y, z;
        uint32_t abgr;
    };

    struct TextureVertex {
        float x, y, z;
        float u, v;
    };

    enum class CloudCameraPos { Above, Inside, Below };

    struct CloudTexture {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> solid;
    };

    struct CloudFrame {
        int cellX = 0;
        int cellZ = 0;
        float xInCell = 0.0f;
        float zInCell = 0.0f;
        float relativeBottomY = 0.0f;
        CloudCameraPos position = CloudCameraPos::Inside;
    };

    // The faces of one cloud cell, in mesh order. Every face is four vertices
    // and six indices, so face f uses vertices 4f..4f+3 and indices 6f..6f+5.
    struct CloudCell {
        int16_t x = 0, z = 0;
        uint32_t firstFace = 0, faceCount = 0;
    };

    struct CloudMesh {
        std::vector<TextureVertex> vertices;
        std::vector<uint32_t> indices;
        std::vector<CloudCell> cells;
    };

    // Frustum state of the 4x4-cell blocks of a cloud mesh: 0 no faces,
    // 1 possibly visible, 2 outside the frustum.
    struct CloudCullGrid {
        int minBlock = 0, side = 0;
        std::vector<uint8_t> state;
    };

    constexpr float kCloudCellSize = 12.0f;
    constexpr float kCloudCellHeight = 4.0f;
    constexpr int kCloudTicksPerCell = 400;

    std::vector<PositionVertex> BuildSkyDisc(float y);
    std::vector<ColorVertex> BuildSunriseFan();
    std::vector<PositionVertex> BuildStars();
    std::vector<TextureVertex> BuildSunQuad();
    std::vector<TextureVertex> BuildMoonQuads();
    std::vector<TextureVertex> BuildCustomSkyBox();
    std::vector<TextureVertex> BuildCustomSkyCube();
    std::vector<TextureVertex> BuildEndSkyBox();
    std::vector<uint16_t> FanIndices(int vertexCount);
    std::vector<uint16_t> QuadIndices(int quadCount);

    CloudFrame ComputeCloudFrame(double cameraX, double cameraY, double cameraZ, float bottomY,
                                 double gameTicks, const CloudTexture& texture);
    bool CloudMeshVisible(const Frustum& frustum, float offsetX, float offsetY, float offsetZ,
                          int rangeChunks);
    CloudMesh BuildCloudMesh(const CloudTexture& texture, const CloudFrame& frame, bool fancy,
                             int rangeChunks);
    // Classifies the mesh's blocks with padded bounds, so a block is outside only when none of its
    // faces can reach the clip volume. Returns the number of faces in possibly visible blocks.
    uint32_t CloudCullBlocks(const std::vector<CloudCell>& cells, const Frustum& frustum, float offsetX,
                             float offsetY, float offsetZ, CloudCullGrid& grid);
    // Appends the indices of the faces in possibly visible blocks, in mesh order. They are the
    // same values the full index buffer holds for those faces, so the drawn triangles and their
    // relative order (which blending depends on) are unchanged.
    void AppendVisibleCloudIndices(const std::vector<CloudCell>& cells, const CloudCullGrid& grid,
                                   std::vector<uint32_t>& out);

    // A run of consecutive faces, in mesh order.
    struct CloudFaceRange {
        uint32_t first = 0, count = 0;
        bool operator==(const CloudFaceRange&) const = default;
    };
    // Covers the faces of possibly visible blocks with at most maxRanges ascending runs. Runs are
    // joined across the smallest gaps first, so some hidden faces may be included, but every face of
    // a possibly visible block is, and in mesh order. Returns the number of faces covered.
    uint32_t VisibleCloudFaceRanges(const std::vector<CloudCell>& cells, const CloudCullGrid& grid,
                                    size_t maxRanges, std::vector<CloudFaceRange>& out);
}
