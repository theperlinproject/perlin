// Terrain whose corners stay packed until the pixel shader must look like the plain terrain program,
// also where a dynamic light finds its place from the pixel and its depth.
#include "client/systems/renderer/gpu/device/GpuFeatures.hpp"
#include "client/systems/renderer/gpu/passes/PixelPosition.hpp"
#include "../support/ShaderPack.hpp"
#include <gtest/gtest.h>
#include <conduit/device.hpp>
#include <conduit/shader_library.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace conduit;

namespace {
    constexpr uint32_t kSize = 256, kTiles = 4, kUniformBytes = 4096;

    struct Corner {
        float pos[3];
        uint8_t color[4];
        float uv[2];
        uint8_t light[4];
    };
    static_assert(sizeof(Corner) == 28);

    glm::mat4 ReversedView() {
        const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(75.0f), 1.0f, 0.05f, 1000.0f);
        glm::mat4 reversed = proj;
        for (int c = 0; c < 4; ++c)
            reversed[c][2] = proj[c][3] - proj[c][2];
        return reversed * glm::lookAt(glm::vec3(0.0f), glm::vec3(0.13f, -0.1f, 1.0f), glm::vec3(0, 1, 0));
    }
}

TEST(PixelPosition, FindsThePlaceOfAPixel) {
    const glm::mat4 clip = ReversedView();
    const glm::mat4 back = perlin::gpu::RelativeFromPixel(clip, 32, 16, 1920, 1080);
    for (const glm::vec3 place : {glm::vec3(1, 2, 5), glm::vec3(-20, -8, 90), glm::vec3(60, 4, 250)}) {
        const glm::vec4 at = clip * glm::vec4(place, 1.0f);
        const glm::vec3 ndc = glm::vec3(at) / at.w;
        const glm::vec3 pixel{32 + (ndc.x + 1) * 960, 16 + (1 - ndc.y) * 540, ndc.z};
        const glm::vec4 found = back * glm::vec4(pixel, 1.0f);
        EXPECT_LT(glm::length(glm::vec3(found) / found.w - place), 0.002f * glm::length(place));
    }
}

class PackedTerrainGpu : public testing::TestWithParam<const char*> {};
INSTANTIATE_TEST_SUITE_P(Programs, PackedTerrainGpu,
                         testing::Values("terrain_solid", "terrain_cutout", "terrain_translucent"),
                         [](const testing::TestParamInfo<const char*>& info) {
                             return std::string(info.param);
                         });

