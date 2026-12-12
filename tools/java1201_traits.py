"""Measure protocol 763 state properties with a local client and matching reports."""

import argparse
import json
from pathlib import Path

from jpype import JClass, JInt

from java1201_motion_reference import start_client


def static_field(owner, name):
    return JClass(owner).class_.getField(name).get(None)


def method(owner, name, *parameters):
    types = [JClass(arg).class_ if isinstance(arg, str) else arg for arg in parameters]
    return JClass(owner).class_.getMethod(name, *types).invoke


def entity_sizes(count):
    entities = static_field("jb", "h")
    lookup = method("hj", "a", JInt.class_)
    dimensions = method("bfn", "n")
    fields = [JClass("bfk").class_.getField(key) for key in "ab"]
    for index in range(count):
        size = dimensions(lookup(entities, JInt(index)))
        yield [field.getFloat(size) for field in fields]


def map_palette():
    color = method("dxi", "b", JInt.class_)
    for code in range(256):
        yield int(color(None, JInt(code))) & 0xFFFFFFFF


def item_properties(count):
    lookup = method("cfu", "b", JInt.class_)
    limit = method("cfu", "l")
    damage = method("cfu", "n")
    default_stack = method("cfu", "ae_")
    duration = method("cfu", "b", "cfz")
    food = method("cfu", "v")
    always_edible = method("cbc", "d")

    for index in range(count):
        item = lookup(None, JInt(index))
        properties = food(item)
        ticks = duration(item, default_stack(item))
        edible = properties is not None
        yield [limit(item), damage(item), ticks, edible, edible and bool(always_edible(properties))]


def block_properties(count):
    world = static_field("cmb", "a")
    origin = static_field("gu", "b")
    lookup = method("cpn", "a", JInt.class_)
    block = method("dcb", "b")
    fluid = method("dcb", "u")
    fluid_type = method("dxe", "a")
    height = method("dxe", "d")
    fluids = [static_field("dxf", key) for key in "abcde"]
    solid = method("dcb", "e")
    tool = method("dcb", "y")
    suffocates = method("dcb", "o", "cls", "gu")
    full = method("dcb", "r", "cls", "gu")
    hardness = method("dcb", "h", "cls", "gu")
    friction = method("cpn", "h")
    speed = method("cpn", "i")
    jump = method("cpn", "j")
    collision = method("dcb", "k", "cls", "gu")
    outline = method("dcb", "j", "cls", "gu")
    offset = method("dcb", "n", "cls", "gu")
    horizontal = method("cpn", "al_")
    boxes = method("efb", "d")
    coords = [JClass("eed").class_.getField(key) for key in "abcdef"]
    axes = [JClass("eei").class_.getField(key) for key in "cde"]

    def bounds(shape):
        return [[field.getDouble(box) for field in coords] for box in boxes(shape)]

    for index in range(count):
        state = lookup(None, JInt(index))
        base = block(state)
        liquid = fluid(state)
        shift = offset(state, world, origin)
        yield {
            "collision": bounds(collision(state, world, origin)),
            "outline": bounds(outline(state, world, origin)),
            "offset": [axis.getDouble(shift) for axis in axes],
            "horizontal": horizontal(base),
            "fluid": fluids.index(fluid_type(liquid)),
            "height": height(liquid),
            "solid": bool(solid(state)),
            "full": bool(full(state, world, origin)),
            "suffocates": bool(suffocates(state, world, origin)),
            "friction": friction(base),
            "speed": speed(base),
            "jump": jump(base),
            "hardness": hardness(state, world, origin),
            "tool": bool(tool(state)),
        }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("libraries", type=Path)
    parser.add_argument("reports", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--jvm")
    args = parser.parse_args()
    start_client(args)
    registry = json.loads((args.reports / "registries.json").read_text())
    blocks = json.loads((args.reports / "blocks.json").read_text())
    count = sum(len(block["states"]) for block in blocks.values())
    result = {
        "entities": list(entity_sizes(len(registry["minecraft:entity_type"]["entries"]))),
        "items": list(item_properties(len(registry["minecraft:item"]["entries"]))),
        "states": list(block_properties(count)),
        "map_palette": list(map_palette()),
    }
    args.output.write_text(json.dumps(result))


if __name__ == "__main__":
    main()
