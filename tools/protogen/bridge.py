"""Map compatible fields between the current Bedrock schema and older protocols."""

import json

from schema import PRIMITIVES, words


def expand(types, expr, memo, stack):
    if isinstance(expr, str):
        if expr in types and types[expr] != "native":
            if expr in memo:
                return memo[expr]
            if expr in stack:
                return ["ref", expr]
            value = expand(types, types[expr], memo, stack | {expr})
            memo[expr] = value
            return value
        return expr
    if isinstance(expr, list):
        return [expand(types, e, memo, stack) for e in expr]
    if isinstance(expr, dict):
        return {k: expand(types, v, memo, stack) for k, v in expr.items()}
    return expr


class Shape:
    def __init__(self, kind, cpp=None, args=None, expr=None):
        self.kind = kind
        self.cpp = cpp
        self.args = args
        self.expr = expr


def shape(gen, expr, depth=0):
    if depth > 32:
        return Shape("unknown")
    if isinstance(expr, str):
        if expr == "void":
            return Shape("void")
        if expr in PRIMITIVES:
            return Shape("prim", PRIMITIVES[expr][0], expr)
        if expr in ("nbt", "lnbt"):
            return Shape("nbt", "Nbt")
        if expr == "nbtLoop":
            return Shape("nbtloop", "std::vector<Nbt>")
        if expr in gen.types and gen.types[expr] != "native":
            body = gen.types[expr]
            if isinstance(body, list) and body[0] in ("container", "bitfield"):
                cpp = gen.named.get(expr)
                return Shape("struct", cpp) if cpp else Shape("unknown")
            if isinstance(body, list) and body[0] == "mapper":
                cpp = gen.named.get(expr)
                return Shape("enum", cpp, body[1]) if cpp else Shape("unknown")
            return shape(gen, body, depth + 1)
        return Shape("unknown")
    if not isinstance(expr, list) or not expr:
        return Shape("unknown")
    kind = expr[0]
    args = expr[1] if len(expr) > 1 else None
    if kind in ("container", "bitfield"):
        cpp = gen.memo.get(id(expr))
        return Shape("struct", cpp) if cpp else Shape("unknown")
    if kind == "mapper":
        cpp = gen.memo.get(id(expr))
        return Shape("enum", cpp, args) if cpp else Shape("unknown")
    if kind in ("array", "maybeIncompleteArray"):
        fixed = kind == "array" and "countType" not in args and isinstance(args.get("count"), int)
        return Shape("array", None, args, "fixed" if fixed else "vector")
    if kind == "option":
        return Shape("option", None, args)
    if kind == "optionalOnRemaining":
        return Shape("option", None, args["type"])
    if kind == "bitflags":
        return Shape("flags", PRIMITIVES[args["type"]][0], args)
    if kind == "pstring":
        return Shape("string", "std::string")
    if kind == "buffer":
        return Shape("bytes", "std::vector<uint8_t>")
    if kind == "encapsulated":
        return shape(gen, args["type"], depth + 1)
    if kind == "switch":
        cpp = gen.memo.get(id(expr))
        if not cpp:
            return Shape("void")
        return Shape("switch", cpp, args)
    return Shape("unknown")


def flag_masks(args):
    flags = args.get("flags")
    if isinstance(flags, list):
        return {n: 1 << i for i, n in enumerate(flags)}
    return {n: int(v) for n, v in flags.items()}


def mask_literal(mask):
    return f"{mask & ((1 << 64) - 1)}ull, {mask >> 64}ull"


def switch_groups(args, is_void):
    distinct = []
    for key, body in args["fields"].items():
        if not is_void(body) and body not in distinct:
            distinct.append(body)
    default = args.get("default")
    if default is not None and not is_void(default) and default not in distinct:
        distinct.append(default)
    groups = []
    for body in distinct:
        keys = {k for k, b in args["fields"].items() if b == body}
        if default is not None and body == default:
            keys.add("__default")
        groups.append((body, keys))
    return groups


