#pragma once
// Shared by every built-in terrain vertex shader and the terrain depth
// prepass. The prepass and the equal-depth colour pass must agree bit for
// bit, so the clip position is computed by one `precise` expression that
// the compiler may not contract or reassociate differently per program.
vec4 rdTerrainClip(vec3 position, out vec3 relative)
{
    precise vec3 rel = (position - u_camera.xyz) - u_cameraRest.xyz;
    precise vec4 clip = mul(u_terrainClipFromRelative, vec4(rel, 1.0));
    relative = rel;
    return clip;
}
