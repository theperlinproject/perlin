#!/usr/bin/env python3
"""Emit the C++ packet codecs, dispatch tables and protocol bridges."""

import argparse
import json
import os
import sys

from bridge import Bridge, expand
from schema import GenError, defer_incomplete, emit_codec, generate, legacy_overrides, order_decls, words


def emit_namespace(
    g, namespace, prefix, out_dir, parts, alias, bridged=set(), extra_decls=None, json_and_roundtrip=True
):
    gen = g.gen
    registry = g.registry
    packet_decls = g.packet_decls
    os.makedirs(out_dir, exist_ok=True)
    hdr = [
        "#pragma once",
        '#include "network/Stream.hpp"',
        "",
        "#include <array>",
        "#include <cstdint>",
        "#include <optional>",
        "#include <string>",
        "#include <variant>",
        "#include <vector>",
        "",
        "namespace perlin::" + namespace + " {",
        "",
        "using net::Nbt;",
        "using net::ReadStream;",
        "using net::Uuid;",
        "using net::WriteStream;",
        "",
    ]
    for slot in sorted(gen.slots):
        hdr.append(f"inline thread_local int64_t {slot} = 0;")
    if gen.slots:
        hdr.append("")
    type_decls = order_decls([d for d in gen.decls if d.packet is None])
    defer_incomplete(type_decls)
    forward = sorted(d.name for d in type_decls if d.kind == "struct")
    if forward:
        hdr.extend(f"struct {n};" for n in forward)
        hdr.append("")
    for decl in type_decls:
        hdr.extend(decl.lines)
        if decl.kind == "struct":
            hdr.append(f"void Write(WriteStream&, const {decl.name}&);")
            hdr.append(f"bool Read(ReadStream&, {decl.name}&);")
        hdr.append("")
    hdr.append("}")
    if alias:
        hdr += ["", "namespace perlin {", f"namespace proto = {namespace};", "}"]
    write_if_changed(os.path.join(out_dir, "Types.hpp"), "\n".join(hdr) + "\n")

    pk = ["#pragma once", f'#include "{prefix}/Types.hpp"', ""]
    for number, name, struct, mode, info in registry:
        if mode == "custom":
            pk.append(f'#include "{info}"')
    pk += ["", "namespace perlin::" + namespace + " {", ""]
    by_name = {d.name: d for d in packet_decls}
    for number, name, struct, mode, info in registry:
        if mode == "custom":
            continue
        decl = by_name[struct]
        lines = list(decl.lines)
        lines.insert(len(lines) - 1, f"    static constexpr uint32_t kId = {number};")
        lines.insert(len(lines) - 1, f'    static constexpr const char* kName = "{name}";')
        pk.extend(lines)
        pk.append(f"void Write(WriteStream&, const {struct}&);")
        pk.append(f"bool Read(ReadStream&, {struct}&);")
        if name in bridged:
            pk.append(f"bool BridgeWrite(WriteStream&, const {struct}&);")
            pk.append(f"int BridgeRead(ReadStream&, {struct}&);")
        pk.append("")
    pk.append("struct PacketInfo {")
    pk.append("    uint32_t id;")
    pk.append("    const char* name;")
    pk.append("};")
    pk.append("inline constexpr PacketInfo kPackets[] = {")
    for number, name, struct, mode, info in registry:
        pk.append(f'    {{{number}, "{name}"}},')
    pk.append("};")
    pk.append("const char* PacketName(uint32_t id);")
    if json_and_roundtrip:
        pk.append("bool PacketJson(uint32_t id, const uint8_t* data, size_t size, std::string& out);")
    pk.append("}")
    write_if_changed(os.path.join(out_dir, "Packets.hpp"), "\n".join(pk) + "\n")

    all_codec = [d for d in gen.decls if d.kind == "struct"]
    groups = [[] for _ in range(parts)]
    weights = [0] * parts
    for decl in all_codec:
        if decl.packet is not None and decl.name not in by_name:
            continue
        i = weights.index(min(weights))
        groups[i].append(decl)
        weights[i] += len(decl.codec) + 3
    for i, group in enumerate(groups):
        src = [
            f'#include "{prefix}/Packets.hpp"',
            "",
            "namespace perlin::" + namespace + " {",
            "namespace {",
            "using net::Transfer;",
            "using net::Frame;",
            "using net::Pick;",
            "using net::PickAt;",
            "using net::Present;",
            "using net::PresentIfRemaining;",
            "}",
            "",
        ]
        for decl in group:
            src.extend(emit_codec(decl, decl.packet is not None and decl.packet[1] in bridged))
            src.append("")
        if i == 0:
            src.append("const char* PacketName(uint32_t id) {")
            src.append("    switch (id) {")
            for number, name, struct, mode, info in registry:
                src.append(f'    case {number}: return "{name}";')
            src.append('    default: return "unknown";')
            src.append("    }")
            src.append("}")
        src.append("}")
        write_if_changed(os.path.join(out_dir, f"Codec{i}.cpp"), "\n".join(src) + "\n")

    if not json_and_roundtrip:
        return type_decls

    rt = [
        f'#include "{prefix}/Packets.hpp"',
        "",
        "#include <string>",
        "",
        "namespace perlin::" + namespace + " {",
        "namespace {",
        "template <class P> int Check(std::string& failures, int& skipped) {",
        "    P value{};",
        "    std::vector<uint8_t> first;",
        "    net::WriteStream out(first);",
        "    Write(out, value);",
        "    if (!out.ok) {",
        "        skipped++;",
        "        return 0;",
        "    }",
        "    P back{};",
        "    net::ReadStream in(first.data(), first.size());",
        "    if (!Read(in, back) || in.remaining() != 0) {",
        '        failures += std::string(P::kName) + " (read)\\n";',
        "        return 1;",
        "    }",
        "    std::vector<uint8_t> second;",
        "    net::WriteStream again(second);",
        "    Write(again, back);",
        "    if (first != second) {",
        '        failures += std::string(P::kName) + " (mismatch)\\n";',
        "        return 1;",
        "    }",
        "    return 0;",
        "}",
        "}",
        "",
        "int RoundTripAll(std::string& failures, int& skipped) {",
        "    int bad = 0;",
    ]
    for number, name, struct, mode, info in registry:
        if mode == "generated":
            rt.append(f"    bad += Check<{struct}>(failures, skipped);")
    rt += ["    return bad;", "}", "}"]
    write_if_changed(os.path.join(out_dir, "RoundTrip.cpp"), "\n".join(rt) + "\n")

    pj = [
        f'#include "{prefix}/Packets.hpp"',
        "",
        "#include <glaze/glaze.hpp>",
        "",
        "#include <string>",
        "",
        "namespace perlin::" + namespace + " {",
        "namespace {",
        "template <class P> bool Json(const uint8_t* data, size_t size, std::string& out) {",
        "    P packet{};",
        "    net::ReadStream in(data, size);",
        "    if (!Read(in, packet) || !in.ok)",
        "        return false;",
        "    return !glz::write<glz::opts{.prettify = false}>(packet, out);",
        "}",
        "}",
        "",
        "bool PacketJson(uint32_t id, const uint8_t* data, size_t size, std::string& out) {",
        "    switch (id) {",
    ]
    no_json = {"ClientboundDataStorePacket"}
    for number, name, struct, mode, info in registry:
        if mode == "generated" and struct not in no_json:
            pj.append(f"    case {number}: return Json<{struct}>(data, size, out);")
    pj += ["    default: return false;", "    }", "}", "}"]
    write_if_changed(os.path.join(out_dir, "PacketJson.cpp"), "\n".join(pj) + "\n")
    return type_decls


