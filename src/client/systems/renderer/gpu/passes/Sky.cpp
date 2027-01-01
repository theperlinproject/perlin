#include "client/systems/renderer/gpu/device/SafeMode.hpp"
#include "client/systems/renderer/gpu/context/RenderContextRhi.hpp"
#include "client/systems/renderer/gpu/terrain/CullWorkPolicy.hpp"
#include "client/systems/diagnostics/ProfileSettings.hpp"
#include <bit>

#include "client/systems/renderer/CustomSky.hpp"

#include "client/systems/gfx/MaterialDb.hpp"
#include "util/Env.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <thread>
#include <cstdio>
#include "util/Log.hpp"
#include "util/AndroidPerformance.hpp"
#include "util/ThreadPool.hpp"

namespace perlin {
    void RenderContext_rhi::UploadSkyTextures(const Texture& sun, const Texture& moon,
                                              const Texture& clouds) {
        if (!initialized)
            return;
        DropQueuedDraws();
        const auto create = [&](TexRec& rec, const Texture& texture, gpu::SamplerKind sampler,
                                const char* name) {
            FreeTexture(rec);
            if (texture.width <= 0 || texture.height <= 0)
                return;
            if (MakeTexture(rec, static_cast<uint32_t>(texture.width), static_cast<uint32_t>(texture.height),
                            1, 1, conduit::format::rgba8_unorm, sampler, name))
                gpu.WriteTexture(rec.handle, 0, 0, 0, rec.w, rec.h, texture.pixels.data());
        };
        sunSource = sun;
        moonSource = moon;
        cloudSource = clouds;
        create(sunTex, sun, gpu::SamplerKind::PointClamp, "sun");
        create(moonTex, moon, gpu::SamplerKind::PointClamp, "moon");
        create(cloudMapTex, clouds, gpu::SamplerKind::PointRepeat, "cloud map");
        cloudTexture.width = clouds.width;
        cloudTexture.height = clouds.height;
        cloudTexture.solid.assign(static_cast<size_t>(std::max(0, clouds.width)) * std::max(0, clouds.height),
                                  0);
        cloudTexture.bedrockSolid.assign(cloudTexture.solid.size(), 0);
        if (clouds.pixels.size() >= cloudTexture.solid.size() * 4) {
            for (size_t i = 0; i < cloudTexture.solid.size(); i++) {
                cloudTexture.solid[i] = clouds.pixels[i * 4 + 3] >= 10 ? 1 : 0;
                cloudTexture.bedrockSolid[i] = clouds.pixels[i * 4] != 0;
            }
        }
        ++cloudTextureRevision;
        cloudBuilt = false;
    }

    void RenderContext_rhi::UploadEndSkyTexture(const Texture& endSky) {
        if (!initialized)
            return;
        FreeTexture(endSkyTex);
        endSkySource = endSky;
        if (endSky.width <= 0 || endSky.height <= 0)
            return;
        if (MakeTexture(endSkyTex, static_cast<uint32_t>(endSky.width), static_cast<uint32_t>(endSky.height),
                        1, 1, conduit::format::rgba8_unorm, gpu::SamplerKind::PointRepeat, "end sky"))
            gpu.WriteTexture(endSkyTex.handle, 0, 0, 0, endSkyTex.w, endSkyTex.h, endSky.pixels.data());
    }

    namespace {
        constexpr float kHalfPi = 1.57079632679489661923f;
        constexpr conduit::color_mask kRgbA = conduit::color_mask::all;
        // Six quads, the first ones of the star indices.
        constexpr uint32_t kBoxIndices = 36;
    }
    namespace {
        Texture HalfSize(const Texture& in) {
            Texture out;
            out.width = std::max(1, in.width / 2);
            out.height = std::max(1, in.height / 2);
            out.pixels.resize(static_cast<size_t>(out.width) * out.height * 4);
            const size_t stride = static_cast<size_t>(in.width) * 4;
            const size_t right = in.width > 1 ? 4 : 0, below = in.height > 1 ? stride : 0;
            constexpr uint32_t everySecond = 0x00FF00FFu, half = 0x00020002u;
            for (int y = 0; y < out.height; y++) {
                const unsigned char* from = in.pixels.data() + static_cast<size_t>(y) * 2 * stride;
                unsigned char* to = out.pixels.data() + static_cast<size_t>(y) * out.width * 4;
                for (int x = 0; x < out.width; x++) {
                    uint32_t low = half, high = half;
                    for (const size_t at : {size_t{0}, right, below, below + right}) {
                        uint32_t pixel;
                        std::memcpy(&pixel, from + static_cast<size_t>(x) * 8 + at, 4);
                        low += pixel & everySecond;
                        high += (pixel >> 8) & everySecond;
                    }
                    const uint32_t mean = ((low >> 2) & everySecond) | (((high >> 2) & everySecond) << 8);
                    std::memcpy(to + static_cast<size_t>(x) * 4, &mean, 4);
                }
            }
            return out;
        }

