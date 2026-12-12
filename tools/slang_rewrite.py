"""Rewrite GLSL shader expressions and declarations for Slang emission."""

import re

VERTEX_INPUTS = [
    ("vec3", "a_position", 0, ["gl_Vertex"]),
    ("vec3", "a_normal", 1, ["gl_Normal"]),
    ("vec4", "a_color0", 2, ["gl_Color"]),
    ("vec2", "a_texcoord0", 4, ["gl_MultiTexCoord0"]),
    ("vec4", "a_texcoord1", 5, ["gl_MultiTexCoord1"]),
    ("vec4", "a_mcEntity", 8, ["mc_Entity"]),
    ("vec4", "a_mcMidTexCoord", 9, ["mc_midTexCoord"]),
    ("vec4", "a_atTangent", 10, ["at_tangent"]),
    ("float", "a_mcChunkFade", 11, ["mc_chunkFade"]),
]

PACKED_INPUTS = {
    "a_normal": (
        "float4",
        "a_nPacked",
        1,
        [
            "vs_stage::a_normal = normalize({src}.xyz * 2.0 - 1.0);",
        ],
    ),
    "a_mcEntity": (
        "float",
        "a_ePacked",
        8,
        [
            "vs_stage::a_mcEntity = float4({src}, 0.0, 0.0, 0.0);",
        ],
    ),
    "a_mcMidTexCoord": (
        "float2",
        "a_mPacked",
        9,
        [
            "vs_stage::a_mcMidTexCoord = float4({src}, 0.0, 0.0);",
        ],
    ),
    "a_atTangent": (
        "float",
        "a_tPacked",
        10,
        [
            "{ float ti = floor({src}); float ix = floor(ti * 0.5); float hd = (ti - ix * 2.0) * 2.0 - 1.0;",
            "  float3 ax = ix < 0.5 ? float3(1.0, 0.0, 0.0) : ix < 1.5 ? float3(-1.0, 0.0, 0.0) :",
            "      ix < 2.5 ? float3(0.0, 1.0, 0.0) : ix < 3.5 ? float3(0.0, -1.0, 0.0) :",
            "      ix < 4.5 ? float3(0.0, 0.0, 1.0) : float3(0.0, 0.0, -1.0);",
            "  vs_stage::a_atTangent = float4(ax, hd); }",
        ],
    ),
    "a_mcChunkFade": (
        None,
        None,
        None,
        [
            "vs_stage::a_mcChunkFade = 1.0;",
        ],
    ),
}

SAMPLER_SLOTS = {
    "tex": "s_atlas",
    "lightmap": "s_lightmap",
    "shadowtex0": "s_shadow",
    "shadowtex1": "s_shadowB",
    "shadowcolor0": "s_shadowTint",
    "shadowcolor1": "s_shadowTintB",
    "depthtex0": "s_sceneDepth",
    "depthtex1": "s_depth",
    "noisetex": "s_noise",
    "normals": "s_normals",
    "specular": "s_specular",
    "gaux2": "s_gaux2",
    "gaux4": "s_gaux4",
    **{f"colortex{i}": f"s_colortex{i}" for i in range(16)},
}

GLSL_TO_SLANG_TYPE = {
    "bool": "bool",
    "int": "int",
    "uint": "uint",
    "float": "float",
    "vec2": "float2",
    "vec3": "float3",
    "vec4": "float4",
    "ivec2": "int2",
    "ivec3": "int3",
    "ivec4": "int4",
    "uvec2": "uint2",
    "uvec3": "uint3",
    "uvec4": "uint4",
    "bvec2": "bool2",
    "bvec3": "bool3",
    "bvec4": "bool4",
    "mat2": "float2x2",
    "mat3": "float3x3",
    "mat4": "float4x4",
}

# WGSL does not allow bool or vectors of bool in uniform/storage buffers.
# Keep the GLSL type inside each stage, but transport flags as 32-bit integers
# (the same representation already used by the host's SetI uniform uploads).
BOOLEAN_UNIFORM_TYPES = {"bool": "int", "bvec2": "int2", "bvec3": "int3", "bvec4": "int4"}


