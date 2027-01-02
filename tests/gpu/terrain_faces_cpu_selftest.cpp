#include <slang-cpp-prelude.h>

namespace faces {
#include "terrain_faces_cpu.cpp"
}

#include <gtest/gtest.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <random>
#include <set>
#include <vector>

namespace {
    constexpr int kWidth = 203, kHeight = 117;
    constexpr uint32_t kSectionFaces = 150, kBuckets = 2;
    constexpr uint32_t kReset = 0, kSplit = 1, kEarly = 2, kLate = 3;

    struct Picture {
        std::vector<float> depth = std::vector<float>(size_t{kWidth} * kHeight, 0.0f);
        std::vector<uint32_t> face = std::vector<uint32_t>(size_t{kWidth} * kHeight, ~0u);
    };

    struct Scene {
        std::vector<glm::vec3> corners;
        uint32_t Faces() const {
            return static_cast<uint32_t>(corners.size() / 4);
        }
        std::vector<uint32_t> Packed(uint32_t words) const {
            std::vector<uint32_t> out(corners.size() * words, 0x7fffffffu);
            for (size_t i = 0; i < corners.size(); i++) {
                uint32_t* to = out.data() + i * words;
                if (words == 5) {
                    to[0] = glm::packHalf2x16({corners[i].x, corners[i].y});
                    to[1] = glm::packHalf2x16({corners[i].z, 1.0f});
                } else {
                    for (int axis = 0; axis < 3; axis++)
                        to[axis] = std::bit_cast<uint32_t>(corners[i][axis]);
                }
            }
            return out;
        }
        void Add(glm::vec3 origin, glm::vec3 a, glm::vec3 b) {
            for (const glm::vec3 p : {origin, origin + a, origin + a + b, origin + b})
                corners.push_back(p);
        }
    };

    Scene RandomBlocks(uint32_t seed, glm::vec3 origin) {
        std::mt19937 random(seed);
        std::uniform_int_distribution<int> flat(-24, 24), up(-6, 6), size(1, 4);
        Scene scene;
        for (int i = 0; i < 700; i++) {
            const glm::vec3 p = origin + glm::vec3(flat(random), up(random), flat(random));
            const float s = i % 5 ? 1.0f : static_cast<float>(size(random));
            const glm::vec3 x(s, 0, 0), y(0, s, 0), z(0, 0, s);
            scene.Add(p, x, y);
            scene.Add(p + z, x, y);
            scene.Add(p, x, z);
            scene.Add(p + y, x, z);
            scene.Add(p, y, z);
            scene.Add(p + x, y, z);
        }
        // A floor that goes on below and behind the camera.
        scene.Add(origin + glm::vec3(-60, -7, -60), {120, 0, 0}, {0, 0, 120});
        // Its far ends are thinner than a pixel, but not the part below the camera.
        scene.Add(origin + glm::vec3(-300, -0.5f, 1), {600, 0, 0}, {0, 0, 0.0625f});
        scene.Add(origin + glm::vec3(5.5f, -0.5f, -300), {0.0625f, 0, 0}, {0, 0, 600});
        return scene;
    }

