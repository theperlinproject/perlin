#pragma once
#include "compat.slang"

UNIFORMS_BEGIN
    mat4 u_mvp;
    mat4 u_terrainClipFromRelative;
    mat4 u_terrainRelativeFromPixel; // divide by w
    vec4 u_camera;
    vec4 u_cameraRest; // what the coordinates of the camera lose as floats
    vec4 u_fogColor;
    vec4 u_fogEnv;
    vec4 u_fogSky;
    vec4 u_skyDepth;
    vec4 u_modulator;
    vec4 u_textureInfo;
    vec4 u_atlasGrid; // tiles per side of a layer, its reciprocal, tiles per layer
    vec4 u_chunk;
    vec4 u_cloudOffset;
    vec4 u_cloudColor;
    vec4 u_dynParams;
    vec4 u_dynLights[8];
    vec4 u_dynColors[8]; // rgb, w: what a light loses for each block
    vec4 u_uiParams;
    vec4 u_uiOverlay;
    vec4 u_uiGlintA;
    vec4 u_uiGlintB;
    vec4 u_rdMaterial;
    mat4 u_modelViewProj;
    mat4 u_viewProj;
    mat4 u_model[1];
    vec4 u_particleModel[4];
    vec4 u_particleParams;
    vec4 u_particleOverlay;
    vec4 u_particleGlint;
UNIFORMS_END

SAMPLER2D(s_lightmap, 2, 3);
SAMPLER2D(s_sky, 22, 23);
SAMPLER2D(s_uiTex, 24, 25);
SAMPLER2D(s_uiGlint, 26, 27);

#include "atlas_pages.slang"
