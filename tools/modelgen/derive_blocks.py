#!/usr/bin/env python3
"""Models for blocks that Java does not have (yet), made from their closest relative.

Usage: python derive_blocks.py <folder of the block data> <item_display.json> [<resource pack of the game>]
The placed states and the inventory model of the relative are taken with other textures. A second run
changes nothing. With the resource pack, blocks that have a model of their own in it are added too.
"""
import json
import struct
import sys
from pathlib import Path

from merge_inventory_models import pack, unpack

QUAD = struct.Struct("<BBbbBBH20f")
TEXTURE, UV = 6, 19
UP, DOWN = 1, 0


def brick_family(name, texture, relative="cinnabar_brick"):
    paths = {None: f"textures/blocks/{texture}"}
    return {f"{name}_{shape}": (f"{relative}_{shape}", paths)
            for shape in ("slab", "double_slab", "stairs", "wall")}


# New block: its relative, and a texture for all faces (None) or for the upright and the flat ones.
DERIVED = {
    **brick_family("calcite", "calcite", "cinnabar"),
    **brick_family("polished_calcite", "polished_calcite", "polished_cinnabar"),
    **brick_family("polished_calcite_brick", "polished_calcite_bricks"),
    **brick_family("packed_ice_brick", "packed_ice_bricks"),
    **brick_family("snow_brick", "snow_bricks"),
    **{name: ("cinnabar", {None: f"textures/blocks/{name}"})
       for name in ("polished_calcite", "polished_calcite_bricks", "packed_ice_bricks", "snow_bricks",
                    "chiseled_packed_ice", "chiseled_soulshale")},
}
for half in ("slab", "double_slab"):
    DERIVED[f"polished_calcite_{half}"] = (f"polished_cinnabar_{half}", {
        "side": "textures/blocks/polished_calcite_slab_side", "end": "textures/blocks/polished_calcite"})


class Models:
    def __init__(self, data):
        self.textures, self.variants, self.entries, states, self.items = unpack(data)
        self.states = dict(struct.iter_unpack("<iI", states))
        self.texture_ids = {path: i for i, path in enumerate(self.textures)}
        self.variant_ids = {quads: i for i, quads in reversed(list(enumerate(self.variants)))}
        self.entry_ids = {self.key(entry): i for i, entry in reversed(list(enumerate(self.entries)))}

    @staticmethod
    def key(entry):
        return entry[0], tuple(tuple(map(tuple, group)) for group in entry[1])

    def texture(self, path):
        path = path.encode()
        if path not in self.texture_ids:
            self.texture_ids[path] = len(self.textures)
            self.textures.append(path)
        return self.texture_ids[path]

    def variant(self, quads):
        if quads not in self.variant_ids:
            self.variant_ids[quads] = len(self.variants)
            self.variants.append(quads)
        return self.variant_ids[quads]

    def changed(self, entry_id, change):
        """The entry with every quad changed."""
        flags, groups = self.entries[entry_id]
        entry = flags, [[(self.variant(b"".join(QUAD.pack(*change(i, list(q)))
                                                for i, q in enumerate(QUAD.iter_unpack(self.variants[v])))), w)
                         for v, w in group] for group in groups]
        key = self.key(entry)
        if key not in self.entry_ids:
            self.entry_ids[key] = len(self.entries)
            self.entries.append(entry)
        return self.entry_ids[key]

    def pack(self):
        states = b"".join(struct.pack("<iI", h, entry) for h, entry in self.states.items())
        return pack(self.textures, self.variants, self.entries, states, self.items)


def derive(models, registry, display):
    def retexture(paths):
        def change(_, quad):
            path = paths.get(None) or paths["end" if quad[0] in (UP, DOWN) else "side"]
            quad[TEXTURE] = models.texture(path)
            return quad
        return change

    for name, (relative, paths) in DERIVED.items():
        change = retexture(paths)
        for state, h in registry[name].items():
            source = models.states.get(registry[relative].get(state))
            if source is not None:
                models.states[h] = models.changed(source, change)
        if relative in models.items:
            models.items[name] = models.changed(models.items[relative], change)
            row = json.loads(json.dumps(display[relative]))
            row["hand"][2] = row["hand"][2].replace(relative, name)
            display[name] = row