        std::vector<TextureVertex> InsetSkyVertices(int w, int h) {
            const float cu = 2.0f / static_cast<float>(w), cv = 2.0f / static_cast<float>(h);
            std::vector<TextureVertex> box = BuildCustomSkyBox();
            for (size_t i = 0; i < box.size(); i++) {
                const int side = static_cast<int>(i / 4);
                const float u0 = static_cast<float>(side % 3) / 3.0f,
                            v0 = static_cast<float>(side / 3) / 2.0f;
                const float u1 = u0 + 1.0f / 3.0f, v1 = v0 + 0.5f;
                box[i].u = box[i].u <= u0 + 1e-6f ? u0 + cu : u1 - cu;
                box[i].v = box[i].v <= v0 + 1e-6f ? v0 + cv : v1 - cv;
            }
            const float fu = 0.5f / static_cast<float>(w), fv = 0.5f / static_cast<float>(h);
            for (TextureVertex v : BuildCustomSkyCube()) {
                v.u = v.u < 0.5f ? fu : 1.0f - fu;
                v.v = v.v < 0.5f ? fv : 1.0f - fv;
                box.push_back(v);
            }
            return box;
        }
    }

    void RenderContext_rhi::UploadCustomSkyTextures(const std::vector<Texture>& textures) {
        if (!initialized)
            return;
        DropQueuedDraws();
        for (TexRec& t : customSkyTex)
            FreeTexture(t);
        FreeCustomSkyVb();
        customSkyTex.clear();
        customSkyTex.resize(textures.size());
        customSkyVb.resize(textures.size());
        for (size_t i = 0; i < textures.size(); i++) {
            const Texture& t = textures[i];
            if (t.width <= 0 || t.height <= 0 ||
                t.pixels.size() < static_cast<size_t>(t.width) * t.height * 4)
                continue;
            constexpr size_t maxLevels = 12;
            std::vector<Texture> smaller;
            for (const Texture* last = &t;
                 (last->width > 1 || last->height > 1) && (last->width / 3) % 2 == 0 &&
                 (last->height / 2) % 2 == 0 && smaller.size() + 1 < maxLevels;
                 last = &smaller.back())
                smaller.push_back(HalfSize(*last));
            const size_t levels = smaller.size() + 1;
            if (!MakeTexture(customSkyTex[i], static_cast<uint32_t>(t.width), static_cast<uint32_t>(t.height),
                             1, static_cast<uint32_t>(levels), conduit::format::rgba8_unorm,
                             gpu::SamplerKind::LinearMipClamp, "custom sky")) {
                Log("sky", "texture {}: {}x{} with {} mip(s) could not be created", i, t.width, t.height,
                    levels);
                continue;
            }
            Log("sky", "texture {}: {}x{}, {} mip(s) uploaded", i, t.width, t.height, levels);
            for (size_t l = 0; l < levels; l++) {
                const Texture& level = l ? smaller[l - 1] : t;
                gpu.WriteTexture(customSkyTex[i].handle, 0, 0, 0, static_cast<uint32_t>(level.width),
                                 static_cast<uint32_t>(level.height), level.pixels.data(), 0,
                                 static_cast<uint32_t>(l));
            }
            const std::vector<TextureVertex> verts = InsetSkyVertices(t.width, t.height);
            customSkyVb[i] = gpu.CreateStatic(verts.data(), verts.size() * sizeof(TextureVertex),
                                              conduit::buffer_usage::vertex, "custom sky vertices");
        }
    }

    void RenderContext_rhi::ApplySkyBlend(DrawState& s, uint8_t blend, float b, float mod[4]) {
        using F = conduit::blend_factor;
        s.blend = true;
        s.mask = conduit::color_mask::rgb;
        s.srcAlpha = F::zero;
        s.dstAlpha = F::one;
        mod[0] = mod[1] = mod[2] = 1.0f;
        mod[3] = b;
        switch (static_cast<sky::Blend>(blend)) {
        case sky::Blend::Alpha:
            s.srcColor = F::src_alpha, s.dstColor = F::inv_src_alpha;
            break;
        case sky::Blend::Add:
            s.srcColor = F::src_alpha, s.dstColor = F::one;
            break;
        case sky::Blend::Subtract:
            s.srcColor = F::inv_dst_color, s.dstColor = F::zero;
            mod[0] = mod[1] = mod[2] = b, mod[3] = 1.0f;
            break;
        case sky::Blend::Multiply:
            s.srcColor = F::dst_color, s.dstColor = F::inv_src_alpha;
            mod[0] = mod[1] = mod[2] = b;
            break;
        case sky::Blend::Dodge:
            s.srcColor = F::one, s.dstColor = F::one;
            mod[0] = mod[1] = mod[2] = b, mod[3] = 1.0f;
            break;
        case sky::Blend::Burn:
            s.srcColor = F::zero, s.dstColor = F::inv_src_color;
            mod[0] = mod[1] = mod[2] = b, mod[3] = 1.0f;
            break;
        case sky::Blend::Screen:
            s.srcColor = F::one, s.dstColor = F::inv_src_color;
            mod[0] = mod[1] = mod[2] = b, mod[3] = 1.0f;
            break;
        case sky::Blend::Overlay:
            s.srcColor = F::dst_color, s.dstColor = F::src_color;
            mod[0] = mod[1] = mod[2] = b, mod[3] = 1.0f;
            break;
        case sky::Blend::Replace:
            s.blend = false;
            break;
        }
    }

