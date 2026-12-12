#include "client/systems/multiplayer/InventoryTransactions.hpp"
#include <cstdio>
#include <cstdlib>

using namespace perlin::inventory;
int main() {
    unsigned checks = 0;
    auto check = [&](bool ok) {
        ++checks;
        if (!ok) {
            std::fprintf(stderr, "inventory transaction check %u failed\n", checks);
            std::exit(1);
        }
    };
    for (int cap : {1, 16, 64, 255}) {
        for (int src = 0; src <= 64; ++src) {
            for (int dst = 0; dst <= cap + 1; ++dst) {
                for (int request : {0, 1, 16, 32, 64, 255, 256}) {
                    int n = TransferCount(request, src, dst, cap);
                    check(n >= 0 && n <= src && n <= request && n <= 255);
                    check(n == 0 || dst + n <= cap);
                    check(n == std::min({request, src, 255, std::max(0, cap - dst)}));
                }
            }
        }
    }
    for (int a = 0; a < kTotal; ++a) {
        check(SlotCapacity(a, 64) ==
              ((a >= kArmor0 && a < kOffhand) || a == kHorse0 || a == kHorse0 + 1 ? 1 : 64));
    }
    check(VanillaStackLimit("minecraft:book") == 64);
    check(VanillaStackLimit("minecraft:enchanted_book") == 1);
    check(VanillaStackLimit("minecraft:wind_charge") == 64);
    check(VanillaStackLimit("minecraft:ender_pearl") == 16);
    check(VanillaStackLimit("minecraft:milk_bucket") == 1);
    check(VanillaStackLimit("minecraft:diamond_helmet") == 1);
    check(VanillaStackLimit("minecraft:iron_ingot") == 64);
    check(VanillaStackLimit("minecraft:oak_hanging_sign") == 16);
    check(VanillaStackLimit("minecraft:cake") == 64);
    check(VanillaStackLimit("minecraft:armor_stand") == 64);
    check(VanillaStackLimit("minecraft:written_book") == 16);
    check(VanillaStackLimit("minecraft:banner") == 16);
    check(VanillaStackLimit("minecraft:blue_egg") == 16);
    check(VanillaStackLimit("minecraft:brown_egg") == 16);
    check(VanillaStackLimit("minecraft:straw_bed") == 16);
    check(VanillaStackLimit("minecraft:bed") == 1);
    check(VanillaStackLimit("minecraft:black_cushion") == 16);
    check(VanillaStackLimit("minecraft:goat_horn") == 1);
    check(VanillaStackLimit("minecraft:iron_spear") == 1);
    check(VanillaStackLimit("minecraft:diamond_nautilus_armor") == 1);
    check(VanillaStackLimit("minecraft:potion") == 1);
    check(VanillaStackLimit("minecraft:splash_potion") == 1);
    check(VanillaStackLimit("minecraft:lingering_potion") == 1);
    check(WearableTransferAllowed(64, 0));
    check(!WearableTransferAllowed(64, 1));
    check(WearableTransferAllowed(1, 1));
    check(!WearableTransferAllowed(0, 0));
    for (std::size_t slot = 0; slot < kTotal; ++slot) {
        PredictionJournal<kTotal> j;
        std::array<uint64_t, kTotal> revisions{};
        check(!j.Owns(slot, 0));
        j.Record(slot, revisions[slot]);
        check(j.Owns(slot, revisions[slot]));
        ++revisions[(slot + 1) % kTotal];
        check(j.Owns(slot, revisions[slot]));
        ++revisions[slot];
        check(!j.Owns(slot, revisions[slot]));
    }
    perlin::proto::ItemV4 a, b;
    a.networkId = 12;
    a.count = 40;
    a.stackId = 5;
    a.hasStackId = true;
    b = a;
    b.count = 3;
    b.stackId = 9;
    check(SameStack(a, b));
    check(!SameRaw(a, b));
    b = a;
    b.metadata = 2;
    check(!SameStack(a, b));
    b = a;
    b.blockRuntimeId = 17;
    check(!SameStack(a, b));
    a.extra = perlin::proto::ItemExtraDataWithoutBlockingTick{};
    b = a;
    std::get<perlin::proto::ItemExtraDataWithoutBlockingTick>(b.extra).canDestroy.push_back(
        "minecraft:stone");
    check(!SameStack(a, b));
    b = a;
    std::get<perlin::proto::ItemExtraDataWithoutBlockingTick>(b.extra).canPlaceOn.push_back("minecraft:dirt");
    check(!SameStack(a, b));
    b = a;
    b.extra = std::monostate{};
    check(SameStack(a, b));
    std::get<perlin::proto::ItemExtraDataWithoutBlockingTick>(a.extra).nbt.emplace();
    check(!SameStack(a, b));
    b = a;
    check(SameRaw(a, b));
    std::get<perlin::proto::ItemExtraDataWithoutBlockingTick>(b.extra).nbt->nbt.bytes = {10, 0, 0, 0};
    check(!SameStack(a, b));
    std::printf("inventory_transactions_selftest: %u checks passed\n", checks);
}
