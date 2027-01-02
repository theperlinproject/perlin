"""Adapt pinned RenderDragon GLSL to Perlin's vertex and texture interfaces, as slang programs.

Upstream pixel programs are read verbatim, with interface declarations removed,
texture/uniform bindings renamed, and scalar constructors made portable. The
small vertex bridges unpack Perlin's meshes, which use different vertex formats
and CPU skinning from Bedrock. Each vertex/fragment pair is then turned into one
slang program by renderdragon_to_slang. All output lives in the build directory.
"""
import argparse
import json
import re
from pathlib import Path

import renderdragon_to_slang

DEFINES = '''#define INSTANCING__OFF 1
#define RENDER_AS_BILLBOARDS__OFF 1
#define SEASONS__OFF 1
#define DITHERING__OFF 1
#define SOURCE_INPUT_TYPE0__SAMPLED 1
#define SOURCE_INPUT_TYPE1__CONSTANT 1
#define SOURCE_INPUT_TYPE2__CONSTANT 1
#define MULTI_COLOR_TINT__OFF 1
#define ALPHA_TEST__OFF 1
#define FONT_TYPE__TRUE_TYPE 1
#define NO_OCCLUSION__ON 1
#define FLIP_OCCLUSION__OFF 1
'''

COMMON = '#include "rd_common.slang"\n'

TERRAIN_VARYING = '''vec3 a_position : POSITION;
vec4 a_color0 : COLOR0;
vec2 a_texcoord0 : TEXCOORD0;
vec4 a_texcoord1 : TEXCOORD1;
vec4 v_color0 : COLOR0;
vec2 v_texcoord0 : TEXCOORD0;
vec2 v_lightmapUV : TEXCOORD1;
float v_fogAmount : COLOR2;
float v_layer : TEXCOORD3;
vec3 v_lightRelative : TEXCOORD2;
vec3 v_cornerLight : COLOR3;
'''
TERRAIN_IO = 'v_color0, v_texcoord0, v_lightmapUV, v_fogAmount, v_layer, v_lightRelative, v_cornerLight'
TERRAIN_CALL = 'v_color0, v_texcoord0, light, vec2_splat(0.0), vec4(u_fogColor.rgb, v_fogAmount), v_layer'
TERRAIN_ARGS = 'vec4 v_color0, vec2 v_texcoord0, vec3 light, vec2 v_ditheringAndMaskTinting, vec4 v_fog, float v_layer'
TERRAIN_VERTEX = '''void main()
{
    vec3 relative;
    gl_Position = rdTerrainClip(a_position, relative);
    vec2 light = floor(a_texcoord1.xy * 255.0 + 0.5);
    v_lightRelative = relative;
    v_color0 = a_color0;
    v_texcoord0 = a_texcoord0;
    v_layer = floor(a_texcoord1.z * 255.0 + 0.5) + floor(a_texcoord1.w * 255.0 + 0.5) * 256.0;
    v_lightmapUV = clamp(light / 256.0 + vec2_splat(0.5 / 16.0), vec2_splat(0.5 / 16.0), vec2_splat(15.5 / 16.0));
    v_cornerLight = texture2DLod(s_lightmap, v_lightmapUV, 0.0).rgb;
    // Skip the unused fade ramp or fog distances. Both conditions are
    // uniform over the entire draw.
    [branch] if (u_chunk.x == 1.0)
    {
        // The steady-state terrain does not need the fade ramp at all.
        [branch] if (u_fogColor.a == 0.0)
            v_fogAmount = 0.0;
        else
            v_fogAmount = max(rdFog(relative), 0.0);
    }
    else
    {
        float distance = length(relative);
        float visibility = mix(1.0, u_chunk.x, clamp((distance - 16.0) / 16.0, 0.0, 1.0));
        [branch] if (u_fogColor.a == 0.0)
            v_fogAmount = max(0.0, 1.0 - visibility);
        else
            v_fogAmount = max(rdFogDistances(distance, max(length(relative.xz), abs(relative.y))), 1.0 - visibility);
    }
}
'''
UI_VARYING = '''vec3 a_position : POSITION;
vec4 a_color0 : COLOR0;
vec2 a_texcoord0 : TEXCOORD0;
vec4 i_data0 : INSTANCE0;
vec4 i_data1 : INSTANCE1;
vec4 i_data2 : INSTANCE2;
vec4 i_data3 : INSTANCE3;
vec4 i_data4 : INSTANCE4;
vec4 i_data5 : INSTANCE5;
vec4 i_data6 : INSTANCE6;
vec4 i_data7 : INSTANCE7;
vec4 v_color0 : COLOR0;
vec2 v_texcoord0 : TEXCOORD0;
float v_fogAmount : COLOR1;
vec4 v_layerUv : TEXCOORD1;
vec4 v_uiParams : TEXCOORD2;
vec4 v_uiOverlay : TEXCOORD3;
'''
UI_IO = 'v_color0, v_texcoord0, v_fog, v_light, v_layerUv'
UI_BASE = 'v_color0, v_texcoord0, v_uiParams, v_uiOverlay'
UI_STAGE_IO = UI_BASE + ', v_fogAmount'
GLINT_IO = UI_BASE + ', v_layerUv'
UI_LIGHT = 'vec4(v_color0.rgb, 1.0)'
UI_FOG = 'vec4(u_fogColor.rgb, v_fogAmount)'
UI_ZERO = 'vec4_splat(0.0)'
UI_ARGS = 'vec4 v_color0, vec2 v_texcoord0, vec4 v_fog, vec4 v_light, vec4 v_layerUv'
UI_UNIFORMS = '#include "rd_ui.slang"\n'

