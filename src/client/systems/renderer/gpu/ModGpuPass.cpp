#include "client/systems/renderer/gpu/ModGpuRun.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <chrono>

namespace perlin::gpu {
    using stream::Cmd;
    void ModGpu::Run::Dispatch(const stream::Dispatch& d) {
        if (collect)
            return;
        if (inPass) {
            Err("dispatch inside a render pass");
            return;
        }
        if (!pipeline || !pipeline->handle || !pipeline->compute) {
            Err("dispatch without a valid compute pipeline");
            return;
        }
        if (d.x == 0 || d.y == 0 || d.z == 0 || d.x > 65535 || d.y > 65535 || d.z > 65535) {
            Err("dispatch size is out of range");
            return;
        }
        Uses u;
        Gather(u, false, 0);
        ApplyUses(u);
        if (!BindCommon(true))
            return;
        list->dispatch(d.x, d.y, d.z);
        if (profile.epoch)
            ++profile.dispatches;
    }

    void ModGpu::Run::BeginPass(const stream::Command& c, const std::vector<stream::Command>& cmds,
                                size_t index) {
        if (inPass) {
            Err("BeginPass inside a pass");
            return;
        }
        stream::BeginPass bp;
        if (!c.read(bp) || bp.colorCount > stream::MaxColors || (bp.colorCount == 0 && !bp.hasDepth)) {
            Err("malformed BeginPass");
            inPass = skip = true;
            return;
        }
        inPass = true;
        skip = true;
        ResetPassBindings();
        PassInfo info;
        conduit::rendering_desc rd;
        std::vector<conduit::texture_handle> toColor, toResolve;
        conduit::texture_handle depthHandle;
        bool depthReadOnly = false;
        bool sizeSet = false, sampleSet = false;
        const auto sized = [&](uint32_t w, uint32_t h, uint32_t samples) {
            if (!sizeSet) {
                info.width = w;
                info.height = h;
                sizeSet = true;
            } else if (info.width != w || info.height != h) {
                Err("pass attachments have different sizes");
                return false;
            }
            if (!sampleSet) {
                info.samples = samples;
                sampleSet = true;
            } else if (info.samples != samples) {
                Err("pass attachments have different sample counts");
                return false;
            }
            return true;
        };
        const auto load = [](uint32_t v) {
            return v == 1   ? conduit::load_op::clear
                   : v == 2 ? conduit::load_op::dont_care
                            : conduit::load_op::load;
        };
        const auto store = [](uint32_t v) {
            return v == 1 ? conduit::store_op::dont_care : conduit::store_op::store;
        };
        if (bp.colorCount > g.gpu.Caps().limits.max_color_targets) {
            Err("more colour targets than the device supports");
            return;
        }
        for (uint32_t i = 0; i < bp.colorCount; i++) {
            const stream::Color& col = bp.colors[i];
            conduit::color_attachment& a = rd.colors[i];
            if (col.texture == 0) {
                if (!screen || !screen->color) {
                    Err("the screen is not a target in the Pre stage");
                    return;
                }
                if (!sized(screen->width, screen->height, 1))
                    return;
                a.texture = screen->color;
                info.colors[i] = screen->format;
                toColor.push_back(screen->color);
            } else {
                Texture* t = Tex(col.texture);
                if (!t || !(t->desc.usage & kUsageColor)) {
                    Err("a colour target is missing or was not created with the ColorTarget usage");
                    return;
                }
                if (col.mip >= t->desc.mips || col.layer >= t->desc.layers) {
                    Err("colour target mip or layer is out of range");
                    return;
                }
                if (!sized(std::max(1u, t->width >> col.mip), std::max(1u, t->height >> col.mip),
                           t->desc.samples))
                    return;
                a.texture = t->handle;
                a.mip = col.mip;
                a.layer = col.layer;
                info.colors[i] = t->format;
                info.attach.insert(col.texture);
                toColor.push_back(t->handle);
            }
            a.load = load(col.load);
            a.store = store(col.store);
            a.clear = {col.clear[0], col.clear[1], col.clear[2], col.clear[3]};
            if (col.resolve) {
                Texture* r = Tex(col.resolve);
                if (!r || !(r->desc.usage & kUsageColor) || r->desc.samples != 1 ||
                    r->format != info.colors[i] || info.samples <= 1) {
                    Err("a resolve target must be a single-sample colour texture of the same format");
                    return;
                }
                a.resolve = r->handle;
                info.attach.insert(col.resolve);
                toResolve.push_back(r->handle);
            }
        }
        info.colorCount = bp.colorCount;
        if (bp.hasDepth) {
            Texture* t = Tex(bp.depth.texture);
            if (!t || !(t->desc.usage & kUsageDepth)) {
                Err("the depth target is missing or was not created with the DepthTarget usage");
                return;
            }
            if (!sized(t->width, t->height, t->desc.samples))
                return;
            rd.depth.texture = t->handle;
            rd.depth.load = load(bp.depth.load);
            rd.depth.store = store(bp.depth.store);
            rd.depth.clear_depth = bp.depth.clearDepth;
            rd.depth.clear_stencil = static_cast<uint8_t>(bp.depth.clearStencil);
            rd.depth.read_only = bp.depth.readOnly != 0;
            rd.depth.layer = bp.depth.layer;
            depthHandle = t->handle;
            depthReadOnly = rd.depth.read_only;
            info.depth = t->format;
            info.attach.insert(bp.depth.texture);
        }
        rd.color_count = bp.colorCount;
        rd.name = "mod pass";
        pass = info;

        Uses uses;
        {
            Run scan(g, res, plugin, layerName);
            scan.pipeline = pipeline;
            scan.pipelineId = pipelineId;
            scan.slots = slots;
            scan.storage = storage;
            scan.vbs = vbs;
            scan.ib = ib;
            scan.ibWide = ibWide;
            scan.collect = &uses;
            scan.inPass = true;
            for (size_t k = index + 1; k < cmds.size() && cmds[k].op != Cmd::EndPass; k++) {
                // Only resource binding changes and draw commands affect barriers.
                switch (cmds[k].op) {
                case Cmd::SetPipeline:
                case Cmd::SetVertexBuffer:
                case Cmd::SetIndexBuffer:
                case Cmd::BindTexture:
                case Cmd::BindStorage:
                case Cmd::Draw:
                case Cmd::DrawIndexed:
                case Cmd::DrawIndexedIndirect:
                    scan.Exec(cmds[k]);
                    break;
                default:
                    break;
                }
            }
        }
        ApplyUses(uses);
        for (conduit::texture_handle h : toColor)
            g.gpu.Transition(*list, h, conduit::state::color_target);
        for (conduit::texture_handle h : toResolve)
            g.gpu.Transition(*list, h, conduit::state::resolve_dst);
        if (depthHandle)
            g.gpu.Transition(*list, depthHandle,
                             depthReadOnly ? conduit::state::depth_read : conduit::state::depth_write);
        list->begin_rendering(rd);
        list->set_viewport(
            {0, 0, static_cast<float>(info.width), static_cast<float>(info.height), 0.0f, 1.0f});
        list->set_scissor({0, 0, info.width, info.height});
        skip = false;
    }