    void RenderContext_rhi::DrawCustomSky(const glm::mat4& view, const glm::mat4& celestial,
                                          bool afterTerrain) {
        const SkyFrame& sky = frame.sky;
        const Source quad{quadIdx, 0};
        for (int i = 0; i < std::min(sky.customCount, SkyFrame::kMaxCustomLayers); i++) {
            const SkyFrame::CustomLayer& layer = sky.custom[i];
            DrawState s = Base(Program::Celestial, afterTerrain, false,
                               afterTerrain ? conduit::compare_op::equal : conduit::compare_op::less_equal);
            s.layout = gpu::VertexLayout::Texture;
            float mod[4];
            ApplySkyBlend(s, layer.blend, layer.brightness, mod);
            glm::mat4 rotation;
            std::memcpy(&rotation[0][0], layer.rotation, sizeof(layer.rotation));
            const size_t slot = static_cast<size_t>(layer.texture);
            if (layer.cubemap) {
                for (int face = 0; face < 6; face++) {
                    const size_t faceSlot = slot + static_cast<size_t>(face);
                    if (faceSlot >= customSkyTex.size() || !customSkyTex[faceSlot].used)
                        continue;
                    SetMatrix(glm::value_ptr(view));
                    uni.Vec4("u_modulator", mod[0], mod[1], mod[2], mod[3]);
                    BindTexture("s_sky", customSkyTex[faceSlot].handle, gpu::SamplerKind::LinearMipClamp);
                    const bool inset = faceSlot < customSkyVb.size() && customSkyVb[faceSlot];
                    Submit(skyView, s,
                           {inset ? customSkyVb[faceSlot] : customSkyCube,
                            static_cast<uint64_t>((inset ? 24 : 0) + face * 4) * sizeof(TextureVertex)},
                           &quad, conduit::index_type::u16, 0, 6);
                }
                continue;
            }
            if (slot >= customSkyTex.size() || !customSkyTex[slot].used)
                continue;
            const glm::mat4 pose = celestial * rotation;
            const conduit::buffer_handle box =
                slot < customSkyVb.size() && customSkyVb[slot] ? customSkyVb[slot] : customSkyBox;
            SetMatrix(glm::value_ptr(pose));
            uni.Vec4("u_modulator", mod[0], mod[1], mod[2], mod[3]);
            BindTexture("s_sky", customSkyTex[slot].handle, gpu::SamplerKind::LinearMipClamp);
            const Source quads{starIdx, 0};
            Submit(skyView, s, {box, 0}, &quads, conduit::index_type::u16, 0, kBoxIndices);
        }
    }

    void RenderContext_rhi::DrawEndSky(const glm::mat4& view) {
        if (endSkyTex.used) {
            SetMatrix(glm::value_ptr(view));
            uni.Vec4("u_modulator", 40.0f / 255.0f, 40.0f / 255.0f, 40.0f / 255.0f, 1.0f);
            BindTexture("s_sky", endSkyTex.handle, gpu::SamplerKind::PointRepeat);
            DrawState s = Base(Program::Celestial, false, false, conduit::compare_op::less_equal);
            s.layout = gpu::VertexLayout::Texture;
            s.mask = kRgbA;
            s.blend = true;
            s.srcColor = conduit::blend_factor::src_alpha;
            s.dstColor = conduit::blend_factor::inv_src_alpha;
            s.srcAlpha = conduit::blend_factor::one;
            s.dstAlpha = conduit::blend_factor::zero;
            const Source quads{starIdx, 0};
            Submit(View::World, s, {endSkyBox, 0}, &quads, conduit::index_type::u16, 0, kBoxIndices);
        }
        if (frame.sky.customCount > 0) {

            DrawCustomSky(view, glm::rotate(view, -kHalfPi, glm::vec3(0.0f, 1.0f, 0.0f)));
        }
        SetMatrix(mvp);
    }

    namespace {
        glm::mat4 FromArray(const float m[16]) {
            glm::mat4 out;
            std::memcpy(&out[0][0], m, sizeof(float) * 16);
            return out;
        }
    }

    // The sky fades into the colour of the fog. A plugin can give it a horizon of its own.
    void RenderContext_rhi::SetHorizon(bool own) {
        const auto& sky = frame.sky;
        if (!sky.ownHorizon)
            return;
        if (own)
            uni.Vec4("u_fogColor", sky.horizon[0], sky.horizon[1], sky.horizon[2], frame.fogColor[3]);
        else
            uni.Set("u_fogColor", frame.fogColor, 4);
    }

    bool RenderContext_rhi::DrawDepthSkyBackground() {
        const auto& sky = frame.sky;
        uni.Mat4("u_mvp", frame.skyViewProjection);
        uni.Vec4("u_skyDepth", 1.0f, 0.0f, 0.0f, 0.0f);
        uni.Vec4("u_modulator", sky.skyColor[0], sky.skyColor[1], sky.skyColor[2], 1.0f);
        SetHorizon(true);
        DrawState state = Base(Program::Sky, true, true, conduit::compare_op::less_equal);
        state.layout = gpu::VertexLayout::Terrain;
        state.mask = kRgbA;
        DrawCall draw;
        const bool ready = Prepare(View::World, state, draw) &&
                           gpu.Dev().get_pipeline_status(draw.pipeline) == conduit::pipeline_status::ready;
        if (ready) {
            const Source indices{fanIdx, 0};
            Push(View::World, draw, {topSky, 0}, &indices, conduit::index_type::u16, 0, skyFanIndexCount);
        }
        ResetBindings();
        SetHorizon(false);
        uni.Vec4("u_skyDepth", 0.0f, 0.0f, 0.0f, 0.0f);
        SetMatrix(mvp);
        return ready;
    }