# Corners of a face in the order of the block data, as (x, y, z) ends of the box.
CORNERS = {
    0: ((0, 0, 1), (0, 0, 0), (1, 0, 0), (1, 0, 1)),
    1: ((0, 1, 0), (0, 1, 1), (1, 1, 1), (1, 1, 0)),
    2: ((1, 1, 0), (1, 0, 0), (0, 0, 0), (0, 1, 0)),
    3: ((0, 1, 1), (0, 0, 1), (1, 0, 1), (1, 1, 1)),
    4: ((0, 1, 0), (0, 0, 0), (0, 0, 1), (0, 1, 1)),
    5: ((1, 1, 1), (1, 0, 1), (1, 0, 0), (1, 1, 0)),
}
FACES = {"down": DOWN, "up": UP, "north": 2, "south": 3, "west": 4, "east": 5}
TURNED = {0: 0, 1: 1, 3: 4, 4: 2, 2: 5, 5: 3}  # a quarter turn from south to west
NO_FACE = -1


def geometry_quads(path, texture, turns):
    """The quads of a model of the game, which looks south, after some quarter turns to the right."""
    quads = []
    geometry = json.loads(path.read_text())["minecraft:geometry"][0]
    for cube in (cube for bone in geometry["bones"] for cube in bone["cubes"]):
        (ox, oy, oz), (sx, sy, sz) = cube["origin"], cube["size"]
        # The game's models count x from east to west.
        ends = ((0.5 - (ox + sx) / 16, 0.5 - ox / 16), (oy / 16, (oy + sy) / 16), (oz / 16 + 0.5, (oz + sz) / 16 + 0.5))
        for name, area in cube["uv"].items():
            face = FACES[name]
            (u, v), (w, h) = area["uv"], area["uv_size"]
            if face in (UP, DOWN):
                uv = ((u + w, v + h), (u + w, v), (u, v), (u, v + h))
            else:
                uv = ((u, v), (u, v + h), (u + w, v + h), (u + w, v))
            corners = [[ends[axis][end] for axis, end in enumerate(corner)] for corner in CORNERS[face]]
            for _ in range(turns):
                corners = [[1 - z, y, x] for x, y, z in corners]
                face = TURNED[face]
            axis = {0: 1, 1: 1, 2: 2, 3: 2, 4: 0, 5: 0}[face]
            outside = all(corner[axis] == face % 2 for corner in corners)
            quads.append(QUAD.pack(face, face, face if outside else NO_FACE, -1, 1, 0, texture,
                                   *(at for corner in corners for at in corner), *(at for pair in uv for at in pair)))
    return b"".join(quads)


def add_straw_bed(models, registry, display, pack):
    texture = models.texture("textures/blocks/straw_bed")
    for state, h in registry["straw_bed"].items():
        state = dict(state)
        part = "head" if state["head_piece_bit"] else "foot"
        turns = ("south", "west", "north", "east").index(state["minecraft:cardinal_direction"])
        quads = geometry_quads(pack / f"models/blocks/straw_bed_{part}.geo.json", texture, turns)
        entry = (0, [[(models.variant(quads), 1)]])
        key = models.key(entry)
        if key not in models.entry_ids:
            models.entry_ids[key] = len(models.entries)
            models.entries.append(entry)
        models.states[h] = models.entry_ids[key]
    # The item is a flat picture.
    display["straw_bed"] = {"hand": ["flat", 0, "item/straw_bed", {"light": "front"}]}


def light_wall_torches(models, registry):
    """Java gives the glow around a torch on a wall the texels of an empty corner of Bedrock's texture."""
    torches = {dict(state)["torch_facing_direction"]: h for state, h in registry["redstone_torch"].items()}
    flags, groups = models.entries[models.states[torches["top"]]]
    standing = [q[UV:] for q in QUAD.iter_unpack(models.variants[groups[0][0][0]])]

    def change(i, quad):
        return quad if i < 6 else quad[:UV] + list(standing[i])
    for side in ("north", "south", "west", "east"):
        models.states[torches[side]] = models.changed(models.states[torches[side]], change)


def main(folder, display_path, pack_path=None):
    registry = {}
    for h, name, state, *_ in json.loads((folder / "block_states.json").read_text()):
        key = tuple(sorted((k, v[1]) for k, v in state.items()))
        registry.setdefault(name.removeprefix("minecraft:"), {})[key] = h
    path = folder / "block_models.bin"
    models = Models(path.read_bytes())
    document = json.loads(display_path.read_text())
    derive(models, registry, document["items"])
    light_wall_torches(models, registry)
    if pack_path:
        add_straw_bed(models, registry, document["items"], pack_path)
    document["items"] = dict(sorted(document["items"].items()))
    path.write_bytes(models.pack())
    display_path.write_text(json.dumps(document, separators=(",", ":")))


if __name__ == "__main__":
    main(*map(Path, sys.argv[1:]))
