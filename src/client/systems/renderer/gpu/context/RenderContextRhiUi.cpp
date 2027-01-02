#include "client/systems/renderer/gpu/passes/UiMeshUpdate.hpp"
#include "client/systems/renderer/gpu/passes/InstanceCoalescing.hpp"
#include <conduit/instance_stream.hpp>
#include "client/systems/renderer/gpu/passes/UiBounds.hpp"
#include "client/systems/renderer/gpu/pack/PackHandPolicy.hpp"
#include "client/systems/renderer/gpu/pack/PackEntityPolicy.hpp"
#include "client/ui/Crosshair.hpp"
#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/WeatherVisuals.hpp"
#include "client/systems/renderer/gpu/passes/CameraSpace.hpp"
#include "client/systems/renderer/gpu/passes/UiTexturePolicy.hpp"
#include "client/systems/sprites/Glint.hpp"

#include "client/systems/gfx/MaterialDb.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <type_traits>
#include <utility>
#include "util/Log.hpp"
#include "util/Env.hpp"
#include "util/Platform.hpp"

namespace perlin {
    namespace {
        bool Instanced(Program program) {
            using P = Program;
            switch (program) {
            case P::Ui:
            case P::Entity:
            case P::EntityMask:
            case P::EntityEmissive:
            case P::EntityEmissiveOnly:
            case P::EntityGlint:
            case P::Particle:
            case P::ParticleCutout:
            case P::Weather:
            case P::Cracks:
            case P::Nametag:
            case P::UiEffect:
                return true;
            default:
                return false;
            }
        }

        conduit::blend_factor ToRhi(BlendFactor f) {
            switch (f) {
            case BlendFactor::Zero:
                return conduit::blend_factor::zero;
            case BlendFactor::One:
                return conduit::blend_factor::one;
            case BlendFactor::SrcColor:
                return conduit::blend_factor::src_color;
            case BlendFactor::InvSrcColor:
                return conduit::blend_factor::inv_src_color;
            case BlendFactor::SrcAlpha:
                return conduit::blend_factor::src_alpha;
            case BlendFactor::InvSrcAlpha:
                return conduit::blend_factor::inv_src_alpha;
            case BlendFactor::DstColor:
                return conduit::blend_factor::dst_color;
            case BlendFactor::InvDstColor:
                return conduit::blend_factor::inv_dst_color;
            case BlendFactor::DstAlpha:
                return conduit::blend_factor::dst_alpha;
            case BlendFactor::InvDstAlpha:
                return conduit::blend_factor::inv_dst_alpha;
            case BlendFactor::SrcAlphaSaturate:
                return conduit::blend_factor::src_alpha_saturate;
            }
            return conduit::blend_factor::one;
        }

        conduit::cull_mode ToRhi(CullMode mode) {
            switch (mode) {
            case CullMode::Back:
                return conduit::cull_mode::back;
            case CullMode::Front:
                return conduit::cull_mode::front;
            case CullMode::None:
                break;
            }
            return conduit::cull_mode::none;
        }

        conduit::compare_op ToRhi(DepthFunc f) {
            switch (f) {
            case DepthFunc::Less:
                return conduit::compare_op::less;
            case DepthFunc::Equal:
                return conduit::compare_op::equal;
            case DepthFunc::Always:
                return conduit::compare_op::always;
            case DepthFunc::Greater:
                return conduit::compare_op::greater;
            case DepthFunc::GreaterEqual:
                return conduit::compare_op::greater_equal;
            case DepthFunc::NotEqual:
                return conduit::compare_op::not_equal;
            case DepthFunc::Never:
                return conduit::compare_op::never;
            case DepthFunc::LessEqual:
                break;
            }
            return conduit::compare_op::less_equal;
        }

        constexpr uint8_t kEntityEmissive = 1;
        constexpr uint8_t kEntityEmissiveOnly = 3;
        constexpr float kParticleCutoutThreshold = 0.5f;
        constexpr uint64_t kUiVertexAlignment = 48;
        constexpr uint64_t kUiIndexAlignment = 4;
        constexpr uint32_t kUiPageVerts = 1u << 18;
        constexpr uint32_t kUiPageIndices = 1u << 20;
    }

    RenderContext_rhi::DrawState RenderContext_rhi::Base(Program program, bool depth, bool depthWrite,
                                                         conduit::compare_op op) const {
        DrawState s;
        s.program = program;
        s.layout = programLayouts[static_cast<size_t>(program)];
        s.depthTest = depth;
        s.depthWrite = depth && depthWrite;
        s.depthOp = op;
        s.cull = conduit::cull_mode::none;
        s.front = frontFace;
        s.mask = conduit::color_mask::none;
        return s;
    }

    void RenderContext_rhi::ApplyMaterial(DrawState& state, const char* name) const {
        const material::Def* def = material::Registry::Instance().Get().Find(name);
        if (!def)
            return;
        const bool hadDepthWrite = state.depthWrite;
        state.mask = conduit::color_mask::none;
        if (def->ColorWrite())
            state.mask = state.mask | conduit::color_mask::rgb;
        if (def->AlphaWrite())
            state.mask = state.mask | conduit::color_mask::a;
        state.depthWrite = def->DepthWrite() && hadDepthWrite;
        state.blend = def->Blending();
        if (state.blend) {
            state.srcColor = ToRhi(def->blendSrc);
            state.dstColor = ToRhi(def->blendDst);
            state.srcAlpha = ToRhi(def->blendSrc == BlendFactor::SrcAlpha ? BlendFactor::One : def->blendSrc);
            state.dstAlpha = ToRhi(def->blendDst);
        }
    }

    RenderContext_rhi::TexRec* RenderContext_rhi::LookupUiTexture(uint32_t id) {
        const uint32_t slot = id & kUiTexSlotMask;
        if (slot == 0 || slot > uiTextures.size() || !uiTextures[slot - 1].used)
            return nullptr;
        if (slot <= uiTextureGen.size() && uiTextureGen[slot - 1] != (id >> kUiTexSlotBits))
            return nullptr;
        return &uiTextures[slot - 1];
    }

    uint32_t RenderContext_rhi::StoreUiTexture(TexRec&& rec) {
        uiTextureGen.resize(uiTextures.size(), 0);
        constexpr uint32_t kGenMask = (1u << (32 - kUiTexSlotBits)) - 1u;
        for (size_t i = 0; i < uiTextures.size(); i++)
            if (!uiTextures[i].used) {
                uiTextures[i] = std::move(rec);
                uiTextureGen[i] = (uiTextureGen[i] + 1) & kGenMask;
                return static_cast<uint32_t>(i + 1) | (uiTextureGen[i] << kUiTexSlotBits);
            }
        if (uiTextures.size() >= kUiTexSlotMask)
            return 0;
        uiTextures.push_back(std::move(rec));
        uiTextureGen.push_back(0);
        return static_cast<uint32_t>(uiTextures.size());
    }

    uint32_t RenderContext_rhi::UiCreateTextureMipped(int w, int h,
                                                      const std::vector<const uint8_t*>& levels) {
        if (!initialized || w <= 0 || h <= 0 || levels.empty() ||
            levels.size() > gpu::ui_texture::MaxMips(static_cast<uint32_t>(w), static_cast<uint32_t>(h)) ||
            std::any_of(levels.begin(), levels.end(), [](const uint8_t* pixels) {
                return !pixels;
            }))
            return 0;
        TexRec rec;
        if (!MakeTexture(rec, static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1,
                         static_cast<uint32_t>(levels.size()), conduit::format::rgba8_unorm,
                         gpu::SamplerKind::LinearMipClamp, "ui texture (mipped)"))
            return 0;
        for (size_t l = 0; l < levels.size(); l++)
            if (levels[l])
                gpu.WriteTexture(rec.handle, 0, 0, 0, static_cast<uint32_t>(std::max(1, w >> l)),
                                 static_cast<uint32_t>(std::max(1, h >> l)), levels[l], 0,
                                 static_cast<uint32_t>(l));
        return StoreUiTexture(std::move(rec));
    }