    // Clearing the window to the colour of the fog writes every pixel, and on most frames nearly all of them
    // are drawn over. Only a clear to the fixed colour of a texture is free. The disc of the sky covers the
    // directions above the horizon, and this covers the rest with the same pipeline.
    void RenderContext_rhi::FillBelowSky() {
        const auto world = std::ranges::find_if(stages, [](const Stage& stage) {
            return stage.clearColor && stage.clearDepth && std::ranges::contains(stage.views, View::World);
        });
        if (world == stages.end())
            return;
        // Keep the clear when something could stay uncovered: after a pass that wrote only the depth, or
        // outside a view that is smaller than its target.
        const ViewData& area = views[static_cast<size_t>(View::World)];
        const uint32_t w = world->toScreen ? gpu.TargetWidth() : world->target.w;
        const uint32_t h = world->toScreen ? gpu.TargetHeight() : world->target.h;
        if (terrainPrepass || area.x || area.y || area.w < w || area.h < h)
            return;
        const float* clear = world->clear;
        uni.Vec4("u_skyDepth", 1.0f, 0.0f, 0.0f, 0.0f);
        uni.Vec4("u_modulator", clear[0], clear[1], clear[2], 1.0f);
        uni.Vec4("u_fogColor", clear[0], clear[1], clear[2], 1.0f);
        DrawState state = Base(Program::Sky, true, false, conduit::compare_op::equal);
        state.layout = gpu::VertexLayout::Terrain;
        state.mask = kRgbA;
        DrawCall draw;
        if (Prepare(skyView, state, draw) &&
            gpu.Dev().get_pipeline_status(draw.pipeline) == conduit::pipeline_status::ready) {
            const Source indices{fanIdx, 0};
            Push(skyView, draw, {belowSky, 0}, &indices, conduit::index_type::u16, 0, skyFanIndexCount);
            world->filled = true;
        }
        ResetBindings();
        uni.Set("u_fogColor", frame.fogColor, 4);
    }