TEST_P(PackedTerrainGpu, LooksLikeThePlainProgram) {
    const std::vector<uint8_t> pack = perlin::test::shaderPack();
    shader_library lib;
    std::string error;
    ASSERT_TRUE(lib.load(pack, &error)) << error;
    const std::array<std::string, 2> names{std::string(GetParam()) + "_hardware_lod",
                                           std::string(GetParam()) + "_packed_hardware_lod"};
    for (const auto& name : names)
        if (!lib.find(name.c_str()))
            GTEST_SKIP() << "the shader pack lacks " << name;
    instance_options io;
    io.validation = true;
    auto instance = create_instance(api::vulkan, io);
    if (!instance)
        GTEST_SKIP() << "no Vulkan";
    device_options options;
    options.validation = true;
    const auto usable = std::ranges::find_if(instance->adapters(), [](const auto& a) {
        return a.usable;
    });
    if (usable == instance->adapters().end())
        GTEST_SKIP() << "no usable Vulkan device";
    options.adapter_index = usable->index;
    auto dev = instance->create_device(options);
    ASSERT_TRUE(dev);
    if (!perlin::gpu::ReadsTriangleCorners(dev->caps().features))
        GTEST_SKIP() << "no barycentrics in the pixel shader";

    std::mt19937 rng(99);
    const glm::vec3 camera(12345.37f, 65.62f, -23456.21f);
    std::vector<Corner> corners;
    std::vector<uint32_t> indices;
    static const glm::vec3 sides[3][2] = {{{0, 0, 1}, {0, 1, 0}}, {{1, 0, 0}, {0, 0, 1}}, {{0, 1, 0}, {1, 0, 0}}};
    for (int i = 0; i < 3000; ++i) {
        const auto& side = sides[rng() % 3];
        const glm::vec3 p = glm::floor(camera) + glm::vec3(static_cast<int>(rng() % 48) - 24,
                                                           static_cast<int>(rng() % 24) - 12, rng() % 48 + 2);
        const auto first = static_cast<uint32_t>(corners.size());
        const uint32_t tile = rng() % kTiles;
        const bool even = rng() % 2;
        const auto light = static_cast<uint8_t>(rng() % 241);
        for (const auto& [a, b] : {std::pair{0, 0}, {1, 0}, {1, 1}, {0, 1}}) {
            const glm::vec3 q = p + side[0] * static_cast<float>(a) + side[1] * static_cast<float>(b);
            Corner c{{q.x, q.y, q.z}, {}, {static_cast<float>(a), static_cast<float>(b)}, {}};
            for (auto& channel : c.color)
                channel = static_cast<uint8_t>(128 + rng() % 128);
            c.light[0] = even ? light : static_cast<uint8_t>(rng() % 241);
            c.light[1] = even ? light : static_cast<uint8_t>(rng() % 241);
            c.light[2] = static_cast<uint8_t>(tile);
            corners.push_back(c);
        }
        for (const uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u})
            indices.push_back(first + k);
    }

    const auto buffer = [&](const void* data, size_t bytes, buffer_usage usage, const char* name) {
        buffer_desc desc;
        desc.size = bytes;
        desc.usage = usage;
        desc.memory = memory_class::upload;
        desc.name = name;
        const buffer_handle h = dev->create_buffer(desc);
        std::memcpy(dev->map(h), data, bytes);
        dev->flush(h, 0, bytes);
        return h;
    };
    const auto vb = buffer(corners.data(), corners.size() * sizeof(Corner), buffer_usage::vertex, "corners");
    const auto ib = buffer(indices.data(), indices.size() * 4, buffer_usage::index, "indices");

    // One uniform block for each program, without and with a light.
    const glm::mat4 clip = ReversedView();
    const glm::mat4 back = perlin::gpu::RelativeFromPixel(clip, 0, 0, kSize, kSize);
    std::vector<uint8_t> blocks(kUniformBytes * 4);
    for (size_t i = 0; i < 4; ++i) {
        const program_info& info = *lib.find(names[i % 2].c_str());
        const auto put = [&](const char* name, std::initializer_list<float> values) {
            if (const uniform_member* u = info.find_uniform(name)) {
                ASSERT_LE(u->offset + values.size() * 4, kUniformBytes);
                std::memcpy(blocks.data() + i * kUniformBytes + u->offset, values.begin(), values.size() * 4);
            }
        };
        const auto matrix = [&](const char* name, const glm::mat4& m) {
            if (const uniform_member* u = info.find_uniform(name))
                std::memcpy(blocks.data() + i * kUniformBytes + u->offset, glm::value_ptr(m), 64);
        };
        matrix("u_terrainClipFromRelative", clip);
        matrix("u_terrainRelativeFromPixel", back);
        put("u_camera", {camera.x, camera.y, camera.z, 0});
        put("u_chunk", {1, 0, 0, 0});
        put("u_fogColor", {0.6f, 0.7f, 0.9f, 1});
        put("u_fogEnv", {10, 60, 20, 50});
        put("u_fogSky", {0, 0, 1.0f / 50, 1.0f / 30});
        put("u_textureInfo", {1.0f / 16, 0, 5, 16});
        put("u_atlasGrid", {1, 1, 1, 0});
        put("u_dynParams", {i < 2 ? 0.0f : 2.0f, 1, 0, 240});
        put("u_dynLights", {2, -1, 9, 14});
        put("u_dynColors", {1, 1, 1, 1});
    }
    const auto uniforms = buffer(blocks.data(), blocks.size(), buffer_usage::uniform, "uniforms");

    const auto picture = [&](uint32_t layers, bool holes, texture_usage usage) {
        texture_desc desc;
        desc.dim = layers > 1 ? texture_dim::tex2d_array : texture_dim::tex2d;
        desc.width = desc.height = 16;
        desc.depth_or_layers = layers;
        desc.format = format::rgba8_unorm;
        desc.usage = usage | texture_usage::copy_dst;
        const auto texture = dev->create_texture(desc);
        constexpr uint32_t pitch = 256;
        std::vector<uint8_t> texels(size_t{pitch} * 16 * layers);
        std::vector<buffer_texture_copy> copies;
        for (uint32_t layer = 0; layer < layers; ++layer) {
            for (uint32_t y = 0; y < 16; ++y)
                for (uint32_t x = 0; x < 16; ++x) {
                    uint8_t* t = &texels[(size_t{layer} * 16 + y) * pitch + size_t{x} * 4];
                    t[0] = static_cast<uint8_t>(holes ? 128 + rng() % 128 : 15 + x * 16);
                    t[1] = static_cast<uint8_t>(holes ? 128 + rng() % 128 : 15 + y * 16);
                    t[2] = static_cast<uint8_t>(holes ? 128 + rng() % 128 : 15 + (x + y) * 8);
                    t[3] = holes && rng() % 4 == 0 ? 0 : 255;
                }
            buffer_texture_copy copy;
            copy.buffer_offset = uint64_t{layer} * 16 * pitch;
            copy.buffer_row_pitch = pitch;
            copy.layer = layer;
            copy.width = copy.height = 16;
            copies.push_back(copy);
        }
        const auto source = buffer(texels.data(), texels.size(), buffer_usage::copy_src, "texels");
        command_list* list = dev->acquire_command_list(queue_type::graphics);
        list->barrier(texture_barrier{texture, state::undefined, state::copy_dst});
        list->copy_buffer_to_texture(texture, source, copies);
        list->barrier(texture_barrier{texture, state::copy_dst, state::shader_read});
        dev->submit(queue_type::graphics, list);
        dev->wait_idle();
        return texture;
    };
    const auto atlas = picture(kTiles, true, texture_usage::sampled);
    const auto lightmap = picture(1, false, texture_usage::sampled);

    const auto both = shader_stage::vertex | shader_stage::fragment;
    const bind_layout_entry blockEntry[] = {{0, binding_type::uniform_buffer_dynamic, both}};
    const bind_layout_entry textureEntries[] = {{0, binding_type::sampled_texture, both},
                                                {1, binding_type::sampler, both},
                                                {2, binding_type::sampled_texture, both},
                                                {3, binding_type::sampler, both}};
    pipeline_layout_desc layout;
    layout.sets[0] = dev->create_bind_layout({blockEntry});
    layout.sets[1] = dev->create_bind_layout({textureEntries});
    const auto pipelineLayout = dev->create_pipeline_layout(layout);
    const bind_group_entry blockBinding[] = {{0, 0, {uniforms, 0, kUniformBytes}, {}, {}}};
    bind_group_desc group;
    group.layout = layout.sets[0];
    group.entries = blockBinding;
    const auto blockGroup = dev->create_bind_group(group);
    bind_group_entry textures[4];
    for (uint32_t i = 0; i < 4; ++i)
        textures[i].binding = i;
    textures[0].texture.texture = atlas;
    textures[0].texture.view_dim = texture_dim::tex2d_array;
    sampler_desc nearest;
    nearest.min = nearest.mag = nearest.mip = filter::nearest;
    nearest.u = nearest.v = address_mode::repeat;
    textures[1].sampler = dev->create_sampler(nearest);
    textures[2].texture.texture = lightmap;
    textures[3].sampler = dev->create_sampler({});
    group.layout = layout.sets[1];
    group.entries = textures;
    const auto textureGroup = dev->create_bind_group(group);

    texture_desc target;
    target.width = target.height = kSize;
    target.format = format::rgba8_unorm;
    target.usage = texture_usage::color_target | texture_usage::copy_src;
    const auto color = dev->create_texture(target);
    target.format = format::d32_float;
    target.usage = texture_usage::depth_target;
    target.optimized_depth_clear = 0.0f;
    const auto depth = dev->create_texture(target);

    std::array<pipeline_handle, 2> pipelines;
    for (size_t i = 0; i < 2; ++i) {
        const program_info& info = *lib.find(names[i].c_str());
        const auto shader = [&](shader_stage stage) {
            shader_desc desc;
            desc.stage = stage;
            desc.format = shader_format::spirv;
            desc.code = lib.code(info, stage, shader_target::spirv);
            desc.entry = shader_library::entry_for(stage, shader_target::spirv);
            desc.name = names[i].c_str();
            return dev->create_shader(desc);
        };
        graphics_pipeline_desc desc;
        desc.vertex = shader(shader_stage::vertex);
        desc.fragment = shader(shader_stage::fragment);
        desc.layout = pipelineLayout;
        desc.streams[0] = {sizeof(Corner), vertex_step::vertex};
        desc.stream_count = 1;
        desc.attributes[0] = {0, 0, format::rgb32_float, 0};
        desc.attributes[1] = {2, 0, format::rgba8_unorm, 12};
        desc.attributes[2] = {4, 0, format::rg32_float, 16};
        desc.attributes[3] = {5, 0, format::rgba8_unorm, 24};
        desc.attribute_count = 4;
        desc.raster.cull = cull_mode::none;
        desc.depth_stencil.depth_test = desc.depth_stencil.depth_write = true;
        desc.depth_stencil.depth_compare = compare_op::greater;
        desc.color_formats[0] = format::rgba8_unorm;
        desc.color_count = 1;
        desc.depth_format = format::d32_float;
        pipelines[i] = dev->create_graphics_pipeline(desc);
        ASSERT_TRUE(pipelines[i]) << names[i];
    }

    bool used = false;
    const auto draw = [&](size_t block) {
        command_list* list = dev->acquire_command_list(queue_type::graphics);
        list->barrier(texture_barrier{color, used ? state::copy_src : state::undefined, state::color_target});
        list->barrier(texture_barrier{depth, used ? state::depth_write : state::undefined, state::depth_write});
        used = true;
        rendering_desc pass;
        pass.color_count = 1;
        pass.colors[0].texture = color;
        pass.colors[0].load = load_op::clear;
        pass.depth.texture = depth;
        pass.depth.load = load_op::clear;
        pass.depth.clear_depth = 0.0f;
        list->begin_rendering(pass);
        list->set_viewport({0, 0, static_cast<float>(kSize), static_cast<float>(kSize), 0, 1});
        list->set_scissor({0, 0, kSize, kSize});
        list->set_pipeline(pipelines[block % 2]);
        const auto offset = static_cast<uint32_t>(block * kUniformBytes);
        list->set_bind_group(0, blockGroup, std::span(&offset, 1));
        list->set_bind_group(1, textureGroup);
        list->set_vertex_buffer(0, vb, 0);
        list->set_index_buffer(ib, index_type::u32, 0);
        list->draw_indexed(static_cast<uint32_t>(indices.size()), 1, 0, 0, 0);
        list->end_rendering();
        buffer_desc desc;
        desc.size = size_t{kSize} * kSize * 4;
        desc.usage = buffer_usage::copy_dst;
        desc.memory = memory_class::readback;
        const auto result = dev->create_buffer(desc);
        list->barrier(texture_barrier{color, state::color_target, state::copy_src});
        buffer_texture_copy copy;
        copy.buffer_row_pitch = kSize * 4;
        copy.width = copy.height = kSize;
        list->copy_texture_to_buffer(result, color, std::span(&copy, 1));
        dev->submit(queue_type::graphics, list);
        dev->wait_idle();
        dev->invalidate(result, 0, desc.size);
        const uint8_t* bytes = dev->map(result);
        return std::vector<uint8_t>(bytes, bytes + desc.size);
    };
    const auto plain = draw(0), packed = draw(1), plainLit = draw(2), packedLit = draw(3);
    // Rounding may move a channel by a step. An edge of a texel or of the lightmap may move a rare pixel.
    const auto compare = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, const char* what) {
        size_t apart = 0, drawn = 0;
        for (size_t i = 0; i < a.size(); i += 4) {
            drawn += a[i] != 0;
            int most = 0;
            for (size_t c = 0; c < 4; ++c)
                most = std::max(most, std::abs(a[i + c] - b[i + c]));
            apart += most > 1;
        }
        EXPECT_GT(drawn, kSize * kSize / 2) << what;
        EXPECT_LE(apart, kSize * kSize / 2000) << what;
    };
    compare(plain, packed, "without a light");
    compare(plainLit, packedLit, "with a light");
    EXPECT_NE(plain, plainLit) << "the light is in view";
    EXPECT_EQ(dev->debug_report(), "");
    dev->wait_idle();
}
