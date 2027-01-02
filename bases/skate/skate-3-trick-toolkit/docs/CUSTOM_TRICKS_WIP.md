# Custom trick support: work in progress

The custom-trick code is infrastructure, not a completed feature.

## Current architecture

The recomp can recognize a full clockwise right-stick circle as a distinct
intent, queue a custom logical trick definition, select custom action-graph
state, load a loose custom animation bank, and observe native scoring/lifecycle
objects. The test identity uses a positive custom ID rather than aliasing a
retail flip trick.

## Why the HUD can still say Ollie or BS 180

Skate 3 does not derive the displayed trick name from one string field. The
native scoring flow creates and publishes Scorable objects through collectors,
while several metadata selectors classify the object for name, type, scoring,
stats, and downstream consumers. A body spin may be added as a separate
Scorable, which is why a spin-only label can appear even when the intended board
trick identity was not published.

The current experiment can create a custom Scorable and enter native collector
paths, but the custom object is not reliably the item that the HUD publishes.
Attempts that renamed an Ollie or relied on timing-sensitive replacement were
rejected as workarounds.

## Completion standard

The feature is complete only when a custom trick behaves like a retail trick
through:

- Input recognition and stale-input rejection.
- Ground/air/landing graph transitions.
- Native animation leaves and blending.
- Native Scorable creation and publication.
- Stable custom name and base score.
- Spin composition without false body rotation.
- Switch/nollie/stance modifiers.
- Combo, stats, goals, missions, replay, bail, and landing consumers.
- Repeatable telemetry-backed automated tests plus manual in-game acceptance.

Until then, documentation and release notes must say that HUD identity and full
scoring integration are incomplete.