    void RenderContext_rhi::DrawSky(bool afterTerrain, bool drawBackground) {
        const SkyFrame& sky = frame.sky;
        if (!sky.enabled) {
            if (sky.endSky && !javaActive)
                DrawEndSky(FromArray(frame.skyViewProjection));
            return;
        }
        const glm::mat4 view = FromArray(frame.skyViewProjection);

        const auto matrix = [&](const glm::mat4& m) {
            SetMatrix(glm::value_ptr(m));
        };
        if (afterTerrain && drawBackground && !javaActive) {
            matrix(view);
            FillBelowSky();
        }
        uni.Vec4("u_skyDepth", afterTerrain ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
        const auto drawState = [&](Program program, gpu::VertexLayout layout) {
            DrawState s = Base(program, afterTerrain, false,
                               afterTerrain ? conduit::compare_op::equal : conduit::compare_op::less_equal);
            s.layout = layout;
            s.mask = kRgbA;
            return s;
        };

        matrix(view);
        uni.Vec4("u_modulator", sky.skyColor[0], sky.skyColor[1], sky.skyColor[2], 1.0f);
        if (cloudMapTex.used)
            BindTexture("s_clouds", cloudMapTex.handle, gpu::SamplerKind::PointRepeat);
        if (javaActive) {
            BindShadowSampling();
            BindJavaExtras();
            Submit(skyView, drawState(Program::Sky, gpu::VertexLayout::Position), {screenTri, 0}, nullptr,
                   conduit::index_type::u32, 0, 3);
            ResetBindings();
            return;
        }
        SetHorizon(true);
        if (drawBackground) {
            const Source indices{fanIdx, 0};
            Submit(skyView, drawState(Program::Sky, gpu::VertexLayout::Terrain), {topSky, 0}, &indices,
                   conduit::index_type::u16, 0, skyFanIndexCount);
        }

        if (!javaActive && !softwareRayTracing && sky.sunrise[3] > 0.001f) {
            glm::mat4 pose = glm::rotate(view, kHalfPi, glm::vec3(1.0f, 0.0f, 0.0f));
            const float flip = std::sin(sky.sunAngle) < 0.0f ? 3.14159265358979323846f : 0.0f;
            pose = glm::rotate(pose, flip + kHalfPi, glm::vec3(0.0f, 0.0f, 1.0f));
            pose = glm::scale(pose, glm::vec3(1.0f, 1.0f, sky.sunrise[3]));
            matrix(pose);
            uni.Vec4("u_modulator", sky.sunrise[0], sky.sunrise[1], sky.sunrise[2], sky.sunrise[3]);
            DrawState s = drawState(Program::Sunrise, gpu::VertexLayout::Color);
            s.blend = true;
            s.srcColor = conduit::blend_factor::src_alpha;
            s.dstColor = conduit::blend_factor::inv_src_alpha;
            s.srcAlpha = conduit::blend_factor::one;
            s.dstAlpha = conduit::blend_factor::inv_src_alpha;
            const Source indices{sunriseIdx, 0};
            Submit(skyView, s, {sunriseVerts, 0}, &indices, conduit::index_type::u16, 0, sunriseIndexCount);
        }

        const glm::mat4 celestial = glm::rotate(view, -kHalfPi, glm::vec3(0.0f, 1.0f, 0.0f));
        if (!javaActive && sky.starBrightness > 0.0f) {
            matrix(glm::rotate(celestial, sky.starAngle, glm::vec3(1.0f, 0.0f, 0.0f)));
            uni.Vec4("u_modulator", sky.starBrightness, sky.starBrightness, sky.starBrightness,
                     sky.starBrightness);
            DrawState s = drawState(Program::Star, gpu::VertexLayout::Position);
            ApplyMaterial(s, "stars");
            const Source indices{starIdx, 0};
            Submit(skyView, s, {starVerts, 0}, &indices, conduit::index_type::u16, 0, starIndexCount);
        }
        if (sky.customCount > 0)
            DrawCustomSky(view, celestial, afterTerrain);
        const auto body = [&](float angle, float scale) {
            glm::mat4 pose = glm::rotate(celestial, angle, glm::vec3(1.0f, 0.0f, 0.0f));
            pose = glm::translate(pose, glm::vec3(0.0f, 100.0f, 0.0f));
            return glm::scale(pose, glm::vec3(scale, 1.0f, scale));
        };
        const Source quad{quadIdx, 0};
        const auto replaced = [&](int index, uint8_t blend, DrawState& s) {
            if (index < 0 || static_cast<size_t>(index) >= customSkyTex.size() || !customSkyTex[index].used)
                return false;
            float mod[4];
            ApplySkyBlend(s, blend, sky.rainBrightness, mod);
            uni.Vec4("u_modulator", mod[0], mod[1], mod[2], mod[3]);
            BindTexture("s_sky", customSkyTex[index].handle, gpu::SamplerKind::PointClamp);
            return true;
        };
        if (!javaActive && !softwareRayTracing && (sunTex.used || sky.sunTexture >= 0)) {
            matrix(body(sky.sunAngle, 30.0f * sky.sunScale));
            DrawState s = drawState(Program::Celestial, gpu::VertexLayout::Texture);
            if (!replaced(sky.sunTexture, sky.sunBlend, s)) {
                uni.Vec4("u_modulator", sky.sunTint[0], sky.sunTint[1], sky.sunTint[2], sky.rainBrightness);
                BindTexture("s_sky", sunTex.handle, gpu::SamplerKind::PointClamp);
                ApplyMaterial(s, "sun_moon");
            }
            Submit(skyView, s, {sunVerts, 0}, &quad, conduit::index_type::u16, 0, 6);
        }
        if (!javaActive && !softwareRayTracing && (moonTex.used || sky.moonTexture >= 0)) {
            matrix(body(sky.moonAngle, 20.0f * sky.moonScale));
            DrawState s = drawState(Program::Celestial, gpu::VertexLayout::Texture);
            if (!replaced(sky.moonTexture, sky.moonBlend, s)) {
                uni.Vec4("u_modulator", sky.moonTint[0], sky.moonTint[1], sky.moonTint[2],
                         sky.rainBrightness);
                BindTexture("s_sky", moonTex.handle, gpu::SamplerKind::PointClamp);
                ApplyMaterial(s, "sun_moon");
            }
            Submit(skyView, s, {moonVerts, static_cast<uint64_t>(sky.moonPhase) * 4 * sizeof(TextureVertex)},
                   &quad, conduit::index_type::u16, 0, 6);
        }
        if (sky.darkDisc && sky.customCount == 0) {
            matrix(glm::translate(view, glm::vec3(0.0f, 12.0f, 0.0f)));
            uni.Vec4("u_modulator", 0.0f, 0.0f, 0.0f, 1.0f);
            const Source indices{fanIdx, 0};
            Submit(skyView, drawState(Program::Sky, gpu::VertexLayout::Terrain), {bottomSky, 0}, &indices,
                   conduit::index_type::u16, 0, skyFanIndexCount);
        }
        SetHorizon(false);
        uni.Vec4("u_skyDepth", 0.0f, 0.0f, 0.0f, 0.0f);
        SetMatrix(mvp);
    }

    namespace {
        // Faces of one shape and shade that turn the same side to the camera differ only in their position.
        struct CloudFaceKind {
            std::array<float, 10> shape;
            std::array<glm::vec3, 2> normals;
            std::array<std::vector<uint8_t>, 4> vertices;
        };

        void PackClouds(const std::vector<TextureVertex>& faces, const std::array<float, 4>& color,
                        const float toward[3], uint8_t* out) {
            constexpr std::array<uint32_t, 6> corners{0, 1, 2, 2, 3, 0};
            constexpr uint32_t stride = gpu::kPackVertexBytes;
            static_assert(gpu::kPos == 0 && gpu::kColor == sizeof(glm::vec3));
            const glm::vec3 camera(toward[0], toward[1], toward[2]);
            std::vector<CloudFaceKind> kinds;
            size_t last = 0;
            for (size_t first = 0; first + 4 <= faces.size(); first += 4, out += corners.size() * stride) {
                const TextureVertex* v = &faces[first];
                std::array<glm::vec3, 4> at;
                for (size_t i = 0; i < 4; i++)
                    at[i] = {v[i].x, v[i].y, v[i].z};
                const glm::vec3 a = at[1] - at[0], b = at[2] - at[0], c = at[3] - at[0];
                const std::array<float, 10> shape{a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z, v->u};
                if (last >= kinds.size() || kinds[last].shape != shape) {
                    last = static_cast<size_t>(std::ranges::find(kinds, shape, &CloudFaceKind::shape) -
                                               kinds.begin());
                    if (last == kinds.size())
                        kinds.push_back(
                            {shape, {glm::cross(a, b), glm::cross(at[3] - at[2], at[0] - at[2])}, {}});
                }
                CloudFaceKind& kind = kinds[last];
                const bool firstAway = glm::dot(kind.normals[0], camera - at[0]) < 0.0f;
                const bool secondAway = glm::dot(kind.normals[1], camera - at[2]) < 0.0f;
                std::vector<uint8_t>& vertices = kind.vertices[firstAway + secondAway * 2];
                if (vertices.empty()) {
                    std::array<UiVertex, 4> quad;
                    for (size_t i = 0; i < 4; i++)
                        quad[i] = {v[i].x, v[i].y, v[i].z, CloudColor(color, v[i].u), 0.0f, 0.0f};
                    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                    gpu::JavaPack::BuildVertices(quad.data(), quad.size(), corners.data(), corners.size(),
                                                 identity, 0, 15, vertices, nullptr, toward);
                }
                for (size_t i = 0; i < corners.size(); i++) {
                    std::memcpy(out + i * stride, &at[corners[i]], sizeof(glm::vec3));
                    std::memcpy(out + i * stride + sizeof(glm::vec3),
                                vertices.data() + i * stride + sizeof(glm::vec3), stride - sizeof(glm::vec3));
                }
            }
        }
    }

    void RenderContext_rhi::DrawClouds() {
        // Built-in shader sky already integrates the block cloud volume.
        if (javaActive || packActive)
            return;
        const CloudDraw& cloudsIn = frame.cloud;
        CloudDraw clouds = cloudsIn;
        const bool pack = PackRunning();
        if (pack) {

            const std::string& mode = jpack->CloudSetting();
            if (mode == "off")
                return;
            if (mode == "fast")
                clouds.fancy = false;
            else if (mode == "fancy")
                clouds.fancy = true;
            if (cloudCpu.vertices.empty() && cloudBuilt && cloudIndexCount > 0)
                cloudBuilt = false;
        }
        material::Registry::Instance().Configure(clouds.fancy);
        if (!clouds.enabled || cloudTexture.solid.empty())
            return;

        const CloudFrame now =
            ComputeCloudFrame(frame.cameraPosition[0], frame.cameraPosition[1], frame.cameraPosition[2],
                              clouds.height, clouds.gameTicks, cloudTexture, clouds.bedrock);
        const auto upload = [&](CloudMesh&& mesh, const CloudFrame& builtFor, bool fancy, int range) {
            const uint32_t vertexCount = static_cast<uint32_t>(mesh.vertices.size());
            const uint32_t indexCount = static_cast<uint32_t>(mesh.indices.size());
            if (vertexCount > cloudVertexCapacity) {
                cloudVb.Destroy(gpu.Dev());
                cloudVertexCapacity = vertexCount + vertexCount / 4;
                cloudVb.Create(gpu.Dev(), cloudVertexCapacity, sizeof(TextureVertex),
                               conduit::buffer_usage::vertex, "cloud vertices");
            }
            if (indexCount > cloudIndexCapacity) {
                cloudIb.Destroy(gpu.Dev());
                cloudIndexCapacity = indexCount + indexCount / 4;
                cloudIndicesWritten = 0;
                cloudIb.Create(gpu.Dev(), cloudIndexCapacity, sizeof(uint32_t), conduit::buffer_usage::index,
                               "cloud indices");
            }
            if (vertexCount && indexCount) {
                gpu.WriteBuffer(cloudVb, 0, mesh.vertices.data(),
                                static_cast<uint64_t>(vertexCount) * sizeof(TextureVertex));
                // Every cloud mesh has the same quad indices, only more or fewer of them.
                if (indexCount > cloudIndicesWritten) {
                    gpu.WriteBuffer(cloudIb, uint64_t{cloudIndicesWritten} * sizeof(uint32_t),
                                    mesh.indices.data() + cloudIndicesWritten,
                                    uint64_t{indexCount - cloudIndicesWritten} * sizeof(uint32_t));
                    cloudIndicesWritten = indexCount;
                }
            }
            cloudIndexCount = vertexCount && indexCount ? indexCount : 0;
            // Culling regenerates indices from the cell ranges; use it only when
            // they describe exactly this mesh.
            cloudCells.clear();
            if (!mesh.cells.empty() && indexCount == vertexCount / 4 * 6 &&
                static_cast<uint64_t>(mesh.cells.back().firstFace) + mesh.cells.back().faceCount ==
                    vertexCount / 4) {
                cloudCells = std::move(mesh.cells);
                cloudBlocks = std::move(mesh.blocks);
            }
            if (PackRunning())
                cloudCpu = std::move(mesh);
            else
                cloudCpu = {};
            cloudSerial++;
            cloudMinY = cloudMaxY = 0.0f;
            for (size_t i = 0; i < cloudCpu.vertices.size(); i++) {
                const float y = cloudCpu.vertices[i].y;
                cloudMinY = i ? std::min(cloudMinY, y) : y;
                cloudMaxY = i ? std::max(cloudMaxY, y) : y;
            }
            cloudBuiltFrame = builtFor;
            cloudBuiltFancy = fancy;
            cloudBuiltRange = range;
            cloudBuilt = true;
        };
        if (cloudJobRunning && cloudJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto mesh = cloudJob.get();
            cloudJobRunning = false;
            if (cloudJobRevision == cloudTextureRevision && cloudJobFrame.position == now.position &&
                cloudJobFrame.bedrock == now.bedrock && cloudJobFancy == clouds.fancy &&
                cloudJobRange == clouds.rangeChunks)
                upload(std::move(mesh), cloudJobFrame, cloudJobFancy, cloudJobRange);
        }
        const bool stale = !cloudBuilt || now.position != cloudBuiltFrame.position ||
                           now.bedrock != cloudBuiltFrame.bedrock || clouds.fancy != cloudBuiltFancy ||
                           clouds.rangeChunks != cloudBuiltRange;
        const bool moved = now.cellX != cloudBuiltFrame.cellX || now.cellZ != cloudBuiltFrame.cellZ;
        // Keep drawing the last complete mesh while a replacement builds. Never
        // block the frame on a job started with different settings or textures.
        if ((stale || moved) && !cloudJobRunning) {
            cloudJobFrame = now;
            cloudJobFancy = clouds.fancy;
            cloudJobRange = clouds.rangeChunks;
            cloudJobRevision = cloudTextureRevision;
            cloudJob = std::async(std::launch::async, [tex = cloudTexture, now, fancy = clouds.fancy,
                                                       range = clouds.rangeChunks] {
                return BuildCloudMesh(tex, now, fancy, range);
            });
            cloudJobRunning = true;
        }
        if (!cloudBuilt || cloudBuiltFrame.bedrock != now.bedrock)
            return;
        if (!cloudIndexCount || !cloudVb.Buffer() || !cloudIb.Buffer())
            return;

        const auto wrapDelta = [](int d, int w) {
            if (w <= 0)
                return d;
            d %= w;
            if (d > w / 2)
                d -= w;
            else if (d < -w / 2)
                d += w;
            return d;
        };
        const float cellDx =
            static_cast<float>(wrapDelta(now.cellX - cloudBuiltFrame.cellX, cloudTexture.width)) *
            CloudCellSize(now.bedrock);
        const float cellDz =
            static_cast<float>(wrapDelta(now.cellZ - cloudBuiltFrame.cellZ, cloudTexture.height)) *
            CloudCellSize(now.bedrock);
        const auto visibleFaces = [&](const Frustum& frustum, float x, float y, float z) {
            if (UpdateCloudView(cloudCpu.view, cloudBlocks, frustum, x, y, z, cloudVisible, now.bedrock))
                cloudPackFaceRanges.clear();
            return cloudCpu.view.faceCount;
        };
        if (pack) {
            if (cloudCpu.vertices.empty())
                return;

            const float offset[3] = {-(now.xInCell + cellDx) + frame.cameraPosition[0],
                                     now.relativeBottomY + frame.cameraPosition[1],
                                     -(now.zInCell + cellDz) + frame.cameraPosition[2]};
            const float local[3] = {frame.cameraPosition[0] - offset[0], frame.cameraPosition[1] - offset[1],
                                    frame.cameraPosition[2] - offset[2]};
            const std::array<int, 3> side = {
                static_cast<int>(std::floor(local[0] / CloudCellSize(now.bedrock))),
                local[1] < cloudMinY    ? 0
                : local[1] <= cloudMaxY ? 1
                                        : 2,
                static_cast<int>(std::floor(local[2] / CloudCellSize(now.bedrock)))};
            const std::array<float, 4> color = {clouds.color[0], clouds.color[1], clouds.color[2],
                                                clouds.color[3]};
            if (cloudPackSerial != cloudSerial || cloudPackSide != side ||
                !SameCloudColors(cloudPackColor, color) || !cloudPackVb.Buffer()) {
                cloudPackCount = static_cast<uint32_t>(cloudCpu.vertices.size() / 4 * 6);
                if (cloudPackCount > cloudPackCapacity || !cloudPackVb.Buffer()) {
                    cloudPackVb.Destroy(gpu.Dev());
                    cloudPackCapacity = std::max(cloudPackCount + cloudPackCount / 4, 64u);
                    cloudPackVb.Create(gpu.Dev(), cloudPackCapacity, gpu::kPackVertexBytes,
                                       conduit::buffer_usage::vertex, "pack cloud vertices");
                }
                if (cloudPackVb.Buffer())
                    if (void* out =
                            gpu.StageBuffer(cloudPackVb, 0, uint64_t{cloudPackCount} * gpu::kPackVertexBytes))
                        PackClouds(cloudCpu.vertices, color, local, static_cast<uint8_t*>(out));
                cloudPackSerial = cloudSerial;
                cloudPackSide = side;
                cloudPackColor = color;
                // Face f is vertices [6f, 6f + 6) only when every index made a vertex
                // and the cell ranges describe this mesh.
                cloudPackFaceAligned =
                    !cloudCells.empty() && cloudPackCount == cloudCpu.indices.size() &&
                    (static_cast<uint64_t>(cloudCells.back().firstFace) + cloudCells.back().faceCount) * 6 ==
                        cloudCpu.indices.size();
            }
            if (!cloudPackCount || !cloudPackVb.Buffer())
                return;
            // Same frustum and padded block test as the built-in clouds, in camera-relative space.
            const Frustum cloudFrustum = Frustum::FromViewProjection(FromArray(
                frame.hasRelativeViewProjection ? frame.relativeViewProjection : frame.skyViewProjection));
            const float rel[3] = {offset[0] - frame.cameraPosition[0], offset[1] - frame.cameraPosition[1],
                                  offset[2] - frame.cameraPosition[2]};
            if (!CloudMeshVisible(cloudFrustum, rel[0], rel[1], rel[2], cloudBuiltRange, now.bedrock))
                return;
            std::vector<std::pair<uint32_t, uint32_t>> ranges;
            if (cloudPackFaceAligned) {
                if (!visibleFaces(cloudFrustum, rel[0], rel[1], rel[2]))
                    return;
                // Ranges share one binding; each costs only a draw call. Keep them
                // when they skip at least a quarter of the faces.
                constexpr size_t kMaxCloudRanges = 32;
                const uint64_t totalFaces = cloudPackCount / 6;
                if (cloudPackFaceRanges.empty())
                    VisibleCloudFaceRanges(cloudCells, cloudVisible, kMaxCloudRanges, cloudPackFaceRanges);
                uint64_t covered = 0;
                for (const CloudFaceRange& r : cloudPackFaceRanges)
                    covered += r.count;
                if (covered * 4 <= totalFaces * 3) {
                    ranges.reserve(cloudPackFaceRanges.size());
                    for (const CloudFaceRange& r : cloudPackFaceRanges)
                        ranges.emplace_back(r.first * 6, r.count * 6);
                }
            }
            gpu::JavaPack::ExternalDraw d;
            d.kind = gpu::JavaPack::ExternalDraw::Kind::Clouds;
            d.alphaRef = 0.1f;
            d.buffer = cloudPackVb.Buffer();
            d.count = cloudPackCount;
            d.ranges = std::move(ranges);
            d.hasOffset = true;
            std::copy_n(offset, 3, d.offset);
            d.depthTest = true;
            d.depthWrite = clouds.fancy;
            d.blend = true;
            jpack->QueueDraw(std::move(d));
            return;
        }
        const float offsetX = -(now.xInCell + cellDx);
        const float offsetZ = -(now.zInCell + cellDz);
        Source indices{cloudIb.Buffer(), 0};
        uint32_t indexCount = cloudIndexCount;
        if (!packActive) {
            const Frustum cloudFrustum = Frustum::FromViewProjection(FromArray(
                frame.hasRelativeViewProjection ? frame.relativeViewProjection : frame.skyViewProjection));
            if (!CloudMeshVisible(cloudFrustum, offsetX, now.relativeBottomY, offsetZ, cloudBuiltRange,
                                  now.bedrock))
                return;
            if (!cloudCells.empty()) {
                const uint32_t kept = visibleFaces(cloudFrustum, offsetX, now.relativeBottomY, offsetZ);
                if (!kept)
                    return;
                // Compaction costs an index upload whenever the visible block set
                // changes, so use it only when it removes at least a quarter.
                const uint64_t keptIndices = static_cast<uint64_t>(kept) * 6;
                if (keptIndices * 4 <= static_cast<uint64_t>(cloudIndexCount) * 3) {
                    if (cloudCulledSerial != cloudSerial || cloudCulledState != cloudVisible) {
                        cloudCulledScratch.clear();
                        cloudCulledScratch.reserve(static_cast<size_t>(keptIndices));
                        AppendVisibleCloudIndices(cloudCells, cloudVisible, cloudCulledScratch);
                        const auto count = static_cast<uint32_t>(cloudCulledScratch.size());
                        if (count > cloudCulledCapacity || !cloudCulledIb.Buffer()) {
                            if (cloudCulledIb.Buffer())
                                gpu.ForgetBuffer(cloudCulledIb.Buffer());
                            cloudCulledIb.Destroy(gpu.Dev());
                            cloudCulledCapacity = std::min(cloudIndexCount, count + count / 4);
                            if (!cloudCulledIb.Create(gpu.Dev(), cloudCulledCapacity, sizeof(uint32_t),
                                                      conduit::buffer_usage::index, "cloud visible indices"))
                                cloudCulledCapacity = 0;
                        }
                        cloudCulledCount = 0;
                        cloudCulledSerial = ~0u;
                        if (count && count <= cloudCulledCapacity && cloudCulledIb.Buffer()) {
                            gpu.WriteBuffer(cloudCulledIb, 0, cloudCulledScratch.data(),
                                            static_cast<uint64_t>(count) * sizeof(uint32_t));
                            cloudCulledCount = count;
                            cloudCulledSerial = cloudSerial;
                            cloudCulledState = cloudVisible;
                        }
                    }
                    if (cloudCulledCount && cloudCulledSerial == cloudSerial) {
                        indices = {cloudCulledIb.Buffer(), 0};
                        indexCount = cloudCulledCount;
                    }
                }
            }
        }

        // Clouds grow upwards from their height.
        uni.Vec4("u_cloudOffset", offsetX, now.relativeBottomY / clouds.thickness, offsetZ,
                 CloudCellSize(now.bedrock));
        uni.Set("u_cloudColor", clouds.color, 4);
        // Clouds intersect terrain. Match its camera-relative depth, view bob and temporal jitter.
        glm::mat4 cloudView = views[static_cast<size_t>(View::World)].proj;
        if (clouds.thickness != 1.0f)
            cloudView = glm::scale(cloudView, glm::vec3(1.0f, clouds.thickness, 1.0f));
        SetMatrix(glm::value_ptr(cloudView));
        DrawState s = Base(Program::Cloud, true, true, conduit::compare_op::less_equal);
        s.layout = gpu::VertexLayout::Texture;
        s.mask = conduit::color_mask::rgb;
        ApplyMaterial(s, "clouds");
        if (clouds.fancy)
            s.cull = cullMode == conduit::cull_mode::back    ? conduit::cull_mode::front
                     : cullMode == conduit::cull_mode::front ? conduit::cull_mode::back
                                                             : conduit::cull_mode::none;
        Submit(View::Late, s, {cloudVb.Buffer(), 0}, &indices, conduit::index_type::u32, 0, indexCount);
        SetMatrix(mvp);
    }

}
