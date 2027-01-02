#pragma once
// Fast sources are centered on cells by the CPU. One light level is
// lost per grid step, so this needs no square root. Evaluate it for each
// fragment: merged faces span a whole section, and their corners can all
// be out of reach of a light in the middle.
float fastBlockLevel(vec3 relative)
{
    float best = 0.0;
    int count = clamp(int(u_dynParams.y), 0, 4);
    [loop] for (int i = 0; i < count; ++i)
    {
        vec3 steps = abs(relative - u_dynLights[i].xyz) * u_dynColors[i].w;
        best = max(best, u_dynLights[i].w - steps.x - steps.y - steps.z);
    }
    return min(best, 15.0);
}

// Fancy evaluates the continuous light field at the visible fragment.
// Interpolate light levels through the texture sampler, never round to cells.
float dynamicLevel(vec3 rel)
{
    [branch] if (u_camera.w > 0.0 && dot(rel, rel) > u_camera.w)
        return 0.0;
    float best = 0.0;
    int count = clamp(int(u_dynParams.y), 0, 8);
    [loop] for (int i = 0; i < count; ++i)
    {
        vec3 d = rel - u_dynLights[i].xyz;
        float reach = u_dynLights[i].w - best;
        float d2 = dot(d, d) * u_dynColors[i].w * u_dynColors[i].w;
        if (reach > 0.0 && d2 < reach * reach)
            best = max(best, u_dynLights[i].w - sqrt(d2));
    }
    return min(best, 15.0);
}

float dynamicBlockLevel(vec3 relative)
{
    [branch] if (u_dynParams.x > 1.5)
        return dynamicLevel(relative);
    return fastBlockLevel(relative);
}

float litBlockLevel(vec3 relative, float baked)
{
    [branch] if (u_dynParams.x > 0.5 && baked * 16.0 < u_dynParams.w)
        return max(baked, dynamicBlockLevel(relative));
    return baked;
}