    uint32_t RenderContext_rhi::UiCreateTexture(int w, int h, const uint8_t* rgba, bool linear, bool repeat) {
        if (!initialized || w <= 0 || h <= 0 || !rgba)
            return 0;
        TexRec rec;
        const gpu::SamplerKind sampler =
            linear ? (repeat ? gpu::SamplerKind::LinearRepeat : gpu::SamplerKind::LinearClamp)
                   : (repeat ? gpu::SamplerKind::PointRepeat : gpu::SamplerKind::PointClamp);
        if (!MakeTexture(rec, static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1, 1,
                         conduit::format::rgba8_unorm, sampler, "ui texture"))
            return 0;
        rec.binaryAlpha =
            !linear &&
            gpu::PackBinaryAlpha(rgba, w, h, static_cast<size_t>(w) * gpu::ui_texture::kRgba8BytesPerPixel);
        gpu.WriteTexture(rec.handle, 0, 0, 0, static_cast<uint32_t>(w), static_cast<uint32_t>(h), rgba);
        return StoreUiTexture(std::move(rec));
    }

    bool RenderContext_rhi::UiUpdateTexture(uint32_t id, int x, int y, int w, int h, const uint8_t* rgba,
                                            int rowBytes) {
        TexRec* found = initialized ? LookupUiTexture(id) : nullptr;
        if (!found || !found->handle || !rgba || found->mips != 1 ||
            !gpu::ui_texture::ValidUpdate(found->w, found->h, x, y, w, h, rowBytes))
            return false;
        TexRec& rec = *found;
        const size_t pitch = rowBytes > 0 ? static_cast<size_t>(rowBytes)
                                          : static_cast<size_t>(w) * gpu::ui_texture::kRgba8BytesPerPixel;
        if (rec.binaryAlpha)
            rec.binaryAlpha = gpu::PackBinaryAlpha(rgba, w, h, pitch);
        gpu.WriteTexture(rec.handle, 0, static_cast<uint32_t>(x), static_cast<uint32_t>(y),
                         static_cast<uint32_t>(w), static_cast<uint32_t>(h), rgba,
                         static_cast<uint32_t>(pitch));
        return true;
    }

    RenderContext::UiTextureStatus RenderContext_rhi::UiTextureState(uint32_t id) {
        const TexRec* texture = initialized ? LookupUiTexture(id) : nullptr;
        if (!texture || !texture->handle)
            return UiTextureStatus::Missing;
        if (gpu.StateOf(texture->handle) != conduit::state::undefined)
            return UiTextureStatus::Ready;
        return gpu.HasPendingTextureUpload(texture->handle) ? UiTextureStatus::Pending
                                                            : UiTextureStatus::Missing;
    }

    void RenderContext_rhi::UiDestroyTexture(uint32_t id) {
        if (TexRec* rec = LookupUiTexture(id))
            FreeTexture(*rec);
    }

    RenderContext_rhi::UiMeshGpu* RenderContext_rhi::LookupUiMesh(uint32_t id) {
        const uint32_t slot = id & kUiMeshSlotMask;
        if (slot == 0 || slot > uiMeshes.size())
            return nullptr;
        UiMeshGpu& mesh = uiMeshes[slot - 1];
        if (!mesh.used || mesh.generation != (id >> kUiMeshSlotBits))
            return nullptr;
        return &mesh;
    }

    uint32_t RenderContext_rhi::StoreUiMesh(const UiMeshGpu& mesh) {
        uint32_t slot;
        if (!freeUiMeshes.empty()) {
            slot = freeUiMeshes.back();
            freeUiMeshes.pop_back();
        } else {
            if (uiMeshes.size() >= kUiMeshSlotMask)
                return 0;
            slot = static_cast<uint32_t>(uiMeshes.size());
            uiMeshes.emplace_back();
        }
        const uint32_t generation = uiMeshes[slot].generation;
        uiMeshes[slot] = mesh;
        uiMeshes[slot].generation = generation;
        uiMeshes[slot].used = true;
        if (!mesh.transient)
            staticUiMeshes++;
        return (generation << kUiMeshSlotBits) | (slot + 1);
    }

    void RenderContext_rhi::ReleaseUiMeshSlot(uint32_t slot) {
        UiMeshGpu& mesh = uiMeshes[slot];
        if (!mesh.used)
            return;
        if (!mesh.transient) {
            if (mesh.page >= 0 && mesh.page < static_cast<int>(uiPages.size()) &&
                uiPages[static_cast<size_t>(mesh.page)].live) {
                uiPages[static_cast<size_t>(mesh.page)].vb.Free(mesh.vFirst, mesh.vCount);
                uiPages[static_cast<size_t>(mesh.page)].ib.Free(mesh.iFirst, mesh.iCount);
            }
            staticUiMeshes--;
        }
        const uint32_t next = (mesh.generation + 1) & ((1u << (32 - kUiMeshSlotBits)) - 1u);
        mesh = {};
        mesh.generation = next;
        freeUiMeshes.push_back(slot);
    }

    bool RenderContext_rhi::AllocUiMesh(uint32_t vertices, uint32_t indices, UiMeshGpu& out) {
        size_t best = uiPages.size();
        uint64_t waste = UINT64_MAX;
        for (size_t i = 0; i < uiPages.size(); ++i) {
            const UiPage& page = uiPages[i];
            if (!page.live)
                continue;
            const uint32_t v = page.vb.BestFitSize(vertices), ix = page.ib.BestFitSize(indices);
            if (v < vertices || ix < indices)
                continue;
            const uint64_t cost =
                uint64_t(v - vertices) * sizeof(UiVertex) + uint64_t(ix - indices) * sizeof(uint32_t);
            if (cost < waste) {
                waste = cost;
                best = i;
            }
            if (!waste)
                break;
        }
        if (best < uiPages.size()) {
            UiPage& page = uiPages[best];
            uint32_t v = 0, ix = 0;
            if (page.vb.Alloc(vertices, v)) {
                if (page.ib.Alloc(indices, ix)) {
                    out.page = static_cast<int>(best);
                    out.vFirst = v;
                    out.iFirst = ix;
                    return true;
                }
                page.vb.Free(v, vertices);
            }
        }
        UiPage page;
        // The usual minimum reserves 6 MiB of vertices and 4 MiB of indices,
        // even for the first tiny mesh. Large individual meshes must still fit.
        constexpr uint32_t divisor = platform::kOs == platform::Os::Android ? 4 : 1;
        const uint32_t vCap = std::max(kUiPageVerts / divisor, vertices);
        const uint32_t iCap = std::max(kUiPageIndices / divisor, indices);
        if (!page.vb.Create(gpu.Dev(), vCap, sizeof(UiVertex), conduit::buffer_usage::vertex,
                            "ui vertices") ||
            !page.ib.Create(gpu.Dev(), iCap, sizeof(uint32_t), conduit::buffer_usage::index, "ui indices")) {
            page.vb.Destroy(gpu.Dev());
            page.ib.Destroy(gpu.Dev());
            return false;
        }
        page.live = true;
        size_t at = uiPages.size();
        for (size_t i = 0; i < uiPages.size(); i++)
            if (!uiPages[i].live) {
                at = i;
                break;
            }
        if (at == uiPages.size())
            uiPages.push_back(std::move(page));
        else
            uiPages[at] = std::move(page);
        UiPage& p = uiPages[at];
        uint32_t v = 0, ix = 0;
        p.vb.Alloc(vertices, v);
        p.ib.Alloc(indices, ix);
        out.page = static_cast<int>(at);
        out.vFirst = v;
        out.iFirst = ix;
        return true;
    }

    uint32_t RenderContext_rhi::UiCreateMesh(const UiVertex* vertices, uint32_t vertexCount,
                                             const uint32_t* indices, uint32_t indexCount) {
        if (!initialized || vertexCount == 0 || indexCount == 0 || !vertices || !indices)
            return 0;
        UiMeshGpu mesh;
        if (!AllocUiMesh(vertexCount, indexCount, mesh))
            return 0;
        UiPage& p = uiPages[static_cast<size_t>(mesh.page)];
        mesh.vCount = vertexCount;
        mesh.iCount = indexCount;
        mesh.cpuVertices = std::make_shared<std::vector<UiVertex>>(vertices, vertices + vertexCount);
        mesh.cpuIndices = std::make_shared<std::vector<uint32_t>>(indices, indices + indexCount);
        gpu::UiSphere(vertices, vertexCount, mesh.bounds);
        gpu.WriteBuffer(p.vb, static_cast<uint64_t>(mesh.vFirst) * sizeof(UiVertex), vertices,
                        static_cast<uint64_t>(vertexCount) * sizeof(UiVertex));
        gpu.WriteBuffer(p.ib, static_cast<uint64_t>(mesh.iFirst) * sizeof(uint32_t), indices,
                        static_cast<uint64_t>(indexCount) * sizeof(uint32_t));
        const uint32_t id = StoreUiMesh(mesh);
        if (!id) {
            p.vb.Free(mesh.vFirst, vertexCount);
            p.ib.Free(mesh.iFirst, indexCount);
            return 0;
        }
        if (staticUiMeshes >= staticUiMeshWarnAt) {
            Log("render", "{} UI meshes alive", staticUiMeshes);
            staticUiMeshWarnAt *= 2;
        }
        return id;
    }

