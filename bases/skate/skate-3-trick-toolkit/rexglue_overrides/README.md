# Rexglue source overrides

The Skate input harness needs a small source overlay on the pinned
`rexglue-skate3` SDK:

- Full stick axes and markers in synthetic input steps.
- Replace/merge modes and held controller state.
- Queue/hold/sequence telemetry.
- A marker callback for frame-aligned experiment observation.
- Compatibility with the known-good public imgui replacement commit.

`Initialize-Dependencies.ps1` copies these exact source files into the local SDK
checkout after initializing its submodules. Keeping the overlay here avoids
publishing a second SDK fork and preserves the SDK's own repository, license,
and provenance.

The files originate from the BSD-3-Clause-licensed rexglue SDK and retain that
project's copyright/terms. The SDK's `LICENSE` remains authoritative.
