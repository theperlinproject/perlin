#!/usr/bin/env python3
"""Convert an Iris/OptiFine Java shaderpack program to a Perlin RHI .slang program.

Offline conversion (no runtime Java parsing): resolves the pack's #includes,
evaluates the GLSL preprocessor for one vertex + one fragment stage, maps Iris
attributes/uniforms/varyings/samplers onto the RHI slang conventions used by
src/shaders/slang/programs/*.slang, and emits a .slang file plus a coverage
report (unmapped builtins that still need engine feed).

v1 scope: gbuffers_* solid terrain-style passes. Multi-target DRAWBUFFERS,
shadow comparison sampling and pack-option profiles beyond defaults are
reported, not silently stubbed.

Usage:
    java_to_slang.py --pack <shaderpack dir> --program gbuffers_terrain \
        --world world0 --out out.slang
"""

import argparse
import re
import sys
from pathlib import Path

import slang_rewrite as rewrite


class Preproc:
    """Minimal GLSL preprocessor: #define/#undef, #if/#ifdef/#ifndef/#elif/#else/
    #endif, #include. Undefined identifiers in #if expressions count as 0,
    matching the GLSL preprocessor. Records every macro that influenced a
    taken branch so the report can show which pack options mattered."""

    def __init__(self, pack_shaders_dir: Path):
        self.root = pack_shaders_dir
        self.macros: dict[str, str] = {}
        self.funcmacros: dict[str, tuple[str, str]] = {}
        self.used: set[str] = set()
        self.included: list[str] = []
        self.defined_order: list = []

    def define(self, name: str, value: str = "1", depth: int = 0):
        self.macros[name] = value
        self.defined_order.append((name, value, depth))

    def _eval(self, expr: str) -> int:
        e = re.sub(r"//.*$", "", expr.strip())
        e = re.sub(r"/\*.*?\*/", "", e).strip()
        e = re.sub(r"\bdefined\s*\(\s*(\w+)\s*\)", lambda m: "1" if m.group(1) in self.macros else "0", e)
        e = re.sub(r"\bdefined\s+(\w+)", lambda m: "1" if m.group(1) in self.macros else "0", e)

        def num(m):
            name = m.group(0)
            self.used.add(name)

            v: str = name
            seen: set[str] = set()
            for _ in range(32):
                if v in seen:
                    break
                seen.add(v)
                nv = self.macros.get(v, "0").strip()
                if re.fullmatch(r"-?[0-9]+(\.[0-9]+)?", nv):
                    return nv
                if re.fullmatch(r"[A-Za-z_]\w*", nv):
                    v = nv
                    continue
                return "0"
            return "0"

        e = re.sub(r"[A-Za-z_]\w*", num, e)
        e = (
            e.replace("!=", " NEQ ")
            .replace("&&", " and ")
            .replace("||", " or ")
            .replace("!", " not ")
            .replace(" NEQ ", " != ")
        )
        try:
            return 1 if eval(e, {"__builtins__": {}}, {}) else 0
        except Exception:
            return 0

    def expand(self, line: str, _depth: int = 0) -> str:
        """Expand object-like macros in one code line (function-like macros
        pass through: slang keeps the GLSL preprocessor for those)."""
        if _depth > 32 or not self.macros:
            return line
        out = line
        for _ in range(64):
            changed = False
            for name in sorted(self.macros, key=len, reverse=True):
                if "(" in name or name in self.funcmacros:
                    continue
                val = self.macros[name]
                if re.fullmatch(r"[A-Za-z_]\w*", val) and val in self.macros:
                    continue
                new, n = re.subn(r"(?<![A-Za-z0-9_])" + re.escape(name) + r"(?![A-Za-z0-9_(])", val, out)
                if n:
                    out, changed = new, True
            if not changed:
                break
        return out

    def _include_path(self, name: str, here: Path) -> Path:
        name = name.strip().strip('"<>')
        if name.startswith("/"):
            return self.root.joinpath(*name[1:].split("/"))
        return (here.parent / name).resolve()

    def run(self, path: Path, here: Path | None = None) -> str:
        here = here or path
        text = path.read_text(encoding="utf-8", errors="replace")
        out: list[str] = []
        stack: list[dict] = []

        def on() -> bool:
            return all(f["on"] for f in stack)

        joined: list[str] = []
        acc = ""
        for raw in text.splitlines():
            if acc:
                acc += "\n" + raw
            else:
                acc = raw
            if acc.rstrip().endswith("\\") and not acc.lstrip().startswith("//"):
                acc = acc.rstrip()[:-1]
                continue
            joined.append(acc)
            acc = ""
        if acc:
            joined.append(acc)
        depth = 0
        for raw in joined:
            if not raw.strip().startswith("#"):
                depth += raw.count("{") - raw.count("}")
                depth = max(0, depth)
            line = raw.strip()
            m = re.match(
                r"#\s*(if|ifdef|ifndef|elif|else|endif|define|undef|include|version|pragma|line|error)\b(.*)$",
                line,
                re.S,
            )
            if not m:
                if on():
                    out.append(self.expand(raw))
                continue
            d, rest = m.group(1), m.group(2).strip()
            if d == "endif":
                stack.pop()
            elif d == "else":
                f = stack[-1]
                f["on"] = f["parent_on"] and not f["taken"]
                f["taken"] = True
            elif d in ("if", "ifdef", "ifndef"):
                parent = on()
                if d == "if":
                    cond = self._eval(rest)
                elif d == "ifdef":
                    cond = rest.split()[0] in self.macros
                    self.used.add(rest.split()[0])
                else:
                    cond = rest.split()[0] not in self.macros
                    self.used.add(rest.split()[0])
                stack.append({"parent_on": parent, "taken": bool(parent and cond), "on": bool(parent and cond)})
            elif d == "elif":
                f = stack[-1]
                cond = self._eval(rest) if (f["parent_on"] and not f["taken"]) else 0
                f["on"] = bool(f["parent_on"] and not f["taken"] and cond)
                f["taken"] = f["taken"] or bool(f["on"])
            elif d == "define" and on():
                parts = rest.split(None, 1)
                if len(parts) == 1:
                    self.define(parts[0].split("(")[0], "1", depth)
                else:
                    name = parts[0]

                    value = re.sub(r"//.*$", "", parts[1]).strip()
                    value = re.sub(r"/\*.*?\*/", "", value).strip()
                    if "(" in name:
                        fname = name.split("(")[0]
                        params = name[name.index("(") :]
                        self.funcmacros[fname] = (params, value, depth)
                    self.define(name, value, depth)
            elif d == "undef" and on():
                gone = rest.split()[0]
                self.macros.pop(gone, None)
                self.funcmacros.pop(gone, None)
            elif d == "include" and on():
                inc = self._include_path(rest.strip().strip('"'), here)
                self.included.append(
                    str(inc.relative_to(self.root)) if inc.is_relative_to(self.root) else str(inc)
                )
                if inc.is_file():
                    out.append(f"// @included {rest}")
                    out.append(self.run(inc, inc))
                else:
                    out.append(f"// @MISSING-INCLUDE {rest}")

        return "\n".join(out)


