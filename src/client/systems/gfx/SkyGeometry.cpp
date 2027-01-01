#include "client/systems/gfx/SkyGeometry.hpp"
#include "client/systems/gfx/Frustum.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace perlin {
    namespace {
        constexpr float kPi = 3.14159265358979323846f;

        class SingleThreadedRandom {
        public:
            explicit SingleThreadedRandom(int64_t seed)
                : state((static_cast<uint64_t>(seed) ^ 0x5DEECE66DULL) & kMask) {}

            float NextFloat() {
                return static_cast<float>(Next(24)) * 5.9604645E-8f;
            }

            double NextDouble() {
                const int64_t upper = Next(26);
                const int64_t lower = Next(27);
                return static_cast<double>((upper << 27) + lower) * static_cast<double>(1.110223E-16f);
            }

        private:
            static constexpr uint64_t kMask = (1ULL << 48) - 1;

            int32_t Next(int bits) {
                state = (state * 0x5DEECE66DULL + 0xBULL) & kMask;
                return static_cast<int32_t>(static_cast<int64_t>(state) >> (48 - bits));
            }

            uint64_t state;
        };

        uint32_t PackWhite(float alpha) {
            const uint32_t a = static_cast<uint32_t>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
            return 0x00FFFFFFu | (a << 24);
        }

        int FloorMod(int a, int b) {
            const int m = a % b;
            return m < 0 ? m + b : m;
        }

        int FloorDiv(int a, int b) {
            const int q = a / b;
            return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
        }

        constexpr int kCloudCullBlockCells = 4;
        // The part of the cloud radius that the camera may drift before the blocks are chosen again.
        constexpr float kCloudViewMargin = 0.125f;
    }

    std::vector<PositionVertex> BuildSkyDisc(float y) {
        const float x = (y > 0.0f ? 1.0f : y < 0.0f ? -1.0f : 0.0f) * 512.0f;
        std::vector<PositionVertex> out;
        out.push_back({0.0f, y, 0.0f});
        for (int i = -180; i <= 180; i += 45) {
            const float angle = static_cast<float>(i) * (kPi / 180.0f);
            out.push_back({x * std::cos(angle), y, 512.0f * std::sin(angle)});
        }
        return out;
    }

    std::vector<PositionVertex> BuildBelowSky(const std::vector<PositionVertex>& disc) {
        std::vector<PositionVertex> out{{0.0f, -512.0f, 0.0f}};
        // The other way around, because this side is seen from above.
        out.insert(out.end(), disc.rbegin(), disc.rend() - 1);
        return out;
    }

    std::vector<ColorVertex> BuildSunriseFan() {
        std::vector<ColorVertex> out;
        out.push_back({0.0f, 100.0f, 0.0f, PackWhite(1.0f)});
        for (int i = 0; i <= 16; i++) {
            const float angle = static_cast<float>(i) * (kPi * 2.0f) / 16.0f;
            const float s = std::sin(angle);
            const float c = std::cos(angle);
            out.push_back({s * 120.0f, c * 120.0f, -c * 40.0f, PackWhite(0.0f)});
        }
        return out;
    }

    std::vector<PositionVertex> BuildStars() {
        std::vector<PositionVertex> out;
        SingleThreadedRandom random(10842);
        for (int i = 0; i < 1500; i++) {
            const float x = random.NextFloat() * 2.0f - 1.0f;
            const float y = random.NextFloat() * 2.0f - 1.0f;
            const float z = random.NextFloat() * 2.0f - 1.0f;
            const float size = 0.15f + random.NextFloat() * 0.1f;
            const float lengthSq = x * x + y * y + z * z;
            if (lengthSq <= 0.010000001f || lengthSq >= 1.0f)
                continue;

            const glm::vec3 center = glm::normalize(glm::vec3(x, y, z)) * 100.0f;
            const float zRot = static_cast<float>(random.NextDouble() * static_cast<double>(kPi) * 2.0);

            const glm::vec3 direction = glm::normalize(-center);
            const glm::vec3 up(0.0f, 1.0f, 0.0f);
            const glm::vec3 left = glm::normalize(glm::cross(up, direction));
            const glm::vec3 upward = glm::cross(direction, left);
            const float cs = std::cos(-zRot);
            const float sn = std::sin(-zRot);

            const auto corner = [&](float cx, float cy) {
                const float rx = cs * cx - sn * cy;
                const float ry = sn * cx + cs * cy;
                const glm::vec3 p = left * rx + upward * ry + center;
                return PositionVertex{p.x, p.y, p.z};
            };
            out.push_back(corner(size, -size));
            out.push_back(corner(size, size));
            out.push_back(corner(-size, size));
            out.push_back(corner(-size, -size));
        }
        return out;
    }

    std::vector<TextureVertex> BuildSunQuad() {
        return {{-1.0f, 0.0f, -1.0f, 0.0f, 0.0f},
                {1.0f, 0.0f, -1.0f, 1.0f, 0.0f},
                {1.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                {-1.0f, 0.0f, 1.0f, 0.0f, 1.0f}};
    }

    std::vector<TextureVertex> BuildMoonQuads() {
        std::vector<TextureVertex> out;
        for (int phase = 0; phase < 8; phase++) {
            const float u0 = static_cast<float>(phase % 4) / 4.0f;
            const float v0 = static_cast<float>(phase / 4) / 2.0f;
            const float u1 = u0 + 0.25f;
            const float v1 = v0 + 0.5f;
            out.push_back({-1.0f, 0.0f, -1.0f, u1, v1});
            out.push_back({1.0f, 0.0f, -1.0f, u0, v1});
            out.push_back({1.0f, 0.0f, 1.0f, u0, v0});
            out.push_back({-1.0f, 0.0f, 1.0f, u1, v0});
        }
        return out;
    }

    std::vector<uint16_t> FanIndices(int vertexCount) {
        std::vector<uint16_t> out;
        for (int i = 1; i + 1 < vertexCount; i++) {
            out.push_back(0);
            out.push_back(static_cast<uint16_t>(i));
            out.push_back(static_cast<uint16_t>(i + 1));
        }
        return out;
    }

    std::vector<TextureVertex> BuildCustomSkyBox() {
        const auto rx = [](float deg) {
            return glm::rotate(glm::mat4(1.0f), glm::radians(deg), glm::vec3(1, 0, 0));
        };
        const auto rz = [](float deg) {
            return glm::rotate(glm::mat4(1.0f), glm::radians(deg), glm::vec3(0, 0, 1));
        };
        const glm::mat4 base = rx(90.0f) * rz(-90.0f);
        glm::mat4 sides[6];
        sides[4] = base;
        sides[1] = base * rx(90.0f);
        sides[0] = base * rx(-90.0f);
        sides[5] = base * rz(90.0f);
        sides[2] = sides[5] * rz(90.0f);
        sides[3] = sides[2] * rz(90.0f);
        std::vector<TextureVertex> out;
        for (int side = 0; side < 6; side++) {
            const float tx = static_cast<float>(side % 3) / 3.0f, ty = static_cast<float>(side / 3) / 2.0f;
            const glm::vec3 corners[4] = {
                {-100, -100, -100}, {-100, -100, 100}, {100, -100, 100}, {100, -100, -100}};
            const glm::vec2 uvs[4] = {
                {tx, ty}, {tx, ty + 0.5f}, {tx + 1.0f / 3.0f, ty + 0.5f}, {tx + 1.0f / 3.0f, ty}};
            for (int i = 0; i < 4; i++) {
                const glm::vec3 p = glm::vec3(sides[side] * glm::vec4(corners[i], 1.0f));
                out.push_back({p.x, p.y, p.z, uvs[i].x, uvs[i].y});
            }
        }
        return out;
    }

    std::vector<TextureVertex> BuildCustomSkyCube() {
        struct Face {
            glm::vec3 centre, right, up;
        };
        static const Face kFaces[6] = {
            {{0, 0, -1}, {1, 0, 0}, {0, 1, 0}}, {{1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
            {{0, 0, 1}, {-1, 0, 0}, {0, 1, 0}}, {{-1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
            {{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},  {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}}};
        std::vector<TextureVertex> out;
        for (const Face& f : kFaces) {
            const glm::vec3 c = f.centre * 100.0f, r = f.right * 100.0f, u = f.up * 100.0f;
            const glm::vec3 p[4] = {c - r + u, c + r + u, c + r - u, c - r - u};
            const glm::vec2 uv[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            for (int i = 0; i < 4; i++)
                out.push_back({p[i].x, p[i].y, p[i].z, uv[i].x, uv[i].y});
        }
        return out;
    }

    std::vector<TextureVertex> BuildEndSkyBox() {
        const auto rot = [](float deg, glm::vec3 axis) {
            return glm::rotate(glm::mat4(1.0f), glm::radians(deg), axis);
        };
        const glm::mat4 faces[6] = {glm::mat4(1.0f),        rot(90.0f, {1, 0, 0}), rot(-90.0f, {1, 0, 0}),
                                    rot(180.0f, {1, 0, 0}), rot(90.0f, {0, 0, 1}), rot(-90.0f, {0, 0, 1})};
        const glm::vec3 corners[4] = {
            {-100, -100, -100}, {-100, -100, 100}, {100, -100, 100}, {100, -100, -100}};
        const glm::vec2 uvs[4] = {{0, 0}, {0, 16}, {16, 16}, {16, 0}};
        std::vector<TextureVertex> out;
        for (const glm::mat4& face : faces)
            for (int i = 0; i < 4; i++) {
                const glm::vec3 p = glm::vec3(face * glm::vec4(corners[i], 1.0f));
                out.push_back({p.x, p.y, p.z, uvs[i].x, uvs[i].y});
            }
        return out;
    }

    std::vector<uint16_t> QuadIndices(int quadCount) {
        std::vector<uint16_t> out;
        out.reserve(static_cast<size_t>(quadCount) * 6);
        for (int i = 0; i < quadCount; i++) {
            const uint16_t b = static_cast<uint16_t>(i * 4);
            for (uint16_t k : {0, 1, 2, 2, 3, 0})
                out.push_back(static_cast<uint16_t>(b + k));
        }
        return out;
    }

    float BedrockCloudDrift(double gameTicks, int width) {
        // One 16-block texel every 800 ticks. Wrap before converting to float.
        return (static_cast<float>(std::fmod(gameTicks, width * 800.0)) / 1.5f) * 0.03f;
    }

    CloudFrame ComputeCloudFrame(double cameraX, double cameraY, double cameraZ, float bottomY,
                                 double gameTicks, const CloudTexture& texture, bool bedrock) {
        CloudFrame frame;
        if (texture.width <= 0 || texture.height <= 0)
            return frame;

        frame.bedrock = bedrock;
        if (bedrock) {
            // The Bedrock mesh is anchored to the chunk containing the drifting camera.
            const float size = CloudCellSize(true);
            const double x = cameraX + BedrockCloudDrift(gameTicks, texture.width);
            const auto locate = [size](double pos, int extent, int& cell, float& fraction) {
                const double index = std::floor(pos / size);
                cell = FloorMod(static_cast<int>(std::fmod(index, extent)), extent);
                fraction = static_cast<float>(pos - index * size);
            };
            locate(x, texture.width, frame.cellX, frame.xInCell);
            locate(cameraZ, texture.height, frame.cellZ, frame.zInCell);
            frame.relativeBottomY = static_cast<float>(bottomY - cameraY);
            frame.position =
                cameraY >= std::floor(bottomY) + 1.0 ? CloudCameraPos::Above : CloudCameraPos::Below;
            return frame;
        }

        const float relativeBottom = static_cast<float>(bottomY - cameraY);
        const float relativeTop = relativeBottom + kCloudCellHeight;
        if (relativeTop < 0.0f)
            frame.position = CloudCameraPos::Above;
        else if (relativeBottom > 0.0f)
            frame.position = CloudCameraPos::Below;
        else
            frame.position = CloudCameraPos::Inside;
        frame.relativeBottomY = relativeBottom;

        const double whole = std::floor(gameTicks);
        const float partial = static_cast<float>(gameTicks - whole);
        const int64_t period = static_cast<int64_t>(texture.width) * kCloudTicksPerCell;
        const float cloudOffset = static_cast<float>(static_cast<int64_t>(whole) % period) + partial;

        double cloudX = cameraX + static_cast<double>(cloudOffset * 0.030000001f);
        double cloudZ = cameraZ + static_cast<double>(3.96f);
        const double widthBlocks = texture.width * 12.0;
        const double heightBlocks = texture.height * 12.0;
        cloudX -= std::floor(cloudX / widthBlocks) * widthBlocks;
        cloudZ -= std::floor(cloudZ / heightBlocks) * heightBlocks;
        frame.cellX = static_cast<int>(std::floor(cloudX / 12.0));
        frame.cellZ = static_cast<int>(std::floor(cloudZ / 12.0));
        frame.xInCell = static_cast<float>(cloudX - static_cast<double>(frame.cellX * 12.0f));
        frame.zInCell = static_cast<float>(cloudZ - static_cast<double>(frame.cellZ * 12.0f));
        return frame;
    }

    namespace {
        constexpr int kPackedX = 0xF03CC3;
        constexpr int kPackedY = 0x6666F0;
        constexpr int kPackedZ = 0xC3F066;
        constexpr float kFaceShade[6] = {0.7f, 1.0f, 0.8f, 0.8f, 0.9f, 0.9f};
        enum Direction { Down, Up, North, South, West, East };

        // Bedrock clamps 0.75 + 0.275 * (1 + ny) + 0.1 * (nz² - nx²)
        // and truncates to an eight-bit channel before drawing.
        constexpr float kBedrockShade[6] = {191 / 255.0f, 1.0f, 1.0f, 1.0f, 235 / 255.0f, 235 / 255.0f};

        int CloudRadiusCells(int rangeChunks) {
            return static_cast<int>(std::ceil(static_cast<float>(rangeChunks * 16) / kCloudCellSize));
        }

        void AddCloudFace(CloudMesh& mesh, float x, float z, float width, float depth, Direction direction,
                          bool inside, float shade) {
            const float xs[2] = {x, width + x}, ys[2] = {0.0f, kCloudCellHeight}, zs[2] = {z, depth + z};
            const size_t first = mesh.vertices.size();
            mesh.vertices.resize(first + 4);
            TextureVertex* face = &mesh.vertices[first];
            for (int q = 0; q < 4; q++) {
                const int index = direction * 4 + (inside ? 3 - q : q);
                face[q] = {xs[(kPackedX >> index) & 1], ys[(kPackedY >> index) & 1],
                           zs[(kPackedZ >> index) & 1], shade, 0.0f};
            }
        }

        void AppendCloudIndices(CloudMesh& mesh) {
            const auto faces = static_cast<uint32_t>(mesh.vertices.size() / 4);
            mesh.indices.resize(size_t{faces} * 6);
            uint32_t* out = mesh.indices.data();
            for (uint32_t base = 0; base < faces * 4; base += 4)
                for (uint32_t k : {0u, 1u, 2u, 2u, 3u, 0u})
                    *out++ = base + k;
        }

        // The texture column of every cell from one before to one after the drawn ones.
        std::vector<int> WrappedCells(int cell, int extent, int size) {
            std::vector<int> out(static_cast<size_t>(extent) * 2 + 3);
            for (int i = 0; i < static_cast<int>(out.size()); i++)
                out[i] = FloorMod(cell + i - extent - 1, size);
            return out;
        }
    }

    bool CloudMeshVisible(const Frustum& frustum, float offsetX, float offsetY, float offsetZ,
                          int rangeChunks, bool bedrock) {
        const float size = CloudCellSize(bedrock);
        const float radius = static_cast<float>(bedrock ? rangeChunks : CloudRadiusCells(rangeChunks)) * size;
        return frustum.Visible(offsetX - radius, offsetY, offsetZ - radius, offsetX + radius + size,
                               offsetY + kCloudCellHeight, offsetZ + radius + size);
    }

    uint32_t CloudColor(const std::array<float, 4>& color, float shade) {
        const auto byte = [](float v) {
            return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
        };
        return byte(color[0] * shade) | (byte(color[1] * shade) << 8) | (byte(color[2] * shade) << 16) |
               (byte(color[3]) << 24);
    }

    bool SameCloudColors(const std::array<float, 4>& a, const std::array<float, 4>& b) {
        const auto same = [&](float shade) {
            return CloudColor(a, shade) == CloudColor(b, shade);
        };
        return a == b || (std::ranges::all_of(kFaceShade, same) && std::ranges::all_of(kBedrockShade, same));
    }

    CloudMesh BuildCloudMesh(const CloudTexture& texture, const CloudFrame& frame, bool fancy,
                             int rangeChunks) {
        CloudMesh mesh;
        if (texture.width <= 0 || texture.height <= 0 ||
            texture.solid.size() < static_cast<size_t>(texture.width) * texture.height)
            return mesh;

        const auto& mask = frame.bedrock && texture.bedrockSolid.size() == texture.solid.size()
                               ? texture.bedrockSolid
                               : texture.solid;
        const int radiusCells = CloudRadiusCells(rangeChunks);
        const int extent = frame.bedrock ? rangeChunks : radiusCells;
        const int minBlock = FloorDiv(-extent, kCloudCullBlockCells);
        const size_t side = static_cast<size_t>(FloorDiv(extent, kCloudCullBlockCells) - minBlock + 1);
        constexpr uint32_t noBlock = ~0u;
        std::vector<uint32_t> blockAt(side * side, noBlock);
        const std::vector<int> columns = WrappedCells(frame.cellX, extent, texture.width);
        const std::vector<int> rows = WrappedCells(frame.cellZ, extent, texture.height);
        const float size = CloudCellSize(frame.bedrock);

        const auto solid = [&](int rx, int rz) {
            return mask[static_cast<size_t>(columns[rx + extent + 1]) +
                        static_cast<size_t>(rows[rz + extent + 1]) * texture.width] != 0;
        };
        // From above or below, the flat side of the clouds hides every wall behind it and never itself.
        // It goes first, in faces as big as the blocks that are culled together.
        const bool flatSideFirst = !frame.bedrock && (!fancy || frame.position != CloudCameraPos::Inside);
        const auto buildCell = [&](int rx, int rz) {
            if (!solid(rx, rz))
                return;
            const float x = static_cast<float>(rx) * size, z = static_cast<float>(rz) * size;
            const auto face = [&](Direction direction, bool inside = false) {
                AddCloudFace(mesh, x, z, size, size, direction, inside,
                             frame.bedrock ? kBedrockShade[direction]
                             : fancy       ? kFaceShade[direction]
                                           : 1.0f);
            };
            if (frame.bedrock) {
                const bool above = frame.position == CloudCameraPos::Above;
                face(above ? Up : Down);
                if (!fancy)
                    return;
                // Keep all exposed walls, including those facing away from the current camera.
                // The GPU culls back faces while the mesh follows the camera across a cell.
                if (!solid(rx, rz - 1))
                    face(North);
                if (!solid(rx, rz + 1))
                    face(South);
                if (!solid(rx - 1, rz))
                    face(West);
                if (!solid(rx + 1, rz))
                    face(East);
                return;
            }
            if (!fancy)
                return;
            if (!flatSideFirst) {
                face(Up);
                face(Down);
            }
            if (rz > 0 && !solid(rx, rz - 1))
                face(North);
            if (rz < 0 && !solid(rx, rz + 1))
                face(South);
            if (rx > 0 && !solid(rx - 1, rz))
                face(West);
            if (rx < 0 && !solid(rx + 1, rz))
                face(East);
            if (std::abs(rx) <= 1 && std::abs(rz) <= 1)
                for (int d = 0; d < 6; d++)
                    face(static_cast<Direction>(d), true);
        };
        const auto recordFaces = [&](int bx, int bz, uint32_t before) {
            const auto after = static_cast<uint32_t>(mesh.vertices.size() / 4);
            if (after == before)
                return;
            uint32_t& block =
                blockAt[static_cast<size_t>(bz - minBlock) * side + static_cast<size_t>(bx - minBlock)];
            if (block == noBlock) {
                block = static_cast<uint32_t>(mesh.blocks.size());
                mesh.blocks.push_back({static_cast<int16_t>(bx), static_cast<int16_t>(bz), 0});
            }
            mesh.blocks[block].faceCount += after - before;
            mesh.cells.push_back({before, after - before, block});
        };
        const auto tryBuild = [&](int rx, int rz) {
            const auto before = static_cast<uint32_t>(mesh.vertices.size() / 4);
            buildCell(rx, rz);
            recordFaces(FloorDiv(rx, kCloudCullBlockCells), FloorDiv(rz, kCloudCullBlockCells), before);
        };

        if (frame.bedrock) {
            for (int z = -rangeChunks; z < rangeChunks; ++z)
                for (int x = -rangeChunks; x < rangeChunks; ++x)
                    tryBuild(x, z);
            AppendCloudIndices(mesh);
            return mesh;
        }

        const auto inRange = [&](int rx, int rz) {
            return rx * rx + rz * rz <= radiusCells * radiusCells;
        };
        const auto buildFlatSide = [&](int bx, int bz) {
            constexpr int cells = kCloudCullBlockCells;
            const int firstX = bx * cells, firstZ = bz * cells;
            bool open[cells][cells] = {};
            for (int z = 0; z < cells; z++)
                for (int x = 0; x < cells; x++)
                    open[z][x] = inRange(firstX + x, firstZ + z) && solid(firstX + x, firstZ + z);
            const Direction direction = fancy && frame.position == CloudCameraPos::Above ? Up : Down;
            for (int z = 0; z < cells; z++)
                for (int x = 0; x < cells; x++) {
                    if (!open[z][x])
                        continue;
                    int wide = 1, deep = 1;
                    while (x + wide < cells && open[z][x + wide])
                        wide++;
                    while (z + deep < cells &&
                           std::count(open[z + deep] + x, open[z + deep] + x + wide, true) == wide)
                        deep++;
                    for (int row = z; row < z + deep; row++)
                        std::fill_n(open[row] + x, wide, false);
                    AddCloudFace(mesh, static_cast<float>(firstX + x) * size,
                                 static_cast<float>(firstZ + z) * size, static_cast<float>(wide) * size,
                                 static_cast<float>(deep) * size, direction, false,
                                 fancy ? kFaceShade[direction] : 1.0f);
                }
        };
        if (flatSideFirst) {
            const int lastBlock = FloorDiv(extent, kCloudCullBlockCells);
            for (int bz = minBlock; bz <= lastBlock; bz++)
                for (int bx = minBlock; bx <= lastBlock; bx++) {
                    const auto before = static_cast<uint32_t>(mesh.vertices.size() / 4);
                    buildFlatSide(bx, bz);
                    recordFaces(bx, bz, before);
                }
        }
        for (int ring = 0; ring <= 2 * radiusCells; ring++)
            for (int rx = -ring; rx <= ring; rx++) {
                const int rz = ring - std::abs(rx);
                if (rz < 0 || rz > radiusCells || !inRange(rx, rz))
                    continue;
                if (rz != 0)
                    tryBuild(rx, -rz);
                tryBuild(rx, rz);
            }
        AppendCloudIndices(mesh);
        return mesh;
    }

    uint32_t CloudCullBlocks(const std::vector<CloudBlock>& blocks, const Frustum& frustum, float offsetX,
                             float offsetY, float offsetZ, std::vector<uint8_t>& visible, bool bedrock) {
        // One block unit of padding: a rounding error in the plane test can never
        // discard a face that reaches the clip volume.
        constexpr float kPad = 1.0f;
        const float kBlockSize = static_cast<float>(kCloudCullBlockCells) * CloudCellSize(bedrock);
        visible.resize(blocks.size());
        uint32_t kept = 0;
        for (size_t i = 0; i < blocks.size(); ++i) {
            const float x0 = static_cast<float>(blocks[i].x) * kBlockSize + offsetX;
            const float z0 = static_cast<float>(blocks[i].z) * kBlockSize + offsetZ;
            visible[i] = frustum.Visible(x0 - kPad, offsetY - kPad, z0 - kPad, x0 + kBlockSize + kPad,
                                         offsetY + kCloudCellHeight + kPad, z0 + kBlockSize + kPad);
            if (visible[i])
                kept += blocks[i].faceCount;
        }
        return kept;
    }

    bool UpdateCloudView(CloudView& view, const std::vector<CloudBlock>& blocks, const Frustum& frustum,
                         float offsetX, float offsetY, float offsetZ, std::vector<uint8_t>& visible,
                         bool bedrock) {
        const auto covers = [&] {
            // Leaves one block unit for rounding errors.
            const float allowed = view.reach * kCloudViewMargin - 1.0f;
            for (int i = 0; i < 6; ++i) {
                const float* was = view.planes[i];
                const float* now = frustum.planes[i];
                const float shift =
                    (now[0] * offsetX + now[1] * offsetY + now[2] * offsetZ + now[3]) -
                    (was[0] * view.offset[0] + was[1] * view.offset[1] + was[2] * view.offset[2] + was[3]);
                const float turn =
                    std::abs(now[0] - was[0]) + std::abs(now[1] - was[1]) + std::abs(now[2] - was[2]);
                if (!(std::abs(shift) + turn * view.reach <= allowed))
                    return false;
            }
            return true;
        };
        if (view.valid && covers())
            return false;

        int cells = 0;
        for (const CloudBlock& block : blocks)
            cells = std::max(
                {cells, std::abs(block.x), std::abs(block.x + 1), std::abs(block.z), std::abs(block.z + 1)});
        view.reach = static_cast<float>(cells * kCloudCullBlockCells) * CloudCellSize(bedrock);
        std::copy_n(&frustum.planes[0][0], 24, &view.planes[0][0]);
        view.offset[0] = offsetX;
        view.offset[1] = offsetY;
        view.offset[2] = offsetZ;
        Frustum wider = frustum;
        for (auto& plane : wider.planes)
            plane[3] += view.reach * kCloudViewMargin;
        wider.Refresh();
        view.faceCount = CloudCullBlocks(blocks, wider, offsetX, offsetY, offsetZ, visible, bedrock);
        view.valid = true;
        return true;
    }

    uint32_t VisibleCloudFaceRanges(const std::vector<CloudCell>& cells, const std::vector<uint8_t>& visible,
                                    size_t maxRanges, std::vector<CloudFaceRange>& out) {
        out.clear();
        for (const CloudCell& c : cells) {
            if (!c.faceCount || !visible[c.block])
                continue;
            if (!out.empty() && out.back().first + out.back().count == c.firstFace)
                out.back().count += c.faceCount;
            else
                out.push_back({c.firstFace, c.faceCount});
        }
        maxRanges = std::max<size_t>(1, maxRanges);
        if (out.size() > maxRanges) {
            // Join the (size - maxRanges) smallest gaps; ties go to the earlier gap.
            std::vector<uint32_t> order(out.size() - 1);
            for (uint32_t i = 0; i < order.size(); ++i)
                order[i] = i;
            const auto gap = [&](uint32_t i) {
                return out[i + 1].first - (out[i].first + out[i].count);
            };
            const size_t joins = out.size() - maxRanges;
            std::nth_element(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(joins - 1),
                             order.end(), [&](uint32_t a, uint32_t b) {
                                 return gap(a) != gap(b) ? gap(a) < gap(b) : a < b;
                             });
            std::vector<uint8_t> join(order.size(), 0);
            for (size_t i = 0; i < joins; ++i)
                join[order[i]] = 1;
            size_t kept = 0;
            for (size_t i = 1; i < out.size(); ++i) {
                if (join[i - 1])
                    out[kept].count = out[i].first + out[i].count - out[kept].first;
                else
                    out[++kept] = out[i];
            }
            out.resize(kept + 1);
        }
        uint32_t covered = 0;
        for (const CloudFaceRange& r : out)
            covered += r.count;
        return covered;
    }

    void AppendVisibleCloudIndices(const std::vector<CloudCell>& cells, const std::vector<uint8_t>& visible,
                                   std::vector<uint32_t>& out) {
        size_t at = out.size(), faces = 0;
        for (const CloudCell& c : cells)
            faces += visible[c.block] ? c.faceCount : 0;
        out.resize(at + faces * 6);
        for (const CloudCell& c : cells) {
            if (!visible[c.block])
                continue;
            for (uint32_t f = c.firstFace, end = c.firstFace + c.faceCount; f < end; ++f)
                for (uint32_t k : {0u, 1u, 2u, 2u, 3u, 0u})
                    out[at++] = f * 4 + k;
        }
    }
}
