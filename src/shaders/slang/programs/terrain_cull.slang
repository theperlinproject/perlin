
struct TerrainWire
{
    float minY;
    float maxY;
    uint first;
    uint bucket;
    uint faces[7];
    uint flags;
    int chunkX;
    int chunkZ;
    float side;
    uint cave;
};

struct SectionRecord
{
    float minX;
    float minY;
    float minZ;
    uint first;
    float maxX;
    float maxY;
    float maxZ;
    uint bucket;
    uint faces[7];
    uint flags;
    int chunkX;
    int chunkZ;
    uint caveSlot;
    uint caveBit;
};

SectionRecord unpackSection(TerrainWire w)
{
    SectionRecord r;
    r.chunkX = w.chunkX;
    r.chunkZ = w.chunkZ;
    r.minX = float(w.chunkX) * w.side;
    r.minZ = float(w.chunkZ) * w.side;
    r.maxX = r.minX + w.side;
    r.maxZ = r.minZ + w.side;
    r.minY = w.minY;
    r.maxY = w.maxY;
    r.first = w.first;
    r.bucket = w.bucket;
    [unroll] for (uint k = 0; k < 7; ++k)
        r.faces[k] = w.faces[k];
    r.flags = w.flags;
    r.caveSlot = w.cave == 0xffffffffu ? 0xffffffffu : w.cave >> 5u;
    r.caveBit = w.cave & 31u;
    return r;
}


struct CullParams
{
    float4 planes[6];
    float4 camera;
    float4 clipRow[4];
    uint recordCount;
    int cullRadius;
    int cameraChunkX;
    int cameraChunkZ;
    uint hizLevels;
    uint depthWidth;
    uint depthHeight;
    uint options;
    uint4 hizOffsets[4];
};

[[vk::binding(0, 0)]] StructuredBuffer<TerrainWire> records : register(t0, space0);
[[vk::binding(1, 0)]] StructuredBuffer<uint2> buckets : register(t1, space0);
[[vk::binding(2, 0)]] StructuredBuffer<uint> caveBits : register(t2, space0);
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> visibility : register(u3, space0);
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> commandsEarly : register(u4, space0);
[[vk::binding(5, 0)]] RWStructuredBuffer<uint> commandsLate : register(u5, space0);
[[vk::binding(6, 0)]] RWStructuredBuffer<Atomic<uint>> counts : register(u6, space0);
[[vk::binding(7, 0)]] RWStructuredBuffer<float> hiz : register(u7, space0);
[[vk::binding(8, 0)]] ConstantBuffer<CullParams> params : register(b8, space0);
struct TerrainTile
{
    uint4 x;
    uint4 z;
    uint4 y;
};
[[vk::binding(9, 0)]] StructuredBuffer<TerrainTile> tiles : register(t9, space0);
[[vk::binding(10, 0)]] RWStructuredBuffer<uint> commandsShadow : register(u10, space0);
// Every record index once, nearest first. The draws come out in about this order.
[[vk::binding(11, 0)]] StructuredBuffer<uint> recordOrder : register(t11, space0);

struct PushData
{
    uint mode;
    uint bucketCount;
    uint hizValid;
    uint chunkCount;
    uint sliceFirst;
    uint sliceEnd;
    uint pad0;
    uint pad1;
    float4 shadowPlanes[6];
};
[[vk::push_constant]] ConstantBuffer<PushData> push : register(b0, space15);

static const uint kFlagLod = 1u;
static const uint kOptFaces = 1u;
static const uint kOptCave = 2u;
static const uint kOptHiz = 4u;
static const uint kOptLocalIndices = 8u;
static const uint kOptNearFirst = 16u;
static const uint kOptReuseCoarse = 32u;
static const uint kOptFineDepth = 128u;
static const uint kOptPackedCorners = 256u;
static const uint kOptOrdered = 1024u;
// Ordinary early compute visits every previously visible section, so its
// existing one bit already certifies acceptance. Only rejects need a marker.
static const uint kEarlyAccepted = 1u;
static const uint kEarlyRejected = 3u;
static const uint kLocalIndexCount = 98298u;

struct TileBounds
{
    float3 lo;
    float3 hi;
    bool live;
    bool bounded;
};