STUB_DEFINE_RE = re.compile(r"#\s*define\s+(\w+)")


def preprocess_stage(pack: Path, world: str, program: str, stage: str) -> tuple[str, Preproc]:
    """Run the pack's own .vsh/.fsh stub (holds the stage defines) through Preproc."""
    ext = ".vsh" if stage == "vertex" else ".fsh"
    stub = pack / "shaders" / world / (program + ext)
    if not stub.is_file():
        raise SystemExit(f"missing stub {stub}")
    pp = Preproc(pack / "shaders")
    stub_text = stub.read_text(encoding="utf-8", errors="replace")
    for name in STUB_DEFINE_RE.findall(stub_text):
        pp.define(name)
    pp.define("VERTEX_SHADER" if stage == "vertex" else "FRAGMENT_SHADER")
    return pp.run(stub, stub), pp


DECL_RE = re.compile(
    r"^\s*(flat\s+|centroid\s+|smooth\s+|noperspective\s+)?(attribute|varying|uniform|in|out|inout)\s+"
    r"(sampler\w+|image\w+|void|bool|int|uint|float|vec[234]|ivec[234]|uvec[234]|bvec[234]|mat[234]|mat[234]x[234])\s+([^;]+);",
    re.M,
)

LEGACY_BUILTINS = [
    "gl_Vertex",
    "gl_Normal",
    "gl_Color",
    "gl_MultiTexCoord0",
    "gl_MultiTexCoord1",
    "gl_ModelViewMatrix",
    "gl_ProjectionMatrix",
    "gl_NormalMatrix",
    "gl_TextureMatrix",
    "gl_FragCoord",
    "gl_FragDepth",
]
GL_FRAGDATA_RE = re.compile(r"gl_FragData\s*\[\s*(\d+)\s*\]")
TEXTURE_FN_RE = re.compile(
    r"\b(texture2DProj|texture2DLod|texture2D|textureProj|texelFetch|shadow2D|shadow2DProj|textureLod)\b"
)
SAMPLER_DECL_RE = re.compile(r"uniform\s+sampler\w+\s+(\w+)")


