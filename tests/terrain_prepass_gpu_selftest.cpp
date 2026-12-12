// Pixel test for opaque terrain depth prepass and world attachment clearing.
//
// Renders random voxel terrain with the real built-in terrain vertex shader
// from the shader pack, once as the original single depth-tested pass and once
// as a depth-only prepass (terrain_depth) followed by the colour pass with an
// equal(-or-nearer) depth test and no depth writes. The images must match
// exactly. A strict "equal" variant checks that the two vertex shaders produce
// bit-identical depth. Consecutive frames also reuse the same attachments and
// check that missing colour draws never expose previous-frame pixels.
//
// Runs on any Vulkan device, including Mesa's software rasterizer; exits 77
// (skipped) when there is none.
#include <conduit/device.hpp>
#include <conduit/shader_library.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <tuple>
#include <vector>

using namespace conduit;

namespace {
    int failures = 0;
    void Check(bool ok, const char* what) {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok)
            ++failures;
    }

    constexpr uint32_t kW = 256, kH = 256;

    struct Vtx {
        float pos[3];
        uint8_t color[4];
        float uv[2];
        uint8_t light[4];
    };
    static_assert(sizeof(Vtx) == 28);

    struct Ctx {
        device* dev = nullptr;
        const shader_library* lib = nullptr;
        bind_layout_handle layout;
        pipeline_layout_handle pipeLayout;
        texture_handle color, depth;
        buffer_handle vb, ib, ubo;
        uint32_t indexCount = 0;
        uint32_t uboStride = 0;
    };

    shader_handle Shader(Ctx& c, const char* program, shader_stage stage) {
        const program_info* info = c.lib->find(program);
        if (!info)
            return {};
        const auto code = c.lib->code(*info, stage, shader_target::spirv);
        if (code.empty())
            return {};
        shader_desc sd;
        sd.stage = stage;
        sd.format = shader_format::spirv;
        sd.code = code;
        sd.entry = shader_library::entry_for(stage, shader_target::spirv);
        sd.name = program;
        return c.dev->create_shader(sd);
    }

    pipeline_handle Pipeline(Ctx& c, shader_handle vs, shader_handle fs, bool depthWrite, compare_op op,
                             color_mask mask, bool terrainInput) {
        graphics_pipeline_desc gp;
        gp.vertex = vs;
        gp.fragment = fs;
        gp.layout = c.pipeLayout;
        if (terrainInput) {
            gp.streams[0] = {sizeof(Vtx), vertex_step::vertex};
            gp.stream_count = 1;
            gp.attributes[0] = {0, 0, format::rgb32_float, 0};
            gp.attributes[1] = {2, 0, format::rgba8_unorm, 12};
            gp.attributes[2] = {4, 0, format::rg32_float, 16};
            gp.attributes[3] = {5, 0, format::rgba8_unorm, 24};
            gp.attribute_count = 4;
        } else {
            gp.streams[0] = {12, vertex_step::vertex};
            gp.stream_count = 1;
            gp.attributes[0] = {0, 0, format::rgb32_float, 0};
            gp.attribute_count = 1;
        }
        gp.raster.cull = cull_mode::none;
        gp.depth_stencil.depth_test = true;
        gp.depth_stencil.depth_write = depthWrite;
        gp.depth_stencil.depth_compare = op;
        gp.blend.targets[0].write_mask = mask;
        gp.color_formats[0] = format::rgba8_unorm;
        gp.color_count = 1;
        gp.depth_format = format::d32_float;
        return c.dev->create_graphics_pipeline(gp);
    }

    // Writes one program's uniform block (matrix, camera, fog colour) at `slot`.
    void Uniforms(std::vector<uint8_t>& block, const program_info& info, const glm::mat4& clip,
                  const glm::vec3& camera, const float fog[4]) {
        const auto put = [&](const char* name, const void* data, size_t bytes) {
            if (const uniform_member* u = info.find_uniform(name))
                std::memcpy(block.data() + u->offset, data, std::min<size_t>(bytes, u->bytes));
        };
        put("u_terrainClipFromRelative", glm::value_ptr(clip), 64);
        const glm::mat4 identity(1.0f);
        put("u_mvp", glm::value_ptr(identity), 64);
        const float cam[4] = {camera.x, camera.y, camera.z, 0.0f};
        put("u_camera", cam, 16);
        put("u_modulator", fog, 16);
        const float one[4] = {1, 0, 0, 0};
        put("u_chunk", one, 16);
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: terrain_prepass_gpu_selftest <shader pack>\n");
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<uint8_t> pack{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    shader_library lib;
    std::string error;
    if (!lib.load(pack, &error)) {
        std::fprintf(stderr, "shader pack: %s\n", error.c_str());
        return 1;
    }
    for (const char* p : {"terrain_solid", "terrain_depth", "screen"})
        if (!lib.find(p)) {
            std::printf("shader pack lacks %s: skipped\n", p);
            return 77;
        }

    instance_options io;
    io.validation = true;
    auto instance = create_instance(api::vulkan, io);
    if (!instance || instance->adapters().empty()) {
        std::printf("no Vulkan driver: skipped\n");
        return 77;
    }
    uint32_t pick = 0;
    bool found = false;
    for (const auto& a : instance->adapters())
        if (a.usable && !found) {
            pick = a.index;
            found = true;
            std::printf("     adapter: %s\n", a.name.c_str());
        }
    if (!found) {
        std::printf("no usable Vulkan adapter: skipped\n");
        return 77;
    }
    device_options dopts;
    dopts.adapter_index = pick;
    dopts.validation = true;
    auto dev = instance->create_device(dopts);
    if (!dev) {
        std::fprintf(stderr, "device creation failed\n");
        return 1;
    }

    Ctx c;
    c.dev = dev.get();
    c.lib = &lib;
    const bind_layout_entry entries[] = {
        {0, binding_type::uniform_buffer_dynamic, shader_stage::vertex | shader_stage::fragment}};
    c.layout = dev->create_bind_layout({entries});
    pipeline_layout_desc pl;
    pl.sets[0] = c.layout;
    c.pipeLayout = dev->create_pipeline_layout(pl);

    // --- Random voxel terrain far from the origin (stresses float precision).
    std::mt19937 rng(1234);
    const glm::vec3 base(12345.0f, 64.0f, -23456.0f);
    std::set<std::tuple<int, int, int, int>> faces;
    for (int i = 0; i < 6000; i++) {
        const int x = static_cast<int>(rng() % 48) - 24, y = static_cast<int>(rng() % 24) - 12,
                  z = static_cast<int>(rng() % 48) + 2, d = static_cast<int>(rng() % 6);
        faces.insert({x, y, z, d});
    }
    std::vector<Vtx> verts;
    std::vector<uint32_t> indices;
    static const int axes[6][2][3] = {{{0, 0, 1}, {0, 1, 0}}, {{0, 1, 0}, {0, 0, 1}}, {{1, 0, 0}, {0, 0, 1}},
                                      {{0, 0, 1}, {1, 0, 0}}, {{0, 1, 0}, {1, 0, 0}}, {{1, 0, 0}, {0, 1, 0}}};
    static const int origin[6][3] = {{1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {0, 0, 0}, {0, 0, 1}, {0, 0, 0}};
    for (auto [x, y, z, d] : faces) {
        const glm::vec3 p = base + glm::vec3(x + origin[d][0], y + origin[d][1], z + origin[d][2]);
        const glm::vec3 a(axes[d][0][0], axes[d][0][1], axes[d][0][2]),
            b(axes[d][1][0], axes[d][1][1], axes[d][1][2]);
        const uint8_t col[4] = {static_cast<uint8_t>(rng()), static_cast<uint8_t>(rng()),
                                static_cast<uint8_t>(rng()), 255};
        const uint32_t first = static_cast<uint32_t>(verts.size());
        for (glm::vec3 q : {p, p + a, p + a + b, p + b}) {
            Vtx v{};
            v.pos[0] = q.x;
            v.pos[1] = q.y;
            v.pos[2] = q.z;
            std::memcpy(v.color, col, 4);
            v.light[0] = 255;
            v.light[1] = 255;
            verts.push_back(v);
        }
        for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u})
            indices.push_back(first + k);
    }
    c.indexCount = static_cast<uint32_t>(indices.size());

    // Reversed-Z perspective (clear 0, nearer is greater), as the world views use.
    const glm::vec3 camera = base + glm::vec3(0.37f, 1.62f, -0.21f);
    glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(75.0f), 1.0f, 0.05f, 1000.0f);
    glm::mat4 reversed = proj;
    for (int col = 0; col < 4; col++)
        reversed[col][2] = proj[col][3] - proj[col][2];
    const glm::mat4 view = glm::lookAt(glm::vec3(0.0f), glm::vec3(0.13f, -0.1f, 1.0f), glm::vec3(0, 1, 0));
    const glm::mat4 clipFromRelative = reversed * view;

    const float fog[4] = {0.62f, 0.71f, 0.93f, 1.0f};
    const program_info& solidInfo = *lib.find("terrain_solid");
    const program_info& depthInfo = *lib.find("terrain_depth");
    c.uboStride = 1024;
    std::vector<uint8_t> ubo(2 * c.uboStride, 0);
    {
        std::vector<uint8_t> b(c.uboStride, 0);
        Uniforms(b, solidInfo, clipFromRelative, camera, fog);
        std::memcpy(ubo.data(), b.data(), b.size());
        std::fill(b.begin(), b.end(), 0);
        Uniforms(b, depthInfo, clipFromRelative, camera, fog);
        std::memcpy(ubo.data() + c.uboStride, b.data(), b.size());
    }

    const auto upload = [&](const void* data, size_t bytes, buffer_usage usage, const char* name) {
        buffer_desc bd;
        bd.size = bytes;
        bd.usage = usage;
        bd.memory = memory_class::upload;
        bd.name = name;
        buffer_handle h = dev->create_buffer(bd);
        std::memcpy(dev->map(h), data, bytes);
        dev->flush(h, 0, bytes);
        return h;
    };
    c.vb = upload(verts.data(), verts.size() * sizeof(Vtx), buffer_usage::vertex, "terrain vertices");
    c.ib = upload(indices.data(), indices.size() * 4, buffer_usage::index, "terrain indices");
    c.ubo = upload(ubo.data(), ubo.size(), buffer_usage::uniform, "uniforms");

    const bind_group_entry ge[] = {{0, 0, {c.ubo, 0, c.uboStride}, {}, {}}};
    bind_group_desc gd;
    gd.layout = c.layout;
    gd.entries = ge;
    const bind_group_handle group = dev->create_bind_group(gd);

    texture_desc td;
    td.width = kW;
    td.height = kH;
    td.format = format::rgba8_unorm;
    td.usage = texture_usage::color_target | texture_usage::copy_src;
    td.name = "colour";
    c.color = dev->create_texture(td);
    td.format = format::d32_float;
    td.usage = texture_usage::depth_target;
    td.optimized_depth_clear = 0.0f;
    td.name = "depth";
    c.depth = dev->create_texture(td);

    const shader_handle solidVs = Shader(c, "terrain_solid", shader_stage::vertex);
    const shader_handle depthVs = Shader(c, "terrain_depth", shader_stage::vertex);
    const shader_handle depthFs = Shader(c, "terrain_depth", shader_stage::fragment);
    const shader_handle screenFs = Shader(c, "screen", shader_stage::fragment);
    Check(solidVs && depthVs && depthFs && screenFs, "shaders load from the pack");
    // Colour = vertex colour: terrain_solid's VS forwards a_color0 to location 0,
    // which the screen fragment shader writes out unchanged.
    const pipeline_handle single =
        Pipeline(c, solidVs, screenFs, true, compare_op::greater, color_mask::all, true);
    const pipeline_handle prepass =
        Pipeline(c, depthVs, depthFs, true, compare_op::greater, color_mask::none, true);
    const pipeline_handle colourGe =
        Pipeline(c, solidVs, screenFs, false, compare_op::greater_equal, color_mask::all, true);
    const pipeline_handle colourEq =
        Pipeline(c, solidVs, screenFs, false, compare_op::equal, color_mask::all, true);
    Check(single && prepass && colourGe && colourEq, "pipelines build");
    if (failures)
        return 1;

    bool firstUse = true;
    const auto render = [&](auto&& body) {
        command_list* cl = dev->acquire_command_list(queue_type::graphics);
        cl->barrier(
            texture_barrier{c.color, firstUse ? state::undefined : state::copy_src, state::color_target});
        cl->barrier(
            texture_barrier{c.depth, firstUse ? state::undefined : state::depth_write, state::depth_write});
        firstUse = false;
        rendering_desc rd;
        rd.color_count = 1;
        rd.colors[0].texture = c.color;
        rd.colors[0].load = load_op::clear;
        rd.colors[0].clear = {fog[0], fog[1], fog[2], fog[3]};
        rd.depth.texture = c.depth;
        rd.depth.load = load_op::clear;
        rd.depth.clear_depth = 0.0f;
        cl->begin_rendering(rd);
        cl->set_viewport({0, 0, static_cast<float>(kW), static_cast<float>(kH), 0, 1});
        cl->set_scissor({0, 0, kW, kH});
        body(*cl);
        cl->end_rendering();
        buffer_desc bd;
        bd.size = kW * kH * 4;
        bd.usage = buffer_usage::copy_dst;
        bd.memory = memory_class::readback;
        const buffer_handle rb = dev->create_buffer(bd);
        cl->barrier(texture_barrier{c.color, state::color_target, state::copy_src});
        buffer_texture_copy r;
        r.buffer_row_pitch = kW * 4;
        r.width = kW;
        r.height = kH;
        cl->copy_texture_to_buffer(rb, c.color, std::span(&r, 1));
        dev->submit(queue_type::graphics, cl);
        dev->wait_idle();
        dev->invalidate(rb, 0, bd.size);
        const uint8_t* p = dev->map(rb);
        std::vector<uint8_t> out(p, p + bd.size);
        dev->destroy(rb);
        return out;
    };
    const auto terrain = [&](command_list& cl, pipeline_handle pipe, uint32_t uboSlot) {
        cl.set_pipeline(pipe);
        const uint32_t offset = uboSlot * c.uboStride;
        cl.set_bind_group(0, group, std::span<const uint32_t>(&offset, 1));
        cl.set_vertex_buffer(0, c.vb, 0);
        cl.set_index_buffer(c.ib, index_type::u32, 0);
        cl.draw_indexed(c.indexCount, 1, 0, 0, 0);
    };
    const auto reference = render([&](command_list& cl) {
        terrain(cl, single, 0);
    });
    const auto withPrepass = render([&](command_list& cl) {
        terrain(cl, prepass, 1);
        terrain(cl, colourGe, 0);
    });
    const auto strictEqual = render([&](command_list& cl) {
        terrain(cl, prepass, 1);
        terrain(cl, colourEq, 0);
    });
    // Reuse the populated render target but omit every colour draw. Both an
    // empty world and a depth-only frame must show the clear colour, not trails
    // from the previous terrain image.
    const auto depthOnly = render([&](command_list& cl) {
        terrain(cl, prepass, 1);
    });
    render([&](command_list& cl) {
        terrain(cl, single, 0);
    });
    const auto empty = render([](command_list&) {});

    const auto diff = [&](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
        size_t n = 0;
        for (size_t i = 0; i < a.size(); i += 4)
            n += std::memcmp(&a[i], &b[i], 4) != 0;
        return n;
    };
    size_t covered = 0, background = 0;
    const uint8_t fogBytes[4] = {static_cast<uint8_t>(std::lround(fog[0] * 255)),
                                 static_cast<uint8_t>(std::lround(fog[1] * 255)),
                                 static_cast<uint8_t>(std::lround(fog[2] * 255)), 255};
    for (size_t i = 0; i < reference.size(); i += 4) {
        if (std::memcmp(&reference[i], fogBytes, 4) == 0)
            ++background;
        else
            ++covered;
    }
    std::printf("     %zu faces, %zu covered and %zu background pixels\n", faces.size(), covered, background);
    Check(covered > kW * kH / 4 && background > 100, "scene has both terrain and background");
    const size_t dPre = diff(reference, withPrepass), dEq = diff(reference, strictEqual);
    std::printf("     differing pixels: prepass %zu, strict-equal %zu\n", dPre, dEq);
    Check(dPre == 0, "prepass + equal-or-nearer colour pass matches the single pass exactly");
    Check(dEq == 0, "terrain_depth and terrain_solid produce bit-identical depth");
    const auto allClear = [&](const std::vector<uint8_t>& pixels) {
        if (pixels.size() != kW * kH * 4)
            return false;
        for (size_t i = 0; i < pixels.size(); i += 4)
            if (std::memcmp(&pixels[i], fogBytes, 4) != 0)
                return false;
        return true;
    };
    Check(allClear(depthOnly), "a depth-only frame does not leak earlier terrain colour");
    Check(allClear(empty), "an empty frame fully clears previous terrain colour");

    const std::string report = dev->debug_report();
    if (!report.empty())
        std::printf("validation output:\n%s", report.c_str());
    Check(report.empty(), "no validation messages");
    dev->wait_idle();
    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
