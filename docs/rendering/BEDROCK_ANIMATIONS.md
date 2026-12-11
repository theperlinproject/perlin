# Bedrock animation checks for 26.70

Java-style animations remain the default. Video → Bedrock Animations selects built-in player movement. A plugin can select the style independently for each perspective.

## Where packs still apply

- First-person hands use the built-in renderer for both arm widths and either hand. It computes the arm swing, equip height, item motion and walk bob. Bow and crossbow draws use the existing item transforms and select pull frames directly. A server clip can still use the first-person rig with a right-handed empty hand.
- Standard classic and slim players use a native third-person pose. The renderer skips the player's animation list and the separate held-item animation controllers for vanilla items. An explicit server animation can still layer a clip over the base pose.
- This setting does not disable resource packs. Skin geometry, textures, materials, render-controller visibility and item models can still change the result. Custom rigs, custom third-person items and other entities retain their own animation graphs. This preserves rigs with extra bones and server-defined behavior.

## What the reference establishes

These observations come from a read-only inspection of the 26.70 Windows client's query registrations, evaluators and controller schema. The tests use original synthetic clips. The native pose calculations also use measurements from the locally installed Bedrock samples. The client registrations identify the animation inputs but do not establish the final on-screen transforms.

- The deprecated first-person query returns zero. The first-person variable and context still identify the view.
- Walk distance counts grounded movement outside sneaking and uses a factor of 0.6. Modified distance uses an interpolated walk cycle. Modified speed is capped at one before the baby multiplier of 1.5.
- Base and modified swing durations are in seconds. Attack progress is a separate variable.
- The legacy main-hand counters use ticks. Remaining use time is in seconds unless the caller supplies a normalization range. A normalized countdown goes from the supplied value to zero. The elapsed and maximum use evaluators multiply tick counts by 20 in this version, despite the elapsed query's description mentioning seconds.
- Controller state time is in seconds. A state can specify an outgoing transition duration or a time-to-weight curve. A missing initial curve weight defaults to one. The shortest-path option applies to each rotation axis.

## Perlin choices and remaining checks

- Compare first-person hands, item grips, charge and eating motion, equip transitions and bob against captured gameplay. Repeat with an animation pack that replaces the player controller and held-item clips. No live comparison with Ambient’s pack has been performed.
- Both passes use the same grounded step rule and eight-block discontinuity threshold. The hand uses simulated horizontal travel and the world renderer measures interpolated displacement. Exact movement smoothing, fire effects and remote sneak timing still need capture comparisons.
- Third-person stride, crouch, riding, attack and item use read actor state directly. Crawl follows movement distance. Swimming tracks elapsed stroke time and uses actor age for the kick. Check stroke entry, gliding, special attacks and interrupted use against gameplay. Custom held-item controller instances belong to each player view and hand.
- Perlin uses the normal six-tick base swing and the local hand clock for modified duration. Remote effect modifiers, item-specific swing lengths, remote offhand selection and custom item use limits remain approximate.
- Controller fades retain the outgoing pose relative to earlier layers. This avoids repeating entry scripts and particle events. Compare interrupted fades, nested controllers and animated outgoing poses against live playback.
- Server animation requests retain their existing dispatch, replacement and blend-out rules. Stop expressions now see elapsed state time independently of looped clip time. Check replacement, explicit next states and replay seeks with a server. No packet format changes are required.

The focused fixtures are `bedrock_animation_selftest`, `entity_animation_selftest`, `attachable_selftest`, `molang_query_selftest` and `visual_defaults_selftest`. They cover pose samples, animation clocks, query behavior and style selection. Visual comparisons and end-to-end multiplayer tests remain separate.