def inventory(source: str) -> dict:
    reps: dict[str, set] = {"legacy": set(), "fragdata": set(), "texfns": set(), "samplers": set()}
    for name in LEGACY_BUILTINS:
        if re.search(r"\b" + re.escape(name) + r"\b", source):
            reps["legacy"].add(name)
    for m in GL_FRAGDATA_RE.finditer(source):
        reps["fragdata"].add(int(m.group(1)))
    for m in TEXTURE_FN_RE.finditer(source):
        reps["texfns"].add(m.group(1))
    for m in SAMPLER_DECL_RE.finditer(source):
        reps["samplers"].add(m.group(1))
    decls = []
    for m in DECL_RE.finditer(source):
        qual, storage, ty, names = m.group(1) or "", m.group(2), m.group(3), m.group(4)
        for chunk in names.split(","):
            chunk = chunk.strip()
            nm = re.match(r"(\w+)(\s*\[\s*(\w*)\s*\])?(\s*=\s*[^,]+)?$", chunk)
            if nm:
                decls.append(
                    {
                        "qual": qual.strip(),
                        "storage": storage,
                        "type": ty,
                        "name": nm.group(1),
                        "array": nm.group(3) or "",
                    }
                )
    return {"refs": reps, "decls": decls}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack", required=True, help="unzipped shaderpack dir (contains shaders/)")
    ap.add_argument("--program", required=True)
    ap.add_argument("--world", default="world0")
    ap.add_argument("--out", help="write combined preprocessed inventory instead of converting")
    ap.add_argument("--inventory", action="store_true", help="only report builtins/uniforms/varyings per stage")
    ap.add_argument("--emit", help="write converted .slang program to this path")
    ap.add_argument(
        "-D",
        "--define",
        action="append",
        default=[],
        help="pack option macro override, e.g. -DRAIN_PUDDLES=2 (repeatable)",
    )
    ap.add_argument(
        "--check", action="store_true", help="validate stage bodies with glslangValidator via a GLSL harness"
    )
    ap.add_argument(
        "--fullscreen",
        action="store_true",
        help="position-only VsIn for composite/deferred/final passes; uvs derive from the fullscreen triangle",
    )
    args = ap.parse_args()

    pack = Path(args.pack)
    results = {}
    for stage in ("vertex", "fragment"):
        src, pp = preprocess_stage(pack, args.world, args.program, stage)
        inv = inventory(src)
        results[stage] = (src, pp, inv)

    for stage in ("vertex", "fragment"):
        src, pp, inv = results[stage]
        print(f"===== {stage} ({len(src)} chars, {len(inv['decls'])} decls) =====")
        r = inv["refs"]
        print("legacy builtins:", sorted(r["legacy"]) or "none")
        print("gl_FragData targets:", sorted(r["fragdata"]) or "none")
        print("texture fns:", sorted(r["texfns"]) or "none")
        print("samplers:", sorted(r["samplers"]) or "none")
        st_in = [d for d in inv["decls"] if d["storage"] in ("in", "attribute")]
        st_out = [d for d in inv["decls"] if d["storage"] in ("out",)]
        st_uni = [d for d in inv["decls"] if d["storage"] == "uniform" and "sampler" not in d["type"]]
        print(f"ins({len(st_in)}):", ", ".join(f"{d['type']} {d['name']}" for d in st_in[:40]))
        print(f"outs({len(st_out)}):", ", ".join(f"{d['type']} {d['name']}" for d in st_out[:40]))
        print(f"uniforms({len(st_uni)}):", ", ".join(f"{d['type']} {d['name']}" for d in st_uni[:60]))
        opt_macros = sorted({m for m in pp.used if m.isupper()})
        print(f"option macros referenced({len(opt_macros)}):", ", ".join(opt_macros[:40]))
        print()
    if args.check:
        import tempfile

        with tempfile.TemporaryDirectory() as td:
            rc = check_program(pack, args.program, args.world, Path(td))
        if rc:
            return rc
    if args.out:
        Path(args.out).write_text(results["vertex"][0] + "\n" + results["fragment"][0])
    if args.emit:
        import json as _json

        rep = emit_program(
            pack,
            args.program,
            args.world,
            Path(args.emit),
            dict(d.split("=", 1) for d in (args.define or [])),
            fullscreen=args.fullscreen,
        )
        print("--- emission report ---")
        print(_json.dumps(rep, indent=1)[:4000])
    return 0


