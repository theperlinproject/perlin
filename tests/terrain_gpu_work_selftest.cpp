// Null-backend integration test. It validates real buffer uploads and the CPU
// scheduling/cache decisions; null does not execute shader instructions.
#include "client/systems/renderer/gpu/GpuTerrain.hpp"
#include "client/systems/renderer/gpu/TerrainVertexPacking.hpp"
#include "client/systems/renderer/gpu/TerrainIndexPattern.hpp"
#include <cstdio>
#include <cstring>
#include <set>
#include <utility>
using namespace perlin;
using namespace perlin::gpu;
namespace {
    void Put(std::vector<uint8_t>& v, uint32_t n, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i)
            v.push_back(static_cast<uint8_t>(n >> (8 * i)));
    }
    std::vector<uint8_t> Pack() {
        std::vector<uint8_t> index;
        Put(index, 0, 2);
        Put(index, 2, 4);
        for (const char* name : {"terrain_cull", "hiz_build"}) {
            const auto n = std::strlen(name);
            Put(index, static_cast<uint32_t>(n), 2);
            index.insert(index.end(), name, name + n);
            Put(index, 0, 4);
            Put(index, 0, 2);
            Put(index, 1, 1);
            Put(index, 2, 1);
            Put(index, 1, 1);
            Put(index, 0, 1);
            Put(index, 0, 4);
            Put(index, 4, 4);
        }
        std::vector<uint8_t> p;
        Put(p, 0x48534443, 4);
        Put(p, 1, 4);
        Put(p, static_cast<uint32_t>(index.size()), 4);
        Put(p, 0, 4);
        p.insert(p.end(), index.begin(), index.end());
        Put(p, 0x07230203, 4);
        return p;
    }
    Tessellator Quad(bool exact, unsigned count = 1) {
        Tessellator t;
        t.Begin();
        t.EnterSection(0);
        constexpr float p[4][3] = {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}};
        constexpr float c[4][3] = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
        constexpr float lo = 1.f / 4096.f, hi = 31.f / 4096.f;
        const float end = exact ? hi : 0.0031234f;
        const float uv[4][2] = {{lo, lo}, {end, lo}, {end, end}, {lo, end}};
        for (unsigned i = 0; i < count; ++i)
            t.AddQuad(p, c, uv, false, 0.f, 15.f);
        t.End();
        return t;
    }
}
int main() {
    Gpu g;
    GpuSettings s;
    s.api = conduit::api::none;
    s.width = s.height = 64;
    s.offscreen = true;
    s.terrainPageBytes = 16ull << 20;
    const auto pack = Pack();
    std::string error;
    if (!g.Init(s, pack, &error)) {
        std::printf("null init: %s\n", error.c_str());
        return 77;
    }
    ChunkMeshStore meshes;
    meshes.Init(g);
    meshes.SetVertexStride(kCompactVertexBytes);
    meshes.SetHalfUvPacking(true);
    GpuTerrain terrain;
    if (!terrain.Init(g, meshes))
        return 1;
    g.BeginFrame();
    auto a = Quad(true), b = Quad(false);
    if (!std::ranges::all_of(a.Vertices(), HalfUv) || std::ranges::all_of(b.Vertices(), HalfUv))
        return 2;
    meshes.Update(false, 0, 0, 16, a, 1);
    meshes.Update(false, 1, 0, 16, b, 1);
    if (meshes.Chunks() != 2 || meshes.Pages() != 2)
        return 3;
    bool packed = false, full = false;
    for (const auto& [key, chunk] : meshes.ChunkMap()) {
        (void)key;
        const auto stride = meshes.VertexStride(chunk.page);
        packed |= stride == 24;
        full |= stride == 28;
        if (stride != (chunk.cx == 0 ? 24u : 28u))
            return 4;
    }
    if (!packed || !full || !meshes.PackedVertexBytes())
        return 5;
    // Real GPU staging and readback in the null backend, both vertex layouts.
    for (const auto& [key, chunk] : meshes.ChunkMap()) {
        (void)key;
        const auto stride = meshes.VertexStride(chunk.page);
        const auto& tess = chunk.cx == 0 ? a : b;
        const auto& idx = tess.Indices(RenderLayer::Solid);
        const unsigned order[4] = {idx[0], idx[1], idx[2], idx[5]};
        const uint64_t end = uint64_t{chunk.vOff + 4} * stride;
        const std::array<Gpu::BufferSource, 1> sources{
            {{meshes.Vertices(chunk.page), conduit::state::vertex_buffer, end}}};
        const auto read = g.ReadBuffers(sources);
        if (read.size() != 1 || read[0].size() != end)
            return 12;
        std::array<uint8_t, 28> expected{};
        for (unsigned i = 0; i < 4; ++i) {
            const auto& vertex = tess.Vertices()[order[i]];
            if (stride == 20)
                PackValidatedHalfPosition(vertex, expected.data());
            else if (stride == 24)
                PackHalfUv(vertex, expected.data());
            else
                std::memcpy(expected.data(), &vertex, stride);
            if (std::memcmp(read[0].data() + uint64_t{chunk.vOff + i} * stride, expected.data(), stride))
                return 13;
        }
    }

    const uint64_t epoch = meshes.MeshEpoch();
    meshes.Update(false, 0, 0, 16, a, 1);
    meshes.Remove(false, 100, 100);
    if (epoch != meshes.MeshEpoch())
        return 6;
    GpuTerrain::FrameInput in{};
    in.caveCulling = false;
    in.faceCull = false;
    for (auto& plane : in.frustum.planes)
        plane[3] = 1.f;
    const auto record = [&](bool reused) {
        if (!terrain.Prepare(in))
            return false;
        auto* list = g.Dev().acquire_command_list(conduit::queue_type::graphics);
        if (!list)
            return false;
        conduit::fence_op ready{};
        g.FlushAtFrameStart(*list, &ready);
        terrain.RecordEarly(*list);
        const bool ok = terrain.ReusedEarly() == reused;
        g.FlushRings();
        g.SubmitFrameGraphics(*list, ready);
        terrain.CommitFrame();
        return ok;
    };
    if (!record(false))
        return 7;
    if (terrain.Debug().commandCapacity != 4096)
        return 24;
    g.EndFrame();
    for (int i = 0; i < 4; ++i) {
        g.BeginFrame();
        if (!record(true))
            return 8;
        g.EndFrame();
    }
    g.BeginFrame();
    in.camera[0] = 1.f;
    if (!record(false))
        return 9;
    g.EndFrame();
    g.BeginFrame();
    meshes.Update(false, 0, 0, 16, a, 2);
    if (!record(false))
        return 10;
    g.EndFrame();
    g.BeginFrame();
    if (!record(true))
        return 11;
    g.EndFrame();
    g.BeginFrame();
    if (!terrain.LocalIndices() || !meshes.LocalIndices())
        return 14;
    const uint64_t bytes = uint64_t{kLocalIndexCount} * sizeof(uint16_t);
    const std::array<Gpu::BufferSource, 1> sources{
        {{meshes.LocalIndices(), conduit::state::index_buffer, bytes}}};
    const auto read = g.ReadBuffers(sources);
    if (read.size() != 1 || read[0].size() != bytes)
        return 15;
    constexpr unsigned corners[] = {0, 1, 2, 0, 2, 3};
    for (uint32_t q = 0; q < kLocalQuadCount; ++q)
        for (unsigned i = 0; i < 6; ++i) {
            uint16_t got = 0;
            std::memcpy(&got, read[0].data() + (q * 6 + i) * 2, 2);
            if (got != q * 4 + corners[i])
                return 16;
        }
    const uint64_t oldPagePattern = (16ull << 20) / 24 / 4 * 6 * 4;
    if (meshes.IndexBytes() >= oldPagePattern)
        return 17;
    std::printf(
        "small-world index allocation: %llu bytes; old 16 MiB page would reserve at least %llu bytes\n",
        static_cast<unsigned long long>(meshes.IndexBytes()),
        static_cast<unsigned long long>(oldPagePattern));
    auto large = Quad(true, kLocalQuadCount + 19);
    meshes.Update(false, 2, 0, 16, large, 1);
    if (!record(false))
        return 18;
    const auto tally = terrain.RunReference(in, false);
    if (tally.indices != uint64_t{kLocalQuadCount + 21} * 6 || tally.commands != 4)
        return 19;
    for (bool faces : {false, true}) {
        const auto full = terrain.RunReference(in, faces);
        const auto estimate = terrain.RunReference(in, faces, false);
        if (full.indices != estimate.indices || full.sections != estimate.sections || estimate.commands)
            return 29;
    }
    g.EndFrame();
    g.BeginFrame();
    in.occlusion = true;
    in.depthWidth = 1920;
    in.depthHeight = 1080;
    if (!terrain.Prepare(in) || !terrain.Occluding())
        return 20;
    conduit::texture_desc td{};
    td.width = in.depthWidth;
    td.height = in.depthHeight;
    td.format = conduit::format::d32_float;
    td.usage = conduit::texture_usage::depth_target | conduit::texture_usage::sampled;
    const auto depth = g.Dev().create_texture(td);
    if (!depth)
        return 21;
    const auto recordDepth = [&](conduit::texture_handle texture, uint32_t builds) {
        auto* cmd = g.Dev().acquire_command_list(conduit::queue_type::graphics);
        if (!cmd)
            return false;
        conduit::fence_op ready{};
        g.FlushAtFrameStart(*cmd, &ready);
        terrain.RecordEarly(*cmd);
        terrain.RecordLate(*cmd, texture);
        const bool valid =
            terrain.GetStats().hizDispatches == 3 && terrain.GetStats().hizGroupBuilds == builds;
        g.FlushRings();
        g.SubmitFrameGraphics(*cmd, ready);
        terrain.CommitFrame();
        g.EndFrame();
        return valid;
    };
    if (!recordDepth(depth, 1))
        return 23;
    g.BeginFrame();
    if (!terrain.Prepare(in) || !recordDepth(depth, 0))
        return 30;
    g.Dev().wait_idle();
    g.ForgetTexture(depth);
    g.Dev().destroy(depth);
    g.BeginFrame();
    const auto replacement = g.Dev().create_texture(td);
    if (!replacement || !terrain.Prepare(in) || !recordDepth(replacement, 1))
        return 31;
    g.Dev().wait_idle();
    g.ForgetTexture(replacement);
    g.Dev().destroy(replacement);
    std::puts("1080p depth pyramid records three dispatches; descriptor reused and invalidated");
    g.BeginFrame();
    in.occlusion = false;
    in.depthWidth = in.depthHeight = 0;
    for (int i = 0; i < 520; ++i)
        meshes.Update(false, 10 + i % 32, 10 + i / 32, 16, a, 1);
    if (!record(false) || !terrain.NearFirst())
        return 25;
    std::vector<GpuTerrain::Draw> draws;
    terrain.Draws(RenderLayer::Solid, false, draws);
    const auto d = terrain.Debug();
    constexpr auto layers = static_cast<uint32_t>(GpuTerrain::kLayers.size());
    const auto solid = static_cast<uint32_t>(GpuTerrain::LayerSlot(RenderLayer::Solid));
    using Stream = std::pair<bool, uint32_t>; // near stream, page
    std::set<Stream> expected, actual;
    std::set<uint32_t> pages;
    for (uint32_t i = 0; i < terrain.RecordCount(); ++i) {
        const auto& r = terrain.RecordData()[i];
        if (r.bucket >= d.bucketCount || r.bucket % layers != solid)
            continue;
        const auto page = r.bucket / layers;
        pages.insert(page);
        const float lo[] = {r.minX, r.minY, r.minZ}, hi[] = {r.maxX, r.maxY, r.maxZ};
        float distanceSquared = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
            const float delta = in.camera[axis] - std::clamp(in.camera[axis], lo[axis], hi[axis]);
            distanceSquared += delta * delta;
        }
        // The fixture uses records on both sides of the 40-block boundary.
        // Include the conservative margin so no potentially occupied stream is skipped.
        if (distanceSquared <= 1617.0f)
            expected.emplace(true, page);
        if (distanceSquared >= 1583.0f)
            expected.emplace(false, page);
    }
    bool sawFar = false, sawNear = false;
    for (const auto& draw : draws) {
        const uint32_t bucket = draw.page * layers + solid;
        if (bucket >= d.bucketCount || !draw.maxDraws || draw.maxDraws > d.buckets[bucket * 2 + 1])
            return 26;
        const bool nearStream = draw.countOffset >= uint64_t{3} * d.bucketCount * 4;
        const uint64_t count = (uint64_t{nearStream ? 3u * d.bucketCount : 0u} + bucket) * 4;
        const uint64_t command =
            (uint64_t{d.buckets[bucket * 2]} + (nearStream ? d.commandCapacity : 0u)) * 20;
        if ((nearStream && sawFar) || draw.countOffset != count || draw.commandOffset != command ||
            !actual.emplace(nearStream, draw.page).second)
            return 27;
        sawNear |= nearStream;
        sawFar |= !nearStream;
    }
    if (!sawNear || !sawFar || actual != expected || actual.size() >= pages.size() * 2) {
        std::fprintf(stderr, "near-first streams: expected %zu, got %zu, pages %zu\n", expected.size(),
                     actual.size(), pages.size());
        return 26;
    }
    if (terrain.RunReference(in, false).indices != uint64_t{kLocalQuadCount + 541} * 6)
        return 28;
    g.EndFrame();
    std::puts("near-first stream bounds and ordering passed");
    g.Dev().wait_idle();
    terrain.Shutdown();
    g.BeginFrame();
    meshes.SetHalfUvPacking(true, true);
    meshes.Update(false, 100, 100, 16, a, 1);
    bool sawHalfPosition = false;
    for (const auto& [key, chunk] : meshes.ChunkMap()) {
        (void)key;
        if (chunk.cx != 100 || chunk.cz != 100)
            continue;
        const auto stride = meshes.VertexStride(chunk.page);
        if (stride != 20)
            return 30;
        const uint64_t end = uint64_t{chunk.vOff + 4} * stride;
        const std::array<Gpu::BufferSource, 1> sources{
            {{meshes.Vertices(chunk.page), conduit::state::vertex_buffer, end}}};
        const auto read = g.ReadBuffers(sources);
        if (read.size() != 1 || read[0].size() != end)
            return 31;
        const auto& idx = a.Indices(RenderLayer::Solid);
        const unsigned order[4] = {idx[0], idx[1], idx[2], idx[5]};
        std::array<uint8_t, 20> expected{};
        for (unsigned i = 0; i < 4; ++i) {
            PackValidatedHalfPosition(a.Vertices()[order[i]], expected.data());
            if (std::memcmp(read[0].data() + uint64_t{chunk.vOff + i} * stride, expected.data(), stride))
                return 32;
        }
        sawHalfPosition = true;
    }
    if (!sawHalfPosition)
        return 33;
    g.EndFrame();
    std::puts("20-byte vertex layout readback passed");
    g.Dev().wait_idle();
    meshes.Shutdown();
    g.Shutdown();
    std::puts(
        "mixed vertex layouts, unchanged chunk epochs, stationary reuse, camera/mesh invalidation, local index readback and large-section splits passed");
}