TileBounds selectTile(uint i)
{
    TerrainTile tile = tiles[i >> 5u];
    uint group = (i >> 3u) & 3u;
    uint y = tile.y[group];
    uint2 xz = uint2(tile.x[group], tile.z[group]);
    int2 origin = int2(xz & 0x03ffffffu) - 33554432;
    int2 extent = int2(xz >> 26u) * 8;
    // Add the outward-rounded extent in integer space. At the world
    // border converting the origin to float first can lose a block.
    int2 end = origin + extent;
    TileBounds result;
    result.live = (y & (1u << (24u + (i & 7u)))) != 0u;
    result.bounded = all(extent > 0);
    result.lo = float3(origin.x, int(y & 4095u) - 2048, origin.y);
    result.hi = float3(end.x, int((y >> 12u) & 4095u) - 2048, end.y);
    return result;
}

bool insideBounds(float3 lo, float3 hi)
{
    for (uint i = 0; i < 6; i++)
    {
        float4 p = params.planes[i];
        float x = p.x >= 0.0f ? hi.x : lo.x;
        float y = p.y >= 0.0f ? hi.y : lo.y;
        float z = p.z >= 0.0f ? hi.z : lo.z;
        if (p.x * x + p.y * y + p.z * z + p.w < 0.0f)
            return false;
    }
    return true;
}

bool survivesCoarse(SectionRecord r)
{
    if (r.bucket == 0xFFFFFFFFu)
        return false;
    if ((r.flags & kFlagLod) == 0u && params.cullRadius > 0)
    {
        int dx = r.chunkX - params.cameraChunkX;
        int dz = r.chunkZ - params.cameraChunkZ;
        // Same rounded footprint as ChunkTrackingView.isInViewDistance in Java 26.3.
        int reach = params.cullRadius;
        dx = max(0, abs(dx) - 1);
        dz = max(0, abs(dz) - 1);
        if (dx >= reach || dz >= reach || dx * dx + dz * dz >= reach * reach)
            return false;
    }
    if ((params.options & kOptCave) != 0u && r.caveSlot != 0xFFFFFFFFu && r.caveBit < 32u)
    {
        if ((caveBits[r.caveSlot] & (1u << r.caveBit)) == 0u)
            return false;
    }
    return insideBounds(float3(r.minX,r.minY,r.minZ), float3(r.maxX,r.maxY,r.maxZ));
}

float4 toClip(float3 p)
{
    float4 v = float4(p, 1.0f);
    return float4(dot(params.clipRow[0], v), dot(params.clipRow[1], v), dot(params.clipRow[2], v),
                  dot(params.clipRow[3], v));
}

// A failed coarse sample may only see sky outside the projected box.
// Test its intersecting children, never the sparse base mip.
bool coveredChild(uint at, uint level, int x, int y, int2 p0, int2 p1, float nearest)
{
    if (nearest < hiz[at])
        return true;
    if (level < 2u || (params.options & 512u) == 0u)
        return false;
    uint child = level - 1u;
    int2 origin = int2(x, y) * 2;
    int2 lo = max(origin, p0 >> int(level));
    int2 hi = min(origin + 1, p1 >> int(level));
    if (all(lo == origin) && all(hi == origin + 1))
        return false;
    uint stride = ((params.depthWidth - 1u) >> level) + 1u;
    uint offset = params.hizOffsets[child >> 2u][child & 3u];
    for (int cy = lo.y; cy <= hi.y; ++cy)
        for (int cx = lo.x; cx <= hi.x; ++cx)
            if (!(nearest < hiz[offset + uint(cy) * stride + uint(cx)]))
                return false;
    return true;
}

// A failed coarse sample may only see sky outside the projected box.
// Test its intersecting children, never the sparse base mip.
bool coveredCell(uint at, uint level, int x, int y, int2 p0, int2 p1, float nearest)
{
    if (nearest < hiz[at])
        return true;
    if (level < 2u || (params.options & 512u) == 0u)
        return false;
    uint child = level - 1u;
    int2 origin = int2(x, y) * 2;
    int2 lo = max(origin, p0 >> int(level));
    int2 hi = min(origin + 1, p1 >> int(level));
    // Touching all four children can still leave uncovered grandchildren.
    if (all(p0 <= (origin << int(level))) && all(p1 >= (((origin + 2) << int(level)) - 1)))
        return false;
    uint stride = ((params.depthWidth - 1u) >> level) + 1u;
    uint offset = params.hizOffsets[child >> 2u][child & 3u];
    for (int cy = lo.y; cy <= hi.y; ++cy)
        for (int cx = lo.x; cx <= hi.x; ++cx)
            if (!coveredChild(offset + uint(cy) * stride + uint(cx), child, cx, cy, p0, p1, nearest))
                return false;
    return true;
}

