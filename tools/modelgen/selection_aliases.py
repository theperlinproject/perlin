#!/usr/bin/env python3
"""Selection boxes for states that were added to a block whose box does not depend on them.

Usage: python selection_aliases.py <folder of the block data>
A second run changes nothing.
"""
import json
import struct
import sys
from pathlib import Path

# The block, and a state it had before. Its box is taken for every state without one.
ALIASES = {
    "minecraft:redstone_wire": {"redstone_signal": ("i", 0)},
    "minecraft:fire": {"age": ("i", 0)},
}


def text(value):
    data = value.encode()
    return struct.pack("<H", len(data)) + data


def state_hash(name, states):
    """The network id of a block state: FNV-1a of its little-endian NBT."""
    kinds = {"b": (b"\x01", lambda v: struct.pack("<b", v)), "i": (b"\x03", lambda v: struct.pack("<i", v)),
             "s": (b"\x08", text)}
    data = b"\x0a\x00\x00\x08" + text("name") + text(name) + b"\x0a" + text("states")
    for key, (kind, value) in sorted(states.items()):
        tag, write = kinds[kind]
        data += tag + text(key) + write(value)
    result = 0x811C9DC5
    for byte in data + b"\x00\x00":
        result = (result ^ byte) * 0x01000193 & 0xFFFFFFFF
    return struct.unpack("<i", struct.pack("<I", result))[0]


def main(folder):
    path = folder / "block_selection.bin"
    data = bytearray(path.read_bytes())
    shapes, count = struct.unpack_from("<II", data, 4)
    start = 12
    for _ in range(shapes):
        start += 2 + data[start + 1] * 24
        start += 25 if data[start] else 1
    records = dict(struct.iter_unpack("<iH", data[start:start + 6 * count]))
    for h, name, *_ in json.loads((folder / "block_states.json").read_text()):
        if name in ALIASES and h not in records:
            shape = records.get(state_hash(name, ALIASES[name]))
            if shape is None:
                sys.exit(f"{name} has no box to copy")
            records[h] = shape
    struct.pack_into("<I", data, 8, len(records))
    path.write_bytes(bytes(data[:start]) + b"".join(struct.pack("<iH", *r) for r in records.items()))


if __name__ == "__main__":
    main(Path(sys.argv[1]))