def emit_program(
    pack: Path,
    program: str,
    world: str,
    out: Path,
    extra_defines: dict[str, str] | None = None,
    fullscreen: bool = False,
):
    srcs, pps = {}, {}
    for stage in ("vertex", "fragment"):
        src, pp = preprocess_stage(pack, world, program, stage)
        if extra_defines:
            for k, v in extra_defines.items():
                pp.define(k, v)
            src, pp = preprocess_stage(pack, world, program, stage)

        srcs[stage] = (src, pp)

    if extra_defines:
        srcs = {}
        for stage in ("vertex", "fragment"):
            ext = ".vsh" if stage == "vertex" else ".fsh"
            stub = pack / "shaders" / world / (program + ext)
            pp = Preproc(pack / "shaders")
            for name in STUB_DEFINE_RE.findall(stub.read_text(encoding="utf-8", errors="replace")):
                pp.define(name)
            for k, v in extra_defines.items():
                pp.define(k, v)
            pp.define("VERTEX_SHADER" if stage == "vertex" else "FRAGMENT_SHADER")
            srcs[stage] = (pp.run(stub, stub), pp)

    IRIS_SAMPLERS = [
        "tex",
        "lightmap",
        "normals",
        "specular",
        "shadowtex0",
        "shadowtex1",
        "shadowcolor0",
        "shadowcolor1",
        "depthtex0",
        "depthtex1",
        "noisetex",
        "gaux1",
        "gaux2",
        "gaux3",
        "gaux4",
    ] + [f"colortex{i}" for i in range(16)]
    bodies, uni, samp = {}, {}, set()
    vary: dict[str, list] = {}
    for stage in ("vertex", "fragment"):
        body, uniforms, samplers, ios = rewrite.rewrite_stage(srcs[stage][0], rewrite.SAMPLER_SLOTS)
        bodies[stage] = body
        for n, (t, a) in uniforms.items():
            uni.setdefault(n, (t, a))
        samp |= samplers
        vary[stage] = ios

    for stage in ("vertex", "fragment"):
        for name in IRIS_SAMPLERS:
            if re.search(r"(?<![A-Za-z0-9_])" + re.escape(name) + r"(?![A-Za-z0-9_])", bodies[stage]):
                samp.add(name)

    v_outs = [
        (q if q in ("flat", "centroid", "noperspective") else "", t, n)
        for (q, st, t, n) in vary["vertex"]
        if st in ("varying", "out")
    ]
    f_ins = [
        (q if q in ("flat", "centroid", "noperspective") else "", t, n)
        for (q, st, t, n) in vary["fragment"]
        if st in ("varying", "in")
    ]

    if not fullscreen:
        v_outs.append(("", "float", "jLayer"))

    v_names = {n for _, _, n in v_outs}
    missing = [n for _, _, n in f_ins if n not in v_names]
    if missing:
        raise SystemExit(f"fragment inputs without vertex writer: {missing}")

    needed_matrices: dict[str, str] = {}
    pps = {stage: srcs[stage][1] for stage in ("vertex", "fragment")}
    emitted_macros: set[str] = set()
    for stage in ("vertex", "fragment"):
        bodies[stage] = rewrite.rename_builtins(bodies[stage], needed_matrices)

    if any("u_jFogStart" in bodies[stage] or "u_jFogScale" in bodies[stage] for stage in ("vertex", "fragment")):
        uni.setdefault("FogStart", ("float", ""))
        uni.setdefault("FogScale", ("float", ""))

    smap = {s: rewrite.SAMPLER_SLOTS.get(s, s) for s in samp}
    for stage in ("vertex", "fragment"):
        bodies[stage] = rewrite.convert_stage_body(
            bodies[stage], smap, pps[stage], emitted_macros, needed_matrices, uni
        )

    import json as _json

    try:
        _slot_nums = {
            k: v[0]
            for k, v in _json.loads(
                (Path(__file__).resolve().parent.parent / "src/shaders/slang/texture_slots.json").read_text()
            ).items()
        }
    except Exception:
        _slot_nums = {}
    _known_slots = set(_slot_nums)
    try:
        _vv = (Path(__file__).resolve().parent.parent / "src/shaders/slang/vv_resources.slang").read_text()
        _vv += (Path(__file__).resolve().parent.parent / "src/shaders/slang/atlas_pages.slang").read_text()
        _vv_declared = set(re.findall(r"SAMPLER2D(ARRAY)?\((\w+)", _vv))
        _vv_declared = {m[1] if isinstance(m, tuple) else m for m in _vv_declared}
    except Exception:
        _vv_declared = set()
    unmapped_samplers = sorted(
        s for s in samp if s not in rewrite.SAMPLER_SLOTS or rewrite.SAMPLER_SLOTS[s] not in _known_slots
    )
    targets = sorted(
        {int(m) for stage in ("vertex", "fragment") for m in re.findall(r"gl_FragData(\d+)", bodies[stage])}
        or [0]
    )
    n_targets = max(targets) + 1

    lines: list[str] = []
    lines.append(f"// Converted from Java shaderpack program {program} ({world}).")
    lines.append("// v1 converter output: uniform feed + renderer wiring still needed, see report.")
    lines.append('#include "compat.slang"')
    # Only converted programs that use GLSL boolean vectors need these aliases;
    # avoid rebuilding every unrelated shader through the shared include.
    for n in (2, 3, 4):
        if any(ty == f"bvec{n}" for ty, _ in uni.values()) or any(
            re.search(rf"\bbvec{n}\b", body) for body in bodies.values()
        ):
            lines.append(f"typealias bvec{n} = bool{n};")

    lines.append("")
    lines.append("// Iris uniforms: engine must feed these each frame/draw.")
    lines.append("#define PERLIN_JAVA_UNIFORMS " + "\\")
    for name in sorted(uni):
        ty, arr = uni[name]
        st = rewrite.uniform_buffer_type(ty)
        lines.append(f"    {st} u_j{name}" + (f"[{arr}]" if arr else "") + "; " + "\\")
    for _, member in sorted(needed_matrices.items()):
        mty = "float3x3" if "Normal" in member else "float4x4"
        lines.append(f"    {mty} {member}; " + "\\")
    lines.append("")
    lines.append('#include "vv_resources.slang"')
    lines.append("#undef PERLIN_JAVA_UNIFORMS")
    lines.append("")
    for s in sorted(samp):
        slot = rewrite.SAMPLER_SLOTS.get(s, s)
        if slot in _known_slots and slot in _vv_declared:
            lines.append(f"// java sampler {s} -> RHI slot {slot} (see vv_resources.slang)")
        elif slot in _known_slots:
            n = _slot_nums[slot]
            lines.append(f"// java sampler {s} -> RHI slot {slot} (declared here)")
            lines.append(f"SAMPLER2D({slot}, {n * 2}, {n * 2 + 1});")
        else:
            lines.append(f"// TODO(java): sampler {s} has no RHI slot yet: left unbound below")
            lines.append(f"Texture2D {slot};")
            lines.append(f"SamplerState {slot}_s;")
    lines.append("")

    loc = {n: i for i, (_, _, n) in enumerate(v_outs)}
    lines.append("struct VsIn")
    lines.append("{")

    vin = [e for e in rewrite.VERTEX_INPUTS if not fullscreen or e[1] == "a_position"]
    for ty, nm, lc, _ in vin:
        if nm in rewrite.PACKED_INPUTS:
            pty, pnm, plc, _stmts = rewrite.PACKED_INPUTS[nm]

            if pty is None:
                continue
            lines.append(
                f"    [[vk::location({plc})]] {rewrite.GLSL_TO_SLANG_TYPE.get(pty, pty)} {pnm} : TEXCOORD{plc};"
            )
        else:
            lines.append(
                f"    [[vk::location({lc})]] {rewrite.GLSL_TO_SLANG_TYPE.get(ty, ty)} {nm} : TEXCOORD{lc};"
            )
    lines.append("};")
    lines.append("struct VsOut")
    lines.append("{")
    lines.append("    float4 clipPosition : SV_Position;")
    for _q, t, n in v_outs:
        flat = (
            "nointerpolation "
            if _q == "flat"
            else "noperspective "
            if _q == "noperspective"
            else "centroid "
            if _q == "centroid"
            else ""
        )
        lines.append(
            f"    [[vk::location({loc[n]})]] {flat}{rewrite.GLSL_TO_SLANG_TYPE.get(t, t)} v_{n} : TEXCOORD{loc[n]};"
        )
    lines.append("};")
    lines.append("struct FsIn")
    lines.append("{")
    lines.append("    float4 fragCoord : SV_Position;")
    for _q, t, n in v_outs:
        flat = (
            "nointerpolation "
            if _q == "flat"
            else "noperspective "
            if _q == "noperspective"
            else "centroid "
            if _q == "centroid"
            else ""
        )
        lines.append(
            f"    [[vk::location({loc[n]})]] {flat}{rewrite.GLSL_TO_SLANG_TYPE.get(t, t)} v_{n} : TEXCOORD{loc[n]};"
        )
    lines.append("};")
    lines.append("struct FsOut")
    lines.append("{")
    for t in range(n_targets):
        lines.append(f"    float4 t{t} : SV_Target{t};")
    lines.append("};")
    lines.append("")

    for stage in ("vertex", "fragment"):
        ns = "vs_stage" if stage == "vertex" else "fs_stage"
        lines.append(f"namespace {ns}")
        lines.append("{")
        if stage == "vertex":
            lines.append("static float4 gl_Position;")
            for ty, nm, _lc, _ in rewrite.VERTEX_INPUTS:
                lines.append(f"static {rewrite.GLSL_TO_SLANG_TYPE.get(ty, ty)} {nm};")
            for _q, t, n in v_outs:
                lines.append(f"static {rewrite.GLSL_TO_SLANG_TYPE.get(t, t)} {n};")
        else:
            lines.append("static float4 gl_FragCoord;")
            for t in range(n_targets):
                lines.append(f"static float4 gl_FragData{t};")
            for _q, t, n in v_outs:
                lines.append(f"static {rewrite.GLSL_TO_SLANG_TYPE.get(t, t)} {n};")
        for name in sorted(uni):
            ty, arr = uni[name]
            lines.append(
                f"static {rewrite.GLSL_TO_SLANG_TYPE.get(ty, ty)} {name}" + (f"[{arr}]" if arr else "") + ";"
            )
        for _java, member in sorted(needed_matrices.items()):
            mty = "float3x3" if "Normal" in member else "float4x4"
            lines.append(f"static {mty} {member};")
        lines.append(bodies[stage])
        lines.append("}")
        lines.append("")

    lines.append("// the pack spells matrix math M * v; slang only defines mul():")
    lines.append("// cover the pack's combinations so bodies stay untouched.")
    for _m, _v in (("float2x2", "float2"), ("float3x3", "float3"), ("float4x4", "float4")):
        lines.append(f"{_v} operator*({_m} m, {_v} v) {{ return mul(m, v); }}")
        lines.append(f"{_v} operator*({_v} v, {_m} m) {{ return mul(v, m); }}")
    for _a, _b, _c in (
        ("float2x2", "float2x2", "float2"),
        ("float3x3", "float3x3", "float3"),
        ("float4x4", "float4x4", "float4"),
    ):
        lines.append(f"{_a} operator*({_a} a, {_a} b) {{ return mul(a, b); }}")
    lines.append("")
    lines.append("// manual depth compare keeps the pack's own PCF taps; works with the")
    lines.append("// existing non-comparison depth samplers until an RHI compare sampler exists.")
    lines.append("float4 javaShadow2D(Texture2D t, SamplerState s, float3 uvw)")
    lines.append(
        "{ if (u_shadowInfo.w <= 0.0 || any(uvw.xyz < 0.0) || any(uvw.xyz > 1.0)) return float4(1.0); return float4(step(uvw.z, t.Sample(s, uvw.xy).r)); }"
    )
    lines.append("float4 javaShadow2D(Texture2D t, SamplerState s, float4 uvw)")
    lines.append(
        "{ if (u_shadowInfo.w <= 0.0 || any(uvw.xyz < 0.0) || any(uvw.xyz > 1.0)) return float4(1.0); return float4(step(uvw.z, t.Sample(s, uvw.xy).r)); }"
    )
    lines.append("float javaShadow2DProj(Texture2D t, SamplerState s, float4 uvw)")
    lines.append("{ float w = max(uvw.w, 1e-6); return step(uvw.z / w, t.Sample(s, uvw.xy / w).r); }")
    lines.append("float javaTextureProj(Texture2D t, SamplerState s, float4 uvw)")
    lines.append("{ float w = max(uvw.w, 1e-6); return t.Sample(s, uvw.xy / w).r; }")
    lines.append(
        "int2 javaTextureSize(Texture2D t, int lod) { uint w = 0, h = 0, n = 0; t.GetDimensions(uint(lod), w, h, n); return int2(w, h); }"
    )
    lines.append("")
    lines.append("// engine light bytes are 0..15 levels; the pack wants 0..1")
    lines.append("float4 javaLightCoord(float4 t) { return float4((t.xy * 255.0 + 8.0) / 256.0, t.zw); }")
    lines.append("")
    lines.append("VsOut vsMain(VsIn input)")
    lines.append("{")

    fs_pre = {
        "a_texcoord0": "vs_stage::a_texcoord0 = vec2(input.a_position.x * 0.5 + 0.5, 0.5 - input.a_position.y * 0.5);",
        "a_texcoord1": "vs_stage::a_texcoord1 = vec4(0.5, 0.5, 0.0, 1.0);",
    }
    for _ty, nm, _lc, _ in rewrite.VERTEX_INPUTS:
        if fullscreen and nm not in ("a_position", "a_texcoord0", "a_texcoord1"):
            continue
        if nm in fs_pre and fullscreen:
            lines.append(f"    {fs_pre[nm]}")
        elif nm in rewrite.PACKED_INPUTS:
            _pty, pnm, _plc, stmts = rewrite.PACKED_INPUTS[nm]
            for st in stmts:
                lines.append(f"    {st.replace('{src}', 'input.' + pnm) if pnm else st}")
        else:
            lines.append(f"    vs_stage::{nm} = input.{nm};")
    if program in ("gbuffers_terrain", "gbuffers_water"):
        lines.extend(
            [
                "    float3 perlinLightRelative = input.a_position - u_camera.xyz;",
                "    float perlinLight = input.a_texcoord1.x * 255.0 / 16.0;",
                "    for (int i = 0; i < clamp(int(u_dynParams.y), 0, 8); ++i)",
                "        perlinLight = max(perlinLight, u_dynLights[i].w - length(perlinLightRelative - u_dynLights[i].xyz));",
                "    if (u_dynParams.y > 0.0) vs_stage::a_texcoord1.x = clamp(perlinLight * 16.0 / 255.0, 0.0, 240.0 / 255.0);",
            ]
        )
        lines.append("    { float ao = fract(input.a_tPacked) * 16.0; ao = ao > 0.0 ? ao : 1.0;")
        lines.append(
            "      vs_stage::a_color0.rgb /= max(ao * input.a_nPacked.w, 1.0 / 255.0); vs_stage::a_color0.a = ao; }"
        )
    if program in ("gbuffers_terrain", "gbuffers_water", "shadow"):
        lines.append(
            "    { int id = int(input.a_ePacked + 0.5); vs_stage::a_mcEntity.x = texelFetch(s_javaMaterials, int2(id & 255, id >> 8), 0).r; }"
        )
    for name in sorted(uni):
        lines.append(rewrite.uniform_feed("vs_stage", name, *uni[name]))
    for _java, member in sorted(needed_matrices.items()):
        lines.append(f"    vs_stage::{member} = {member};")

    if not fullscreen:
        lines.append(
            "    vs_stage::jLayer = floor(input.a_texcoord1.z * 255.0 + 0.5) + floor(input.a_texcoord1.w * 255.0 + 0.5) * 256.0;"
        )
    lines.append("    vs_stage::stageMain();")
    lines.append("    VsOut output;")
    lines.append(
        "    output.clipPosition = float4(input.a_position.xy, 0.0, 1.0);"
        if fullscreen
        else "    output.clipPosition = vs_stage::gl_Position;"
    )
    for _q, _t, n in v_outs:
        lines.append(f"    output.v_{n} = vs_stage::{n};")
    lines.append("    return output;")
    lines.append("}")
    lines.append("")
    lines.append('[shader("fragment")]')
    lines.append("FsOut fsMain(FsIn input)")
    lines.append("{")
    lines.append("    fs_stage::gl_FragCoord = input.fragCoord;")
    for _q, _t, n in v_outs:
        lines.append(f"    fs_stage::{n} = input.v_{n};")
    for name in sorted(uni):
        lines.append(rewrite.uniform_feed("fs_stage", name, *uni[name]))
    for _java, member in sorted(needed_matrices.items()):
        lines.append(f"    fs_stage::{member} = {member};")
    lines.append("    fs_stage::stageMain();")
    lines.append("    FsOut output;")
    for t in range(n_targets):
        lines.append(f"    output.t{t} = fs_stage::gl_FragData{t};")
    lines.append("    return output;")
    lines.append("}")
    lines.append("")

    out.write_text("\n".join(line.rstrip() for line in lines), encoding="utf-8")
    return {
        "program": program,
        "world": world,
        "varyings": [(t, n) for _, t, n in v_outs],
        "uniform_count": len(uni),
        "extra_matrices": sorted(needed_matrices.items()),
        "samplers_mapped": {s: rewrite.SAMPLER_SLOTS[s] for s in sorted(samp) if s in rewrite.SAMPLER_SLOTS},
        "samplers_unmapped": unmapped_samplers,
        "targets": targets,
        "legacy": sorted(
            {m.split("[")[0] for m in needed_matrices}
            | ({"gl_FragCoord"} if any("gl_FragCoord" in b for b in bodies.values()) else set())
        ),
    }