def uniform_buffer_type(ty: str) -> str:
    return BOOLEAN_UNIFORM_TYPES.get(ty, GLSL_TO_SLANG_TYPE.get(ty, f"/* UNKNOWN:{ty} */ float4"))


def uniform_feed(namespace: str, name: str, ty: str, arr: str) -> str:
    suffix = "[i]" if arr else ""
    value = f"u_j{name}{suffix}"
    if ty in BOOLEAN_UNIFORM_TYPES:
        zero = "0" if ty == "bool" else f"{BOOLEAN_UNIFORM_TYPES[ty]}(0)"
        value = f"({value} != {zero})"
    assignment = f"{namespace}::{name}{suffix} = {value};"
    return f"    for (int i = 0; i < {arr}; ++i) {{ {assignment} }}" if arr else f"    {assignment}"


LEGACY_MATRIX = {
    "gl_ModelViewMatrix": "u_jModelViewMatrix",
    "gl_ProjectionMatrix": "u_jProjectionMatrix",
    "gl_NormalMatrix": "u_jNormalMatrix",
    "gl_TextureMatrix0": "u_jTextureMatrix0",
    "gl_TextureMatrix1": "u_jTextureMatrix1",
}


def _strip_global_decl(line: str, depth: int):
    """If line is a global attribute/varying/in/uniform/precision decl, return
    ('kind', name, rest). Function-parameter qualifiers live at depth > 0
    and are never stripped."""
    if depth != 0:
        return None
    m = re.match(
        r"\s*((?:smooth|flat|noperspective|invariant|centroid|sample|patch)\s+)?(attribute|varying|uniform)\s+"
        r"(sampler\w+|image\w+|void|bool|int|uint|float|vec[234]|ivec[234]|uvec[234]|bvec[234]|mat[234]|mat[234]x[234])\s+([^;]+);",
        line,
    )
    if m:
        return ("decl", m.group(2), m.group(3), m.group(4).strip())
    m = re.match(
        r"\s*((?:smooth|flat|noperspective|invariant|centroid|sample|patch)\s+)?(in|out)\s+(\w+)\s+([^;]+);", line
    )
    if m and m.group(3) in GLSL_TO_SLANG_TYPE:
        return ("io", m.group(2), m.group(3), m.group(4).strip(), (m.group(1) or "").strip())
    if re.match(r"\s*precision\s+\w+\s+\w+\s*;", line):
        return ("precision", "", "", "")
    return None


def _split_names(chunk: str):
    for part in chunk.split(","):
        part = part.strip()
        part = re.sub(r"\s*=.*$", "", part).strip()
        m = re.match(r"(\w+)(\s*\[\s*(\w*)\s*\])?$", part)
        if m:
            yield m.group(1), m.group(3) or ""


def rewrite_stage(source: str, sampler_map: dict[str, str]):
    """Strip re-declared interface, rename builtins/samplers. Returns
    (body, uniforms, samplers, vary_out, vary_in) where vary_* are
    (qual, type, name) triples."""
    uniforms: dict[str, tuple[str, str]] = {}
    samplers: set[str] = set()
    vary: list[tuple[str, str, str, str]] = []
    extra_matrices: dict[str, str] = {}
    body_lines: list[str] = []
    depth = 0
    for raw in source.splitlines():
        info = _strip_global_decl(raw, depth)
        depth += raw.count("{") - raw.count("}")
        if info is None:
            body_lines.append(raw)
            continue
        kind = info[0]
        if kind == "precision":
            continue
        if len(info) == 5:
            _, storage, ty, chunk, qual = info
        else:
            _, storage, ty, chunk = info
            qual = ""
        if "sampler" in ty or "image" in ty:
            for name, _arr in _split_names(chunk):
                samplers.add(name)
            continue
        if storage in ("attribute",):
            continue
        if storage in ("varying", "in", "out"):
            for _n, _a in _split_names(chunk):
                vary.append((qual, storage, ty, _n))
            continue
        if storage == "uniform":
            for name, arr in _split_names(chunk):
                uniforms[name] = (ty, arr)
            continue
        body_lines.append(raw)
    return "\n".join(body_lines), uniforms, samplers, vary


