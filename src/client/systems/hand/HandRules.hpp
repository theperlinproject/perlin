#pragma once
#include "client/systems/hand/ItemLook.hpp"
#include "client/systems/hud/HudState.hpp"

#include <cstdint>

namespace perlin::hand {
    struct Rules;
    extern const Rules bedrockRules, bedrockTwoHandsRules, java189Rules, javaTwoHandsRules;

    // What the player does this tick.
    struct TickIn {
        const Rules* rules = &bedrockRules;
        float yaw = 0;
        float pitch = 0;
        ui::HudItem main, off;
        int slot = 0;
        bool sneaking = false;
        bool swinging = false; // filled in by the hand itself
        bool usePressed = false;
        bool useOff = false;
        bool hasAmmo = false;
        int useTicks = -1; // since the session accepted the use, -1 when nothing is in use
        int hasteAmplifier = -1, fatigueAmplifier = -1;
        float attackStrength = 1.0f;
        bool betaAnimations = false;
    };

    struct ItemUse {
        bool drawing = false; // a bow, a spear or another item with a use pose
        bool shieldRaised = false;
        bool swordRaised = false;
        bool scoping = false;
    };

    // How the arm and the held items look. Java items can move on the Bedrock arm.
    enum class Style : uint8_t {
        Bedrock,
        Java189,
        Java189WithNewItems,
        JavaTwoHands,
        JavaOnBedrockArm,
        JavaOnModdedArm,
        BedrockModdedArm,
        Count
    };

    // One row per kind of session, chosen when the player joins.
    struct Rules {
        // `drawnTicks` is how long the same item has been drawn, 0 when it was not.
        ItemUse (*use)(const TickIn& in, const ItemLook& user, int drawnTicks);
        int (*swingTicks)(const ItemLook& held);
        Style javaAnimations;
        Style bedrockAnimations;
        Style moddedAnimations; // a mod asks for the Bedrock arm, the player did not
        bool twoHands = false;
        bool flatBeds = false;
    };

    Style chooseStyle(const Rules& rules, bool bedrockAnimations);
}
