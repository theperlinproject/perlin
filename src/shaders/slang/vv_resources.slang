#pragma once
#include "compat.slang"

UNIFORMS_BEGIN
    mat4 u_mvp;
    mat4 u_terrainClipFromRelative;
    vec4 u_camera;
    vec4 u_fogColor;
    vec4 u_fogEnv;
    vec4 u_fogSky;
    vec4 u_modulator;
    vec4 u_textureInfo;
    vec4 u_atlasGrid; // tiles per side of a layer, its reciprocal, tiles per layer
    vec4 u_chunk;
    vec4 u_cloudOffset;
    vec4 u_cloudColor;
    vec4 u_sunDir;
    vec4 u_time;
    vec4 u_heldLight;
    vec4 u_tiles;
    vec4 u_skyParams;
    vec4 u_dynParams;
    vec4 u_dynLights[8];
    vec4 u_dynColors[8]; // rgb, w: what a light loses for each block
    vec4 u_packSettings[8];
    vec4 u_boatHole[8]; // xyz: hull origin in the world, w: boat heading in radians
    vec4 u_boatInfo;    // x: number of boat hulls whose water surface is clipped
    mat4 u_shadowMtx;
    vec4 u_shadowInfo;
    mat4 u_shadowMtxB;
    vec4 u_shadowInfoB;
    mat4 u_shadowMtxE;
    vec4 u_shadowInfoE;
    vec4 u_cloudMap;
    vec4 u_sceneInfo;
    mat4 u_invMvp;
    vec4 u_viewTexel;
    vec4 u_lightMain;
    vec4 u_lightSky;
    vec4 u_packEffects; // pixel shadows, light shafts, reflected diffuse light, ray budget
#ifdef PERLIN_SOFTWARE_RT
    vec4 u_rayGrid;
    vec4 u_raySeed;
#endif
#ifdef PERLIN_JAVA_UNIFORMS
    PERLIN_JAVA_UNIFORMS
#endif
UNIFORMS_END

SAMPLER2D(s_lightmap, 2, 3);
SAMPLER2D(s_shadow, 4, 5);
SAMPLER2D(s_clouds, 6, 7);
SAMPLER2D(s_tileFlags, 12, 13);
SAMPLER2D(s_shadowTint, 14, 15);
SAMPLER2D(s_shadowB, 16, 17);
SAMPLER2D(s_shadowTintB, 18, 19);
SAMPLER2D(s_shadowEnt, 20, 21);

SAMPLER2D(s_javaAtlas, 40, 41);
SAMPLER2D(s_noise, 42, 43);
SAMPLER2D(s_normals, 44, 45);
SAMPLER2D(s_specular, 46, 47);
SAMPLER2D(s_colortex0, 48, 49);
SAMPLER2D(s_colortex1, 50, 51);
SAMPLER2D(s_colortex2, 52, 53);
SAMPLER2D(s_colortex3, 54, 55);
SAMPLER2D(s_colortex4, 56, 57);
SAMPLER2D(s_colortex5, 58, 59);
SAMPLER2D(s_colortex6, 60, 61);
SAMPLER2D(s_colortex7, 62, 63);
SAMPLER2D(s_colortex8, 64, 65);
SAMPLER2D(s_gaux2, 66, 67);
SAMPLER2D(s_gaux4, 68, 69);
SAMPLER2D(s_colortex9, 70, 71);
SAMPLER2D(s_colortex10, 72, 73);
SAMPLER2D(s_colortex11, 74, 75);
SAMPLER2D(s_colortex12, 76, 77);
SAMPLER2D(s_colortex13, 78, 79);
SAMPLER2D(s_colortex14, 80, 81);
SAMPLER2D(s_colortex15, 82, 83);

SAMPLER2D(s_javaMaterials, 84, 85);

#include "atlas_pages.slang"
