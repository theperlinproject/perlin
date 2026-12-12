#!/usr/bin/env python3
"""Check or stage a pinned bedrock-data release without compiling Perlin."""

import argparse
from contextlib import ExitStack
from dataclasses import dataclass
import difflib
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from protocol_audit import load_generator, receive_status, source_evidence

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ("block_states.json", "block_versions.json")
RELEASE_FILES = ("manifest.json", "protocol.json", *ASSETS)
VERSION = r"[0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?"
CMAKE = Path("cmake/PerlinProtocol.cmake")
TRANSPORT = Path("src/network/Transport.hpp")
SPECS = Path("tools/protogen/specs")
BLOCKS = Path("resources/data/blocks")


@dataclass(frozen=True)
class Release:
    version: str
    protocol: int
    packets: dict
    types: dict
    assets: dict
    manifest_sha256: str


def wire(value):
    """Exclude prose when comparing the normalized wire descriptions."""
    if isinstance(value, dict):
        return {key: wire(item) for key, item in value.items() if key != "description"}
    if isinstance(value, list):
        return [wire(item) for item in value]
    return value


def load_release(folder, tag=None):
    manifest_bytes = (folder / "manifest.json").read_bytes()
    manifest = json.loads(manifest_bytes)
    version, protocol = manifest["version"], manifest["protocol"]
    if not isinstance(version, str) or not re.fullmatch(VERSION, version) or type(protocol) is not int or protocol <= 0:
        raise ValueError("invalid version or protocol in manifest")
    if tag and tag != f"v{version}":
        raise ValueError(f"{tag} does not match the release manifest ({version})")

    files = {}
    for name in RELEASE_FILES[1:]:
        data = (folder / name).read_bytes()
        expected = manifest["files"][name]
        if len(data) != expected["size"] or hashlib.sha256(data).hexdigest() != expected["sha256"]:
            raise ValueError(f"{name} does not match the pinned release manifest")
        files[name] = data
    schema = json.loads(files["protocol.json"])
    if (schema["version"], schema["protocol"]) != (version, protocol):
        raise ValueError("protocol.json disagrees with the release manifest")
    packets = {p["name"]: wire(p) for p in schema["packets"]}
    ids = {p["id"] for p in schema["packets"]}
    if len(packets) != len(schema["packets"]) or len(ids) != len(packets):
        raise ValueError("duplicate packet IDs or names in release")
    return Release(version, protocol, packets, wire(schema["types"]),
                   {name: files[name] for name in ASSETS}, hashlib.sha256(manifest_bytes).hexdigest())


def download(tag, folder):
    if not re.fullmatch("v" + VERSION, tag):
        raise ValueError("provide a pinned stable tag, e.g. v1.26.70")
    subprocess.run(
        ["gh", "release", "download", tag, "-R", "theperlinproject/bedrock-data", "-D", str(folder),
         *[option for name in RELEASE_FILES for option in ("--pattern", name)]],
        check=True,
    )
    return load_release(folder, tag)


def configuration(root):
    cmake = (root / CMAKE).read_text()
    transport = (root / TRANSPORT).read_text()
    version = re.search(r'kBedrockVersion = "(' + VERSION + r')"', transport)[1]
    protocol = int(re.search(r"kBedrockProtocol = (\d+);", transport)[1])
    legacy = [
        (int(number), game) for number, game in
        (entry.split("=", 1) for entry in re.search(r"set\(PERLIN_PROTOCOL_LEGACY ([^)]+)\)", cmake)[1].split())
    ]
    if f"set(PERLIN_PROTOCOL_VERSION {protocol})" not in cmake:
        raise ValueError("CMake and Transport.hpp disagree on the current Bedrock protocol")
    if f"bedrock-{version}.json" not in cmake:
        raise ValueError("CMake and Transport.hpp disagree on the current Bedrock schema")
    previous_protocol = int(re.search(r"kPreviousBedrockProtocol = (\d+);", transport)[1])
    previous_version = re.search(r'kPreviousBedrockVersion = "(' + VERSION + r')"', transport)[1]
    if max(legacy) != (previous_protocol, previous_version):
        raise ValueError("CMake and Transport.hpp disagree on the previous Bedrock protocol")
    return version, protocol, legacy