    uint32_t RenderContext_rhi::UiCreateFrameMesh(const UiVertex* vertices, uint32_t vertexCount,
                                                  const uint32_t* indices, uint32_t indexCount) {
        if (!initialized || !frameOpen || vertexCount == 0 || indexCount == 0 || !vertices || !indices)
            return 0;
        UiMeshGpu mesh;
        mesh.iCount = indexCount;
        mesh.transient = true;
        gpu::UiSphere(vertices, vertexCount, mesh.bounds);
        if (PackRunning()) {
            mesh.cpuVertices = std::make_shared<std::vector<UiVertex>>(vertices, vertices + vertexCount);
            mesh.cpuIndices = std::make_shared<std::vector<uint32_t>>(indices, indices + indexCount);
            mesh.lazyRing = true;
        } else {
            mesh.tv = gpu.Ring(static_cast<uint64_t>(vertexCount) * sizeof(UiVertex), kUiVertexAlignment);
            mesh.ti = gpu.IndexRing(static_cast<uint64_t>(indexCount) * sizeof(uint32_t), kUiIndexAlignment);
            if (!mesh.tv.data || !mesh.ti.data)
                return 0;
            std::memcpy(mesh.tv.data, vertices, static_cast<size_t>(vertexCount) * sizeof(UiVertex));
            std::memcpy(mesh.ti.data, indices, static_cast<size_t>(indexCount) * sizeof(uint32_t));
        }
        const uint32_t id = StoreUiMesh(mesh);
        if (id)
            frameUiMeshes.push_back(id);
        return id;
    }

    uint32_t RenderContext_rhi::UiCreateFrameQuadMesh(const UiVertex* vertices, uint32_t vertexCount,
                                                      MeshSphere* sphere) {
        if (!initialized || !frameOpen || !vertices || !vertexCount || vertexCount % kVerticesPerQuad ||
            vertexCount / kVerticesPerQuad > UINT32_MAX / kIndicesPerQuad)
            return 0;
        const uint32_t quads = vertexCount / kVerticesPerQuad, indexCount = quads * kIndicesPerQuad;
        // Pack conversion needs CPU indices. Preserve that path and the menu/no-terrain fallback.
        const auto shared = PackRunning() ? conduit::buffer_handle{} : meshes.QuadIndicesFor(quads);
        if (!shared) {
            GrowQuadIndices(skinning.quadIndices, indexCount);
            return UiCreateFrameMesh(vertices, vertexCount, skinning.quadIndices.data(), indexCount);
        }
        UiMeshGpu mesh;
        mesh.iCount = indexCount;
        mesh.transient = true;
        if (sphere && sphere->radius >= 0.0f) {
            std::copy_n(sphere->centre, 3, mesh.bounds);
            mesh.bounds[3] = sphere->radius;
        } else {
            gpu::UiSphere(vertices, vertexCount, mesh.bounds);
            if (sphere)
                *sphere = {{mesh.bounds[0], mesh.bounds[1], mesh.bounds[2]}, mesh.bounds[3]};
        }
        mesh.tv = gpu.Ring(static_cast<uint64_t>(vertexCount) * sizeof(UiVertex), kUiVertexAlignment);
        if (!mesh.tv.data)
            return 0;
        mesh.ti.buffer = shared;
        std::memcpy(mesh.tv.data, vertices, static_cast<size_t>(vertexCount) * sizeof(UiVertex));
        const uint32_t id = StoreUiMesh(mesh);
        if (id)
            frameUiMeshes.push_back(id);
        return id;
    }

    bool RenderContext_rhi::UiUpdateMesh(uint32_t id, const UiVertex* vertices, uint32_t vertexCount,
                                         const uint32_t* indices, uint32_t indexCount) {
        auto* mesh = initialized ? LookupUiMesh(id) : nullptr;
        if (!mesh || mesh->transient || !mesh->cpuVertices || !mesh->cpuIndices || !vertices || !indices ||
            mesh->vCount != vertexCount || mesh->iCount != indexCount)
            return false;
        auto& page = uiPages[static_cast<size_t>(mesh->page)];
        // Keep arena allocations stable. Only copy the first-through-last changed
        // element; command-only edits cause no vertex or index upload at all.
        const auto changed = [](const auto& old, const auto* next) {
            using T = typename std::remove_cvref_t<decltype(old)>::value_type;
            size_t lo = 0, hi = old.size();
            if (std::memcmp(old.data(), next, old.size() * sizeof(T)) == 0)
                return std::pair{hi, hi};
            // Skip long unchanged spans using vectorized libc comparisons.
            constexpr size_t block = std::max<size_t>(1, 256 / sizeof(T));
            while (hi - lo >= block && std::memcmp(&old[lo], next + lo, block * sizeof(T)) == 0)
                lo += block;
            while (hi - lo >= block &&
                   std::memcmp(&old[hi - block], next + hi - block, block * sizeof(T)) == 0)
                hi -= block;
            while (lo < hi && std::memcmp(&old[lo], next + lo, sizeof(T)) == 0)
                ++lo;
            while (hi > lo && std::memcmp(&old[hi - 1], next + hi - 1, sizeof(T)) == 0)
                --hi;
            return std::pair{lo, hi};
        };
        const auto [v0, v1] = changed(*mesh->cpuVertices, vertices);
        if (v0 < v1) {
            gpu.WriteBuffer(page.vb, (uint64_t(mesh->vFirst) + v0) * sizeof(UiVertex), vertices + v0,
                            (v1 - v0) * sizeof(UiVertex));
            if (gpu::UiPositionsChanged(mesh->cpuVertices->data(), vertices, v0, v1))
                gpu::UiSphere(vertices, vertexCount, mesh->bounds);
            gpu::UpdateUiMirror(mesh->cpuVertices, vertices, v0, v1);
        }
        const auto [i0, i1] = changed(*mesh->cpuIndices, indices);
        if (i0 < i1) {
            gpu.WriteBuffer(page.ib, (uint64_t(mesh->iFirst) + i0) * sizeof(uint32_t), indices + i0,
                            (i1 - i0) * sizeof(uint32_t));
            gpu::UpdateUiMirror(mesh->cpuIndices, indices, i0, i1);
        }
        return true;
    }

    void RenderContext_rhi::UiDestroyMesh(uint32_t id) {
        if (LookupUiMesh(id))
            ReleaseUiMeshSlot((id & kUiMeshSlotMask) - 1);
    }

    void RenderContext_rhi::ReleaseFrameMeshes() {
        for (uint32_t id : frameUiMeshes)
            UiDestroyMesh(id);
        frameUiMeshes.clear();
    }

    void RenderContext_rhi::DestroyUi() {
        for (size_t i = 0; i < uiMeshes.size(); i++)
            ReleaseUiMeshSlot(static_cast<uint32_t>(i));
        frameUiMeshes.clear();
        staticUiMeshes = 0;
        for (TexRec& t : uiTextures)
            if (t.used)
                FreeTexture(t);
        uiMeshes.clear();
        freeUiMeshes.clear();
        uiTextures.clear();
        uiTextureGen.clear();
        for (UiPage& p : uiPages) {
            p.vb.Destroy(gpu.Dev());
            p.ib.Destroy(gpu.Dev());
        }
        uiPages.clear();
    }

