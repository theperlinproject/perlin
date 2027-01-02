#include "client/ui/PanoramaBackdrop.hpp"
#include "client/systems/resources/ServerPacks.hpp"
#include "client/systems/resources/TexturePack.hpp"
#include "client/systems/sprites/UiAssets.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace perlin::ui {
    bool PanoramaBackdrop::Draw(int fbW, int fbH, bool wantBlurred) {
        drawn = false;
        if (!renderer)
            return false;
        const auto now = Clock::now();
        const uint64_t stamp = (texturePack.Generation() << 32) ^ serverPacks.Generation();
        if (stamp != packStamp || assetRoot != assets.VanillaRoot()) {
            // Keep the current sharp and blurred faces on screen until the new pack's faces are
            // ready: destroying them first made the next frame wait for a decode and blur.
            packStamp = stamp;
            assetRoot = assets.VanillaRoot();
            ++assetRevision;
            facesStale = true;
            blurKey = -1;
            retryAt = {};
            blurRetryAt = {};
            ClearFaces(sharp.staged);
            ClearFaces(blurred.staged);
        }
        using Status = RenderContext::UiTextureStatus;
        if (sharp.active[0] && FaceStatus(sharp.active) == Status::Missing)
            ClearFaces(sharp.active);
        if (blurred.active[0] && FaceStatus(blurred.active) == Status::Missing) {
            ClearFaces(blurred.active);
            blurKey = -1;
        }
        PollFaces(now);
        const bool wantBlur = wantBlurred && options.menuBlur > 0;
        if (options.menuBlur > 0 && (sharp.active[0] || wantBlur))
            PollBlurred(fbH, wantBlur, now);
        const auto& faceTextures =
            wantBlur && FaceStatus(blurred.active) == Status::Ready ? blurred.active : sharp.active;
        if (FaceStatus(faceTextures) != Status::Ready)
            return false;
        const double seconds = std::chrono::duration<double>(now - clock).count();
        ui::PanoramaFace faces[6];
        // It fills the screen behind a page that keeps away from the edges.
        int width = 0, height = 0;
        renderer->FramebufferSize(width, height);
        if (width <= 0 || height <= 0) {
            width = fbW;
            height = fbH;
        }
        ui::BuildPanorama(ui::PanoramaViewAt(seconds), width, height, faces);
        std::vector<UiVertex> vertices;
        for (int i = 0; i < 6; i++) {
            const ui::PanoramaFace& f = faces[i];
            if (f.indices.empty())
                continue;
            vertices.clear();
            vertices.reserve(f.vertices.size());
            for (const ui::PanoramaVertex& v : f.vertices)
                vertices.push_back({v.x, v.y, 0.0f, 0xFFFFFFFFu, v.u, v.v});
            const uint32_t mesh =
                renderer->UiCreateFrameMesh(vertices.data(), static_cast<uint32_t>(vertices.size()),
                                            f.indices.data(), static_cast<uint32_t>(f.indices.size()));
            if (!mesh)
                continue;
            UiDraw draw;
            draw.mesh = mesh;
            draw.texture = faceTextures[i];
            draw.premultiplied = true;
            draw.wholeScreen = true;
            renderer->UiSubmit(UiLayer::Gui, draw);
            renderer->UiDestroyMesh(mesh);
            drawn = true;
        }
        return drawn;
    }

    PanoramaBackdrop::Images PanoramaBackdrop::DecodeFaces(const std::string& root) {
        Images images;
        for (size_t i = 0; i < images.size(); ++i) {
            Texture texture;
            if (!UiAssets::DecodeDetached(root, "textures/ui/panorama_" + std::to_string(i), texture) ||
                texture.width <= 0 || texture.height <= 0)
                return {};
            images[i] = {texture.width, texture.height, std::move(texture.pixels)};
        }
        return images;
    }

    void PanoramaBackdrop::ClearFaces(Textures& faces) {
        for (uint32_t& id : faces) {
            if (id)
                renderer->UiDestroyTexture(id);
            id = 0;
        }
    }

    bool PanoramaBackdrop::StageFaces(FaceSet& set, const Images& images) {
        for (size_t i = 0; i < images.size(); ++i) {
            const auto& image = images[i];
            set.staged[i] = renderer->UiCreateTexture(image.width, image.height, image.rgba.data(), true);
            if (!set.staged[i]) {
                ClearFaces(set.staged);
                return false;
            }
        }
        return true;
    }

    RenderContext::UiTextureStatus PanoramaBackdrop::FaceStatus(const Textures& faces) {
        using Status = RenderContext::UiTextureStatus;
        Status result = Status::Ready;
        for (uint32_t id : faces) {
            const auto status = renderer->UiTextureState(id);
            if (status == Status::Missing)
                return status;
            if (status == Status::Pending)
                result = status;
        }
        return result;
    }

    RenderContext::UiTextureStatus PanoramaBackdrop::PublishFaces(FaceSet& set) {
        using Status = RenderContext::UiTextureStatus;
        const auto status = FaceStatus(set.staged);
        if (status == Status::Ready) {
            ClearFaces(set.active);
            set.active.swap(set.staged);
        } else if (status == Status::Missing) {
            ClearFaces(set.staged);
        }
        return status;
    }

    void PanoramaBackdrop::PollFaces(TimePoint now) {
        using Status = RenderContext::UiTextureStatus;
        if (sharp.staged[0]) {
            const auto status = PublishFaces(sharp);
            if (status == Status::Ready && !clock.time_since_epoch().count())
                clock = now;
            if (status != Status::Missing)
                return;
            facesStale = true;
        }
        if (!faceJob.valid() && (facesStale || !sharp.active[0]) && now >= retryAt) {
            retryAt = now + std::chrono::milliseconds(150);
            faceJobStamp = assetRevision;
            facesStale = false;
            faceJob = std::async(std::launch::async, DecodeFaces, assetRoot);
        }
        if (!faceJob.valid() ||
            (sharp.active[0] && faceJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
            return;
        const Images faces = faceJob.get();
        if (faceJobStamp != assetRevision)
            return;
        if (faces[0].width <= 0)
            ClearFaces(sharp.active);
        else
            facesStale = !StageFaces(sharp, faces);
    }

    void PanoramaBackdrop::PollBlurred(int fbH, bool wait, TimePoint now) {
        using Status = RenderContext::UiTextureStatus;
        if (blurred.staged[0]) {
            const auto status = PublishFaces(blurred);
            if (status == Status::Pending)
                return;
            if (status == Status::Ready) {
                blurKey = blurJobKey;
                Log("ui", "blurred panorama ready, radius {}", blurKey);
            }
        }
        const int radius = ui::PanoramaBlurRadius(options.menuBlur, 512, fbH);
        if (!blurJob.valid() && radius != blurKey && now >= blurRetryAt) {
            blurRetryAt = now + std::chrono::milliseconds(150);
            blurJobKey = radius;
            blurJobStamp = assetRevision;
            blurJob = std::async(std::launch::async, [radius, root = assetRoot] {
                auto decoded = DecodeFaces(root);
                if (decoded[0].width <= 0)
                    return Images{};
                PanoramaImage source[6];
                int size = 512;
                for (int i = 0; i < 6; i++) {
                    source[i] = std::move(decoded[static_cast<size_t>(i)]);
                    size = std::min(size, std::max(source[i].width, source[i].height));
                }
                PanoramaImage result[6];
                if (!ui::BlurPanorama(source, size, std::max(1, radius * size / 512), result))
                    return Images{};
                std::move(std::begin(result), std::end(result), decoded.begin());
                return decoded;
            });
        }
        if (!blurJob.valid() || (!(wait && !blurred.active[0]) &&
                                 blurJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
            return;
        const Images faces = blurJob.get();
        if (blurJobStamp != assetRevision)
            return;
        if (faces[0].width <= 0) {
            ClearFaces(blurred.active);
            blurKey = -1;
        } else
            StageFaces(blurred, faces);
    }
}
