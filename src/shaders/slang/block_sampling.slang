#pragma once
float atlasLod(float du2, float dv2, float pixelSize)
{
    float footprint = max(du2, dv2);
    float pixel2 = pixelSize * pixelSize;
    if (footprint <= pixel2 && pixel2 > 0.0) return 0.0;
    return 0.5 * log2(max(footprint / pixel2, 1.0));
}

vec2 nearestUv(vec2 uv, float pixelSize, vec2 screenSize2)
{
    // For a known POT atlas, both the tile dimension and its reciprocal
    // are exactly representable. Older hosts and NPOT atlases keep division.
    vec2 texelCoords = u_textureInfo.z > 0.0 && u_textureInfo.w > 0.0
        ? uv * u_textureInfo.w : uv / pixelSize;
    // With nearest-in-mip filtering, the reconstruction stays inside the
    // original base texel when both derivative components span <= one texel.
    // Coarser POT grids are nested. Keep the old path near boundaries (native
    // sampler precision), for large UVs, and for unknown/NPOT mip chains.
    [branch] if (u_textureInfo.z > 0.0 && max(screenSize2.x, screenSize2.y) <= pixelSize * pixelSize &&
                 max(abs(texelCoords.x), abs(texelCoords.y)) <= 8192.0)
    {
        vec2 phase = fract(texelCoords);
        const float guard = 0.03125;
        [branch] if (all(phase > vec2_splat(guard)) && all(phase < vec2_splat(1.0 - guard)))
            return uv;
    }
    vec2 texelCenter = floor(texelCoords + 0.5) - 0.5;
    vec2 texelOffset = texelCoords - texelCenter;
    texelOffset = (texelOffset - 0.5) * pixelSize / max(sqrt(screenSize2), vec2_splat(1.0e-8)) + 0.5;
    texelOffset = clamp(texelOffset, vec2_splat(0.0), vec2_splat(1.0));
    return (texelCenter + texelOffset) * pixelSize;
}

vec4 sampleBlock(vec2 uv, float layer)
{
#if defined(PERLIN_TERRAIN_HARDWARE_LOD) || defined(PERLIN_TERRAIN_HARDWARE_LOD_CELLS) || defined(PERLIN_TERRAIN_IMPLICIT_LOD) || \
    defined(PERLIN_TERRAIN_INDEXED_LOD) || defined(PERLIN_TERRAIN_PAGED_LOD)
    return perlinAtlas(vec3(uv, layer));
#else
    float pixelSize = u_textureInfo.x;
    vec2 du = dFdx(uv);
    vec2 dv = dFdy(uv);
    uv = perlinTurnedUv(uv, du, dv);
    vec2 screenSize2 = du * du + dv * dv;
    float du2 = dot(du, du), dv2 = dot(dv, dv);
    float maxSize2 = max(screenSize2.x, screenSize2.y);
    float pixel2 = pixelSize * pixelSize;
    [branch] if (u_textureInfo.y < 0.5 || maxSize2 <= pixel2)
    {
        float lod = atlasLod(du2, dv2, pixelSize);
        // Only a known complete power-of-two mip chain ends in a 1x1 tile.
        // Reconverge lanes before descriptor selection and sampling.
        vec2 coords = uv;
        [branch] if (!(u_textureInfo.z > 0.0 && lod >= u_textureInfo.z - 1.0))
            coords = nearestUv(uv, pixelSize, screenSize2);
        return perlinAtlasLod(vec3(coords, layer), lod);
    }

    // sqrt(length(du)*length(dv)) / pixelSize equals the fourth root of
    // the product of squared derivatives in texels. For valid tile sizes
    // the original 1e-8 lower bound always maps to mip zero.
    float mipExact = 0.25 * log2(max((du2 / pixel2) * (dv2 / pixel2), 1.0));
    // PointMipRepeat is nearest within each mip and linear between mips.
    // For a POT atlas both mip grids are nested. If every rotated tap
    // lands inside the same finer-level texel, both mip samples are equal.
    // Keep a conservative subtexel guard for native sampler precision.
    float maxMip = u_textureInfo.z - 1.0;
    int tapPattern = 0;
    [branch] if (maxMip >= 0.0)
    {
        if (mipExact >= maxMip)
            tapPattern = 1; // terminal mip is 1x1
        else if (max(abs(uv.x), abs(uv.y)) <= 1024.0)
        {
            float mipSize = exp2(maxMip - floor(mipExact));
            vec2 phase = fract(uv * mipSize);
            float stepSize = mipSize * pixelSize;
            float guard = 0.0078125;
            vec2 edge = min(phase, vec2_splat(1.0) - phase);
            if (max(abs(uv.x), abs(uv.y)) * mipSize <= 8192.0)
            {
                bool safeX = edge.x > 0.375 * stepSize + guard;
                bool safeY = edge.y > 0.375 * stepSize + guard;
                if (safeX && safeY)
                    tapPattern = 1;
                // All taps stay in one row (or column), and both positive
                // taps are across the boundary from both negative taps.
                // The pairs match in both finer and coarser mip grids.
                else if (safeY && edge.x < 0.125 * stepSize - guard)
                    tapPattern = 2;
                else if (safeX && edge.y < 0.125 * stepSize - guard)
                    tapPattern = 3;
                // Only the outermost tap crosses an edge. The other
                // three addresses agree in both nested mip grids.
                else if (safeY && edge.x > 0.125 * stepSize + guard && edge.x < 0.375 * stepSize - guard)
                    tapPattern = phase.x < 0.5 ? 4 : 5;
                else if (safeX && edge.y > 0.125 * stepSize + guard && edge.y < 0.375 * stepSize - guard)
                    tapPattern = phase.y < 0.5 ? 6 : 7;
            }
        }
    }
    vec4 rgss = perlinAtlasRgss(uv, layer, pixelSize, mipExact, tapPattern);
    // Avoid computing the nearest-filter offset or the transition's square
    // root when all four rotated-grid samples are required anyway.
    [branch] if (maxSize2 >= pixel2 * 4.0)
        return rgss;
    float blendFactor = smoothstep(pixelSize, pixelSize * 2.0, sqrt(maxSize2));
    vec2 coords = nearestUv(uv, pixelSize, screenSize2);
    return mix(perlinAtlasLod(vec3(coords, layer), atlasLod(du2, dv2, pixelSize)), rgss, blendFactor);
#endif
}
