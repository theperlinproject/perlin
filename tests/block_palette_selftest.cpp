#include "world/level/block/BlockPalette.hpp"
#include "util/Json.hpp"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>

using namespace perlin;
static void Check(bool ok, const char* why) {
    if (!ok) {
        std::cerr << why << '\n';
        std::exit(1);
    }
}
int main(int argc, char** argv) {
    Check(argc == 3, "expected palette and version files");
    std::ifstream file(argv[1]);
    const std::string text((std::istreambuf_iterator<char>(file)), {});
    auto& palette = BlockPalette::Instance();
    Check(palette.LoadServerStatesText(text, "block_states.json"), "palette failed to load");
    palette.SetSequential(true);
    // Until the version deltas load, the blocks 1.26.70 retired still count.
    Check(palette.SequentialAir() == 18575, "undeclared blocks shifted sequential air");
    Check(palette.InternRuntime(18575) == 0, "sequential air rendered as a block");

    const auto runtimeOf = [&](const char* name) {
        return palette.RuntimeId(palette.Intern(palette.FindHash(name, "", "")));
    };
    const int32_t andesite = runtimeOf("minecraft:andesite");
    const int32_t sandstone = runtimeOf("minecraft:sandstone");
    Check(palette.Name(palette.InternRuntime(andesite)) == "minecraft:andesite",
          "andesite runtime ID did not resolve");
    Check(palette.PlacementRuntimeId("minecraft:andesite", andesite) == andesite,
          "a matching held block was not placed as sent");
    Check(palette.PlacementRuntimeId("minecraft:andesite", sandstone) == andesite,
          "an andesite item whose block ID names sandstone predicted sandstone");
    const int32_t wheat = runtimeOf("minecraft:wheat");
    Check(palette.PlacementRuntimeId("minecraft:wheat_seeds", wheat) == wheat,
          "an item placing a block of another name lost its block");
    Check(palette.PlacementRuntimeId("minecraft:oak_stairs", sandstone) == 0,
          "a block whose state cannot be chosen was predicted anyway");

    const auto document = json::Document::Parse(text);
    Check(document.has_value(), "invalid palette JSON");
    std::map<std::string, BlockPalette::CustomRun> declared;
    for (const auto record : document->root().items()) {
        std::vector<std::pair<std::string, BlockPalette::StateValue>> states;
        for (const auto [key, value] : record[size_t{2}].members()) {
            BlockPalette::StateValue state;
            const auto kind = value[size_t{0}].str();
            state.kind = kind == "b"   ? BlockPalette::StateValue::Bool
                         : kind == "i" ? BlockPalette::StateValue::Int
                                       : BlockPalette::StateValue::String;
            if (state.kind == BlockPalette::StateValue::String)
                state.s = value[size_t{1}].str();
            else
                state.i = static_cast<int32_t>(value[size_t{1}].integer());
            states.emplace_back(key, std::move(state));
        }
        Check(BlockPalette::HashState(record[size_t{1}].str(), states) == record[size_t{0}].integer(),
              "palette NBT types disagree with the canonical state hash");
        if (record[size_t{3}].boolean(false)) {
            const auto name = record[size_t{1}].str();
            auto& run = declared[name];
            run.name = name;
            run.hashes.push_back(static_cast<int32_t>(record[size_t{0}].integer()));
        }
    }
    Check(declared.size() == 125, "unexpected 1.26.70 data-driven definitions");
    std::vector<BlockPalette::CustomRun> runs;
    runs.reserve(declared.size());
    for (auto& [name, run] : declared)
        runs.push_back(std::move(run));
    palette.InsertCustomRuns(std::move(runs));
    Check(palette.SequentialAir() == 19892, "declared vanilla definitions did not restore native IDs");
    Check(palette.InternRuntime(19892) == 0, "native air did not resolve");
    palette.TruncateSequence();
    Check(palette.SequentialAir() == 18575, "previous server's definitions survived reconnect");
    std::ifstream versionsFile(argv[2]);
    const std::string versions((std::istreambuf_iterator<char>(versionsFile)), {});
    Check(palette.LoadVersionDeltas(versions), "version deltas failed to load");
    const auto fireStates = [&] {
        int fire = 0;
        for (int32_t id = 0; id < 24000; id++)
            if (palette.Name(palette.InternRuntime(id)) == "minecraft:fire")
                fire++;
        return fire;
    };
    palette.UseProtocol(2259);
    Check(palette.SequentialAir() == 18571, "the current protocol lost its native IDs");
    Check(palette.SequenceCount() == 23401, "the sequential palette omitted native wall states");
    Check(palette.InternRuntime(18571) == 0, "1.26.70 air rendered as a block");
    Check(palette.Name(palette.InternRuntime(3379)) == "minecraft:andesite",
          "the native wall states shifted the andesite ID");
    Check(palette.Name(palette.InternRuntime(4147)) == "minecraft:calcite_wall",
          "the server must not need to announce native calcite walls");
    Check(fireStates() == 512, "1.26.70 fire should have 512 states");
    palette.UseProtocol(2225);
    Check(palette.SequentialAir() == 17713, "1.26.60 air is not where a 1.26.60 server puts it");
    Check(fireStates() == 512, "1.26.60 fire should have 512 states");
    palette.UseProtocol(2193);
    Check(palette.SequentialAir() == 15844, "1.26.50 air is not where a 1.26.50 server puts it");
    Check(fireStates() == 16, "1.26.50 fire should have 16 states");
    palette.UseProtocol(2168);
    Check(palette.SequentialAir() == 13629, "1.26.40 air is not where a 1.26.40 server puts it");
    palette.UseProtocol(944);
    Check(palette.SequentialAir() == 12531, "1.26.10 air is not where a 1.26.10 server puts it");
    palette.UseProtocol(2259);
    Check(palette.SequentialAir() == 18571, "switching back to the current protocol did not restore its IDs");
    for (const int version : {944, 975, 1001, 2168, 2193, 2225, 2259}) {
        palette.UseProtocol(version);
        for (const bool sequential : {false, true}) {
            palette.SetSequential(sequential);
            for (int face = 2; face <= 5; ++face) {
                const uint16_t placed = palette.LadderFacing(face);
                Check(palette.Name(placed) == "minecraft:ladder",
                      "ladder placement resolved to another block");
                Check(palette.StateInt(placed, "facing_direction", -1) == face,
                      "ladder placement used the wrong face");
                Check(palette.InternRuntime(palette.RuntimeId(placed)) == placed,
                      "ladder facing does not round trip through the active runtime palette");
            }
        }
    }
    Check(palette.LadderFacing(0) == 0 && palette.LadderFacing(1) == 0 && palette.LadderFacing(6) == 0,
          "a ladder can only be placed on horizontal faces");
    std::cout << "conditional block palette passed\n";
}
