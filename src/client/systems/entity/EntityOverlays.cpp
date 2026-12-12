#include "client/systems/entity/EntityView.hpp"
#include "client/systems/entity/BedrockAnimation.hpp"
#include "client/systems/model/ProjectileMotion.hpp"
#include "client/systems/entity/GeometryPolicy.hpp"
#include <string_view>
#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/entity/EntityRenderer.hpp"
#include "client/systems/entity/NametagGlyphMesh.hpp"
#include "client/systems/model/ClassicVisuals.hpp"
#include "client/systems/text/FontTexture.hpp"
#include "client/systems/entity/EntityColor.hpp"
#include "world/level/block/BlockPalette.hpp"
#include "client/systems/entity/CapeGeometry.hpp"
#include "client/systems/entity/CapePhysics.hpp"

#include <cstdio>
#include "util/Env.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include "util/Paths.hpp"
#include "client/systems/entity/EntityQuery.hpp"
#include "client/systems/entity/EntityScale.hpp"
#include "client/systems/entity/JavaAnimation.hpp"
#include "client/systems/hand/HandRenderer.hpp"
#include "client/systems/sprites/ItemData.hpp"
#include "client/systems/sprites/Glint.hpp"

#include "client/systems/sprites/UiAssets.hpp"
#include "client/systems/text/FormatCodes.hpp"
#include "client/systems/text/McFont.hpp"

#include <chrono>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <unordered_set>
#include <deque>
#include <cmath>
#include <ranges>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include "util/Log.hpp"
#include "client/systems/resources/Brand.hpp"
#include "client/systems/resources/TextureLoader.hpp"
#include "client/systems/sprites/PerlinBadge.hpp"
#include "util/Strings.hpp"
#include "util/Angles.hpp"

namespace perlin::entity {
    using namespace std::string_view_literals;
    using attachable::Animation;
    using attachable::Pose;
    using molang::Value;

    void EntityRenderer::QueueHitboxes(const std::vector<Entity>& entities, const FrameIn& in) {
        const uint32_t white = 0xFFFFFFFFu, red = 0xFF0000FFu, blue = 0xFFFF0000u;
        for (const Entity& e : entities) {
            if (e.HiddenByMetadata() || (e.isSelf && in.firstPerson))
                continue;
            const auto v = views.find(e.runtimeId);
            const glm::dvec3 pos = v != views.end() ? v->second->pos : e.pos;
            const double yawDeg = v != views.end() ? v->second->yaw : e.yaw;
            const auto [w, h] = HitBox(e);
            const double half = w * 0.5;
            AddBox({pos.x - half, pos.y, pos.z - half}, {pos.x + half, pos.y + h, pos.z + half}, white, 1.0f);
            if (!e.isPlayer)
                continue;
            const double eye = pos.y + (e.Has(flag::Sneaking) ? 1.27 : 1.62);
            AddBox({pos.x - half, eye - 0.01, pos.z - half}, {pos.x + half, eye + 0.01, pos.z + half}, red,
                   1.0f);
            const double yr = yawDeg * kDeg;
            lines.push_back({{pos.x, eye, pos.z},
                             {pos.x - std::sin(yr) * 2.0, eye, pos.z + std::cos(yr) * 2.0},
                             blue,
                             1.5f});
        }
    }

