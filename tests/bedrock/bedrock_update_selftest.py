#!/usr/bin/env python3
"""Exercise the Bedrock release update against isolated copies of the real generator."""

from dataclasses import replace
import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import bedrock_update as update


class BedrockUpdateTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name) / "repo"
        shutil.copytree(ROOT / "tools/protogen", self.root / "tools/protogen", ignore=shutil.ignore_patterns("__pycache__"))
        (self.root / "src").mkdir()
        (self.root / "src/Probe.cpp").write_text("void Session::Register() { On<TextPacket>([this](auto&) { Apply(); }); }")
        blocks = self.root / update.BLOCKS
        blocks.mkdir(parents=True)
        self.version, self.protocol, self.legacy = update.configuration(self.root)
        self.assets = self.palette(self.protocol)
        for file, data in self.assets.items():
            (blocks / file).write_bytes(data)
        self.old_spec = self.root / update.SPECS / f"bedrock-{self.version}.json"
        self.baseline = self.release(self.version, self.protocol)

    def palette(self, protocol):
        versions = [num for num, _ in sorted(self.legacy, reverse=True)]
        if protocol > self.protocol:
            versions.insert(0, self.protocol)
        deltas = [{"before": before, "protocol": after} for before, after in zip([protocol, *versions], versions)]
        return {
            "block_states.json": b'[["minecraft:air", {}]]\n',
            "block_versions.json": json.dumps({"current": protocol, "versions": deltas}).encode(),
        }

    def release(self, version, protocol, payload_kind="u8", assets=None, description="upstream documentation"):
        folder = self.root.parent / "release"
        folder.mkdir(exist_ok=True)
        schema = {
            "version": version,
            "protocol": protocol,
            "packets": [{"id": 9, "name": "TextPacket", "payload": "TextPayload", "description": description}],
            "types": {
                "TextPayload": {"fields": [{"type": {"kind": "ref", "name": "Nested"}}]},
                "Nested": {"fields": [{"type": {"kind": payload_kind}}]},
            },
        }
        files = {"protocol.json": json.dumps(schema).encode(), **(assets or self.palette(protocol))}
        manifest = {"version": version, "protocol": protocol, "files": {}}
        for name, data in files.items():
            (folder / name).write_bytes(data)
            manifest["files"][name] = {"size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        (folder / "manifest.json").write_text(json.dumps(manifest))
        return update.load_release(folder, f"v{version}")

    def test_hash_and_release_tag_are_required(self):
        folder = self.root.parent / "release"
        with self.assertRaisesRegex(ValueError, "does not match the release manifest"):
            update.load_release(folder, "v99.1.0")
        (folder / "protocol.json").write_text("{}")
        with self.assertRaisesRegex(ValueError, "pinned release manifest"):
            update.load_release(folder)

    def test_prose_only_changes_do_not_flag_wire_changes(self):
        target = self.release(self.version, self.protocol, description="edited prose")
        status, report = update.prepare(self.root, target, self.baseline)
        self.assertEqual(status, "unchanged")
        self.assertIn("No packet was flagged", report)

    def test_our_order_of_the_palette_is_kept(self):
        ours = b'[["minecraft:air", {}], ["minecraft:stone", {}]]\n'
        (self.root / update.BLOCKS / "block_states.json").write_bytes(ours)
        theirs = dict(self.assets, **{"block_states.json": b'[["minecraft:stone", {}], ["minecraft:air", {}]]\n'})
        target = self.release(self.version, self.protocol, assets=theirs)
        status, _ = update.prepare(self.root, target, self.baseline, write=True)
        self.assertEqual(status, "unchanged")
        self.assertEqual((self.root / update.BLOCKS / "block_states.json").read_bytes(), ours)

    def test_wire_only_change_has_transitive_handler_and_no_worktree_writes(self):
        target = self.release("99.1.0", self.protocol + 1, payload_kind="u16", assets=self.assets)
        output = self.root.parent / "codecs"
        status, report = update.prepare(self.root, target, self.baseline, write=True, output=output)
        self.assertEqual(status, "review")
        self.assertIn("`TextPacket`", report)
        self.assertIn("src/Probe.cpp:1", report)
        self.assertIn('"kind": "u16"', report)
        self.assertFalse(output.exists())
        self.assertTrue(self.old_spec.is_file())
        self.assertEqual(update.configuration(self.root), (self.version, self.protocol, self.legacy))

    def test_changed_wire_stops_same_protocol_asset_update(self):
        target = self.release(self.version, self.protocol, payload_kind="u16",
                              assets={name: b"[]\n" for name in self.assets})
        status, _ = update.prepare(self.root, target, self.baseline, write=True)
        self.assertEqual(status, "review")
        for name, data in self.assets.items():
            self.assertEqual((self.root / update.BLOCKS / name).read_bytes(), data)

    def test_reviewed_spec_regenerates_and_preserves_every_previous_codec(self):
        target = self.release("99.1.0", self.protocol + 1, payload_kind="u16")
        schema = self.old_spec.read_bytes()
        reviewed = self.root.parent / "reviewed.json"
        reviewed.write_bytes(schema)
        output = self.root.parent / "codecs"
        status, _ = update.prepare(self.root, target, self.baseline, spec=reviewed, write=True, output=output)
        self.assertEqual(status, "ready")
        legacy = [*self.legacy, (self.protocol, self.version)]
        self.assertEqual(update.configuration(self.root), (target.version, target.protocol, legacy))
        self.assertEqual((self.root / update.SPECS / "legacy" / self.old_spec.name).read_bytes(), schema)
        self.assertFalse(self.old_spec.exists())
        self.assertIn(f"namespace proto = proto{target.protocol}", (output / "Types.hpp").read_text())
        for protocol, _ in legacy:
            self.assertTrue((output / f"Bridge{protocol}.cpp").is_file())
            self.assertTrue((output / f"v{protocol}/Packets.hpp").is_file())

    def test_same_wire_version_bump_does_not_duplicate_a_protocol(self):
        target = self.release("99.1.0", self.protocol)
        status, _ = update.prepare(self.root, target, self.baseline, write=True)
        self.assertEqual(status, "ready")
        self.assertEqual(update.configuration(self.root), (target.version, target.protocol, self.legacy))
        self.assertFalse((self.root / update.SPECS / "legacy" / self.old_spec.name).exists())

    def test_palette_deltas_must_cover_all_legacy_codecs(self):
        assets = self.palette(self.protocol + 1)
        versions = json.loads(assets["block_versions.json"])
        versions["versions"].pop()
        assets["block_versions.json"] = json.dumps(versions).encode()
        target = self.release("99.1.0", self.protocol + 1, assets=assets)
        with self.assertRaisesRegex(ValueError, "missing palette deltas"):
            update.prepare(self.root, target, self.baseline, write=True)
        self.assertTrue(self.old_spec.is_file())

    def test_downgrade_and_wrong_baseline_are_rejected(self):
        with self.assertRaisesRegex(ValueError, "downgrade"):
            update.prepare(self.root, replace(self.baseline, protocol=self.protocol - 1), self.baseline)
        with self.assertRaisesRegex(ValueError, "baseline must match"):
            update.prepare(self.root, self.baseline, replace(self.baseline, version="99.1.0"))


if __name__ == "__main__":
    unittest.main()