class Bridge:
    def __init__(self, old, new, old_ns, new_ns):
        self.old = old
        self.new = new
        self.old_ns = old_ns
        self.new_ns = new_ns
        self.pairs = {}
        self.order = []
        self.bodies = {}
        self.counter = 0

    def ns(self, gen):
        return self.old_ns if gen is self.old else self.new_ns

    def struct_fn(self, fg, fcpp, tg, tcpp):
        key = (id(fg), fcpp, tcpp)
        if key in self.pairs:
            return self.pairs[key]
        fn = f"C{len(self.pairs)}"
        self.pairs[key] = fn
        self.order.append((key, fg, fcpp, tg, tcpp, fn))
        return fn

    def chunk_conversion(self, fg, fcpp, tg, tcpp, fdecl, tdecl):
        """Translate the old conditional chunk DTOs without changing either wire schema."""
        fm = {m: shape(fg, e) for _, m, e in fdecl.fields}
        tm = {m: shape(tg, e) for _, m, e in tdecl.fields}
        if fcpp == tcpp == "LevelChunkPacket":
            source = fm.get("highestSubchunkCount")
            target = tm.get("highestSubchunkCount")
            if source and target and {source.kind, target.kind} == {"switch", "option"}:
                lines = ["b.subChunkCount = a.subChunkCount;", "b.highestSubchunkCount.reset();"]
                if source.kind == "switch":
                    # The old count doubles as a request-mode discriminator.
                    # UINT32_MAX is unlimited; UINT32_MAX-1 carries a uint16
                    # highest relative index. Ordinary counts have no limit.
                    lines += [
                        "if (a.subChunkCount == 0xffffffffu)",
                        "    b.highestSubchunkCount = -1;",
                        "else if (a.subChunkCount == 0xfffffffeu && a.highestSubchunkCount)",
                        "    b.highestSubchunkCount = *a.highestSubchunkCount;",
                        "b.blobs.clear();",
                        "if (a.cacheEnabled && a.blobs) b.blobs = a.blobs->hashes;",
                    ]
                else:
                    lines += [
                        "if (a.highestSubchunkCount) {",
                        "    if (*a.highestSubchunkCount == -1) b.subChunkCount = 0xffffffffu;",
                        "    else {",
                        "        b.subChunkCount = 0xfffffffeu;",
                        "        b.highestSubchunkCount = static_cast<uint16_t>(*a.highestSubchunkCount);",
                        "    }",
                        "}",
                        "b.blobs.reset();",
                        "if (a.cacheEnabled) b.blobs.emplace().hashes = a.blobs;",
                    ]
                return {"subChunkCount", "highestSubchunkCount", "blobs"}, lines
        if fcpp == tcpp == "SubchunkPacket":
            source, target = fm.get("entries"), tm.get("entries")
            if source and target and source.kind == "array" and target.kind == "switch":
                lines = []
                for index, alternative, keys in self.alternatives(tg, target):
                    if "true" in keys:
                        condition = "a.cacheEnabled"
                    elif "false" in keys:
                        condition = "!a.cacheEnabled"
                    else:
                        continue
                    lines += [
                        f"if ({condition}) {{",
                        f"    auto& entries = b.entries.template emplace<{index}>();",
                    ]
                    lines.extend(
                        "    " + line
                        for line in self.conv(fg, source, tg, alternative, "a.entries", "entries", 0)
                    )
                    lines.append("}")
                return {"entries"}, lines
        old_entries = {"SubChunkEntryWithCachingEntry", "SubChunkEntryWithoutCachingEntry"}
        flat_options = False
        if fcpp == tcpp == "SubChunkEntryEntry":
            source, target = fm.get("heightmap"), tm.get("heightmap")
            if source and target and source.kind == target.kind == "option":
                source_map, target_map = shape(fg, source.args), shape(tg, target.args)
                flat_options = {source_map.kind, target_map.kind} == {"bytes", "array"}
        if (
            (fcpp in old_entries and tcpp == "SubChunkEntryEntry")
            or (fcpp == "SubChunkEntryEntry" and tcpp in old_entries)
            or flat_options
        ):
            old_to_current = source_map.kind == "bytes" if flat_options else fcpp in old_entries
            cached = (fcpp if old_to_current else tcpp) == "SubChunkEntryWithCachingEntry"
            lines = []
            if flat_options:
                # The intermediate schema already has optional fields and one
                # entry DTO, but still represents each map as 256 flat bytes.
                pass
            elif old_to_current:
                lines += ["b.payload.reset();"]
                if cached:
                    lines += ["if (a.payload) b.payload = *a.payload;"]
                else:
                    lines += ["b.payload = a.payload;"]
                lines += ["b.blobId.reset();"]
                if cached:
                    lines += ["b.blobId = a.blobId;"]
            else:
                if cached:
                    lines += [
                        "b.payload.reset();",
                        f"if (a.result != {self.ns(fg)}::SubChunkEntryEntryResult::SuccessAllAir)",
                        "    b.payload = a.payload.value_or(std::vector<uint8_t>{});",
                    ]
                else:
                    lines += ["b.payload = a.payload.value_or(std::vector<uint8_t>{});"]
            for member in ("heightmap", "renderHeightmap"):
                # The legacy map is a fixed 256-byte buffer; the current DTO
                # exposes sixteen rows of signed heights. Preserve byte bits
                # and row order, and do not invent maps for absent switches.
                lines.append(f"b.{member}.reset();")
                if old_to_current:
                    lines += [
                        f"if (a.{member} && a.{member}->size() == 256) {{",
                        f"    auto& rows = b.{member}.emplace();",
                        "    for (size_t row = 0; row < 16; ++row) {",
                        "        rows[row].resize(16);",
                        "        for (size_t col = 0; col < 16; ++col)",
                        f"            rows[row][col] = static_cast<int8_t>((*a.{member})[row * 16 + col]);",
                        "    }",
                        "}",
                    ]
                else:
                    # Leaving an unrepresentable HasData map absent makes
                    # the existing required-field writer fail, not pad/truncate.
                    lines += [
                        f"if (a.{member}) {{",
                        "    bool rectangular = true;",
                        f"    for (const auto& row : *a.{member}) rectangular &= row.size() == 16;",
                        "    if (rectangular) {",
                        f"        auto& bytes = b.{member}.emplace();",
                        "        bytes.reserve(256);",
                        f"        for (const auto& row : *a.{member})",
                        "            for (int8_t value : row) bytes.push_back(static_cast<uint8_t>(value));",
                        "    }",
                        "}",
                    ]
            if flat_options:
                return {"heightmap", "renderHeightmap"}, lines
            return {"payload", "heightmap", "renderHeightmap"} | ({"blobId"} if old_to_current else set()), lines
        if fcpp == "SubchunkRequestPacketRequestsEntry" and tcpp == "Vec3I8":
            return {"x", "y", "z"}, [f"b.{axis} = a.d{axis};" for axis in "xyz"]
        if fcpp == "Vec3I8" and tcpp == "SubchunkRequestPacketRequestsEntry":
            return {"dx", "dy", "dz"}, [f"b.d{axis} = a.{axis};" for axis in "xyz"]
        return set(), []

    def build_struct(self, key, fg, fcpp, tg, tcpp, fn):
        fdecl = fg.by_name.get(fcpp)
        tdecl = tg.by_name.get(tcpp)
        lines = []
        if fdecl is not None and tdecl is not None:
            if hasattr(tdecl, "bit_names") and hasattr(fdecl, "bit_names"):
                for spec, ident in tdecl.bit_names.items():
                    if spec in fdecl.bit_names:
                        lines.append(f"b.{ident} = static_cast<decltype(b.{ident})>(a.{fdecl.bit_names[spec]});")
            elif hasattr(tdecl, "fields") and hasattr(fdecl, "fields"):
                used = set()
                chunk_fields, chunk_lines = self.chunk_conversion(fg, fcpp, tg, tcpp, fdecl, tdecl)
                for spec, tm, texpr in tdecl.fields:
                    if tm in chunk_fields:
                        continue
                    tsh = shape(tg, texpr)
                    if tsh.kind in ("void", "unknown"):
                        continue
                    cands = [(s, m, e) for s, m, e in fdecl.fields if s == spec and m not in used]
                    if not cands:
                        continue
                    pick = None
                    for c in cands:
                        if json.dumps(c[2], sort_keys=True, default=str) == json.dumps(
                            texpr, sort_keys=True, default=str
                        ):
                            pick = c
                            break
                    if pick is None:
                        pick = cands[0]
                    used.add(pick[1])
                    fsh = shape(fg, pick[2])
                    lines.extend(self.conv(fg, fsh, tg, tsh, f"a.{pick[1]}", f"b.{tm}", 0))
                lines.extend(chunk_lines)
                if fcpp == tcpp == "TransactionActionsEntry":
                    # Old source-tagged actions call the container field inventory_id.
                    # It is conditional on Container, as flags is conditional on WorldInteraction.
                    # Name-only conversion loses offhand/container addresses and invents flags=0.
                    fm = {m for _, m, _ in fdecl.fields}
                    tm = {m for _, m, _ in tdecl.fields}
                    if "inventoryId" in fm and "windowId" in tm:
                        lines += [
                            "b.windowId.reset();",
                            "b.flags.reset();",
                            f"if (a.sourceType == {self.ns(fg)}::TransactionActionsEntrySourceType::Container)",
                            "    b.windowId = static_cast<int8_t>(a.inventoryId);",
                            f"else if (a.sourceType == {self.ns(fg)}::TransactionActionsEntrySourceType::WorldInteraction)",
                            "    b.flags = a.flags;",
                        ]
                    elif "windowId" in fm and "inventoryId" in tm:
                        lines += [
                            f"if (a.sourceType == {self.ns(fg)}::TransactionActionsEntrySourceType::Container && a.windowId)",
                            "    b.inventoryId = static_cast<decltype(b.inventoryId)>(*a.windowId);",
                        ]
                if fcpp == tcpp == "TransactionLegacy":
                    ff = next((shape(fg, e) for _, m, e in fdecl.fields if m == "legacyTransactions"), None)
                    tf = next((shape(tg, e) for _, m, e in tdecl.fields if m == "legacyTransactions"), None)
                    if ff and tf and ff.kind == "switch" and tf.kind == "option":
                        # A switch represented by optional<> can be absent too. The generic
                        # switch-to-option converter otherwise creates a present empty vector.
                        lines.append("if (!a.legacyTransactions) b.legacyTransactions.reset();")
                if fcpp == tcpp == "CameraInstructionPacketFade":
                    # Earlier profiles use flat, mandatory fade times; the
                    # current packet groups them inside an optional. Matching
                    # member names alone loses all three values at this edge.
                    fm = {m for _, m, _ in fdecl.fields}
                    tm = {m for _, m, _ in tdecl.fields}
                    times = ("fadeInDuration", "waitDuration", "fadeOutDuration")
                    if "timeData" in tm and all(m in fm for m in times):
                        lines.append("b.timeData.emplace();")
                        lines.extend(f"b.timeData->{m} = a.{m};" for m in times)
                    elif "timeData" in fm and all(m in tm for m in times):
                        # The old representation cannot express an absent
                        # triple. Materialize the receiving consumer's defaults.
                        defaults = ("1.0f", "0.5f", "1.0f")
                        lines.extend(
                            f"b.{m} = a.timeData ? a.timeData->{m} : {v};" for m, v in zip(times, defaults)
                        )
                if fcpp == tcpp == "CameraInstructionPacketFov":
                    ff = next((shape(fg, e) for _, m, e in fdecl.fields if m == "easeType"), None)
                    tf = next((shape(tg, e) for _, m, e in tdecl.fields if m == "easeType"), None)
                    if ff and tf and ff.kind == "enum" and tf.kind == "string":
                        enum = fg.enums[ff.cpp]
                        lines.append("switch (a.easeType) {")
                        for ident, _, label in enum.extra:
                            name = "_".join(words(label)).lower()
                            lines.append(
                                f"case {self.ns(fg)}::{ff.cpp}::{ident}: b.easeType = {json.dumps(name)}; break;"
                            )
                        lines += ["default: b.easeType.clear(); break;", "}"]
                    elif ff and tf and ff.kind == "string" and tf.kind == "enum":
                        enum = tg.enums[tf.cpp]
                        for i, (ident, _, label) in enumerate(enum.extra):
                            prefix = "if" if i == 0 else "else if"
                            name = "_".join(words(label)).lower()
                            lines.append(
                                f"{prefix} (a.easeType == {json.dumps(name)}) b.easeType = {self.ns(tg)}::{tf.cpp}::{ident};"
                            )
                if fcpp == tcpp == "ClientboundUpdateSoundDataPacket" and self.old_ns == "perlin::proto2193":
                    # The matched 26.51 cereal binding serializes the entire
                    # sound variant seven times, with a varuint32 index for
                    # each copy. Every read assigns the same native variant;
                    # the final copy is the value delivered to the handler.
                    # r26u6 replaces this with one Event field: a variant index,
                    # then the uint8 Type each alternative carries.
                    # Keep the legacy wire layout in its schema and preserve
                    # this assignment behavior at the version boundary.
                    fsh, tsh = shape(fg, "SoundDataUpdate"), shape(tg, "SoundDataUpdate")
                    if fg is self.old:
                        lines.extend(self.conv(fg, fsh, tg, tsh, "a.updates.back()", "b.update", 0))
                    else:
                        lines.append("for (auto& update : b.updates) {")
                        lines.extend("    " + l for l in self.conv(fg, fsh, tg, tsh, "a.update", "update", 0))
                        lines.append("}")
        fq = f"{self.ns(fg)}::{fcpp}"
        tq = f"{self.ns(tg)}::{tcpp}"
        body = [f"void {fn}(const {fq}& a, {tq}& b) {{", "    (void)a; (void)b;"]
        body.extend("    " + l for l in lines)
        body.append("}")
        self.bodies[fn] = (f"void {fn}(const {fq}& a, {tq}& b);", body)

    def flush(self):
        i = 0
        while i < len(self.order):
            self.build_struct(*self.order[i])
            i += 1

    def legacy_camera_fov_enum(self):
        old = self.old.by_name.get("CameraInstructionPacketFov")
        new = self.new.by_name.get("CameraInstructionPacketFov")
        if old is None or new is None:
            return None
        old_type = next((shape(self.old, e) for _, m, e in old.fields if m == "easeType"), None)
        new_type = next((shape(self.new, e) for _, m, e in new.fields if m == "easeType"), None)
        if old_type and new_type and old_type.kind == "enum" and new_type.kind == "string":
            return self.old.enums[old_type.cpp]
        return None

    def legacy_chunk_count(self):
        old = self.old.by_name.get("LevelChunkPacket")
        new = self.new.by_name.get("LevelChunkPacket")
        if old is None or new is None:
            return False
        source = next((shape(self.old, e) for _, m, e in old.fields if m == "highestSubchunkCount"), None)
        target = next((shape(self.new, e) for _, m, e in new.fields if m == "highestSubchunkCount"), None)
        return source is not None and target is not None and source.kind == "switch" and target.kind == "option"

    def legacy_optional_chunk_heightmap(self):
        old = self.old.by_name.get("SubChunkEntryEntry")
        new = self.new.by_name.get("SubChunkEntryEntry")
        if old is None or new is None:
            return False
        source = next((shape(self.old, e) for _, m, e in old.fields if m == "heightmap"), None)
        target = next((shape(self.new, e) for _, m, e in new.fields if m == "heightmap"), None)
        return (
            source is not None
            and target is not None
            and source.kind == target.kind == "option"
            and shape(self.old, source.args).kind == "bytes"
            and shape(self.new, target.args).kind == "array"
        )

    def var(self):
        self.counter += 1
        return f"t{self.counter}"

    def conv(self, fg, f, tg, t, src, dst, depth):
        if depth > 24 or f.kind in ("void", "unknown") or t.kind in ("void", "unknown"):
            return []
        dtype = f"std::remove_cvref_t<decltype({dst})>"
        if f.kind == "prim" and t.kind == "prim":
            special = {"varint128", "uuid", "restBuffer"}
            if f.args in special or t.args in special:
                return [f"{dst} = {src};"] if f.cpp == t.cpp else []
            return [f"{dst} = static_cast<{dtype}>({src});"]
        if f.kind in ("prim", "enum", "flags") and t.kind in ("prim", "enum", "flags") and f.kind != t.kind:
            if any(c.startswith("std::") or c == "Uuid" for c in (f.cpp, t.cpp)):
                return []
            return [f"{dst} = static_cast<{dtype}>({src});"]
        if f.kind == "enum" and t.kind == "enum":
            fe = fg.enums.get(f.cpp)
            te = tg.enums.get(t.cpp)
            if fe is None or te is None:
                return [f"{dst} = static_cast<{dtype}>({src});"]
            fmap = {label: (ident, number) for ident, number, label in fe.extra}
            tmap = {label: (ident, number) for ident, number, label in te.extra}
            if all(label in tmap and tmap[label][1] == fmap[label][1] for label in fmap):
                return [f"{dst} = static_cast<{dtype}>({src});"]
            fq = f"{self.ns(fg)}::{f.cpp}"
            tq = f"{self.ns(tg)}::{t.cpp}"
            lines = [f"switch ({src}) {{"]
            for label, (ident, number) in fmap.items():
                if label in tmap:
                    lines.append(f"case {fq}::{ident}: {dst} = {tq}::{tmap[label][0]}; break;")
            lines.append(
                f"default: {dst} = static_cast<{tq}>(static_cast<std::underlying_type_t<{tq}>>({src})); break;"
            )
            lines.append("}")
            return lines
        if f.kind == "flags" and t.kind == "flags":
            fm = flag_masks(f.args)
            tm = flag_masks(t.args)
            if fm == tm and f.cpp == t.cpp:
                return [f"{dst} = {src};"]
            lines = [f"{dst} = {{}};"]
            for name, mask in fm.items():
                if name in tm:
                    lines.append(
                        f"if (TestMask({src}, {mask_literal(mask)})) SetMask({dst}, {mask_literal(tm[name])});"
                    )
            return lines
        if f.kind == "flags" and t.kind == "array":
            el = shape(tg, t.args["type"])
            if el.kind != "enum":
                return []
            te = tg.enums.get(el.cpp)
            if te is None:
                return []
            tq = f"{self.ns(tg)}::{el.cpp}"
            fm = flag_masks(f.args)
            lines = [f"{dst}.clear();"]
            for ident, number, label in te.extra:
                if label in fm:
                    lines.append(
                        f"if (TestMask({src}, {mask_literal(fm[label])})) {dst}.push_back({tq}::{ident});"
                    )
            return lines
        if f.kind == "array" and t.kind == "flags":
            el = shape(fg, f.args["type"])
            if el.kind != "enum":
                return []
            fe = fg.enums.get(el.cpp)
            if fe is None:
                return []
            fq = f"{self.ns(fg)}::{el.cpp}"
            tm = flag_masks(t.args)
            v = self.var()
            lines = [f"{dst} = {{}};", f"for (const auto& {v} : {src}) {{", f"    switch ({v}) {{"]
            for ident, number, label in fe.extra:
                if label in tm:
                    lines.append(f"    case {fq}::{ident}: SetMask({dst}, {mask_literal(tm[label])}); break;")
            lines += ["    default: break;", "    }", "}"]
            return lines
        if f.kind == "struct" and t.kind == "struct":
            fn = self.struct_fn(fg, f.cpp, tg, t.cpp)
            return [f"{fn}({src}, {dst});"]
        if f.kind == t.kind and f.kind in ("string", "bytes", "nbt", "nbtloop"):
            return [f"{dst} = {src};"]
        if f.kind == "string" and t.kind == "bytes" or f.kind == "bytes" and t.kind == "string":
            return [f"{dst}.assign({src}.begin(), {src}.end());"]
        if f.kind == "array" and t.kind == "array":
            fe = shape(fg, f.args["type"])
            te = shape(tg, t.args["type"])
            i = self.var()
            inner = self.conv(fg, fe, tg, te, f"{src}[{i}]", f"{dst}[{i}]", depth + 1)
            if t.expr == "fixed":
                lines = [f"for (size_t {i} = 0; {i} < {dst}.size() && {i} < {src}.size(); {i}++) {{"]
            else:
                lines = [
                    f"{dst}.clear();",
                    f"{dst}.resize({src}.size());",
                    f"for (size_t {i} = 0; {i} < {src}.size(); {i}++) {{",
                ]
            lines.extend("    " + l for l in inner)
            lines.append("}")
            return lines
        if f.kind == "option" and t.kind == "option":
            inner = self.conv(fg, shape(fg, f.args), tg, shape(tg, t.args), f"(*{src})", f"(*{dst})", depth + 1)
            return (
                [f"if ({src}.has_value()) {{", f"    {dst}.emplace();"]
                + ["    " + l for l in inner]
                + ["} else {", f"    {dst}.reset();", "}"]
            )
        if f.kind == "option":
            inner = self.conv(fg, shape(fg, f.args), tg, t, f"(*{src})", dst, depth + 1)
            return [f"if ({src}.has_value()) {{"] + ["    " + l for l in inner] + ["}"]
        if t.kind == "option":
            inner = self.conv(fg, f, tg, shape(tg, t.args), src, f"(*{dst})", depth + 1)
            return [f"{dst}.emplace();"] + inner
        if f.kind == "switch" or t.kind == "switch":
            return self.conv_switch(fg, f, tg, t, src, dst, depth)
        return []

    def alternatives(self, gen, sh):
        if sh.kind != "switch":
            return [(1, sh, {"__any"})]
        groups = switch_groups(sh.args, gen.is_void)
        return [(i + 1, shape(gen, body), keys) for i, (body, keys) in enumerate(groups)]

    def conv_switch(self, fg, f, tg, t, src, dst, depth):
        falts = self.alternatives(fg, f)
        talts = self.alternatives(tg, t)
        fsingle = f.kind != "switch" or len(falts) == 1
        tsingle = t.kind != "switch" or len(talts) == 1
        lines = []
        for fi, fsh, fkeys in falts:
            match = None
            for ti, tsh, tkeys in talts:
                if fkeys & tkeys or "__any" in fkeys or "__any" in tkeys:
                    match = (ti, tsh)
                    break
            if match is None and len(talts) == 1:
                match = (talts[0][0], talts[0][1])
            if match is None:
                continue
            ti, tsh = match
            if f.kind != "switch":
                fval, test = src, None
            elif fsingle:
                fval, test = f"(*{src})", f"{src}.has_value()"
            else:
                fval, test = f"std::get<{fi}>({src})", f"{src}.index() == {fi}"
            v = self.var()
            if t.kind != "switch":
                emplace, target = None, dst
            elif tsingle:
                emplace, target = f"auto& {v} = {dst}.emplace();", v
            else:
                emplace, target = f"auto& {v} = {dst}.template emplace<{ti}>();", v
            inner = self.conv(fg, fsh, tg, tsh, fval, target, depth + 1)
            body = ([emplace] if emplace else []) + inner
            if test:
                lines.append(f"if ({test}) {{")
                lines.extend("    " + l for l in body)
                lines.append("}")
            else:
                lines.extend(body)
        return lines