    void ModGpu::Run::EndPass() {
        if (!inPass) {
            Err("EndPass without BeginPass");
            return;
        }
        if (!skip)
            list->end_rendering();
        inPass = false;
        skip = false;
        pass = {};
        ResetPassBindings();
    }

    void ModGpu::Run::CopyBuffer(const stream::CopyBuffer& c) {
        if (collect)
            return;
        if (inPass) {
            Err("copies are not allowed inside a pass");
            return;
        }
        Buffer* dst = Buf(c.dst);
        Buffer* src = Buf(c.src);
        const uint64_t dOff = stream::join(c.dstOffsetLo, c.dstOffsetHi),
                       sOff = stream::join(c.srcOffsetLo, c.srcOffsetHi),
                       size = stream::join(c.sizeLo, c.sizeHi);
        if (!dst || !src || size == 0 || dOff > dst->size || size > dst->size - dOff || sOff > src->size ||
            size > src->size - sOff) {
            Err("CopyBuffer: bad buffer or range");
            return;
        }
        if (c.dst == c.src && dOff < sOff + size && sOff < dOff + size) {
            Err("CopyBuffer: ranges overlap");
            return;
        }
        g.UseBuffer(*list, plugin, c.src, *src, conduit::state::copy_src);
        g.UseBuffer(*list, plugin, c.dst, *dst, conduit::state::copy_dst);
        list->copy_buffer(dst->handle, dOff, src->handle, sOff, size);
    }

}
