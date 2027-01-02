#include "client/systems/player/system/bedrock/interaction/UseIntentSystem.hpp"

namespace perlin::interaction {
    void requestUse(Query<Read<UseInput>, Read<UseTarget>, ReadWrite<UseClock>, Without<UsingItem>,
                          Maybe<PressAnswered, UseNeedsRelease, RepeatingUse, HeldUseEnded>>
                        ready,
                    Change<PressAnswered> answered, Change<UseRequest> requests) {
        for (const auto [actor, input, target, clock] : ready.each()) {
            if (!input.pressed && !clock.beta && ready.has<HeldUseEnded>(actor)) {
                continue;
            }
            const bool aimsAtAir = target.use == blockuse::Use::Nothing;
            const bool usable = clock.airUseReady() && !ready.has<UseNeedsRelease>(actor);
            // Once the button used an item in the air, holding it uses items and clicks no blocks.
            const bool usesItems =
                input.held && !input.pressed && !clock.beta && ready.has<RepeatingUse>(actor);
            const bool due = input.held && !usesItems &&
                             (clock.beta ? clock.repeatDue() : target.buildDue.value_or(clock.repeatDue()));
            if (!input.pressed && !due && !(usesItems && usable)) {
                continue;
            }
            clock.lastUseTick = clock.tick;
            clock.sinceUse = 0.0;
            if (ready.has<PressAnswered>(actor)) {
                continue;
            }
            const bool clicksAgain = target.use == blockuse::Use::Place ||
                                     target.use == blockuse::Use::Brush ||
                                     target.use == blockuse::Use::Spawn ||
                                     (target.use == blockuse::Use::Interact && target.buildDue);
            // A press uses the item in the air as well, right after the click on the block, unless the
            // block answered it or the item went onto it.
            const bool clickAccepted = clicksAgain || target.use == blockuse::Use::Interact;
            const bool usesItem = input.pressed ? !clickAccepted : usesItems || (clock.beta && aimsAtAir);
            requests.put(actor, {.click = input.pressed || (due && (clock.beta || clicksAgain)),
                                 .inAir = usesItem && usable});
        }
        answered.clear();
    }
}
