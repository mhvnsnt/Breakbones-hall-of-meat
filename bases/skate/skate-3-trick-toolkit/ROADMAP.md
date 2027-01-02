# Roadmap

## 1. Harden animation authoring

- Add fixture-free synthetic ABIN integration tests.
- Formalize multi-action edit manifests in addition to repeated CLI flags.
- Add per-bone, per-frame source/Blender/encoded differential reports.
- Verify more trick families, transition layouts, and skeleton variants.
- Keep identity and body-only controls mandatory for board exporter changes.

## 2. Finish native custom trick identity

- Resolve the ScoreModule-to-AirCollector publication race.
- Register custom metadata through every native selector used by HUD and
  scoring.
- Give custom tricks stable names, base scores, difficulty, stats, and replay
  identity without substituting a retail trick.
- Validate low/high, switch/nollie, stance, spin, landing, bail, and stale-input
  lifecycle behavior.

## 3. Generalize the motion graph

- Replace experiment-specific wiring with a data-driven custom trick registry.
- Support authored ground/air/landing leaves and graph transitions.
- Expose deterministic graph and asset validation before launch.

## 4. Distribution quality

- Document supported toolchain versions.
- Add CI builds once legal/generated dependencies can be obtained without game
  data.
- Establish a clear licensing arrangement for upstream-derived code.
- Keep public-tree and secret/path audits mandatory.
