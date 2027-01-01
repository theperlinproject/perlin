#include "client/screen/screens/WorldVolumeView.hpp"

#include "client/systems/entity/BlockEntityView.hpp"
#include "world/level/block/BlockPalette.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <utility>

namespace perlin::screen {
    namespace {
        constexpr int kMaxVolumes = 32;
        constexpr int kMaxActors = 128;
        constexpr auto kAnimateEvery = std::chrono::milliseconds(100);
        constexpr auto kCheckEvery = std::chrono::milliseconds(250);
        constexpr auto kKeepFor = std::chrono::seconds(2);
        // The interface draws between -1000 and 1000 pixels in front of the screen.
        constexpr float kDepth = 900.0f, kFarDepth = -999.0f;

        uint64_t StateOf(const WorldVolumeView::Frame& frame, const ui::WorldVolume& volume,
                         const BlockLibrary& library) {
            uint64_t state = 14695981039346656037ull;
            const auto add = [&](uint64_t value) {
                state = (state ^ value) * 1099511628211ull;
            };
            add(frame.level.clearCounter.load());
            add(library.CacheIdentity());
            add(MesherBlockRemapEpoch());
            add(static_cast<uint64_t>(frame.levelRenderer.Lighting()));
            for (int z = volume.lo.z >> 4; z <= (volume.hi.z - 1) >> 4; ++z)
                for (int x = volume.lo.x >> 4; x <= (volume.hi.x - 1) >> 4; ++x)
                    add(frame.level.AreaVersion(x, z));
            return state;
        }

        void Clip(UiDraw& draw, const std::array<int, 4>& clip) {
            draw.scissor = true;
            std::ranges::copy(clip, draw.scissorRect);
        }

        // Puts the depth of a rectangle back to the end of the picture, for models that come after others.
        void ResetDepth(RenderContext& renderer, const std::array<int, 4>& clip, UiLayer layer) {
            const float left = static_cast<float>(clip[0]), top = static_cast<float>(clip[1]);
            const float right = left + static_cast<float>(clip[2]),
                        bottom = top + static_cast<float>(clip[3]);
            constexpr uint32_t white = 0xFFFFFFFFu;
            const UiVertex corners[] = {{left, top, kFarDepth, white, 0, 0},
                                        {right, top, kFarDepth, white, 1, 0},
                                        {right, bottom, kFarDepth, white, 1, 1},
                                        {left, bottom, kFarDepth, white, 0, 1}};
            constexpr uint32_t indices[] = {0, 1, 2, 0, 2, 3};
            UiDraw draw;
            draw.mesh = renderer.UiCreateFrameMesh(corners, static_cast<uint32_t>(std::size(corners)),
                                                   indices, static_cast<uint32_t>(std::size(indices)));
            if (!draw.mesh)
                return;
            draw.depth = draw.depthWrite = true;
            draw.depthFunc = DepthFunc::Always;
            draw.colorWrite = draw.alphaWrite = false;
            Clip(draw, clip);
            renderer.UiSubmit(layer, draw);
            renderer.UiDestroyMesh(draw.mesh);
        }

        void PaintBlocks(RenderContext& renderer, uint32_t mesh, uint32_t texture,
                         const BlockPicture& picture, BlockSheet::Alpha alpha, const glm::mat4& model,
                         const std::array<int, 4>& clip, UiLayer layer) {
            const auto range = picture.ranges[static_cast<size_t>(alpha)];
            if (!mesh || !texture || !range.count)
                return;
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = texture;
            draw.firstIndex = range.first;
            draw.indexCount = range.count;
            std::copy_n(glm::value_ptr(model), 16, draw.model);
            draw.premultiplied = false;
            draw.blend = alpha == BlockSheet::Alpha::Blended ? 1 : 0;
            draw.alphaCutoff = alpha == BlockSheet::Alpha::Cutout ? 0.5f : 0.0f;
            draw.depth = true;
            draw.depthWrite = alpha != BlockSheet::Alpha::Blended;
            Clip(draw, clip);
            renderer.UiSubmit(layer, draw);
        }

        bool Inside(const ui::WorldVolume& volume, const glm::dvec3& feet, std::pair<float, float> box) {
            const double half = box.first * 0.5;
            const glm::dvec3 lo = feet - glm::dvec3(half, 0.0, half);
            const glm::dvec3 hi = feet + glm::dvec3(half, box.second, half);
            const glm::dvec3 from(volume.lo), to(volume.hi);
            return lo.x < to.x && hi.x > from.x && lo.y < to.y && hi.y > from.y && lo.z < to.z &&
                   hi.z > from.z;
        }
    }