def portable(text):
    """bgfx's HLSL targets require explicit scalar splats."""
    scalars = set(re.findall(r'\b(?:float|int|uint)\s+(\w+)', text))
    def splat(match):
        typ, arg = match.groups()
        if re.fullmatch(r'[\d.eE+\-]+[fu]?', arg) or arg in scalars or re.fullmatch(r'\w+\.[xyzwrgba]', arg):
            return typ + '_splat(' + arg + ')'
        return match.group(0)
    return re.sub(r'\b(vec[234]|uvec[234])\(([^(),]+)\)', splat, text)

def upstream(root, family, render_pass, args, name, samples=None, replacements=None):
    path = root / 'materials' / family / (render_pass + '.Fragment.glsl')
    text = path.read_text(encoding='utf-8')
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    text = re.sub(r'^#version[^\n]*\n|^precision[^\n]*\n', '', text, flags=re.M)
    text = re.sub(r'^\s*(?:(?:centroid|flat)\s+)?(?:in|out|uniform)\s+[^;]+;\s*$', '', text, flags=re.M)
    text = re.sub(r'^\s*layout\([^\n]+\)\s+out[^;]+;', '', text, flags=re.M)
    text = re.sub(r'\b(?:highp|mediump|lowp)\s+', '', text)
    for sampler, call in (samples or {}).items():
        text = re.sub(r'\btexture\(\s*' + re.escape(sampler) + r'\s*,', call + '(', text)
    text = text.replace('texture(', 'texture2D(')
    for before, after in (replacements or {}).items():
        text = re.sub(r'\b' + re.escape(before) + r'\b', after, text)
    text = re.sub(r'void main\(\)', 'vec4 ' + name + '(' + args + ')', text)
    text = text.replace('bgfx_FragData0 =', 'return')
    if 'bgfx_FragData0' in text or 'sampler2D' in text or 'layout(' in text:
        raise ValueError(f'Unadapted shader interface: {path}')
    return '// Upstream: ' + path.relative_to(root).as_posix() + '\n' + portable(text)

