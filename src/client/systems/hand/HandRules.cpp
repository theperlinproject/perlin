#include "client/systems/hand/HandRules.hpp"

#include "client/systems/attachable/AnimationStyle.hpp"
#include "client/systems/attachable/BedrockHandAnimation.hpp"

namespace perlin::hand {
    namespace {
        constexpr int kSwingTicks = 6;

        bool holdsShield(const ui::HudItem& item) {
            return itemLook(item.name, item.aux).kind == ItemKind::Shield;
        }

        ItemUse useBedrock(const TickIn& in, const ItemLook& user, int drawnTicks) {
            const bool accepted = in.usePressed && in.useTicks >= 0;
            ItemUse use;
            switch (user.kind) {
            case ItemKind::Crossbow:
                use.drawing =
                    accepted || (drawnTicks > 0 && entity::bedrock::CrossbowAwaitsLoad(
                                                       (in.useOff ? in.off : in.main).crossbow, drawnTicks));
                break;
            case ItemKind::Spear:
                use.drawing = accepted && user.spear;
                break;
            case ItemKind::Bow:
            case ItemKind::Trident:
            case ItemKind::Brush:
            case ItemKind::GoatHorn:
                use.drawing = accepted;
                break;
            case ItemKind::Spyglass:
                use.scoping = accepted;
                break;
            default:
                break;
            }
            return use;
        }

        ItemUse useBedrockSneaking(const TickIn& in, const ItemLook& user, int drawnTicks) {
            ItemUse use = useBedrock(in, user, drawnTicks);
            // The game takes the shield down while the arm swings or an item is in use.
            use.shieldRaised = in.sneaking && !in.swinging && in.useTicks < 0 &&
                               (holdsShield(in.main) || holdsShield(in.off));
            return use;
        }

        ItemUse useBedrockTwoHands(const TickIn& in, const ItemLook& user, int drawnTicks) {
            ItemUse use = useBedrock(in, user, drawnTicks);
            use.shieldRaised = user.kind == ItemKind::Shield && in.useTicks >= 0;
            return use;
        }

        ItemUse useJava189(const TickIn& in, const ItemLook& user, int) {
            const bool used = in.usePressed && in.hasAmmo;
            return {.drawing = used && user.kind == ItemKind::Bow, .swordRaised = used && user.sword};
        }

        ItemUse useJavaTwoHands(const TickIn& in, const ItemLook& user, int) {
            const bool used = in.useTicks >= 0;
            const bool draws = user.kind == ItemKind::Bow || user.kind == ItemKind::Crossbow ||
                               user.kind == ItemKind::Trident;
            return {.drawing = used && draws,
                    .shieldRaised = used && user.kind == ItemKind::Shield,
                    .scoping = used && user.kind == ItemKind::Spyglass};
        }

        int bedrockSwing(const ItemLook& held) {
            return held.spear ? held.spear->swingTicks : kSwingTicks;
        }

        int javaSwing(const ItemLook&) {
            return kSwingTicks;
        }
    }

    const Rules bedrockRules{.use = useBedrockSneaking,
                             .swingTicks = bedrockSwing,
                             .javaAnimations = Style::Java189WithNewItems,
                             .bedrockAnimations = Style::Bedrock,
                             .moddedAnimations = Style::BedrockModdedArm};
    const Rules bedrockTwoHandsRules{.use = useBedrockTwoHands,
                                     .swingTicks = bedrockSwing,
                                     .javaAnimations = Style::Java189WithNewItems,
                                     .bedrockAnimations = Style::Bedrock,
                                     .moddedAnimations = Style::BedrockModdedArm,
                                     .twoHands = true};
    const Rules java189Rules{.use = useJava189,
                             .swingTicks = javaSwing,
                             .javaAnimations = Style::Java189,
                             .bedrockAnimations = Style::JavaOnBedrockArm,
                             .moddedAnimations = Style::JavaOnModdedArm,
                             .flatBeds = true};
    const Rules javaTwoHandsRules{.use = useJavaTwoHands,
                                  .swingTicks = javaSwing,
                                  .javaAnimations = Style::JavaTwoHands,
                                  .bedrockAnimations = Style::JavaOnBedrockArm,
                                  .moddedAnimations = Style::JavaOnModdedArm,
                                  .twoHands = true};

    Style chooseStyle(const Rules& rules, bool bedrockAnimations) {
        if (anim::ClassicFirstPerson(bedrockAnimations)) {
            return rules.javaAnimations;
        }
        return bedrockAnimations ? rules.bedrockAnimations : rules.moddedAnimations;
    }
}
