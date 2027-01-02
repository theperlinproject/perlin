#pragma once
#include "vv_common.slang"
#include "vv_block_sampling.slang"


// Shared by the vv terrain vertex shaders and vv_terrain_depth so the depth
// prepass and the equal-depth colour pass produce identical positions.
vec4 vvTerrainClip(vec3 position, out vec3 relative)
{
    precise vec3 rel = (position - u_camera.xyz) - u_cameraRest.xyz;
    precise vec4 clip = mul(u_terrainClipFromRelative, vec4(rel, 1.0));
    relative = rel;
    return clip;
}

// Only for blocks that hide no neighbour: a moving opaque block would uncover the missing face.
vec3 vvWavingPosition(vec3 position, vec2 uv, float foliage)
{
    return S_WAVING > 0.001 && foliage > 0.5 ? position + vvWave(position, foliage, uv) : position;
}

vec3 faceNormal(vec3 rel)
{
    vec3 n = cross(dFdx(rel), dFdy(rel));
    float l = length(n);
    if (l <= 1.0e-8) return vec3(0.0, 1.0, 0.0);
    n /= l;
    return dot(n, rel) > 0.0 ? -n : n;
}

float vanillaShade(vec3 n)
{
    float up = max(n.y, 0.0);
    float down = max(-n.y, 0.0);
    float z = abs(n.z);
    float x = abs(n.x);
    return clamp(up * 1.0 + down * 0.5 + z * 0.8 + x * 0.6, 0.4, 1.0);
}

// Golden-angle spiral with fixed tap positions for spatially stable PCF.
static const vec2 kShadowDisk[20] = {
    vec2(0.2562377519, 0.6590464434),
    vec2(-1.0983301866, -0.5419140164),
    vec2(1.5181218722, -0.4419343630),
    vec2(-0.9712941797, 1.5989332745),
    vec2(-0.4125805720, -2.0808116858),
    vec2(1.8902464086, 1.3881529147),
    vec2(-2.5345997701, 0.2753252720),
    vec2(1.8077840731, -2.0571623040),
    vec2(0.0602441633, 2.9148534510),
    vec2(-2.1285190419, -2.2292166086),
    vec2(3.2331277200, 0.2165297811),
    vec2(-2.6480207774, 2.1184867152),
    vec2(0.5437542926, -3.4934698037),
    vec2(2.0357044710, 3.0587427657),
    vec2(-3.6969752946, -0.9123451490),
    vec2(3.4556455930, -1.8864022729),
    vec2(-1.3142883439, 3.8435200206),
    vec2(-1.6757274247, -3.8330063394),
    vec2(3.9325494695, 1.7421408295),
    vec2(-4.1852655499, 1.4083864090)
};

float shadowDepth(vec2 uv, float which)
{
    if (which < 0.5) return texture2DLod(s_shadow, uv, 0.0).r;
    if (which < 1.5) return texture2DLod(s_shadowB, uv, 0.0).r;
    return texture2DLod(s_shadowEnt, uv, 0.0).r;
}

float shadowTap(vec3 sc, float ndl, vec4 info, float which, int taps)
{
    vec2 edge = min(sc.xy, vec2_splat(1.0) - sc.xy);
    float inside = smoothstep(0.0, 0.06, min(edge.x, edge.y));
    if (inside <= 0.0 || sc.z < 0.0 || sc.z > 1.0) return 1.0;

    float texelWorld = info.y * info.x;
    float bias = (texelWorld * 1.8 * (1.0 - ndl) + 0.05) / max(info.z, 1.0e-4);
    float receiver = sc.z - bias;
    if (taps == 1) return mix(1.0, step(receiver, shadowDepth(sc.xy, which)), inside);

    // Keep the kernel fixed on the receiver. Random per-texel rotation and
    // bailing out after a few agreeing taps made penumbrae visibly speckled.
    float radius = clamp(0.10 * S_SHADOW_SOFTNESS / max(texelWorld, 1.0e-4), 1.0, 5.0) * info.x;
    float scale = radius * inversesqrt(float(taps));
    float lit = 0.0;
    VV_LOOP for (int i = 0; i < taps; ++i)
        lit += step(receiver, shadowDepth(sc.xy + kShadowDisk[i] * scale, which));
    return mix(1.0, lit / float(taps), inside);
}

