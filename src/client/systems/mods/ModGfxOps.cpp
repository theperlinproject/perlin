#include "client/systems/mods/ModInternal.hpp"
#include "client/systems/mods/GfxGeometry.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <expected>
#include <iostream>
#include <random>
#include <set>
#include "util/Log.hpp"

namespace perlin::mods {

    namespace {
        abi::GfxLayerInfo LayerInfo(const GfxLayer& layer) {
            return {{layer.name, layer.z, layer.visible, layer.streaming, layer.translateX, layer.translateY,
                     layer.scaleX, layer.scaleY},
                    layer.data ? layer.data->size() : 0,
                    layer.serial};
        }
    }

    void ModManager::RegisterGfxOps() {
        Register(abi::Op::GfxImageLoad, [this](CallContext&, abi::Reader& r, abi::Writer& w) {
            const std::string path = r.str();
            if (!r.Ok() || path.empty() || path.contains(".."))
                return abi::Status::BadArguments;
            ImageLoader loader;
            {
                std::lock_guard lock(mutex);
                loader = imageLoader;
            }
            if (!loader)
                return abi::Status::Unavailable;
            int width = 0, height = 0;
            std::vector<uint8_t> rgba;
            if (!loader(path, width, height, rgba) || width <= 0 || height <= 0 ||
                width > static_cast<int32_t>(abi::kGfxMaxTextureSide) ||
                height > static_cast<int32_t>(abi::kGfxMaxTextureSide) ||
                rgba.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * 4)
                return abi::Status::NotFound;
            w.put<int32_t>(width).put<int32_t>(height).bytes(rgba.data(), rgba.size());
            return abi::Status::Ok;
        });

        Register(abi::Op::GfxTextureCreate, [this](CallContext& ctx, abi::Reader& r, abi::Writer& w) {
            const int32_t width = r.get<int32_t>(), height = r.get<int32_t>();
            const bool linear = r.boolean();
            std::vector<uint8_t> rgba = r.bytes();
            if (!r.Ok() || width <= 0 || height <= 0 ||
                width > static_cast<int32_t>(abi::kGfxMaxTextureSide) ||
                height > static_cast<int32_t>(abi::kGfxMaxTextureSide) ||
                rgba.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * 4)
                return abi::Status::BadArguments;
            std::lock_guard lock(mutex);
            auto* mod = static_cast<Plugin*>(ctx.user);
            if (mod->reg.textures.size() >= abi::kGfxMaxTextures ||
                mod->reg.textureBytes + rgba.size() > abi::kGfxMaxTextureBytes)
                return abi::Status::Failed;
            const uint32_t id = mod->reg.nextTexture++;
            Plugin::Registrations::Tex tex;
            tex.w = width;
            tex.h = height;
            tex.linear = linear;
            tex.version = ++gfxVersion;
            mod->reg.textureBytes += rgba.size();
            tex.rgba = std::make_shared<std::vector<uint8_t>>(std::move(rgba));
            mod->reg.textures[id] = std::move(tex);
            w.put<uint32_t>(id);
            return abi::Status::Ok;
        });

        Register(abi::Op::GfxTextureUpdate, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const uint32_t id = r.get<uint32_t>();
            const int32_t x = r.get<int32_t>(), y = r.get<int32_t>(), width = r.get<int32_t>(),
                          height = r.get<int32_t>();
            std::vector<uint8_t> rgba = r.bytes();
            if (!r.Ok() || width <= 0 || height <= 0 || x < 0 || y < 0 ||
                rgba.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * 4)
                return abi::Status::BadArguments;
            std::lock_guard lock(mutex);
            auto* mod = static_cast<Plugin*>(ctx.user);
            const auto it = mod->reg.textures.find(id);
            if (it == mod->reg.textures.end())
                return abi::Status::NotFound;
            Plugin::Registrations::Tex& tex = it->second;
            if (static_cast<int64_t>(x) + width > tex.w || static_cast<int64_t>(y) + height > tex.h)
                return abi::Status::BadArguments;
            const size_t rowBytes = static_cast<size_t>(width) * 4;
            const size_t texPitch = static_cast<size_t>(tex.w) * 4;
            bool changed = false;
            for (int32_t row = 0; row < height && !changed; ++row)
                changed =
                    std::memcmp(tex.rgba->data() + static_cast<size_t>(y + row) * texPitch + size_t(x) * 4,
                                rgba.data() + static_cast<size_t>(row) * rowBytes, rowBytes) != 0;
            if (!changed)
                return abi::Status::Ok;
            std::vector<uint8_t>* target = nullptr;
            if (tex.rgba && tex.rgba.use_count() == 1) {
                target = tex.rgba.get();
            } else {
                auto copy = std::make_shared<std::vector<uint8_t>>(*tex.rgba);
                target = copy.get();
                tex.rgba = std::move(copy);
            }
            for (int32_t row = 0; row < height; row++)
                std::memcpy(target->data() + (static_cast<size_t>(y + row) * static_cast<size_t>(tex.w) +
                                              static_cast<size_t>(x)) *
                                                 4,
                            rgba.data() + static_cast<size_t>(row) * static_cast<size_t>(width) * 4,
                            static_cast<size_t>(width) * 4);
            if (tex.rx1 <= tex.rx0 || tex.ry1 <= tex.ry0) {
                tex.rx0 = x;
                tex.ry0 = y;
                tex.rx1 = x + width;
                tex.ry1 = y + height;
            } else {
                tex.rx0 = std::min(tex.rx0, x);
                tex.ry0 = std::min(tex.ry0, y);
                tex.rx1 = std::max(tex.rx1, x + width);
                tex.ry1 = std::max(tex.ry1, y + height);
            }
            tex.version = ++gfxVersion;
            return abi::Status::Ok;
        });