bool occluded(SectionRecord r)
{
    float3 c = params.camera.xyz;
    if (c.x >= r.minX && c.x <= r.maxX && c.y >= r.minY && c.y <= r.maxY && c.z >= r.minZ && c.z <= r.maxZ)
        return false;
    float2 minNdc = float2(1.0f, 1.0f);
    float2 maxNdc = float2(-1.0f, -1.0f);
    float nearest = 0.0f;
    for (uint i = 0; i < 8; i++)
    {
        float3 p = float3((i & 1u) != 0u ? r.maxX : r.minX, (i & 2u) != 0u ? r.maxY : r.minY,
                          (i & 4u) != 0u ? r.maxZ : r.minZ);
        float4 clip = toClip(p);
        if (clip.w <= 1e-3f)
            return false;
        float3 ndc = clip.xyz / clip.w;
        minNdc = min(minNdc, ndc.xy);
        maxNdc = max(maxNdc, ndc.xy);
        nearest = max(nearest, ndc.z);
    }
    // The viewport transform is monotone in X and reverses Y. Transform
    // only the extrema, retaining the same half-pixel rounding and clamping.
    float2 lo = float2(minNdc.x * 0.5f + 0.5f, 0.5f - maxNdc.y * 0.5f);
    float2 hi = float2(maxNdc.x * 0.5f + 0.5f, 0.5f - minNdc.y * 0.5f);
    if (hi.x < 0.0f || hi.y < 0.0f || lo.x > 1.0f || lo.y > 1.0f)
        return false;
    lo = saturate(lo);
    hi = saturate(hi);
    float2 size = float2(float(params.depthWidth), float(params.depthHeight));
    // hiz_build only stores corner texels of mip zero. The one-pixel
    // expansion on both sides makes every interior interval >= 3 pixels.
    int2 p0 = max(int2(lo * size) - 1, int2(0, 0));
    int2 p1 = min(int2(hi * size) + 1, int2(params.depthWidth, params.depthHeight) - 1);
    int extent = max(p1.x - p0.x, p1.y - p0.y) + 1;
    // Smallest mip whose footprint covers the rectangle, capped by the
    // actual pyramid. firstbithigh is defined for the positive argument.
    uint level = uint(firstbithigh(uint(max(extent - 1, 1))));
    // Test smaller cells so a distant gap next to the projected bounds
    // doesn't keep an entire section alive. At most 5x5 before the cap.
    // Never refine into the sparse base level.
    if ((params.options & kOptFineDepth) != 0u && level > 1u)
        level -= min(level - 1u, 2u);
    level = min(level, params.hizLevels - 1u);
    int shift = int(level) + 1;
    uint w = ((params.depthWidth - 1u) >> shift) + 1u;
    // Both endpoints are already in [0, size - 1]. The mip uses ceil
    // division, so shifting them cannot produce an out-of-range address.
    int x0 = p0.x >> shift;
    int y0 = p0.y >> shift;
    int x1 = p1.x >> shift;
    int y1 = p1.y >> shift;
    // With one-pixel expansion, level zero is only selected at the
    // viewport corners. Mirror the producer's 3x3 layout, including odd edges.
    if (level == 0u && (params.options & kOptPackedCorners) != 0u)
    {
        int dx = int(w) - 3;
        int dy = int((params.depthHeight + 1u) >> 1u) - 3;
        x0 = x0 == 0 ? 0 : x0 - dx;
        x1 = x1 == 0 ? 0 : x1 - dx;
        y0 = y0 == 0 ? 0 : y0 - dy;
        y1 = y1 == 0 ? 0 : y1 - dy;
        w = 3u;
    }
    // The old min reduction read every sample, even if the first already
    // proved the box potentially visible. Preserve the strict reversed-Z
    // comparison and err on the visible side for non-finite depth values.
    if (!(nearest < 1.0f)) return false;
    uint at = params.hizOffsets[level >> 2][level & 3u] + uint(y0) * w + uint(x0);
    // At the selected mip a projected rectangle normally touches one or
    // two texels on each axis. Keep each access conditional at odd edges.
    if (x1 - x0 <= 1 && y1 - y0 <= 1)
    {
        if (!coveredCell(at, level, x0, y0, p0, p1, nearest)) return false;
        if (x1 != x0)
            if (!coveredCell(at + 1u, level, x1, y0, p0, p1, nearest)) return false;
        if (y1 == y0) return true;
        at += w;
        if (!coveredCell(at, level, x0, y1, p0, p1, nearest)) return false;
        if (x1 != x0)
            if (!coveredCell(at + 1u, level, x1, y1, p0, p1, nearest)) return false;
        return true;
    }
    // A finer test or capped pyramid may leave a larger footprint. Cover it completely.
    for (int y = y0; y <= y1; ++y)
    {
        for (int x = x0; x <= x1; ++x)
            if (!coveredCell(at + uint(x - x0), level, x, y, p0, p1, nearest)) return false;
        at += w;
    }
    return true;
}

