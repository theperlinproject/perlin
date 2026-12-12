#include "client/features/mods/ModsInternal.hpp"
#include "client/features/mods/ModHost.hpp"

#include "client/systems/mods/ModManager.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace perlin {
    void ModHost::DrawModGfx(int fbW, int fbH, bool hudBand) {
        auto& mm = deps.manager;
        if (!deps.renderer)
            return;

        if (hudBand) {
            std::unordered_set<std::string> seen;
            for (const mods::GfxTexture& t : mm.GfxTextures()) {
                if (!t.rgba ||
                    t.rgba->size() != static_cast<size_t>(t.width) * static_cast<size_t>(t.height) * 4)
                    continue;
                const std::string key = t.plugin + "/" + std::to_string(t.id);
                seen.insert(key);
                ModGfxTexture& slot = modGfxTextures[key];
                if (slot.gpu == 0 || slot.version != t.version) {
                    const bool partial = slot.gpu != 0 && slot.version == t.rectFrom &&
                                         slot.width == t.width && slot.height == t.height &&
                                         slot.linear == t.linear && t.rx1 > t.rx0 && t.ry1 > t.ry0;
                    bool updated =
                        partial &&
                        deps.renderer->UiUpdateTexture(
                            slot.gpu, t.rx0, t.ry0, t.rx1 - t.rx0, t.ry1 - t.ry0,
                            t.rgba->data() + (static_cast<size_t>(t.ry0) * t.width + t.rx0) * 4, t.width * 4);
                    if (!updated && slot.gpu && slot.width == t.width && slot.height == t.height &&
                        slot.linear == t.linear)
                        updated = deps.renderer->UiUpdateTexture(slot.gpu, 0, 0, t.width, t.height,
                                                                 t.rgba->data(), t.width * 4);
                    if (!updated) {
                        if (slot.gpu)
                            deps.renderer->UiDestroyTexture(slot.gpu);
                        slot.gpu =
                            deps.renderer->UiCreateTexture(t.width, t.height, t.rgba->data(), t.linear);
                        slot.width = t.width;
                        slot.height = t.height;
                        slot.linear = t.linear;
                    }
                    slot.version = t.version;
                }
            }
            for (auto it = modGfxTextures.begin(); it != modGfxTextures.end();) {
                if (seen.contains(it->first)) {
                    ++it;
                    continue;
                }
                if (it->second.gpu)
                    deps.renderer->UiDestroyTexture(it->second.gpu);
                it = modGfxTextures.erase(it);
            }
        }
        if (hudBand)
            modGfxLayerSnapshot = mm.GfxLayers();
        const auto& layers = modGfxLayerSnapshot;
        // Remove stale resources even when a layer changes between HUD and screen bands.
        if (hudBand) {
            std::unordered_set<std::string> live;
            for (const auto& layer : layers)
                live.insert(layer.plugin + "/" + layer.name);
            for (auto it = modGfxCache.begin(); it != modGfxCache.end();) {
                if (!live.contains(it->first)) {
                    if (it->second.mesh)
                        deps.renderer->UiDestroyMesh(it->second.mesh);
                    it = modGfxCache.erase(it);
                } else
                    ++it;
            }
        }
        if (fbW <= 0 || fbH <= 0 || deps.replayHidesHud())
            return;
        for (const auto& layer : layers) {
            if ((layer.z < abi::kGfxScreenZ) != hudBand || !layer.visible || !layer.data)
                continue;
            auto& cached = modGfxCache[layer.plugin + "/" + layer.name];
            if (cached.serial != layer.serial || cached.streaming != layer.streaming) {
                mods::gfx_detail::Geometry next;
                if (!mods::gfx_detail::Decode(*layer.data, &next))
                    continue;
                if (cached.mesh) {
                    const bool reuse =
                        !layer.streaming && !next.vertices.empty() && !next.indices.empty() &&
                        deps.renderer->UiUpdateMesh(
                            cached.mesh, next.vertices.data(), static_cast<uint32_t>(next.vertices.size()),
                            next.indices.data(), static_cast<uint32_t>(next.indices.size()));
                    if (reuse) {
                        std::vector<UiVertex>().swap(next.vertices);
                        std::vector<uint32_t>().swap(next.indices);
                    } else {
                        deps.renderer->UiDestroyMesh(cached.mesh);
                        cached.mesh = 0;
                    }
                }
                cached.geometry = std::move(next);
                cached.serial = layer.serial;
                cached.streaming = layer.streaming;
            }
            auto& g = cached.geometry;
            if (g.ranges.empty())
                continue;
            uint32_t mesh = cached.mesh;
            if (!mesh) {
                if (g.vertices.empty() || g.indices.empty())
                    continue;
                const auto vc = static_cast<uint32_t>(g.vertices.size()),
                           ic = static_cast<uint32_t>(g.indices.size());
                if (layer.streaming)
                    mesh = deps.renderer->UiCreateFrameMesh(g.vertices.data(), vc, g.indices.data(), ic);
                else {
                    mesh = deps.renderer->UiCreateMesh(g.vertices.data(), vc, g.indices.data(), ic);
                    if (mesh) {
                        cached.mesh = mesh;
                        // The static GPU mesh owns its own backing; keep only draw ranges.
                        std::vector<UiVertex>().swap(g.vertices);
                        std::vector<uint32_t>().swap(g.indices);
                    }
                }
            }
            if (!mesh)
                continue;
            for (const auto& range : g.ranges) {
                const int x0 =
                    mods::gfx_detail::ClipEdge(range.clip[0], layer.scaleX, layer.translateX, fbW, false);
                const int y0 =
                    mods::gfx_detail::ClipEdge(range.clip[1], layer.scaleY, layer.translateY, fbH, false);
                const int x1 =
                    mods::gfx_detail::ClipEdge(range.clip[2], layer.scaleX, layer.translateX, fbW, true);
                const int y1 =
                    mods::gfx_detail::ClipEdge(range.clip[3], layer.scaleY, layer.translateY, fbH, true);
                if (x1 <= x0 || y1 <= y0)
                    continue;
                UiDraw draw;
                draw.mesh = mesh;
                draw.firstIndex = range.first;
                draw.indexCount = range.count;
                if (range.texture) {
                    const auto it = modGfxTextures.find(layer.plugin + "/" + std::to_string(range.texture));
                    if (it != modGfxTextures.end())
                        draw.texture = it->second.gpu;
                }
                draw.model[0] = layer.scaleX;
                draw.model[5] = layer.scaleY;
                draw.model[12] = layer.translateX;
                draw.model[13] = layer.translateY;
                draw.premultiplied = false;
                draw.blend = 1;
                draw.scissor = true;
                draw.scissorRect[0] = x0;
                draw.scissorRect[1] = y0;
                draw.scissorRect[2] = x1 - x0;
                draw.scissorRect[3] = y1 - y0;
                deps.renderer->UiSubmit(hudBand ? UiLayer::Gui : UiLayer::Top, draw);
            }
        }
    }
}
