// Built-in clouds draw only the faces of frustum-visible blocks. The compacted
// index list must hold exactly the original indices of the kept faces, in the
// original order, and every dropped face must lie entirely outside one clip plane.
#include "client/systems/gfx/Frustum.hpp"
#include "client/systems/gfx/SkyGeometry.hpp"

#include <gtest/gtest.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

using namespace perlin;

namespace {}

namespace {
    CloudTexture RandomClouds(std::mt19937& rng, int size, double coverage) {
        CloudTexture texture;
        texture.width = texture.height = size;
        texture.solid.resize(static_cast<size_t>(size) * size);
        std::bernoulli_distribution solid(coverage);
        for (auto& cell : texture.solid)
            cell = solid(rng) ? 1 : 0;
        return texture;
    }

    // True when all four corners of the face are outside the same clip plane,
    // so no part of either triangle can be rasterized.
    bool FaceOutsideClip(const glm::dmat4& vp, const CloudMesh& mesh, uint32_t face, double ox, double oy,
                         double oz) {
        glm::dvec4 clip[4];
        for (int i = 0; i < 4; i++) {
            const TextureVertex& v = mesh.vertices[face * 4 + static_cast<uint32_t>(i)];
            clip[i] = vp * glm::dvec4(v.x + ox, v.y + oy, v.z + oz, 1.0);
        }
        for (int plane = 0; plane < 6; plane++) {
            bool allOutside = true;
            for (const glm::dvec4& c : clip) {
                const double d = plane == 0   ? c.w + c.x
                                 : plane == 1 ? c.w - c.x
                                 : plane == 2 ? c.w + c.y
                                 : plane == 3 ? c.w - c.y
                                 : plane == 4 ? c.z
                                              : c.w - c.z;
                allOutside = allOutside && d < 0.0;
            }
            if (allOutside)
                return true;
        }
        return false;
    }
}

TEST(SkyGeometry, TheSkyAndWhatIsBelowItCoverEveryDirectionOnce) {
    const auto disc = BuildSkyDisc(16.0f);
    const auto below = BuildBelowSky(disc);
    ASSERT_EQ(below.size(), disc.size());
    for (size_t i = 1; i < disc.size(); ++i) {
        const PositionVertex& twin = below[below.size() - i];
        EXPECT_EQ(disc[i].x, twin.x);
        EXPECT_EQ(disc[i].y, twin.y);
        EXPECT_EQ(disc[i].z, twin.z);
    }
    const auto hits = [](const std::vector<PositionVertex>& fan, glm::dvec3 direction) {
        int count = 0;
        for (size_t i = 1; i + 1 < fan.size(); ++i) {
            const auto at = [&](size_t v) {
                return glm::dvec3(fan[v].x, fan[v].y, fan[v].z);
            };
            const glm::dvec3 a = at(0), b = at(i), c = at(i + 1);
            const double ab = glm::dot(glm::cross(a, b), direction),
                         bc = glm::dot(glm::cross(b, c), direction),
                         ca = glm::dot(glm::cross(c, a), direction);
            // In front of the camera, on a face that shows the same side in both fans.
            const bool outward = glm::dot(glm::cross(a, b), c) > 0.0;
            count += outward && ab > 0.0 && bc > 0.0 && ca > 0.0;
        }
        return count;
    };
    const auto facing = [&](glm::dvec3 direction) {
        return hits(disc, direction) + hits(below, direction);
    };
    const auto turned = [&](glm::dvec3 direction) {
        auto one = disc, other = below;
        std::reverse(one.begin() + 1, one.end());
        std::reverse(other.begin() + 1, other.end());
        return hits(one, direction) + hits(other, direction);
    };
    std::mt19937 rng(8);
    std::uniform_real_distribution<double> unit(-1.0, 1.0);
    const bool outward = facing({0.1, 0.9, 0.05}) == 1;
    for (int n = 0; n < 5000; ++n) {
        const glm::dvec3 direction(unit(rng), unit(rng) * (n % 2 ? 1.0 : 0.05), unit(rng));
        EXPECT_EQ(outward ? facing(direction) : turned(direction), 1);
        EXPECT_EQ(outward ? turned(direction) : facing(direction), 0);
    }
}