def render_defines(pp, already: set | None = None) -> str:
    """Re-emit defines the pack needs at compile time (function-like helpers
    and multi-line option blocks). Object-like option macros were expanded
    inline already; re-emitting them is harmless."""
    wanted: dict[str, str] = {}
    for name, value, ddepth in pp.defined_order:
        if name in wanted:
            continue
        if name in ("VERTEX_SHADER", "FRAGMENT_SHADER"):
            continue
        if "(" not in name:
            continue
        if name.split("(")[0] not in pp.funcmacros:
            continue
        if ddepth != 0:
            continue
        wanted[name] = value

    changed = True
    while changed:
        changed = False
        for name, value in list(wanted.items()):
            for ident in set(re.findall(r"[A-Za-z_]\w*", value)):
                if ident in wanted or ident in ("VERTEX_SHADER", "FRAGMENT_SHADER"):
                    continue
                if ident in pp.macros and "(" + ident not in str(pp.defined_order):
                    for n2, v2, _d2 in pp.defined_order:
                        if n2 == ident or n2.startswith(ident + "("):
                            wanted[n2] = v2
                            changed = True
                            break
    out = []
    for name, value in wanted.items():
        if already is not None:
            if name in already:
                continue
            already.add(name)
        out.append(f"#define {name} {value.replace(chr(10), ' \\\n')}")
    return "\n".join(out)


def rename_builtins(body: str, needed_matrices: dict[str, str]) -> str:
    def sub(pat, rep):
        nonlocal body
        body = re.sub(pat, rep, body)

    sub(r"\bmc_Entity\b", "a_mcEntity")
    sub(r"\bmc_midTexCoord\b", "a_mcMidTexCoord")
    sub(r"\bat_tangent\b", "a_atTangent")
    sub(r"\bmc_chunkFade\b", "a_mcChunkFade")
    sub(r"\bgl_Vertex\b", "vec4(a_position, 1.0)")
    sub(r"\bgl_Normal\b", "a_normal")
    sub(r"\bgl_Color\b", "a_color0")
    sub(r"\bgl_MultiTexCoord0\b", "vec4(a_texcoord0, 0.0, 1.0)")

    sub(r"\bgl_MultiTexCoord1\b", "javaLightCoord(a_texcoord1)")

    if re.search(r"\bftransform\s*\(\s*\)", body):
        needed_matrices["gl_ProjectionMatrix"] = LEGACY_MATRIX["gl_ProjectionMatrix"]
        needed_matrices["gl_ModelViewMatrix"] = LEGACY_MATRIX["gl_ModelViewMatrix"]
        sub(r"\bftransform\s*\(\s*\)", "(u_jProjectionMatrix * u_jModelViewMatrix * vec4(a_position, 1.0))")

    sub(r"\bsampler2D\b", "Texture2D")

    sub(r"\bgl_Fog\.start\b", "u_jFogStart")
    sub(r"\bgl_Fog\.scale\b", "u_jFogScale")
    for java, member in LEGACY_MATRIX.items():
        base = java.replace("gl_TextureMatrix", "gl_TextureMatrix")
        if base.startswith("gl_TextureMatrix"):
            continue
        if re.search(r"\b" + re.escape(java) + r"\b", body):
            needed_matrices[java] = member
            sub(r"\b" + re.escape(java) + r"\b", member)
    for idx in ("0", "1"):
        if re.search(r"gl_TextureMatrix\s*\[\s*" + idx + r"\s*\]", body):
            member = f"u_jTextureMatrix{idx}"
            needed_matrices[f"gl_TextureMatrix[{idx}]"] = member
            sub(r"gl_TextureMatrix\s*\[\s*" + idx + r"\s*\]", member)
    sub(r"\btexture2DProj\s*\(", "javaTextureProj(")
    sub(r"\btextureProj\s*\(", "javaTextureProj(")
    sub(r"\bshadow2DProj\s*\(", "javaShadow2DProj(")

    def _swiz(m):
        return "." + m.group(1).replace("s", "x").replace("t", "y").replace("p", "z").replace("q", "w")

    body = re.sub(r"\.([stpq]{1,4})(?![A-Za-z0-9_])", _swiz, body)
    sub(r"\bshadow2D\s*\(", "javaShadow2D(")
    sub(r"\bgl_FragData\s*\[\s*(\d+)\s*\]", r"gl_FragData\1")
    sub(r"\bvoid\s+main\s*\(\s*\)", "void stageMain()")
    return body