vec3 shadowGlass(vec3 sc, float ndl, vec4 info, float second)
{
    float texelWorld = info.y * info.x;
    vec2 edge = min(sc.xy, vec2(1.0, 1.0) - sc.xy);
    float inside = smoothstep(0.0, 0.06, min(edge.x, edge.y));
    VV_BRANCH if (inside <= 0.5) return vec3_splat(1.0);
    float bias = (texelWorld * 1.8 * (1.0 - ndl) + 0.05) / info.z;
    vec4 glass = second > 0.5 ? texture2DLod(s_shadowTintB, sc.xy, 0.0) : texture2DLod(s_shadowTint, sc.xy, 0.0);
    return (sc.z - bias > glass.a) ? glass.rgb : vec3_splat(1.0);
}

float sunShadow(vec3 world, vec3 n, float ndl, out vec3 tint)
{
    tint = vec3_splat(1.0);
    if (u_shadowInfo.w < 0.5) return -1.0;
    float texelWorld = u_shadowInfo.y * u_shadowInfo.x;
    vec3 receiver = world;
    // Lock the receiver to the centres of world-space texels on axis-aligned
    // surfaces. Never snap the coordinate normal to the surface.
    VV_BRANCH if (u_packEffects.x > 0.5 && max(abs(n.x), max(abs(n.y), abs(n.z))) > 0.999) {
        vec3 snapped = (floor(world * 16.0) + vec3_splat(0.5)) * (1.0 / 16.0);
        receiver += (snapped - world) * (vec3_splat(1.0) - abs(n));
    }
    vec3 p = receiver + n * (texelWorld * 1.5 + 0.02);
    vec3 sc = mul(u_shadowMtx, vec4(p, 1.0)).xyz;
    float fade = u_shadowInfoB.w;
    tint = shadowGlass(sc, ndl, u_shadowInfo, 0.0);
    vec3 scB = vec3_splat(0.0);
    VV_BRANCH if (fade > 0.0)
    {
        scB = mul(u_shadowMtxB, vec4(p, 1.0)).xyz;
        tint = mix(tint, shadowGlass(scB, ndl, u_shadowInfoB, 1.0), fade);
    }
    if (u_shadowInfo.w < 0.5)
        return -1.0;
    float filterLevel = floor(S_SHADOW_FILTER + 0.5);
    int taps = filterLevel < 0.5 ? 1 : (filterLevel < 1.5 ? 8 : (filterLevel < 2.5 ? 12 : 20));
    float lit = shadowTap(sc, ndl, u_shadowInfo, 0.0, taps);
    VV_BRANCH if (fade > 0.0)
        lit = mix(lit, shadowTap(scB, ndl, u_shadowInfoB, 1.0, taps), fade);
    VV_BRANCH if (u_shadowInfoE.w > 0.5 && lit > 0.0)
    {
        vec3 scE = mul(u_shadowMtxE, vec4(p, 1.0)).xyz;
        lit = min(lit, shadowTap(scE, ndl, u_shadowInfoE, 2.0, taps));
    }
    return lit;
}

// Mesher encodes the exact legacy directional shade in the packed normal's
// alpha. Color already includes vertex AO. Remove only directional shade;
// never estimate it from a derivative normal or multiply AO a second time.
vec3 unshadeTerrainTint(vec3 tint, float faceShade)
{
    return clamp(tint / (faceShade > 0.001 ? faceShade : 1.0), 0.0, 1.0);
}

vec3 surfaceAlbedo(vec3 textureColor, vec3 tint, vec3 n)
{
    return vvPow(clamp(textureColor * tint, 0.0, 1.0), vec3_splat(2.2));
}

vec3 localBlockLighting(vec3 n, vec3 rel, float blockLevel)
{
    float held = u_heldLight.x / 15.0;
    if (held > blockLevel) {
        float d = length(rel);
        float reach = 3.0 + 11.0 * held;
        float a = clamp(1.0 - d / reach, 0.0, 1.0);
        blockLevel = max(blockLevel, a * a * held * (0.45 + 0.55 * max(dot(n, -rel / max(d, 0.001)), 0.0)));
    }
    float b2 = blockLevel * blockLevel;
    return vec3(1.0, 0.59, 0.26) * b2 * (0.09 + 2.9 * b2) * S_BLOCK;
}