uint visibleFaces(SectionRecord r)
{
    if ((params.options & kOptFaces) == 0u)
        return 0x7Fu;
    float3 c = params.camera.xyz;
    float m = params.camera.w;
    uint mask = 1u << 3;
    if (c.x > r.minX - m)
        mask |= 1u << 0;
    if (c.y > r.minY - m)
        mask |= 1u << 1;
    if (c.z > r.minZ - m)
        mask |= 1u << 2;
    if (c.z < r.maxZ + m)
        mask |= 1u << 4;
    if (c.y < r.maxY + m)
        mask |= 1u << 5;
    if (c.x < r.maxX + m)
        mask |= 1u << 6;
    return mask;
}

// All occlusion paths must agree on history, including compact indirect
// dispatch. Reject only masks for which emit is guaranteed to do no work.
bool survivesOcclusionInput(SectionRecord r)
{
    if (!survivesCoarse(r))
        return false;
    uint occupied = (r.flags >> 1) & 0x7Fu;
    return (r.flags >> 8) == 0u || (occupied & visibleFaces(r)) != 0u;
}

bool reserveCommands(SectionRecord r, bool late, uint needed, out uint at)
{
    uint2 b = buckets[r.bucket];
    bool isNear = false;
    if ((params.options & kOptNearFirst) != 0u && (r.bucket % 3u) == 0u && !late)
    {
        float3 camera = params.camera.xyz;
        float3 delta = max(max(float3(r.minX, r.minY, r.minZ) - camera,
                               camera - float3(r.maxX, r.maxY, r.maxZ)), float3(0.0, 0.0, 0.0));
        isNear = dot(delta, delta) <= 1600.0f;
    }
    uint base = b.x + (isNear ? push.pad0 : 0u);
    uint slot = counts[(isNear ? 3u * push.bucketCount : late ? push.bucketCount : 0u) + r.bucket].add(needed);
    at = base + slot;
    return slot <= b.y && needed <= b.y - slot;
}

void writeCommand(uint at, uint first, uint count, bool local, bool late)
{
    at *= 5u;
    uint firstIndex = local ? 0u : first;
    uint vertexBase = local ? (first / 6u) * 4u : 0u;
    if (late)
    {
        commandsLate[at + 0] = count;
        commandsLate[at + 1] = 1u;
        commandsLate[at + 2] = firstIndex;
        commandsLate[at + 3] = vertexBase;
        commandsLate[at + 4] = 0u;
    }
    else
    {
        commandsEarly[at + 0] = count;
        commandsEarly[at + 1] = 1u;
        commandsEarly[at + 2] = firstIndex;
        commandsEarly[at + 3] = vertexBase;
        commandsEarly[at + 4] = 0u;
    }
}