    // Draws like the graphics card: a triangle covers the pixels whose sample is inside it.
    void Draw(Picture& picture, const Scene& scene, const glm::mat4& clip, glm::vec3 camera, glm::vec2 jitter,
              uint32_t a, uint32_t b, uint32_t c) {
        std::vector<glm::dvec4> in, out;
        for (const uint32_t v : {a, b, c})
            in.emplace_back(clip * glm::vec4(scene.corners[v] - camera, 1.0f));
        for (size_t i = 0; i < in.size(); i++) {
            const auto p = in[i], q = in[(i + 1) % in.size()];
            const double dp = p.w - p.z, dq = q.w - q.z;
            if (dp >= 0)
                out.push_back(p);
            if ((dp >= 0) != (dq >= 0))
                out.push_back(p + (q - p) * (dp / (dp - dq)));
        }
        for (size_t i = 2; i < out.size(); i++) {
            glm::dvec3 s[3];
            const glm::dvec4 corners[] = {out[0], out[i - 1], out[i]};
            for (int k = 0; k < 3; k++) {
                const auto ndc = glm::dvec3(corners[k]) / corners[k].w;
                s[k] = {(ndc.x * 0.5 + 0.5) * kWidth + jitter.x, (0.5 - ndc.y * 0.5) * kHeight + jitter.y, ndc.z};
            }
            const auto edge = [](glm::dvec3 p, glm::dvec3 q, double x, double y) {
                return (q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x);
            };
            const double area = edge(s[0], s[1], s[2].x, s[2].y);
            if (std::abs(area) < 1e-12)
                continue;
            const auto [minX, maxX] = std::minmax({s[0].x, s[1].x, s[2].x});
            const auto [minY, maxY] = std::minmax({s[0].y, s[1].y, s[2].y});
            for (int y = std::max(0, int(std::floor(std::max(minY, -1.0)))); y < std::min(double(kHeight), maxY + 1); y++)
                for (int x = std::max(0, int(std::floor(std::max(minX, -1.0)))); x < std::min(double(kWidth), maxX + 1);
                     x++) {
                    const double u = edge(s[1], s[2], x + 0.5, y + 0.5) / area;
                    const double v = edge(s[2], s[0], x + 0.5, y + 0.5) / area;
                    if (u < 0 || v < 0 || u + v > 1)
                        continue;
                    const auto z = static_cast<float>(u * s[0].z + v * s[1].z + (1 - u - v) * s[2].z);
                    const size_t at = size_t(y) * kWidth + size_t(x);
                    const uint32_t face = a / 4;
                    if (z > picture.depth[at] || (z == picture.depth[at] && face < picture.face[at])) {
                        picture.depth[at] = z;
                        picture.face[at] = face;
                    }
                }
        }
    }

    struct Skipper {
        faces::FaceParams_0 params{};
        faces::PushData_0 push{};
        std::vector<uint32_t> early, late, counts, dispatches, draws, indices, bucketIndices, shown,
            vertices;
        std::vector<faces::FaceGroup_0> groups;
        std::vector<float> hiz;

        void Run(uint32_t mode, uint32_t groupCount) {
            push.mode_0 = mode;
            faces::GlobalParams_0 g{};
            g.commandsEarly_0 = {early.data(), early.size()};
            g.commandsLate_0 = {late.data(), late.size()};
            g.counts_0 = {counts.data(), counts.size()};
            g.hiz_0 = {hiz.data(), hiz.size()};
            g.params_0 = &params;
            g.groups_0 = {groups.data(), groups.size()};
            g.dispatches_0 = {dispatches.data(), dispatches.size()};
            g.draws_0 = {draws.data(), draws.size()};
            g.indices_0 = {indices.data(), indices.size()};
            g.bucketIndices_0 = {bucketIndices.data(), bucketIndices.size()};
            g.vertices_0 = {vertices.data(), vertices.size()};
            g.shown_0 = {shown.data(), shown.size()};
            g.push_0 = &push;
            ComputeVaryingInput vi{};
            vi.endGroupID = {groupCount, 1, 1};
            faces::csMain(&vi, nullptr, &g);
        }

        void BuildHiz(const std::vector<float>& depth) {
            hiz.clear();
            std::vector<float> from = depth;
            uint32_t w = kWidth, h = kHeight, level = 0;
            for (; w > 1 || h > 1; level++) {
                const uint32_t nw = (w + 1) / 2, nh = (h + 1) / 2;
                std::vector<float> to(size_t{nw} * nh);
                for (uint32_t y = 0; y < nh; y++)
                    for (uint32_t x = 0; x < nw; x++) {
                        const uint32_t x1 = std::min(x * 2 + 1, w - 1), y1 = std::min(y * 2 + 1, h - 1);
                        to[y * nw + x] = std::min({from[y * 2 * w + x * 2], from[y * 2 * w + x1],
                                                   from[y1 * w + x * 2], from[y1 * w + x1]});
                    }
                params.hizOffsets_0[level / 4][level % 4] = static_cast<uint32_t>(hiz.size());
                hiz.insert(hiz.end(), to.begin(), to.end());
                from = std::move(to);
                w = nw;
                h = nh;
            }
            params.hizLevels_0 = level;
        }
    };

