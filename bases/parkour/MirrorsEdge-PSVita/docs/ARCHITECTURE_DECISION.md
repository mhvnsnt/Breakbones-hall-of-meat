# Architecture decision

Date: 2026-11-13. Status: accepted, strategy C implemented from this branch on.

## Target build

The work targets one build: the Xbox 360 release of Alice: Madness Returns, title ID 45410916,
media ID 31C4B45C, XEX 0.0.0.2. Evidence:

- `Default.xex` SHA-256 `3443ad69...0c24b`, original name `AliceGame-XeReleaseLTCG.pe`, built
  2011-04-27 (REPORT-B, alice-nx `docs/alice-notes.md`).
- Every cooked package read so far carries package version **690**, licensee **0**, engine
  version **6759**, cooker version **107** (measured by `amr_inspect` on 9 packages).

There is no Mac or PC build of this game in the workspace. The Mac executable from Brief C is a
static recompilation of the Xbox 360 XEX, so it runs the same code as the console. It serves as
the behavioural reference.

The public UE3 reference (`reference/ue3-coderedmodding-10897`, commit `601d6a1`) is build
10897 from 2013. It is a later engine than 6759. Every format rule taken from it is checked
against the game's data before the runtime relies on it. Rules gated on package versions above
690 are dropped (see `UE3_COMPATIBILITY_MATRIX.md`).

## The three strategies

| | A. Recompile the whole XEX | B. Hybrid: recompiled game + rewritten engine parts | C. Runtime that loads the packages and runs the script |
|---|---|---|---|
| What runs on the Vita | 57,301 recompiled PPC functions (engine and game) | Same binary, with some engine functions replaced | Our C++: loader, script VM, reimplemented natives, Vita renderer |
| Code size | 51.2 MiB ARMv7 `.text`, measured (REPORT-B) | Same or more | Runtime code only; game logic stays bytecode (1.69 MB in memory, measured) |
| Memory model | Flat 4 GiB guest window. Cannot exist in a 32-bit process (REPORT-A) | Same window | Native 32-bit objects, sized by our own layout |
| Guest RAM | 512 MiB physical heap by design; ~439 MB touched on the Mac (REPORT-C) | Same | Package data plus live objects. AliceGame.upk is 77 MB uncompressed, to be shrunk offline |
| CPU | Game thread uses one Apple M5 core per frame at 30 fps (REPORT-C). REVIEW-A estimates 3-5 fps on the Vita's A9 (assumed) | Same hot paths, still translated PPC | Interpreted script plus native C++ written for the A9. Not measured yet |
| GPU | Xenos command stream, 1,412 draws per frame in the first level (REPORT-C) | A Vita backend for Xenos commands | Own renderer with offline conversion (P.T. route) |
| Proprietary engine code | Compiled from the user's own disc | Same | Reimplemented natives, behaviour checked against the recompiled build |
| Existing verified work | Briefs A-C | Briefs A-C | Brief D (formats readable), P.T. Vita runtime (renderer, packs, tooling) |

## Decision: C

A and B are ruled out by measurements already taken. The recompiled engine assumes a flat
4 GiB guest address space and 512 MiB of guest RAM. A 32-bit Vita process has neither: 256 MiB
of user memory by default, 365 MiB in large-memory mode. B keeps that same memory model, since
the engine code is what manages memory.

C is the only option where memory is ours to lay out. It also reuses the most verified work:

- REPORT-D shows that every asset class can be read: meshes, skeletal meshes, animations,
  textures, sounds, level placement and script.
- The P.T. Vita port proves the rest of the pipeline on this hardware: offline conversion to
  compact packs, a vitaGL renderer, a 30 Hz budget, and host tests next to console runs.
- The game logic is data. There are 10,866 bytecode bodies across Core, Engine, GameFramework,
  IpDrv, GFxUI, Kynapse and AliceGame. The runtime now loads all of them and transcodes them
  exactly (milestone M1 below).

The cost of C sits in the natives: the engine C++ that the script calls. They are about 200
indexed natives plus every native called by name. `tools`/`amr_natives` measures which ones the
bytecode references, so only reachable natives get implemented. The recompiled Mac build stays
in use as an oracle: hook a native there, log its inputs and outputs, and compare with ours.

## Runtime layout

```
amr_unpack.py (offline, LZX) -> .upk (plain v690 package)
  Package       summary, names, imports, exports
  Linker        one object per export, imports resolved across packages,
                field graph parsed, property layout, bytecode transcoded
  instance      tagged properties -> CDOs, struct defaults, archetypes, level objects
  Vm            UE3 bytecode interpreter, natives read their own parameters
  natives_*     Core (done), Engine/GameFramework/AliceGame (by measured reach)
  renderer      vitaGL, offline packs (from the P.T. port)
```

Language and build follow the P.T. port: C++17, CMake, VitaSDK, Python 3 tools, host unit tests.

## What stays offline

LZX decompression (libmspack is LGPL-2.1), texture untiling and conversion, audio (XMA to
ATRAC9 or ADPCM) and movies (Bink to H.264). The console only reads converted data. No game
file, shader or converted pack enters the repository.

## Rights and isolation

- `reference/ue3-coderedmodding-10897` has no licence. Its README describes it as the full
  source of UE3 build 10897, which is Epic's proprietary code. It lives outside this repository,
  read-only (`chmod -R a-w`). It is used to understand formats and behaviour. No code is copied
  from it. The runtime's code is written from those observations and checked against the game's
  data.
- alice-nx is GPL-3.0. Nothing from it is copied here. Its notes are cited as facts.
- UE Viewer (MIT), UELib (MIT) and libmspack (LGPL-2.1) stay external tools.