void emit(SectionRecord r, bool late)
{
    uint mask = visibleFaces(r);
    uint total = r.flags >> 8;
    uint occupied = (r.flags >> 1) & 0x7Fu;
    uint visible = occupied & mask;
    if (total != 0u && visible == 0u)
        return;
    bool local = (params.options & kOptLocalIndices) != 0u;
    // A completely visible section normally fits a single draw.
    if (total != 0u && visible == occupied && (!local || total <= kLocalIndexCount))
    {
        uint at;
        if (reserveCommands(r, late, 1u, at))
            writeCommand(at, r.first, total, local, late);
        return;
    }

    // Count runs before reserving the contiguous command range. An empty
    // group never splits a run. Adding a bit just after each visible group
    // carries across consecutive empty bits until the next occupied group.
    uint needed = 0u;
    if (total != 0u && (!local || total <= kLocalIndexCount))
    {
        uint empty = 0x7fu ^ occupied;
        uint filled = visible | (empty & ~(empty + (visible << 1u)));
        needed = countbits(filled & ~(filled << 1u));
    }
    else
    {
        // Legacy records lack a certified mask. Large local runs may also
        // need more than one draw to stay inside the shared index buffer.
        uint length = 0u;
        [unroll] for (uint g = 0u; g < 7u; ++g)
        {
            uint n = r.faces[g];
            if ((mask & (1u << g)) != 0u)
                length += n;
            else if (n != 0u)
            {
                needed += local ? (length + kLocalIndexCount - 1u) / kLocalIndexCount : uint(length != 0u);
                length = 0u;
            }
        }
        needed += local ? (length + kLocalIndexCount - 1u) / kLocalIndexCount : uint(length != 0u);
    }
    uint at;
    if (needed == 0u || !reserveCommands(r, late, needed, at))
        return;

    // A partially visible section with one run only needs a prefix and a length.
    // Fixed face indices avoid a dynamically indexed array and the split loop.
    if (needed == 1u && total != 0u && (!local || total <= kLocalIndexCount))
    {
        uint before = (visible & (0u - visible)) - 1u;
        uint skip = 0u;
        uint length = 0u;
        [unroll] for (uint face = 0u; face < 7u; ++face)
        {
            uint bit = 1u << face;
            skip += (before & bit) != 0u ? r.faces[face] : 0u;
            length += (visible & bit) != 0u ? r.faces[face] : 0u;
        }
        writeCommand(at, r.first + skip, length, local, late);
        return;
    }

    // Stream each run directly. A sentinel closes the last one without
    // per-thread arrays of start offsets and lengths.
    uint offset = r.first;
    uint remaining = 0u;
    for (uint g = 0u; g <= 7u; ++g)
    {
        uint n = g < 7u ? r.faces[min(g, 6u)] : 0u;
        if (g < 7u && (mask & (1u << g)) != 0u)
            remaining += n;
        else if (n != 0u || g == 7u)
        {
            while (remaining != 0u)
            {
                uint count = local ? min(remaining, kLocalIndexCount) : remaining;
                writeCommand(at++, offset - remaining, count, local, late);
                remaining -= count;
            }
        }
        offset += n;
    }
}

bool insideShadow(float3 lo, float3 hi)
{
    for (uint i = 0; i < 6; i++)
    {
        float4 p = push.shadowPlanes[i];
        float x = p.x >= 0.0f ? hi.x : lo.x;
        float y = p.y >= 0.0f ? hi.y : lo.y;
        float z = p.z >= 0.0f ? hi.z : lo.z;
        if (p.x * x + p.y * y + p.z * z + p.w < 0.0f)
            return false;
    }
    return true;
}

void emitShadow(SectionRecord r)
{
    uint total = r.flags >> 8;
    if (total == 0u)
        for (uint g = 0; g < 7; g++)
            total += r.faces[g];
    if (total == 0u)
        return;
    bool local = (params.options & kOptLocalIndices) != 0u;
    uint needed = local ? (total + kLocalIndexCount - 1u) / kLocalIndexCount : 1u;
    uint2 b = buckets[r.bucket];
    uint slot = counts[push.bucketCount * 2u + r.bucket].add(needed);
    if (slot + needed > b.y)
        return;
    uint first = r.first;
    do
    {
        uint count = local ? min(total, kLocalIndexCount) : total;
        uint at = (b.x + slot++) * 5u;
        commandsShadow[at + 0] = count;
        commandsShadow[at + 1] = 1u;
        commandsShadow[at + 2] = local ? 0u : first;
        commandsShadow[at + 3] = local ? (first / 6u) * 4u : 0u;
        commandsShadow[at + 4] = 0u;
        total -= count;
        first += count;
    } while (total != 0u);
}