def changed(before, after):
    return sorted(key for key in before.keys() | after.keys() if before.get(key) != after.get(key))


def schema_diff(before, after, keys):
    previous = {key: before[key] for key in keys if key in before}
    current = {key: after[key] for key in keys if key in after}
    return list(difflib.unified_diff(
        json.dumps(previous, indent=2, sort_keys=True).splitlines(),
        json.dumps(current, indent=2, sort_keys=True).splitlines(),
        fromfile="baseline", tofile="target", lineterm="",
    ))


def references(value, known):
    if isinstance(value, dict):
        for item in value.values():
            yield from references(item, known)
    elif isinstance(value, list):
        for item in value:
            yield from references(item, known)
    elif isinstance(value, str) and value in known:
        yield value


def impacted_packets(before, after, packet_changes, type_changes):
    affected = set(packet_changes)
    for release in (before, after):
        for name, packet in release.packets.items():
            pending = list(references(packet, release.types))
            seen = set()
            while pending:
                node = pending.pop()
                if node in type_changes:
                    affected.add(name)
                    break
                if node not in seen:
                    seen.add(node)
                    pending.extend(references(release.types[node], release.types))
    return sorted(affected)


def handler_report(root, spec, packets, before, after):
    if not packets:
        return ["No packet was flagged by the schema comparison."]
    generator = load_generator(root)
    overrides = json.loads((root / SPECS / "overrides.json").read_bytes())
    registry = generator.generate(json.loads(spec.read_bytes()), overrides).registry
    classes = {packet_id: cpp_class for packet_id, _, cpp_class, _, _ in registry}
    candidates = {}
    for name in packets:
        ids = {release.packets[name]["id"] for release in (before, after) if name in release.packets}
        candidates[name] = {name, *(classes[packet_id] for packet_id in ids if packet_id in classes)}
    evidence = source_evidence(root, set().union(*candidates.values()))
    lines = []
    for name, symbols in candidates.items():
        handlers = [handler for symbol in symbols for handler in evidence[symbol]["handlers"]]
        locations = sorted({f"`{entry['path']}:{entry['line']}`" for entry in handlers
                            if entry["scope"] == "live_session"})
        references = sorted({f"`{entry['path']}`" for symbol in symbols for entry in evidence[symbol]["references"]})
        status = receive_status(handlers).replace("_", " ")
        lines.append(f"- `{name}` — {status}.")
        if locations:
            lines.append(f"  - Receive sites: {', '.join(locations)}.")
        if references:
            lines.append(f"  - Source references: {', '.join(references)}.")
    return lines


def generate(root, output, current, version, protocol, legacy):
    cmake = (root / CMAKE).read_text()
    parts = re.search(r"set\(PERLIN_PROTOCOL_CODEC_COUNT (\d+)\)", cmake)[1]
    legacy_parts = re.search(r"set\(PERLIN_PROTOCOL_LEGACY_PARTS (\d+)\)", cmake)[1]
    args = [
        sys.executable, "-B", str(root / "tools/protogen/protogen.py"),
        "--spec", str(current), "--overrides", str(root / SPECS / "overrides.json"),
        "--out", str(output), "--parts", parts, "--legacy-parts", legacy_parts,
        "--version", str(protocol), "--namespace", f"proto{protocol}",
    ]
    for number, schema in legacy:
        args.extend(("--legacy", f"{number}={schema}"))
    result = subprocess.run(args, cwd=root, text=True, capture_output=True)
    if result.returncode:
        raise ValueError(f"codec generation for Bedrock {version} failed:\n{result.stderr}")
    return result.stdout.strip()