    namespace {
        void SelectPackMaterial(gpu::JavaPack::ExternalDraw& target, UiLayer layer, const UiDraw& draw,
                                bool glint, bool translucent) {
            using Kind = gpu::JavaPack::ExternalDraw::Kind;
            const bool lightning =
                draw.entityType && std::strcmp(draw.entityType, "minecraft:lightning_bolt") == 0;
            constexpr float kCutoutAlpha = 0.1f, kEffectAlpha = 0.0001f;
            if (glint) {
                target.kind = layer == UiLayer::Hand ? Kind::HandGlint : Kind::Glint;
                target.alphaRef = kEffectAlpha;
            } else if (layer == UiLayer::Hand) {
                target.kind = translucent ? Kind::HandTranslucent : Kind::Hand;
                target.alphaRef = std::max(kCutoutAlpha, draw.alphaCutoff);
            } else if (draw.packKind == UiDraw::PackKind::Line) {
                target.kind = Kind::Line;
            } else if (draw.packKind == UiDraw::PackKind::ModMesh) {
                target.kind = Kind::ModMesh;
                target.alphaRef = kEffectAlpha;
            } else if (draw.packKind == UiDraw::PackKind::Clouds) {
                target.kind = Kind::Clouds;
                target.alphaRef = kCutoutAlpha;
            } else if (lightning || draw.packKind == UiDraw::PackKind::Lightning) {
                target.kind = Kind::Lightning;
            } else if (draw.packKind == UiDraw::PackKind::BlockText) {
                target.kind = Kind::BlockTranslucent;
                target.alphaRef = kCutoutAlpha;
            } else if (draw.blockEntity) {
                target.kind = translucent ? Kind::BlockTranslucent : Kind::Block;
                target.alphaRef = kCutoutAlpha;
            } else if (draw.material == DrawMaterial::Particle) {
                target.kind = translucent && draw.alphaCutoff < kParticleCutoutThreshold
                                  ? Kind::ParticleTranslucent
                                  : Kind::Particle;
                target.alphaRef = kCutoutAlpha;
            } else if (draw.material == DrawMaterial::Weather) {
                target.kind = Kind::Weather;
                target.alphaRef = kCutoutAlpha;
            } else if (draw.material == DrawMaterial::Cracks) {
                target.kind = Kind::Cracks;
                target.alphaRef = kCutoutAlpha;
            } else if (draw.emissive == kEntityEmissiveOnly || draw.blend == gpu::kUiAdditiveBlend) {
                target.kind = Kind::Eyes;
                target.alphaRef = kEffectAlpha;
            } else {
                target.kind = translucent ? Kind::EntityTranslucent : Kind::Entity;
                target.alphaRef = translucent || draw.alphaCutoff > 0.0f ? kCutoutAlpha : -1.0f;
            }
        }
    }

    bool RenderContext_rhi::RouteToJavaPack(UiLayer layer, const UiDraw& draw, const UiMeshGpu& mesh,
                                            conduit::texture_handle texture, bool glint) {
        if (layer != UiLayer::World && layer != UiLayer::WorldLate && layer != UiLayer::Hand)
            return false;
        if (draw.material == DrawMaterial::Nametag || !mesh.cpuVertices || !mesh.cpuIndices)
            return false;
        using Kind = gpu::JavaPack::ExternalDraw::Kind;
        gpu::JavaPack::ExternalDraw submission;
        bool translucent = draw.blend == gpu::kUiAlphaBlend || draw.premultiplied || draw.customBlend;
        if (layer == UiLayer::Hand && !glint && translucent) {
            const TexRec* rec = LookupUiTexture(draw.texture);
            if (gpu::PackOpaqueHand(rec && rec->binaryAlpha, draw.blend, draw.premultiplied, draw.customBlend,
                                    draw.depthWrite, draw.packOpaqueHand))
                translucent = false;
        }
        SelectPackMaterial(submission, layer, draw, glint, translucent);
        constexpr int maxLightLevel = 15;
        const int blockLevel =
            frame.fullbright ? maxLightLevel : (draw.blockLight >= 0 ? draw.blockLight : frame.eyeBlockLight);
        const int skyLevel =
            frame.fullbright ? maxLightLevel : (draw.skyLight >= 0 ? draw.skyLight : frame.eyeSkyLight);
        std::copy_n(draw.model, 16, submission.sourceModel.begin());
        submission.sourceBlockLight = blockLevel;
        submission.sourceSkyLight = skyLevel;
        if (draw.vertexLight)
            submission.vertexLight.assign(draw.vertexLight, draw.vertexLight + mesh.cpuVertices->size() * 2);
        else
            submission.sourceMesh = draw.mesh;
        if (!glint || !jpack->ReusePreviousGeometry(submission)) {
            submission.meshVertices = mesh.cpuVertices;
            submission.meshIndices = mesh.cpuIndices;
            submission.count = static_cast<uint32_t>(mesh.cpuIndices->size() / 3 * 3);
        }
        if (submission.count == 0)
            return true;
        submission.texture = texture;
        submission.depthTest = draw.depth || layer == UiLayer::Hand;
        submission.depthWrite = draw.depthWrite;
        submission.depthOp = ToRhi(draw.depthFunc);
        if (layer != UiLayer::Hand)
            submission.cull =
                gpu::PackCull(ToRhi(draw.cull), glm::determinant(glm::mat3(glm::make_mat4(draw.model))));
        submission.colorMask = conduit::color_mask::none;
        if (draw.colorWrite)
            submission.colorMask = submission.colorMask | conduit::color_mask::rgb;
        if (draw.alphaWrite)
            submission.colorMask = submission.colorMask | conduit::color_mask::a;
        submission.customBlend = draw.customBlend;
        submission.premultiplied = draw.premultiplied;
        submission.blendSrc = ToRhi(draw.blendSrc);
        submission.blendDst = ToRhi(draw.blendDst);
        submission.glintStrength = draw.glintStrength;
        submission.blend = translucent;
        submission.additive = draw.blend == gpu::kUiAdditiveBlend;
        std::memcpy(submission.entityColor, draw.overlay, sizeof(submission.entityColor));
        submission.castsShadow =
            layer == UiLayer::World && !submission.additive && draw.depthWrite && !glint &&
            (submission.kind == Kind::Entity || submission.kind == Kind::EntityTranslucent ||
             submission.kind == Kind::Block || submission.kind == Kind::Lightning);
        submission.shadowOnly = draw.shadowOnly;
        submission.player = draw.player;
        if (draw.entityType)
            submission.entityId = jpack->EntityIdFor(draw.entityType);
        if (draw.blockEntity)
            submission.blockEntityId = jpack->BlockIdFor(draw.blockEntity);
        if (draw.itemName)
            submission.itemId = jpack->ItemIdFor(draw.itemName);
        if (glint) {
            submission.glintBlend = true;
            submission.depthWrite = false;
            const float scrollU = draw.glintMatrix[0], scrollV = draw.glintMatrix[1];
            const float scale = draw.glintMatrix[2] > 0.0f ? draw.glintMatrix[2] : 0.5f;
            constexpr float glintAngleRadians = 0.17453292f;
            const float cosine = std::cos(glintAngleRadians), sine = std::sin(glintAngleRadians);
            const float textureMatrix[16] = {
                cosine * scale, sine * scale, 0, 0, -sine * scale, cosine * scale, 0, 0, 0, 0, 1, 0,
                scrollU,        scrollV,      0, 1};
            std::memcpy(submission.textureMatrix, textureMatrix, sizeof(textureMatrix));
        }
        jpack->QueueDraw(std::move(submission));
        return true;
    }

    void RenderContext_rhi::ApplyUiEffect(DrawState& state, gpu::UiInstance& instance,
                                          const UiDraw& draw) const {
        using Kind = UiEffect::Kind;
        using Factor = conduit::blend_factor;
        const UiEffect& effect = *draw.effect;
        Factor from = Factor::one, to = Factor::inv_src_alpha;
        float kind = 0;
        switch (effect.kind) {
        case Kind::Alpha:
            break;
        case Kind::Add:
            to = Factor::one;
            break;
        case Kind::Invert:
            from = Factor::inv_dst_color;
            to = Factor::inv_src_color;
            break;
        case Kind::Multiply:
            from = Factor::dst_color;
            break;
        case Kind::Screen:
            to = Factor::inv_src_color;
            break;
        case Kind::Replace:
            kind = 1;
            break;
        case Kind::Difference:
            kind = 2;
            break;
        case Kind::Blur:
            kind = 3;
            break;
        }
        // The shader gives premultiplied colours. The alpha of the picture stays.
        state.mask = conduit::color_mask::rgb;
        state.blend = true;
        state.srcColor = from;
        state.dstColor = to;
        state.srcAlpha = Factor::zero;
        state.dstAlpha = Factor::one;
        instance.params[0] = draw.premultiplied ? 1.0f : 0.0f;
        instance.params[1] = draw.opacity;
        instance.params[2] = 1.0f / static_cast<float>(std::max(1u, backdropW));
        instance.params[3] = 1.0f / static_cast<float>(std::max(1u, backdropH));
        std::memcpy(instance.overlay, effect.clip, sizeof(instance.overlay));
        const float values[4] = {effect.corner, effect.strength, effect.saturation, kind};
        std::memcpy(instance.glint, values, sizeof(instance.glint));
    }

