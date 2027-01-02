#include "compat.slang"

#include "vv_resources.slang"
#include "vv_common.slang"
#include "vv_terrain_common.slang"

struct VsIn
{
    [[vk::location(0)]] vec3 a_position : TEXCOORD0;
    [[vk::location(1)]] vec4 a_normal : TEXCOORD1;
    [[vk::location(2)]] vec4 a_color0 : TEXCOORD2;
    [[vk::location(4)]] vec2 a_texcoord0 : TEXCOORD4;
    [[vk::location(5)]] vec4 a_texcoord1 : TEXCOORD5;
};
struct VsOut
{
    float4 clipPosition : SV_Position;
    [[vk::location(0)]] vec4 v_color0 : TEXCOORD0;
    [[vk::location(1)]] vec2 v_texcoord0 : TEXCOORD1;
    [[vk::location(2)]] vec2 v_fog : TEXCOORD2;
    [[vk::location(3)]] nointerpolation float v_layer : TEXCOORD3;
    [[vk::location(4)]] float v_visibility : TEXCOORD4;
    [[vk::location(5)]] vec3 v_rel : TEXCOORD5;
    [[vk::location(6)]] vec2 v_light : TEXCOORD6;
    [[vk::location(7)]] nointerpolation float v_foliage : TEXCOORD7;
    [[vk::location(8)]] vec4 v_haze : TEXCOORD8;
};
struct FsIn
{
    float4 fragCoord : SV_Position;
    [[vk::location(0)]] vec4 v_color0 : TEXCOORD0;
    [[vk::location(1)]] vec2 v_texcoord0 : TEXCOORD1;
    [[vk::location(2)]] vec2 v_fog : TEXCOORD2;
    [[vk::location(3)]] nointerpolation float v_layer : TEXCOORD3;
    [[vk::location(4)]] float v_visibility : TEXCOORD4;
    [[vk::location(5)]] vec3 v_rel : TEXCOORD5;
    [[vk::location(6)]] vec2 v_light : TEXCOORD6;
    [[vk::location(7)]] nointerpolation float v_foliage : TEXCOORD7;
    [[vk::location(8)]] vec4 v_haze : TEXCOORD8;
};

namespace vs_stage
{
static vec4 gl_Position;
static vec3 a_position;
static vec4 a_color0;
static vec4 a_normal;
static vec2 a_texcoord0;
static vec4 a_texcoord1;
static vec4 v_color0;
static vec2 v_texcoord0;
static vec2 v_fog;
static float v_layer;
static float v_visibility;
static vec3 v_rel;
static vec2 v_light;
static float v_foliage;
static vec4 v_haze;

void stageMain()
{
    float layer = floor(a_texcoord1.z * 255.0 + 0.5) + floor(a_texcoord1.w * 255.0 + 0.5) * 256.0;
    float tileInfo = vvTileInfo(layer);
    vec3 relative;
    gl_Position = vvTerrainClip(a_position, relative);
    v_foliage = tileInfo;

    v_fog = vec2(length(relative), max(length(relative.xz), abs(relative.y)));
    vec2 light = floor(a_texcoord1.xy * 255.0 + 0.5);
    v_rel = relative;
    v_light = clamp(light / 240.0, 0.0, 1.0);
    v_color0 = vec4(unshadeTerrainTint(a_color0.rgb, a_normal.w), a_color0.a);
    v_texcoord0 = a_texcoord0;
    v_layer = layer;

    v_haze = vvHaze(relative, v_fog.x, false);

    float dist = v_fog.x;
    v_visibility = mix(1.0, u_chunk.x, clamp((dist - 16.0) / 16.0, 0.0, 1.0));
}
}

namespace fs_stage
{
static vec4 gl_FragColor;
static vec4 gl_FragCoord;
static vec4 v_color0;
static vec2 v_texcoord0;
static vec2 v_fog;
static float v_layer;
static float v_visibility;
static vec3 v_rel;
static vec2 v_light;
static float v_foliage;
static vec4 v_haze;

void stageMain()
{
    vec4 tex = sampleBlock(v_texcoord0, v_layer);
    vec3 n = faceNormal(v_rel);
    float lava = max(isTile(v_layer, u_tiles.y), isTile(v_layer, u_tiles.w));
    float foliage = mod(floor(v_foliage + 0.5), 16.0);
    float material = floor(v_foliage / 16.0 + 0.01);
    float leaves = step(0.5, foliage) * step(foliage, 1.5);
    vec4 color = vec4(vvLit(tex.rgb, v_color0.rgb, n, v_rel, v_light, leaves, lava * 0.9, vvMainLight(), vvSkyAmbient(), material), tex.a * v_color0.a);
    color = mix(vec4(vvFogColor(v_haze), color.a), color, v_visibility);
    color.rgb = vvFog(color.rgb, v_fog, v_haze, v_rel);
    gl_FragColor = color;
}
}

[shader("vertex")]
VsOut vsMain(VsIn input)
{
    vs_stage::a_position = input.a_position;
    vs_stage::a_color0 = input.a_color0;
    vs_stage::a_normal = input.a_normal;
    vs_stage::a_texcoord0 = input.a_texcoord0;
    vs_stage::a_texcoord1 = input.a_texcoord1;
    vs_stage::stageMain();
    VsOut output;
    output.clipPosition = vs_stage::gl_Position;
    output.v_color0 = vs_stage::v_color0;
    output.v_texcoord0 = vs_stage::v_texcoord0;
    output.v_fog = vs_stage::v_fog;
    output.v_layer = vs_stage::v_layer;
    output.v_visibility = vs_stage::v_visibility;
    output.v_rel = vs_stage::v_rel;
    output.v_light = vs_stage::v_light;
    output.v_foliage = vs_stage::v_foliage;
    output.v_haze = vs_stage::v_haze;
    return output;
}

[shader("fragment")]
float4 fsMain(FsIn input) : SV_Target
{
    fs_stage::gl_FragCoord = input.fragCoord;
    fs_stage::v_color0 = input.v_color0;
    fs_stage::v_texcoord0 = input.v_texcoord0;
    fs_stage::v_fog = input.v_fog;
    fs_stage::v_layer = input.v_layer;
    fs_stage::v_visibility = input.v_visibility;
    fs_stage::v_rel = input.v_rel;
    fs_stage::v_light = input.v_light;
    fs_stage::v_foliage = input.v_foliage;
    fs_stage::v_haze = input.v_haze;
    fs_stage::v_light.x = litBlockLevel(input.v_rel, input.v_light.x * 15.0) / 15.0;
    if (u_dynParams.x > 0.5)
        fs_stage::v_color0.rgb *= dynamicTint(input.v_rel, input.v_light * 240.0, fs_stage::v_light * 240.0);
    fs_stage::stageMain();
    return fs_stage::gl_FragColor;
}