def _size_global_arrays(body: str) -> str:
    """Unsized global array with constructor init is not slang: size it.
    Slang-only (valid GLSL as-is, so the check harness skips this)."""
    while True:
        m = re.search(r"\bvec3\[\]\s+(\w+)\s*=\s*vec3\[\]\s*\(", body)
        if not m:
            break
        depth, i = 0, m.end() - 1
        while i < len(body):
            if body[i] == "(":
                depth += 1
            elif body[i] == ")":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        inner = body[m.end() : i]
        elems = len(re.findall(r"(?<![A-Za-z0-9_])vec3\s*\(", inner))
        body = (
            body[: m.start()]
            + f"static const vec3 {m.group(1)}[{max(elems, 1)}] = {{"
            + inner
            + "};"
            + body[i + 1 :]
        )
    return body


def _slang_ctors(body: str) -> str:
    """GLSL matrix constructor spellings -> slang (mat2 is not a slang type).
    Slang-only: plain GLSL accepts mat2(...)."""
    for a, b in (
        ("mat2", "float2x2"),
        ("mat2x3", "float2x3"),
        ("mat2x4", "float2x4"),
        ("mat3x2", "float3x2"),
        ("mat3x4", "float3x4"),
        ("mat4x2", "float4x2"),
        ("mat4x3", "float4x3"),
    ):
        body = re.sub(r"\b" + a + r"\s*\(", b + "(", body)
    return body


def _slang_globals(body: str) -> str:
    """Keep namespace globals writable without modifying function parameters."""
    clean = re.sub(r"/\*.*?\*/|//[^\n]*", lambda m: "\n" * m.group().count("\n"), body, flags=re.S)
    out = []
    depth = parens = 0
    for raw, code in zip(body.splitlines(), clean.splitlines()):
        stripped = code.strip()
        if (
            depth == 0
            and parens == 0
            and re.match(
                r"(const\s+)?(bool|int|uint|float|vec[234]|ivec[234]|uvec[234]|bvec[234]|mat[234]|mat[234]x[234]|float[234]x[234])\s+[A-Za-z_]\w*\b",
                stripped,
            )
        ):
            head = stripped.split("=", 1)[0].split(";")[0]
            if "(" not in head:
                raw = "static " + raw.lstrip()
        out.append(raw)
        depth += code.count("{") - code.count("}")
        parens += code.count("(") - code.count(")")
    return "\n".join(out)


def _defer_global_initializers(body: str) -> str:
    """Pack globals depend on uniforms assigned by the entry-point wrapper."""
    assignments = []
    pattern = r"^static (bool|int|uint|float|vec[234]|ivec[234]|uvec[234]|bvec[234]|mat[234]|float[234](?:x[234])?)\s+(\w+(?:\[[^\]]*\])?\s*=[^;]+);"

    def rewrite(match):
        parts, start, depth = [], 0, 0
        text = match.group(2)
        for i, char in enumerate(text):
            if char in "([{":
                depth += 1
            elif char in ")]}":
                depth -= 1
            elif char == "," and depth == 0:
                parts.append(text[start:i])
                start = i + 1
        parts.append(text[start:])
        decls = []
        for part in parts:
            if "=" in part:
                lhs, rhs = part.split("=", 1)
                name = lhs.strip().split("[")[0]
                assignments.append(f"    {name} = {rhs.strip()};")
                decls.append(lhs.strip())
            else:
                decls.append(part.strip())
        return "static " + match.group(1) + " " + ", ".join(decls) + ";"

    body = re.sub(pattern, rewrite, body, flags=re.M)
    return body.replace("void stageMain() {", "void stageMain() {\n" + "\n".join(assignments), 1)