    // Keep the particle path specialized for glint=false and avoid a call per draw.
#if __has_cpp_attribute(gnu::always_inline)
    [[gnu::always_inline]]
#elif defined(_MSC_VER)
    __forceinline
#endif
    void RenderContext_rhi::ApplyUiBlend(DrawState& state, const UiDraw& draw, bool glint) {
        if (draw.colorWrite)
            state.mask = state.mask | conduit::color_mask::rgb;
        if (draw.alphaWrite)
            state.mask = state.mask | conduit::color_mask::a;
        if (glint) {
            state.mask = conduit::color_mask::rgb;
            state.blend = true;
            state.srcColor = state.srcAlpha = conduit::blend_factor::one;
            state.dstColor = state.dstAlpha = conduit::blend_factor::one;
            if (draw.depth) {
                state.depthTest = true;
                state.depthOp = ToRhi(draw.depthFunc);
            }
        } else if (draw.premultiplied) {
            state.blend = true;
            state.srcColor = state.srcAlpha = conduit::blend_factor::one;
            state.dstColor = state.dstAlpha = conduit::blend_factor::inv_src_alpha;
        } else if (draw.customBlend) {
            state.blend = true;
            state.srcColor = ToRhi(draw.blendSrc);
            state.dstColor = ToRhi(draw.blendDst);
            state.srcAlpha = ToRhi(draw.blendSrc == BlendFactor::SrcAlpha ? BlendFactor::One : draw.blendSrc);
            state.dstAlpha = ToRhi(draw.blendDst);
        } else if (draw.blend == gpu::kUiAlphaBlend) {
            state.blend = true;
            state.srcColor = conduit::blend_factor::src_alpha;
            state.dstColor = conduit::blend_factor::inv_src_alpha;
            state.srcAlpha = conduit::blend_factor::one;
            state.dstAlpha = conduit::blend_factor::inv_src_alpha;
        } else if (draw.blend == gpu::kUiAdditiveBlend) {
            state.blend = true;
            state.srcColor = state.srcAlpha = conduit::blend_factor::src_alpha;
            state.dstColor = state.dstAlpha = conduit::blend_factor::one;
        }
    }

    bool RenderContext_rhi::UiSubmitParticleQuads(UiLayer layer, const UiDraw& draw,
                                                  std::span<const ParticleQuadInstance> quads) {
        // Do not change external shader-pack input ABI, entity shadow casters,
        // or tiny batches. Their original expanded vertices remain available.
        if (!initialized || !frameOpen || quads.size() < 4 || quads.size() > UINT32_MAX || PackRunning() ||
            packActive || javaActive || draw.shadowOnly || draw.glintTexture || draw.scissor ||
            draw.material != DrawMaterial::Particle ||
            (layer != UiLayer::World && layer != UiLayer::WorldLate) ||
            (layer == UiLayer::World && shadow.active && shadow.entities && draw.depth && draw.depthWrite &&
             draw.blend != gpu::kUiAdditiveBlend) ||
            PERLIN_ENV("PERLIN_NO_PARTICLE_INSTANCING"))
            return false;
        const Program program = draw.alphaCutoff >= kParticleCutoutThreshold
                                    ? Program::ParticleCutoutInstances
                                    : Program::ParticleInstances;
        if (ProgramIndex(program) < 0 ||
            !conduit::has(gpu.Caps().format_support(conduit::format::rgba32_float),
                          conduit::format_use::vertex) ||
            !conduit::has(gpu.Caps().format_support(conduit::format::rgb32_float),
                          conduit::format_use::vertex))
            return false;
        const auto* texture = LookupUiTexture(draw.texture);
        if (!texture)
            return false;
        const View view = layer == UiLayer::World ? View::Entity : View::Late;
        DrawState state = Base(program, draw.depth, draw.depthWrite, ToRhi(draw.depthFunc));
        state.layout = gpu::VertexLayout::ParticleInstanced;
        ApplyUiBlend(state, draw, false);
        // The quad includes both windings. For one-sided rasterization exactly
        // one survives per triangle, so emit one winding with culling off.
        // Materials that blended both sides retain their original two passes.
        const uint32_t indexCount = draw.cull == CullMode::None ? 12u : 6u;
        state.cull = conduit::cull_mode::none;
        state.alphaToCoverage = draw.alphaToCoverage;

        constexpr float corners[12] = {0, 0, 0, 1, 0, 0, 2, 0, 0, 3, 0, 0};
        // Both bindings have the same usage and alignment. Keep index storage
        // separate for devices with dedicated index rings.
        const auto bytes = static_cast<uint64_t>(quads.size()) * sizeof(ParticleInstance);
        const gpu::RingSlice verts = gpu.Ring(sizeof(corners) + bytes, 4);
        const gpu::RingSlice inds = gpu.IndexRing(indexCount * sizeof(uint32_t), kUiIndexAlignment);
        if (!verts.data || !inds.data)
            return false;
        auto instances = verts;
        instances.offset += sizeof(corners);
        instances.data += sizeof(corners);
        constexpr uint32_t indices[12] = {0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2};
        std::memcpy(verts.data, corners, sizeof(corners));
        std::memcpy(inds.data, indices, indexCount * sizeof(uint32_t));
        auto stream =
            std::as_writable_bytes(std::span(instances.data, quads.size() * sizeof(ParticleInstance)));
        // Slang drops precise on Metal and WGSL. Preserve both binary32
        // roundings and still use the instanced draw on those backends.
        bool basis =
            draw.particleBasis && (gpu.Api() == conduit::api::vulkan || gpu.Api() == conduit::api::d3d12);
#ifdef PERLIN_PREBUILT_PARTICLE_LAYOUT
        basis = false;
#endif
        if (draw.particleBasis && !basis) {
            for (size_t i = 0; i < quads.size(); ++i) {
                ParticleInstance expanded = quads[i].geometry;
                quads[i].geometry.ExpandCorners(expanded.positions, draw.particleBillboards);
                std::memcpy(instances.data + i * sizeof(expanded), &expanded, sizeof(expanded));
            }
        } else if (!conduit::stream_instances(stream, quads, &ParticleQuadInstance::geometry)) {
            return false;
        }
        const glm::mat4 matrix =
            gpu::FromCamera(glm::make_mat4(draw.model), frame.cameraPosition, frame.cameraRest);
        float rows[16];
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                rows[r * 4 + c] = matrix[c][r];
        uni.Set("u_particleModel", rows, 16);
        uni.Vec4("u_particleParams", draw.alphaCutoff, basis ? (draw.particleBillboards ? 2.0f : 1.0f) : 0.0f,
                 draw.glintStrength, static_cast<float>(draw.emissive));
        uni.Set("u_particleOverlay", draw.overlay, 4);
        uni.Set("u_particleGlint", draw.glintMatrix, 4);
        BindTexture("s_uiTex", texture->handle, texture->sampler);
        DrawCall dc;
        const bool ready = Prepare(view, state, dc);
        if (ready) {
            const Source v{verts.buffer, verts.offset}, i{inds.buffer, inds.offset};
            dc.instances = instances.buffer;
            dc.instanceOffset = instances.offset;
            dc.instanceCount = static_cast<uint32_t>(quads.size());
            dc.compactParticles = true;
            Push(view, dc, v, &i, conduit::index_type::u32, 0, indexCount);
        }
        ResetBindings();
        return ready;
    }