    WorldVolumeView::Shown* WorldVolumeView::Find(const ui::WorldVolume& volume) {
        const auto known = std::ranges::find_if(volumes, [&](const Shown& shown) {
            return shown.volume.lo == volume.lo && shown.volume.hi == volume.hi;
        });
        if (known != volumes.end())
            return &*known;
        if (volumes.size() >= static_cast<size_t>(kMaxVolumes))
            return nullptr;
        auto& added = volumes.emplace_back();
        added.volume = volume;
        return &added;
    }

    void WorldVolumeView::DrawTiles(const Shown& shown, const BlockLibrary& library, BlockSheet& sheet) {
        std::vector<uint8_t> pixels;
        for (size_t i = 0; i < shown.picture.tiles.size(); ++i) {
            const auto& tile = shown.picture.tiles[i];
            if (library.CurrentPixels(tile.tile, pixels))
                sheet.Draw(i, pixels, library.OwnTilePx(), tile.alpha);
        }
    }

    void WorldVolumeView::Free(Shown& shown, RenderContext& renderer) {
        if (shown.mesh)
            renderer.UiDestroyMesh(shown.mesh);
        if (shown.texture)
            renderer.UiDestroyTexture(shown.texture);
        shown.mesh = shown.texture = 0;
    }

    void WorldVolumeView::Upload(Shown& shown, Frame& frame) {
        std::copy_n(frame.lightmap, kLightmapBytes, shown.lightmap.begin());
        const auto vertices = shown.picture.Vertices(shown.sheet, shown.lightmap.data());
        const auto& indices = shown.picture.indices;
        if (vertices.empty())
            return;
        const auto vertexCount = static_cast<uint32_t>(vertices.size());
        const auto indexCount = static_cast<uint32_t>(indices.size());
        if (shown.mesh &&
            frame.renderer.UiUpdateMesh(shown.mesh, vertices.data(), vertexCount, indices.data(), indexCount))
            return;
        if (shown.mesh)
            frame.renderer.UiDestroyMesh(shown.mesh);
        shown.mesh = frame.renderer.UiCreateMesh(vertices.data(), vertexCount, indices.data(), indexCount);
    }

    void WorldVolumeView::MakeSheet(Shown& shown, Frame& frame, float pixelsPerBlock) {
        const BlockLibrary& library = frame.levelRenderer.Blocks();
        Free(shown, frame.renderer);
        shown.pixelsPerBlock = pixelsPerBlock;
        shown.animatedAt = frame.now;
        shown.sheet = {};
        if (shown.picture.tiles.empty())
            return;
        shown.sheet = BlockSheet(shown.picture.tiles.size(), library.OwnTilePx(), pixelsPerBlock);
        DrawTiles(shown, library, shown.sheet);
        shown.texture = frame.renderer.UiCreateTexture(shown.sheet.side, shown.sheet.side,
                                                       shown.sheet.pixels.data(), false);
        Upload(shown, frame);
    }

    void WorldVolumeView::Update(Shown& shown, Frame& frame, float pixelsPerBlock) {
        // The steps keep a menu that grows from making a texture in every frame.
        const float wanted = static_cast<float>(
            std::bit_ceil(static_cast<unsigned>(std::clamp(std::ceil(pixelsPerBlock), 1.0f, 1024.0f))));
        const bool first = shown.checkedAt == Clock::time_point{};
        // Taking a picture can light a chunk. One in a frame is enough.
        if ((first || frame.now - shown.checkedAt >= kCheckEvery) && !taken) {
            const auto library = frame.levelRenderer.LiveBlocks();
            if (!library->Ready() || !frame.levelRenderer.TexturesLoaded())
                return;
            shown.checkedAt = frame.now;
            const uint64_t state = StateOf(frame, shown.volume, *library);
            if (!shown.taken || state != shown.state) {
                ++taken;
                const auto tints = frame.levelRenderer.LiveTints();
                auto picture =
                    BlockPicture::Take(frame.level, {shown.volume.lo, shown.volume.hi}, *library, tints.get(),
                                       frame.levelRenderer.Lighting(), ui::WorldVolume::TowardsViewer());
                // Without its chunks the game shows no blocks either, but keep the ones that were there.
                if (picture) {
                    shown.picture = std::move(*picture);
                    shown.state = state;
                    shown.taken = true;
                    MakeSheet(shown, frame, std::max(wanted, shown.pixelsPerBlock));
                    return;
                }
            }
        }
        if (!shown.taken || shown.picture.tiles.empty())
            return;
        const bool due = frame.now - shown.animatedAt >= kAnimateEvery;
        // The renderer drops every texture when it starts again.
        const bool lost =
            due && frame.renderer.UiTextureState(shown.texture) == RenderContext::UiTextureStatus::Missing;
        if (lost || wanted > shown.pixelsPerBlock) {
            MakeSheet(shown, frame, std::max(wanted, shown.pixelsPerBlock));
            return;
        }
        if (due) {
            shown.animatedAt = frame.now;
            BlockSheet next = shown.sheet;
            DrawTiles(shown, frame.levelRenderer.Blocks(), next);
            if (next.pixels != shown.sheet.pixels &&
                frame.renderer.UiUpdateTexture(shown.texture, 0, 0, next.side, next.side, next.pixels.data(),
                                               next.side * 4))
                shown.sheet = std::move(next);
        }
        if (!std::equal(shown.lightmap.begin(), shown.lightmap.end(), frame.lightmap))
            Upload(shown, frame);
    }