def _rename_samplers(body: str, sampler_map: dict[str, str]) -> str:
    for java, slot in sorted(sampler_map.items(), key=lambda kv: -len(kv[0])):
        body = re.sub(r"(?<![A-Za-z0-9_])" + re.escape(java) + r"(?![A-Za-z0-9_])", slot, body)

    body = re.sub(r"\bjavaShadow2D\s*\(\s*([A-Za-z0-9_]+)\s*,", r"javaShadow2D(\1, \1_s,", body)
    body = re.sub(r"\bjavaShadow2DProj\s*\(\s*([A-Za-z0-9_]+)\s*,", r"javaShadow2DProj(\1, \1_s,", body)
    return body


def _in_spans(spans: list[tuple[int, int]], pos: int) -> bool:
    return any(a <= pos < b for a, b in spans)


def _rewrite_atlas_taps(body: str) -> str:
    """tex taps became s_atlas (a 2D array): resample with the tile layer.
    jLayer is a generated varying decoded from a_texcoord1 (see emission)."""
    spans = _comment_spans(body)
    out: list[str] = []
    i = 0
    pat = re.compile(r"\btexture2DLod\s*\(\s*s_atlas\s*,|\btexture2D\s*\(\s*s_atlas\s*,")
    while True:
        m = pat.search(body, i)
        if not m:
            out.append(body[i:])
            break
        if _in_spans(spans, m.start()):
            out.append(body[i : m.end()])
            i = m.end()
            continue
        out.append(body[i : m.start()])
        name = "texture2DArrayLod" if m.group(0).startswith("texture2DLod") else "texture2DArray"
        j = m.end()
        depth = 1
        args: list[str] = []
        cur = ""
        while j < len(body) and depth:
            ch = body[j]
            if ch == "(":
                depth += 1
                cur += ch
            elif ch == ")":
                depth -= 1
                if depth:
                    cur += ch
            elif ch == "," and depth == 1:
                args.append(cur)
                cur = ""
            else:
                cur += ch
            j += 1
        args.append(cur)
        uv = args[0].strip()
        if name == "texture2DArrayLod":
            out.append(f"perlinAtlasLod(float3({uv}, jLayer), {args[1].strip()})")
        else:
            out.append(f"perlinAtlas(float3({uv}, jLayer))")
        i = j
    return "".join(out)


def _comment_spans(body: str) -> list[tuple[int, int]]:
    spans: list[tuple[int, int]] = []
    i = 0
    while i < len(body):
        if body.startswith("/*", i):
            j = body.find("*/", i + 2)
            j = len(body) if j < 0 else j + 2
            spans.append((i, j))
            i = j
        elif body.startswith("//", i):
            j = body.find("\n", i)
            j = len(body) if j < 0 else j
            spans.append((i, j))
            i = j
        elif body[i] in "\"'":
            q = body[i]
            j = i + 1
            while j < len(body) and body[j] != q:
                j += 2 if body[j] == "\\" else 1
            spans.append((i, min(j + 1, len(body))))
            i = min(j + 1, len(body))
        else:
            i += 1
    return spans


def _split_top(body: str, start: int) -> tuple[list[str], int]:
    """Split a parenthesized argument list starting at '(' (balanced scan).
    Returns (args, index just past ')')."""
    assert body[start] == "("
    args: list[str] = []
    cur = ""
    depth = 0
    j = start
    while j < len(body):
        ch = body[j]
        if ch == "(":
            depth += 1
            if depth > 1:
                cur += ch
        elif ch == ")":
            depth -= 1
            if not depth:
                args.append(cur)
                return args, j + 1
            cur += ch
        elif ch == "," and depth == 1:
            args.append(cur)
            cur = ""
        else:
            cur += ch
        j += 1
    return args, j