        Register(abi::Op::GfxTextureDestroy, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const uint32_t id = r.get<uint32_t>();
            if (!r.Ok())
                return abi::Status::BadArguments;
            std::lock_guard lock(mutex);
            auto* mod = static_cast<Plugin*>(ctx.user);
            const auto it = mod->reg.textures.find(id);
            if (it == mod->reg.textures.end())
                return abi::Status::NotFound;
            mod->reg.textureBytes -=
                std::min<uint64_t>(mod->reg.textureBytes, it->second.rgba ? it->second.rgba->size() : 0);
            mod->reg.textures.erase(it);
            return abi::Status::Ok;
        });

        Register(abi::Op::GfxSubmit, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const std::string name = r.str();
            const int32_t z = r.get<int32_t>();
            const auto blob = r.bytes_view();
            if (!r.Ok() || r.Remaining() || name.empty() || name.size() > 64 ||
                blob.size() > abi::kGfxMaxBytes)
                return abi::Status::BadArguments;
            auto* mod = static_cast<Plugin*>(ctx.user);
            {
                std::lock_guard lock(mutex);
                auto& layers = mod->reg.gfxLayers;
                const auto previous = layers.find(name);
                if (previous == layers.end() && layers.size() >= abi::kGfxMaxLayers)
                    return abi::Status::Failed;
                if (previous != layers.end() && previous->second.data &&
                    std::ranges::equal(*previous->second.data, blob)) {
                    previous->second.z = z;
                    ++mod->reg.gfxUnchanged;
                    return abi::Status::Ok;
                }
            }
            // The guest is suspended inside the import; this borrowed view stays
            // valid until return. Do expensive validation outside the manager lock.
            if (!gfx_detail::Decode(blob))
                return abi::Status::BadArguments;
            auto data = std::make_shared<const std::vector<uint8_t>>(blob.begin(), blob.end());
            std::lock_guard lock(mutex);
            GfxLayer& layer = mod->reg.gfxLayers[name];
            layer.plugin = ctx.plugin;
            layer.name = name;
            layer.z = z;
            layer.data = std::move(data);
            layer.serial = ++gfxVersion;
            ++mod->reg.gfxAccepted;
            return abi::Status::Ok;
        });

        // Patch requests are transactional at the layer level: invalid ranges or
        // nonfinite vertices/clip coordinates leave the previously valid blob intact.
        const auto patch = [this](CallContext& ctx, abi::Reader& r, bool commands) {
            const auto name = r.str();
            const uint32_t first = r.get<uint32_t>();
            const uint32_t count = r.get<uint32_t>();
            const size_t stride = commands ? sizeof(abi::GfxCmd) : sizeof(abi::GfxVertex);
            if (!r.Ok() || name.empty() || name.size() > 64 || uint64_t(count) * stride != r.Remaining() ||
                r.Remaining() > abi::kGfxMaxBytes)
                return abi::Status::BadArguments;
            std::lock_guard lock(mutex);
            auto& reg = static_cast<Plugin*>(ctx.user)->reg;
            const auto it = reg.gfxLayers.find(name);
            if (it == reg.gfxLayers.end() || !it->second.data)
                return abi::Status::NotFound;
            auto& layer = it->second;
            abi::GfxHeader h;
            std::memcpy(&h, layer.data->data(), sizeof(h));
            const uint32_t total = commands ? h.commandCount : h.vertexCount;
            if (first > total || count > total - first)
                return abi::Status::BadArguments;
            size_t offset = sizeof(h) + size_t(first) * stride;
            if (commands)
                offset += size_t(h.vertexCount) * sizeof(abi::GfxVertex) +
                          size_t(h.indexCount) * ((h.flags & abi::kGfxIndex32) ? 4 : 2);
            if (!count || std::memcmp(layer.data->data() + offset, r.Cursor(), r.Remaining()) == 0) {
                ++reg.gfxUnchanged;
                return abi::Status::Ok;
            }
            if (!commands && !gfx_detail::ValidateVertices(std::span<const uint8_t>(
                                 reinterpret_cast<const uint8_t*>(r.Cursor()), r.Remaining())))
                return abi::Status::BadArguments;
            auto data = std::make_shared<std::vector<uint8_t>>(*layer.data);
            std::memcpy(data->data() + offset, r.Cursor(), r.Remaining());
            if (commands && !gfx_detail::Decode(*data))
                return abi::Status::BadArguments;
            layer.data = std::move(data);
            layer.serial = ++gfxVersion;
            ++reg.gfxAccepted;
            return abi::Status::Ok;
        };
        Register(abi::Op::GfxLayerPatchVertices, [patch](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            return patch(ctx, r, false);
        });
        Register(abi::Op::GfxLayerPatchCommands, [patch](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            return patch(ctx, r, true);
        });

        Handle<abi::Op::GfxLayerConfigure>([this](CallContext& ctx, const abi::GfxLayerConfig& cfg) {
            if (cfg.name.empty() || cfg.name.size() > 64 || !std::isfinite(cfg.translateX) ||
                !std::isfinite(cfg.translateY) || !std::isfinite(cfg.scaleX) || !std::isfinite(cfg.scaleY) ||
                cfg.scaleX <= 0 || cfg.scaleY <= 0 || cfg.scaleX > 1024 || cfg.scaleY > 1024 ||
                std::abs(cfg.translateX) > 1e7f || std::abs(cfg.translateY) > 1e7f)
                return abi::Status::BadArguments;
            std::lock_guard lock(mutex);
            auto& layers = static_cast<Plugin*>(ctx.user)->reg.gfxLayers;
            const auto it = layers.find(cfg.name);
            if (it == layers.end())
                return abi::Status::NotFound;
            auto& l = it->second;
            l.z = cfg.z;
            l.visible = cfg.visible;
            l.streaming = cfg.streaming;
            l.translateX = cfg.translateX;
            l.translateY = cfg.translateY;
            l.scaleX = cfg.scaleX;
            l.scaleY = cfg.scaleY;
            return abi::Status::Ok;
        });
        Handle<abi::Op::GfxLayerGet>(
            [this](CallContext& ctx,
                   const abi::GfxLayerGetRequest& req) -> std::expected<abi::GfxLayerInfo, abi::Status> {
                std::lock_guard lock(mutex);
                const auto& layers = static_cast<Plugin*>(ctx.user)->reg.gfxLayers;
                if (const auto it = layers.find(req.name); it != layers.end())
                    return LayerInfo(it->second);
                return std::unexpected(abi::Status::NotFound);
            });
        Handle<abi::Op::GfxLayerList>([this](CallContext& ctx) {
            std::lock_guard lock(mutex);
            abi::GfxLayerListResponse result;
            for (const auto& [name, layer] : static_cast<Plugin*>(ctx.user)->reg.gfxLayers)
                result.layers.push_back(LayerInfo(layer));
            return result;
        });
        Handle<abi::Op::GfxUsageGet>([this](CallContext& ctx) {
            std::lock_guard lock(mutex);
            const auto& reg = static_cast<Plugin*>(ctx.user)->reg;
            abi::GfxUsage result;
            result.layers = static_cast<uint32_t>(reg.gfxLayers.size());
            result.textures = static_cast<uint32_t>(reg.textures.size());
            result.textureBytes = reg.textureBytes;
            result.acceptedSubmissions = reg.gfxAccepted;
            result.unchangedSubmissions = reg.gfxUnchanged;
            for (const auto& [name, layer] : reg.gfxLayers)
                if (layer.data)
                    result.geometryBytes += layer.data->size();
            return result;
        });

        Register(abi::Op::GfxClear, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const std::string name = r.str();
            if (!r.Ok())
                return abi::Status::BadArguments;
            std::lock_guard lock(mutex);
            static_cast<Plugin*>(ctx.user)->reg.gfxLayers.erase(name);
            return abi::Status::Ok;
        });

        Register(abi::Op::InputGrab, [this](CallContext& ctx, abi::Reader& r, abi::Writer&) {
            const bool mouse = r.boolean(), keyboard = r.boolean();
            if (!r.Ok())
                return abi::Status::BadArguments;
            std::lock_guard lock(mutex);
            static_cast<Plugin*>(ctx.user)->reg.grab =
                static_cast<uint8_t>((mouse ? 1 : 0) | (keyboard ? 2 : 0));
            RefreshGrabs();
            return abi::Status::Ok;
        });
    }
}