    void WorldVolumeView::PaintActors(const ui::WorldVolume& volume, Frame& frame,
                                      const entity::EntityRenderer::MenuScene& scene) {
        if (!volume.entities && !volume.players)
            return;
        const auto paint = [&](const entity::Entity& actor) {
            if (actorsLeft <= 0 || !(actor.isPlayer ? volume.players : volume.entities) ||
                !Inside(volume, actor.pos, frame.entityRenderer.HitBox(actor)))
                return;
            --actorsLeft;
            frame.entityRenderer.RenderInMenu(actor, frame.actorFrame, scene);
        };
        for (const entity::Entity& actor : frame.actors)
            paint(actor);
        if (frame.self)
            paint(*frame.self);
    }

    void WorldVolumeView::Paint(Frame& frame, const ui::UiBackend::VolumeDraw& draw) {
        // Half of a model lets its other side through, so a menu that fades shows all of it or nothing.
        if (draw.opacity < 0.5f || (draw.layer != UiLayer::Gui && draw.layer != UiLayer::Top))
            return;
        const int left = std::max(draw.clip[0], 0), top = std::max(draw.clip[1], 0);
        const int right = std::min(draw.clip[0] + draw.clip[2], frame.width);
        const int bottom = std::min(draw.clip[1] + draw.clip[3], frame.height);
        if (right <= left || bottom <= top || painted >= kMaxVolumes)
            return;
        const auto volume = ui::WorldVolume::FromKey(draw.key);
        if (!volume)
            return;
        Shown* shown = Find(*volume);
        if (!shown)
            return;
        if (!painted++)
            actorsLeft = kMaxActors;
        shown->drawnAt = frame.now;

        glm::mat4 toPixels = glm::make_mat4(draw.model);
        const float unit = glm::length(glm::vec3(toPixels[0]));
        const float smaller = std::min(draw.rect.w, draw.rect.h) * unit;
        if (!(smaller >= 1.0f) || !std::isfinite(smaller))
            return;
        // An actor can stick out of the volume, so leave as much room again in front and behind.
        toPixels[2] = glm::vec4(0, 0, unit * std::min(1.0f, kDepth / smaller), 0);
        const glm::mat4 model =
            toPixels * volume->ToControl(draw.rect.x, draw.rect.y, draw.rect.w, draw.rect.h);

        entity::EntityRenderer::MenuScene scene;
        scene.toScreen = model;
        scene.origin = glm::dvec3(volume->lo);
        scene.clip = {left, top, right - left, bottom - top};
        scene.layer = draw.layer;
        constexpr double viewerDistance = 16.0;
        const glm::dvec3 middle = (glm::dvec3(volume->lo) + glm::dvec3(volume->hi)) * 0.5;
        frame.actorFrame.camera = middle + glm::dvec3(ui::WorldVolume::TowardsViewer()) * viewerDistance;

        ResetDepth(frame.renderer, scene.clip, draw.layer);
        const auto blocks = [&](BlockSheet::Alpha alpha) {
            if (volume->blocks)
                PaintBlocks(frame.renderer, shown->mesh, shown->texture, shown->picture, alpha, model,
                            scene.clip, draw.layer);
        };
        if (volume->blocks) {
            Update(*shown, frame, volume->Scale(draw.rect.w, draw.rect.h) * unit);
            blocks(BlockSheet::Alpha::Opaque);
            blocks(BlockSheet::Alpha::Cutout);
            blockEntityDraws.clear();
            entity::BuildBlockEntityDraws(
                shown->picture.specials, frame.blockEntities, BlockPalette::Instance(), frame.shulkerLid,
                frame.actorFrame.partialTick, frame.actorFrame.camera, blockEntityDraws);
            if (!blockEntityDraws.empty())
                frame.entityRenderer.RenderBlockEntities(blockEntityDraws, frame.actorFrame, &scene);
        }
        PaintActors(*volume, frame, scene);
        blocks(BlockSheet::Alpha::Blended);
        ResetDepth(frame.renderer, scene.clip, draw.layer);
    }

    void WorldVolumeView::EndFrame(RenderContext& renderer, Clock::time_point now) {
        painted = taken = 0;
        const auto unused = [&](const Shown& shown) {
            return now - shown.drawnAt >= kKeepFor;
        };
        for (Shown& shown : volumes)
            if (unused(shown))
                Free(shown, renderer);
        std::erase_if(volumes, unused);
    }
}
