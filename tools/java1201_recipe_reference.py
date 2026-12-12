"""Measure special crafting outputs with a local 1.20.1 runtime and registry report."""

import argparse
import json
from pathlib import Path

from jpype import JClass, JInt

from java1201_motion_reference import field, start_client


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("libraries", type=Path)
    parser.add_argument("reports", type=Path)
    parser.add_argument("--jvm")
    args = parser.parse_args()
    start_client(args)
    registry = json.loads((args.reports / "registries.json").read_text())
    items = registry["minecraft:item"]["entries"]
    lookup = JClass("cfu").class_.getMethod("b", JInt.class_)
    stack = JClass("cfz")
    parse = JClass("rl").class_.getMethod("a", JClass("java.lang.String").class_)
    set_tag = stack.class_.getMethod("c", JClass("qr").class_)
    get_tag = stack.class_.getMethod("v")
    container = JClass("cdc")
    category = field(JClass("cis"), "d").get(None)

    def sample(kind, *names):
        recipe = JClass(kind)(JClass("acq")("perlin:sample"), category)
        grid = container(None, 3, 3)
        contents = field(container, "c").get(grid)
        for index, name in enumerate(names):
            if not name:
                continue
            key, _, tag = name.partition("{")
            item = lookup.invoke(None, JInt(items["minecraft:" + key]["protocol_id"]))
            value = stack(item)
            if tag:
                set_tag.invoke(value, parse.invoke(None, "{" + tag))
            contents.set(index, value)

        assemble = recipe.getClass().getMethod("a", JClass("cbt").class_, JClass("hs").class_)
        result = assemble.invoke(recipe, grid, None)
        print(kind, *names, "=>", result, get_tag.invoke(result))

    dye = JClass("cen")
    texture = dye.class_.getMethod("d")
    firework = dye.class_.getMethod("f")
    for color in dye.class_.getEnumConstants():
        rgb = [int(component * 255) for component in texture.invoke(color)]
        print("dye", color, rgb, firework.invoke(color))

    sample("cim", "leather_helmet", "red_dye", "blue_dye")
    sample("cim", "leather_horse_armor{display:{color:1000}}", "white_dye")
    sample("cjk", "red_shulker_box{Custom:1}", "blue_dye")
    sample("cip", 'written_book{generation:1,title:"a",author:"b"}', "writable_book", "writable_book")
    sample("cja", "filled_map{map:12}", "map", "map")
    sample("cjb", *(["paper"] * 4 + ["filled_map{map:12}"] + ["paper"] * 4))
    banner = 'red_banner{BlockEntityTag:{Patterns:[{Pattern:"cr",Color:0}]}}'
    sample("cin", banner, "red_banner")
    sample("cjj", banner, "shield{Damage:7}")
    sample("civ", "", "angler_pottery_sherd", "", "brick", "", "heart_pottery_sherd", "", "brick", "")
    sample("ciw", "paper", "gunpowder", "gunpowder", "firework_star{Explosion:{Type:1b}}")
    sample("ciw", "paper", "gunpowder")
    sample("ciy", "gunpowder", "red_dye", "blue_dye", "fire_charge", "glowstone_dust", "diamond")
    sample("cix", "firework_star{Explosion:{Type:2b}}", "yellow_dye")
    sample("cjg", 'iron_sword{Damage:220,Enchantments:[{id:"minecraft:vanishing_curse",lvl:1s}]}',
           "iron_sword{Damage:210}")
    sample("cjv", *(["arrow"] * 4 + ['lingering_potion{Potion:"minecraft:poison"}'] + ["arrow"] * 4))
    for flower in ("dandelion", "poppy", "blue_orchid", "allium", "azure_bluet", "red_tulip", "orange_tulip",
                   "white_tulip", "pink_tulip", "oxeye_daisy", "cornflower", "lily_of_the_valley",
                   "wither_rose", "torchflower"):
        sample("cju", "bowl", "red_mushroom", "brown_mushroom", flower)


if __name__ == "__main__":
    main()