    bool RenderContext_rhi::UiSubmitSheets(UiLayer layer, const UiDraw& draw, std::span<const UiVertex> quads,
                                           std::span<const SheetPiece> pieces) {
        if (!initialized || !frameOpen || quads.empty() || quads.size() % kVerticesPerQuad ||
            pieces.empty() || PackRunning() || packActive || javaActive ||
            draw.material != DrawMaterial::Weather || layer != UiLayer::WorldLate ||
            PERLIN_ENV("PERLIN_NO_WEATHER_SHEETS"))
            return false;
        if (ProgramIndex(Program::WeatherSheets) < 0 ||
            !conduit::has(gpu.Caps().format_support(conduit::format::rgb32_float),
                          conduit::format_use::vertex))
            return false;
        const auto* texture = LookupUiTexture(draw.texture);
        if (!texture)
            return false;
        const auto fraction = [](float value) {
            return value - std::floor(value);
        };
        // A sheet needs the pieces from its first row of texels to its last, which depends on how far it
        // has fallen. One that is shifted sideways shows the left part of the texture once more on its right.
        struct Sheet {
            weather_visuals::PieceRun run;
            uint32_t quad;
        };
        std::vector<Sheet> order;
        order.reserve(quads.size() / kVerticesPerQuad);
        uint32_t most = 0;
        bool sideways = false;
        for (size_t i = 0; i < quads.size(); i += kVerticesPerQuad) {
            const float height = quads[i + 2].v - quads[i].v;
            if (!(height > 0.0f))
                continue;
            order.push_back(
                {weather_visuals::PiecesOf(pieces, fraction(quads[i].v), height), static_cast<uint32_t>(i)});
            most = std::max(most, order.back().run.end);
            sideways |= fraction(quads[i].u) > 0.0f;
        }
        std::ranges::stable_sort(order, {}, &Sheet::run);
        const size_t rows = (most + pieces.size() - 1) / pieces.size();
        const size_t columns = sideways ? 2 : 1;
        const size_t sheets = order.size(), parts = pieces.size() * rows * columns;
        constexpr size_t kMostParts = 4096;
        if (!sheets || parts > kMostParts)
            return false;

        using Corner = std::array<float, 3>;
        const size_t cornerBytes = parts * kVerticesPerQuad * sizeof(Corner);
        const size_t indexCount = parts * kIndicesPerQuad;
        const gpu::RingSlice verts = gpu.Ring(cornerBytes + sheets * sizeof(ParticleInstance), 4);
        const gpu::RingSlice inds = gpu.IndexRing(indexCount * sizeof(uint32_t), kUiIndexAlignment);
        if (!verts.data || !inds.data)
            return false;
        std::vector<Corner> corners;
        std::vector<uint32_t> indices;
        corners.reserve(parts * kVerticesPerQuad);
        indices.reserve(indexCount);
        for (size_t row = 0; row < rows; ++row)
            for (const SheetPiece& piece : pieces)
                for (size_t column = 0; column < columns; ++column) {
                    const auto first = static_cast<uint32_t>(corners.size());
                    const auto x = static_cast<float>(column), y = static_cast<float>(row);
                    corners.push_back({x + piece.u0, y + piece.v0, 0.0f});
                    corners.push_back({x + piece.u1, y + piece.v0, 0.0f});
                    corners.push_back({x + piece.u1, y + piece.v1, 0.0f});
                    corners.push_back({x + piece.u0, y + piece.v1, 0.0f});
                    for (const uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
                        indices.push_back(first + corner);
                }
        std::memcpy(verts.data, corners.data(), cornerBytes);
        std::memcpy(inds.data, indices.data(), indexCount * sizeof(uint32_t));
        const glm::dvec3 camera =
            glm::dvec3(glm::make_vec3(frame.cameraPosition)) + glm::dvec3(glm::make_vec3(frame.cameraRest));
        for (size_t i = 0; i < sheets; ++i) {
            const auto* quad = quads.data() + order[i].quad;
            const auto at = [&](int corner) {
                return glm::dvec3(quad[corner].x, quad[corner].y, quad[corner].z);
            };
            const glm::vec3 values[4] = {
                glm::vec3(at(0) - camera), glm::vec3(at(1) - at(0)), glm::vec3(at(3) - at(0)),
                glm::vec3(fraction(quad[0].u), fraction(quad[0].v), quad[2].v - quad[0].v)};
            ParticleInstance sheet{};
            static_assert(sizeof(sheet.positions) == sizeof(values));
            std::memcpy(sheet.positions, values, sizeof(values));
            sheet.abgr = quad[0].abgr;
            std::memcpy(verts.data + cornerBytes + i * sizeof(sheet), &sheet, sizeof(sheet));
        }

        DrawState state = Base(Program::WeatherSheets, draw.depth, draw.depthWrite, ToRhi(draw.depthFunc));
        state.layout = gpu::VertexLayout::ParticleInstanced;
        ApplyUiBlend(state, draw, false);
        state.cull = conduit::cull_mode::none;
        uni.Vec4("u_particleParams", draw.alphaCutoff, 0.0f, 0.0f, 0.0f);
        BindTexture("s_uiTex", texture->handle, texture->sampler);
        DrawCall dc;
        const bool ready = Prepare(View::Late, state, dc);
        if (ready) {
            const Source v{verts.buffer, verts.offset}, i{inds.buffer, inds.offset};
            dc.instances = verts.buffer;
            dc.compactParticles = true;
            const auto indicesPerPiece = static_cast<uint32_t>(columns * kIndicesPerQuad);
            for (size_t first = 0; first < sheets;) {
                const auto run = order[first].run;
                size_t end = first + 1;
                while (end < sheets && order[end].run == run)
                    ++end;
                dc.instanceOffset = verts.offset + cornerBytes + first * sizeof(ParticleInstance);
                dc.instanceCount = static_cast<uint32_t>(end - first);
                Push(View::Late, dc, v, &i, conduit::index_type::u32, run.first * indicesPerPiece,
                     (run.end - run.first) * indicesPerPiece);
                first = end;
            }
        }
        ResetBindings();
        return ready;
    }

    namespace {
        View UiView(UiLayer layer) {
            switch (layer) {
            case UiLayer::World:
                return View::Entity;
            case UiLayer::WorldLate:
                return View::Late;
            case UiLayer::Hand:
                return View::Hand;
            case UiLayer::Doll:
                return View::Doll;
            case UiLayer::HudDoll:
                return View::HudDoll;
            case UiLayer::Debug:
                return View::Debug;
            case UiLayer::Top:
                return View::Top;
            case UiLayer::Export:
                return View::ExportUi;
            case UiLayer::Gui:
                return View::Gui;
            }
            return View::Gui;
        }

        Program UiProgram(const UiDraw& draw, DrawMaterial domain, bool glint) {
            if (glint)
                return Program::EntityGlint;
            switch (domain) {
            case DrawMaterial::Particle:
                return draw.alphaCutoff >= kParticleCutoutThreshold ? Program::ParticleCutout
                                                                    : Program::Particle;
            case DrawMaterial::Weather:
                return Program::Weather;
            case DrawMaterial::Cracks:
                return Program::Cracks;
            case DrawMaterial::Nametag:
                return draw.texture ? Program::Ui : Program::Nametag;
            case DrawMaterial::Entity:
                if (draw.colorMask)
                    return Program::EntityMask;
                if (draw.emissive == kEntityEmissive)
                    return Program::EntityEmissive;
                if (draw.emissive == kEntityEmissiveOnly)
                    return Program::EntityEmissiveOnly;
                return Program::Entity;
            case DrawMaterial::Auto:
                return Program::Ui;
            }
            return Program::Ui;
        }
    }

    void RenderContext_rhi::UiSubmit(UiLayer layer, const UiDraw& input) {
        if (!initialized || !frameOpen)
            return;
        const bool inWorld = layer == UiLayer::World || layer == UiLayer::WorldLate || layer == UiLayer::Hand;
        if (const UiArea area = CurrentUiArea(); (area.x || area.y) && !inWorld && !input.wholeScreen) {
            UiDraw moved = input;
            UiEffect effect;
            moved.wholeScreen = true;
            moved.model[12] += area.x;
            moved.model[13] += area.y;
            moved.scissorRect[0] += area.x;
            moved.scissorRect[1] += area.y;
            if (input.effect) {
                effect = *input.effect;
                effect.clip[0] += area.x;
                effect.clip[1] += area.y;
                effect.clip[2] += area.x;
                effect.clip[3] += area.y;
                moved.effect = &effect;
            }
            return UiSubmit(layer, moved);
        }
        std::optional<UiDraw> animatedGlint;
        if (input.glintTexture) {
            if (frame.glintStrength <= 0.0f)
                return;
            animatedGlint = input;
            const auto millis = static_cast<uint64_t>(std::max(0.0, static_cast<double>(frame.timeSeconds)) *
                                                      frame.glintSpeed * 1000.0);
            auto glint = ui::MakeGlintTransform(millis);
            if (frame.glintScale != 1.0f) {
                for (float& m : glint.matrix)
                    m *= frame.glintScale;
            }
            std::copy_n(glint.matrix, 4, animatedGlint->glintMatrix);
            std::copy_n(glint.offset, 2, animatedGlint->glintOffset);
            animatedGlint->glintStrength *= frame.glintStrength;
            const bool world =
                layer == UiLayer::World || layer == UiLayer::WorldLate || layer == UiLayer::Hand;
            const float* color = !world             ? frame.glintUiColor
                                 : input.armorGlint ? frame.glintArmorColor
                                                    : frame.glintColor;
            if (color[3] <= 0.0f)
                color = frame.glintColor;
            uni.Set("u_uiGlintB", color, 4);
            if (frame.glintTexture)
                animatedGlint->glintTexture = frame.glintTexture;
        }
        const UiDraw& draw = animatedGlint ? *animatedGlint : input;
        UiMeshGpu* found = LookupUiMesh(draw.mesh);
        if (!found)
            return;
        UiMeshGpu& mesh = *found;
        const bool ranged = draw.indexCount != 0;
        if (ranged && (layer != UiLayer::Gui && layer != UiLayer::Top))
            return;
        const uint32_t first = ranged ? draw.firstIndex : 0;
        const uint32_t count = ranged ? draw.indexCount : mesh.iCount;
        if (first > mesh.iCount || count > mesh.iCount - first || !count)
            return;

        const TexRec* texture = draw.texture != 0 ? LookupUiTexture(draw.texture) : nullptr;
        const TexRec* glintRec = draw.glintTexture != 0 ? LookupUiTexture(draw.glintTexture) : nullptr;
        // An explicit, retired texture is not an intentional untextured draw.
        // Rendering it with the white fallback creates opaque colored squares.
        if (!gpu::ui_texture::ValidBinding(draw.texture, texture && texture->handle) ||
            !gpu::ui_texture::ValidBinding(draw.glintTexture, glintRec && glintRec->handle))
            return;
        const bool glint = glintRec != nullptr;
        if (PackRunning() && jpackGathered &&
            RouteToJavaPack(
                layer, draw, mesh,
                glint ? glintRec->handle : (texture ? texture->handle : conduit::texture_handle{}), glint))
            return;
        if (mesh.transient && mesh.lazyRing) {
            mesh.lazyRing = false;
            if (!mesh.cpuVertices || !mesh.cpuIndices || mesh.cpuVertices->empty() ||
                mesh.cpuIndices->empty())
                return;
            mesh.tv = gpu.Ring(static_cast<uint64_t>(mesh.cpuVertices->size()) * sizeof(UiVertex),
                               kUiVertexAlignment);
            mesh.ti = gpu.IndexRing(static_cast<uint64_t>(mesh.cpuIndices->size()) * sizeof(uint32_t),
                                    kUiIndexAlignment);
            if (!mesh.tv.data || !mesh.ti.data) {
                mesh.tv = mesh.ti = {};
                return;
            }
            std::memcpy(mesh.tv.data, mesh.cpuVertices->data(), mesh.cpuVertices->size() * sizeof(UiVertex));
            std::memcpy(mesh.ti.data, mesh.cpuIndices->data(), mesh.cpuIndices->size() * sizeof(uint32_t));
        }
        if (mesh.transient && !mesh.tv.data && !mesh.skinned)
            return;
        Source vertices, indices;
        if (mesh.transient) {
            vertices = {mesh.tv.buffer, mesh.tv.offset};
            indices = {mesh.ti.buffer, mesh.ti.offset};
        } else {
            const UiPage& page = uiPages[static_cast<size_t>(mesh.page)];
            vertices = {page.vb.Buffer(), static_cast<uint64_t>(mesh.vFirst) * sizeof(UiVertex)};
            indices = {page.ib.Buffer(), static_cast<uint64_t>(mesh.iFirst) * sizeof(uint32_t)};
        }
        View view = UiView(layer);

        if (layer == UiLayer::World && shadow.active && shadow.entities && !glint && draw.depth &&
            draw.depthWrite && draw.blend != gpu::kUiAdditiveBlend &&
            ProgramIndex(Program::EntityShadow) >= 0) {
            SetTransform(glm::make_mat4(draw.model));
            BindTexture("s_uiTex", texture ? texture->handle : gpu.White2D(),
                        texture ? texture->sampler : gpu::SamplerKind::LinearRepeat);
            SetMatrix(shadow.rasterE);
            uni.Mat4("u_shadowMtx", shadow.sampleE);
            DrawState ss = Base(Program::EntityShadow, true, true, conduit::compare_op::less);
            ss.layout = gpu::VertexLayout::Ui;
            ss.cull = conduit::cull_mode::none;
            ss.mask = conduit::color_mask::all;
            Submit(View::ShadowEntity, ss, vertices, &indices, conduit::index_type::u32, first, count);
            SetMatrix(mvp);
        }
        if (draw.shadowOnly)
            return;

        const glm::mat4 modelMatrix = glm::make_mat4(draw.model);
        const float opacity = layer == UiLayer::Doll ? draw.opacity * dollOpacity : draw.opacity;
        if (opacity <= 0.0f)
            return;

        const bool world = layer == UiLayer::World || layer == UiLayer::WorldLate;
        const bool entityView =
            world || layer == UiLayer::Hand || layer == UiLayer::Doll || layer == UiLayer::HudDoll;
        const glm::mat4 placement =
            world ? gpu::FromCamera(modelMatrix, frame.cameraPosition, frame.cameraRest) : modelMatrix;
        const DrawMaterial domain =
            draw.material == DrawMaterial::Auto && entityView ? DrawMaterial::Entity : draw.material;
        const bool effect = draw.effect && !glint && !entityView && ProgramIndex(Program::UiEffect) >= 0;
        const Program program = effect ? Program::UiEffect : UiProgram(draw, domain, glint);
        const bool readsBelow = effect && (draw.effect->kind == UiEffect::Kind::Blur ||
                                           draw.effect->kind == UiEffect::Kind::Difference);
        if (readsBelow && !EnsureBackdrop())
            return;

        DrawState state = Base(program, draw.depth && !glint, draw.depthWrite, ToRhi(draw.depthFunc));
        state.layout = gpu::VertexLayout::Ui;
        ApplyUiBlend(state, draw, glint);
        if (opacity < 1.0f && !state.blend) {
            state.blend = true;
            state.srcColor = conduit::blend_factor::src_alpha;
            state.dstColor = state.dstAlpha = conduit::blend_factor::inv_src_alpha;
            state.srcAlpha = conduit::blend_factor::one;
        }
        state.cull = ToRhi(draw.cull);
        state.alphaToCoverage = draw.alphaToCoverage;

        conduit::rect rect;
        const conduit::rect* scissor = nullptr;
        if (draw.scissor) {
            rect.x = std::max(0, draw.scissorRect[0]);
            rect.y = std::max(0, draw.scissorRect[1]);
            rect.width = static_cast<uint32_t>(std::max(0, draw.scissorRect[2]));
            rect.height = static_cast<uint32_t>(std::max(0, draw.scissorRect[3]));
            scissor = &rect;
        }

        if (!Instanced(program)) {
            BindTexture("s_uiTex", texture ? texture->handle : gpu.White2D(),
                        texture ? texture->sampler : gpu::SamplerKind::LinearRepeat);
            SetTransform(placement);
            Submit(view, state, vertices, &indices, conduit::index_type::u32, first, count, scissor);
            return;
        }
        state.layout = gpu::VertexLayout::UiInstanced;
        gpu::UiInstance inst{};
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                inst.modelRows[r][c] = placement[c][r];
        // The cutoff is compared with the faded alpha.
        inst.params[0] = draw.alphaCutoff * opacity;
        inst.params[1] = glint ? 1.0f : 0.0f;
        inst.params[2] = draw.glintStrength * opacity;
        inst.params[3] = static_cast<float>(draw.emissive);
        std::memcpy(inst.overlay, draw.overlay, sizeof(inst.overlay));
        std::memcpy(inst.glint, glint ? draw.glintMatrix : draw.overlayLight, sizeof(inst.glint));
        inst.material[0] = world && domain != DrawMaterial::Nametag ? 1.0f : 0.0f;
        // Premultiplied colors fade together with their alpha.
        inst.material[1] = draw.premultiplied ? opacity : 1.0f;
        inst.material[2] = 0.0f;
        inst.material[3] = opacity * (domain == DrawMaterial::Nametag ? draw.nametagOpacity : 1.0f);
        if (effect)
            ApplyUiEffect(state, inst, draw);
        // Everything after a draw that reads the picture goes into the pass that starts with it.
        if (readsBelow || !views[static_cast<size_t>(BackdropView(view))].draws.empty())
            view = BackdropView(view);
        float worldBounds[4] = {0, 0, 0, -1};
        // GUI, hand, doll and clipped draws never enter the world culler.
        if (world && !draw.scissor && mesh.bounds[3] >= 0.0f) {
            const glm::vec4 c = modelMatrix * glm::vec4(mesh.bounds[0], mesh.bounds[1], mesh.bounds[2], 1.0f);
            const float scale =
                std::sqrt(std::max({glm::dot(glm::vec3(modelMatrix[0]), glm::vec3(modelMatrix[0])),
                                    glm::dot(glm::vec3(modelMatrix[1]), glm::vec3(modelMatrix[1])),
                                    glm::dot(glm::vec3(modelMatrix[2]), glm::vec3(modelMatrix[2]))}));
            worldBounds[0] = c.x;
            worldBounds[1] = c.y;
            worldBounds[2] = c.z;
            worldBounds[3] = mesh.bounds[3] * scale;
        }
        // Retained HUD batches often differ only by texture. Share their instance
        // data within this frame without reading from write-combined upload memory.
        const bool flat = (view == View::Gui || view == View::Top || view == View::Debug) &&
                          builtinPrograms[static_cast<size_t>(program)];
        gpu::RingSlice slot;
        if (flat && lastHudSlice.data && std::memcmp(&inst, &lastHudInstance, sizeof(inst)) == 0) {
            slot = lastHudSlice;
        } else {
            slot = gpu.Ring(sizeof(inst), sizeof(inst));
            if (!slot.data)
                return;
            std::memcpy(slot.data, &inst, sizeof(inst));
            if (flat) {
                lastHudInstance = inst;
                lastHudSlice = slot;
            }
        }
        UiBindingKey bindings;
        bindings.texture = texture ? texture->handle : gpu.White2D();
        if (texture)
            bindings.sampler = texture->sampler;
        if (glint) {
            bindings.glint = glintRec->handle;
            bindings.glintSampler = glintRec->sampler;
        }
        if (effect) {
            // The taps of a wide blur stay a few texels apart.
            int level = 0;
            if (draw.effect->kind == UiEffect::Kind::Blur)
                while (level + 1 < kBackdropLevels &&
                       draw.effect->strength > 6.0f * static_cast<float>(1 << level))
                    ++level;
            bindings.glint = readsBelow ? backdrop[static_cast<size_t>(level)] : gpu.White2D();
            bindings.glintSampler = gpu::SamplerKind::LinearClamp;
        }
        bindings.view = view;
        bindings.state = state;
        DrawCall dc;
        if (PrepareUi(bindings, dc)) {
            DrawCall& queued =
                Push(view, dc, vertices, &indices, conduit::index_type::u32, first, count, scissor);
            queued.instances = slot.buffer;
            queued.instanceOffset = slot.offset;
            queued.cullable = world && worldBounds[3] >= 0.0f && !draw.scissor;
            std::memcpy(queued.bounds, worldBounds, sizeof(worldBounds));
            // Only plain opaque entity draws may be regrouped by state. Anything
            // blended, depth-equal (glint, eyes) or not writing depth keeps its place.
            queued.reorderable =
                view == View::Entity && domain == DrawMaterial::Entity && !glint && !state.blend &&
                draw.depth && draw.depthWrite && draw.colorWrite && !draw.scissor && !draw.alphaToCoverage &&
                (draw.depthFunc == DepthFunc::Less || draw.depthFunc == DepthFunc::LessEqual);
            queued.afterOpaque = view == View::Entity && !queued.reorderable && draw.depth && !draw.scissor;
            if (flat && ranged && first && !javaActive && !packActive && !PackRunning()) {
                auto& draws = views[static_cast<size_t>(view)].draws;
                if (draws.size() > 1 && gpu::JoinHudTriangles(draws[draws.size() - 2], queued))
                    draws.pop_back();
            }
        }
    }

    bool RenderContext_rhi::PrepareUi(const UiBindingKey& key, DrawCall& out) {
        const int program = ProgramIndex(key.state.program);
        const size_t slot = key.Slot();
        UiBinding* store = &uiBindings[slot];
        for (size_t i = 0; i < 4; ++i) {
            UiBinding& known = uiBindings[(slot + i) % uiBindings.size()];
            if (known.frame != gpu.FrameNumber()) {
                store = &known;
                break;
            }
            if (known.key != key)
                continue;
            store = &known;
            if (known.textureEpoch != gpu.TextureLifetimeEpoch() ||
                known.uniformRevision != uni.Revision(uni.For(gpu.ProgramInfo(program), program)))
                break;
            out.usesDepth = key.state.depthTest || key.state.depthWrite;
            out.pipeline = known.pipeline;
            out.textures = known.textures;
            out.uniformChunk = known.uniformChunk;
            out.uniformOffset = known.uniformOffset;
            out.builtinInstances = out.builtinUiOffsets = true;
            ResetBindings();
            return true;
        }
        BindTexture("s_uiTex", key.texture, key.sampler);
        if (key.glint)
            BindTexture("s_uiGlint", key.glint, key.glintSampler);
        const bool ready = Prepare(key.view, key.state, out);
        ResetBindings();
        if (ready && builtinPrograms[static_cast<size_t>(key.state.program)])
            *store = {key,
                      gpu.FrameNumber(),
                      gpu.TextureLifetimeEpoch(),
                      uni.Revision(uni.For(gpu.ProgramInfo(program), program)),
                      out.pipeline,
                      out.textures,
                      out.uniformChunk,
                      out.uniformOffset};
        return ready;
    }

    void RenderContext_rhi::DrawHudCursor(const ui::CursorLayers& layers) {
        if (!initialized || !frameOpen || !crosshair.used || width <= 0 || height <= 0)
            return;

        for (int i = 0; i < layers.count; ++i) {
            const auto& q = layers.quads[i];
            DrawCursorLayer(q.x, q.y, q.w, q.h, q.u, q.top, q.bottom);
        }
    }

    void RenderContext_rhi::DrawCursorLayer(float x, float y, float w, float h, float u, float top,
                                            float bottom) {
        const gpu::RingSlice tv = gpu.Ring(4 * sizeof(TextureVertex), 16);
        if (!tv.data)
            return;
        const float W = static_cast<float>(width), H = static_cast<float>(height);
        const auto nx = [&](float px) {
            return px / W * 2.0f - 1.0f;
        };
        const auto ny = [&](float py) {
            return 1.0f - py / H * 2.0f;
        };
        const float x0 = nx(std::round(x)), x1 = nx(std::round(x + w)), y0 = ny(std::round(y)),
                    y1 = ny(std::round(y + h));
        auto* v = reinterpret_cast<TextureVertex*>(tv.data);
        v[0] = {x0, y1, 0.0f, 0.0f, bottom};
        v[1] = {x1, y1, 0.0f, u, bottom};
        v[2] = {x1, y0, 0.0f, u, top};
        v[3] = {x0, y0, 0.0f, 0.0f, top};
        static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        SetMatrix(identity);
        uni.Vec4("u_modulator", 1.0f, 1.0f, 1.0f, 1.0f);
        BindTexture("s_sky", crosshair.handle, gpu::SamplerKind::PointClamp);
        DrawState state = Base(ProgramIndex(Program::SpriteUi) >= 0 ? Program::SpriteUi : Program::Celestial,
                               false, false, conduit::compare_op::less_equal);
        state.layout = gpu::VertexLayout::Texture;
        state.mask = conduit::color_mask::rgb;
        ApplyMaterial(state, "ui_crosshair");
        const Source vertices{tv.buffer, tv.offset};
        const Source indices{quadIdx, 0};
        const bool over = !views[static_cast<size_t>(View::GuiOver)].draws.empty();
        Submit(over ? View::GuiOver : View::Gui, state, vertices, &indices, conduit::index_type::u16, 0, 6);
    }
}