[numthreads(64, 1, 1)]
void csMain(uint3 id : SV_DispatchThreadID)
{
    uint i = id.x;
    if (push.mode == 3u)
    {
        i += push.sliceFirst;
        if (i >= push.sliceEnd || i >= params.recordCount)
            return;
        // Shadow slices can begin partway through a tile. Use the absolute
        // record index and the light frustum, never the camera history.
        if ((params.options & 64u) != 0u)
        {
            TileBounds tile = selectTile(i);
            if (!tile.live ||
                (tile.bounded && !insideShadow(tile.lo, tile.hi)))
                return;
        }
        SectionRecord sr = unpackSection(records[i]);
        if (sr.bucket != 0xFFFFFFFFu && insideShadow(float3(sr.minX,sr.minY,sr.minZ),
                                                       float3(sr.maxX,sr.maxY,sr.maxZ)))
            emitShadow(sr);
        return;
    }
    if (i >= params.recordCount)
        return;
    // The four words after the draw counters are survivor count and dispatch XYZ.
    // Each record is visited once, including previously invisible terrain.
    if (push.pad1 != 0u)
    {
        uint base = push.bucketCount * 4u;
        if (push.mode == 1u)
        {
            if (i == 0u)
            {
                counts[base + 2u].add(1u);
                counts[base + 3u].add(1u);
            }
            if ((params.options & kOptOrdered) != 0u)
                i = recordOrder[i];
            if ((params.options & 64u) != 0u)
            {
                TileBounds bounds = selectTile(i);
                if (!bounds.live || (bounds.bounded && !insideBounds(bounds.lo, bounds.hi)))
                {
                    if (visibility[i] != 0u)
                        visibility[i] = 0u;
                    return;
                }
            }
            SectionRecord candidate = unpackSection(records[i]);
            if (!survivesOcclusionInput(candidate))
            {
                if (visibility[i] != 0u)
                    visibility[i] = 0u;
                return;
            }
            uint slot = counts[base].add(1u);
            visibility[push.pad1 + slot] = i;
            if ((slot & 63u) == 0u)
                counts[base + 1u].add(1u);
            if (visibility[i] != 0u)
                emit(candidate, false);
            return;
        }
#ifdef PERLIN_CULL_CPU
        uint survivors = counts[base].add(0u); // slangc has no atomic load for C++
#else
        uint survivors = counts[base].load();
#endif
        if (i >= survivors)
            return;
        i = visibility[push.pad1 + i];
        SectionRecord candidate = unpackSection(records[i]);
        uint prior = visibility[i];
        uint nextVisible = ((params.options & kOptHiz) == 0u || push.hizValid == 0u || !occluded(candidate)) ? 1u : 0u;
        if (prior != nextVisible)
            visibility[i] = nextVisible;
        if (nextVisible != 0u && prior == 0u)
            emit(candidate, true);
        return;
    }
    if ((params.options & kOptOrdered) != 0u)
        i = recordOrder[i];
    // The early occlusion pass only emits previously visible sections.
    // Read the compact history first, before fetching a 64-byte record
    // or testing its radius, cave visibility and frustum.
    uint previous = 0u;
    if (push.mode == 1u)
    {
        previous = visibility[i];
        if (previous == 0u)
            return;
    }
    bool reuseCoarse = (params.options & kOptReuseCoarse) != 0u;
    uint was = 0u;
    if (push.mode == 2u && reuseCoarse)
    {
        was = visibility[i];
        // Without depth rejection an early survivor keeps its history bit
        // and emits no late draw. Skip loading the section record entirely.
        if (was == kEarlyAccepted && ((params.options & kOptHiz) == 0u || push.hizValid == 0u))
            return;
        // The same frame's early dispatch already rejected this record.
        // Neither the record nor its cave/frustum data needs to be read again.
        if (was == kEarlyRejected)
        {
            visibility[i] = 0u;
            return;
        }
    }
    // A shared bounding box can only reject. Preserve the per-record test
    // for survivors and clear history exactly as the scalar late pass does.
    if ((params.options & 64u) != 0u && was != kEarlyAccepted)
    {
        TileBounds tile = selectTile(i);
        if (!tile.live ||
            (tile.bounded && !insideBounds(tile.lo, tile.hi)))
        {
            // With reuse, an unmarked late candidate already holds zero.
            if (push.mode == 2u && !reuseCoarse)
                visibility[i] = 0u;
            else if (push.mode == 1u && reuseCoarse)
                visibility[i] = kEarlyRejected;
            return;
        }
    }
    SectionRecord r = unpackSection(records[i]);
    bool alive = true;
    if (!(push.mode == 2u && reuseCoarse && was == kEarlyAccepted))
        alive = push.mode == 0u ? survivesCoarse(r) : survivesOcclusionInput(r);
    if (push.mode == 0u || push.mode == 1u)
    {
        if (push.mode == 1u && reuseCoarse && (!alive || previous != kEarlyAccepted))
            visibility[i] = alive ? kEarlyAccepted : kEarlyRejected;
        if (alive)
            emit(r, false);
        return;
    }
    if (!alive)
    {
        if (!reuseCoarse)
            visibility[i] = 0u;
        return;
    }
    bool seen = (params.options & kOptHiz) == 0u || push.hizValid == 0u || !occluded(r);
    if (!reuseCoarse)
        was = visibility[i];
    // A stable value needs neither a history store nor a late command.
    uint next = seen ? 1u : 0u;
    if (was == next)
        return;
    visibility[i] = next;
    if (seen && was == 0u)
        emit(r, true);
}
