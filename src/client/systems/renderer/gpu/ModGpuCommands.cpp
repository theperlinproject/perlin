#include "client/systems/renderer/gpu/ModGpuRun.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <chrono>

namespace perlin::gpu {
    using stream::Cmd;
    void ModGpu::Run::FillBuffer(const stream::FillBuffer& f) {
        if (collect)
            return;
        if (inPass) {
            Err("fills are not allowed inside a pass");
            return;
        }
        Buffer* dst = Buf(f.dst);
        const uint64_t off = stream::join(f.offsetLo, f.offsetHi), size = stream::join(f.sizeLo, f.sizeHi);
        if (!dst || size == 0 || off % 4 || size % 4 || off > dst->size || size > dst->size - off) {
            Err("FillBuffer: bad buffer, range or alignment (multiples of 4)");
            return;
        }
        g.UseBuffer(*list, plugin, f.dst, *dst, conduit::state::copy_dst);
        list->fill_buffer(dst->handle, off, size, f.value);
    }

    void ModGpu::Run::CopyTexture(const stream::CopyTexture& c) {
        if (collect)
            return;
        if (inPass) {
            Err("copies are not allowed inside a pass");
            return;
        }
        Texture* dst = Tex(c.dst);
        Texture* src = Tex(c.src);
        if (!dst || !src || c.dst == c.src || dst->format != src->format || dst->desc.samples != 1 ||
            src->desc.samples != 1 || c.width == 0 || c.height == 0) {
            Err("CopyTexture: textures are missing, the same, multisampled or differ in format");
            return;
        }
        if (c.srcMip >= src->desc.mips || c.dstMip >= dst->desc.mips || c.srcLayer >= src->desc.layers ||
            c.dstLayer >= dst->desc.layers || c.srcX + c.width > std::max(1u, src->width >> c.srcMip) ||
            c.srcY + c.height > std::max(1u, src->height >> c.srcMip) ||
            c.dstX + c.width > std::max(1u, dst->width >> c.dstMip) ||
            c.dstY + c.height > std::max(1u, dst->height >> c.dstMip)) {
            Err("CopyTexture: region is out of range");
            return;
        }
        g.gpu.Transition(*list, src->handle, conduit::state::copy_src);
        g.gpu.Transition(*list, dst->handle, conduit::state::copy_dst);
        conduit::texture_copy tc;
        tc.src_mip = c.srcMip;
        tc.src_layer = c.srcLayer;
        tc.src_x = c.srcX;
        tc.src_y = c.srcY;
        tc.dst_mip = c.dstMip;
        tc.dst_layer = c.dstLayer;
        tc.dst_x = c.dstX;
        tc.dst_y = c.dstY;
        tc.width = c.width;
        tc.height = c.height;
        list->copy_texture(dst->handle, src->handle, std::span<const conduit::texture_copy>(&tc, 1));
    }

    void ModGpu::Run::CopyScreen(const stream::CopyScreen& c) {
        if (collect)
            return;
        if (inPass) {
            Err("copies are not allowed inside a pass");
            return;
        }
        if (!screen || !screen->color) {
            Err("CopyScreen is not available in the Pre stage");
            return;
        }
        Texture* dst = Tex(c.dst);
        if (!dst || dst->format != screen->format || dst->width != screen->width ||
            dst->height != screen->height || dst->desc.samples != 1 || dst->desc.layers != 1) {
            Err("CopyScreen: the destination must be a screen-sized texture (scale 1) in the Screen format");
            return;
        }
        g.gpu.Transition(*list, screen->color, conduit::state::copy_src);
        g.gpu.Transition(*list, dst->handle, conduit::state::copy_dst);
        conduit::texture_copy tc;
        tc.width = screen->width;
        tc.height = screen->height;
        list->copy_texture(dst->handle, screen->color, std::span<const conduit::texture_copy>(&tc, 1));
    }