TEST(CloudCull, CloudStyles) {
    CloudTexture texture;
    texture.width = texture.height = 8;
    texture.solid.assign(64, 0);
    texture.bedrockSolid.assign(64, 0);
    texture.bedrockSolid[0] = 1;
    const auto java = ComputeCloudFrame(0, 64, 0, 192.33f, 400, texture);
    EXPECT_EQ(java.cellX, 1);
    EXPECT_EQ(java.zInCell, 3.96f);
    EXPECT_TRUE(BuildCloudMesh(texture, java, true, 2).vertices.empty());

    const auto below = ComputeCloudFrame(0, 64, 0, 192.33f, 0, texture, true);
    EXPECT_EQ(below.cellX, 0);
    EXPECT_EQ(below.cellZ, 0);
    EXPECT_EQ(below.zInCell, 0);
    const auto wrapped = ComputeCloudFrame(-0.5, 64, -16.5, 192.33f, 6400, texture, true);
    EXPECT_EQ(wrapped.cellX, 7);
    EXPECT_EQ(wrapped.cellZ, 6);
    EXPECT_EQ(wrapped.xInCell, 15.5f);
    EXPECT_EQ(wrapped.zInCell, 15.5f);
    const auto moved = ComputeCloudFrame(0, 64, 0, 192.33f, 800, texture, true);
    EXPECT_LT(std::abs(moved.cellX * 16.0f + moved.xInCell - 16.0f), 0.00001f);
    EXPECT_EQ(ComputeCloudFrame(0, 64, 0, 192.33f, 801, texture, true).cellX, 1);
    const auto isolated = BuildCloudMesh(texture, below, true, 2);
    EXPECT_EQ(isolated.vertices.size(), 20);
    if (isolated.vertices.size() == 20) {
        EXPECT_EQ(isolated.vertices[0].u, 191 / 255.0f);
        EXPECT_EQ(isolated.vertices[4].u, 1.0f);
        EXPECT_EQ(isolated.vertices[12].u, 235 / 255.0f);
        EXPECT_EQ(isolated.vertices[0].x, 16);
        EXPECT_EQ(isolated.vertices[1].z, 16);
        EXPECT_EQ(isolated.vertices[5].y, 4);
    }
    const auto above = ComputeCloudFrame(0, 193, 0, 192.33f, 0, texture, true);
    EXPECT_EQ(above.position, CloudCameraPos::Above);
    const auto flat = BuildCloudMesh(texture, above, false, 2);
    ASSERT_EQ(flat.vertices.size(), 4);
    EXPECT_EQ(flat.vertices.front().y, 4);
    texture.bedrockSolid[7] = 1;
    EXPECT_EQ(BuildCloudMesh(texture, below, true, 2).vertices.size(), 32);
}

TEST(CloudCull, TheFlatSideComesFirstInBigFaces) {
    std::mt19937 rng(77);
    CloudTexture texture = RandomClouds(rng, 64, 0.5);
    const auto area = [](const TextureVertex* face) {
        float west = face[0].x, east = west, north = face[0].z, south = north;
        for (int i = 1; i < 4; ++i) {
            west = std::min(west, face[i].x);
            east = std::max(east, face[i].x);
            north = std::min(north, face[i].z);
            south = std::max(south, face[i].z);
        }
        return (east - west) * (south - north);
    };
    for (const CloudCameraPos position : {CloudCameraPos::Above, CloudCameraPos::Below}) {
        CloudFrame frame;
        frame.cellX = 5;
        frame.cellZ = 9;
        frame.position = position;
        constexpr int radius = 16;
        const CloudMesh mesh = BuildCloudMesh(texture, frame, true, 12);
        int cells = 0;
        for (int z = -radius; z <= radius; ++z)
            for (int x = -radius; x <= radius; ++x)
                cells += x * x + z * z <= radius * radius &&
                         texture.solid[static_cast<size_t>((z + 9 + 64) % 64 * 64 + (x + 5 + 64) % 64)];
        const float whole = static_cast<float>(cells) * 144.0f;
        float covered = 0.0f;
        int flat = 0;
        for (size_t i = 0; i < mesh.vertices.size() && covered < whole; i += 4, ++flat) {
            const TextureVertex* face = &mesh.vertices[i];
            const float height = position == CloudCameraPos::Above ? 4.0f : 0.0f;
            for (int corner = 0; corner < 4; ++corner)
                ASSERT_EQ(face[corner].y, height);
            covered += area(face);
        }
        EXPECT_EQ(covered, whole);
        EXPECT_LT(flat, cells);

        texture.solid.assign(texture.solid.size(), 1);
        const CloudMesh full = BuildCloudMesh(texture, frame, false, 12);
        float biggest = 0.0f;
        for (size_t i = 0; i < full.vertices.size(); i += 4)
            biggest = std::max(biggest, area(&full.vertices[i]));
        EXPECT_EQ(biggest, 48.0f * 48.0f);
        texture = RandomClouds(rng, 64, 0.5);
    }
}