def validate_palettes(release, legacy_protocols):
    states = json.loads(release.assets["block_states.json"])
    versions = json.loads(release.assets["block_versions.json"])
    if not isinstance(states, list) or not states:
        raise ValueError("block_states.json must contain a block palette")
    if versions["current"] != release.protocol:
        raise ValueError("block_versions.json disagrees with the target protocol")
    previous = release.protocol
    available = set()
    for delta in versions["versions"]:
        protocol = delta["protocol"]
        if delta["before"] != previous or protocol >= previous:
            raise ValueError("block_versions.json has a broken palette delta chain")
        available.add(protocol)
        previous = protocol
    missing = sorted(set(legacy_protocols) - available)
    if missing:
        raise ValueError(f"block_versions.json is missing palette deltas for protocols {missing}")


def prepare(root, release, baseline, spec=None, write=False, output=None):
    version, protocol, legacy = configuration(root)
    if release.protocol < protocol or (release.protocol == protocol and
                                      tuple(map(int, release.version.split("."))) < tuple(map(int, version.split(".")))):
        raise ValueError("release would downgrade Perlin's current Bedrock protocol")
    if baseline is None and (release.version, release.protocol) == (version, protocol):
        baseline = release
    if baseline and (baseline.version, baseline.protocol) != (version, protocol):
        raise ValueError("baseline must match the Bedrock version on this checkout")
    if spec and release.protocol == protocol:
        raise ValueError("--spec is for a newer protocol; review same-protocol codec fixes separately")

    packet_changes = changed(baseline.packets, release.packets) if baseline else []
    type_changes = changed(baseline.types, release.types) if baseline else []
    affected = impacted_packets(baseline, release, packet_changes, set(type_changes)) if baseline else []
    asset_changes = [name for name, data in release.assets.items() if (root / BLOCKS / name).read_bytes() != data]
    newer = release.protocol > protocol
    version_changed = release.version != version
    old = root / SPECS / f"bedrock-{version}.json"
    ready = baseline is not None and (spec is not None or (not packet_changes and not type_changes))
    report = [
        f"# Bedrock {release.version} (protocol {release.protocol})",
        "",
        f"Perlin baseline: {version} (protocol {protocol}).",
        f"Target manifest SHA-256: `{release.manifest_sha256}`.",
        f"Changed block data: {', '.join(asset_changes) or 'none'}.",
        "",
    ]
    if baseline:
        report += [
            f"Baseline manifest SHA-256: `{baseline.manifest_sha256}`.",
            "",
            f"Packet metadata changes: {', '.join(packet_changes) or 'none'}.",
            f"Wire type changes: {', '.join(type_changes) or 'none'}.",
            "",
            "## Packets and candidate call sites",
            "",
        ]
        report += handler_report(root, old, affected, baseline, release)
        report.append("")
        for title, before, after, keys in (
            ("Packet registry diff", baseline.packets, release.packets, packet_changes),
            ("Wire type diff", baseline.types, release.types, type_changes),
        ):
            if keys:
                report += [f"## {title}", "", "```diff", *schema_diff(before, after, keys), "```", ""]
    else:
        report += ["No matching upstream baseline was supplied for the packet comparison.", ""]
    if not ready:
        report += [
            "## Protocol port required",
            "",
            "The block data and version declarations remain at the current protocol.",
            "",
        ]
        if baseline is None:
            report.append("Supply the matching release with `--baseline` to compare the wire schemas.")
        elif newer:
            report.append("Supply a reviewed Perlin ProtoDef schema with `--spec` to generate both codec sets.")
        else:
            report.append("The upstream wire schema changed under the same protocol ID. Review the discrepancy before updating.")
        return "review", "\n".join(report) + "\n"

    current = spec or old
    if (newer and not version_changed) or (version_changed and (root / SPECS / f"bedrock-{release.version}.json").exists()):
        raise ValueError("new protocol must have a distinct version and schema path")
    legacy_inputs = [(num, root / SPECS / "legacy" / f"bedrock-{ver}.json") for num, ver in legacy]
    if newer:
        legacy_inputs.append((protocol, old))
    validate_palettes(release, (num for num, _ in legacy_inputs))

    with tempfile.TemporaryDirectory(prefix="perlin-codecs-") as temp:
        result = generate(root, output or Path(temp), current, release.version, release.protocol, legacy_inputs)
    report += ["## Codec generation", "", "```text", result, "```", ""]
    report.append("Run the protocol and BDS smoke tests before claiming compatibility.")

    if write:
        if version_changed:
            if newer:
                (root / SPECS / "legacy" / old.name).write_bytes(old.read_bytes())
            (root / SPECS / f"bedrock-{release.version}.json").write_bytes(current.read_bytes())
            cmake_path = root / CMAKE
            cmake = cmake_path.read_text()
            cmake = cmake.replace(f"bedrock-{version}.json", f"bedrock-{release.version}.json")
            cmake = cmake.replace(f"set(PERLIN_PROTOCOL_VERSION {protocol})",
                                  f"set(PERLIN_PROTOCOL_VERSION {release.protocol})", 1)
            if newer:
                cmake = re.sub(r"(set\(PERLIN_PROTOCOL_LEGACY [^)]+)\)", rf"\g<1> {protocol}={version})", cmake, count=1)
            cmake_path.write_text(cmake)
            transport_path = root / TRANSPORT
            transport = transport_path.read_text()
            transport = transport.replace(f"kBedrockProtocol = {protocol};",
                                          f"kBedrockProtocol = {release.protocol};", 1)
            transport = transport.replace(f'kBedrockVersion = "{version}";',
                                          f'kBedrockVersion = "{release.version}";', 1)
            if newer:
                previous_protocol, previous_version = max(legacy)
                transport = transport.replace(f"kPreviousBedrockProtocol = {previous_protocol};",
                                              f"kPreviousBedrockProtocol = {protocol};", 1)
                transport = transport.replace(f'kPreviousBedrockVersion = "{previous_version}";',
                                              f'kPreviousBedrockVersion = "{version}";', 1)
            transport_path.write_text(transport)
            old.unlink()
        for name in asset_changes:
            (root / BLOCKS / name).write_bytes(release.assets[name])
    return ("ready" if version_changed or asset_changes else "unchanged"), "\n".join(report) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--release", help="Pinned bedrock-data tag (downloads the current baseline too)")
    source.add_argument("--data", type=Path, help="Local directory containing the release assets")
    parser.add_argument("--baseline", type=Path, help="Matching local current-release directory")
    parser.add_argument("--spec", type=Path, help="Reviewed Perlin ProtoDef schema for the new protocol")
    parser.add_argument("--write", action="store_true", help="Apply validated data and version changes to the worktree")
    parser.add_argument("--codec-output", type=Path, help="Retain regenerated sources in this directory")
    parser.add_argument("--report", type=Path, help="Write the Markdown report")
    args = parser.parse_args()
    with ExitStack() as stack:
        baseline = load_release(args.baseline) if args.baseline else None
        if args.release:
            release = download(args.release, Path(stack.enter_context(tempfile.TemporaryDirectory())))
            if baseline is None:
                version, _, _ = configuration(ROOT)
                if args.release == f"v{version}":
                    baseline = release
                else:
                    baseline = download(f"v{version}", Path(stack.enter_context(tempfile.TemporaryDirectory())))
        else:
            release = load_release(args.data)
        spec = args.spec.resolve(strict=True) if args.spec else None
        output = args.codec_output.resolve() if args.codec_output else None
        status, report = prepare(ROOT, release, baseline, spec, args.write, output)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(report, encoding="utf-8")
    else:
        print(report, end="", file=sys.stderr)
    print(json.dumps({"status": status, "version": release.version, "protocol": release.protocol}))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, TypeError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(f"bedrock update: {error}")