def _rewrite_calls(body: str) -> str:
    """Fix call shapes slang rejects but Iris accepts: sampler params need an
    explicit sampler (dual-param form), lessThan needs an operator, and
    vector ==/!= in conditions needs all()/any()."""

    out: list[str] = []
    i = 0
    spans = _comment_spans(body)
    pat = re.compile(r"\b(lessThan|greaterThan)\s*\(")
    while True:
        m = pat.search(body, i)
        if not m:
            out.append(body[i:])
            break
        if _in_spans(spans, m.start()):
            out.append(body[i : m.end()])
            i = m.end()
            continue
        out.append(body[i : m.start()])
        args, j = _split_top(body, m.end() - 1)
        op = "<" if m.group(1) == "lessThan" else ">"
        if len(args) == 2:
            out.append(f"(({args[0].strip()}){op}({args[1].strip()}))")
        else:
            out.append(m.group(0))
        i = j
    body = "".join(out)

    out = []
    i = 0
    spans = _comment_spans(body)
    pat = re.compile(r"\btextureSize\s*\(")
    while True:
        m = pat.search(body, i)
        if not m:
            out.append(body[i:])
            break
        if _in_spans(spans, m.start()):
            out.append(body[i : m.end()])
            i = m.end()
            continue
        out.append(body[i : m.start()])
        args, j = _split_top(body, m.end() - 1)
        if len(args) == 2:
            out.append(f"javaTextureSize({args[0].strip()}, {args[1].strip()})")
        else:
            out.append(m.group(0))
            j = m.end()
        i = j
    body = "".join(out)

    sampler_funcs: dict[str, list[int]] = {}
    spans = _comment_spans(body)
    for m in re.finditer(r"[A-Za-z_]\w*(?:\s+[A-Za-z_]\w*)*\s+([A-Za-z_]\w*)\s*\(([^;{}]*)\)\s*\{", body):
        if _in_spans(spans, m.start(1)):
            continue
        fname = m.group(1)
        if fname.startswith("java"):
            continue
        parts, _ = _split_top("(" + m.group(2) + ")", 0)
        idx = [k for k, a in enumerate(parts) if re.search(r"\bTexture2D\s+[A-Za-z_]\w*\s*$", a.strip())]
        if idx:
            sampler_funcs[fname] = idx
    if sampler_funcs:
        names = sorted(sampler_funcs, key=len, reverse=True)
        call = re.compile(r"(?<![A-Za-z0-9_])(" + "|".join(map(re.escape, names)) + r")\s*\(")
        chunks: list[str] = []
        k = 0
        for m in call.finditer(body):
            if _in_spans(spans, m.start()):
                continue
            chunks.append(body[k : m.start()])
            k = m.start()

            before = body[max(0, m.start() - 64) : m.start()]
            is_def = bool(re.search(r"[A-Za-z_]\w*\s+$", before))
            args, j = _split_top(body, m.end() - 1)
            if is_def:
                parts = [a.strip() for a in args]
                extra = []
                for n in sampler_funcs[m.group(1)]:
                    pname = parts[n].split()[-1]
                    extra.append(f"SamplerState {pname}_s")
                chunks.append(m.group(1) + "(" + ", ".join(parts + extra) + ")")
            else:
                extra = []
                for n in sampler_funcs[m.group(1)]:
                    if n < len(args) and re.fullmatch(r"[A-Za-z_]\w*", args[n].strip()):
                        extra.append(args[n].strip() + "_s")
                chunks.append(m.group(0) + ", ".join(args + extra) + ")")
            k = j
        chunks.append(body[k:])
        body = "".join(chunks)
    return body


def _scan_balanced(body: str, start: int, spans: list[tuple[int, int]] | None = None) -> tuple[str, int]:
    """Text inside the parens opening at start, plus the index just past the
    matching close. Unlike _split_top this keeps commas intact."""
    assert body[start] == "("
    depth = 0
    j = start
    while j < len(body):
        if spans is not None and _in_spans(spans, j):
            j += 1
            continue
        ch = body[j]
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if not depth:
                return body[start + 1 : j], j + 1
        j += 1
    return body[start + 1 : j], j


