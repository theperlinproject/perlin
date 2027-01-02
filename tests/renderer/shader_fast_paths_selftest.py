"""Model the exact output bounds of the EASU and terminal-mip shortcuts."""
from pathlib import Path
import math
import random
rng = random.Random(14921)
root = Path(__file__).resolve().parents[2] / "src/shaders/slang"
src = (root / "programs/upscale.slang").read_text()
assert src.index("if (all(f0 == g)") < src.index("vec3 b = fetchPx(base")
reads = 0
for i in range(50000):
    central = [[rng.random() for _ in range(3)] for _ in range(4)]
    if i % 3 == 0:
        central = [central[0]] * 4
    # Arbitrary finite filter output, including overshoot. The clamp is the final operation.
    filtered = [rng.uniform(-4, 4) for _ in range(3)]
    reference = [max(min(x[c] for x in central), min(max(x[c] for x in central), filtered[c])) for c in range(3)]
    equal = all(x == central[0] for x in central)
    result = central[0] if equal else reference
    assert result == reference
    reads += 4 if equal else 12
print(f"50000 EASU clamp cases: {50000*12} -> {reads} modeled texture reads")
for f in ["rd_block_sampling.slang", "vv_block_sampling.slang"]:
    assert '#include "block_sampling.slang"' in (root / f).read_text()
    shader = (root / "block_sampling.slang").read_text()
    assert "u_textureInfo.z > 0.0 && lod >= u_textureInfo.z - 1.0" in shader
    for _ in range(25000):
        size = 2 ** rng.randint(0, 10)
        max_mip = int(math.log2(size))
        lod = rng.uniform(max_mip, max_mip + 4)
        chosen = min(int(lod), max_mip)
        dim = size >> chosen
        assert dim == 1
        for _ in range(2):
            uv = rng.uniform(-1024, 1024)
            adjusted = uv + rng.uniform(-1, 1) / size
            assert math.floor(uv * dim) % dim == math.floor(adjusted * dim) % dim == 0
print("50000 terminal-mip repeat-address comparisons passed")

# Model the broadened RGSS same-texel shortcut at both mip levels.
checks = 0
old_reads = new_reads = 0
for f in ["rd_block_sampling.slang", "vv_block_sampling.slang"]:
    assert '#include "block_sampling.slang"' in (root / f).read_text()
    shader = (root / "block_sampling.slang").read_text()
    assert "if (maxMip >= 0.0)" in shader
    taps = ((.125,.375),(-.125,-.375),(.375,-.125),(-.375,.125))
    for _ in range(50000):
        size = 2 ** rng.randint(2, 10)
        max_mip = int(math.log2(size))
        lod = rng.uniform(0,max_mip+2)
        uv = (rng.uniform(-32,32),rng.uniform(-32,32))
        mip_size = max(1, size >> int(lod))
        phases = [(u*mip_size)%1 for u in uv]
        guard = .375*mip_size/size+.0078125
        skip = lod >= max_mip or (max(map(abs,uv))*mip_size <= 8192 and all(guard < x < 1-guard for x in phases))
        old_reads += 4
        new_reads += 1 if skip else 4
        if skip:
            for d in (mip_size, max(1,mip_size//2)):
                center = tuple(math.floor(u*d)%d for u in uv)
                for tap in taps:
                    assert tuple(math.floor((u+t/size)*d)%d for u,t in zip(uv,tap)) == center
            checks += 1
print(f"100000 RGSS mip-zero through terminal cases: {checks} collapsed; {old_reads} -> {new_reads} modeled taps")

# Exhaust every legal endpoint pair and probe both sides of each cutoff in float32.
from struct import pack, unpack


def f32(value):
    return unpack("f", pack("f", value))[0]


def coverage(near, far):
    return max(0.0, f32(0.5 - f32(near / (near + far))))


aa = (root / "edge_aa.slang").read_text()
assert aa.index("searchSlope > searchLimit") < aa.index("float left = perlinAALumaAt")
cases = skipped = 0
for steps in range(1, 17):
    for near in range(1, steps):
        bound = coverage(near, steps)
        for sample in (0.0, 0.35, 0.75, bound - 1e-5, bound - 1e-7, bound, bound + 1e-7, bound + 1e-5):
            subpixel = f32(max(0.0, sample))
            limit = f32(f32(f32(0.5 - subpixel) * steps) + f32(1e-5))
            stop = f32(near * f32(0.5 + subpixel)) > limit
            for far in range(near, steps + 1):
                expected = max(subpixel, coverage(near, far))
                assert (subpixel if stop else expected) == expected
                cases += 1
                skipped += int(stop)
assert skipped > 0
print(f"{cases} AA endpoint cases matched, including {skipped} bounded exits")

assert src.index("if (contrast <= 0.006)") < src.index("float limit = min(lum")
for contrast in (0.0, 0.005999, 0.006):
    t = max(0.0, min(1.0, (contrast - 0.006) / (0.045 - 0.006)))
    assert t * t * (3.0 - 2.0 * t) == 0.0

# An opaque block hides the faces behind it, so moving one shows the sky through the gap.
for name in ["solid", "depth"]:
    assert "wav" not in (root / f"programs/vv_terrain_{name}.slang").read_text().lower()
assert "vvWavingPosition(" in (root / "programs/vv_terrain_cutout.slang").read_text()
print("opaque terrain does not wave")

# D3D12 terrain replay can use a load-only R32_FLOAT depth view. Keep the
# binding and its only read independent of filtered sampling support.
copy = (root / "programs/terrain_surface_copy.slang").read_text()
depth_reads = [line for line in copy.splitlines() if "s_sceneDepth" in line and "SAMPLER2D(" not in line]
assert len(depth_reads) == 1 and "s_sceneDepth.Load(" in depth_reads[0]
print("terrain replay uses a direct depth load")

# Native LOD needs unwrapped UVs and an integer, non-interpolated layer.
atlas = (root / "atlas_pages.slang").read_text()
generator = (root.parents[2] / "tools/gen_renderdragon_shaders.py").read_text()
assert "flat_varyings=('v_layer'," in generator
assert "v_layer = floor(a_texcoord1.z * 255.0 + 0.5)" in generator
assert "return s_atlas.Sample(s_atlas_s, uvl);" in atlas
assert "return s_atlas.SampleLevel(s_atlas_s, local, lod);" in atlas

# The mesher and the shader agree on where the coordinates of turned tiles start.
header = (root.parents[2] / "src/client/systems/gfx/Tessellator.hpp").read_text()
assert "kTurnedFrom = 48.0f" in header and "#define PERLIN_TURNED_FROM 48.0" in atlas
