// Runs the lighting of Vibrant Visuals next to plain versions of it, which skip nothing.
#include "compat.slang"
#include "vv_resources.slang"
#include "vv_common.slang"
#include "vv_terrain_common.slang"

float plain_cloudCoverage(vec2 coord)
{
    vec2 p = coord - 0.5;
    vec2 i = floor(p);
    vec2 f = smoothstep(0.0, 1.0, fract(p));
    float a = cloudCell(i);
    float b = cloudCell(i + vec2(1.0, 0.0));
    float c = cloudCell(i + vec2(0.0, 1.0));
    float d = cloudCell(i + vec2(1.0, 1.0));
    float blend = mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
    // Continuous coverage across the entire texture, including filled cells.
    return smoothstep(0.40, 0.62, blend);
}

vec4 plain_vvCloudMarch(vec3 origin, vec3 dir, float maxDistance, float steps)
{
    vec4 clearSky = vec4(0.0, 0.0, 0.0, 1.0);
    if (u_skyParams.z < 0.5 || S_CLOUDS < 0.5) return clearSky;
    float base = u_skyParams.x;
    float top = base + CLOUD_THICKNESS;
    float t0 = 0.0, t1 = maxDistance;
    if (abs(dir.y) > 1.0e-6) {
        float a = (base-origin.y)/dir.y, b = (top-origin.y)/dir.y;
        t0 = max(min(a,b),0.0);
        t1 = min(max(a,b),maxDistance);
    } else if (origin.y < base || origin.y > top) return clearSky;
    if (t1 <= t0 || t0 > 2600.0) return clearSky;
    t1 = min(t1,t0+min(192.0,steps*12.0));
    int count = int(clamp(max(steps,ceil((t1-t0)/8.0)),4.0,18.0));
    float dt = (t1-t0)/float(count);
    vec3 body, rim;
    vvCloudColors(body,rim);
    float rain = vvRain();
    float sunward = pow(max(dot(dir,lightDirection()),0.0),10.0)*vvDay()*(1.0-rain);
    vec3 warmth = mix(vec3_splat(1.0),vec3(1.13,0.94,0.88),clamp(sunward*S_CLOUD_GLOW,0.0,1.0));
    float extinction = mix(1.45,1.7,rain)*S_CLOUD_OPACITY;
    vec3 scatter = vec3_splat(0.0);
    float trans = 1.0;
    VV_LOOP for (int i=0; i<18; ++i) {
        if (i>=count) break;
        float t = t0+(float(i)+0.5)*dt;
        vec3 p = origin+dir*t;
        float coverage = plain_cloudCoverage(cloudCoord(p.xz));
        float h = clamp((p.y-base)/max(CLOUD_THICKNESS,0.001),0.0,1.0);
        float profile = smoothstep(0.0,0.12,h)*smoothstep(0.0,0.12,1.0-h);
        float density = extinction*coverage*profile;
        float alpha = 1.0-exp(-density*dt);
        vec3 light = mix(body,rim,0.32+0.45*h)*warmth;
        scatter += trans*alpha*light;
        trans *= 1.0-alpha;
        if (trans<0.005) break;
    }
    float fade = 1.0-smoothstep(950.0,2550.0,t0);
    scatter = mix(scatter,vvHorizonColor(dir)*(1.0-trans),smoothstep(180.0,1600.0,t0)*0.70);
    return vec4(scatter*fade,mix(1.0,trans,fade));
}

float plain_vvCloudShadow(vec3 world)
{
    vec3 L = lightDirection();
    float mid = u_skyParams.x + CLOUD_THICKNESS * 0.5;
    float enabled = step(0.5, u_skyParams.z) * step(0.5, S_CLOUDS) * step(0.5, S_CLOUD_SHADOWS) * step(world.y, mid);
    vec3 p = world + L * ((mid - world.y) / max(L.y, 0.05));
    float c = plain_cloudCoverage(cloudCoord(p.xz));
    return max(1.0 - 0.3 * c * smoothstep(0.05, 0.25, L.y) * enabled * S_CLOUD_SHADOW_STRENGTH, 0.2);
}

float plain_sunShadow(vec3 world, vec3 n, float ndl, out vec3 tint)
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
    VV_BRANCH if (u_shadowInfoE.w > 0.5)
    {
        vec3 scE = mul(u_shadowMtxE, vec4(p, 1.0)).xyz;
        lit = min(lit, shadowTap(scE, ndl, u_shadowInfoE, 2.0, taps));
    }
    return lit;
}

struct Query
{
    vec4 position;  // w: 0 clouds, 1 cloud shadow, 2 sun shadow
    vec4 direction; // w: steps or the light on the surface
};
[[vk::binding(200, 0)]] StructuredBuffer<Query> queries : register(t200, space0);
[[vk::binding(201, 0)]] RWStructuredBuffer<vec4> results : register(u201, space0);
[[vk::binding(202, 0)]] StructuredBuffer<uint> plain : register(t202, space0);

[numthreads(1, 1, 1)]
void csMain(uint3 id : SV_DispatchThreadID)
{
    Query q = queries[id.x];
    bool reference = plain[0] != 0u;
    vec3 tint = vec3_splat(0.0);
    vec4 result;
    if (q.position.w < 0.5)
        result = reference ? plain_vvCloudMarch(q.position.xyz, q.direction.xyz, 6000.0, q.direction.w)
                           : vvCloudMarch(q.position.xyz, q.direction.xyz, 6000.0, q.direction.w);
    else if (q.position.w < 1.5)
        result = vec4_splat(reference ? plain_vvCloudShadow(q.position.xyz) : vvCloudShadow(q.position.xyz));
    else
    {
        result.x = reference ? plain_sunShadow(q.position.xyz, q.direction.xyz, q.direction.w, tint)
                             : sunShadow(q.position.xyz, q.direction.xyz, q.direction.w, tint);
        result.yzw = tint;
    }
    results[id.x] = result;
}