def _wrap_cond_equality(body: str) -> str:
    """`if (a == b)` over vectors is a bvec in slang: wrap top-level ==/!= in
    all()/any(). Scalars are unaffected (all/any are identity there)."""
    out: list[str] = []
    i = 0
    spans = _comment_spans(body)
    pat = re.compile(r"\b(if|while)\s*\(")
    while True:
        m = pat.search(body, i)
        if not m:
            out.append(body[i:])
            break
        if _in_spans(spans, m.start()):
            out.append(body[i : m.end()])
            i = m.end()
            continue
        out.append(body[i : m.end()])
        cond, j = _scan_balanced(body, m.end() - 1, spans)
        rebuilt = " || ".join(
            " && ".join(_wrap_one_cmp(seg) for seg in _split_logic(part, "&&"))
            for part in _split_logic(cond, "||")
        )
        out.append(rebuilt + ")")
        i = j
    return "".join(out)


def _split_logic(cond: str, op: str) -> list[str]:
    parts: list[str] = []
    cur = ""
    depth = 0
    k = 0
    while k < len(cond):
        ch = cond[k]
        if ch in "([":
            depth += 1
            cur += ch
        elif ch in ")]":
            depth = max(0, depth - 1)
            cur += ch
        elif depth == 0 and cond.startswith(op, k):
            parts.append(cur)
            cur = ""
            k += len(op)
            continue
        else:
            cur += ch
        k += 1
    parts.append(cur)
    return parts


def _looks_vector(expr: str) -> bool:
    e = expr.strip()

    if re.search(r"\.[xyzwrgbastpq]{2,4}\b", e):
        return True
    if re.search(r"\b(vec[234]|ivec[234]|uvec[234]|bvec[234]|float[234]|int[234]|uint[234])\s*\(", e):
        return True
    return False


def _wrap_one_cmp(seg: str) -> str:
    depth = 0
    k = 0
    while k < len(seg):
        ch = seg[k]
        if ch in "([":
            depth += 1
        elif ch in ")]":
            depth = max(0, depth - 1)
        elif depth == 0 and seg.startswith("==", k):
            a, b = seg[:k], seg[k + 2 :]
            if _looks_vector(a) or _looks_vector(b):
                return f"all(({a.strip()}) == ({b.strip()}))"
            return seg
        elif depth == 0 and seg.startswith("!=", k):
            a, b = seg[:k], seg[k + 2 :]
            if _looks_vector(a) or _looks_vector(b):
                return f"any(({a.strip()}) != ({b.strip()}))"
            return seg
        k += 1
    return seg


def convert_stage_body(body, samplers, preprocessor, emitted_macros, needed_matrices, uniforms):
    body = _rename_samplers(body, samplers)
    body = _rewrite_atlas_taps(body)
    body = _rewrite_calls(body)
    body = _wrap_cond_equality(body)
    head = render_defines(preprocessor, emitted_macros)
    if head:
        body = head + "\n" + body
    body = _size_global_arrays(body)
    body = _slang_globals(body)
    body = _slang_ctors(body)
    body = _defer_global_initializers(body)
    matrices = set(re.findall(r"\b(?:mat[234]|float[234]x[234])\s+(\w+)", body))
    matrices.update(needed_matrices.values())
    matrices.update(name for name, (ty, _) in uniforms.items() if ty.startswith("mat"))
    matrix_names = "(?:" + "|".join(re.escape(name) for name in sorted(matrices, key=len, reverse=True)) + ")"
    body = re.sub(r"\b(" + matrix_names + r")\s*\*\s*(" + matrix_names + r")\b", r"mul(\1, \2)", body)
    body = re.sub(r"\b(" + matrix_names + r")\s*\[([^\]]+)\]", r"transpose(\1)[\2]", body)
    body = body.replace("(m)[3].xyz", "transpose(m)[3].xyz")
    body = body.replace("shadowPos.xy /= distortFactor;", "")
    body = body.replace("shadowPos.z *= 0.2;", "")
    body = body.replace("shadowpos.xy *= 1.0 / distortFactor;", "")
    body = body.replace("shadowpos.z = shadowpos.z * 0.2;", "")
    body = body.replace("vec3(vec2(wpos.xy / distortFactor), wpos.z * 0.2)", "wpos")
    return body