PROGRAMS = {
    'terrain_solid': ('vs_terrain', 'fs_terrain_solid', 'varying_terrain'),
    'terrain_cutout': ('vs_terrain', 'fs_terrain_cutout', 'varying_terrain'),
    'terrain_translucent': ('vs_terrain', 'fs_terrain_translucent', 'varying_terrain'),
    'sky': ('vs_sky', 'fs_sky', 'varying_sky'),
    'star': ('vs_star', 'fs_star', 'varying_star'),
    'sunrise': ('vs_sunrise', 'fs_sunrise', 'varying_sunrise'),
    'celestial': ('vs_celestial', 'fs_celestial', 'varying_celestial'),
    'cloud': ('vs_cloud', 'fs_cloud', 'varying_cloud'),
    'screen': ('vs_screen', 'fs_screen', 'varying_screen'),
    'ui': ('vs_flat_ui', 'fs_ui', 'varying_ui'),
    'entity': ('vs_ui', 'fs_entity', 'varying_ui'),
    'entity_mask': ('vs_ui', 'fs_entity_mask', 'varying_ui'),
    'entity_emissive': ('vs_ui', 'fs_entity_emissive', 'varying_ui'),
    'entity_emissive_only': ('vs_ui', 'fs_entity_emissive_only', 'varying_ui'),
    'entity_glint': ('vs_glint', 'fs_entity_glint', 'varying_ui'),
    'particle': ('vs_ui', 'fs_particle', 'varying_ui'),
    'particle_cutout': ('vs_ui', 'fs_particle_cutout', 'varying_ui'),
    'particle_instances': ('vs_particle_instances', 'fs_particle', 'varying_particle_instances'),
    'particle_cutout_instances': ('vs_particle_instances', 'fs_particle_cutout', 'varying_particle_instances'),
    'weather': ('vs_ui', 'fs_weather', 'varying_ui'),
    'weather_sheets': ('vs_weather_sheets', 'fs_weather', 'varying_particle_instances'),
    'cracks': ('vs_flat_ui', 'fs_cracks', 'varying_ui'),
    'nametag': ('vs_flat_ui', 'fs_nametag', 'varying_ui'),
}

PACKED_TARGETS = '// conduit:optional-program\n// conduit:targets spirv\n'


def pack_terrain(text):
    """Terrain whose corners leave the vertex shader as the bytes they came in.

    Each corner writes 5 values instead of 16, which is most of the cost of distant terrain on tile-based
    GPUs. The pixel shader weighs the three corners of its triangle itself.
    """
    def swap(old, new, count=1):
        nonlocal text
        if text.count(old) != count:
            raise ValueError(f'Terrain shader changed, expected {count} of: {old}')
        text = text.replace(old, new)

    def inputs(stage, qualifier, extra):
        start = text.index('struct ' + stage)
        end = text.index('};', start)
        position = text[start:end].split('\n')[2]
        return start, end, f'''struct {stage}
{{
{position}
    [[vk::location(0)]] vec2 v_texcoord0 : TEXCOORD0;
    [[vk::location(1)]] float v_fogAmount : TEXCOORD1;
    [[vk::location(2)]] {qualifier} uint v_cornerColor : TEXCOORD2;
    [[vk::location(3)]] {qualifier} uint v_cornerData : TEXCOORD3;
{extra}'''

    for stage, qualifier, extra in (('VsOut', 'nointerpolation', ''),
                                    ('FsIn', 'pervertex', '    float3 weights : SV_Barycentrics;\n')):
        start, end, struct = inputs(stage, qualifier, extra)
        text = text[:start] + struct + text[end:]
    swap('    v_cornerLight = texture2DLod(s_lightmap, v_lightmapUV, 0.0).rgb;\n', '')
    for name in ('v_color0', 'v_lightmapUV', 'v_layer', 'v_lightRelative', 'v_cornerLight'):
        swap(f'    output.{name} = vs_stage::{name};\n', '')
        swap(f'    fs_stage::{name} = input.{name};\n', '')
    swap('    return output;\n', '''    output.v_cornerColor = packBytes(input.a_color0);
    output.v_cornerData = packBytes(input.a_texcoord1);
    return output;
''')
    swap('struct VsIn\n', '''uint packBytes(vec4 value)
{
    uint4 bytes = uint4(value * 255.0 + 0.5);
    return bytes.x | bytes.y << 8u | bytes.z << 16u | bytes.w << 24u;
}
vec4 unpackBytes(uint value)
{
    return vec4(uint4(value, value >> 8u, value >> 16u, value >> 24u) & 255u) / 255.0;
}
vec2 cornerLightUV(uint data)
{
    vec2 light = vec2(uint2(data, data >> 8u) & 255u);
    return clamp(light / 256.0 + vec2_splat(0.5 / 16.0), vec2_splat(0.5 / 16.0), vec2_splat(15.5 / 16.0));
}

struct VsIn
''')
    swap('    fs_stage::stageMain();\n', '''    uint3 color = uint3(GetAttributeAtVertex(input.v_cornerColor, 0), GetAttributeAtVertex(input.v_cornerColor, 1),
                        GetAttributeAtVertex(input.v_cornerColor, 2));
    uint3 data = uint3(GetAttributeAtVertex(input.v_cornerData, 0), GetAttributeAtVertex(input.v_cornerData, 1),
                       GetAttributeAtVertex(input.v_cornerData, 2));
    fs_stage::v_color0 = unpackBytes(color.x) * input.weights.x + unpackBytes(color.y) * input.weights.y +
                         unpackBytes(color.z) * input.weights.z;
    fs_stage::v_lightmapUV = cornerLightUV(data.x) * input.weights.x + cornerLightUV(data.y) * input.weights.y +
                             cornerLightUV(data.z) * input.weights.z;
    fs_stage::v_layer = float(data.x >> 16u);
    fs_stage::stageMain();
''')
    start = text.index('    // Most faces have the same light in every corner.')
    end = text.index('    gl_FragColor = rdMain(', start)
    text = text[:start] + '''    vec2 litUV = v_lightmapUV;
    [branch] if (u_dynParams.x > 0.5 && litUV.x * 256.0 - 8.0 < u_dynParams.w)
    {
        vec4 place = mul(u_terrainRelativeFromPixel, vec4(gl_FragCoord.xyz, 1.0));
        v_lightRelative = place.xyz / place.w;
        litUV.x = max(litUV.x, (dynamicBlockLevel(v_lightRelative) + 0.5) / 16.0);
        v_color0.rgb *= dynamicTint(v_lightRelative, v_lightmapUV * 256.0 - 8.0, litUV * 256.0 - 8.0);
    }
    vec3 light = texture2DLod(s_lightmap, litUV, 0.0).rgb;
''' + text[end:]
    return PACKED_TARGETS + text


