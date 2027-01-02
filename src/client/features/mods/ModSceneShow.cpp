#include "client/features/mods/ModSceneState.hpp"
#include "client/features/mods/ModTiming.hpp"
#include "client/systems/blocks/BlockCollision.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "client/ui/Hud.hpp"
#include "world/level/Level.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace perlin {
    namespace scene = mods::scene;

    namespace {
        uint32_t Abgr(const glm::vec3& color, float alpha) {
            const auto channel = [](float value) {
                return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
            };
            return channel(alpha) << 24 | channel(color.z) << 16 | channel(color.y) << 8 | channel(color.x);
        }

        // The first plugin by name decides.
        std::optional<abi::AtmosphereOverride>
        FirstOf(const mods::cull::Leases<abi::AtmosphereOverride>& list) {
            std::optional<abi::AtmosphereOverride> first;
            list.Each([&](const std::string&, const abi::AtmosphereOverride& one) {
                if (!first)
                    first = one;
            });
            return first;
        }
    }

    void ModHost::CollectSceneLights(std::vector<dynlight::Light>& out) {
        if (!sceneArea)
            return;
        std::lock_guard lock(sceneArea->mutex);
        if (sceneArea->lights.Empty())
            return;
        const double seconds = std::chrono::duration<double>(mods::OverrideNow().time_since_epoch()).count();
        sceneArea->lights.Each([&](const std::string&, uint64_t id, const abi::DynamicLight& light) {
            constexpr float kFull = 15.0f;
            const float level = kFull * light.intensity * scene::FlickerFactor(light.flicker, id, seconds);
            if (level <= 0)
                return;
            dynlight::Light one;
            one.pos = {light.x, light.y, light.z};
            one.level = level;
            one.radius = light.radius;
            one.color = {light.r, light.g, light.b};
            out.push_back(one);
        });
    }

    void ModHost::StyleSceneFog(FogState& fog, int medium) {
        if (!sceneArea || !modLevel || medium != 0)
            return;
        std::lock_guard lock(sceneArea->mutex);
        if (const auto look = FirstOf(sceneArea->atmosphere))
            scene::StyleFog(*look, fog);
    }

    void ModHost::StyleSceneFrame(FrameParams& params) {
        if (!sceneArea || !modLevel)
            return;
        std::lock_guard lock(sceneArea->mutex);
        if (const auto look = FirstOf(sceneArea->atmosphere))
            scene::StyleSky(*look, params.sky, params.cloud);
    }

    uint32_t ModHost::ModSceneState::ImageFor(RenderContext& renderer, const std::string& path) {
        // The textures of an earlier renderer went with it.
        if (imageOwner != &renderer) {
            images.clear();
            imageOwner = &renderer;
        }
        const auto [entry, added] = images.try_emplace(path);
        entry->second.used = round;
        if (Texture image; added && ui::UiAssets::Instance().Image(path, image) && !image.pixels.empty())
            entry->second.handle =
                renderer.UiCreateTexture(image.width, image.height, image.pixels.data(), false);
        return entry->second.handle;
    }

    void ModHost::ModSceneState::DropUnusedImages(RenderContext& renderer) {
        if (imageOwner == &renderer)
            std::erase_if(images, [&](const auto& entry) {
                if (entry.second.used == round)
                    return false;
                if (entry.second.handle)
                    renderer.UiDestroyTexture(entry.second.handle);
                return true;
            });
        ++round;
    }

    void ModHost::ModSceneState::CutDecals(const Level& world, const BlockLibrary* blocks,
                                           const glm::dvec3& camera) {
        // How far in front of the place and behind it a surface can be.
        constexpr double kDepth = 0.5, kFarthest = 128;
        pieces.clear();
        const LevelCollision shapes(world, blocks);
        std::vector<physics::Box> boxes;
        decals.Each([&](const std::string&, uint64_t, const abi::WorldDecal& decal) {
            const glm::dvec3 at(decal.x, decal.y, decal.z);
            if (glm::distance(at, camera) > kFarthest)
                return;
            const auto axes = scene::AxesOf(static_cast<int>(decal.face), decal.rotation);
            const int n = axes.axis, a = (n + 1) % 3, b = (n + 2) % 3;
            const double size = decal.size, reach = size * 0.70711;
            glm::dvec3 low = at - reach, high = at + reach;
            low[n] = at[n] - kDepth - 1e-3;
            high[n] = at[n] + kDepth + 1e-3;
            const glm::ivec3 first(glm::floor(low)), last(glm::floor(high));
            Piece piece{decal.texture, decal.alpha, {}, {}};
            glm::ivec3 cell;
            for (cell.x = first.x; cell.x <= last.x; ++cell.x)
                for (cell.y = first.y; cell.y <= last.y; ++cell.y)
                    for (cell.z = first.z; cell.z <= last.z; ++cell.z) {
                        boxes.clear();
                        if (!shapes.Selection(cell.x, cell.y, cell.z, boxes))
                            continue;
                        for (const auto& box : boxes) {
                            const glm::dvec3 lo = glm::dvec3(cell) + glm::dvec3(box.x0, box.y0, box.z0),
                                             hi = glm::dvec3(cell) + glm::dvec3(box.x1, box.y1, box.z1);
                            const double plane = axes.out[n] > 0 ? hi[n] : lo[n];
                            if (std::abs(plane - at[n]) > kDepth)
                                continue;
                            std::vector<glm::dvec2> shape;
                            for (const auto& [u, v] : {std::pair{lo[a], lo[b]}, std::pair{hi[a], lo[b]},
                                                       std::pair{hi[a], hi[b]}, std::pair{lo[a], hi[b]}}) {
                                glm::dvec3 way(0.0);
                                way[a] = u - at[a];
                                way[b] = v - at[b];
                                shape.emplace_back(glm::dot(way, axes.right) / size + 0.5,
                                                   0.5 - glm::dot(way, axes.up) / size);
                            }
                            shape = scene::ClipToSquare(std::move(shape));
                            const auto corner = [&](const glm::dvec2& uv) {
                                glm::dvec3 p =
                                    at + axes.right * ((uv.x - 0.5) * size) + axes.up * ((0.5 - uv.y) * size);
                                p[n] = plane;
                                return std::pair{p, glm::vec2(uv)};
                            };
                            for (size_t i = 2; i < shape.size(); ++i) {
                                for (const size_t j : {size_t{0}, i - 1, i})
                                    piece.corners.push_back(corner(shape[j]));
                                piece.lit.push_back(glm::dvec3(cell) + 0.5 + axes.out);
                            }
                        }
                    }
            if (!piece.corners.empty())
                pieces.push_back(std::move(piece));
        });
    }

    void ModHost::ModSceneState::ShowDecals(ModHost& host, const FrameIn& in) {
        if (decals.Empty()) {
            pieces.clear();
            return;
        }
        const uint64_t revision = host.modLevel->changeCounter.load(std::memory_order_acquire);
        const glm::ivec3 from(glm::floor(in.camera / 16.0));
        if (piecesSerial != decals.Serial() || piecesRevision != revision || piecesFrom != from) {
            piecesSerial = decals.Serial();
            piecesRevision = revision;
            piecesFrom = from;
            CutDecals(*host.modLevel, host.deps.levelRenderer ? &host.deps.levelRenderer->Blocks() : nullptr,
                      in.camera);
        }
        for (const Piece& piece : pieces) {
            FrameIn::ModMesh mesh;
            mesh.texture = ImageFor(*host.deps.renderer, piece.texture);
            if (!mesh.texture)
                continue;
            mesh.origin = piece.corners.front().first;
            // Far away the depth of the picture is coarse, so the decal has to come nearer to the eye.
            const glm::dvec3 lift = (in.camera - mesh.origin) *
                                    std::min(0.004, 0.02 / (glm::distance(in.camera, mesh.origin) + 0.1));
            mesh.origin += lift;
            mesh.vertices.reserve(piece.corners.size());
            for (size_t i = 0; i < piece.corners.size(); ++i) {
                const auto& [p, uv] = piece.corners[i];
                const glm::vec3 at(p + lift - mesh.origin);
                const glm::vec3 light = in.light ? in.light(piece.lit[i / 3]) : glm::vec3(1.0f);
                mesh.vertices.push_back({at.x, at.y, at.z, Abgr(light, piece.alpha), uv.x, uv.y});
            }
            host.modFrameMeshes.push_back(std::move(mesh));
        }
    }

    void ModHost::ModSceneState::ShowWaypoints(ModHost& host, FrameIn& in) {
        texts.clear();
        if (waypoints.Empty() || !host.deps.options.showHud || host.deps.replayHidesHud())
            return;
        const glm::mat4 view = host.deps.camera.RelativeView();
        const glm::vec3 right(view[0][0], view[1][0], view[2][0]), up(view[0][1], view[1][1], view[2][1]),
            front(-view[0][2], -view[1][2], -view[2][2]);
        const float guiScale = host.modHud ? host.modHud->Unit() : 1.0f;
        waypoints.Each([&](const std::string&, const std::string&, const abi::WorldWaypoint& point) {
            const glm::dvec3 way = glm::dvec3(point.x, point.y, point.z) - in.camera;
            const double distance = glm::length(way);
            const float alpha = scene::WaypointAlpha(distance, point.maxDistance);
            // Nearer to the eye it looks the same, and the far plane cannot cut it off.
            constexpr double kNearest = 0.3, kShownAt = 16.0;
            const double shown = std::min(distance, kShownAt);
            const float depth = static_cast<float>(glm::dot(glm::dvec3(front), way) / distance * shown);
            if (distance < kNearest || alpha <= 0 || depth < 0.1f)
                return;
            const float pixel = in.pixelScale * depth * guiScale; // of the interface, in blocks
            const uint32_t argb = point.color ? point.color : 0xFFFFFFFFu;
            const float own = argb >> 24 ? static_cast<float>(argb >> 24) / 255.0f : 1.0f;
            const uint32_t ink = (mods::RendererColour(argb) & 0xFFFFFFu) |
                                 static_cast<uint32_t>(std::lround(own * alpha * 255.0f)) << 24;
            const glm::dvec3 at = in.camera + way / distance * shown;

            FrameIn::ModMesh mark;
            mark.origin = at;
            mark.depthTest = false;
            mark.texture = point.icon.empty() ? 0 : ImageFor(*host.deps.renderer, point.icon);
            const auto add = [&](float x, float y, float u, float v, uint32_t color) {
                const glm::vec3 p = (right * x + up * y) * pixel;
                mark.vertices.push_back({p.x, p.y, p.z, color, u, v});
            };
            const auto quad = [&](const float (&corners)[4][2], uint32_t color) {
                for (const int i : {0, 1, 2, 0, 2, 3})
                    add(corners[i][0], corners[i][1], i == 1 || i == 2 ? 1.0f : 0.0f, i >= 2 ? 1.0f : 0.0f,
                        color);
            };
            constexpr float kIcon = 6, kMark = 4, kEdge = 1.4f;
            if (mark.texture) {
                quad({{-kIcon, kIcon}, {kIcon, kIcon}, {kIcon, -kIcon}, {-kIcon, -kIcon}}, ink);
            } else {
                const float wide = kMark + kEdge;
                quad({{0, wide}, {wide, 0}, {0, -wide}, {-wide, 0}}, ink & 0xFF000000u);
                quad({{0, kMark}, {kMark, 0}, {0, -kMark}, {-kMark, 0}}, ink);
            }
            host.modFrameMeshes.push_back(std::move(mark));

            std::string label = point.label;
            if (point.showDistance)
                label += (label.empty() ? "" : " ") + std::to_string(std::lround(distance)) + " m";
            if (label.empty())
                return;
            constexpr float kLabelPixel = 0.025f, kAbove = 11;
            auto& text = texts.emplace_back();
            text.label.text = std::move(label);
            text.label.at = at + glm::dvec3(up * (kAbove * pixel));
            text.label.scale = pixel / kLabelPixel;
            text.label.colour = ink;
            text.label.background = static_cast<uint32_t>(std::lround(alpha * 96.0f)) << 24;
            text.label.depthTest = false;
        });
        if (texts.empty())
            return;
        // The texts of the actors area stay in front of these.
        if (in.modTexts)
            texts.insert(texts.begin(), in.modTexts->begin(), in.modTexts->end());
        in.modTexts = &texts;
    }

    void ModHost::PrepareModScene(entity::EntityRenderer::FrameIn& in) {
        if (!sceneArea || !deps.renderer || !modLevel)
            return;
        auto& state = *sceneArea;
        std::lock_guard lock(state.mutex);
        if (state.decals.Empty() && state.waypoints.Empty() && state.images.empty())
            return;
        state.ShowDecals(*this, in);
        state.ShowWaypoints(*this, in);
        state.DropUnusedImages(*deps.renderer);
        if (!modFrameMeshes.empty())
            in.modMeshes = &modFrameMeshes;
    }
}