GLSL_TYPE = {
    "bool": "bool",
    "int": "int",
    "uint": "uint",
    "float": "float",
    "vec2": "vec2",
    "vec3": "vec3",
    "vec4": "vec4",
    "ivec2": "ivec2",
    "ivec3": "ivec3",
    "mat4": "mat4",
}


def _harness(program: str, world: str, pack: Path, stage: str) -> tuple[str, dict]:
    src, _pp = preprocess_stage(pack, world, program, stage)
    body, uniforms, samplers, ios = rewrite.rewrite_stage(src, rewrite.SAMPLER_SLOTS)
    IRIS = [
        "tex",
        "lightmap",
        "normals",
        "specular",
        "shadowtex0",
        "shadowtex1",
        "shadowcolor0",
        "shadowcolor1",
        "depthtex0",
        "depthtex1",
        "noisetex",
        "gaux1",
        "gaux2",
        "gaux3",
        "gaux4",
    ] + [f"colortex{i}" for i in range(16)]
    for name in IRIS:
        if re.search(r"(?<![A-Za-z0-9_])" + re.escape(name) + r"(?![A-Za-z0-9_])", body):
            samplers.add(name)
    needed: dict[str, str] = {}
    body = rewrite.rename_builtins(body, needed)
    smap = {s: rewrite.SAMPLER_SLOTS.get(s, s) for s in samplers}
    body = rewrite._rename_samplers(body, smap)
    head = rewrite.render_defines(_pp)
    if head:
        body = head + "\n" + body

    outs = [
        (t, n, ("flat " if q in ("flat", "centroid") else ""))
        for (q, st, t, n) in ios
        if st in ("varying", "out", "in")
    ]
    is_vert = stage == "vertex"

    decls = ["#version 430", "precision highp float;", "precision highp int;"]
    if is_vert:
        for ty, nm, _lc, _ in rewrite.VERTEX_INPUTS:
            decls.append(f"layout(location={_lc}) in {GLSL_TYPE.get(ty, ty)} {nm};")
    else:
        decls.append("layout(location=0) out vec4 t0;")
        decls.append("layout(location=1) out vec4 t1;")
        decls.append("#define gl_FragData0 t0")
        decls.append("#define gl_FragData1 t1")
    if is_vert:
        for t, n, q in outs:
            decls.append(f"{q}out {GLSL_TYPE.get(t, t)} {n};")
    else:
        for t, n, q in outs:
            decls.append(f"{q}in {GLSL_TYPE.get(t, t)} {n};")
    for name in sorted(uniforms):
        ty, arr = uniforms[name]
        decls.append(f"uniform {GLSL_TYPE.get(ty, 'vec4')} {name}{f'[{arr}]' if arr else ''};")
    for _, member in sorted(needed.items()):
        mty = "mat3" if "Normal" in member else "mat4"
        decls.append(f"uniform {mty} {member};")
    for s in sorted(samplers):
        slot = rewrite.SAMPLER_SLOTS.get(s, s)
        decls.append(f"uniform sampler2D {slot};")
        decls.append(f"uniform sampler2D {slot}_s;  // split sampler only; slang binds the real one")
    decls.append("vec4 javaShadow2D(sampler2D t, sampler2D s, vec3 uvw) { return vec4(1.0); }")
    decls.append("vec4 javaShadow2D(sampler2D t, sampler2D s, float f, vec3 uvw) { return vec4(1.0); }")
    decls.append("vec4 javaShadow2DProj(sampler2D t, sampler2D s, vec4 uvw) { return vec4(1.0); }")
    decls.append("#define texture2DLod(t, uv, lod) textureLod(t, uv, lod)")
    decls.append("#define texture2D(t, uv) texture(t, uv)")
    decls.append("#define texture2DProj(t, uvw) textureProj(t, uvw)")
    decls.append("float javaTextureProj(sampler2D t, vec4 uvw) { return 1.0; }")
    return "\n".join(decls) + "\n" + body, {
        "varyings": len(outs),
        "uniforms": len(uniforms),
        "samplers": len(samplers),
        "matrices": len(needed),
    }


def check_program(pack: Path, program: str, world: str, workdir: Path) -> int:
    import subprocess

    rc = 0
    for stage in ("vertex", "fragment"):
        src, info = _harness(program, world, pack, stage)

        ext = "vert" if stage == "vertex" else "frag"
        path = workdir / f"{program}.{ext}"
        path.write_text(src, encoding="utf-8")
        r = subprocess.run(["glslangValidator", str(path)], capture_output=True, text=True)
        print(
            f"--- {stage}: varyings={info['varyings']} uniforms={info['uniforms']} "
            f"samplers={info['samplers']} extramat={info['matrices']}"
        )
        if r.returncode != 0:
            rc = 1
            print(r.stdout[-4000:])
            print(r.stderr[-2000:])
        else:
            print("OK")
    return rc


if __name__ == "__main__":
    sys.exit(main())