    void EntityRenderer::QueueChunkBorders(const FrameIn& in) {
        const int pcx = static_cast<int>(std::floor(in.playerPos.x)) >> 4,
                  pcz = static_cast<int>(std::floor(in.playerPos.z)) >> 4;
        const int sectionY = static_cast<int>(std::floor(in.playerPos.y)) >> 4;
        const double minY = -64.0, maxY = 320.0;
        const double x0 = pcx * 16.0, z0 = pcz * 16.0, x1 = x0 + 16.0, z1 = z0 + 16.0;
        const float thin = 1.0f / 2.5f, thick = 4.0f / 2.5f;
        const auto argb = [](int r, int g, int b) {
            return 0xFF000000u | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(g) << 8) |
                   static_cast<uint32_t>(r);
        };
        const uint32_t red = 0x800000FFu;
        const uint32_t cell = argb(0, 155, 155);
        const uint32_t yellow = argb(255, 255, 0);
        const uint32_t major = argb(64, 64, 255);
        for (int j = -16; j <= 32; j += 16)
            for (int i = -16; i <= 32; i += 16)
                lines.push_back({{x0 + i, minY, z0 + j}, {x0 + i, maxY, z0 + j}, red, thick});
        for (int k = 2; k < 16; k += 2) {
            const uint32_t c = k % 4 == 0 ? cell : yellow;
            lines.push_back({{x0 + k, minY, z0}, {x0 + k, maxY, z0}, c, thin});
            lines.push_back({{x0 + k, minY, z1}, {x0 + k, maxY, z1}, c, thin});
        }
        for (int k = 2; k < 16; k += 2) {
            const uint32_t c = k % 4 == 0 ? cell : yellow;
            lines.push_back({{x0, minY, z0 + k}, {x0, maxY, z0 + k}, c, thin});
            lines.push_back({{x1, minY, z0 + k}, {x1, maxY, z0 + k}, c, thin});
        }
        for (int y = static_cast<int>(minY); y <= static_cast<int>(maxY); y += 2) {
            const uint32_t c = y % 8 == 0 ? cell : yellow;
            lines.push_back({{x0, double(y), z0}, {x0, double(y), z1}, c, thin});
            lines.push_back({{x0, double(y), z1}, {x1, double(y), z1}, c, thin});
            lines.push_back({{x1, double(y), z1}, {x1, double(y), z0}, c, thin});
            lines.push_back({{x1, double(y), z0}, {x0, double(y), z0}, c, thin});
        }
        for (int j = 0; j <= 16; j += 16)
            for (int i = 0; i <= 16; i += 16)
                lines.push_back({{x0 + i, minY, z0 + j}, {x0 + i, maxY, z0 + j}, major, thick});
        AddBox({x0, sectionY * 16.0, z0}, {x1, sectionY * 16.0 + 16.0, z1}, major, thin);
        for (int y = static_cast<int>(minY); y <= static_cast<int>(maxY); y += 16) {
            lines.push_back({{x0, double(y), z0}, {x0, double(y), z1}, major, thick});
            lines.push_back({{x0, double(y), z1}, {x1, double(y), z1}, major, thick});
            lines.push_back({{x1, double(y), z1}, {x1, double(y), z0}, major, thick});
            lines.push_back({{x1, double(y), z0}, {x0, double(y), z0}, major, thick});
        }
    }

    // Lightning has no model: it is a jagged bolt from the sky to the strike point, a bright core with a
    // wider glow, re-shaped a few times a second while the entity lives (about a second).
    void EntityRenderer::QueueLightning(const std::vector<Entity>& entities, const FrameIn& in) {
        for (const Entity& bolt : entities) {
            if (bolt.type != "minecraft:lightning_bolt")
                continue;
            const auto bv = views.find(bolt.runtimeId);
            const glm::dvec3 ground = bv != views.end() ? bv->second->pos : bolt.pos;
            const uint64_t flicker = static_cast<uint64_t>(in.time * 12.0);
            uint64_t seed = (bolt.runtimeId * 0x9E3779B97F4A7C15ull) ^ (flicker * 0xBF58476D1CE4E5B9ull);
            const auto next = [&seed]() {
                seed ^= seed >> 30;
                seed *= 0xBF58476D1CE4E5B9ull;
                seed ^= seed >> 27;
                seed *= 0x94D049BB133111EBull;
                seed ^= seed >> 31;
                return static_cast<double>(seed & 0xFFFFFF) / static_cast<double>(0xFFFFFF) - 0.5;
            };
            constexpr int kSegments = 16;
            constexpr double kHeight = 128.0;
            glm::dvec3 previous = ground + glm::dvec3(0.0, kHeight, 0.0);
            double ox = 0.0, oz = 0.0;
            for (int i = 1; i <= kSegments; i++) {
                const double y = kHeight * (1.0 - static_cast<double>(i) / kSegments);
                if (i < kSegments) {
                    ox += next() * 3.0;
                    oz += next() * 3.0;
                    ox *= 0.85;
                    oz *= 0.85;
                } else {
                    ox = oz = 0.0;
                }
                const glm::dvec3 point = ground + glm::dvec3(ox, y, oz);
                lines.push_back({previous, point, 0x60FFC8B0u, 9.0f});
                lines.push_back({previous, point, 0xFFFFF4EEu, 3.0f});
                previous = point;
            }
        }
    }

    void EntityRenderer::QueueFishingLines(const std::vector<Entity>& entities, const FrameIn& in) {
        for (const Entity& hook : entities) {
            if (hook.type != "minecraft:fishing_hook" || hook.ownerUid == 0)
                continue;
            const Entity* owner = nullptr;
            for (const Entity& o : entities)
                if (o.uniqueId == hook.ownerUid && !o.isItem) {
                    owner = &o;
                    break;
                }
            const auto hv = views.find(hook.runtimeId);
            if (!owner || hv == views.end())
                continue;
            const auto ov = views.find(owner->runtimeId);
            const double ownerYaw = ov != views.end() ? ov->second->yaw : owner->yaw;
            const glm::dvec3 ownerPos = ov != views.end() ? ov->second->pos : owner->pos;
            glm::dvec3 hand;
            if (owner->isSelf && in.firstPerson) {
                const double yr = in.cameraYaw * kDeg, pr = in.cameraPitch * kDeg;
                const glm::dvec3 fwd(-std::sin(yr) * std::cos(pr), -std::sin(pr),
                                     std::cos(yr) * std::cos(pr));
                const glm::dvec3 rgt(-std::cos(yr), 0.0, -std::sin(yr));
                const glm::dvec3 upv = glm::cross(rgt, fwd);
                hand = in.camera + fwd * 0.65 + rgt * 0.38 - upv * 0.32;
            } else {
                const double f = ownerYaw * kDeg, s = std::sin(f), c = std::cos(f);
                hand = ownerPos + glm::dvec3(-c * 0.35 - s * 0.8,
                                             1.62 * 0.8 + (owner->Has(flag::Sneaking) ? -0.1875 : 0.0),
                                             -s * 0.35 + c * 0.8);
            }
            const glm::dvec3 hookPos = hv->second->pos;
            const glm::dvec3 rel = hand - (hookPos + glm::dvec3(0.0, 0.25, 0.0));
            glm::dvec3 previous = hookPos + glm::dvec3(0.0, 0.25, 0.0);
            for (int i = 1; i <= 16; i++) {
                const double p = i / 16.0;
                const glm::dvec3 point =
                    hookPos + glm::dvec3(rel.x * p, rel.y * (p * p + p) * 0.5 + 0.25, rel.z * p);
                lines.push_back({previous, point, 0xFF000000u, 0.4f});
                previous = point;
            }
        }
    }

    void EntityRenderer::AddBox(const glm::dvec3& lo, const glm::dvec3& hi, uint32_t colour, float width) {
        const glm::dvec3 c[8] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z},
                                 {lo.x, lo.y, hi.z}, {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z},
                                 {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
        static const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                                         {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        for (const auto& e : edges)
            lines.push_back({c[e[0]], c[e[1]], colour, width});
    }

    void EntityRenderer::AddShapeOutline(const std::vector<std::pair<glm::dvec3, glm::dvec3>>& boxes,
                                         uint32_t colour) {
        if (boxes.empty())
            return;
        std::vector<double> c[3];
        for (const auto& [lo, hi] : boxes)
            for (int a = 0; a < 3; a++) {
                c[a].push_back(lo[a]);
                c[a].push_back(hi[a]);
            }
        for (auto& v : c) {
            std::ranges::sort(v);
            v.erase(std::unique(v.begin(), v.end(),
                                [](double x, double y) {
                                    return std::fabs(x - y) < 1e-6;
                                }),
                    v.end());
        }
        const int n[3] = {static_cast<int>(c[0].size()) - 1, static_cast<int>(c[1].size()) - 1,
                          static_cast<int>(c[2].size()) - 1};
        if (n[0] < 1 || n[1] < 1 || n[2] < 1)
            return;
        const auto filled = [&](int i, int j, int k) {
            if (i < 0 || j < 0 || k < 0 || i >= n[0] || j >= n[1] || k >= n[2])
                return false;
            const glm::dvec3 centre((c[0][i] + c[0][i + 1]) * 0.5, (c[1][j] + c[1][j + 1]) * 0.5,
                                    (c[2][k] + c[2][k + 1]) * 0.5);
            for (const auto& [lo, hi] : boxes)
                if (centre.x > lo.x && centre.x < hi.x && centre.y > lo.y && centre.y < hi.y &&
                    centre.z > lo.z && centre.z < hi.z)
                    return true;
            return false;
        };
        for (int axis = 0; axis < 3; axis++) {
            const int u = (axis + 1) % 3, w = (axis + 2) % 3;
            for (int pu = 0; pu <= n[u]; pu++)
                for (int pw = 0; pw <= n[w]; pw++) {
                    int runStart = -1;
                    for (int t = 0; t <= n[axis]; t++) {
                        bool edge = false;
                        if (t < n[axis]) {
                            bool f[4];
                            for (int du = 0; du < 2; du++)
                                for (int dw = 0; dw < 2; dw++) {
                                    int idx[3];
                                    idx[axis] = t;
                                    idx[u] = pu - 1 + du;
                                    idx[w] = pw - 1 + dw;
                                    f[du * 2 + dw] = filled(idx[0], idx[1], idx[2]);
                                }
                            const int count = f[0] + f[1] + f[2] + f[3];
                            edge = count == 1 || count == 3 || (count == 2 && f[0] == f[3]);
                        }
                        if (edge && runStart < 0)
                            runStart = t;
                        if (!edge && runStart >= 0) {
                            glm::dvec3 a, b;
                            a[axis] = c[axis][runStart];
                            b[axis] = c[axis][t];
                            a[u] = b[u] = c[u][pu];
                            a[w] = b[w] = c[w][pw];
                            lines.push_back({a, b, colour});
                            runStart = -1;
                        }
                    }
                }
        }
    }

    void EntityRenderer::DrawLines(const FrameIn& in) {
        if (lines.empty())
            return;
        std::vector<UiVertex> vertices;
        std::vector<uint32_t> indices;
        const double pixel = in.pixelScale > 0.0f ? in.pixelScale : 0.002;
        size_t lineIndex = 0;
        std::vector<Line> pieces;
        pieces.reserve(lines.size() * 2);
        const auto lerpColour = [](uint32_t c0, uint32_t c1, double t) {
            uint32_t out = 0;
            for (int sh = 0; sh < 32; sh += 8) {
                const double v0 = (c0 >> sh) & 0xFF, v1 = (c1 >> sh) & 0xFF;
                out |= static_cast<uint32_t>(std::lround(v0 + (v1 - v0) * t)) << sh;
            }
            return out;
        };
        size_t outlineFirstPiece = static_cast<size_t>(-1);
        for (size_t li = 0; li < lines.size(); li++) {
            const Line& l = lines[li];
            if (li == outlineLineStart)
                outlineFirstPiece = pieces.size();
            const double len = glm::length(l.b - l.a);
            const int n = len > 8.0 ? static_cast<int>(std::ceil(len / 8.0)) : 1;
            const uint32_t endColour = l.colourEnd ? l.colourEnd : l.colour;
            for (int i = 0; i < n; i++) {
                const double t0 = static_cast<double>(i) / n, t1 = static_cast<double>(i + 1) / n;
                pieces.push_back({l.a + (l.b - l.a) * t0, l.a + (l.b - l.a) * t1,
                                  lerpColour(l.colour, endColour, t0), l.width,
                                  lerpColour(l.colour, endColour, t1)});
            }
        }
        if (outlineFirstPiece == static_cast<size_t>(-1))
            outlineFirstPiece = pieces.size();
        for (const Line& l : pieces) {
            const float layer = lineIndex++ >= outlineFirstPiece ? 0.99975586f : 1.0f;
            const glm::vec3 a = glm::vec3(l.a - in.camera) * layer, b = glm::vec3(l.b - in.camera) * layer;
            const glm::vec3 dir = b - a;
            const float length = glm::length(dir);
            if (length < 1e-5f)
                continue;
            const glm::vec3 mid = (a + b) * 0.5f;
            glm::vec3 side = glm::cross(dir, mid);
            if (glm::length(side) < 1e-8f)
                continue;
            const float halfA = static_cast<float>(in.lineWidthPx * l.width * 0.5 * pixel * glm::length(a));
            const float halfB = static_cast<float>(in.lineWidthPx * l.width * 0.5 * pixel * glm::length(b));
            const glm::vec3 sideDir = glm::normalize(side);
            const glm::vec3 along = dir / length;
            const glm::vec3 p0 = a - along * halfA, p1 = b + along * halfB;
            const glm::vec3 sideA = sideDir * halfA, sideB = sideDir * halfB;
            const uint32_t base = static_cast<uint32_t>(vertices.size());
            const uint32_t endColour = l.colourEnd ? l.colourEnd : l.colour;
            vertices.push_back({(p0 - sideA).x, (p0 - sideA).y, (p0 - sideA).z, l.colour, 0.0f, 0.0f});
            vertices.push_back({(p0 + sideA).x, (p0 + sideA).y, (p0 + sideA).z, l.colour, 0.0f, 0.0f});
            vertices.push_back({(p1 + sideB).x, (p1 + sideB).y, (p1 + sideB).z, endColour, 0.0f, 0.0f});
            vertices.push_back({(p1 - sideB).x, (p1 - sideB).y, (p1 - sideB).z, endColour, 0.0f, 0.0f});
            for (uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                indices.push_back(base + i);
        }
        lines.clear();
        if (vertices.empty())
            return;
        const uint32_t mesh =
            renderer->UiCreateFrameMesh(vertices.data(), static_cast<uint32_t>(vertices.size()),
                                        indices.data(), static_cast<uint32_t>(indices.size()));
        if (!mesh)
            return;
        pendingMeshes.push_back(mesh);
        UiDraw draw;
        draw.mesh = mesh;
        draw.premultiplied = false;
        draw.blend = 1;
        draw.depth = true;
        draw.depthWrite = false;
        glm::mat4 model(1.0f);
        model[3] = glm::vec4(static_cast<float>(in.camera.x), static_cast<float>(in.camera.y),
                             static_cast<float>(in.camera.z), 1.0f);
        std::copy_n(&model[0][0], 16, draw.model);
        draw.shadowOnly = shadowOnlyPass;
        draw.packKind = UiDraw::PackKind::Line;
        renderer->UiSubmit(UiLayer::World, draw);
    }

    void EntityRenderer::DrawModMeshes(const FrameIn& in) {
        if (!in.modMeshes)
            return;
        for (const FrameIn::ModMesh& m : *in.modMeshes) {
            if (m.vertices.size() < 3)
                continue;
            std::vector<uint32_t> indices(m.vertices.size() - m.vertices.size() % 3);
            for (uint32_t i = 0; i < indices.size(); i++)
                indices[i] = i;
            const uint32_t mesh =
                renderer->UiCreateFrameMesh(m.vertices.data(), static_cast<uint32_t>(m.vertices.size()),
                                            indices.data(), static_cast<uint32_t>(indices.size()));
            if (!mesh)
                continue;
            pendingMeshes.push_back(mesh);
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = m.texture;
            draw.premultiplied = false;
            draw.blend = 1;
            draw.depth = m.depthTest;
            draw.depthWrite = false;
            glm::mat4 model(1.0f);
            model[3] = glm::vec4(glm::vec3(m.origin), 1.0f);
            std::copy_n(&model[0][0], 16, draw.model);
            renderer->UiSubmit(UiLayer::World, draw);
        }
    }

    void EntityRenderer::DrawAttachedMeshes(const std::vector<Entity>& entities, const FrameIn& in) {
        if (!in.attachedMeshes)
            return;
        for (const FrameIn::AttachedMesh& m : *in.attachedMeshes) {
            if (m.vertices.size() < 3)
                continue;
            const Entity* target = nullptr;
            for (const Entity& e : entities)
                if (m.entity == 0 ? e.isSelf : e.runtimeId == m.entity) {
                    target = &e;
                    break;
                }
            if (!target)
                continue;
            if (target->isSelf && in.firstPerson && m.hideInFirstPerson)
                continue;

            const auto found = views.find(target->runtimeId);
            if (found == views.end() || !found->second)
                continue;
            const View& v = *found->second;
            const double kRad = 3.14159265358979323846 / 180.0;
            const bool head = m.anchor == 1;
            const double yaw = (m.anchor == 2 ? 0.0 : (head ? v.headYaw : v.yaw)) * kRad;
            const double pitch = head ? v.pitch * kRad : 0.0;

            const glm::dvec3 left(std::cos(yaw), 0.0, std::sin(yaw));
            const glm::dvec3 forward(-std::sin(yaw) * std::cos(pitch), -std::sin(pitch),
                                     std::cos(yaw) * std::cos(pitch));
            const glm::dvec3 up = glm::cross(forward, left);
            glm::dvec3 origin = v.pos;
            if (head) {
                const float h = target->boxHeight > 0.0f ? target->boxHeight : 1.8f;
                origin.y += target->isPlayer ? 1.62 : h * 0.9;
            }
            std::vector<uint32_t> indices(m.vertices.size() - m.vertices.size() % 3);
            for (uint32_t i = 0; i < indices.size(); i++)
                indices[i] = i;
            const uint32_t mesh =
                renderer->UiCreateFrameMesh(m.vertices.data(), static_cast<uint32_t>(m.vertices.size()),
                                            indices.data(), static_cast<uint32_t>(indices.size()));
            if (!mesh)
                continue;
            pendingMeshes.push_back(mesh);
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = m.texture;
            draw.premultiplied = false;
            draw.blend = 1;
            draw.depth = m.depthTest;
            draw.depthWrite = false;
            glm::mat4 model(1.0f);
            model[0] = glm::vec4(glm::vec3(left), 0.0f);
            model[1] = glm::vec4(glm::vec3(up), 0.0f);
            model[2] = glm::vec4(glm::vec3(forward), 0.0f);
            model[3] = glm::vec4(glm::vec3(origin), 1.0f);
            std::copy_n(&model[0][0], 16, draw.model);
            renderer->UiSubmit(UiLayer::World, draw);
        }
    }

}
