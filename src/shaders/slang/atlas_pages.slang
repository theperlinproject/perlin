#pragma once
#include "compat.slang"

#if defined(PERLIN_TERRAIN_HARDWARE_LOD) || defined(PERLIN_TERRAIN_HARDWARE_LOD_CELLS) || defined(PERLIN_TERRAIN_IMPLICIT_LOD)
#define PERLIN_TERRAIN_SINGLE_PAGE 1
#endif

// An atlas of several pages, where the sampler picks the mip level. Each layer holds one tile.
#if defined(PERLIN_TERRAIN_INDEXED_IMPLICIT_LOD) || defined(PERLIN_TERRAIN_INDEXED_HARDWARE_LOD)
#define PERLIN_TERRAIN_INDEXED_LOD 1
#define PERLIN_INDEXED_ATLAS 1
#endif

#define PERLIN_ATLAS_PAGE_LAYERS 2048.0
#ifdef PERLIN_INDEXED_ATLAS
[[vk::binding(96, 1)]] Texture2DArray<float4> perlinAtlasPages[5] : register(t96, space1);
[[vk::binding(1, 1)]] SamplerState s_atlas_s : register(s1, space1);
uint perlinAtlasPageIndex(float page) { return uint(clamp(page, 0.0, 3.0)) + 1u; }
#else
SAMPLER2DARRAY(s_atlas, 0, 1);
#ifndef PERLIN_TERRAIN_SINGLE_PAGE
SAMPLER2DARRAY(s_atlas2, 86, 87);
SAMPLER2DARRAY(s_atlas3, 88, 89);
SAMPLER2DARRAY(s_atlas4, 90, 91);
#endif
#endif

#define PERLIN_TURNED_FROM 48.0
// Merged faces of blocks whose tile may turn start past PERLIN_TURNED_FROM: give each block its quarter turn.
float2 perlinTurnedUv(float2 uv, inout float2 du, inout float2 dv)
{
    [branch] if (uv.x < PERLIN_TURNED_FROM)
        return uv;
    float2 cell = floor(uv);
    uint hash = (uint(cell.x) * 0x9E3779B1u) ^ (uint(max(cell.y, 0.0)) * 0x85EBCA77u);
    hash = (hash ^ (hash >> 15u)) * 0x2C1B3C6Du;
    uint turns = hash >> 30u;
    float2 local = uv - cell;
    if ((turns & 1u) != 0u)
    {
        local = float2(1.0 - local.y, local.x);
        du = float2(-du.y, du.x);
        dv = float2(-dv.y, dv.x);
    }
    if ((turns & 2u) != 0u)
    {
        local = float2(1.0, 1.0) - local;
        du = -du;
        dv = -dv;
    }
    return local;
}

float2 perlinTurnedUv(float2 uv)
{
    float2 du = float2(0.0, 0.0), dv = float2(0.0, 0.0);
    return perlinTurnedUv(uv, du, dv);
}

// Devices with fewer than 2048 texture layers keep a square of tiles in every layer.
// Wrap inside the tile here, since the sampler can only wrap the whole layer.
float3 perlinAtlasPlace(float2 uv, float index)
{
#if defined(PERLIN_TERRAIN_SINGLE_PAGE) && !defined(PERLIN_TERRAIN_HARDWARE_LOD_CELLS)
    return float3(uv, index);
#else
#ifdef PERLIN_TERRAIN_HARDWARE_LOD_CELLS
    // The grid side is a power of two. Decode the global row and layer
    // independently, then remove the complete rows and layers in parallel.
    float inv = u_atlasGrid.y;
    float globalRow = floor(index * inv);
    float layer = floor(index * (inv * inv));
    float2 corner = float2(index, globalRow) - float2(globalRow, layer) * u_atlasGrid.x;
#else
    [branch] if (u_atlasGrid.x <= 1.0)
        return float3(uv, index);
    float layer = floor(index / u_atlasGrid.z);
    float cell = index - layer * u_atlasGrid.z;
    float row = floor(cell * u_atlasGrid.y);
    float2 corner = float2(cell - row * u_atlasGrid.x, row);
#endif
    // Half a texel from the edge is still the same texel in every nearest-filtered mip.
    float margin = 0.5 * u_textureInfo.x;
    return float3((corner + clamp(frac(uv), margin, 1.0 - margin)) * u_atlasGrid.y, layer);
#endif
}