float rasterVisibility(vec3 rel, vec3 n, vec3 L, out vec3 glass)
{
    float visibility = sunShadow(rel + u_camera.xyz, n, max(dot(n, L), 0.0), glass);
    return visibility < 0.0 ? 1.0 : mix(1.0, visibility, S_SHADOW_STRENGTH);
}

#include "vv_surface.slang"
#ifdef PERLIN_SOFTWARE_RT
#include "software_ray.slang"
#include "rt_surface.slang"
#endif

vec3 vvLit(vec3 texRgb, vec3 tint, vec3 n, vec3 rel, vec2 light, float backlight, float emissive, vec3 sunLight, vec3 skyLight, float material, vec3 shadingNormal)
{
    vec3 albedo = surfaceAlbedo(texRgb, tint, n);
    if (u_skyParams.z <= 0.5) {
        vec3 lm = vvPow(sampleLightmap(light * 240.0), vec3_splat(2.2));
        return vvTonemap(albedo * (lm * 1.8 + localBlockLighting(n, rel, light.x) + vec3_splat(emissive * 3.0)));
    }
#ifdef PERLIN_SOFTWARE_RT
    return rtSurface(albedo, n, shadingNormal, rel, light, backlight, emissive, sunLight, skyLight, material);
#else
    return vibrantSurface(albedo, n, shadingNormal, rel, light, backlight, emissive, sunLight, skyLight, material);
#endif
}

vec3 vvLit(vec3 texRgb, vec3 tint, vec3 n, vec3 rel, vec2 light, float backlight, float emissive, vec3 sunLight, vec3 skyLight, float material)
{
    return vvLit(texRgb, tint, n, rel, light, backlight, emissive, sunLight, skyLight, material, n);
}

vec3 vvFogColor(vec4 haze)
{
    return mix(u_fogColor.rgb, haze.rgb, step(0.5, u_skyParams.z) * (1.0 - vvUnderwater()));
}

vec3 vvFog(vec3 color, vec2 fogDistance, vec4 haze, vec3 relative)
{
    if (u_fogEnv.x >= 100000.0)
        return color;
    color = mix(color, haze.rgb, haze.a);
    VV_BRANCH if (vvUnderwater() > 0.5)
    {
        float range = max(u_fogEnv.y, 6.0);
        vec3 trans = exp(-vec3(3.4, 1.7, 1.4) * fogDistance.x / range);
        return color * trans + haze.rgb * (vec3_splat(1.0) - trans);
    }
    float f = fogAmount(fogDistance.x, fogDistance.y);
    f = f * f * (3.0 - 2.0 * f);
    color = mix(color, vvFogColor(haze), f);
    // Two shadow-map probes approximate a low-cost atmospheric light shaft.
    // This uses the existing cascade, not additional render targets or passes.
    VV_BRANCH if (u_packEffects.y > 0.001 && S_FOG > 0.001 && u_shadowInfo.w > 0.5 &&
                  u_skyParams.z > 0.5 && fogDistance.x > 8.0 && fogDistance.x < 120.0) {
        vec3 L = lightDirection();
        float daylight = smoothstep(0.02, 0.2, L.y);
        if (daylight > 0.0) {
            float lit = 0.0;
            float weight = 0.0;
            VV_LOOP for (int k = 0; k < 2; ++k) {
                float t = k == 0 ? 0.30 : 0.65;
                vec3 sc = mul(u_shadowMtx, vec4(u_camera.xyz + relative * t, 1.0)).xyz;
                if (all(sc.xy > vec2_splat(0.0)) && all(sc.xy < vec2_splat(1.0)) && sc.z >= 0.0 && sc.z <= 1.0) {
                    lit += sc.z - 0.0005 <= shadowDepth(sc.xy, 0.0) ? 1.0 : 0.0;
                    weight += 1.0;
                }
            }
            float facing = max(dot(normalize(relative), L), 0.0);
            float amount = u_packEffects.y * daylight * (lit / max(weight, 1.0)) *
                smoothstep(8.0, 48.0, fogDistance.x) * (1.0 - smoothstep(80.0, 120.0, fogDistance.x)) *
                (0.015 + 0.09 * facing * facing * facing * facing) * (1.0 - vvRain());
            color = mix(color, vvTonemap(vvMainLight() * 1.5), clamp(amount, 0.0, 0.25));
        }
    }
    return color;
}

float isTile(float layer, float tile)
{
    return abs(layer - tile) < 0.5 ? 1.0 : 0.0;
}