TEST(CloudCull, NeverHidesAVisibleFace) {
    std::mt19937 rng(1234);
    const CloudTexture texture = RandomClouds(rng, 256, 0.45);
    const CloudCameraPos positions[3] = {CloudCameraPos::Above, CloudCameraPos::Inside,
                                         CloudCameraPos::Below};
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    size_t culledSomething = 0, frames = 0;

    for (const auto [range, bedrock] :
         {std::pair{4, false}, {12, false}, {32, false}, {4, true}, {12, true}, {32, true}}) {
        for (bool fancy : {false, true}) {
            for (CloudCameraPos position : positions) {
                CloudFrame frame;
                frame.bedrock = bedrock;
                frame.cellX = 37;
                frame.cellZ = 201;
                frame.xInCell = 5.25f;
                frame.zInCell = 9.5f;
                frame.position = position;
                frame.relativeBottomY = position == CloudCameraPos::Above   ? -30.0f
                                        : position == CloudCameraPos::Below ? 60.0f
                                                                            : -2.0f;
                const CloudMesh mesh = BuildCloudMesh(texture, frame, fancy, range);

                // Cell ranges tile the mesh contiguously, in order.
                uint32_t next = 0;
                std::vector<uint32_t> blockFaces(mesh.blocks.size());

                for (const CloudCell& c : mesh.cells) {
                    EXPECT_EQ(c.firstFace, next);
                    EXPECT_GT(c.faceCount, 0);
                    next = c.firstFace + c.faceCount;
                    blockFaces.at(c.block) += c.faceCount;
                }
                for (size_t i = 0; i < blockFaces.size(); ++i)
                    EXPECT_EQ(mesh.blocks[i].faceCount, blockFaces[i]);

                EXPECT_EQ(static_cast<size_t>(next) * 4, mesh.vertices.size());
                ASSERT_EQ(mesh.indices.size(), mesh.vertices.size() / 4 * 6);

                const float offsetX = -frame.xInCell, offsetZ = -frame.zInCell;
                for (int view = 0; view < 24; view++) {
                    const float yaw = unit(rng) * 6.2831853f;
                    const float pitch = (unit(rng) - 0.5f) * 3.0f;
                    const glm::vec3 dir(std::cos(pitch) * std::sin(yaw), std::sin(pitch),
                                        std::cos(pitch) * std::cos(yaw));
                    const glm::vec3 up = std::abs(dir.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
                    const float fov = glm::radians(30.0f + unit(rng) * 80.0f);
                    const glm::mat4 vp = glm::perspectiveRH_ZO(fov, 16.0f / 9.0f, 0.05f, 1024.0f) *
                                         glm::lookAt(glm::vec3(0.0f), dir, up);
                    const Frustum frustum = Frustum::FromViewProjection(vp);
                    std::vector<uint8_t> visible;
                    const uint32_t kept = CloudCullBlocks(mesh.blocks, frustum, offsetX,
                                                          frame.relativeBottomY, offsetZ, visible, bedrock);
                    std::vector<uint32_t> indices;
                    AppendVisibleCloudIndices(mesh.cells, visible, indices);
                    ASSERT_EQ(indices.size(), static_cast<size_t>(kept) * 6);
                    frames++;

                    // The compacted list is the original list with whole faces removed.
                    size_t at = 0;
                    bool subsequence = true;
                    std::vector<uint8_t> keptFace(mesh.vertices.size() / 4, 0);
                    for (size_t i = 0; i < indices.size() && subsequence; i += 6) {
                        const uint32_t face = indices[i] / 4;
                        while (at < mesh.indices.size() && mesh.indices[at] / 4 != face)
                            at += 6;
                        subsequence = at < mesh.indices.size();
                        for (size_t k = 0; k < 6 && subsequence; k++)
                            subsequence = indices[i + k] == mesh.indices[at + k];
                        if (subsequence)
                            keptFace[face] = 1;
                        at += 6;
                    }
                    EXPECT_TRUE(subsequence);

                    const glm::dmat4 vpd(vp);

                    for (uint32_t face = 0; face < keptFace.size(); face++)
                        EXPECT_FALSE(!keptFace[face] && !FaceOutsideClip(vpd, mesh, face, offsetX,
                                                                         frame.relativeBottomY, offsetZ));

                    // Face ranges (Java pack path): ascending, disjoint, within the mesh, at most
                    // maxRanges, and covering every kept face. Unlimited ranges cover exactly them.
                    const uint32_t totalFaces = static_cast<uint32_t>(keptFace.size());
                    for (size_t maxRanges : {size_t{1}, size_t{3}, size_t{32}, size_t{1} << 20}) {
                        std::vector<CloudFaceRange> ranges;
                        const uint32_t covered =
                            VisibleCloudFaceRanges(mesh.cells, visible, maxRanges, ranges);
                        EXPECT_LE(ranges.size(), maxRanges);
                        bool ordered = true;
                        uint32_t sum = 0, end = 0;
                        std::vector<uint8_t> drawn(totalFaces, 0);
                        for (size_t r = 0; r < ranges.size(); r++) {
                            ordered = ordered && ranges[r].count > 0 && (r == 0 || ranges[r].first > end) &&
                                      ranges[r].first + ranges[r].count <= totalFaces;
                            if (!ordered)
                                break;
                            end = ranges[r].first + ranges[r].count;
                            sum += ranges[r].count;
                            for (uint32_t f = ranges[r].first; f < end; f++)
                                drawn[f] = 1;
                        }
                        EXPECT_TRUE(ordered);
                        EXPECT_EQ(covered, sum);
                        bool covers = ordered;
                        for (uint32_t f = 0; f < totalFaces && covers; f++)
                            covers = !keptFace[f] || drawn[f];
                        EXPECT_TRUE(covers);
                        if (maxRanges > ranges.size() + 1 || maxRanges == (size_t{1} << 20))
                            EXPECT_EQ(covered, kept);
                        EXPECT_TRUE(kept == 0 ? ranges.empty() : !ranges.empty());
                    }
                    if (kept * 6 < mesh.indices.size())
                        culledSomething++;
                }

                // Everything visible: the regenerated list is the original buffer.
                const std::vector<uint8_t> all(mesh.blocks.size(), 1);
                std::vector<uint32_t> full;
                AppendVisibleCloudIndices(mesh.cells, all, full);
                EXPECT_EQ(full, mesh.indices);
            }
        }
    }
    EXPECT_GT(culledSomething, frames / 2);
}

TEST(CloudCull, AKeptViewHoldsEveryVisibleBlock) {
    std::mt19937 rng(99);
    const CloudTexture texture = RandomClouds(rng, 128, 0.35);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    CloudFrame frame;
    frame.position = CloudCameraPos::Below;
    for (int range : {4, 32}) {
        const CloudMesh mesh = BuildCloudMesh(texture, frame, true, range);
        for (float speed : {0.002f, 0.02f, 0.2f}) {
            CloudView view;
            std::vector<uint8_t> kept, exact;
            int reused = 0;
            float yaw = 0.0f, x = 0.0f, y = 90.0f;
            for (int n = 0; n < 200; ++n) {
                yaw += speed;
                x = std::clamp(x + unit(rng) * speed * 20.0f, -12.0f, 0.0f);
                y += unit(rng) * speed * 20.0f;
                const glm::vec3 dir(std::sin(yaw), 0.3f, std::cos(yaw));
                const Frustum frustum = Frustum::FromViewProjection(
                    glm::perspectiveRH_ZO(1.2f, 16.0f / 9.0f, 0.05f, 2048.0f) *
                    glm::lookAt(glm::vec3(0.0f), dir, glm::vec3(0.0f, 1.0f, 0.0f)));
                reused += !UpdateCloudView(view, mesh.blocks, frustum, x, y, -3.0f, kept);
                CloudCullBlocks(mesh.blocks, frustum, x, y, -3.0f, exact);
                ASSERT_EQ(kept.size(), exact.size());
                uint32_t faces = 0;
                for (size_t i = 0; i < exact.size(); ++i) {
                    EXPECT_GE(kept[i], exact[i]);
                    faces += kept[i] ? mesh.blocks[i].faceCount : 0;
                }
                EXPECT_EQ(view.faceCount, faces);
            }
            if (speed == 0.002f)
                EXPECT_GT(reused, 150);
        }
    }
}

TEST(CloudCull, SameColorsGiveSameBytes) {
    CloudTexture texture;
    texture.width = texture.height = 8;
    texture.solid.assign(64, 0);
    texture.solid[0] = texture.solid[3] = 1;
    texture.bedrockSolid = texture.solid;
    std::vector<float> shades;
    for (bool bedrock : {false, true})
        for (bool fancy : {false, true})
            for (auto position : {CloudCameraPos::Above, CloudCameraPos::Inside, CloudCameraPos::Below}) {
                CloudFrame frame;
                frame.bedrock = bedrock;
                frame.position = position;
                for (const TextureVertex& vertex : BuildCloudMesh(texture, frame, fancy, 8).vertices)
                    shades.push_back(vertex.u);
            }

    std::mt19937 rng(5);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    int same = 0;
    for (int n = 0; n < 2000; ++n) {
        std::array<float, 4> a{unit(rng), unit(rng), unit(rng), 0.7f}, b = a;
        b[n % 4] += (unit(rng) - 0.5f) * 0.01f;
        if (!SameCloudColors(a, b))
            continue;
        ++same;
        for (float shade : shades)
            ASSERT_EQ(CloudColor(a, shade), CloudColor(b, shade));
    }
    EXPECT_GT(same, 100);
    EXPECT_LT(same, 1900);
    EXPECT_FALSE(SameCloudColors({1, 1, 1, 0.8f}, {1, 1, 1, 0.7f}));
}
