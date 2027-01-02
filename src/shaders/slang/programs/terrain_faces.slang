// Draws only the faces of the terrain that show. terrain_cull picks the sections; this splits them into
// groups of 64 faces and writes the indices of the faces that are left.
// Early: the faces that showed last frame. Late: each other face that the depth of those doesn't hide.
struct FaceParams
{
    float4 clipRow[4]; // from positions relative to the camera
    float4 camera;     // w: how far in pixels a sample can be from the center of its pixel
    uint depthWidth;
    uint depthHeight;
    uint hizLevels;
    uint pad;
    float4 cameraRest;
    uint4 hizOffsets[4];
};

struct FaceGroup
{
    uint firstFace;
    uint packed; // faces - 1, kDrawnEarly, bucket << 8
};

[[vk::binding(0, 0)]] StructuredBuffer<uint> commandsEarly : register(t0, space0);
[[vk::binding(1, 0)]] StructuredBuffer<uint> commandsLate : register(t1, space0);
[[vk::binding(2, 0)]] StructuredBuffer<uint> counts : register(t2, space0);
[[vk::binding(3, 0)]] StructuredBuffer<float> hiz : register(t3, space0);
[[vk::binding(4, 0)]] ConstantBuffer<FaceParams> params : register(b4, space0);
[[vk::binding(5, 0)]] RWStructuredBuffer<FaceGroup> groups : register(u5, space0);
[[vk::binding(6, 0)]] RWStructuredBuffer<Atomic<uint>> dispatches : register(u6, space0);
[[vk::binding(7, 0)]] RWStructuredBuffer<Atomic<uint>> draws : register(u7, space0);
[[vk::binding(8, 0)]] RWStructuredBuffer<uint> indices : register(u8, space0);
// Where the indices of each bucket start.
[[vk::binding(9, 0)]] StructuredBuffer<uint> bucketIndices : register(t9, space0);
[[vk::binding(0, 1)]] StructuredBuffer<uint> vertices : register(t0, space1);
[[vk::binding(1, 1)]] RWStructuredBuffer<Atomic<uint>> shown : register(u1, space1);

struct PushData
{
    uint mode;
    uint page;
    uint groupBase;
    uint groupLimit;
    uint bucket;
    uint commandBase;
    uint commandLimit;
    uint countIndex;
    uint lateCommands;
    uint localIndices;
    uint hizValid;
    uint vertexWords;
};
[[vk::push_constant]] ConstantBuffer<PushData> push : register(b0, space15);

static const uint kReset = 0u;
static const uint kSplit = 1u;
static const uint kEarly = 2u;

static const uint kGroupFaces = 64u;
static const uint kDrawnEarly = 128u;
static const uint kDrawWords = 10u;
// The smallest layout of a corner stores its position as half floats.
static const uint kHalfPositionWords = 5u;

uint read(RWStructuredBuffer<Atomic<uint>> from, uint at)
{
#ifdef PERLIN_CULL_CPU
    return from[at].add(0u); // slangc has no atomic load for C++
#else
    return from[at].load();
#endif
}

void write(RWStructuredBuffer<Atomic<uint>> to, uint at, uint value)
{
#ifdef PERLIN_CULL_CPU
    to[at].add(value - read(to, at)); // the same for a store
#else
    to[at].store(value);
#endif
}

void resetBucket(uint bucket)
{
    for (uint late = 0u; late < 2u; ++late)
    {
        uint at = bucket * kDrawWords + late * 5u;
        write(draws, at, 0u);
        write(draws, at + 1u, 1u);
        write(draws, at + 2u, bucketIndices[bucket]);
        write(draws, at + 3u, 0u);
        write(draws, at + 4u, 0u);
    }
}

void splitCommand(uint i)
{
    if (i >= min(push.commandLimit, counts[push.countIndex]))
        return;
    uint at = (push.commandBase + i) * 5u;
    bool late = push.lateCommands != 0u;
    uint count = late ? commandsLate[at] : commandsEarly[at];
    uint firstIndex = late ? commandsLate[at + 2u] : commandsEarly[at + 2u];
    uint firstVertex = late ? commandsLate[at + 3u] : commandsEarly[at + 3u];
    uint face = push.localIndices != 0u ? firstVertex / 4u : firstIndex / 6u;
    uint left = count / 6u;
    uint needed = (left + kGroupFaces - 1u) / kGroupFaces;
    uint slot = dispatches[push.page * 3u].add(needed);
    for (; left != 0u && slot < push.groupLimit; ++slot)
    {
        uint n = min(left, kGroupFaces);
        FaceGroup group;
        group.firstFace = face;
        group.packed = (n - 1u) | (late ? 0u : kDrawnEarly) | (push.bucket << 8u);
        groups[push.groupBase + slot] = group;
        face += n;
        left -= n;
    }
}

float3 cornerOf(uint vertex)
{
    uint at = vertex * push.vertexWords;
    uint x = vertices[at];
    uint y = vertices[at + 1u];
    if (push.vertexWords == kHalfPositionWords)
        return float3(f16tof32(x & 0xFFFFu), f16tof32(x >> 16u), f16tof32(y & 0xFFFFu));
    return float3(asfloat(x), asfloat(y), asfloat(vertices[at + 2u]));
}

struct FaceBounds
{
    float2 lo; // in pixels
    float2 hi;
    float nearest;
    bool crossesCamera;
    bool outside;
};