float4 perlinAtlasLod(float3 uvl, float lod)
{
    float tile = floor(uvl.z + 0.5);
#ifdef PERLIN_TERRAIN_SINGLE_PAGE
    return s_atlas.SampleLevel(s_atlas_s, perlinAtlasPlace(uvl.xy, tile), lod);
#else
    float page = floor(tile * (1.0 / PERLIN_ATLAS_PAGE_LAYERS));
    float3 local = perlinAtlasPlace(uvl.xy, tile - page * PERLIN_ATLAS_PAGE_LAYERS);
#ifdef PERLIN_INDEXED_ATLAS
    return perlinAtlasPages[NonUniformResourceIndex(perlinAtlasPageIndex(page))].SampleLevel(s_atlas_s, local, lod);
#else
    [branch] if (page < 0.5)
        return s_atlas.SampleLevel(s_atlas_s, local, lod);
    [branch] if (page < 1.5)
        return s_atlas2.SampleLevel(s_atlas2_s, local, lod);
    [branch] if (page < 2.5)
        return s_atlas3.SampleLevel(s_atlas3_s, local, lod);
    return s_atlas4.SampleLevel(s_atlas4_s, local, lod);
#endif
#endif
}

// Share the first fetch even with single-texel lanes. In that case all
// rotated offsets resolve to the same address in both contributing mips.
// In two-address lanes reconstruct the four terms in their original order.
#define PERLIN_ROTATED_TAPS(tex, samp) { \
    float4 a = tex.SampleLevel(samp, perlinAtlasPlace(uv + float2(0.125, 0.375) * pixelSize, local), lod); \
    [branch] if (tapPattern == 1) return a; \
    float4 b = tex.SampleLevel(samp, perlinAtlasPlace(uv + second * pixelSize, local), lod); \
    [branch] if (tapPattern != 0) { \
        float4 term2 = (tapPattern == 4 || tapPattern == 5) ? a : b; \
        float4 term3 = (tapPattern & 1) != 0 ? b : a; \
        float4 term4 = (tapPattern == 2 || tapPattern == 4 || tapPattern == 7) ? b : a; \
        return (a + term2 + term3 + term4) * 0.25; } \
    float4 c = tex.SampleLevel(samp, perlinAtlasPlace(uv + float2(0.375, -0.125) * pixelSize, local), lod); \
    float4 d = tex.SampleLevel(samp, perlinAtlasPlace(uv + float2(-0.375, 0.125) * pixelSize, local), lod); \
    return (a + b + c + d) * 0.25; }
float4 perlinAtlasRgss(float2 uv, float layer, float pixelSize, float lod, int tapPattern)
{
    float2 second = tapPattern == 4 ? float2(-0.375, 0.125) :
                    tapPattern == 5 ? float2(0.375, -0.125) : float2(-0.125, -0.375);
    float tile = floor(layer + 0.5);
#ifdef PERLIN_TERRAIN_SINGLE_PAGE
    float local = tile;
    PERLIN_ROTATED_TAPS(s_atlas, s_atlas_s)
#else
    float page = floor(tile * (1.0 / PERLIN_ATLAS_PAGE_LAYERS));
    float local = tile - page * PERLIN_ATLAS_PAGE_LAYERS;
#ifdef PERLIN_INDEXED_ATLAS
    uint index = perlinAtlasPageIndex(page);
    PERLIN_ROTATED_TAPS(perlinAtlasPages[NonUniformResourceIndex(index)], s_atlas_s)
#else
    [branch] if (page < 0.5) PERLIN_ROTATED_TAPS(s_atlas, s_atlas_s)
    [branch] if (page < 1.5) PERLIN_ROTATED_TAPS(s_atlas2, s_atlas2_s)
    [branch] if (page < 2.5) PERLIN_ROTATED_TAPS(s_atlas3, s_atlas3_s)
    PERLIN_ROTATED_TAPS(s_atlas4, s_atlas4_s)
#endif
#endif
}
#undef PERLIN_ROTATED_TAPS

