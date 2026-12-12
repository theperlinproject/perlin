#!/usr/bin/env python3
"""Audit protocol-47 packet registrations and buffer calls from a user-supplied 1.8.9 client JAR.

Requires a JDK (javap). Does not execute or redistribute Minecraft classes. The
manifest captures identifiers and buffer API signatures, not class bytecode.
This is a structural audit, not a full semantic differential test of gameplay.
"""
import argparse
import hashlib
import json
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MANIFEST = ROOT / "tests" / "fixtures" / "java189_client_packets.json"


def javap(jar, names):
    return subprocess.check_output(["javap", "-classpath", str(jar), "-p", "-c", *names], text=True)


def extract(jar):
    # 1.8.9 uses el for the connection-state registry and fg for directions.
    # Verify the phase and direction enums instead of relying on a class-name guess.
    phases = javap(jar, ["el", "fg"])
    assert all(f"// String {name}" in phases for name in ("HANDSHAKING", "PLAY", "STATUS", "LOGIN", "SERVERBOUND", "CLIENTBOUND"))
    raw = javap(jar, [f"el${i}" for i in range(1, 5)])
    blocks = re.split(r"final class el\$\d extends el \{", raw)[1:]
    assert len(blocks) == 4
    entries = []
    for phase, block in zip(("handshake", "play", "status", "login"), blocks):
        counts = {"a": 0, "b": 0}
        for direction, cls in re.findall(r"// Field fg\.([ab]):Lfg;\s*\n.*?// class (\S+)", block):
            entries.append({"phase": phase, "direction": "serverbound" if direction == "a" else "clientbound", "id": counts[direction], "class": cls})
            counts[direction] += 1
    assert len(entries) == 111, f"Unexpected packet count: {len(entries)}"
    raw = javap(jar, [p["class"] for p in entries])
    blocks = raw.split('Compiled from "SourceFile"')[1:]
    assert len(blocks) == len(entries)
    for entry, block in zip(entries, blocks):
        assert re.search(r"\bclass " + re.escape(entry["class"]) + r"\b", block)
        for name, direction in (("a", "read"), ("b", "write")):
            m = re.search(rf"(?m)^  public void {name}\(em\)(?: throws [^;]+)?;\n    Code:\n(.*?)(?=\n  \S|\n}}|\Z)", block, re.S)
            assert m is not None, f"Missing {direction} codec for {entry['class']}"
            calls = []
            for line in m[1].splitlines():
                if "// Method em." in line:
                    calls.append(line.split("// Method em.", 1)[1].strip())
                elif re.search(r"// Method (?:gv|ip)\.[ab]:\(Lem;\)", line):
                    calls.append("parent:" + line.split("// Method ", 1)[1].strip())
                elif "// Method " in line and "Lem;" in line and re.search(r"\(Lem;|Lem;\)", line):
                    # Metadata/packet-buffer helpers are part of the wire structure too.
                    calls.append("helper:" + line.split("// Method ", 1)[1].strip())
            entry[direction] = calls
    return {"protocol": 47, "jar_sha256": hashlib.sha256(jar.read_bytes()).hexdigest(), "packets": entries}


def source_coverage(entries):
    play = {d: {p["id"] for p in entries if p["phase"] == "play" and p["direction"] == d} for d in ("clientbound", "serverbound")}
    cases = lambda s: {int(n, 16) for n in re.findall(r"case 0x([0-9a-fA-F]+)\s*:", s)}
    session = (ROOT / "src/client/systems/multiplayer/java/shared/packets/Dispatch.cpp").read_text().split("bool GameSession::DecodeJavaPacket", 1)[1]
    wire = (ROOT / "src/network/java/JavaWire.hpp").read_text()
    aux, outbound = wire.split("inline bool ValidateServerboundPlay", 1)
    connection = (ROOT / "src/network/java/JavaConnection.cpp").read_text()
    direct = cases(session)
    compression = re.search(
        r"id\s*==\s*0x46\s*\)\s*good\s*=\s*SetCompression\(in\)", connection
    )
    special = {0x46} if compression else set()
    auxiliary = cases(aux) - direct - special
    assert direct | special | auxiliary == play["clientbound"], "Clientbound play registration coverage mismatch"
    assert cases(outbound) == play["serverbound"], "Serverbound play validation coverage mismatch"
    print(f"Clientbound play: {len(direct)} session cases, {len(special)} connection case, {len(auxiliary)} auxiliary decode-only cases")
    print(f"Serverbound play: {len(cases(outbound))} validated layouts")
    print("Decode-only clientbound IDs:", ", ".join(f"0x{i:02x}" for i in sorted(auxiliary)))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("jar", type=Path, nargs="?", help="Path to the original Java Edition 1.8.9 client JAR")
    ap.add_argument("--manifest-only", action="store_true", help="Check source coverage against the committed JAR-derived manifest without the JAR")
    ap.add_argument("--write", action="store_true", help="Regenerate the reference manifest after reviewing the JAR")
    args = ap.parse_args()
    if args.manifest_only:
        if args.jar or args.write:
            ap.error("--manifest-only cannot be combined with a JAR or --write")
        manifest = json.loads(MANIFEST.read_text())
        assert manifest["protocol"] == 47 and len(manifest["packets"]) == 111
        source_coverage(manifest["packets"])
        print("Structural coverage against the committed manifest only; original JAR not re-audited.")
        return
    if not args.jar:
        ap.error("provide a client JAR or --manifest-only")
    manifest = extract(args.jar)
    if args.write:
        MANIFEST.parent.mkdir(parents=True, exist_ok=True)
        MANIFEST.write_text(json.dumps(manifest, indent=2) + "\n")
    else:
        assert manifest == json.loads(MANIFEST.read_text()), "JAR registration or wire-call manifest changed"
    source_coverage(manifest["packets"])
    print(f"{len(manifest['packets'])} packet registrations and their codec buffer-call traces matched the reference JAR.")
    print("Structural coverage only; gameplay semantics and end-to-end public-server compatibility require independent tests.")


if __name__ == "__main__":
    main()