BRIDGE_SUPPORT = """namespace {
inline bool TestMask(uint64_t v, uint64_t lo, uint64_t) { return (v & lo) != 0; }
inline bool TestMask(uint32_t v, uint64_t lo, uint64_t) { return (v & lo) != 0; }
inline bool TestMask(uint16_t v, uint64_t lo, uint64_t) { return (v & lo) != 0; }
inline bool TestMask(uint8_t v, uint64_t lo, uint64_t) { return (v & lo) != 0; }
inline bool TestMask(int64_t v, uint64_t lo, uint64_t) { return (static_cast<uint64_t>(v) & lo) != 0; }
inline bool TestMask(int32_t v, uint64_t lo, uint64_t) { return (static_cast<uint64_t>(static_cast<uint32_t>(v)) & lo) != 0; }
inline bool TestMask(const std::array<uint64_t, 2>& v, uint64_t lo, uint64_t hi) { return (v[0] & lo) != 0 || (v[1] & hi) != 0; }
template <class T> inline void SetMask(T& v, uint64_t lo, uint64_t) { v = static_cast<T>(static_cast<uint64_t>(v) | lo); }
inline void SetMask(std::array<uint64_t, 2>& v, uint64_t lo, uint64_t hi) { v[0] |= lo; v[1] |= hi; }
}
"""