def generate(root, out):
    out.mkdir(parents=True, exist_ok=True)
    manifest = {}
    sources = {}
    def write(name, text, source=None):
        sources[name] = text
        if source:
            manifest[name] = source
    def fragment(name, family, render_pass, io, args, prefix, call_args, suffix='', samples=None, replacements=None):
        body = upstream(root, family, render_pass, args, 'rdMain', samples, replacements)
        if io == UI_IO:
            # Light RGB is already in vertex colour. Only the fog weight varies,
            # and only enchanted items need the two rotated UV pairs.
            glint = name == 'fs_entity_glint'
            fog = name not in ('fs_ui', 'fs_nametag', 'fs_cracks', 'fs_entity_glint')
            io = GLINT_IO if glint else UI_STAGE_IO if fog else UI_BASE
            call_args = ', '.join(('v_color0', 'v_texcoord0', UI_FOG if fog else UI_ZERO,
                                   UI_LIGHT, 'v_layerUv' if glint else UI_ZERO))
        write(name + '.sc', '$input ' + io + '\n' + COMMON + DEFINES + prefix + body +
              '\nvoid main() { vec4 color = rdMain(' + call_args + ');\n' + suffix + '\ngl_FragColor = color; }\n',
              f'{family}.{render_pass}')

    write('varying_terrain.def.sc', TERRAIN_VARYING)
    write('vs_terrain.sc', '$input a_position, a_color0, a_texcoord0, a_texcoord1\n$output ' + TERRAIN_IO + '\n' + COMMON + TERRAIN_VERTEX)
    for name, render_pass in [('fs_terrain_solid', 'Opaque'), ('fs_terrain_cutout', 'AlphaTest'), ('fs_terrain_translucent', 'Transparent')]:
        body = upstream(root, 'RenderChunk', render_pass, TERRAIN_ARGS, 'rdMain',
                        {'s_LightMapTexture': 'rdLightmap'}, {'FogColor': 'u_fogColor'})
        body = body.replace('rdLightmap( v_lightmapUV)', 'light')
        if 'v_lightmapUV' in body:
            raise ValueError(f'Unadapted light lookup: {name}')
        body = re.sub(r'texture2D\(s_MatTexture,\s*v_texcoord0\)', 'sampleBlock(v_texcoord0, v_layer)', body)
        prefix = '#include "rd_block_sampling.slang"\n'
        write(name + '.sc', '$input ' + TERRAIN_IO + '\n' + COMMON + DEFINES + prefix + body +
              '''
void main() {
    // Most faces have the same light in every corner. The vertex shader already looked that one up,
    // and only a face whose light changes reads the lightmap for each pixel.
    vec3 light = v_cornerLight;
    vec2 slope = abs(dFdx(v_lightmapUV)) + abs(dFdy(v_lightmapUV));
    [branch] if (u_dynParams.x > 0.5 || slope.x + slope.y > 1.0e-6)
    {
        vec2 litUV = v_lightmapUV;
        if (u_dynParams.x > 0.5 && litUV.x * 256.0 - 8.0 < u_dynParams.w)
        {
            litUV.x = max(litUV.x, (dynamicBlockLevel(v_lightRelative) + 0.5) / 16.0);
            v_color0.rgb *= dynamicTint(v_lightRelative, v_lightmapUV * 256.0 - 8.0, litUV * 256.0 - 8.0);
        }
        light = texture2DLod(s_lightmap, litUV, 0.0).rgb;
    }
    gl_FragColor = rdMain(''' + TERRAIN_CALL + '); }\n', 'RenderChunk.' + render_pass)

    write('varying_ui.def.sc', UI_VARYING)
    ui_inputs = '$input a_position, a_color0, a_texcoord0, i_data0, i_data1, i_data2, i_data3, i_data4, i_data5, i_data6, i_data7\n$output '
    ui_vertex = '''void main()
{
    mat4 model = mat4(i_data0, i_data1, i_data2, i_data3);
    vec3 relative = mul(model, vec4(a_position, 1.0)).xyz;
    gl_Position = mul(u_viewProj, vec4(relative, 1.0));
    v_color0 = a_color0;
    v_texcoord0 = a_texcoord0;
    v_uiParams = i_data4;
    v_uiOverlay = i_data5;
'''
    glint_vertex = '''    vec4 glintA = i_data6;
    vec2 glintC = a_texcoord0 - vec2(0.5, 0.5);
    vec2 glint0 = vec2(dot(glintC, vec2(0.9396926, -0.3420201)), dot(glintC, vec2(0.3420201, 0.9396926))) + vec2(0.5, 0.5);
    vec2 glint1 = vec2(dot(glintC, vec2(0.1736482, 0.9848078)), dot(glintC, vec2(-0.9848078, 0.1736482))) + vec2(0.5, 0.5);
    v_layerUv = vec4(glint0 * glintA.zw + vec2(glintA.x, 0.0), glint1 * glintA.zw + vec2(glintA.y, 0.0));
'''
    for name, outputs, extra in (
            ('vs_ui', UI_STAGE_IO, '    v_color0.rgb += i_data6.rgb;\n    v_color0.a *= i_data7.w;\n    v_fogAmount = rdFog(relative) * i_data7.x;\n'),
            ('vs_flat_ui', UI_BASE, '    v_color0 *= vec4(i_data7.yyy, i_data7.w);\n'),
            ('vs_glint', GLINT_IO, glint_vertex)):
        write(name + '.sc', ui_inputs + outputs + '\n' + COMMON + UI_UNIFORMS + ui_vertex + extra + '}\n')
    particle_varying = UI_VARYING.replace('vec2 a_texcoord0', 'vec4 a_texcoord0')
    for i in range(4):
        particle_varying = particle_varying.replace(f'vec4 i_data{i}', f'vec3 i_data{i}')
    for i in range(4, 8):
        particle_varying = particle_varying.replace(f'vec4 i_data{i} : INSTANCE{i};\n', '')
    write('varying_particle_instances.def.sc', particle_varying)
    write('vs_particle_instances.sc', '$input a_position, a_color0, a_texcoord0, i_data0, i_data1, i_data2, i_data3\n$output ' + UI_STAGE_IO + '\n' + COMMON + UI_UNIFORMS + '''
void main()
{
    mat4 model = mat4(u_particleModel[0], u_particleModel[1], u_particleModel[2], u_particleModel[3]);
    vec3 corner;
    if (u_particleParams.y > 0.5) {
        // Uniform across the draw. Keep the two binary32 operations separate.
        precise float product = i_data3.x * i_data3.y;
        precise float sizeFactor = product + i_data3.z;
        vec3 rightUnit = i_data1;
        vec3 upUnit = i_data2;
        if (u_particleParams.y > 1.5 && i_data3.y > 0.5) {
            rightUnit = normalize(vec3(-i_data1.z, 0.0, i_data1.x));
            upUnit = normalize(cross(rightUnit, i_data1));
        }
        precise vec3 rightAxis = rightUnit * sizeFactor;
        precise vec3 upAxis = upUnit * sizeFactor;
        precise vec3 side = a_position.x > 0.5 && a_position.x < 2.5 ? i_data0 + rightAxis : i_data0 - rightAxis;
        corner = a_position.x < 1.5 ? side - upAxis : side + upAxis;
    } else {
        corner = a_position.x < 0.5 ? i_data0 : (a_position.x < 1.5 ? i_data1 : (a_position.x < 2.5 ? i_data2 : i_data3));
    }
    vec2 uv = a_position.x < 0.5 ? vec2(a_texcoord0.x, a_texcoord0.w) :
        (a_position.x < 1.5 ? vec2(a_texcoord0.z, a_texcoord0.w) :
        (a_position.x < 2.5 ? vec2(a_texcoord0.z, a_texcoord0.y) : vec2(a_texcoord0.x, a_texcoord0.y)));
    vec3 relative = mul(model, vec4(corner, 1.0)).xyz;
    gl_Position = mul(u_viewProj, vec4(relative, 1.0));
    v_color0 = a_color0;
    v_texcoord0 = uv;
    v_fogAmount = rdFog(relative);
    v_uiParams = vec4(u_particleParams.x, 0.0, u_particleParams.zw);
    v_uiOverlay = u_particleOverlay;
}
''')
    # An instance is one upright sheet: its left top corner, its two edges, and (texture shift, height in
    # textures). The vertices are the pieces of the texture that show something, repeated down the sheet.
    write('vs_weather_sheets.sc', '$input a_position, a_color0, i_data0, i_data1, i_data2, i_data3\n$output ' + UI_STAGE_IO + '\n' + COMMON + UI_UNIFORMS + '''
void main()
{
    vec2 at = vec2(clamp(a_position.x - i_data3.x, 0.0, 1.0), clamp(a_position.y - i_data3.y, 0.0, i_data3.z));
    vec3 relative = i_data0 + i_data1 * at.x + i_data2 * (at.y / i_data3.z);
    gl_Position = mul(u_viewProj, vec4(relative, 1.0));
    v_color0 = a_color0;
    v_texcoord0 = at + i_data3.xy;
    v_fogAmount = rdFog(relative);
    v_uiParams = vec4(u_particleParams.x, 0.0, 0.0, 0.0);
    v_uiOverlay = vec4_splat(0.0);
}
''')
    samples = {'s_MatTexture0': 'rdBase', 's_MatTexture1': 'rdGlint', 's_GlyphTexture': 'rdBase', 's_ParticleTexture': 'rdBase', 's_CracksTexture': 'rdBase'}
    functions = ''
    fragment('fs_ui', 'UIText', 'Transparent', UI_IO, UI_ARGS, UI_UNIFORMS + functions,
             UI_IO, 'if (u_uiParams.x > 0.0 && color.a < u_uiParams.x) discard;', samples)
    for name, render_pass in [('fs_entity', 'AlphaTest'), ('fs_entity_mask', 'AlphaTestColorMask')]:
        fragment(name, 'Entity', render_pass, UI_IO, UI_ARGS, UI_UNIFORMS + functions, UI_IO,
                 'color.a *= v_color0.a;\nif (u_uiParams.x > 0.0 && color.a < u_uiParams.x) discard;', samples)
    for name, render_pass in [('fs_entity_emissive', 'AlphaTestEmissive'), ('fs_entity_emissive_only', 'AlphaTestEmissiveOnly')]:
        fragment(name, 'Entity', render_pass, UI_IO, UI_ARGS, UI_UNIFORMS + functions, UI_IO,
                 'if (u_uiParams.x > 0.0 && color.a < u_uiParams.x) discard;\ncolor.a = v_color0.a;', samples)
    prefix = UI_UNIFORMS + functions + '#undef SOURCE_INPUT_TYPE0__SAMPLED\n#define SOURCE_INPUT_TYPE0__CONSTANT 1\n#define MatColor0 vec4_splat(0.0)\n#undef OverlayColor\n#define OverlayColor vec4_splat(0.0)\n'
    fragment('fs_entity_glint', 'Entity', 'Glint', UI_IO, UI_ARGS, prefix,
             UI_IO,
             'color.rgb *= texture2D(s_uiTex, v_texcoord0).a; if (u_uiGlintB.a > 0.0) color.rgb *= mix(vec3_splat(1.0), u_uiGlintB.rgb, u_uiGlintB.a); color.a = 0.0;', samples)
    for name, render_pass in [('fs_particle', 'Transparent'), ('fs_particle_cutout', 'AlphaTest')]:
        fragment(name, 'Particle', render_pass, UI_IO, UI_ARGS, UI_UNIFORMS + functions, UI_IO,
                 'if (u_uiParams.x > 0.0 && color.a < u_uiParams.x) discard;', samples)
    fragment('fs_cracks', 'Cracks', 'Transparent', UI_IO, UI_ARGS, UI_UNIFORMS + functions, UI_IO, samples=samples)
    fragment('fs_nametag', 'Nametag', 'Transparent', UI_IO, UI_ARGS, UI_UNIFORMS + functions + '#define CurrentColor vec4_splat(1.0)\n', UI_IO,
             replacements={'v_color': 'v_color0'})
    # Java-style column geometry and RGBA precipitation tiles do not share
    # Bedrock's weather atlas/occlusion contract. Preserve texture alpha and
    # apply light/fade exactly once before straight-alpha blending.
    write('fs_weather.sc', '$input ' + UI_STAGE_IO + '\n' + COMMON + UI_UNIFORMS + '''
void main()
{
    vec4 color = rdBase(v_texcoord0) * v_color0;
    if (color.a < u_uiParams.x) discard;
    color.rgb = mix(color.rgb, u_fogColor.rgb, v_fogAmount);
    gl_FragColor = color;
}
''')

    sky_varying = '''vec3 a_position : POSITION;
vec4 a_color0 : COLOR0;
vec2 a_texcoord0 : TEXCOORD0;
vec4 v_color0 : COLOR0;
vec2 v_texcoord0 : TEXCOORD0;
'''
    sky_io = 'v_color0, v_texcoord0'
    sky_args = 'vec4 v_color0, vec2 v_texcoord0'
    sky_uniforms = '''#define SunMoonColor u_modulator
#define StarsColor u_modulator
'''
    for base, family, render_pass, inputs, color, position, texcoord in [

        ('sky', 'Sky', 'Opaque', 'a_position', 'vec4(a_position, 0.0)', 'a_position', 'vec2_splat(0.0)'),
        ('star', 'Stars', 'Transparent', 'a_position', 'vec4_splat(1.0)', 'a_position', 'vec2_splat(0.0)'),
        ('celestial', 'SunMoon', 'Transparent', 'a_position, a_texcoord0', 'vec4_splat(1.0)', 'a_position', 'a_texcoord0'),
        ('cloud', 'Clouds', 'Transparent', 'a_position, a_texcoord0', 'vec4(a_texcoord0.x * u_cloudColor.rgb, u_cloudColor.a * clamp(1.0 - max(length(a_position + u_cloudOffset.xyz) / max(u_fogSky.y, 1.0) - 0.9, 0.0), 0.0, 1.0))', 'a_position + u_cloudOffset.xyz', 'vec2_splat(0.0)'),
    ]:
        write('varying_' + base + '.def.sc', sky_varying)
        far_depth = '' if base == 'cloud' else '\nif (u_skyDepth.x > 0.5) gl_Position.z = 0.0;'
        write('vs_' + base + '.sc', '$input ' + inputs + '\n$output ' + sky_io + '\n' + COMMON + '\nvoid main() {\ngl_Position = mul(u_mvp, vec4(' + position + ', 1.0));' + far_depth + '\nv_color0 = ' + color + ';\nv_texcoord0 = ' + texcoord + ';\n}\n')
        prefix = sky_uniforms
        if base == 'celestial':
            prefix += 'vec4 rdSky(vec2 uv) { return texture2D(s_sky, uv); }\n'
        call = sky_io
        suffix = ''
        if base == 'sky':
            call = 'mix(u_modulator, u_fogColor, linearFog(length(v_color0.xyz), 0.0, u_fogSky.x) * u_fogColor.a), v_texcoord0'

            suffix = ('float ditherAt = dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715));\n'
                      'float ditherA = fract(52.9829189 * fract(ditherAt));\n'
                      '// The same pattern, moved by (17, 31) pixels.\n'
                      'float ditherB = fract(52.9829189 * fract(ditherAt + 1.32183117));\n'
                      'color.rgb += vec3_splat((ditherA + ditherB - 1.0) / 255.0);')
        fragment('fs_' + base, family, render_pass, sky_io, sky_args, prefix, call, suffix,
                 samples={'s_SunMoonTexture': 'rdSky'})
    for base, inputs, color in [('sunrise', 'a_position, a_color0', 'a_color0 * u_modulator'), ('screen', 'a_position', 'u_modulator')]:
        write('varying_' + base + '.def.sc', sky_varying)
        far_depth = ' if (u_skyDepth.x > 0.5) gl_Position.z = 0.0;' if base == 'sunrise' else ''
        uv = 'vec2_splat(0.0)'
        suffix = ''
        if base == 'screen':
            uv = 'a_position.xy * vec2(0.5, -0.5) + vec2_splat(0.5)'
            # Composite any camera fade over the portal in one straight-alpha draw.
            suffix = '''if (u_rdMaterial.y > 0.0) {
    vec4 portal = perlinAtlasLod(vec3(v_texcoord0, u_rdMaterial.x), 0.0);
    float behind = portal.a * u_rdMaterial.y * (1.0 - color.a);
    float opacity = color.a + behind;
    color = vec4((color.rgb * color.a + portal.rgb * behind) / max(opacity, 0.00001), opacity);
}'''
        write('vs_' + base + '.sc', '$input ' + inputs + '\n$output ' + sky_io + '\n' + COMMON +
              '\nvoid main() { gl_Position = mul(u_mvp, vec4(a_position, 1.0));' + far_depth + ' v_color0 = ' + color + '; v_texcoord0 = ' + uv + '; }\n')
        fragment('fs_' + base, 'Sky', 'Opaque', sky_io, sky_args, sky_uniforms, sky_io, suffix)
    programs = {}
    for program, (vs, fs, varying) in PROGRAMS.items():
        text = renderdragon_to_slang.convert(sources[vs + '.sc'], sources[fs + '.sc'], sources[varying + '.def.sc'], [],
                                     header='// Generated RenderDragon adapter; do not edit.\n',
                                     resources='rd_resources.slang', inline=False, shared=set(),
                                     flat_varyings=('v_layer', 'v_cornerLight', 'v_uiParams', 'v_uiOverlay'))
        variants = {program: text}
        if varying == 'varying_terrain':
            variants[program + '_packed'] = pack_terrain(text)
        for name, source in variants.items():
            target = out / (name + '.slang')
            if not target.exists() or target.read_text() != source:
                target.write_text(source, encoding='utf-8')
            programs[name] = {'file': target.name, 'upstream': manifest.get(fs + '.sc')}
    (out / 'manifest.json').write_text(json.dumps(programs, indent=2) + '\n', encoding='utf-8')

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    generate(args.source, args.output)