    void ModGpu::Run::Exec(const stream::Command& c) {
        switch (c.op) {
        case Cmd::SetPipeline: {
            stream::SetPipeline p;
            if (!c.read(p)) {
                Err("malformed SetPipeline");
                return;
            }
            const auto it = res.pipelines.find(p.pipeline);
            if (it == res.pipelines.end() || !it->second.handle) {
                Err("SetPipeline: pipeline " + std::to_string(p.pipeline) +
                    " does not exist or failed to build");
                pipeline = nullptr;
                pipelineId = 0;
                gatherDirty = texturesDirty = storageDirty = true;
                return;
            }
            if (pipeline != &it->second) {
                pipeline = &it->second;
                pipelineId = p.pipeline;
                gatherDirty = texturesDirty = storageDirty = true;
            }
            return;
        }
        case Cmd::SetViewport: {
            stream::SetViewport v;
            if (!c.read(v) || !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.width) ||
                !std::isfinite(v.height) || !std::isfinite(v.minDepth) || !std::isfinite(v.maxDepth) ||
                v.width <= 0 || v.height <= 0) {
                Err("bad viewport");
                return;
            }
            if (collect || skip)
                return;
            if (!inPass) {
                Err("SetViewport outside of a pass");
                return;
            }
            list->set_viewport({v.x, v.y, v.width, v.height, std::clamp(v.minDepth, 0.0f, 1.0f),
                                std::clamp(v.maxDepth, 0.0f, 1.0f)});
            return;
        }
        case Cmd::SetScissor: {
            stream::SetScissor s;
            if (!c.read(s)) {
                Err("malformed SetScissor");
                return;
            }
            if (collect || skip)
                return;
            if (!inPass) {
                Err("SetScissor outside of a pass");
                return;
            }
            const int64_t x0 = std::clamp<int64_t>(s.x, 0, pass.width);
            const int64_t y0 = std::clamp<int64_t>(s.y, 0, pass.height);
            const int64_t x1 = std::clamp<int64_t>(static_cast<int64_t>(s.x) + s.width, 0, pass.width);
            const int64_t y1 = std::clamp<int64_t>(static_cast<int64_t>(s.y) + s.height, 0, pass.height);
            list->set_scissor({static_cast<int32_t>(x0), static_cast<int32_t>(y0),
                               static_cast<uint32_t>(std::max<int64_t>(0, x1 - x0)),
                               static_cast<uint32_t>(std::max<int64_t>(0, y1 - y0))});
            return;
        }
        case Cmd::SetVertexBuffer: {
            stream::SetVertexBuffer v;
            if (!c.read(v) || v.slot >= vbs.size()) {
                Err("bad SetVertexBuffer");
                return;
            }
            const Vb next{v.buffer, stream::join(v.offsetLo, v.offsetHi)};
            if (vbs[v.slot] != next)
                gatherDirty = true;
            vbs[v.slot] = next;
            return;
        }
        case Cmd::SetIndexBuffer: {
            stream::SetIndexBuffer v;
            if (!c.read(v)) {
                Err("bad SetIndexBuffer");
                return;
            }
            const Vb next{v.buffer, stream::join(v.offsetLo, v.offsetHi)};
            if (ib != next)
                gatherDirty = true;
            ib = next;
            ibWide = v.wide != 0;
            return;
        }
        case Cmd::SetUniforms: {
            stream::SetUniforms u;
            if (!c.read(u)) {
                Err("malformed SetUniforms");
                return;
            }
            const auto data = c.tail(sizeof(u));
            if (u.bytes > data.size() || static_cast<uint64_t>(u.offset) + u.bytes > kUniformMax) {
                Err("SetUniforms: data does not fit the 4096 byte uniform block");
                return;
            }
            if (u.bytes && std::memcmp(uniforms.data() + u.offset, data.data(), u.bytes) != 0) {
                std::memcpy(uniforms.data() + u.offset, data.data(), u.bytes);
                uniformDirty = true;
            }
            return;
        }
        case Cmd::BindTexture: {
            stream::BindTexture b;
            if (!c.read(b) || b.slot >= slots.size()) {
                Err("bad BindTexture");
                return;
            }
            const Slot next{b.texture, b.sampler, b.layer};
            if (slots[b.slot] != next)
                gatherDirty = texturesDirty = true;
            slots[b.slot] = next;
            return;
        }
        case Cmd::BindStorage: {
            stream::BindStorage b;
            if (!c.read(b) || b.binding > 15) {
                Err("bad BindStorage");
                return;
            }
            if (storage[b.binding] != b.resource)
                gatherDirty = storageDirty = true;
            storage[b.binding] = b.resource;
            return;
        }
        case Cmd::Draw: {
            stream::Draw d;
            if (!c.read(d)) {
                Err("malformed Draw");
                return;
            }
            Draw(false, d.vertexCount, d.instanceCount, d.firstVertex, 0, d.firstInstance, 0, 0, 0, 0);
            return;
        }
        case Cmd::DrawIndexed: {
            stream::DrawIndexed d;
            if (!c.read(d)) {
                Err("malformed DrawIndexed");
                return;
            }
            Draw(true, d.indexCount, d.instanceCount, d.firstIndex, d.vertexOffset, d.firstInstance, 0, 0, 0,
                 0);
            return;
        }
        case Cmd::DrawIndexedIndirect: {
            stream::DrawIndexedIndirect d;
            if (!c.read(d)) {
                Err("malformed DrawIndexedIndirect");
                return;
            }
            Draw(true, 0, 0, 0, 0, 0, d.buffer, stream::join(d.offsetLo, d.offsetHi), d.maxDraws, d.stride);
            return;
        }
        case Cmd::Dispatch: {
            stream::Dispatch d;
            if (!c.read(d)) {
                Err("malformed Dispatch");
                return;
            }
            Dispatch(d);
            return;
        }
        case Cmd::CopyBuffer: {
            stream::CopyBuffer d;
            if (c.read(d))
                CopyBuffer(d);
            else
                Err("malformed CopyBuffer");
            return;
        }
        case Cmd::CopyTexture: {
            stream::CopyTexture d;
            if (c.read(d))
                CopyTexture(d);
            else
                Err("malformed CopyTexture");
            return;
        }
        case Cmd::CopyScreen: {
            stream::CopyScreen d;
            if (c.read(d))
                CopyScreen(d);
            else
                Err("malformed CopyScreen");
            return;
        }
        case Cmd::FillBuffer: {
            stream::FillBuffer d;
            if (c.read(d))
                FillBuffer(d);
            else
                Err("malformed FillBuffer");
            return;
        }
        case Cmd::PushLabel: {
            if (collect)
                return;
            stream::PushLabel l;
            if (!c.read(l)) {
                Err("malformed PushLabel");
                return;
            }
            const auto text = c.tail(sizeof(l));
            if (l.length > text.size() || l.length > 128) {
                Err("malformed PushLabel");
                return;
            }
            const std::string name(reinterpret_cast<const char*>(text.data()), l.length);
            list->begin_debug_label(name.c_str());
            labels++;
            return;
        }
        case Cmd::PopLabel:
            if (!collect && labels) {
                list->end_debug_label();
                labels--;
            }
            return;
        case Cmd::BeginPass:
        case Cmd::EndPass:
            return;
        default:
            Err("unknown command " + std::to_string(static_cast<unsigned>(c.op)));
            return;
        }
    }

}
