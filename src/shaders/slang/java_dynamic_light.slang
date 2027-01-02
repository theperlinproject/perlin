#pragma once
// Terrain and water store block light as a normalized byte.
float javaBlockLight(float3 position, float encoded)
{
    int count = clamp(int(u_dynParams.y), 0, 8);
    if (count == 0)
        return encoded;
    float best = encoded * 255.0 / 16.0;
    float3 relative = (position - u_camera.xyz) - u_cameraRest.xyz;
    [loop] for (int i = 0; i < count; ++i)
    {
        float level = u_dynLights[i].w;
        if (level <= best)
            continue;
        float3 delta = relative - u_dynLights[i].xyz;
        float slope = u_dynColors[i].w;
        [branch] if (u_dynParams.x == 1.0)
        {
            float3 steps = abs(floor(delta + float3(0.5001, 0.5001, 0.5001)));
            best = max(best, level - (steps.x + steps.y + steps.z) * slope);
        }
        else
        {
            float squared = dot(delta, delta);
            float remaining = level - best;
            if (squared * slope * slope < remaining * remaining)
                best = max(best, level - sqrt(squared) * slope);
        }
    }
    return clamp(best * 16.0 / 255.0, 0.0, 240.0 / 255.0);
}