// The mip level that the sampler would take for this footprint. Giving it costs less than giving the gradients,
// which Intel and phone chips sample at a part of their speed, and a quarter turn of a tile does not change it.
float perlinAtlasMip(float2 uv)
{
    float2 du = ddx(uv);
    float2 dv = ddy(uv);
    float texel = u_textureInfo.x;
    return 0.5 * log2(max(max(dot(du, du), dot(dv, dv)) / (texel * texel), 1.0));
}

float4 perlinAtlas(float3 uvl)
{
#if defined(PERLIN_TERRAIN_INDEXED_LOD)
    float lod = perlinAtlasMip(uvl.xy);
    float tile = floor(uvl.z + 0.5);
    float page = floor(tile * (1.0 / PERLIN_ATLAS_PAGE_LAYERS));
    float layer = tile - page * PERLIN_ATLAS_PAGE_LAYERS;
    uint index = perlinAtlasPageIndex(page);
#ifdef PERLIN_TERRAIN_INDEXED_IMPLICIT_LOD
    // A turned tile jumps at each block edge, where the sampler would see a far too large footprint.
    [branch] if (uvl.x < PERLIN_TURNED_FROM)
        return perlinAtlasPages[NonUniformResourceIndex(index)].Sample(s_atlas_s, float3(uvl.xy, layer));
#endif
    return perlinAtlasPages[NonUniformResourceIndex(index)].SampleLevel(
        s_atlas_s, float3(perlinTurnedUv(uvl.xy), layer), lod);
#elif defined(PERLIN_TERRAIN_PAGED_LOD)
    // With a given level the pages can sit behind branches, without one index per pixel.
    float lod = perlinAtlasMip(uvl.xy);
    return perlinAtlasLod(float3(perlinTurnedUv(uvl.xy), uvl.z), lod);
#elif defined(PERLIN_TERRAIN_SINGLE_PAGE)
    float lod = perlinAtlasMip(uvl.xy);
#if defined(PERLIN_TERRAIN_IMPLICIT_LOD)
    // The terrain vertex shader emits the integer tile ID with flat interpolation.
    [branch] if (uvl.x < PERLIN_TURNED_FROM)
        return s_atlas.Sample(s_atlas_s, uvl);
#endif
    return s_atlas.SampleLevel(s_atlas_s, perlinAtlasPlace(perlinTurnedUv(uvl.xy), floor(uvl.z + 0.5)), lod);
#else
    float scale = u_atlasGrid.x > 1.0 ? u_atlasGrid.y : 1.0;
    float2 gx = ddx(uvl.xy) * scale;
    float2 gy = ddy(uvl.xy) * scale;
    float tile = floor(uvl.z + 0.5);
    float page = floor(tile * (1.0 / PERLIN_ATLAS_PAGE_LAYERS));
    float3 local = perlinAtlasPlace(uvl.xy, tile - page * PERLIN_ATLAS_PAGE_LAYERS);
#ifdef PERLIN_INDEXED_ATLAS
    return perlinAtlasPages[NonUniformResourceIndex(perlinAtlasPageIndex(page))].SampleGrad(s_atlas_s, local, gx, gy);
#else
    if (page < 0.5)
        return s_atlas.SampleGrad(s_atlas_s, local, gx, gy);
    if (page < 1.5)
        return s_atlas2.SampleGrad(s_atlas2_s, local, gx, gy);
    if (page < 2.5)
        return s_atlas3.SampleGrad(s_atlas3_s, local, gx, gy);
    return s_atlas4.SampleGrad(s_atlas4_s, local, gx, gy);
#endif
#endif
}