def emit_bridge(bridge, cur, legacy, version, cur_ns, old_ns, out_dir, packets):
    entry = []
    for name in packets:
        nd = cur.by_packet[name]
        od = legacy.by_packet[name]
        up = bridge.struct_fn(legacy.gen, od.name, cur.gen, nd.name)
        down = bridge.struct_fn(cur.gen, nd.name, legacy.gen, od.name)
        camera_ease = bridge.legacy_camera_fov_enum() if nd.name == "CameraInstructionPacket" else None
        if version == 2193 and nd.name == "ClientboundUpdateSoundDataPacket":
            # Native variant decoding checks the complete uint32 index before
            # narrowing it or dispatching an alternative. Validate every copy:
            # otherwise e.g. unknown index 256 becomes current uint8 Stop(0),
            # or an invalid earlier record disappears behind a valid last one.
            entry.append(f"bool ReadInto(ReadStream& s, {cur_ns}::{nd.name}& v) {{")
            entry.append(f"    {old_ns}::{od.name} o;")
            entry.append("    if (!Read(s, o)) return false;")
            entry.append("    for (const auto& update : o.updates) {")
            entry.append("        if (static_cast<uint32_t>(update.type) > 6u) { s.ok = false; return false; }")
            entry.append("    }")
            entry.append(f"    {up}(o, v); return true;")
            entry.append("}")
        elif camera_ease is not None:
            # Reject values this representation cannot preserve instead of
            # silently converting an unknown enum/string into Linear(0).
            entry.append(f"bool ReadInto(ReadStream& s, {cur_ns}::{nd.name}& v) {{")
            entry.append(f"    {old_ns}::{od.name} o;")
            entry.append("    if (!Read(s, o)) return false;")
            entry.append("    if (o.fov) {")
            entry.append("        switch (o.fov->easeType) {")
            for ident, _, _ in camera_ease.extra:
                entry.append(f"        case {old_ns}::{camera_ease.name}::{ident}: break;")
            entry += ["        default: s.ok = false; return false;", "        }", "    }"]
            entry.append(f"    {up}(o, v); return true;")
            entry.append("}")
        else:
            entry.append(
                f"bool ReadInto(ReadStream& s, {cur_ns}::{nd.name}& v) {{ {old_ns}::{od.name} o; const bool ok = Read(s, o); {up}(o, v); return ok; }}"
            )
        if nd.name == "LevelChunkPacket" and bridge.legacy_chunk_count():
            # This is a representation check, not a claimed native invalid-
            # packet policy: the old request limit is uint16 or the -1 sentinel.
            entry.append(f"void WriteFrom(WriteStream& s, const {cur_ns}::{nd.name}& v) {{")
            entry.append(
                "    if (v.highestSubchunkCount ? (*v.highestSubchunkCount < -1 || *v.highestSubchunkCount > 65535)"
            )
            entry.append(
                "                                 : v.subChunkCount >= 0xfffffffeu) { s.ok = false; return; }"
            )
            entry.append(f"    {old_ns}::{od.name} o; {down}(v, o); Write(s, o);")
            entry.append("}")
        elif nd.name == "SubchunkPacket" and bridge.legacy_optional_chunk_heightmap():
            # In this intermediate layout the map itself is optional. A failed
            # shape conversion must not silently turn present data into absence.
            entry.append(f"void WriteFrom(WriteStream& s, const {cur_ns}::{nd.name}& v) {{")
            entry.append("    for (const auto& entry : v.entries) {")
            for member in ("heightmap", "renderHeightmap"):
                entry.append(f"        if (entry.{member}) for (const auto& row : *entry.{member})")
                entry.append("            if (row.size() != 16) { s.ok = false; return; }")
            entry.append("    }")
            entry.append(f"    {old_ns}::{od.name} o; {down}(v, o); Write(s, o);")
            entry.append("}")
        elif camera_ease is not None:
            valid = " || ".join(
                f"v.fov->easeType == {json.dumps('_'.join(words(label)).lower())}"
                for _, _, label in camera_ease.extra
            )
            entry.append(f"void WriteFrom(WriteStream& s, const {cur_ns}::{nd.name}& v) {{")
            entry.append(f"    if (v.fov && !({valid})) {{ s.ok = false; return; }}")
            entry.append(f"    {old_ns}::{od.name} o; {down}(v, o); Write(s, o);")
            entry.append("}")
        else:
            entry.append(
                f"void WriteFrom(WriteStream& s, const {cur_ns}::{nd.name}& v) {{ {old_ns}::{od.name} o; {down}(v, o); Write(s, o); }}"
            )
    bridge.flush()
    src = [
        '#include "protocol/Packets.hpp"',
        f'#include "protocol/v{version}/Packets.hpp"',
        '#include "protocol/Bridges.hpp"',
        "",
        "#include <type_traits>",
        "",
        f"namespace perlin::bridge{version} {{",
        "using net::ReadStream;",
        "using net::WriteStream;",
        BRIDGE_SUPPORT,
    ]
    src.append("namespace {")
    for fn, (decl, body) in bridge.bodies.items():
        src.append(decl)
    src.append("")
    for fn, (decl, body) in bridge.bodies.items():
        src.extend(body)
        src.append("")
    src.append("}")
    src.extend(entry)
    src.append("}")
    write_if_changed(os.path.join(out_dir, f"Bridge{version}.cpp"), "\n".join(src) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--spec", required=True)
    ap.add_argument("--overrides")
    ap.add_argument("--out", required=True)
    ap.add_argument("--parts", type=int, default=6)
    ap.add_argument("--legacy-parts", type=int, default=2)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--namespace", default="proto2259")
    ap.add_argument("--version", type=int, default=2259)
    ap.add_argument("--legacy", action="append", default=[], help="protocol=spec.json")
    ap.add_argument("--no-current-alias", action="store_true")
    opts = ap.parse_args()

    spec = json.load(open(opts.spec))
    overrides = json.load(open(opts.overrides)) if opts.overrides else {}
    cur = generate(spec, overrides)

    legacies = []
    for item in opts.legacy:
        version, path = item.split("=", 1)
        version = int(version)
        lspec = json.load(open(path))
        legacies.append((version, lspec, generate(lspec, legacy_overrides(lspec, overrides))))
    legacies.sort(key=lambda x: x[0])

    cur_gen_types = cur.gen.types
    cmemo = {}
    differing = {}
    bridged = set()
    for version, lspec, lg in legacies:
        lmemo = {}
        names = []
        for number, name, struct, mode, info in cur.registry:
            if mode != "generated" or lg.mode.get(name) != "generated":
                continue
            a = expand(cur_gen_types, cur.by_packet[name].ptype, cmemo, frozenset())
            b = expand(lg.gen.types, lg.by_packet[name].ptype, lmemo, frozenset())
            if json.dumps(a, sort_keys=True) != json.dumps(b, sort_keys=True):
                names.append(name)
        differing[version] = names
        bridged.update(names)

    emit_namespace(cur, opts.namespace, "protocol", opts.out, opts.parts, not opts.no_current_alias, bridged)
    for version, lspec, lg in legacies:
        emit_namespace(
            lg,
            f"proto{version}",
            f"protocol/v{version}",
            os.path.join(opts.out, f"v{version}"),
            opts.legacy_parts,
            False,
            set(),
            None,
            False,
        )
        bridge = Bridge(lg.gen, cur.gen, f"perlin::proto{version}", f"perlin::{opts.namespace}")
        emit_bridge(
            bridge,
            cur,
            lg,
            version,
            f"perlin::{opts.namespace}",
            f"perlin::proto{version}",
            opts.out,
            differing[version],
        )

    bh = ["#pragma once", '#include "network/Stream.hpp"', "", "namespace perlin {"]
    for number, name, struct, mode, info in cur.registry:
        if name in bridged:
            bh.append(f"namespace {opts.namespace} {{ struct {struct}; }}")
    for version, lspec, lg in legacies:
        bh.append(f"namespace bridge{version} {{")
        for name in differing[version]:
            struct = cur.by_packet[name].name
            bh.append(f"bool ReadInto(net::ReadStream&, {opts.namespace}::{struct}&);")
            bh.append(f"void WriteFrom(net::WriteStream&, const {opts.namespace}::{struct}&);")
        bh.append("}")
    bh.append("}")
    write_if_changed(os.path.join(opts.out, "Bridges.hpp"), "\n".join(bh) + "\n")

    versions = [v for v, _, _ in legacies]
    disp = [
        '#include "protocol/Packets.hpp"',
        '#include "protocol/Bridges.hpp"',
        "",
        f"namespace perlin::{opts.namespace} {{",
        "namespace {",
        "int Band() {",
        "    const int p = net::context::Protocol();",
        f"    if (p <= 0 || p >= {opts.version})",
        "        return 0;",
    ]
    for v in reversed(versions[1:]):
        disp.append(f"    if (p >= {v})")
        disp.append(f"        return {v};")
    if versions:
        disp.append(f"    return {versions[0]};")
    else:
        disp.append("    return 0;")
    disp += ["}", "}", ""]
    for number, name, struct, mode, info in cur.registry:
        if name not in bridged:
            continue
        rd = [f"int BridgeRead(ReadStream& s, {struct}& v) {{", "    switch (Band()) {"]
        wr = [f"bool BridgeWrite(WriteStream& s, const {struct}& v) {{", "    switch (Band()) {"]
        for version in versions:
            if name in differing[version]:
                rd.append(f"    case {version}: return bridge{version}::ReadInto(s, v) ? 1 : 0;")
                wr.append(f"    case {version}: bridge{version}::WriteFrom(s, v); return true;")
        rd += ["    default: return -1;", "    }", "}"]
        wr += ["    default: return false;", "    }", "}"]
        disp.extend(rd)
        disp.extend(wr)
        disp.append("")
    disp.append("}")
    write_if_changed(os.path.join(opts.out, "Bridge.cpp"), "\n".join(disp) + "\n")

    report = [f"{len(cur.registry)} packets"]
    for version, lspec, lg in legacies:
        report.append(f"protocol {version}: {len(differing[version])} packets bridged, {len(lg.opaque)} opaque")
    if cur.opaque:
        report.append(f"{len(cur.opaque)} opaque packets:")
        report.extend(f"  {n}: {why}" for n, why in cur.opaque)
    sys.stdout.write("\n".join(report) + "\n")


CODEC_PATCHES = [
    (
        "static void Serialize(S& s, ItemV4& v) {",
        "    if constexpr (S::kReading) v.extra = {};\n    if (v.networkId == net::context::ShieldItemID()) {",
        "    if constexpr (S::kReading) v.extra = {};\n"
        "    if constexpr (!S::kReading) { if (v.networkId == 0) { uint32_t zero = 0; s.varint(zero); return; } }\n"
        "    if constexpr (!S::kReading) { if (std::holds_alternative<std::monostate>(v.extra)) { if (v.networkId == net::context::ShieldItemID()) v.extra.template emplace<1>(); else v.extra.template emplace<2>(); } }\n"
        "    if (v.networkId == net::context::ShieldItemID()) {",
    )
]


def write_if_changed(path, text):
    for anchor, old, new in CODEC_PATCHES:
        i = text.find(anchor)
        if i >= 0:
            j = text.find(old, i)
            if j >= 0:
                text = text[:j] + new + text[j + len(old) :]
    if os.path.exists(path) and open(path).read() == text:
        return
    with open(path, "w", newline="\n") as f:
        f.write(text)


if __name__ == "__main__":
    try:
        main()
    except GenError as e:
        sys.stderr.write(f"protogen: {e}\n")
        sys.exit(1)
