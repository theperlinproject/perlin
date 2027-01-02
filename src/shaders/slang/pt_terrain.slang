#pragma once
#include "pt_integrator.slang"
#include "block_sampling.slang"
#include "terrain_clip.slang"
#include "dynamic_lights.slang"
#include "dynamic_tint.slang"
struct PtVertex {
    [[vk::location(0)]] vec3 position : TEXCOORD0;
    [[vk::location(1)]] vec4 normal : TEXCOORD1;
    [[vk::location(2)]] vec4 color : TEXCOORD2;
    [[vk::location(4)]] vec2 uv : TEXCOORD4;
    [[vk::location(5)]] vec4 lightTile : TEXCOORD5;
};
struct PtVarying {
    float4 position : SV_Position;
    [[vk::location(0)]] vec4 color : TEXCOORD0;
    [[vk::location(1)]] vec3 rel : TEXCOORD1;
    [[vk::location(2)]] vec2 uv : TEXCOORD2;
    [[vk::location(3)]] vec2 light : TEXCOORD3;
    [[vk::location(4)]] nointerpolation float tile : TEXCOORD4;
};
PtVarying ptVertex(PtVertex v) {
    PtVarying o;
    o.position=rdTerrainClip(v.position,o.rel);
    o.uv=v.uv;
    o.color=vec4(clamp(v.color.rgb/(v.normal.w > 0.001 ? v.normal.w : 1.0),0.0,1.0),v.color.a);
    o.light=clamp(floor(v.lightTile.xy*255.0+0.5)/240.0,0.0,1.0);
    o.tile=floor(v.lightTile.z*255.0+0.5)+256.0*floor(v.lightTile.w*255.0+0.5);
    return o;
}
// Invert the luminance shoulder before mixing an opaque scene sample
// into a linear path. Clipped highlights cannot be reconstructed exactly.
vec3 ptSceneRadiance(vec2 uv) {
    vec3 mapped = ptDecode(texture2DLod(s_sceneColor,uv,0.0).rgb);
    return mapped * exp2(-u_packSettings[0].x) / max(0.35,1.0-0.55*ptLuminance(mapped));
}
vec4 ptTerrain(PtVarying v, int layer) {
    vec2 light = v.light;
    light.x = litBlockLevel(v.rel, light.x * 15.0) / 15.0;
    if (u_dynParams.x > 0.5)
        v.color.rgb *= dynamicTint(v.rel, v.light * 240.0, light * 240.0);
    vec4 tex=sampleBlock(v.uv,v.tile);
    vec3 face=ptNormal(v.rel);
    vec3 dx=dFdx(v.rel), dy=dFdy(v.rel);
    vec2 tx=dFdx(v.uv), ty=dFdy(v.uv);
    vec2 uv=perlinTurnedUv(v.uv,tx,ty);
    float alpha=tex.a*v.color.a;
    if (layer == 1 && alpha < 0.5) discard;
    if (layer == 2 && alpha < 0.001) discard;
    float lava=max(step(abs(v.tile-u_tiles.y),0.5),step(abs(v.tile-u_tiles.w),0.5));
    PtMaterial m=ptMaterial(tex.rgb*v.color.rgb,v.tile,uv,lava,true);
    if (u_skyParams.z < 0.5) {
        vec2 lm=clamp(light*240.0/256.0+vec2_splat(0.5/16.0),vec2_splat(0.5/16.0),vec2_splat(15.5/16.0));
        return vec4(ptDisplay(m.albedo*(ptDecode(texture2DLod(s_lightmap,lm,0.0).rgb)*1.5+vec3_splat(m.emission*4.0))),alpha);
    }
    vec3 n=face;
    if (m.tangentNormal.z < 0.99998) {
        // Solve the tangent frame from the UV Jacobian, including mirrored faces.
        float orientation=sign(tx.x*ty.y-tx.y*ty.x);
        vec3 tangent=(dx*ty.y-dy*tx.y)*orientation;
        vec3 bitangent=(dy*tx.x-dx*ty.x)*orientation;
        if (min(dot(tangent,tangent),dot(bitangent,bitangent))>1e-18)
            n=normalize(normalize(tangent)*m.tangentNormal.x-normalize(bitangent)*m.tangentNormal.y+
                        face*m.tangentNormal.z);
    }
    if (layer == 2 && alpha < 0.995) m.roughness=min(m.roughness,0.16);
    vec3 color=ptSurface(v.rel,face,n,m,light);
    if (layer == 2 && alpha < 0.995) {
        // Thin dielectric. Keep the original scene for depth discontinuities,
        // transparent overlays and surfaces already between the glass and eye.
        float f=ptFresnel(m,-dot(normalize(v.rel),n)).r;
        alpha=mix(alpha,1.0,f);
        if (u_sceneInfo.x>0.5 && u_packEffects.w>=0.5) {
            vec3 through=refract(normalize(v.rel),n,1.0/1.5);
            vec4 projected=mul(u_terrainClipFromRelative,vec4(v.rel+through*0.35,1.0));
            vec2 screen=projected.xy*vec2(0.5,u_sceneInfo.z>0.5 ? 0.5 : -0.5)/max(0.0001,projected.w)+0.5;
            if (projected.w>0.0 && all(screen>vec2_splat(0.0)) && all(screen<vec2_splat(1.0)) &&
                texture2DLod(s_sceneDepth,screen,0.0).r < v.position.z) {
                vec3 behind=ptSceneRadiance(screen);
                vec3 tint=mix(vec3_splat(1.0),m.albedo,alpha);
                color=mix(behind*tint,color,alpha);
                alpha=1.0;
            }
        }
    }
    return vec4(ptAerial(color,v.rel,light.y),layer == 2 ? alpha : 1.0);
}
