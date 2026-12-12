# Sequential block palettes

`resources/data/blocks/block_states.json` contains the canonical palette from
[bedrock-data](https://github.com/theperlinproject/bedrock-data).
Each record contains `[state hash, block name, typed states, data-driven]`.
The final flag is derived from names in the matching `block_definitions.nbt`.
NBT byte states remain booleans, integer states remain integers.

A sequential server only assigns IDs to data-driven vanilla blocks that it
announces in StartGame. Exclude undeclared definitions, merge the declared
states, and sort blocks by unsigned FNV-1 name hash, preserving state order.
Kestrel's `BlockAssets::sequentialMap` provided the reference for this rule.

In 1.26.70, calcite, polished calcite, polished calcite brick, packed ice brick,
and snow brick walls each have 162 native states. Their definitions add
components to those states. Keep them in the sequential palette regardless of
whether StartGame announces their definitions. With no announced definitions,
the 1.26.70 palette has andesite at 3,379 and air at 18,571.

The complete 1.26.50 palette contains 22,091 states with air at 17,025.
Excluding its 98 data-driven definitions leaves 20,674 states with air at
15,844. Lifeboat uses the latter air ID. Its StartGame reports sequential IDs,
version `*`, a zero palette checksum and a PocketMine engine, so the advertised
server version alone does not identify the actual palette membership.

The regression test checks both memberships and switching between servers.
