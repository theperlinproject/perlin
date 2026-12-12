#include "client/systems/model/EntityVisibility.hpp"
#include <iostream>
#include <limits>
using namespace perlin::entity;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "failed: " #x "\n";                                                                 \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int main() {
    constexpr uint64_t invisible = 1ull << 5, canShow = 1ull << 14, alwaysShow = 1ull << 15;
    constexpr uint64_t unrelated = 1ull << 48;
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(!HiddenByMetadata(0, 1));
    CHECK(HiddenByMetadata(invisible, 1));
    CHECK(HiddenByMetadata(canShow | invisible, 1));
    CHECK(HiddenByMetadata(0, 0));
    CHECK(HiddenByMetadata(0, -1));
    CHECK(HiddenByMetadata(0, nan));
    CHECK(RenderHiddenEquipment(invisible, 1, true, false));
    CHECK(!RenderHiddenEquipment(invisible, 1, false, false));
    CHECK(!RenderHiddenEquipment(invisible, 0, true, false));
    CHECK(!RenderHiddenEquipment(invisible, -1, true, false));
    CHECK(!RenderHiddenEquipment(invisible, nan, true, false));
    CHECK(!RenderHiddenEquipment(invisible, 1, true, true));
    CHECK(!RenderHiddenEquipment(0, 1, true, false));
    CHECK(!NameAllowedByMetadata(invisible, 1, true));
    // Ordinary players and named NPCs must not require optional flag bits.
    for (bool player : {false, true}) {
        CHECK(NameAllowedByMetadata(0, 1, player));
        CHECK(NameAllowedByMetadata(unrelated, 1, player));
        CHECK(NameAllowedByMetadata(canShow, 1, player));
        CHECK(NameAllowedByMetadata(alwaysShow, 1, player));
        CHECK(NameAllowedByMetadata(0, 1, player, false));
        CHECK(!NameAllowedByMetadata(invisible, 1, player));
        CHECK(!NameAllowedByMetadata(invisible | canShow, 1, player));
        CHECK(!NameAllowedByMetadata(0, 0, player));
        CHECK(!NameAllowedByMetadata(alwaysShow, -1, player));
        CHECK(!NameAllowedByMetadata(alwaysShow, nan, player));
    }
    // A hidden model and a hidden nametag are different states.
    CHECK(NameAllowedByMetadata(invisible | alwaysShow, 1, false));
    CHECK(NameAllowedByMetadata(invisible, 1, false, true));
    CHECK(!NameAllowedByMetadata(invisible | alwaysShow, 1, false, false));
    CHECK(!NameAllowedByMetadata(invisible | alwaysShow, 1, true));
    CHECK(!NameAllowedByMetadata(invisible, 1, true, true));
    CHECK(NameAllowedByMetadata(alwaysShow, 0, false));
    CHECK(NameAllowedByMetadata(0, 0, false, true));
    CHECK(HiddenByMetadata(invisible | alwaysShow, 1));
    CHECK(HiddenByMetadata(alwaysShow, 0));
    CHECK(DecodeAlwaysShowName(0) == false);
    CHECK(DecodeAlwaysShowName(1) == true);
    CHECK(DecodeAlwaysShowName(-2) == true);
    CHECK(!DecodeAlwaysShowName(-1).has_value());
    CHECK(!DecodeAlwaysShowName(255).has_value());
    CHECK(!DecodeAlwaysShowName(256).has_value());
    CHECK(!AcceptNameTagUpdate("", true));
    CHECK(AcceptNameTagUpdate("", false));
    CHECK(AcceptNameTagUpdate("NPC", true));
    CHECK(NameTagText(true, false, "", "Player") == "Player");
    CHECK(NameTagText(true, true, "", "Player").empty());
    CHECK(NameTagText(true, true, "Custom", "Player") == "Custom");
    CHECK(NameTagText(false, false, "NPC", "") == "NPC");
    CHECK(NameTagText(false, false, "", "Zombie").empty());
    std::cout << "entity and nametag visibility passed\n";
}