    struct Case {
        uint32_t seed;
        bool localIndices;
        uint32_t vertexWords;
        glm::vec3 origin;
    };

    class TerrainFacesCpu : public testing::TestWithParam<Case> {};
}

TEST_P(TerrainFacesCpu, SkippingFacesKeepsThePicture) {
    const auto [seed, localIndices, vertexWords, origin] = GetParam();
    const Scene scene = RandomBlocks(seed, origin);
    const uint32_t count = scene.Faces(), sections = (count + kSectionFaces - 1) / kSectionFaces;
    std::mt19937 random(seed * 7 + 1);

    Skipper skip;
    skip.params.depthWidth_0 = kWidth;
    skip.params.depthHeight_0 = kHeight;
    skip.push.vertexWords_0 = vertexWords;
    skip.vertices = scene.Packed(vertexWords);
    skip.push.localIndices_0 = localIndices;
    skip.push.groupLimit_0 = sections * 4;
    skip.groups.resize(sections * 4);
    skip.shown.resize(count / 32 + 1);
    for (uint32_t& word : skip.shown)
        word = random(); // what a replaced chunk leaves behind
    skip.indices.resize(size_t{count} * 6 * kBuckets);
    skip.bucketIndices = {0, count * 6};
    skip.early.resize(size_t{sections} * 5 * kBuckets);
    skip.late = skip.early;
    skip.draws.assign(size_t{kBuckets} * 10, 0xdeadu);

    uint64_t late = 0, early = 0, settled = 0;
    size_t visible = 0;
    for (int frame = 0; frame < 12; frame++) {
        const float turn = frame < 8 ? 0.35f * float(frame) : 2.45f;
        const glm::vec3 camera = origin + glm::vec3(frame < 8 ? float(frame) * 0.7f : 5.0f, 1.3f, 0.4f);
        const glm::vec3 to(std::cos(turn), frame < 8 ? -0.15f : 0.0f, std::sin(turn));
        glm::mat4 projection(0.0f); // reversed depth without a far plane
        projection[0][0] = 1.0f / 1.2f;
        projection[1][1] = float(kWidth) / kHeight / 1.2f;
        projection[2][3] = -1.0f;
        projection[3][2] = 0.05f;
        const glm::mat4 clip = projection * glm::lookAt(glm::vec3(0.0f), to, glm::vec3(0, 1, 0));
        const bool still = frame % 2 || frame >= 8;
        const glm::vec2 jitter =
            still ? glm::vec2(0.0f) : glm::vec2(float(random() % 100) / 100 - 0.5f, float(random() % 100) / 100 - 0.5f);
        for (int row = 0; row < 4; row++)
            for (int col = 0; col < 4; col++)
                skip.params.clipRow_0[row][col] = clip[col][row];
        skip.params.camera_0 = {camera.x, camera.y, camera.z, still ? 0.0f : 0.5f};

        Picture whole;
        for (uint32_t v = 0; v < count * 4; v += 4) {
            Draw(whole, scene, clip, camera, jitter, v, v + 1, v + 2);
            Draw(whole, scene, clip, camera, jitter, v, v + 2, v + 3);
        }

        // A random part of the sections counts as hidden last frame, so its faces can only come late.
        skip.counts.assign(size_t{kBuckets} * 2, 0);
        for (uint32_t s = 0; s < sections; s++) {
            const uint32_t bucket = s % kBuckets, first = s * kSectionFaces;
            const bool isLate = frame == 0 || (frame < 8 && random() % 3 == 0);
            uint32_t& used = skip.counts[(isLate ? kBuckets : 0) + bucket];
            auto& commands = isLate ? skip.late : skip.early;
            uint32_t* c = commands.data() + size_t{bucket * sections + used++} * 5;
            c[0] = std::min(kSectionFaces, count - first) * 6;
            c[1] = 1;
            c[2] = localIndices ? 0 : first * 6;
            c[3] = localIndices ? first * 4 : 0;
            c[4] = 0;
        }
        skip.dispatches.assign(3, 0xdeadu);
        skip.push.commandLimit_0 = kBuckets;
        skip.push.groupLimit_0 = 1;
        skip.Run(kReset, 1);
        skip.push.groupLimit_0 = sections * 4;
        const auto split = [&](bool isLate) {
            for (uint32_t b = 0; b < kBuckets; b++) {
                skip.push.bucket_0 = b;
                skip.push.commandBase_0 = b * sections;
                skip.push.commandLimit_0 = sections;
                skip.push.countIndex_0 = (isLate ? kBuckets : 0) + b;
                skip.push.lateCommands_0 = isLate;
                skip.Run(kSplit, (sections + 63) / 64);
            }
        };
        Picture picture;
        std::vector<uint8_t> times(count, 0);
        const auto draw = [&](uint32_t pass) {
            uint64_t faces = 0;
            for (uint32_t b = 0; b < kBuckets; b++) {
                const uint32_t* d = skip.draws.data() + size_t{b} * 10 + pass * 5;
                EXPECT_EQ(d[1], 1u);
                EXPECT_EQ(d[3], 0u);
                EXPECT_LE(d[2] + d[0], (b + 1) * count * 6);
                for (uint32_t i = d[2]; i < d[2] + d[0]; i += 3)
                    Draw(picture, scene, clip, camera, jitter, skip.indices[i], skip.indices[i + 1],
                         skip.indices[i + 2]);
                for (uint32_t i = d[2]; i < d[2] + d[0]; i += 6, faces++)
                    times[skip.indices[i] / 4]++;
            }
            return faces;
        };
        if (frame == 10) { // as if every face had shown
            settled = early;
            std::ranges::fill(skip.shown, ~0u);
        }
        split(false);
        skip.Run(kEarly, skip.dispatches[0]);
        early = draw(0);
        skip.BuildHiz(picture.depth);
        skip.push.hizValid_0 = 1;
        split(true);
        ASSERT_LE(skip.dispatches[0], skip.push.groupLimit_0);
        skip.Run(kLate, skip.dispatches[0]);
        late = draw(1);

        EXPECT_LE(*std::ranges::max_element(times), 1) << "a face was drawn twice in frame " << frame;
        size_t wrong = 0;
        for (size_t i = 0; i < whole.depth.size(); i++)
            wrong += whole.depth[i] != picture.depth[i] || whole.face[i] != picture.face[i];
        std::set<uint32_t> faces(whole.face.begin(), whole.face.end());
        faces.erase(~0u);
        visible = faces.size();
        EXPECT_EQ(wrong, 0u) << "pixels differ in frame " << frame;
    }
    // Once the camera rests, the same faces come early each frame.
    EXPECT_EQ(late, 0u);
    EXPECT_GE(early, visible);
    EXPECT_EQ(early, settled) << "hidden faces were not forgotten";
    RecordProperty("faces", static_cast<int>(count));
    RecordProperty("visible", static_cast<int>(visible));
    RecordProperty("drawn", static_cast<int>(early));
}

INSTANTIATE_TEST_SUITE_P(Scenes, TerrainFacesCpu,
                         testing::Values(Case{1, false, 7, {0, 0, 0}}, Case{2, true, 6, {0, 0, 0}},
                                         Case{3, true, 7, {-20000, 64, 31000}},
                                         Case{4, false, 12, {9, -50, 2000}}, Case{5, true, 5, {16, 40, -32}}));
