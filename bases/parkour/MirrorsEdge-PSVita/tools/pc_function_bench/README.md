# PC function bench

Runs one function of `MirrorsEdge.exe` alone, in an x86 emulator, on an object memory that we fill, and gives the same
inputs to our function. Compares every value that the PC function writes, and its return value, bit for bit.

The recordings of the PC game cover what was played. This covers one function, on inputs that nobody plays.
The executable is read, never launched and never changed. This folder holds addresses, field names and constants only.

| File | Holds |
|---|---|
| `pcfn.py` | the executable in memory, the strict access checks, the branches, the answers to calls |
| `bench.py` | the inputs, the comparison, the table |
| `cases.py` | one entry per function |
| `host.cpp`, `host_*.cpp` | our side; `host_*.cpp` includes a source file of the runtime to reach its local functions |
| `selftest.py` | the proof that the bench can go red |
| `survey.py` | reads a list of functions and says which ones call nothing |
| `openal_low_pass.py` | the low-pass filter of the sound library of the PC game against that of our mixer |

## Use

    python -m venv VENV && VENV/Scripts/python -m pip install unicorn capstone numpy
    gcc -O2 -shared -o WORK/estimate.dll estimate.c          # on the reference processor, 64 bits
    ninja -C build -j4 pc_function_host                      # on Linux or WSL
    PC_BENCH_WORK=WORK PC_BENCH_HOST="wsl -d DISTRO -- /path/pc_function_host" VENV/Scripts/python selftest.py
    VENV/Scripts/python bench.py [case ...] --tsv OUT.tsv    # exit code 1 when a case differs or cannot run
    VENV/Scripts/python bench.py trace_for_blocking --expect red

`PC_BENCH_DATA` names the packages of the game for the host program. The field offsets come from UE3-RE.
`PC_BENCH_EXE` and `PC_BENCH_CLASSES` name the program and the class list when they are not at their usual place.

On a Mac the host program builds with the same target. The estimate library is needed only by a function that uses
`rcpss`, and those cases must run on the reference processor. `cases_anim.py` has the animation nodes.

## A new case in five steps

1. Read the PC function whole: its end, the fields it reads and writes, the functions and the globals it uses.
2. Write a `case(name, first, end, 'file:function', objects, inputs, outputs, ...)` in `cases.py`. An input is
   `F('object.Field', kind, low, high)`, or `choices=[...]`: whole numbers are unsigned, floats are `bits(x)`.
   A call that decides something runs for real (`code`); a call that asks the world is answered (`stubs`).
3. Reach our function: `host='native:Name'` for a native of the scripts, else a `pcbench::Register` in a `host_*.cpp`.
   To answer the same calls on our side, define a macro before the `#include` of the source file, as `host_sight.cpp` does.
4. Run it with `--sample 500` until nothing stops it. Read the branches that were never reached, and shape the inputs
   (`shape`) until the ones that matter are. A round number of rows that agree says little when the branch is not there.
5. Run it whole with `--tsv`, then once against the old or a broken code: a case that was never red proves nothing.

Less common needs, each with a case to copy:

| Need | Word | See |
|---|---|---|
| memory that inputs cannot say, such as an octree | `setup` | `goal_node_pawn` |
| the same map of nodes for another function | `MAPS` | `reach_pawn` |
| an answer in ST0, of 32 or 64 bits, that pops numbers | `Stub(..., 'f' or 'd', takes)` | `helicopter_flight` |
| a global variable as input or output | `'@address'` | `manager_tick` |
| an event of the scripts that must fire | output `'event.Name'` | `bot_sight` |
| a slow case | `sample` | |
| a small difference that is accepted, always shown | `near` | `helicopter_flight` |
| a write that ours leaves out on purpose, with the reason | `ignored` | `aim_tick` |

## What stops a run

The case fails, with the address or the field, when the PC function enters code that is neither allowed (`code`) nor
answered (`stubs`), reads a field, an argument or a global variable that the case did not give, or writes one that the
case does not compare. The flags that share a word with a named flag get random values, and must not change.

Our side is watched too. The case is red when ours writes a field or fires an event that the case does not name, or when
its result changes with a field that the case does not name (all rows run again with other values in those fields).

## The arithmetic

x87 at 53 bits, to nearest, as the recorder read it in the game (`_controlfp` 0x0009001f). `rcpss` and `rsqrtss` are asked
of the real processor, the Ryzen 7 5800X of the recordings. Without it, `rsqrtss` comes from the table of the game,
measured on that processor (`src/core/inverse_sqrt_table.h`), and `rcpss` is a guess of 12 bits.

## What it does not prove

- `fsin`, `fcos` and the other x87 library instructions are computed by the emulator. The report names them.
- A choice made without a branch (`setcc`, `cmov`, `sbb`) is not in the count of branches.
- A stub is our idea of the other function. The function behind it needs its own case.
- Green means the same on these inputs, not that our game calls the function at the right time.
