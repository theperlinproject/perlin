#pragma once
#include "rd_resources.slang"

float dynamicLevel(vec3 rel)
{
    // Camera-relative sphere covers the entire active light set.
    [branch] if (u_camera.w > 0.0 && dot(rel, rel) > u_camera.w)
        return 0.0;
    float best = 0.0;
    // The count is uniform across the draw: do not evaluate inactive lights.
    int count = clamp(int(floor(u_dynParams.y + 0.5)), 0, 8);
    [loop] for (int i = 0; i < count; i++)
    {
        vec3 d = rel - u_dynLights[i].xyz;
        float reach = u_dynLights[i].w - best;
        float d2 = dot(d, d);
        if (reach > 0.0 && d2 < reach * reach)
            best = max(best, u_dynLights[i].w - sqrt(d2));
    }
    return clamp(best, 0.0, 15.0);
}

float linearFog(float distance, float fogStart, float fogEnd)
{
    if (distance <= fogStart)
        return 0.0;
    if (distance >= fogEnd)
        return 1.0;
    return (distance - fogStart) / max(fogEnd - fogStart, 0.00001);
}

vec3 applyFog(vec3 color, float spherical, float cylindrical, float envStart, float envEnd, float rdStart,
              float rdEnd, vec4 fogColor)
{
    float fogValue = max(linearFog(spherical, envStart, envEnd), linearFog(cylindrical, rdStart, rdEnd));
    return mix(color, fogColor.rgb, fogValue * fogColor.a);
}

vec3 sampleLightmap(vec2 lightBytes)
{
    vec2 uv = clamp(lightBytes / 256.0 + vec2_splat(0.5 / 16.0), vec2_splat(0.5 / 16.0), vec2_splat(15.5 / 16.0));
    return texture2DLod(s_lightmap, uv, 0.0).rgb;
}

// The frame supplies reciprocals for normal fog ranges. Saturating the
// multiply preserves both range endpoints; legacy/degenerate ranges keep
// their original evaluation and edge behavior.
float frameFogRamp(float distance, float start, float end, float invRange)
{
    // Extended overworld views need aerial perspective long before the
    // last ring. Leave weather, custom fog and the final clip ramp intact.
    [branch] if (end > 2048.0 && end == u_fogEnv.w && start == 0.0)
    {
        float depth = max(distance - 160.0, 0.0);
        float span = end - 160.0;
        return saturate(depth * (span + 1350.0) / (span * (depth + 1350.0)));
    }
    [branch] if (invRange > 0.0) return saturate((distance - start) * invRange);
    return linearFog(distance, start, end);
}

float rdFogDistances(float spherical, float cylindrical)
{
    return max(frameFogRamp(spherical, u_fogEnv.x, u_fogEnv.y, u_fogSky.z),
               frameFogRamp(cylindrical, u_fogEnv.z, u_fogEnv.w, u_fogSky.w)) * u_fogColor.a;
}
float rdFog(vec3 relative)
{
    return rdFogDistances(length(relative), max(length(relative.xz), abs(relative.y)));
}

#include "terrain_clip.slang"