FaceBounds boundsOf(uint face)
{
    FaceBounds b;
    b.lo = float2(1e30f, 1e30f);
    b.hi = float2(-1e30f, -1e30f);
    b.nearest = 0.0f;
    b.crossesCamera = false;
    uint beyond = 31u;
    float2 size = float2(float(params.depthWidth), float(params.depthHeight));
    for (uint i = 0u; i < 4u; ++i)
    {
        float3 p = (cornerOf(face * 4u + i) - params.camera.xyz) - params.cameraRest.xyz;
        float4 v = float4(p, 1.0f);
        float4 clip = float4(dot(params.clipRow[0], v), dot(params.clipRow[1], v),
                             dot(params.clipRow[2], v), dot(params.clipRow[3], v));
        // The jitter of a frame can move a corner by this much.
        float2 reach = clip.w + abs(clip.w) * 2.0f * (params.camera.w + 1.0f) / size;
        beyond &= (clip.x < -reach.x ? 1u : 0u) | (clip.x > reach.x ? 2u : 0u) |
                  (clip.y < -reach.y ? 4u : 0u) | (clip.y > reach.y ? 8u : 0u) |
                  (clip.z > clip.w * 1.00001f ? 16u : 0u);
        if (clip.w <= 1e-3f)
        {
            b.crossesCamera = true;
            continue;
        }
        float3 ndc = clip.xyz / clip.w;
        float2 pixel = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f) * size;
        b.lo = min(b.lo, pixel);
        b.hi = max(b.hi, pixel);
        b.nearest = max(b.nearest, ndc.z);
    }
    b.outside = beyond != 0u;
    return b;
}

// Whether a face can cover a sample at all. Both passes must agree on this.
bool inView(FaceBounds b)
{
    if (b.outside)
        return false;
    if (b.crossesCamera)
        return true;
    // Graphics cards round corners to parts of a pixel.
    float slack = params.camera.w + 1.0f / 64.0f;
    float2 first = ceil(b.lo - 0.5f - slack);
    float2 last = floor(b.hi - 0.5f + slack);
    return all(first <= last);
}

bool hidden(FaceBounds b)
{
    if (push.hizValid == 0u || b.crossesCamera)
        return false;
    // The depth of a flat face is largest at a corner. Allow for rounding.
    float nearest = b.nearest * 1.00001f;
    if (!(nearest < 1.0f))
        return false;
    int2 limit = int2(int(params.depthWidth), int(params.depthHeight)) - 1;
    float2 edge = float2(float(limit.x), float(limit.y));
    int border = 1 + int(ceil(params.camera.w));
    int2 p0 = clamp(int2(clamp(floor(b.lo), float2(0.0f, 0.0f), edge)) - border, int2(0, 0), limit);
    int2 p1 = clamp(int2(clamp(floor(b.hi), float2(0.0f, 0.0f), edge)) + border, int2(0, 0), limit);
    // hiz_build leaves level zero incomplete.
    uint extent = uint(max(p1.x - p0.x, p1.y - p0.y) + 1);
    uint level = max(uint(firstbithigh(max(extent - 1u, 1u))), 2u) - 1u;
    level = min(level, params.hizLevels - 1u);
    int shift = int(level) + 1;
    uint width = ((params.depthWidth - 1u) >> shift) + 1u;
    uint offset = params.hizOffsets[level >> 2u][level & 3u];
    for (int y = p0.y >> shift; y <= (p1.y >> shift); ++y)
        for (int x = p0.x >> shift; x <= (p1.x >> shift); ++x)
            if (!(nearest < hiz[offset + uint(y) * width + uint(x)]))
                return false;
    return true;
}

void drawFace(uint face, uint bucket, bool late)
{
    uint draw = bucket * kDrawWords;
    uint at = bucketIndices[bucket];
    if (late)
    {
        at += read(draws, draw);
        write(draws, draw + 7u, at);
        draw += 5u;
    }
    at += draws[draw].add(6u);
    uint v = face * 4u;
    indices[at] = v;
    indices[at + 1u] = v + 1u;
    indices[at + 2u] = v + 2u;
    indices[at + 3u] = v;
    indices[at + 4u] = v + 2u;
    indices[at + 5u] = v + 3u;
}

void testFace(uint slot, uint lane)
{
    if (slot >= push.groupLimit)
        return;
    FaceGroup group = groups[push.groupBase + slot];
    if (lane > (group.packed & (kGroupFaces - 1u)))
        return;
    uint face = group.firstFace + lane;
    uint bit = 1u << (face & 31u);
    bool before = (read(shown, face >> 5u) & bit) != 0u;
    bool early = push.mode == kEarly;
    if (early && !before)
        return;
    FaceBounds bounds = boundsOf(face);
    if (!inView(bounds))
        return;
    uint bucket = group.packed >> 8u;
    if (early)
    {
        drawFace(face, bucket, false);
        return;
    }
    bool shows = !hidden(bounds);
    // A face is tested once, so nothing else changes its bit.
    if (shows != before)
        shown[face >> 5u].add(shows ? bit : 0u - bit);
    bool drawn = before && (group.packed & kDrawnEarly) != 0u;
    if (shows && !drawn)
        drawFace(face, bucket, true);
}

[numthreads(64, 1, 1)]
void csMain(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    if (push.mode == kReset)
    {
        if (id.x < push.commandLimit)
            resetBucket(id.x);
        if (id.x < push.groupLimit) // the number of pages here
        {
            write(dispatches, id.x * 3u, 0u);
            write(dispatches, id.x * 3u + 1u, 1u);
            write(dispatches, id.x * 3u + 2u, 1u);
        }
    }
    else if (push.mode == kSplit)
        splitCommand(id.x);
    else
        testFace(group.x, lane);
}
